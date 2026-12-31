#include "ShowroomPage.hpp"

#include "AssetEditor.hpp"
#include "Background.hpp"
#include "BackupBanner.hpp"
#include "Icons.hpp"
#include "QtConvert.hpp"

#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <algorithm>

namespace viewer::app {

ShowroomPage::ShowroomPage(QWidget* parent)
    : QWidget(parent), m_list(new QComboBox(this)), m_banner(new BackupBanner(this)), m_picture(new PicturePanel(this)), m_sound(new SoundPanel(this))
{
    m_list->setAccessibleName(tr("Addon"));
    m_list->setPlaceholderText(tr("Choose an add-on"));
    connect(m_list, &QComboBox::activated, this, [this](int row) { choose(toPath(m_list->itemData(row).toString())); });
    auto* browse = new QPushButton(tr("&Browse…"), this);
    browse->setToolTip(tr("An add-on that lies anywhere on this PC"));
    auto* menu = new QMenu(browse);
    connect(menu->addAction(icons::folder(), tr("A &Folder…")), &QAction::triggered, this, &ShowroomPage::chooseFolder);
    connect(menu->addAction(icons::archive(), tr("An &Archive…")), &QAction::triggered, this, &ShowroomPage::chooseFile);
    browse->setMenu(menu);
    auto* choice = new QHBoxLayout;
    choice->addWidget(m_list, 1);
    choice->addWidget(browse);
    auto* form = new QFormLayout;
    form->addRow(tr("Addon:"), choice);

    // Its place is there from the start, so that nothing under it moves when it comes and goes.
    QSizePolicy keepsItsPlace = m_banner->sizePolicy();
    keepsItsPlace.setRetainSizeWhenHidden(true);
    m_banner->setSizePolicy(keepsItsPlace);
    connect(m_banner, &BackupBanner::backupRequested, this, &ShowroomPage::backUp);

    const auto changed = [this](const QString& what) {
        updateBanner(); // (a file that is new in it has no backup yet)
        emit saved(m_place, what);
    };
    connect(m_picture, &PicturePanel::saved, this, [changed] { changed(tr("picture")); });
    connect(m_sound, &SoundPanel::saved, this, [changed] { changed(tr("sound")); });
    auto* between = new QFrame(this);
    between->setFrameShape(QFrame::VLine);
    between->setForegroundRole(QPalette::Midlight);
    auto* panels = new QHBoxLayout;
    panels->setSpacing(14);
    panels->addWidget(m_picture);
    panels->addWidget(between);
    panels->addWidget(m_sound, 1);
    auto* layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(m_banner);
    layout->addSpacing(6);
    layout->addLayout(panels, 1);
}

void ShowroomPage::setGame(const AddOnTools* tools, const std::filesystem::path& install, const std::filesystem::path& opened)
{
    const bool isSame = tools == m_tools && install == m_install;
    if (tools != m_tools)
        m_elsewhere.clear();
    m_tools = tools;
    m_install = install;
    m_isOpen = tools && !install.empty() && install == opened;
    if (tools && !m_isOpen && !std::ranges::contains(m_elsewhere, opened) && tools->look(opened))
        m_elsewhere.push_back(opened);
    m_picture->setVisible(tools && tools->hasPortraits());
    m_sound->setVisible(tools && tools->hasRevs());
    if (!isSame) {
        m_place.clear();
        m_picture->open(nullptr, {}, {});
        m_sound->open(nullptr, {}, {});
        updateBanner();
    }
    refreshList();
}

void ShowroomPage::refreshList()
{
    struct Found {
        std::vector<AddOn> own, elsewhere;
    };
    inBackground(this,
                 [tools = m_tools, install = m_isOpen ? m_install : std::filesystem::path(), elsewhere = m_elsewhere] {
                     Found found;
                     if (tools && !install.empty())
                         found.own = tools->list(install);
                     for (const std::filesystem::path& place : elsewhere)
                         if (auto addOn = tools && !std::ranges::contains(found.own, place, &AddOn::path) ? tools->look(place) : std::nullopt)
                             found.elsewhere.push_back(std::move(*addOn));
                     return found;
                 },
                 [this, round = ++m_round](const Found& found) {
                     if (round != m_round) // it was read again since
                         return;
                     showList(found.own, found.elsewhere);
                     if (isVisible() && m_place.empty() && m_list->count() == 1) // there is nothing to choose
                         choose(toPath(m_list->itemData(0).toString()));
                 });
}

void ShowroomPage::showList(const std::vector<AddOn>& own, const std::vector<AddOn>& elsewhere)
{
    const QSignalBlocker quiet(m_list);
    m_list->clear();
    const auto add = [this](const AddOn& addOn, bool isElsewhere) {
        QString name = isElsewhere ? toQString(addOn.path.filename()) : toQString(addOn.name);
        if (!addOn.about.empty() && toQString(addOn.about) != name)
            name += QStringLiteral(" — ") + toQString(addOn.about);
        m_list->addItem(addOn.isPacked ? icons::archive() : icons::folder(), name, toQString(addOn.path));
        m_list->setItemData(m_list->count() - 1, QDir::toNativeSeparators(toQString(addOn.path)), Qt::ToolTipRole);
    };
    for (const AddOn& addOn : own)
        add(addOn, false);
    for (const AddOn& addOn : elsewhere)
        add(addOn, true);
    m_list->setCurrentIndex(rowOf(m_place));
}

/// Its row in the list, or -1. A path can be written with either slash: what a dialog gives has the other one.
int ShowroomPage::rowOf(const std::filesystem::path& place) const
{
    for (int row = 0; row < m_list->count(); ++row)
        if (toPath(m_list->itemData(row).toString()).lexically_normal() == place.lexically_normal())
            return row;
    return -1;
}

void ShowroomPage::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    refreshList();
    updateBanner();
}

void ShowroomPage::updateBanner()
{
    if (m_place.empty()) {
        m_banner->setNotice({});
        return;
    }
    struct Found {
        QString name;
        bool isBackedUp = false;
    };
    inBackground(this,
                 [place = m_place, install = m_install] {
                     const BackupUnit unit = addOnUnit(place, install);
                     return Found{unit.name, unit.isBackedUp()};
                 },
                 [this, place = m_place](const Found& found) {
                     if (place == m_place)
                         m_banner->setNotice({.notBackedUp = found.isBackedUp ? QString() : found.name, .locked = {}, .fine = tr("%1 is backed up.").arg(found.name)});
                 });
}

void ShowroomPage::backUp()
{
    m_banner->setInProgress(true);
    inBackground(this, [place = m_place, install = m_install] { return viewer::app::backUp(addOnUnit(place, install)); },
                 [this](const EditResult& result) {
                     m_banner->setInProgress(false);
                     if (!result.error.isEmpty())
                         QMessageBox::warning(this, tr("Back Up"), result.error);
                     updateBanner();
                     emit backedUp();
                 });
}

void ShowroomPage::chooseFolder()
{
    QSettings settings;
    const QString folder = QFileDialog::getExistingDirectory(this, tr("Choose an Add-on"), settings.value("paths/lastFolderDir").toString());
    if (folder.isEmpty())
        return;
    settings.setValue("paths/lastFolderDir", folder);
    choose(toPath(folder));
}

void ShowroomPage::chooseFile()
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

void ShowroomPage::choose(const std::filesystem::path& place)
{
    if (!m_tools || m_install.empty() || place.empty())
        return;
    if (rowOf(place) < 0)
        m_elsewhere.push_back(place);
    m_place = place;
    refreshList();
    updateBanner();
    if (m_tools->hasPortraits())
        m_picture->open(m_tools, m_install, place);
    if (m_tools->hasRevs())
        m_sound->open(m_tools, m_install, place);
}

} // namespace viewer::app
