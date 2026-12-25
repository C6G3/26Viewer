#pragma once

#include "viewer/core/FileTypes.hpp"

#include <QIcon>
#include <QStyle>

#include <filesystem>

namespace viewer::app::icons {

/// Freedesktop/Fluent theme icon with a QStyle fallback. On Windows 10/11
/// Qt draws theme icons with the Segoe Fluent/MDL2 icon font, so they match
/// the OS and recolour automatically in dark mode.
QIcon theme(QIcon::ThemeIcon icon, QStyle::StandardPixmap fallback);

QIcon folder();
QIcon archive();
QIcon forCategory(FileCategory category);
/// What Windows shows for this very file: a game's .exe brings its own icon.
/// Null when there is no such file.
QIcon ofFile(const std::filesystem::path& file);
QIcon appIcon();
QIcon editMode();
/// A heart.
QIcon support();
/// A stack of texture sheets: the 3D view's "Textures" button.
QIcon textures();

} // namespace viewer::app::icons
