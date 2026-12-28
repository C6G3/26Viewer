#include "ShowroomPage.hpp"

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
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <algorithm>

namespace viewer::app {

ShowroomPage::ShowroomPage(QWidget* parent) : QWidget(parent), m_list(new QComboBox(this)), m_picture(new PicturePanel(this)), m_sound(new SoundPanel(this))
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

    connect(m_picture, &PicturePanel::saved, this, [this](const std::filesystem::path& kept) { emit saved(m_place, tr("picture"), kept); });
    connect(m_sound, &SoundPanel::saved, this, [this](const std::filesystem::path& kept) { emit saved(m_place, tr("sound"), kept); });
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
    }
    refreshList();
}

void ShowroomPage::refreshList()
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
    if (m_tools && m_isOpen)
        for (const AddOn& addOn : m_tools->list(m_install))
            add(addOn, false);
    for (const std::filesystem::path& place : m_elsewhere)
        if (const auto addOn = m_tools ? m_tools->look(place) : std::nullopt)
            add(*addOn, true);
    m_list->setCurrentIndex(m_place.empty() ? -1 : m_list->findData(toQString(m_place)));
}

void ShowroomPage::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    refreshList();
    if (m_place.empty() && m_list->count() == 1) // there is nothing to choose
        choose(toPath(m_list->itemData(0).toString()));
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
    if (m_list->findData(toQString(place)) < 0)
        m_elsewhere.push_back(place);
    m_place = place;
    refreshList();
    if (m_tools->hasPortraits())
        m_picture->open(m_tools, m_install, place);
    if (m_tools->hasRevs())
        m_sound->open(m_tools, m_install, place);
}

} // namespace viewer::app
