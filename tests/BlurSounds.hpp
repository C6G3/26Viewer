#pragma once

// Small sound graphs, banks and archives like those of Blur, made here for the tests of what plays which sound.

#include "TestUtil.hpp"

#include "BafBank.hpp"
#include "PakArchive.hpp"
#include "PakWriter.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace test {

using namespace viewer;
using namespace viewer::games::blur;

inline std::string textOf(ByteSpan data) { return {reinterpret_cast<const char*>(data.data()), data.size()}; }

inline ByteBuffer bytesOfText(std::string_view text)
{
    const ByteSpan bytes = asBytes(text);
    return {bytes.begin(), bytes.end()};
}

/// Puts a sound graph together, part by part. Every part gets the next number.
class GraphMaker {
public:
    GraphMaker()
    {
        m_out.put("JBOA");
        m_out.put<std::uint16_t>(11);
        m_out.put<std::uint16_t>(2);
        m_out.put<std::uint32_t>(0);
        text("Test");
        m_out.put<std::uint32_t>(0);
        m_out.put<std::uint32_t>(6);
    }
    std::uint16_t variable(std::string_view name)
    {
        part(0x14, name);
        m_out.put(0.0f);
        return m_count++;
    }
    /// `type` 0x3C: a stereo sound that plays once, 0x3F: a mono loop.
    std::uint16_t player(std::uint32_t type, std::string_view name, std::string_view bank, std::string_view sound, std::uint16_t atItsEnd = 0xFFFF)
    {
        part(type, name);
        text(bank);
        text(sound);
        for (int i = 0; i < (type == 0x3F ? 5 : 4); ++i)
            fixed(0);
        link(atItsEnd);
        m_out.put<std::uint32_t>(0);
        return m_count++;
    }
    /// Draws one of `count` numbers.
    std::uint16_t selector(std::string_view name, std::uint16_t count)
    {
        part(0x21, name);
        fixed(0);
        m_out.put<std::uint32_t>(count);
        for (std::uint16_t i = 0; i < count; ++i)
            for (const float value : {static_cast<float>(i), 1.0f, 0.0f, 1.0f})
                fixed(value);
        return m_count++;
    }
    std::uint16_t mixer(std::string_view name, const std::vector<std::uint16_t>& from)
    {
        part(0x49, name);
        fixed(0);
        fixed(1);
        m_out.put<std::uint16_t>(0);
        m_out.put(static_cast<std::uint16_t>(from.size()));
        for (const std::uint16_t one : from) {
            for (int i = 0; i < 2; ++i)
                fixed(0);
            for (int i = 0; i < 2; ++i) {
                link(0xFFFF);
                m_out.put<std::uint32_t>(0);
                fixed(0);
            }
            for (int i = 0; i < 2; ++i)
                fixed(1);
            link(one, 19);
        }
        return m_count++;
    }
    std::uint16_t script(std::string_view name, const std::vector<std::uint32_t>& words)
    {
        part(0xBD, name);
        m_out.put(static_cast<std::uint32_t>(words.size()));
        for (const std::uint32_t word : words)
            m_out.put(word);
        return m_count++;
    }
    [[nodiscard]] std::uint16_t next() const noexcept { return m_count; }
    ByteBuffer finish()
    {
        m_out.patch<std::uint32_t>(0x10, m_count);
        m_out.patch<std::uint32_t>(8, static_cast<std::uint32_t>(m_out.bytes.size()));
        m_out.put(m_pool);
        return std::move(m_out.bytes);
    }

private:
    void part(std::uint32_t type, std::string_view name)
    {
        m_out.put(type);
        text(name);
    }
    void text(std::string_view words)
    {
        m_out.put(static_cast<std::uint32_t>(m_pool.size()));
        m_pool.append(words).push_back('\0');
    }
    void link(std::uint16_t part, std::uint16_t port = 0)
    {
        m_out.put(part);
        m_out.put(port);
    }
    void fixed(float value)
    {
        link(0xFFFF);
        m_out.put(value);
    }

    Writer m_out;
    std::string m_pool;
    std::uint16_t m_count = 0;
};

inline std::uint32_t real(float value) { return std::bit_cast<std::uint32_t>(value); }
inline std::uint32_t part(std::uint32_t number) { return number << 16; }

inline const std::vector<std::string> kSongs{"First", "Second", "Third", "Fourth"};

/// What plays the music: one of four songs is drawn by lot (as the game does it), or they come one after the other in an order
/// of their own.
inline ByteBuffer musicGraph(bool isInOrder)
{
    GraphMaker graph;
    const std::uint16_t index = graph.variable("Index");
    const std::uint16_t ended = 1 + 4 + 1 + 1; // the script behind the songs, the draw and the mixer
    std::vector<std::uint16_t> songs;
    for (std::size_t i = 0; i < kSongs.size(); ++i)
        songs.push_back(graph.player(0x3C, std::format("Song{:02}", i), "Music", kSongs[i], ended));
    const std::uint16_t draw = graph.selector("Draw", 4);
    graph.mixer("Mixer", songs);
    const std::uint16_t play = ended + 1;
    REQUIRE(graph.next() == ended);
    graph.script("Next", {0x1000, part(draw), 0, 0x1200, part(play), 0x1202});
    const std::vector<std::size_t> order = isInOrder ? std::vector<std::size_t>{2, 0, 3, 1} : std::vector<std::size_t>{0, 1, 2, 3};
    const std::uint32_t caseSize = isInOrder ? 8 : 4;
    std::vector<std::uint32_t> words;
    for (std::uint32_t i = 0; i < 4; ++i)
        for (const std::uint32_t word : {0x1317u, part(isInOrder ? index : draw), real(static_cast<float>(i)), 0x1101u, 21 + caseSize * i})
            words.push_back(word);
    words.push_back(0x1202);
    for (std::size_t i = 0; i < 4; ++i) {
        for (const std::uint32_t word : {0x1000u, part(songs[order[i]]), 0u})
            words.push_back(word);
        if (isInOrder)
            for (const std::uint32_t word : {0x1004u, real(static_cast<float>((i + 1) % 4)), 0x1002u, part(index)})
                words.push_back(word);
        words.push_back(0x1202);
    }
    REQUIRE(graph.script("Play", words) == play);
    words.clear();
    for (const std::uint16_t song : songs)
        for (const std::uint32_t word : {0x1000u, part(song), 1u})
            words.push_back(word);
    words.push_back(0x1202);
    graph.script("Stop", words);
    return graph.finish();
}

/// A bank with these sounds, a tenth of a second each.
inline ByteBuffer bank(std::string_view name, const std::vector<std::string>& sounds, std::uint16_t channels = 2, bool isLooped = false)
{
    Writer empty;
    empty.put("BANK");
    empty.put<std::uint32_t>(0x34);
    empty.put<std::uint32_t>(4);
    empty.put<std::uint32_t>(0);
    empty.put<std::uint16_t>(0);
    empty.put(name);
    empty.bytes.resize(0x34);
    BankChange change;
    for (const std::string& sound : sounds) {
        PackedSound packed = BafFormat().pack({48'000, channels, std::vector<std::int16_t>(4'800u * channels, 1'000)}, nullptr);
        packed.isLooped = isLooped;
        change.additions.push_back({sound, std::move(packed)});
    }
    return BafFormat().rebuild(empty.bytes, change).value();
}

using Files = std::map<std::string, ByteBuffer>;

inline void writeFiles(const std::filesystem::path& folder, const Files& files)
{
    for (const auto& [path, data] : files)
        REQUIRE(writeFile(folder / path, data));
}

inline void writeArchive(const std::filesystem::path& path, const Files& files)
{
    std::vector<PakSource> sources;
    for (const auto& [name, data] : files)
        sources.push_back({name, [data] { return Result<ByteBuffer>(data); }, std::chrono::system_clock::now()});
    std::filesystem::create_directories(path.parent_path());
    REQUIRE(writePak(path, sources));
}

inline ByteBuffer readFrom(const std::filesystem::path& archive, std::string_view path)
{
    const auto pak = PakArchive::open(archive).value();
    const auto found = std::ranges::find(pak->entries(), path, &ArchiveEntry::path);
    REQUIRE(found != pak->entries().end());
    return pak->read(static_cast<std::size_t>(found - pak->entries().begin())).value();
}

} // namespace test
