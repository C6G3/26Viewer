#pragma once

/// What plays sounds and videos. Qt brings a hundred libraries for it.
namespace viewer::app::media {

/// To be called at the start, before anything plays. Otherwise Qt asks the drivers of every graphics card what they can decode, half a
/// second in which the window is stuck; and none of them knows the videos of games.
void setUp();
/// Loads the libraries unless they are there already, which takes seconds from a slow disk. For the background: after that the window needs
/// only a moment for the first sound.
void load();

} // namespace viewer::app::media
