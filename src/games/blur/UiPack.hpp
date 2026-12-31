#pragma once

#include "viewer/core/ContentRegistry.hpp"

namespace viewer::games::blur {

/// Blur's UI resource packs (".bpr", "2RZB"): the menus' and HUD's textures
/// (logos, icons, rank badges, the font atlas). Written anew when something in
/// them changes, so a picture can have any size, and pictures can come, go and
/// get other names. See docs/formats/blur.md.
class UiPackTextures final : public TextureDictionaryFormat {
public:
    std::string_view name() const noexcept override { return "Blur UI pack"; }
    bool canRead(std::string_view extension, ByteSpan data) const override;
    Result<std::vector<DictionaryTexture>> list(ByteSpan data) const override;
    Result<image::Surfaces> surfaces(ByteSpan data, std::size_t index) const override;
    Result<ByteBuffer> replace(ByteSpan data, std::size_t index, const image::Surfaces& surfaces) const override;
    bool canRebuild(ByteSpan data) const override;
    Result<ByteBuffer> rebuild(ByteSpan original, std::span<const NamedTexture> textures) const override;
};

/// A picture for the menus.
struct UiPicture {
    std::string name;
    Image image;
    bool premultiplied = false; ///< Its colours are stored by how solid they are, as those of the cars.
};

/// A pack with these pictures, uncompressed, each with one smaller level.
[[nodiscard]] Result<ByteBuffer> writeUiPack(std::span<const UiPicture> pictures);

} // namespace viewer::games::blur
