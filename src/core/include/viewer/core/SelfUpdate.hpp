#pragma once

#include "viewer/core/Error.hpp"

#include <filesystem>
#include <functional>

/// A new version in the place of the running one, for a copy that was unpacked from a .zip. (An installed one has its setup.)
///
/// Windows lets nobody write to the files of a running program, but they can be renamed. So the new version is unpacked beside
/// the old one, the old files move into a folder of their own, and the new ones take their places. Every version brings a list of
/// its files (cmake/Package.cmake), so what else lies in the folder stays.
namespace viewer::selfupdate {

/// The list, one path per line.
inline constexpr const char* kFileList = "files.txt";
/// Where all this happens, in the program's folder.
inline constexpr const char* kWorkFolder = ".26Viewer-update";

/// Puts the version in `zip` in the place of the one in `folder`. If anything goes wrong, the old one is there as before.
/// `progress` gets how much is done, from 0 to 1. Afterwards the program has to be started anew.
[[nodiscard]] Result<void> replaceProgram(const std::filesystem::path& folder, const std::filesystem::path& zip,
                                          const std::function<void(double)>& progress = {});

/// Takes away what is left of the version before. It is in use until that one has ended: false means there is still something.
bool cleanUp(const std::filesystem::path& folder);

} // namespace viewer::selfupdate
