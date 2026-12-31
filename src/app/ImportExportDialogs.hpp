#pragma once

#include "Importer.hpp"

#include "viewer/core/Export.hpp"
#include "viewer/core/Font.hpp"

#include <QString>

#include <filesystem>
#include <optional>
#include <vector>

class QWidget;

namespace viewer::app {

/// What the user wants to have, and where.
struct ExportChoice {
    exporting::Formats formats;
    std::filesystem::path folder;
    bool asTheyAre = false; ///< Exactly as the game has them, instead of converted.
};
/// Says what is in an export and what becomes of it, and asks for the formats where there is a choice, and for the folder. All
/// of it is remembered. Nothing: cancelled.
std::optional<ExportChoice> askExport(QWidget* parent, const std::vector<exporting::Item>& items);
/// The same for `count` textures out of a pack.
std::optional<ExportChoice> askTextureExport(QWidget* parent, int count);

/// What to do about files that are where new ones are to go.
enum class Existing { Replace, Skip, Cancel };
/// Asks that for `names` in `folder`. `others`: how many aren't there yet.
Existing askAboutExisting(QWidget* parent, const QString& title, const std::filesystem::path& folder, const QStringList& names, int others);

/// Asks which pixel format (DXT1 / DXT3 / DXT5 / uncompressed…) an imported
/// picture is stored in; the texture's current format is the default.
std::optional<image::PixelFormat> chooseTextureFormat(QWidget* parent, const TextureTarget& target,
                                                      const Picture& picture, const QString& pictureName,
                                                      const QString& textureName);

/// Asks which of the fonts on the sheets of a game get the letters of the font in `fileName`. Nothing: cancelled.
std::optional<std::vector<std::size_t>> chooseSheetFonts(QWidget* parent, const std::vector<SheetFontFormat::Entry>& fonts, const QString& fileName);

/// "DXT5 — smooth transparency…": what a pixel format is good for.
QString pixelFormatDescription(image::PixelFormat format);

} // namespace viewer::app
