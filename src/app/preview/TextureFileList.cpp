#include "TextureFileList.hpp"

#include "../QtConvert.hpp"

#include "viewer/core/Mesh.hpp"

#include <QGridLayout>
#include <QLabel>
#include <QPainter>
#include <QSettings>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace viewer::app {

namespace {

constexpr std::size_t kMostRows = 10; // clothes have a file for each of their textures

/// Readable on the light and the dark background.
QColor warning(const QPalette& palette)
{
    return palette.color(QPalette::Window).lightnessF() < 0.5 ? QColor(0xFF, 0x9B, 0x73) : QColor(0xB3, 0x3A, 0x0E);
}

} // namespace

TextureFileList::TextureFileList(QWidget* parent)
    : QWidget(parent), m_title(new QToolButton(this)), m_body(new QWidget(this)), m_rows(new QGridLayout(m_body))
{
    m_title->setText(tr("Texture packs"));
    m_title->setToolTip(tr("The texture packs this model asks for, and how many of its textures come from each"));
    m_title->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_title->setAutoRaise(true);
    connect(m_title, &QToolButton::clicked, this, [this] {
        setOpen(m_title->arrowType() != Qt::DownArrow);
        QSettings().setValue("preview/model/textureFiles", m_title->arrowType() == Qt::DownArrow);
    });
    setOpen(QSettings().value("preview/model/textureFiles", true).toBool());

    m_rows->setContentsMargins(8, 0, 8, 4);
    m_rows->setHorizontalSpacing(16);
    m_rows->setVerticalSpacing(2);
    m_rows->setColumnStretch(0, 1);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(2);
    layout->addWidget(m_title);
    layout->addWidget(m_body);
    hide();
}

void TextureFileList::setOpen(bool open)
{
    m_title->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
    m_body->setVisible(open);
}

void TextureFileList::setMesh(const Mesh* mesh)
{
    while (QLayoutItem* item = m_rows->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    m_count = 0;
    // A model that holds all its textures itself has nothing to list.
    const bool any = mesh && std::ranges::any_of(mesh->textureFiles, [](const Mesh::TextureFile& f) {
                         return !f.found || !f.path.empty();
                     });
    setVisible(any);
    if (!any)
        return;
    const auto& files = mesh->textureFiles;
    for (std::size_t i = 0; i < std::min(files.size(), kMostRows); ++i) {
        const Mesh::TextureFile& file = files[i];
        const QString name = toQString(file.name).toHtmlEscaped();
        if (!file.found)
            addRow(name, tr("not found"), tr("The model asks for this file, but it is nowhere in the open game"), true);
        else if (file.path.empty())
            addRow(name, QString::number(file.taken), tr("Textures inside the model itself"), false);
        else
            addRow(QStringLiteral("<a href=\"%1\">%2</a>").arg(toQString(file.path).toHtmlEscaped(), name),
                   QString::number(file.taken), tr("%1\nClick to open it").arg(toQString(file.path)), false);
    }
    if (files.size() > kMostRows) {
        QStringList rest;
        for (std::size_t i = kMostRows; i < files.size(); ++i)
            rest << toQString(files[i].name);
        addRow(tr("and %n more", nullptr, static_cast<int>(rest.size())), {}, rest.join(QLatin1Char('\n')), false);
    }
    if (!mesh->missingTextures.empty()) {
        QStringList names;
        for (const std::string& name : mesh->missingTextures)
            names << toQString(name);
        addRow(tr("Missing textures"), QString::number(names.size()), names.join(QLatin1Char('\n')), true);
    }
}

void TextureFileList::addRow(const QString& name, const QString& value, const QString& tip, bool wrong)
{
    auto* label = new QLabel(name, m_body);
    auto* number = new QLabel(value, m_body);
    number->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    for (QLabel* l : {label, number}) {
        l->setToolTip(tip);
        if (wrong) {
            QPalette colours = palette();
            colours.setColor(QPalette::WindowText, warning(colours));
            l->setPalette(colours);
        }
    }
    connect(label, &QLabel::linkActivated, this, &TextureFileList::fileRequested);
    m_rows->addWidget(label, m_count, 0);
    m_rows->addWidget(number, m_count, 1);
    ++m_count;
}

void TextureFileList::paintEvent(QPaintEvent*)
{
    // The model shows through a little; the names stay readable over it.
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    QColor back = palette().color(QPalette::Window);
    back.setAlphaF(0.8f);
    painter.setBrush(back);
    painter.drawRoundedRect(rect(), 6, 6);
}

} // namespace viewer::app
