#pragma once

#include "viewer/core/Bytes.hpp"
#include "viewer/core/Error.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace viewer {

/// A decoded image ready for display: 8-bit RGBA, rows top to bottom.
struct Image {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> rgba; ///< width * height * 4 bytes.
    std::string format;             ///< Source pixel format, e.g. "DXT5".
    std::uint32_t mipCount = 1;
    std::uint32_t layers = 1;       ///< Cube faces / array slices / depth.
};

namespace image {

/// GPU / D3D pixel formats our decoders understand.
enum class PixelFormat {
    BC1, ///< DXT1
    BC2, ///< DXT3
    BC3, ///< DXT5
    BC4, ///< ATI1
    BC5, ///< ATI2 (two-channel normal maps)
    BC7, ///< Read only.
    A8R8G8B8,
    X8R8G8B8,
    A8B8G8R8,
    R8G8B8,
    R5G6B5,
    A1R5G5B5,
    A4R4G4B4,
    L8,
    A8,
    A8L8,
};

[[nodiscard]] std::string_view pixelFormatName(PixelFormat format) noexcept;

/// A texture's pixels exactly as stored: every mip level (largest first),
/// for each layer (cube face) in turn.
struct Surfaces {
    PixelFormat format = PixelFormat::A8R8G8B8;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t mipCount = 1;
    std::uint32_t layers = 1;
    ByteBuffer data;
};

/// How much light a value of a picture stands for, both from 0 to 1 (sRGB)...
[[nodiscard]] float toLight(float screen) noexcept;
/// ...and the value for that much light.
[[nodiscard]] float toScreen(float light) noexcept;

/// Block-compressed (DXT / BC) formats: stored in 4x4 pixel blocks.
[[nodiscard]] bool isCompressed(PixelFormat format) noexcept;

/// Bytes needed for one surface (one mip level) of the given size.
[[nodiscard]] std::size_t surfaceSize(PixelFormat format, std::uint32_t width, std::uint32_t height) noexcept;

/// Bytes for `mipCount` levels of one layer, starting at width x height.
[[nodiscard]] std::size_t chainSize(PixelFormat format, std::uint32_t width, std::uint32_t height,
                                    std::uint32_t mipCount) noexcept;

/// Levels in a full mip chain down to 1x1 (9 for 256x256).
[[nodiscard]] std::uint32_t fullMipCount(std::uint32_t width, std::uint32_t height) noexcept;

/// Maps a FourCC ("DXT1") or a numeric D3DFORMAT value (21 = A8R8G8B8) to a PixelFormat.
[[nodiscard]] std::optional<PixelFormat> fromD3DFormat(std::uint32_t d3dFormatOrFourCC) noexcept;

/// The FourCC / D3DFORMAT value Direct3D 9 games store for `format`.
[[nodiscard]] std::uint32_t toD3DFormat(PixelFormat format) noexcept;

/// Decodes the top mip of a raw surface into RGBA8.
Result<Image> decodeSurface(ByteSpan pixels, PixelFormat format, std::uint32_t width, std::uint32_t height);

/// Decodes one stored level of `surfaces`: mip `mip` (0 = largest) of layer
/// `layer` (cube face / array slice).
Result<Image> decodeLevel(const Surfaces& surfaces, std::uint32_t layer, std::uint32_t mip);

/// The smallest stored level that is at least `pixels` wide or high: all a thumbnail needs.
[[nodiscard]] std::uint32_t levelOfSize(const Surfaces& surfaces, std::uint32_t pixels) noexcept;

/// Decodes a complete .dds file (DX9 header and DX10 extended header).
Result<Image> decodeDds(ByteSpan file);

/// The stored pixels of a .dds file, unconverted (mip levels the file is too
/// short for are dropped).
Result<Surfaces> readDds(ByteSpan file);

/// A .dds file (DX9 header) holding `surfaces` (one layer or a cube map).
Result<ByteBuffer> writeDds(const Surfaces& surfaces);

// ---- Encoding (ImageEncode.cpp) ----

/// Whether encodeSurface can write `format` (DXT1/3/5 and the common
/// uncompressed formats).
[[nodiscard]] bool canEncode(PixelFormat format) noexcept;

/// Converts an RGBA image into one surface of `format`. DXT1/3/5 are
/// compressed block by block, each block fitted as closely as the format allows.
/// DXT1 keeps alpha only as on/off (pixels under 50% become see-through).
Result<ByteBuffer> encodeSurface(const Image& image, PixelFormat format);

/// The next smaller mip level: half the size, each pixel the average of 2x2.
[[nodiscard]] Image halfSize(const Image& image);

/// The picture at another size, smooth in both directions. See-through pixels don't colour their neighbours.
[[nodiscard]] Image resized(const Image& image, std::uint32_t width, std::uint32_t height);
/// The picture as large as it fits in the middle of a see-through one of this size.
[[nodiscard]] Image fitted(const Image& image, std::uint32_t width, std::uint32_t height);

/// Encodes `image` with `mipCount` levels, each made from the one before.
Result<Surfaces> encodeSurfaces(const Image& image, PixelFormat format, std::uint32_t mipCount);

// ---- PNG (Png.cpp) ----

/// A .png file of the picture, without the alpha channel when all of it is solid.
Result<ByteBuffer> encodePng(const Image& image);

/// Reads a .png file of any kind (grey, colour, palette; 1 to 16 bits per
/// channel; interlaced or not). Colours are taken as they are stored.
Result<Image> decodePng(ByteSpan file);

// ---- JPEG, and pictures of either kind (Jpeg.cpp) ----

/// Reads a .jpg file (its colours grey or YCbCr, as nearly all are).
Result<Image> decodeJpeg(ByteSpan file);
/// A .jpg file of the picture. It has no transparency: see-through pixels are laid on white.
Result<ByteBuffer> encodeJpeg(const Image& image, int quality = 95);
/// A .bmp file of the picture: 24 bits per pixel when all of it is solid, else 32 with the transparency.
[[nodiscard]] ByteBuffer encodeBmp(const Image& image);

/// Reads a .png or .jpg file, whichever it is by its first bytes.
Result<Image> decodePicture(ByteSpan file);
/// The same as a texture: A8B8G8R8, without smaller levels.
Result<Surfaces> pictureSurfaces(ByteSpan file);

struct PictureSize {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};
/// How large the picture in a .png or .jpg file is, from its header alone. Nothing for other files.
[[nodiscard]] std::optional<PictureSize> pictureSize(ByteSpan file) noexcept;

} // namespace image
} // namespace viewer
