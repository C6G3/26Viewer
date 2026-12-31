#include "ImportExportDialogs.hpp"

#include "QtConvert.hpp"
#include "SettingsDialog.hpp"
#include "Steady.hpp"

#include "viewer/core/Vfs.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QStyle>
#include <QVBoxLayout>

#include <algorithm>
#include <set>

namespace viewer::app {

namespace {

QString tr(const char* text, const char* disambiguation = nullptr, int n = -1)
{
    return QCoreApplication::translate("ImportExport", text, disambiguation, n);
}

using exporting::Formats;
using exporting::Kind;

/// What there is of a kind in an export.
struct Part {
    Kind kind = Kind::Plain;
    int count = 0;
    bool isOrdinary = false;     ///< Of Kind::Plain.
    std::set<QString> endings{}; ///< Also only of that.
};

/// "3 models"
QString countOf(const Part& part)
{
    const auto n = [&](const char* one, const char* several) { return part.count == 1 ? tr(one) : tr(several).arg(QLocale().toString(part.count)); };
    switch (part.kind) {
    case Kind::Model: return n("1 model", "%1 models");
    case Kind::Picture: return n("1 texture", "%1 textures");
    case Kind::Pictures: return n("1 pack of textures", "%1 packs of textures");
    case Kind::Drawing: return n("1 drawing", "%1 drawings");
    case Kind::Font: return n("1 font", "%1 fonts");
    case Kind::Sounds: return n("1 sound bank", "%1 sound banks");
    case Kind::Text: return n("1 data file", "%1 data files");
    case Kind::Plain: break;
    }
    return part.isOrdinary ? n("1 ordinary file", "%1 ordinary files") : n("1 other file", "%1 other files");
}

const char* settingOf(Kind kind)
{
    switch (kind) {
    case Kind::Model: return "export/models";
    case Kind::Picture:
    case Kind::Pictures: return "export/imageFormat";
    case Kind::Drawing: return "export/drawings";
    case Kind::Font: return "export/fonts";
    default: return "";
    }
}

/// The window that asks for the formats and the folder.
class ExportDialog final : public QDialog {
public:
    /// canStay: the files themselves can be had, too. (A texture out of a pack isn't one.)
    ExportDialog(QWidget* parent, const QString& title, const std::vector<Part>& parts, bool canStay) : QDialog(parent)
    {
        setWindowTitle(title);
        auto* rows = new QGridLayout(m_converted);
        rows->setContentsMargins(0, 0, 0, 0);
        m_rows = rows;
        m_rows->setHorizontalSpacing(16);
        m_rows->setColumnStretch(1, 1);
        int count = 0;
        for (const Part& part : parts) {
            addRow(part);
            count += part.count;
        }
        const bool isConverted = std::ranges::any_of(parts, [](const Part& part) { return part.kind != Kind::Plain; });
        if (canStay && isConverted) { // (when nothing can be converted, both would be the same)
            m_convert = new QRadioButton(tr("&Converted, for other programs"), this);
            m_stay = new QRadioButton(count == 1 ? tr("As it &is in the game") : tr("As they &are in the game"), this);
            (QSettings().value("export/asTheyAre", false).toBool() ? m_stay : m_convert)->setChecked(true);
            QObject::connect(m_convert, &QRadioButton::toggled, m_converted, &QWidget::setEnabled);
            m_converted->setEnabled(m_convert->isChecked());
            rows->setContentsMargins(style()->pixelMetric(QStyle::PM_ExclusiveIndicatorWidth) + 8, 0, 0, 0);
        }

        m_folder->setText(QDir::toNativeSeparators(AppSettings::startFolder()));
        m_folder->setPlaceholderText(tr("Where the files go"));
        m_folder->setMinimumWidth(m_folder->fontMetrics().averageCharWidth() * 48);
        m_folder->setAccessibleName(tr("Folder"));
        auto* browse = new QPushButton(tr("&Browse…"), this);
        browse->setAutoDefault(false);
        QObject::connect(browse, &QPushButton::clicked, this, [this] {
            const QString folder = QFileDialog::getExistingDirectory(this, tr("Export to"), QDir::fromNativeSeparators(m_folder->text()));
            if (!folder.isEmpty())
                m_folder->setText(QDir::toNativeSeparators(folder));
        });
        auto* place = new QHBoxLayout;
        place->addWidget(new QLabel(tr("Folder:"), this));
        place->addWidget(m_folder, 1);
        place->addWidget(browse);

        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
        m_go = buttons->addButton(tr("&Export"), QDialogButtonBox::AcceptRole);
        m_go->setDefault(true);
        QObject::connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
        QObject::connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        const auto update = [this] { m_go->setEnabled(QDir::isAbsolutePath(folder())); };
        QObject::connect(m_folder, &QLineEdit::textChanged, this, update);
        update();

        auto* layout = new QVBoxLayout(this);
        layout->setSpacing(12);
        if (m_convert)
            layout->addWidget(m_convert);
        layout->addWidget(m_converted);
        if (m_stay)
            layout->addWidget(m_stay);
        layout->addStretch(1);
        layout->addLayout(place);
        layout->addWidget(buttons);
    }

    [[nodiscard]] QString folder() const { return QDir::fromNativeSeparators(m_folder->text().trimmed()); }

    [[nodiscard]] bool asTheyAre() const
    {
        if (m_stay)
            QSettings().setValue("export/asTheyAre", m_stay->isChecked());
        return m_stay && m_stay->isChecked();
    }

    /// What was chosen, which is the start the next time.
    [[nodiscard]] Formats formats() const
    {
        Formats formats = remembered();
        QSettings settings;
        for (const auto& [kind, box] : m_boxes) {
            formats.set(kind, box->currentData().toString().toStdString());
            settings.setValue(settingOf(kind), box->currentData());
        }
        return formats;
    }

private:
    static Formats remembered()
    {
        Formats formats;
        const QSettings settings;
        for (const Kind kind : {Kind::Model, Kind::Picture, Kind::Drawing, Kind::Font}) {
            const std::string key = settings.value(settingOf(kind)).toString().toStdString();
            if (std::ranges::contains(exporting::formatsOf(kind), key, &exporting::Format::key))
                formats.set(kind, key);
        }
        return formats;
    }

    void addRow(const Part& part)
    {
        const int row = m_rows->rowCount();
        auto* what = new QLabel(countOf(part), this);
        QFont bold = what->font();
        bold.setBold(true);
        what->setFont(bold);
        const auto formats = exporting::formatsOf(part.kind);
        QStringList descriptions;
        for (const exporting::Format& format : formats) // (without a choice, nothing else says which one it is)
            descriptions << (formats.size() > 1 ? toQString(format.description) : tr("%1: %2").arg(toQString(format.name), toQString(format.description)));
        // Packs hold textures: one choice is enough for both.
        const auto same = std::ranges::find_if(m_boxes, [&](const auto& known) { return QLatin1String(settingOf(known.first)) == QLatin1String(settingOf(part.kind)); });
        if (formats.size() > 1 && same != m_boxes.end()) {
            auto* label = new QLabel(tr("A folder with a picture for each texture, in the same format."), this);
            label->setForegroundRole(QPalette::PlaceholderText);
            m_rows->addWidget(what, row, 0, Qt::AlignTop);
            m_rows->addWidget(label, row, 1, Qt::AlignTop);
            return;
        }
        auto* right = new QVBoxLayout;
        right->setSpacing(4);
        QComboBox* box = nullptr;
        if (formats.size() > 1) {
            box = new QComboBox(this);
            box->setAccessibleName(countOf(part));
            const std::string chosen = remembered().of(part.kind);
            for (const exporting::Format& format : formats) {
                box->addItem(toQString(format.name), toQString(format.key));
                if (format.key == chosen)
                    box->setCurrentIndex(box->count() - 1);
            }
            m_boxes.emplace_back(part.kind, box);
            auto* line = new QHBoxLayout; // (as wide as what it says)
            line->addWidget(box);
            line->addStretch(1);
            right->addLayout(line);
        } else if (part.kind == Kind::Plain) {
            QStringList endings(part.endings.begin(), part.endings.end());
            constexpr qsizetype kMost = 8;
            if (endings.size() > kMost)
                endings = endings.mid(0, kMost) << QStringLiteral("…");
            const bool isOne = part.count == 1;
            const QString text = part.isOrdinary ? (isOne ? tr("Copied as it is: other programs open it") : tr("Copied as they are: other programs open them"))
                                 : isOne         ? tr("Copied as it is, because nothing here can convert it")
                                                 : tr("Copied as they are, because nothing here can convert them");
            descriptions = {endings.isEmpty() ? text + QLatin1Char('.') : tr("%1 (%2).").arg(text, endings.join(QStringLiteral(", ")))};
        } else if (part.kind == Kind::Pictures) {
            descriptions = {tr("A folder with a picture for each texture.")};
        }
        auto* label = new QLabel(this);
        label->setWordWrap(true);
        label->setAlignment(Qt::AlignLeft | Qt::AlignTop);
        label->setForegroundRole(QPalette::PlaceholderText);
        makeRoomFor(label, descriptions, label->fontMetrics().averageCharWidth() * 60);
        label->setText(descriptions.value(box ? box->currentIndex() : 0));
        if (box)
            QObject::connect(box, &QComboBox::currentIndexChanged, label, [label, descriptions](int index) { label->setText(descriptions.value(index)); });
        right->addWidget(label);
        m_rows->addWidget(what, row, 0, Qt::AlignTop);
        m_rows->addLayout(right, row, 1);
    }

    QWidget* m_converted = new QWidget(this);
    QGridLayout* m_rows = nullptr; ///< In there.
    QRadioButton* m_convert = nullptr;
    QRadioButton* m_stay = nullptr;
    std::vector<std::pair<Kind, QComboBox*>> m_boxes;
    QLineEdit* m_folder = new QLineEdit(this);
    QPushButton* m_go = nullptr;
};

std::optional<ExportChoice> ask(QWidget* parent, const QString& title, const std::vector<Part>& parts, bool canStay)
{
    ExportDialog dialog(parent, title, parts, canStay);
    if (dialog.exec() != QDialog::Accepted)
        return std::nullopt;
    QSettings().setValue("paths/lastExtractDir", dialog.folder());
    return ExportChoice{dialog.formats(), toPath(dialog.folder()), dialog.asTheyAre()};
}

} // namespace

std::optional<ExportChoice> askExport(QWidget* parent, const std::vector<exporting::Item>& items)
{
    std::vector<Part> parts;
    for (const Kind kind : exporting::kKinds)
        for (const bool isOrdinary : {false, true}) {
            Part part{kind, 0, isOrdinary};
            for (const exporting::Item& item : items) {
                if (item.found.kind != kind || item.found.isOrdinary != isOrdinary)
                    continue;
                ++part.count;
                if (kind == Kind::Plain)
                    if (const QString ending = toQString(extensionOf(item.node->name())); !ending.isEmpty())
                        part.endings.insert(QLatin1Char('.') + ending);
            }
            if (part.count > 0)
                parts.push_back(std::move(part));
        }
    const QString title = items.size() == 1 ? tr("Export %1").arg(toQString(items.front().node->name()))
                                            : tr("Export %1 Files").arg(QLocale().toString(static_cast<qulonglong>(items.size())));
    return ask(parent, title, parts, /*canStay=*/true);
}

std::optional<ExportChoice> askTextureExport(QWidget* parent, int count)
{
    return ask(parent, count == 1 ? tr("Export Texture") : tr("Export %1 Textures").arg(count), {{Kind::Picture, count}}, /*canStay=*/false);
}

Existing askAboutExisting(QWidget* parent, const QString& title, const std::filesystem::path& folder, const QStringList& names, int others)
{
    constexpr qsizetype kMost = 8;
    QString list;
    for (const QString& name : names.mid(0, kMost))
        list += QStringLiteral("<br>• ") + QDir::toNativeSeparators(name).toHtmlEscaped();
    if (names.size() > kMost)
        list += tr("<br>… and %1 more").arg(QLocale().toString(names.size() - kMost));
    const QString place = QDir::toNativeSeparators(toQString(folder)).toHtmlEscaped();
    QMessageBox box(QMessageBox::Question, title,
                    (names.size() == 1 ? tr("This is in <b>%1</b> already:") : tr("These are in <b>%1</b> already:")).arg(place) + list, QMessageBox::Cancel, parent);
    const QPushButton* replace = box.addButton(tr("&Replace"), QMessageBox::AcceptRole);
    const QPushButton* skip = others > 0 ? box.addButton(tr("&Keep Those"), QMessageBox::RejectRole) : nullptr;
    box.setInformativeText(others > 0 ? tr("Replace them, or keep those and only write the other %1?").arg(QLocale().toString(others)) : QString());
    box.setDefaultButton(QMessageBox::Cancel);
    box.exec();
    return box.clickedButton() == replace ? Existing::Replace : skip && box.clickedButton() == skip ? Existing::Skip : Existing::Cancel;
}

QString pixelFormatDescription(image::PixelFormat format)
{
    using image::PixelFormat;
    switch (format) {
    case PixelFormat::BC1: return tr("Smallest (½ byte per pixel). No transparency, or only fully on/off.");
    case PixelFormat::BC2: return tr("Sharp transparency in 16 steps. 1 byte per pixel.");
    case PixelFormat::BC3: return tr("Smooth transparency — glass, decals, soft edges. 1 byte per pixel.");
    case PixelFormat::A8R8G8B8: return tr("Uncompressed, exact colours. 4 bytes per pixel (4–8× bigger than DXT).");
    case PixelFormat::A8: return tr("A transparency mask only (shown as greyscale).");
    default: return tr("Uncompressed.");
    }
}

std::optional<image::PixelFormat> chooseTextureFormat(QWidget* parent, const TextureTarget& target,
                                                      const Picture& picture, const QString& pictureName,
                                                      const QString& textureName)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(tr("Import Texture"));
    auto* layout = new QVBoxLayout(&dialog);

    auto* intro = new QLabel(&dialog);
    intro->setWordWrap(true);
    const QString mips = target.mipCount > 1 ? tr("%1 mip-map levels").arg(target.mipCount)
                                             : tr("no mip-maps");
    intro->setText(tr("Import <b>%1</b> (%2×%3%4) into <b>%5</b>.<br>The game's texture is %6×%7, %8, %9.")
                       .arg(pictureName.toHtmlEscaped())
                       .arg(picture.image.width)
                       .arg(picture.image.height)
                       .arg(picture.translucent ? tr(", with transparency") : QString())
                       .arg(textureName.toHtmlEscaped())
                       .arg(target.width)
                       .arg(target.height)
                       .arg(toQString(image::pixelFormatName(target.format)))
                       .arg(mips));
    layout->addWidget(intro);

    auto* form = new QFormLayout;
    auto* combo = new QComboBox(&dialog);
    for (const image::PixelFormat f : target.formats) {
        QString text = toQString(image::pixelFormatName(f));
        if (f == target.format)
            text += tr("  (the game's original)");
        combo->addItem(text, static_cast<int>(f));
        if (f == target.format)
            combo->setCurrentIndex(combo->count() - 1);
    }
    form->addRow(tr("Store as:"), combo);
    layout->addLayout(form);

    const auto warningFor = [&](image::PixelFormat f) {
        if (f == image::PixelFormat::BC1 && picture.translucent)
            return tr("⚠ The picture has soft transparency; DXT1 keeps it only as on/off. "
                      "DXT5 keeps it smooth.");
        return f != target.format ? tr("The game used %1 for this texture; another format usually works, but check it in game.")
                                        .arg(toQString(image::pixelFormatName(target.format)))
                                  : QString();
    };
    auto* description = new QLabel(&dialog);
    auto* warning = new QLabel(&dialog);
    QStringList descriptions, warnings;
    for (const image::PixelFormat f : target.formats) {
        descriptions << pixelFormatDescription(f);
        warnings << warningFor(f);
    }
    for (const auto& [label, texts] : {std::pair(description, descriptions), std::pair(warning, warnings)}) {
        label->setWordWrap(true);
        label->setAlignment(Qt::AlignLeft | Qt::AlignTop);
        makeRoomFor(label, texts, 460);
        layout->addWidget(label);
    }
    const auto update = [&] {
        description->setText(descriptions.value(combo->currentIndex()));
        warning->setText(warnings.value(combo->currentIndex()));
    };
    QObject::connect(combo, &QComboBox::currentIndexChanged, &dialog, update);
    update();

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, &dialog);
    buttons->addButton(tr("Import"), QDialogButtonBox::AcceptRole);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.setMinimumWidth(480);
    if (dialog.exec() != QDialog::Accepted)
        return std::nullopt;
    return static_cast<image::PixelFormat>(combo->currentData().toInt());
}

std::optional<std::vector<std::size_t>> chooseSheetFonts(QWidget* parent, const std::vector<SheetFontFormat::Entry>& fonts, const QString& fileName)
{
    if (fonts.size() == 1)
        return std::vector<std::size_t>{0};
    QDialog dialog(parent);
    dialog.setWindowTitle(tr("Import Font"));
    auto* layout = new QVBoxLayout(&dialog);
    layout->setSpacing(10);
    layout->addWidget(new QLabel(tr("Which fonts of the game get the letters of <b>%1</b>?").arg(fileName.toHtmlEscaped()), &dialog));
    std::vector<QCheckBox*> boxes;
    for (const SheetFontFormat::Entry& font : fonts) {
        const QString about = toQString(font.about);
        QString text = about.isEmpty() ? toQString(font.name) : tr("%1 — %2").arg(toQString(font.name), about);
        auto* box = new QCheckBox(text.replace(QLatin1Char('&'), QLatin1String("&&")), &dialog);
        box->setChecked(true);
        layout->addWidget(box);
        boxes.push_back(box);
    }
    layout->addStretch(1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, &dialog);
    QPushButton* go = buttons->addButton(tr("Con&tinue"), QDialogButtonBox::AcceptRole);
    go->setDefault(true);
    for (QCheckBox* box : boxes)
        QObject::connect(box, &QCheckBox::toggled, go, [go, &boxes] { go->setEnabled(std::ranges::any_of(boxes, &QCheckBox::isChecked)); });
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted)
        return std::nullopt;
    std::vector<std::size_t> chosen;
    for (std::size_t i = 0; i < boxes.size(); ++i)
        if (boxes[i]->isChecked())
            chosen.push_back(i);
    return chosen;
}

} // namespace viewer::app
