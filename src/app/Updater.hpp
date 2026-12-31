#pragma once

#include "viewer/core/Error.hpp"

#include <QCryptographicHash>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QNetworkAccessManager>
#include <QObject>
#include <QPointer>
#include <QUrl>
#include <QVersionNumber>

#include <memory>
#include <optional>
#include <vector>

class QNetworkReply;

namespace viewer::app {

/// A version of 26Viewer, as its page on GitHub has it.
struct Release {
    struct File {
        QUrl url;
        qint64 size = 0;
        QByteArray sha256; ///< In hexadecimal digits, or empty.
    };
    QVersionNumber version;
    QDateTime published;
    QString notes; ///< What is new, as Markdown.
    QUrl page;
    std::optional<File> setup, zip;
};

/// Knows the versions of 26Viewer that are on GitHub, downloads the newest one and puts it in the place of this one. The
/// settings stay: they are in another folder.
class Updater : public QObject {
    Q_OBJECT
public:
    /// How this copy came onto the PC, which decides how another one takes its place.
    enum class Copy {
        Installed, ///< The setup removes it and installs the new one.
        Unpacked,  ///< From the .zip: its files are exchanged (core/SelfUpdate.hpp).
        Other,     ///< Built here, for example. It has to be updated by hand.
    };
    enum class State { Idle, Checking, Downloading, Ready };

    explicit Updater(QObject* parent = nullptr);
    ~Updater() override;

    [[nodiscard]] static Copy copy();
    [[nodiscard]] static QVersionNumber ownVersion();

    /// The newest first. Those of the last check are known from the start.
    [[nodiscard]] const std::vector<Release>& releases() const noexcept { return m_releases; }
    /// The newest one if it is newer than this program, or null.
    [[nodiscard]] const Release* newer() const;
    /// Whether that has a file for this copy. Without one it has to be fetched from its page.
    [[nodiscard]] bool canDownload() const { return wanted() != nullptr; }
    [[nodiscard]] State state() const noexcept { return m_state; }
    /// What went wrong last, or nothing.
    [[nodiscard]] const QString& problem() const noexcept { return m_problem; }
    [[nodiscard]] static QDateTime lastCheck();

    struct Progress {
        qint64 received = 0, total = 0, perSecond = 0; ///< Bytes.
    };
    [[nodiscard]] Progress progress() const;

    [[nodiscard]] static bool checksAtStart();
    static void setChecksAtStart(bool on);
    /// Whether a new version is downloaded and installed without a click. The user is told before the program closes.
    [[nodiscard]] static bool isAutomatic();
    static void setAutomatic(bool on);

    void check();
    /// Downloads the newer version. Afterwards the state is Ready, or problem() says why not.
    void download();
    void cancel();
    /// Whether another 26Viewer of the same folder is running, whose files an update would take away.
    [[nodiscard]] static bool isOpenTwice();
    /// Puts the downloaded version in the place of this one and starts it. This program has to end right afterwards. For an
    /// unpacked copy that takes a few seconds: call it from another thread.
    [[nodiscard]] Result<void> install() const;

signals:
    /// Anything of the above is different.
    void changed();
    /// check() has ended, well or not.
    void checked();
    /// download() has ended, well or not.
    void downloaded();

private:
    void readReleases(const QByteArray& json);
    void onChecked();
    void onReceived();
    void onDownloaded();
    void stop(const QString& problem);
    /// The file of the newer version that fits this copy, or null.
    [[nodiscard]] const Release::File* wanted() const;
    [[nodiscard]] static QString folder();
    [[nodiscard]] QString downloadPath() const;

    QNetworkAccessManager m_network;
    QPointer<QNetworkReply> m_reply;
    std::vector<Release> m_releases;
    State m_state = State::Idle;
    QString m_problem;

    QFile m_file;
    std::unique_ptr<QCryptographicHash> m_hash;
    qint64 m_received = 0;
    QElapsedTimer m_time;
};

} // namespace viewer::app
