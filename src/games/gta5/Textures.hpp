#pragma once

#include "Resource.hpp"

#include "viewer/core/ContentRegistry.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace viewer::games::gta5 {

/// Where a texture's record and pixels are in a resource.
struct TextureRecord {
    std::size_t at = 0;
    std::string name;
    std::optional<image::PixelFormat> format; ///< Nothing: a format we can't show.
    std::uint32_t formatCode = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t levels = 1; ///< As the record says.
    std::uint32_t usable = 1; ///< Those that are stored whole (the last ones, under 4 pixels, are cut short).
    std::size_t pixels = Resource::kNowhere;
    std::size_t size = 0;
};

/// The textures of the dictionary whose record is at `at`.
[[nodiscard]] std::vector<TextureRecord> readTextures(const Resource& resource, std::size_t at);
/// Where the texture dictionary of a file is: the file itself (.ytd), or part of a model or effect file.
/// Models can have several (.ydd).
[[nodiscard]] std::vector<std::size_t> textureDictionaries(const Resource& resource, std::string_view extension);
[[nodiscard]] Result<image::Surfaces> textureSurfaces(const Resource& resource, const TextureRecord& texture);

/// Texture dictionaries (.ytd), and the textures inside models (.ydr, .ydd, .yft) and effects (.ypt).
class TextureFile final : public TextureDictionaryFormat {
public:
    std::string_view name() const noexcept override { return "GTA V textures"; }
    bool canRead(std::string_view extension, ByteSpan data) const override;
    Result<std::vector<DictionaryTexture>> list(ByteSpan data) const override;
    Result<image::Surfaces> surfaces(ByteSpan data, std::size_t index) const override;
    std::vector<Result<image::Surfaces>> allSurfaces(ByteSpan data) const override;
    Result<ByteBuffer> replace(ByteSpan data, std::size_t index, const image::Surfaces& surfaces) const override;
    bool canRebuild(ByteSpan data) const override;
    Result<ByteBuffer> rebuild(ByteSpan original, std::span<const NamedTexture> textures) const override;
};

/// A .ytd holding `textures`.
[[nodiscard]] Result<ByteBuffer> makeTextureDictionary(std::span<const NamedTexture> textures);

} // namespace viewer::games::gta5
