#include "Updater.hpp"

#include "QtConvert.hpp"

#include "viewer/core/SelfUpdate.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkProxyFactory>
#include <QNetworkReply>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QTimer>

#include <algorithm>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <tlhelp32.h>
#endif

namespace viewer::app {

namespace {

constexpr auto kReleases = "https://api.github.com/repos/C6G3/26Viewer/releases?per_page=50";
constexpr auto kLastCheckKey = "updates/lastCheck", kAtStartKey = "updates/checkAtStart", kAutomaticKey = "updates/automatic";
constexpr int kPatience = 30'000; ///< Milliseconds without an answer.

/// Where the list comes from. (For tests it can be another place.)
QUrl listUrl()
{
    const QString other = qEnvironmentVariable("VIEWER_UPDATE_SOURCE");
    return QUrl(other.isEmpty() ? QString::fromLatin1(kReleases) : other);
}

QNetworkRequest requestFor(const QUrl& url)
{
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("26Viewer/%1").arg(QCoreApplication::applicationVersion()));
    request.setTransferTimeout(kPatience);
    return request;
}

QString nearProgram(const QString& name)
{
    return QDir(QCoreApplication::applicationDirPath()).filePath(name);
}

} // namespace

Updater::Updater(QObject* parent) : QObject(parent)
{
    QNetworkProxyFactory::setUseSystemConfiguration(true);
    if (QFile known(folder() + QStringLiteral("/releases.json")); known.open(QIODevice::ReadOnly))
        readReleases(known.readAll());

    // What was downloaded and is of no use any more.
    const Release* next = newer();
    const QStringList left = QDir(folder()).entryList({QStringLiteral("26Viewer-*")}, QDir::Files);
    for (const QString& name : left)
        if (!next || !name.startsWith(QStringLiteral("26Viewer-%1-").arg(next->version.toString())))
            QFile::remove(folder() + QLatin1Char('/') + name);
    if (copy() != Copy::Other) { // the version before, once it has ended
        auto* timer = new QTimer(this);
        connect(timer, &QTimer::timeout, this, [timer, tries = 0]() mutable {
            if (selfupdate::cleanUp(toPath(QCoreApplication::applicationDirPath())) || ++tries == 20)
                timer->deleteLater();
        });
        timer->start(3000);
    }
}

Updater::~Updater()
{
    if (QNetworkReply* const reply = m_reply) {
        reply->disconnect(this);
        reply->abort();
    }
}

Updater::Copy Updater::copy()
{
    if (QFileInfo::exists(nearProgram(QStringLiteral("Uninstall.exe"))))
        return Copy::Installed;
    return QFileInfo::exists(nearProgram(QString::fromLatin1(selfupdate::kFileList))) ? Copy::Unpacked : Copy::Other;
}

QVersionNumber Updater::ownVersion()
{
    return QVersionNumber::fromString(QCoreApplication::applicationVersion());
}

const Release* Updater::newer() const
{
    return !m_releases.empty() && m_releases.front().version > ownVersion() ? &m_releases.front() : nullptr;
}

QDateTime Updater::lastCheck()
{
    return QSettings().value(kLastCheckKey).toDateTime();
}

bool Updater::checksAtStart()
{
    return QSettings().value(kAtStartKey, true).toBool();
}

void Updater::setChecksAtStart(bool on)
{
    QSettings().setValue(kAtStartKey, on);
}

bool Updater::isAutomatic()
{
    return QSettings().value(kAutomaticKey, false).toBool();
}

void Updater::setAutomatic(bool on)
{
    QSettings().setValue(kAutomaticKey, on);
}

QString Updater::folder()
{
    // (With --settings, everything of this start is in that folder.)
    const QCoreApplication* app = QCoreApplication::instance();
    const QString own = app ? app->property("settingsFolder").toString() : QString();
    return (own.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::CacheLocation) : own) + QStringLiteral("/updates");
}

// ---- what there is -------------------------------------------------------------------------------------------

void Updater::check()
{
    if (m_state == State::Checking || m_state == State::Downloading)
        return;
    m_state = State::Checking;
    m_problem.clear();
    QNetworkRequest request = requestFor(listUrl());
    request.setRawHeader("Accept", "application/vnd.github+json");
    m_reply = m_network.get(request);
    connect(m_reply, &QNetworkReply::finished, this, &Updater::onChecked);
    emit changed();
}

void Updater::onChecked()
{
    QNetworkReply* const reply = m_reply;
    if (!reply)
        return;
    reply->deleteLater();
    m_reply = nullptr;
    m_state = State::Idle;
    const QByteArray json = reply->readAll();
    if (reply->error() != QNetworkReply::NoError) {
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        m_problem = status == 403 || status == 429 ? tr("GitHub has had too many questions from here. Try again in an hour")
                    : status                       ? tr("GitHub answers with error %1. Try again later").arg(status)
                                                   : tr("GitHub can't be reached. Is there a connection to the internet?");
    } else if (!QJsonDocument::fromJson(json).isArray()) {
        m_problem = tr("GitHub's answer can't be read");
    } else {
        readReleases(json);
        QDir().mkpath(folder());
        if (QFile known(folder() + QStringLiteral("/releases.json")); known.open(QIODevice::WriteOnly))
            known.write(json);
        QSettings().setValue(kLastCheckKey, QDateTime::currentDateTime());
    }
    emit changed();
    emit checked();
}

void Updater::readReleases(const QByteArray& json)
{
    m_releases.clear();
    const QJsonArray list = QJsonDocument::fromJson(json).array();
    for (const QJsonValue& value : list) {
        const QJsonObject from = value.toObject();
        Release release;
        const QString tag = from[u"tag_name"].toString();
        release.version = QVersionNumber::fromString(tag.startsWith(QLatin1Char('v')) ? tag.mid(1) : tag);
        if (release.version.isNull() || from[u"draft"].toBool() || from[u"prerelease"].toBool())
            continue;
        release.published = QDateTime::fromString(from[u"published_at"].toString(), Qt::ISODate).toLocalTime();
        release.page = QUrl(from[u"html_url"].toString());
        // What comes before the first heading is about downloading it by hand.
        const QString notes = from[u"body"].toString();
        const qsizetype heading = notes.startsWith(QStringLiteral("## ")) ? 0 : notes.indexOf(QStringLiteral("\n## "));
        release.notes = notes.mid(std::max<qsizetype>(heading, 0)).trimmed();
        const QJsonArray files = from[u"assets"].toArray();
        for (const QJsonValue& entry : files) {
            const QJsonObject asset = entry.toObject();
            const QString name = asset[u"name"].toString(), digest = asset[u"digest"].toString();
            const Release::File file{QUrl(asset[u"browser_download_url"].toString()), asset[u"size"].toInteger(),
                                     digest.startsWith(QStringLiteral("sha256:")) ? digest.mid(7).toLatin1().toLower() : QByteArray()};
            if (name.endsWith(QStringLiteral("-windows-x64-setup.exe")))
                release.setup = file;
            else if (name.endsWith(QStringLiteral("-windows-x64.zip")))
                release.zip = file;
        }
        m_releases.push_back(std::move(release));
    }
    std::ranges::sort(m_releases, [](const Release& a, const Release& b) { return a.version > b.version; });
}

// ---- downloading it -----------------------------------------------------------------------------------------

const Release::File* Updater::wanted() const
{
    const Release* release = newer();
    if (!release || copy() == Copy::Other)
        return nullptr;
    const auto& file = copy() == Copy::Installed ? release->setup : release->zip;
    return file ? &*file : nullptr;
}

QString Updater::downloadPath() const
{
    const Release* release = newer();
    return QStringLiteral("%1/26Viewer-%2-%3").arg(folder(), release ? release->version.toString() : QString(),
                                                   copy() == Copy::Installed ? QStringLiteral("setup.exe") : QStringLiteral("portable.zip"));
}

Updater::Progress Updater::progress() const
{
    const Release::File* file = wanted();
    const qint64 time = m_time.isValid() ? m_time.elapsed() : 0;
    return {m_received, file ? file->size : 0, time > 0 ? m_received * 1000 / time : 0};
}

void Updater::stop(const QString& problem)
{
    m_file.close();
    if (!problem.isEmpty())
        m_file.remove();
    m_hash.reset();
    m_time.invalidate();
    m_problem = problem;
    emit changed();
    emit downloaded();
}

void Updater::download()
{
    if (m_state != State::Idle)
        return;
    const Release::File* file = wanted();
    if (!file)
        return;
    m_problem.clear();
    m_received = 0;
    m_hash = std::make_unique<QCryptographicHash>(QCryptographicHash::Sha256);

    // From an earlier start, perhaps.
    if (QFile there(downloadPath()); there.size() == file->size && !file->sha256.isEmpty() && there.open(QIODevice::ReadOnly)
                                     && m_hash->addData(&there) && m_hash->result().toHex() == file->sha256) {
        m_state = State::Ready;
        stop({});
        return;
    }
    m_hash->reset();
    QDir().mkpath(folder());
    m_file.setFileName(downloadPath() + QStringLiteral(".part"));
    if (QStorageInfo(folder()).bytesAvailable() < 3 * file->size)
        return stop(tr("There isn't enough room on the disk for the new version"));
    if (!m_file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return stop(tr("%1 can't be written").arg(QDir::toNativeSeparators(m_file.fileName())));
    m_state = State::Downloading;
    m_time.start();
    m_reply = m_network.get(requestFor(file->url));
    connect(m_reply, &QNetworkReply::readyRead, this, &Updater::onReceived);
    connect(m_reply, &QNetworkReply::finished, this, &Updater::onDownloaded);
    emit changed();
}

void Updater::onReceived()
{
    if (!m_reply)
        return;
    const QByteArray data = m_reply->readAll();
    m_received += data.size();
    m_hash->addData(data);
    if (m_file.write(data) != data.size())
        m_reply->abort();
    emit changed();
}

void Updater::onDownloaded()
{
    QNetworkReply* const reply = m_reply;
    if (!reply)
        return;
    if (reply->error() == QNetworkReply::NoError)
        onReceived(); // the rest
    reply->deleteLater();
    m_reply = nullptr;
    m_state = State::Idle;
    const Release::File* file = wanted();
    if (m_file.error() != QFileDevice::NoError)
        return stop(tr("The new version can't be written. Is the disk full?"));
    if (reply->error() != QNetworkReply::NoError || !file)
        return stop(tr("The download has stopped: %1").arg(reply->errorString()));
    if (m_received != file->size || (!file->sha256.isEmpty() && m_hash->result().toHex() != file->sha256))
        return stop(tr("The download arrived damaged. Try again"));
    m_file.close();
    QFile::remove(downloadPath());
    if (!m_file.rename(downloadPath()))
        return stop(tr("The new version can't be written: %1").arg(m_file.errorString()));
    m_state = State::Ready;
    stop({});
}

void Updater::cancel()
{
    if (m_state != State::Downloading || !m_reply)
        return;
    QNetworkReply* const reply = m_reply;
    m_reply = nullptr;
    reply->disconnect(this);
    reply->abort();
    reply->deleteLater();
    m_file.close();
    m_file.remove();
    m_state = State::Idle;
    stop({});
}

// ---- installing it -------------------------------------------------------------------------------------------

bool Updater::isOpenTwice()
{
#ifdef Q_OS_WIN
    const auto programOf = [](DWORD id) {
        QString path;
        if (HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id)) {
            wchar_t name[MAX_PATH * 4];
            DWORD length = std::size(name);
            if (QueryFullProcessImageNameW(process, 0, name, &length))
                path = QString::fromWCharArray(name, static_cast<qsizetype>(length));
            CloseHandle(process);
        }
        return path;
    };
    const QString own = programOf(GetCurrentProcessId());
    bool isThere = false;
    const HANDLE list = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(list, &entry); more && !isThere; more = Process32NextW(list, &entry))
        isThere = entry.th32ProcessID != GetCurrentProcessId() && QStringView(entry.szExeFile).compare(u"26Viewer.exe", Qt::CaseInsensitive) == 0
                  && programOf(entry.th32ProcessID).compare(own, Qt::CaseInsensitive) == 0;
    CloseHandle(list);
    return isThere;
#else
    return false;
#endif
}

Result<void> Updater::install() const
{
    if (m_state != State::Ready)
        return fail(ErrorCode::NotFound, "there is nothing to install");
    const QString program = QCoreApplication::applicationDirPath();
    QStringList arguments = QCoreApplication::arguments().mid(1);
    QProcess process;
    if (copy() == Copy::Installed) {
        // The setup waits until this program has ended. /D= has to be the last one, and without quotation marks.
        for (QString& argument : arguments)
            argument = QLatin1Char('"') + argument + QLatin1Char('"');
        QString line = arguments.join(QLatin1Char(' '));
        if (line.contains(QLatin1Char('\''))) // (that is what they stand between)
            line.clear();
        process.setProgram(downloadPath());
        process.setNativeArguments(QStringLiteral("/UPDATE /PID=%1 /ARGS='%2' /D=%3")
                                       .arg(QCoreApplication::applicationPid())
                                       .arg(line, QDir::toNativeSeparators(program)));
        process.setWorkingDirectory(folder());
    } else {
        if (auto done = selfupdate::replaceProgram(toPath(program), toPath(downloadPath())); !done)
            return done;
        process.setProgram(program + QStringLiteral("/26Viewer.exe"));
        process.setArguments(arguments);
        process.setWorkingDirectory(program);
    }
    if (!process.startDetached())
        return fail(ErrorCode::Io, "{} can't be started: {}", process.program().toStdString(), process.errorString().toStdString());
    return {};
}

} // namespace viewer::app
