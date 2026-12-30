#pragma once

#include "viewer/core/Archive.hpp"
#include "viewer/core/ContentRegistry.hpp"
#include "viewer/core/SoundPlayers.hpp"

#include <filesystem>
#include <span>
#include <string_view>
#include <vector>

/// Getting files from the disk into the form a game wants them in.
namespace viewer::pack {

/// Changes that put files and folders (with everything in them) from the disk into an archive's folder `into`.
/// A folder whose name is that of an archive `content` can make ("vehicles.rpf") goes in as one: unpacked archives
/// find their way back.
[[nodiscard]] Result<std::vector<ArchiveChange>> files(std::span<const std::filesystem::path> sources, std::string_view into,
                                                       const ContentRegistry& content);
/// Writes the archive `target` anew, of the kind its extension says, with everything that is in `folder`.
[[nodiscard]] Result<void> archive(const std::filesystem::path& folder, const std::filesystem::path& target,
                                   const ContentRegistry& content);
/// Makes changes in an archive on the disk or in a folder there, and has the games' lists follow (ListKeeper). An archive that
/// is open somewhere has to be opened anew after it. No backup is made.
[[nodiscard]] Result<ReplaceReport> change(const PlaceChange& change, const ContentRegistry& content);
/// The same in several places that belong together, one after the other. If one of them doesn't work, the ones before get back
/// what they had.
[[nodiscard]] Result<ReplaceReport> change(std::span<const PlaceChange> changes, const ContentRegistry& content);
/// The kind of archive that can be made under a name like this one, or null.
[[nodiscard]] const ArchiveFormat* newArchiveFormat(const std::filesystem::path& name, const ContentRegistry& content);

/// A picture as a game's texture: with its smaller copies (mip levels) down to 4 pixels, `format` as it is
/// stored. A side that isn't a multiple of 4 is refused.
[[nodiscard]] Result<image::Surfaces> texture(const Image& picture, image::PixelFormat format);
/// DXT1 for solid pictures, DXT5 for those with see-through parts.
[[nodiscard]] image::PixelFormat usualFormat(const Image& picture) noexcept;
/// The format for a picture that takes the place of a texture stored as `old`: the same if it can be written,
/// but not DXT1 for a picture with see-through parts.
[[nodiscard]] image::PixelFormat formatInPlaceOf(image::PixelFormat old, const Image& picture) noexcept;

/// The pictures of a folder as textures named after their files: .dds as they are, .png compressed.
[[nodiscard]] Result<std::vector<NamedTexture>> textures(const std::filesystem::path& folder);

} // namespace viewer::pack
