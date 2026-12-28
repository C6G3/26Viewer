#include "AddOnPicturePage.hpp"

#include "Icons.hpp"
#include "QtConvert.hpp"

#include <QColorDialog>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrentRun>

#include <algorithm>
#include <tuple>
#include <type_traits>
#include <utility>

namespace viewer::app {

namespace {

constexpr int kSwatch = 16, kFrame = 300;
constexpr QColor kMenuTop(24, 58, 98), kMenuBottom(8, 18, 34); ///< Behind the pictures: dark blue, as the game's menus.

/// Runs `job` in the background, and `then` with what it brings when that is there.
template <typename Job, typename Then>
void inBackground(QObject* owner, Job job, Then then)
{
    using Out = std::invoke_result_t<Job>;
    auto* watcher = new QFutureWatcher<std::shared_ptr<Out>>(owner);
    QObject::connect(watcher, &QFutureWatcherBase::finished, owner, [watcher, then = std::move(then)] {
        watcher->deleteLater();
        then(std::move(*watcher->result()));
    });
    watcher->setFuture(QtConcurrent::run([job = std::move(job)] { return std::make_shared<Out>(job()); }));
}

} // namespace

// ---- the colour ----------------------------------------------------------------------------------------------

PaintField::PaintField(QWidget* parent) : QWidget(parent), m_choose(new QPushButton(this)), m_reset(new QToolButton(this))
{
    m_choose->setAccessibleName(tr("Paint"));
    m_choose->setToolTip(tr("Choose the colour of the car in its preview picture"));
    connect(m_choose, &QPushButton::clicked, this, &PaintField::choose);
    m_reset->setText(tr("Reset"));
    m_reset->setToolTip(tr("Back to the car's own colour"));
    m_reset->setAutoRaise(true);
    connect(m_reset, &QToolButton::clicked, this, [this] { setPaint({}); });
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_choose);
    layout->addWidget(m_reset);
    setFocusProxy(m_choose);
    refresh();
}

void PaintField::setPaint(AddOnPaint paint)
{
    if (paint == m_paint)
        return;
    m_paint = paint;
    refresh();
    emit changed();
}

void PaintField::setOwn(AddOnPaint own)
{
    m_own = own;
    refresh();
}

void PaintField::choose()
{
    const QColor before = QColor::fromRgb(m_paint.value_or(m_own.value_or(0x1DB6FF)));
    const QColor chosen = QColorDialog::getColor(before, this, tr("Paint"));
    if (chosen.isValid())
        setPaint(static_cast<std::uint32_t>(chosen.rgb()) & 0xFFFFFF);
}

void PaintField::show(AddOnPaint paint, const QString& text)
{
    m_choose->setText(text);
    if (!paint) {
        m_choose->setIcon({});
        return;
    }
    QPixmap swatch(kSwatch, kSwatch);
    swatch.fill(QColor::fromRgb(*paint));
    m_choose->setIcon(swatch);
}

void PaintField::refresh()
{
    if (m_paint)
        show(m_paint, QColor::fromRgb(*m_paint).name().toUpper());
    else
        show(m_own, tr("Its own colour"));
    m_reset->setVisible(m_paint.has_value());
}

// ---- and what it mirrors -------------------------------------------------------------------------------------

StyleField::StyleField(QWidget* parent) : QWidget(parent), m_paint(new PaintField(this)), m_reflections(new ReflectionsField(this))
{
    auto* label = new QLabel(tr("Re&flections:"), this);
    label->setBuddy(m_reflections);
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_paint);
    layout->addSpacing(16);
    layout->addWidget(label);
    layout->addWidget(m_reflections);
    layout->addStretch(1);
    setFocusProxy(m_paint);
    connect(m_paint, &PaintField::changed, this, &StyleField::changed);
    connect(m_reflections, &ReflectionsField::changed, this, &StyleField::changed);
}

std::function<PortraitStyle()> StyleField::style() const
{
    return [paint = m_paint->paint(), which = m_reflections->reflections()] {
        const auto around = loadReflections(which);
        return PortraitStyle{paint, around ? *around : nullptr}; // (a picture that is gone since the last time: outdoors then)
    };
}

// ---- the page ------------------------------------------------------------------------------------------------

AddOnPicturePage::AddOnPicturePage(QWidget* parent)
    : QWidget(parent), m_list(new QComboBox(this)), m_style(new StyleField(this)), m_nowFrame(new QLabel(this)), m_newFrame(new QLabel(this)),
      m_state(new QLabel(this)), m_recapture(new QPushButton(tr("&Recapture"), this))
{
    auto* about = new QLabel(tr("Take a new preview picture of an add-on for the game's menu"), this);
    about->setWordWrap(true);
    m_list->setAccessibleName(tr("Addon"));
    m_list->setPlaceholderText(tr("Choose an add-on"));
    connect(m_list, &QComboBox::activated, this, [this](int row) { choose(toPath(m_list->itemData(row).toString())); });
    auto* browse = new QPushButton(tr("&Browse…"), this);
    browse->setToolTip(tr("An add-on that lies anywhere on this PC"));
    auto* menu = new QMenu(browse);
    connect(menu->addAction(icons::folder(), tr("A &Folder…")), &QAction::triggered, this, &AddOnPicturePage::chooseFolder);
    connect(menu->addAction(icons::archive(), tr("An &Archive…")), &QAction::triggered, this, &AddOnPicturePage::chooseFile);
    browse->setMenu(menu);
    auto* choice = new QHBoxLayout;
    choice->addWidget(m_list, 1);
    choice->addWidget(browse);
    auto* form = new QFormLayout;
    form->addRow(tr("Addon:"), choice);
    form->addRow(tr("Paint:"), m_style);
    connect(m_style, &StyleField::changed, this, &AddOnPicturePage::take);

    auto* pictures = new QGridLayout;
    pictures->setColumnStretch(0, 1);
    pictures->setColumnStretch(3, 1);
    for (const auto& [column, frame, title] : {std::tuple(1, m_nowFrame, tr("Now")), std::tuple(2, m_newFrame, tr("New"))}) {
        frame->setFixedSize(kFrame, kFrame);
        frame->setAccessibleName(title);
        pictures->addWidget(frame, 0, column);
        pictures->addWidget(new QLabel(title, this), 1, column, Qt::AlignHCenter);
    }
    connect(m_recapture, &QPushButton::clicked, this, &AddOnPicturePage::save);
    m_recapture->setToolTip(tr("Puts the new picture into the add-on"));
    m_state->setWordWrap(true);
    auto* row = new QHBoxLayout;
    row->addWidget(m_state, 1);
    row->addWidget(m_recapture);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(about);
    layout->addLayout(form);
    layout->addSpacing(8);
    layout->addLayout(pictures);
    layout->addStretch(1);
    layout->addLayout(row);
    show(m_nowFrame, {});
    show(m_newFrame, {});
    say({});
}

void AddOnPicturePage::setGame(const AddOnTools* tools, const std::filesystem::path& install, const std::filesystem::path& opened)
{
    const bool isSame = tools == m_tools && install == m_install;
    if (tools != m_tools)
        m_elsewhere.clear();
    m_tools = tools;
    m_install = install;
    m_isOpen = tools && !install.empty() && install == opened;
    if (tools && !m_isOpen && !std::ranges::contains(m_elsewhere, opened) && tools->look(opened))
        m_elsewhere.push_back(opened);
    if (!isSame) {
        ++m_round;
        m_isBusy = false;
        m_portrait.reset();
        m_place.clear();
        m_new = {};
        m_style->paint().setOwn({});
        show(m_nowFrame, {});
        show(m_newFrame, {});
        say({});
    }
    refreshList();
}

void AddOnPicturePage::refreshList()
{
    const QSignalBlocker quiet(m_list);
    m_list->clear();
    const auto add = [this](const AddOn& addOn, bool isElsewhere) {
        QString name = toQString(isElsewhere ? toQString(addOn.path.filename()).toStdString() : addOn.name);
        if (!addOn.about.empty() && toQString(addOn.about) != name)
            name += QStringLiteral(" — ") + toQString(addOn.about);
        m_list->addItem(addOn.isPacked ? icons::archive() : icons::folder(), name, toQString(addOn.path));
        m_list->setItemData(m_list->count() - 1, QDir::toNativeSeparators(toQString(addOn.path)), Qt::ToolTipRole);
    };
    if (m_tools && m_isOpen)
        for (const AddOn& addOn : m_tools->list(m_install))
            add(addOn, false);
    for (const std::filesystem::path& place : m_elsewhere)
        if (const auto addOn = m_tools ? m_tools->look(place) : std::nullopt)
            add(*addOn, true);
    m_list->setCurrentIndex(m_place.empty() ? -1 : m_list->findData(toQString(m_place)));
}

void AddOnPicturePage::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    refreshList();
    if (m_place.empty() && m_list->count() == 1) // there is nothing to choose
        choose(toPath(m_list->itemData(0).toString()));
}

void AddOnPicturePage::chooseFolder()
{
    QSettings settings;
    const QString folder = QFileDialog::getExistingDirectory(this, tr("Choose an Add-on"), settings.value("paths/lastFolderDir").toString());
    if (folder.isEmpty())
        return;
    settings.setValue("paths/lastFolderDir", folder);
    choose(toPath(folder));
}

void AddOnPicturePage::chooseFile()
{
    if (!m_tools)
        return;
    QSettings settings;
    const QString file = QFileDialog::getOpenFileName(this, tr("Choose an Add-on"), settings.value("paths/lastArchiveDir").toString(),
                                                      tr("Add-ons (*.%1)").arg(toQString(m_tools->packedExtension())));
    if (file.isEmpty())
        return;
    settings.setValue("paths/lastArchiveDir", QFileInfo(file).absolutePath());
    choose(toPath(file));
}

void AddOnPicturePage::choose(const std::filesystem::path& place)
{
    if (!m_tools || place.empty())
        return;
    if (m_list->findData(toQString(place)) < 0)
        m_elsewhere.push_back(place);
    m_place = place;
    refreshList();
    open();
}

void AddOnPicturePage::open()
{
    m_portrait.reset();
    m_new = {};
    show(m_nowFrame, {});
    show(m_newFrame, {});
    if (m_install.empty()) {
        say(tr("Say where the game is first"));
        return;
    }
    m_isBusy = true;
    say(tr("Opening %1…").arg(toQString(m_place.filename())));
    inBackground(this, [tools = m_tools, install = m_install, place = m_place] { return tools->portrait(install, place); },
                 [this, round = ++m_round](Result<std::unique_ptr<AddOnPortrait>> opened) {
                     if (round != m_round)
                         return;
                     m_isBusy = false;
                     if (!opened) {
                         m_style->paint().setOwn({});
                         say(tr("Its picture can't be taken: %1").arg(toQString(opened.error().message)));
                         return;
                     }
                     m_portrait = std::move(*opened);
                     m_style->paint().setOwn(m_portrait->ownPaint());
                     show(m_nowFrame, m_portrait->now());
                     take();
                 });
}

void AddOnPicturePage::take()
{
    if (!m_portrait)
        return;
    m_isBusy = true;
    say(tr("Taking the picture…"));
    inBackground(this, [portrait = m_portrait, style = m_style->style()] { return portrait->take(style()); },
                 [this, round = ++m_round](Image picture) {
                     if (round != m_round)
                         return;
                     m_isBusy = false;
                     m_new = std::move(picture);
                     show(m_newFrame, m_new);
                     say({});
                 });
}

void AddOnPicturePage::save()
{
    if (!m_portrait || m_isBusy || m_new.width == 0)
        return;
    m_isBusy = true;
    say(tr("Putting it into the add-on…"));
    inBackground(this, [portrait = m_portrait, picture = m_new] { return portrait->save(picture); },
                 [this, portrait = m_portrait, place = m_place, round = ++m_round](Result<std::filesystem::path> kept) {
                     if (portrait == m_portrait)
                         show(m_nowFrame, portrait->now());
                     if (round == m_round) {
                         m_isBusy = false;
                         say({});
                     }
                     if (kept)
                         emit saved(place, *kept);
                     else
                         QMessageBox::warning(this, window()->windowTitle(), toQString(kept.error().message));
                 });
}

void AddOnPicturePage::show(QLabel* frame, const Image& picture) const
{
    const qreal ratio = devicePixelRatioF();
    QPixmap shown(QSize(kFrame, kFrame) * ratio);
    shown.setDevicePixelRatio(ratio);
    QPainter painter(&shown);
    QLinearGradient behind(0, 0, 0, kFrame);
    behind.setColorAt(0, kMenuTop);
    behind.setColorAt(1, kMenuBottom);
    painter.fillRect(0, 0, kFrame, kFrame, behind);
    if (picture.width) {
        const QImage image(picture.rgba.data(), static_cast<int>(picture.width), static_cast<int>(picture.height), static_cast<qsizetype>(picture.width) * 4, QImage::Format_RGBA8888);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        const QSizeF size = QSizeF(image.size()).scaled(kFrame, kFrame, Qt::KeepAspectRatio);
        const QImage fitting = image.scaled((size * ratio).toSize(), Qt::KeepAspectRatio, Qt::SmoothTransformation);
        painter.drawImage(QRectF(QPointF((kFrame - size.width()) / 2, (kFrame - size.height()) / 2), size), fitting);
    }
    painter.end();
    frame->setPixmap(shown);
}

void AddOnPicturePage::say(const QString& text)
{
    m_state->setText(text);
    m_recapture->setEnabled(m_portrait && !m_isBusy && m_new.width != 0);
}

} // namespace viewer::app
