#pragma once

#include "viewer/core/Bytes.hpp"
#include "viewer/core/Error.hpp"

#include <chrono>
#include <filesystem>
#include <functional>
#include <span>
#include <string>

namespace viewer::games::blur {

/// A file for a new archive.
struct PakSource {
    std::string path; ///< Where it goes: "models/vehicles/a.model". The archive has it in small letters, as the game wants it.
    std::function<Result<ByteBuffer>()> read;
    std::chrono::system_clock::time_point modified;
};

/// Why a file can't be in an archive under this path, or nothing: the game knows only plain letters.
[[nodiscard]] std::string pakPathProblem(const std::string& path);

/// Writes an archive like the game's own cache/root.pak: files deflated in blocks of 64 KiB, everything at multiples of
/// 2 KiB. What was at `target` is only replaced once all of the new one is written. `progress` is called with every
/// file before it is packed.
[[nodiscard]] Result<void> writePak(const std::filesystem::path& target, std::span<const PakSource> files,
                                    const std::function<void(const PakSource&)>& progress = {});

} // namespace viewer::games::blur
