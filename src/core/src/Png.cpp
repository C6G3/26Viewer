// Pictures as PNG files (https://www.w3.org/TR/png-3/): written and read.

#include "viewer/core/Compression.hpp"
#include "viewer/core/Image.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdlib>
#include <limits>
#include <span>
#include <string_view>

namespace viewer::image {

namespace {

constexpr std::string_view kSignature("\x89PNG\r\n\x1A\n", 8);
constexpr int kFilters = 5; ///< None, sub, up, average, Paeth.
constexpr std::uint32_t kLargest = 16384; ///< Pixels across or down, at most.

void putBigEndian(ByteBuffer& out, std::uint32_t value)
{
    for (const int shift : {24, 16, 8, 0})
        out.push_back(static_cast<std::byte>(value >> shift));
}

void putChunk(ByteBuffer& out, std::string_view type, ByteSpan data)
{
    putBigEndian(out, static_cast<std::uint32_t>(data.size()));
    const std::size_t start = out.size();
    out.append_range(asBytes(type));
    out.append_range(data);
    putBigEndian(out, compression::crc32(ByteSpan(out).subspan(start)));
}

/// Whichever of the left, upper and upper left bytes is nearest to left + up - corner.
int paeth(int left, int up, int corner) noexcept
{
    const int guess = left + up - corner;
    const int toLeft = std::abs(guess - left), toUp = std::abs(guess - up), toCorner = std::abs(guess - corner);
    if (toLeft <= toUp && toLeft <= toCorner)
        return left;
    return toUp <= toCorner ? up : corner;
}

/// What a filter expects a byte to be; only the difference is stored.
int expected(int filter, int left, int up, int corner) noexcept
{
    switch (filter) {
    case 1: return left;
    case 2: return up;
    case 3: return (left + up) / 2;
    case 4: return paeth(left, up, corner);
    default: return 0;
    }
}

// ---- Reading ----

struct Chunk {
    std::string_view type;
    ByteSpan data;
};

/// The next piece of the file. Its checksum has to be right.
Result<Chunk> nextChunk(BinaryReader& in)
{
    const auto size = in.read<std::uint32_t>();
    const auto body = in.readBytes(std::size_t{4} + size.value_or(0)); // its type and its data
    const auto checksum = in.read<std::uint32_t>();
    if (!size || !body || !checksum)
        return fail(ErrorCode::InvalidFormat, "the .png file is cut short");
    if (compression::crc32(*body) != *checksum)
        return fail(ErrorCode::InvalidFormat, "the .png file is damaged (a checksum doesn't match)");
    return Chunk{{reinterpret_cast<const char*>(body->data()), 4}, body->subspan(4)};
}

struct Header {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    unsigned depth = 0;    ///< Bits per channel.
    unsigned channels = 0; ///< 1 grey or palette, 2 grey + alpha, 3 colour, 4 colour + alpha.
    bool palette = false;
    bool interlaced = false;

    [[nodiscard]] std::size_t rowSize(std::size_t across) const noexcept { return (across * channels * depth + 7) / 8; }
};

Result<Header> readHeader(const Chunk& chunk)
{
    if (chunk.type != "IHDR" || chunk.data.size() < 13)
        return fail(ErrorCode::InvalidFormat, "the .png file has no header");
    const auto byte = [&](std::size_t at) { return std::to_integer<unsigned>(chunk.data[at]); };
    Header h;
    h.width = loadScalar<std::uint32_t>(chunk.data, 0, std::endian::big);
    h.height = loadScalar<std::uint32_t>(chunk.data, 4, std::endian::big);
    h.depth = byte(8);
    const unsigned kind = byte(9);
    h.palette = kind == 3;
    h.interlaced = byte(12) == 1;
    switch (kind) {
    case 0:
    case 3: h.channels = 1; break;
    case 2: h.channels = 3; break;
    case 4: h.channels = 2; break;
    case 6: h.channels = 4; break;
    default: break;
    }
    const bool depthFits = h.depth == 8 || (h.depth == 16 && !h.palette)
                           || (h.channels == 1 && (h.depth == 1 || h.depth == 2 || h.depth == 4));
    if (h.width == 0 || h.height == 0 || h.channels == 0 || !depthFits)
        return fail(ErrorCode::InvalidFormat, "the .png file's header makes no sense");
    if (h.width > kLargest || h.height > kLargest)
        return fail(ErrorCode::Unsupported, "the picture is {}x{}; at most {}x{} can be read", h.width, h.height,
                    kLargest, kLargest);
    return h;
}

/// Which pixels a run of rows holds: every `across`-th one from `left`, in every
/// `down`-th row from `top`. An interlaced file holds the picture in seven such
/// runs, coarse ones first.
struct Pass {
    std::uint32_t left, top, across, down;

    [[nodiscard]] std::uint32_t width(const Header& h) const noexcept
    {
        return h.width > left ? (h.width - left - 1) / across + 1 : 0;
    }
    [[nodiscard]] std::uint32_t height(const Header& h) const noexcept
    {
        return h.height > top ? (h.height - top - 1) / down + 1 : 0;
    }
    /// Its rows' bytes, each row with its filter in front.
    [[nodiscard]] std::size_t size(const Header& h) const noexcept
    {
        return width(h) == 0 ? 0 : height(h) * (1 + h.rowSize(width(h)));
    }
};
constexpr Pass kWhole[] = {{0, 0, 1, 1}};
constexpr Pass kInterlaced[] = {{0, 0, 8, 8}, {4, 0, 8, 8}, {0, 4, 4, 8}, {2, 0, 4, 4},
                                {0, 2, 2, 4}, {1, 0, 2, 2}, {0, 1, 1, 2}};

/// Turns stored channel values into RGBA.
struct Colours {
    const Header& header;
    ByteSpan palette;     ///< Red, green and blue of each colour.
    ByteSpan transparent; ///< The palette's alpha values, or the one colour that is see-through (16 bits a channel).

    [[nodiscard]] unsigned stored(std::span<const std::uint8_t> row, std::size_t index) const noexcept
    {
        if (header.depth == 8)
            return row[index];
        if (header.depth == 16)
            return row[index * 2] * 256u + row[index * 2 + 1];
        const std::size_t perByte = 8 / header.depth;
        const auto shift = static_cast<unsigned>(perByte - 1 - index % perByte) * header.depth;
        return (row[index / perByte] >> shift) & ((1u << header.depth) - 1);
    }

    /// Pixel `x` of a row, into the four bytes at `out`. False: there is no such colour in the palette.
    [[nodiscard]] bool pixel(std::span<const std::uint8_t> row, std::size_t x, std::uint8_t* out) const noexcept
    {
        if (header.palette) {
            const std::size_t colour = stored(row, x);
            if (colour * 3 + 3 > palette.size())
                return false;
            for (std::size_t c = 0; c < 3; ++c)
                out[c] = std::to_integer<std::uint8_t>(palette[colour * 3 + c]);
            out[3] = colour < transparent.size() ? std::to_integer<std::uint8_t>(transparent[colour]) : 255;
            return true;
        }
        const std::size_t colours = header.channels < 3 ? 1 : 3;
        const unsigned most = (1u << header.depth) - 1;
        bool keyed = transparent.size() >= colours * 2 && header.channels == colours;
        std::array<std::uint8_t, 4> channels{0, 0, 0, 255};
        for (std::size_t c = 0; c < header.channels; ++c) {
            const unsigned value = stored(row, x * header.channels + c);
            const auto byte = static_cast<std::uint8_t>((value * 255 + most / 2) / most);
            if (c < colours) {
                channels[c] = byte;
                keyed = keyed && value == loadScalar<std::uint16_t>(transparent, c * 2, std::endian::big);
            } else {
                channels[3] = byte;
            }
        }
        for (std::size_t c = 0; c < 3; ++c)
            out[c] = channels[colours == 1 ? 0 : c];
        out[3] = keyed ? 0 : channels[3];
        return true;
    }
};

} // namespace

Result<ByteBuffer> encodePng(const Image& image)
{
    const std::size_t width = image.width, height = image.height;
    if (width == 0 || height == 0 || image.rgba.size() < width * height * 4)
        return fail(ErrorCode::InvalidFormat, "the picture is empty");
    bool solid = true;
    for (std::size_t at = 3; at < width * height * 4 && solid; at += 4)
        solid = image.rgba[at] == 255;
    const std::size_t channels = solid ? 3 : 4;

    // Each row starts with the filter that leaves the smallest differences.
    ByteBuffer rows;
    rows.reserve(height * (1 + width * channels));
    const std::vector<std::uint8_t> blank(width * channels, 0);
    std::vector<std::uint8_t> above = blank, row = blank;
    std::array<std::vector<std::uint8_t>, kFilters> filtered;
    filtered.fill(blank);
    for (std::size_t y = 0; y < height; ++y) {
        for (std::size_t x = 0; x < width; ++x)
            for (std::size_t c = 0; c < channels; ++c)
                row[x * channels + c] = image.rgba[(y * width + x) * 4 + c];
        std::size_t best = 0;
        std::uint64_t bestCost = std::numeric_limits<std::uint64_t>::max();
        for (std::size_t filter = 0; filter < filtered.size(); ++filter) {
            std::uint64_t cost = 0;
            for (std::size_t i = 0; i < row.size(); ++i) {
                const int left = i >= channels ? row[i - channels] : 0;
                const int corner = i >= channels ? above[i - channels] : 0;
                const auto difference =
                    static_cast<std::uint8_t>(row[i] - expected(static_cast<int>(filter), left, above[i], corner));
                filtered[filter][i] = difference;
                cost += static_cast<std::uint64_t>(std::abs(std::bit_cast<std::int8_t>(difference)));
            }
            if (cost < bestCost) {
                bestCost = cost;
                best = filter;
            }
        }
        rows.push_back(static_cast<std::byte>(best));
        rows.append_range(std::as_bytes(std::span(filtered[best])));
        std::swap(above, row);
    }
    auto packed = compression::deflateZlib(rows, 6);
    if (!packed)
        return std::unexpected(packed.error());

    ByteBuffer out;
    out.append_range(asBytes(kSignature));
    ByteBuffer header;
    putBigEndian(header, image.width);
    putBigEndian(header, image.height);
    for (const int value : {8, solid ? 2 : 6, 0, 0, 0}) // 8 bits per channel; colour, with or without alpha
        header.push_back(static_cast<std::byte>(value));
    putChunk(out, "IHDR", header);
    putChunk(out, "IDAT", *packed);
    putChunk(out, "IEND", {});
    return out;
}

Result<Image> decodePng(ByteSpan file)
{
    BinaryReader in(file, std::endian::big);
    const auto signature = in.readBytes(kSignature.size());
    if (!signature || !std::ranges::equal(*signature, asBytes(kSignature)))
        return fail(ErrorCode::InvalidFormat, "this isn't a .png file");
    const auto first = nextChunk(in);
    if (!first)
        return std::unexpected(first.error());
    const auto header = readHeader(*first);
    if (!header)
        return std::unexpected(header.error());
    ByteSpan palette, transparent;
    ByteBuffer packed;
    for (;;) {
        const auto chunk = nextChunk(in);
        if (!chunk)
            return std::unexpected(chunk.error());
        if (chunk->type == "IEND")
            break;
        if (chunk->type == "PLTE")
            palette = chunk->data;
        else if (chunk->type == "tRNS")
            transparent = chunk->data;
        else if (chunk->type == "IDAT")
            packed.append_range(chunk->data);
    }

    const std::span<const Pass> passes = header->interlaced ? std::span<const Pass>(kInterlaced) : kWhole;
    std::size_t size = 0;
    for (const Pass& pass : passes)
        size += pass.size(*header);
    const auto rows = compression::inflateZlib(packed, size);
    if (!rows)
        return fail(ErrorCode::InvalidFormat, "the .png file is damaged ({})", rows.error().message);

    Image image{header->width, header->height, {}, "PNG", 1, 1};
    image.rgba.resize(std::size_t{image.width} * image.height * 4);
    const Colours colours{*header, palette, transparent};
    const std::size_t step = std::max<std::size_t>(1, header->channels * header->depth / 8); // to the byte on the left
    std::size_t at = 0;
    for (const Pass& pass : passes) {
        const std::uint32_t width = pass.width(*header), height = width == 0 ? 0 : pass.height(*header);
        std::vector<std::uint8_t> above(header->rowSize(width), 0), row = above;
        for (std::uint32_t y = 0; y < height; ++y) {
            const int filter = std::to_integer<int>((*rows)[at++]);
            if (filter >= kFilters)
                return fail(ErrorCode::InvalidFormat, "the .png file is damaged (row {} has no known filter)", y);
            for (std::size_t i = 0; i < row.size(); ++i) {
                const int left = i >= step ? row[i - step] : 0;
                const int corner = i >= step ? above[i - step] : 0;
                row[i] = static_cast<std::uint8_t>(std::to_integer<int>((*rows)[at++])
                                                   + expected(filter, left, above[i], corner));
            }
            for (std::uint32_t x = 0; x < width; ++x) {
                const std::size_t pixel = std::size_t{pass.top + y * pass.down} * image.width + pass.left
                                          + std::size_t{x} * pass.across;
                if (!colours.pixel(row, x, image.rgba.data() + pixel * 4))
                    return fail(ErrorCode::InvalidFormat, "the .png file is damaged (a colour isn't in its palette)");
            }
            std::swap(above, row);
        }
    }
    return image;
}

} // namespace viewer::image
