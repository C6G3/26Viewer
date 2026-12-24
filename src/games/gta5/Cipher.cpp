// The two ciphers of GTA V's archives. "NG" was worked out by Neodymium (gta-toolkit, MIT license)
// and is described in CodeWalker's GTACrypto.cs; this is our own code for it.

#include "Cipher.hpp"

#include <bit>
#include <utility>

namespace viewer::games::gta5 {

namespace {

constexpr std::uint8_t times2(std::uint8_t value) noexcept
{
    return static_cast<std::uint8_t>((value << 1) ^ ((value & 0x80) != 0 ? 0x1B : 0));
}

constexpr std::uint8_t multiply(std::uint8_t a, unsigned b) noexcept
{
    std::uint8_t result = 0;
    for (; b != 0; b >>= 1, a = times2(a))
        if ((b & 1) != 0)
            result = static_cast<std::uint8_t>(result ^ a);
    return result;
}

using ByteTable = std::array<std::uint8_t, 256>;

/// AES's table of replacements, worked out from its definition.
constexpr ByteTable makeBox() noexcept
{
    ByteTable box{};
    box[0] = 0x63;
    std::uint8_t p = 1;
    std::uint8_t q = 1;
    do {
        p = static_cast<std::uint8_t>(p ^ times2(p));
        q = static_cast<std::uint8_t>(q ^ (q << 1));
        q = static_cast<std::uint8_t>(q ^ (q << 2));
        q = static_cast<std::uint8_t>(q ^ (q << 4));
        if ((q & 0x80) != 0)
            q ^= 0x09;
        box[p] = static_cast<std::uint8_t>(q ^ std::rotl(q, 1) ^ std::rotl(q, 2) ^ std::rotl(q, 3) ^ std::rotl(q, 4)
                                           ^ 0x63);
    } while (p != 1);
    return box;
}

constexpr ByteTable invert(const ByteTable& box) noexcept
{
    ByteTable out{};
    for (std::size_t i = 0; i < box.size(); ++i)
        out[box[i]] = static_cast<std::uint8_t>(i);
    return out;
}

constexpr ByteTable timesTable(unsigned factor) noexcept
{
    ByteTable out{};
    for (std::size_t i = 0; i < out.size(); ++i)
        out[i] = multiply(static_cast<std::uint8_t>(i), factor);
    return out;
}

constexpr ByteTable kBox = makeBox();
constexpr ByteTable kUnbox = invert(kBox);
constexpr ByteTable kTimes2 = timesTable(2);
constexpr ByteTable kTimes3 = timesTable(3);
constexpr ByteTable kTimes9 = timesTable(9);
constexpr ByteTable kTimes11 = timesTable(11);
constexpr ByteTable kTimes13 = timesTable(13);
constexpr ByteTable kTimes14 = timesTable(14);

// Which byte ends up at each place when the rows are shifted (and shifted back).
constexpr std::array<std::uint8_t, 16> kShift{0, 5, 10, 15, 4, 9, 14, 3, 8, 13, 2, 7, 12, 1, 6, 11};
constexpr std::array<std::uint8_t, 16> kUnshift{0, 13, 10, 7, 4, 1, 14, 11, 8, 5, 2, 15, 12, 9, 6, 3};

using Block = std::array<std::uint8_t, 16>;

void mixColumns(Block& s, const ByteTable& a, const ByteTable& b, const ByteTable* c, const ByteTable* d) noexcept
{
    const auto at = [](const ByteTable* table, std::uint8_t value) { return table ? (*table)[value] : value; };
    for (std::size_t column = 0; column < 16; column += 4) {
        const std::array<std::uint8_t, 4> in{s[column], s[column + 1], s[column + 2], s[column + 3]};
        for (std::size_t row = 0; row < 4; ++row)
            s[column + row] = static_cast<std::uint8_t>(a[in[row]] ^ b[in[(row + 1) % 4]] ^ at(c, in[(row + 2) % 4])
                                                        ^ at(d, in[(row + 3) % 4]));
    }
}

void addKey(Block& s, const Block& key) noexcept
{
    for (std::size_t i = 0; i < 16; ++i)
        s[i] ^= key[i];
}

} // namespace

Aes256::Aes256(const Key& key) noexcept
{
    std::array<std::array<std::uint8_t, 4>, 60> words{};
    for (std::size_t i = 0; i < 32; ++i)
        words[i / 4][i % 4] = std::to_integer<std::uint8_t>(key[i]);
    std::uint8_t constant = 1;
    for (std::size_t i = 8; i < words.size(); ++i) {
        auto word = words[i - 1];
        if (i % 8 == 0) {
            word = {static_cast<std::uint8_t>(kBox[word[1]] ^ constant), kBox[word[2]], kBox[word[3]], kBox[word[0]]};
            constant = times2(constant);
        } else if (i % 8 == 4) {
            for (auto& byte : word)
                byte = kBox[byte];
        }
        for (std::size_t j = 0; j < 4; ++j)
            words[i][j] = static_cast<std::uint8_t>(words[i - 8][j] ^ word[j]);
    }
    for (std::size_t i = 0; i < words.size(); ++i)
        for (std::size_t j = 0; j < 4; ++j)
            m_rounds[i / 4][4 * (i % 4) + j] = words[i][j];
}

void Aes256::decrypt(std::span<std::byte> data) const noexcept
{
    for (std::size_t start = 0; start + 16 <= data.size(); start += 16) {
        Block state;
        std::memcpy(state.data(), data.data() + start, 16);
        addKey(state, m_rounds[14]);
        for (std::size_t round = 14; round-- > 0;) {
            const Block before = state;
            for (std::size_t i = 0; i < 16; ++i)
                state[i] = kUnbox[before[kUnshift[i]]];
            addKey(state, m_rounds[round]);
            if (round != 0)
                mixColumns(state, kTimes14, kTimes11, &kTimes13, &kTimes9);
        }
        std::memcpy(data.data() + start, state.data(), 16);
    }
}

void Aes256::encrypt(std::span<std::byte> data) const noexcept
{
    for (std::size_t start = 0; start + 16 <= data.size(); start += 16) {
        Block state;
        std::memcpy(state.data(), data.data() + start, 16);
        addKey(state, m_rounds[0]);
        for (std::size_t round = 1; round <= 14; ++round) {
            const Block before = state;
            for (std::size_t i = 0; i < 16; ++i)
                state[i] = kBox[before[kShift[i]]];
            if (round != 14)
                mixColumns(state, kTimes2, kTimes3, nullptr, nullptr);
            addKey(state, m_rounds[round]);
        }
        std::memcpy(data.data() + start, state.data(), 16);
    }
}

void GameKeys::unlock(std::span<std::byte> data, std::string_view name, std::uint32_t length) const noexcept
{
    // Which key: a hash of the name, plus the size.
    std::uint32_t hash = 0;
    for (const char c : name) {
        const std::uint32_t mixed = 1025 * (nameTable[static_cast<std::uint8_t>(c)] + hash);
        hash = (mixed >> 6) ^ mixed;
    }
    hash = 32769 * ((9 * hash >> 11) ^ (9 * hash));
    const auto& key = ng[(hash + length + (kNgKeys - 40)) % kNgKeys];

    // Each round looks its 16 bytes up in 16 tables; every new number mixes four of the results. In
    // rounds 0, 1 and 16 these are neighbours, in the others the bytes change places as well.
    static constexpr std::array<std::uint8_t, 16> kNeighbours{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    static constexpr std::array<std::uint8_t, 16> kSpread{0, 7, 10, 13, 1, 4, 11, 14, 2, 5, 8, 15, 3, 6, 9, 12};
    for (std::size_t start = 0; start + 16 <= data.size(); start += 16) {
        std::array<std::uint32_t, 4> state;
        for (std::size_t i = 0; i < 4; ++i)
            state[i] = loadScalar<std::uint32_t>(data, start + 4 * i);
        for (std::size_t round = 0; round < kRounds; ++round) {
            const auto& table = tables[round];
            const auto& order = round < 2 || round == kRounds - 1 ? kNeighbours : kSpread;
            const auto part = [&](std::size_t i) {
                const std::size_t place = order[i];
                return table[place][state[place / 4] >> (8 * (place % 4)) & 0xFF];
            };
            std::array<std::uint32_t, 4> next;
            for (std::size_t i = 0; i < 4; ++i)
                next[i] = part(4 * i) ^ part(4 * i + 1) ^ part(4 * i + 2) ^ part(4 * i + 3) ^ key[4 * round + i];
            state = next;
        }
        for (std::size_t i = 0; i < 4; ++i)
            storeScalar(data, start + 4 * i, state[i]);
    }
}

} // namespace viewer::games::gta5
