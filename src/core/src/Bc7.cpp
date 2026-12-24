// BC7: 4x4 pixels in 16 bytes, one of eight layouts per block (Direct3D 11's "BC7 format" page). The tables
// of how a block is divided were taken from bcdec by Sergii Kudlai (MIT / public domain).

#include "Bc7.hpp"

#include <algorithm>
#include <utility>

namespace viewer::image {

namespace {

/// Blocks in two parts: bit i says which part pixel i belongs to.
constexpr std::array<std::uint16_t, 64> kTwoParts{
    0xCCCC, 0x8888, 0xEEEE, 0xECC8, 0xC880, 0xFEEC, 0xFEC8, 0xEC80, 0xC800, 0xFFEC, 0xFE80, 0xE800,
    0xFFE8, 0xFF00, 0xFFF0, 0xF000, 0xF710, 0x008E, 0x7100, 0x08CE, 0x008C, 0x7310, 0x3100, 0x8CCE,
    0x088C, 0x3110, 0x6666, 0x366C, 0x17E8, 0x0FF0, 0x718E, 0x399C, 0xAAAA, 0xF0F0, 0x5A5A, 0x33CC,
    0x3C3C, 0x55AA, 0x9696, 0xA55A, 0x73CE, 0x13C8, 0x324C, 0x3BDC, 0x6996, 0xC33C, 0x9966, 0x0660,
    0x0272, 0x04E4, 0x4E40, 0x2720, 0xC936, 0x936C, 0x39C6, 0x639C, 0x9336, 0x9CC6, 0x817E, 0xE718,
    0xCCF0, 0x0FCC, 0x7744, 0xEE22,
};
/// Blocks in three parts: two bits per pixel.
constexpr std::array<std::uint32_t, 64> kThreeParts{
    0xAA685050, 0x6A5A5040, 0x5A5A4200, 0x5450A0A8, 0xA5A50000, 0xA0A05050, 0x5555A0A0, 0x5A5A5050,
    0xAA550000, 0xAA555500, 0xAAAA5500, 0x90909090, 0x94949494, 0xA4A4A4A4, 0xA9A59450, 0x2A0A4250,
    0xA5945040, 0x0A425054, 0xA5A5A500, 0x55A0A0A0, 0xA8A85454, 0x6A6A4040, 0xA4A45000, 0x1A1A0500,
    0x0050A4A4, 0xAAA59090, 0x14696914, 0x69691400, 0xA08585A0, 0xAA821414, 0x50A4A450, 0x6A5A0200,
    0xA9A58000, 0x5090A0A8, 0xA8A09050, 0x24242424, 0x00AA5500, 0x24924924, 0x24499224, 0x50A50A50,
    0x500AA550, 0xAAAA4444, 0x66660000, 0xA5A0A5A0, 0x50A050A0, 0x69286928, 0x44AAAA44, 0x66666600,
    0xAA444444, 0x54A854A8, 0x95809580, 0x96969600, 0xA85454A8, 0x80959580, 0xAA141414, 0x96960000,
    0xAAAA1414, 0xA05050A0, 0xA0A5A5A0, 0x96000000, 0x40804080, 0xA9A8A9A8, 0xAAAAAA44, 0x2A4A5254,
};
/// The first pixel of each part has one bit less. In the first part that is pixel 0, in the others:
constexpr std::array<std::uint8_t, 64> kSecondOfTwo{
    15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15,
    15, 2, 8, 2, 2, 8, 8, 15, 2, 8, 2, 2, 8, 8, 2, 2,
    15, 15, 6, 8, 2, 8, 15, 15, 2, 8, 2, 2, 2, 15, 15, 6,
    6, 2, 6, 8, 15, 15, 2, 2, 15, 15, 15, 15, 15, 2, 2, 15,
};
constexpr std::array<std::uint8_t, 64> kSecondOfThree{
    3, 3, 15, 15, 8, 3, 15, 15, 8, 8, 6, 6, 6, 5, 3, 3,
    3, 3, 8, 15, 3, 3, 6, 10, 5, 8, 8, 6, 8, 5, 15, 15,
    8, 15, 3, 5, 6, 10, 8, 15, 15, 3, 15, 5, 15, 15, 15, 15,
    3, 15, 5, 5, 5, 8, 5, 10, 5, 10, 8, 13, 15, 12, 3, 3,
};
constexpr std::array<std::uint8_t, 64> kThirdOfThree{
    15, 8, 8, 3, 15, 15, 3, 8, 15, 15, 15, 15, 15, 15, 15, 8,
    15, 8, 15, 3, 15, 8, 15, 8, 3, 15, 6, 10, 15, 15, 10, 8,
    15, 3, 15, 10, 10, 8, 9, 10, 6, 15, 8, 15, 3, 6, 6, 8,
    15, 3, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 3, 15, 15, 8,
};

struct Mode {
    std::uint8_t parts, partitionBits, rotationBits, selectionBits, colourBits, alphaBits, ownExtraBit, sharedExtraBit,
        indexBits, secondIndexBits;
};
constexpr std::array<Mode, 8> kModes{{
    {3, 4, 0, 0, 4, 0, 1, 0, 3, 0},
    {2, 6, 0, 0, 6, 0, 0, 1, 3, 0},
    {3, 6, 0, 0, 5, 0, 0, 0, 2, 0},
    {2, 6, 0, 0, 7, 0, 1, 0, 2, 0},
    {1, 0, 2, 1, 5, 6, 0, 0, 2, 3},
    {1, 0, 2, 0, 7, 8, 0, 0, 2, 2},
    {1, 0, 0, 0, 7, 7, 1, 0, 4, 0},
    {2, 6, 0, 0, 5, 5, 1, 0, 2, 0},
}};

constexpr std::array<std::uint8_t, 4> kWeights2{0, 21, 43, 64};
constexpr std::array<std::uint8_t, 8> kWeights3{0, 9, 18, 27, 37, 46, 55, 64};
constexpr std::array<std::uint8_t, 16> kWeights4{0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};

/// Reads the block's 128 bits, the lowest first.
class Bits {
public:
    explicit Bits(ByteSpan block) noexcept
        : m_low(loadScalar<std::uint64_t>(block, 0)), m_high(loadScalar<std::uint64_t>(block, 8))
    {
    }
    std::uint32_t take(unsigned count) noexcept
    {
        if (count == 0)
            return 0;
        const auto value = static_cast<std::uint32_t>(m_low & ((std::uint64_t{1} << count) - 1));
        m_low = m_low >> count | m_high << (64 - count);
        m_high >>= count;
        return value;
    }

private:
    std::uint64_t m_low;
    std::uint64_t m_high;
};

std::uint32_t weight(unsigned bits, std::uint32_t index) noexcept
{
    return bits == 2 ? kWeights2[index] : bits == 3 ? kWeights3[index] : kWeights4[index];
}

std::uint8_t mix(std::uint32_t a, std::uint32_t b, std::uint32_t w) noexcept
{
    return static_cast<std::uint8_t>(((64 - w) * a + w * b + 32) >> 6);
}

} // namespace

void decodeBc7Block(ByteSpan block, std::array<std::array<std::uint8_t, 4>, 16>& out) noexcept
{
    Bits bits(block);
    std::size_t number = 0;
    while (number < kModes.size() && bits.take(1) == 0)
        ++number;
    if (number == kModes.size()) { // not a valid block: see-through black, as Direct3D does
        out.fill({});
        return;
    }
    const Mode& mode = kModes[number];
    const std::uint32_t partition = bits.take(mode.partitionBits);
    const std::uint32_t rotation = bits.take(mode.rotationBits);
    const bool swapIndices = bits.take(mode.selectionBits) != 0;

    // Two colours per part; the pixels lie between them.
    const std::size_t ends = std::size_t{2} * mode.parts;
    std::array<std::array<std::uint32_t, 4>, 6> colour{};
    for (std::size_t channel = 0; channel < 4; ++channel)
        for (std::size_t e = 0; e < ends; ++e)
            colour[e][channel] = bits.take(channel < 3 ? mode.colourBits : mode.alphaBits);
    unsigned colourBits = mode.colourBits;
    unsigned alphaBits = mode.alphaBits;
    if (mode.ownExtraBit != 0 || mode.sharedExtraBit != 0) {
        std::uint32_t extra = 0;
        for (std::size_t e = 0; e < ends; ++e) {
            if (mode.ownExtraBit != 0 || e % 2 == 0)
                extra = bits.take(1);
            for (auto& value : colour[e])
                value = value << 1 | extra;
        }
        ++colourBits;
        if (alphaBits != 0)
            ++alphaBits;
    }
    for (std::size_t e = 0; e < ends; ++e) {
        for (std::size_t channel = 0; channel < 4; ++channel) {
            const unsigned used = channel < 3 ? colourBits : alphaBits;
            auto& value = colour[e][channel];
            value = used == 0 ? 255 : (value << (8 - used) | value >> (2 * used - 8)) & 0xFF;
        }
    }

    const auto partOf = [&](std::size_t pixel) -> std::size_t {
        if (mode.parts == 2)
            return kTwoParts[partition] >> pixel & 1;
        return mode.parts == 3 ? kThreeParts[partition] >> (2 * pixel) & 3 : 0;
    };
    const auto isFirst = [&](std::size_t pixel) {
        return pixel == 0 || (mode.parts == 2 && pixel == kSecondOfTwo[partition])
               || (mode.parts == 3 && (pixel == kSecondOfThree[partition] || pixel == kThirdOfThree[partition]));
    };
    std::array<std::uint32_t, 16> first{};
    std::array<std::uint32_t, 16> second{};
    for (std::size_t i = 0; i < 16; ++i)
        first[i] = bits.take(mode.indexBits - (isFirst(i) ? 1u : 0u));
    if (mode.secondIndexBits != 0)
        for (std::size_t i = 0; i < 16; ++i)
            second[i] = bits.take(mode.secondIndexBits - (i == 0 ? 1u : 0u));

    for (std::size_t i = 0; i < 16; ++i) {
        const std::size_t part = 2 * partOf(i);
        std::uint32_t colourWeight = weight(mode.indexBits, first[i]);
        std::uint32_t alphaWeight = colourWeight;
        if (mode.secondIndexBits != 0) {
            alphaWeight = weight(mode.secondIndexBits, second[i]);
            if (swapIndices)
                std::swap(colourWeight, alphaWeight);
        }
        for (std::size_t channel = 0; channel < 4; ++channel)
            out[i][channel] = mix(colour[part][channel], colour[part + 1][channel], channel < 3 ? colourWeight : alphaWeight);
        if (rotation != 0)
            std::swap(out[i][3], out[i][rotation - 1]);
    }
}

} // namespace viewer::image
