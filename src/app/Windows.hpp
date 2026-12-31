#pragma once

class QWidget;

/// The windows of the app beside the main one: previews, text editors, textures, and those with tools. None of them belongs to another
/// (a parent would keep them in front of it for good), so that one can stay open behind what the user works in.
namespace viewer::app {

/// Shows a window in front of the others and gives it the keys, also when it is minimized.
void bringUp(QWidget* window);
/// Puts a window that has no place of its own yet over the middle of `other`, within its screen.
void placeOver(QWidget* window, const QWidget* other);

} // namespace viewer::app
