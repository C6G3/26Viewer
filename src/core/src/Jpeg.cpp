// Pictures as JPEG files, read with libjpeg-turbo; and picture files of a kind that isn't known beforehand.

#include "viewer/core/Image.hpp"

#include <algorithm>
#include <csetjmp>
#include <cstdio> // jpeglib.h needs it, but doesn't include it
#include <cstdlib>
#include <cstring>
#include <span>

#include <jpeglib.h>

namespace viewer::image {

namespace {

constexpr std::uint32_t kLargest = 16384; ///< Pixels across or down, at most.
constexpr unsigned char kPngStart[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};

bool isPng(ByteSpan file) noexcept
{
    return file.size() >= sizeof kPngStart && std::memcmp(file.data(), kPngStart, sizeof kPngStart) == 0;
}

bool isJpeg(ByteSpan file) noexcept
{
    return file.size() >= 3 && loadScalar<std::uint16_t>(file, 0) == 0xD8FF && file[2] == std::byte{0xFF};
}

/// The library reports a problem by calling a function that must not come back.
struct Problems {
    jpeg_error_mgr handler{}; // first: the library only knows this part
    std::jmp_buf back;
    char message[JMSG_LENGTH_MAX] = "";
};

[[noreturn]] void onProblem(j_common_ptr info)
{
    auto* problems = reinterpret_cast<Problems*>(info->err);
    info->err->format_message(info, problems->message);
    std::longjmp(problems->back, 1);
}

void onMessage(j_common_ptr) {} // warnings: the picture is shown as far as it goes

/// Decodes `file` into `out`, or fails with a message in `problems`. A problem jumps back to the top of this function,
/// so nothing in it may need cleaning up but `info`.
bool readInto(jpeg_decompress_struct& info, Problems& problems, ByteSpan file, Image& out)
{
    if (setjmp(problems.back) != 0)
        return false;
    jpeg_create_decompress(&info);
    jpeg_mem_src(&info, reinterpret_cast<const unsigned char*>(file.data()), static_cast<unsigned long>(file.size()));
    jpeg_read_header(&info, TRUE);
    if (info.image_width > kLargest || info.image_height > kLargest) {
        std::snprintf(problems.message, sizeof problems.message, "the picture is %ux%u, larger than can be read",
                      info.image_width, info.image_height);
        return false;
    }
    info.out_color_space = JCS_EXT_RGBA;
    jpeg_start_decompress(&info);
    out.width = info.output_width;
    out.height = info.output_height;
    out.rgba.resize(std::size_t{out.width} * out.height * 4);
    while (info.output_scanline < info.output_height) {
        JSAMPROW row = out.rgba.data() + std::size_t{info.output_scanline} * out.width * 4;
        jpeg_read_scanlines(&info, &row, 1);
    }
    jpeg_finish_decompress(&info);
    return true;
}

/// The size in the first frame header of a JPEG file.
std::optional<PictureSize> jpegSize(ByteSpan file)
{
    std::size_t at = 2;
    while (at + 9 <= file.size()) {
        if (file[at] != std::byte{0xFF})
            return std::nullopt;
        const auto marker = std::to_integer<unsigned>(file[at + 1]);
        if (marker == 0xFF) { // padding
            ++at;
            continue;
        }
        // Frame headers are C0 to CF, but for tables (C4), reserved (C8) and arithmetic settings (CC).
        if (marker >= 0xC0 && marker <= 0xCF && marker != 0xC4 && marker != 0xC8 && marker != 0xCC)
            return PictureSize{loadScalar<std::uint16_t>(file, at + 7, std::endian::big),
                               loadScalar<std::uint16_t>(file, at + 5, std::endian::big)};
        at += 2 + std::size_t{loadScalar<std::uint16_t>(file, at + 2, std::endian::big)};
    }
    return std::nullopt;
}

} // namespace

Result<Image> decodeJpeg(ByteSpan file)
{
    if (!isJpeg(file))
        return fail(ErrorCode::InvalidFormat, "this isn't a .jpg file");
    Problems problems;
    jpeg_decompress_struct info{};
    info.err = jpeg_std_error(&problems.handler);
    problems.handler.error_exit = onProblem;
    problems.handler.output_message = onMessage;
    Image image;
    const bool ok = readInto(info, problems, file, image);
    jpeg_destroy_decompress(&info);
    if (!ok)
        return fail(ErrorCode::InvalidFormat, "the .jpg file can't be read: {}", problems.message);
    image.format = "JPEG";
    return image;
}

namespace {

/// Compresses rows of r, g, b into `out`, which the library makes. As readInto(): nothing in it may need cleaning up.
bool writeInto(jpeg_compress_struct& info, Problems& problems, const std::vector<std::uint8_t>& rgb, const Image& image,
               int quality, unsigned char** out, unsigned long* size)
{
    if (setjmp(problems.back) != 0)
        return false;
    jpeg_create_compress(&info);
    jpeg_mem_dest(&info, out, size);
    info.image_width = image.width;
    info.image_height = image.height;
    info.input_components = 3;
    info.in_color_space = JCS_RGB;
    jpeg_set_defaults(&info);
    jpeg_set_quality(&info, quality, TRUE);
    info.comp_info[0].h_samp_factor = info.comp_info[0].v_samp_factor = 1; // colours as sharp as the rest
    jpeg_start_compress(&info, TRUE);
    while (info.next_scanline < info.image_height) {
        JSAMPROW row = const_cast<JSAMPROW>(rgb.data() + std::size_t{info.next_scanline} * image.width * 3);
        jpeg_write_scanlines(&info, &row, 1);
    }
    jpeg_finish_compress(&info);
    return true;
}

bool isWhole(const Image& image) noexcept
{
    return image.width > 0 && image.height > 0 && image.rgba.size() >= std::size_t{image.width} * image.height * 4;
}

} // namespace

Result<ByteBuffer> encodeJpeg(const Image& image, int quality)
{
    if (!isWhole(image) || image.width > kLargest || image.height > kLargest)
        return fail(ErrorCode::InvalidFormat, "a picture of {}x{} can't be written as .jpg", image.width, image.height);
    std::vector<std::uint8_t> rgb;
    const std::size_t pixels = std::size_t{image.width} * image.height;
    rgb.reserve(pixels * 3);
    for (std::size_t i = 0; i < pixels; ++i) {
        const unsigned alpha = image.rgba[4 * i + 3];
        for (std::size_t c = 0; c < 3; ++c)
            rgb.push_back(static_cast<std::uint8_t>((image.rgba[4 * i + c] * alpha + 255u * (255u - alpha) + 127u) / 255u));
    }
    Problems problems;
    jpeg_compress_struct info{};
    info.err = jpeg_std_error(&problems.handler);
    problems.handler.error_exit = onProblem;
    problems.handler.output_message = onMessage;
    unsigned char* made = nullptr;
    unsigned long size = 0;
    const bool ok = writeInto(info, problems, rgb, image, quality, &made, &size);
    jpeg_destroy_compress(&info);
    ByteBuffer out;
    if (ok)
        out.append_range(std::as_bytes(std::span(made, size)));
    std::free(made);
    if (!ok)
        return fail(ErrorCode::Io, "the .jpg file can't be written: {}", problems.message);
    return out;
}

ByteBuffer encodeBmp(const Image& image)
{
    if (!isWhole(image))
        return {};
    bool solid = true;
    for (std::size_t i = 3; i < image.rgba.size() && solid; i += 4)
        solid = image.rgba[i] == 255;
    const std::size_t header = solid ? 54 : 122, bytes = solid ? 3 : 4; // (transparency needs the fourth version of the header)
    const std::size_t row = (image.width * bytes + 3) / 4 * 4;
    ByteBuffer out(header + row * image.height);
    storeScalar(out, 0, std::uint16_t{0x4D42});
    storeScalar(out, 2, static_cast<std::uint32_t>(out.size()));
    storeScalar(out, 10, static_cast<std::uint32_t>(header));
    storeScalar(out, 14, static_cast<std::uint32_t>(header - 14));
    storeScalar(out, 18, static_cast<std::int32_t>(image.width));
    storeScalar(out, 22, static_cast<std::int32_t>(image.height));
    storeScalar(out, 26, std::uint16_t{1});
    storeScalar(out, 28, static_cast<std::uint16_t>(bytes * 8));
    storeScalar(out, 34, static_cast<std::uint32_t>(row * image.height));
    storeScalar(out, 38, std::int32_t{3780}); // 96 pixels per inch
    storeScalar(out, 42, std::int32_t{3780});
    if (!solid) {
        storeScalar(out, 30, std::uint32_t{3}); // where each colour is
        storeScalar(out, 54, std::uint32_t{0x00FF0000});
        storeScalar(out, 58, std::uint32_t{0x0000FF00});
        storeScalar(out, 62, std::uint32_t{0x000000FF});
        storeScalar(out, 66, std::uint32_t{0xFF000000});
        storeScalar(out, 70, std::uint32_t{0x73524742}); // sRGB
    }
    for (std::uint32_t y = 0; y < image.height; ++y) { // from the bottom up
        std::size_t at = header + row * (image.height - 1 - y);
        for (std::uint32_t x = 0; x < image.width; ++x) {
            const std::uint8_t* pixel = image.rgba.data() + (std::size_t{y} * image.width + x) * 4;
            for (const std::size_t c : {2, 1, 0, 3})
                if (c < bytes)
                    out[at++] = std::byte{pixel[c]};
        }
    }
    return out;
}

std::optional<PictureSize> pictureSize(ByteSpan file) noexcept
{
    std::optional<PictureSize> size;
    if (isPng(file) && file.size() >= 24)
        size = {loadScalar<std::uint32_t>(file, 16, std::endian::big), loadScalar<std::uint32_t>(file, 20, std::endian::big)};
    else if (isJpeg(file))
        size = jpegSize(file);
    if (size && (size->width == 0 || size->height == 0 || size->width > kLargest || size->height > kLargest))
        return std::nullopt;
    return size;
}

Result<Image> decodePicture(ByteSpan file)
{
    if (isPng(file))
        return decodePng(file);
    if (isJpeg(file))
        return decodeJpeg(file);
    return fail(ErrorCode::Unsupported, "only .png and .jpg pictures can be read here");
}

Result<Surfaces> pictureSurfaces(ByteSpan file)
{
    auto image = decodePicture(file);
    if (!image)
        return std::unexpected(image.error());
    const ByteSpan pixels = std::as_bytes(std::span(image->rgba));
    return Surfaces{PixelFormat::A8B8G8R8, image->width, image->height, 1, 1, ByteBuffer(pixels.begin(), pixels.end())};
}

} // namespace viewer::image
