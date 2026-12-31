#pragma once

#include "viewer/core/Bytes.hpp"
#include "viewer/core/ContentRegistry.hpp"

#include <zlib.h>

#include <algorithm>
#include <bit>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace test {

/// Little-endian byte builder for synthetic test files.
struct Writer {
    viewer::ByteBuffer bytes;

    Writer() = default;
    explicit Writer(viewer::ByteBuffer start) : bytes(std::move(start)) {}

    template <typename T>
        requires std::is_integral_v<T>
    void put(T value)
    {
        for (std::size_t i = 0; i < sizeof(T); ++i)
            bytes.push_back(static_cast<std::byte>((static_cast<std::uint64_t>(value) >> (8 * i)) & 0xFF));
    }
    void put(std::string_view s, bool nul = false)
    {
        for (char c : s)
            bytes.push_back(static_cast<std::byte>(c));
        if (nul)
            bytes.push_back(std::byte{0});
    }
    void put(viewer::ByteSpan data) { bytes.insert(bytes.end(), data.begin(), data.end()); }
    void put(float value) { put(std::bit_cast<std::uint32_t>(value)); }
    void padTo(std::size_t alignment)
    {
        while (bytes.size() % alignment)
            bytes.push_back(std::byte{0});
    }
    template <typename T>
    void patch(std::size_t offset, T value)
    {
        for (std::size_t i = 0; i < sizeof(T); ++i)
            bytes[offset + i] = static_cast<std::byte>((static_cast<std::uint64_t>(value) >> (8 * i)) & 0xFF);
    }
};

inline viewer::ByteBuffer deflate(viewer::ByteSpan input, bool zlibHeader)
{
    z_stream zs{};
    deflateInit2(&zs, 9, Z_DEFLATED, zlibHeader ? 15 : -15, 9, Z_DEFAULT_STRATEGY);
    viewer::ByteBuffer out(deflateBound(&zs, static_cast<uLong>(input.size())));
    zs.next_in = reinterpret_cast<Bytef*>(const_cast<std::byte*>(input.data()));
    zs.avail_in = static_cast<uInt>(input.size());
    zs.next_out = reinterpret_cast<Bytef*>(out.data());
    zs.avail_out = static_cast<uInt>(out.size());
    deflate(&zs, Z_FINISH);
    out.resize(zs.total_out);
    deflateEnd(&zs);
    return out;
}

/// A file for zipFile().
struct ZipPart {
    std::string path;
    viewer::ByteBuffer data;
    bool packed = true; ///< Deflated, or stored as it is.
};

/// A .zip of these files, as any program writes one.
inline viewer::ByteBuffer zipFile(const std::vector<ZipPart>& parts, std::string_view comment = {})
{
    Writer file, list;
    for (const ZipPart& part : parts) {
        const viewer::ByteBuffer body = part.packed ? deflate(part.data, false) : part.data;
        const auto at = static_cast<std::uint32_t>(file.bytes.size());
        const auto about = [&](Writer& w) { // what both of its headers say
            w.put<std::uint16_t>(20);
            w.put<std::uint16_t>(0x0800); // the name is UTF-8
            w.put<std::uint16_t>(part.packed ? 8 : 0);
            w.put<std::uint16_t>(0x6000); // 12:00
            w.put<std::uint16_t>(0x5C21); // 1 January 2026
            w.put(static_cast<std::uint32_t>(
                crc32(0, reinterpret_cast<const Bytef*>(part.data.data()), static_cast<uInt>(part.data.size()))));
            w.put(static_cast<std::uint32_t>(body.size()));
            w.put(static_cast<std::uint32_t>(part.data.size()));
            w.put(static_cast<std::uint16_t>(part.path.size()));
            w.put<std::uint16_t>(0);
        };
        file.put(std::string_view("PK\x03\x04", 4));
        about(file);
        file.put(part.path);
        file.put(body);
        list.put(std::string_view("PK\x01\x02", 4));
        list.put<std::uint16_t>(20);
        about(list);
        for (int i = 0; i < 3; ++i) // no comment, first disk, no attributes
            list.put<std::uint16_t>(0);
        list.put<std::uint32_t>(0);
        list.put(at);
        list.put(part.path);
    }
    const auto listAt = static_cast<std::uint32_t>(file.bytes.size());
    file.put(list.bytes);
    file.put(std::string_view("PK\x05\x06", 4));
    file.put<std::uint32_t>(0);
    for (int i = 0; i < 2; ++i)
        file.put(static_cast<std::uint16_t>(parts.size()));
    file.put(static_cast<std::uint32_t>(list.bytes.size()));
    file.put(listAt);
    file.put(static_cast<std::uint16_t>(comment.size()));
    file.put(comment);
    return file.bytes;
}

/// A .glb file of a description and the block of numbers it points into.
inline viewer::ByteBuffer glbFile(std::string json, viewer::ByteSpan binary)
{
    while (json.size() % 4)
        json += ' ';
    Writer body(viewer::ByteBuffer(binary.begin(), binary.end()));
    body.padTo(4);
    Writer file;
    file.put("glTF");
    file.put<std::uint32_t>(2);
    file.put(static_cast<std::uint32_t>(12 + 8 + json.size() + 8 + body.bytes.size()));
    file.put(static_cast<std::uint32_t>(json.size()));
    file.put("JSON");
    file.put(json);
    file.put(static_cast<std::uint32_t>(body.bytes.size()));
    file.put(std::string_view("BIN\0", 4));
    file.put(body.bytes);
    return file.bytes;
}

/// A .jpg of 16x8 pixels: its left half red, the right one blue.
inline viewer::ByteBuffer jpegPicture()
{
    constexpr std::string_view kDigits =
        "ffd8ffe000104a46494600010100000100010000ffdb0043000302020302020303030304030304050805050404050a070706"
        "080c0a0c0c0b0a0b0b0d0e12100d0e110e0b0b1016101113141515150c0f171816141812141514ffdb004301030404050405"
        "09050509140d0b0d141414141414141414141414141414141414141414141414141414141414141414141414141414141414"
        "1414141414141414ffc00011080008001003011100021101031101ffc4001500010100000000000000000000000000000708"
        "ffc40014100100000000000000000000000000000000ffc4001501010100000000000000000000000000000907ffc4001411"
        "0100000000000000000000000000000000ffda000c03010002110311003f009d10c2a60238c1d1ffd9";
    viewer::ByteBuffer file;
    for (std::size_t i = 0; i < kDigits.size(); i += 2)
        file.push_back(static_cast<std::byte>(std::stoi(std::string(kDigits.substr(i, 2)), nullptr, 16)));
    return file;
}

/// A picture for uiPack: `format` 1 is DXT1, 5 DXT5, 6 A8R8G8B8 and 7 greyscale.
struct UiPicture {
    std::string name;
    std::uint16_t format, levels, width, height;
    viewer::ByteBuffer pixels;
};

/// One of Blur's menu packs (.bpr) with these pictures.
inline viewer::ByteBuffer uiPack(const std::vector<UiPicture>& pictures)
{
    Writer records, names, pixels, file;
    for (const UiPicture& p : pictures) {
        records.put<std::uint16_t>(&p == &pictures.back() ? 0 : 28);
        records.put(static_cast<std::uint16_t>(names.bytes.size()));
        records.put(static_cast<std::uint32_t>(pixels.bytes.size()));
        records.put<std::uint16_t>(1); // a texture
        records.put<std::uint16_t>(0);
        records.put(static_cast<std::uint32_t>(p.pixels.size()));
        records.put<std::uint32_t>(0);
        for (const std::uint16_t value : {p.format, p.levels, p.width, p.height})
            records.put(value);
        names.put(p.name, true);
        pixels.put(p.pixels);
    }
    file.put("2RZB");
    file.put<std::uint8_t>(3);
    file.put<std::uint8_t>(2);
    file.put(static_cast<std::uint16_t>(records.bytes.size() + names.bytes.size()));
    file.put(static_cast<std::uint32_t>(records.bytes.size()));
    file.put(static_cast<std::uint32_t>(pixels.bytes.size()));
    file.put<std::uint32_t>(0);
    file.put(records.bytes);
    file.put(names.bytes);
    file.put(pixels.bytes);
    return file.bytes;
}

/// Pseudo-random but compressible test data.
inline viewer::ByteBuffer sampleData(std::size_t size, unsigned seed = 1)
{
    std::mt19937 rng(seed);
    viewer::ByteBuffer out(size);
    for (std::size_t i = 0; i < size; ++i)
        out[i] = static_cast<std::byte>((i / 7) % 26 + 'a' + (rng() % 4 == 0 ? 1 : 0));
    return out;
}

/// A place in the system's temp dir that no other test has. (Several can run at the same time, each in a process of its own.)
inline std::filesystem::path tempPath(const std::string& name)
{
#ifdef _WIN32
    const int process = _getpid();
#else
    const int process = getpid();
#endif
    return std::filesystem::temp_directory_path() / ("26viewer_test_" + std::to_string(process) + "_" + name);
}

/// A file in the system temp dir, removed when the guard dies.
struct TempFile {
    std::filesystem::path path;
    explicit TempFile(const std::string& name, viewer::ByteSpan data) : path(tempPath(name))
    {
        std::ofstream(path, std::ios::binary)
            .write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    }
    ~TempFile()
    {
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }
};

/// A folder in the system temp dir with an empty folder "sub" in it, removed
/// when the guard dies.
struct TempDir {
    std::filesystem::path path;
    explicit TempDir(const std::string& name) : path(tempPath(name))
    {
        std::filesystem::remove_all(path);
        std::filesystem::create_directories(path / "sub");
    }
    ~TempDir()
    {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

/// The node that these labels lead to, from `node` down. (A missing one fails
/// the test, with its label.)
inline const viewer::StructureNode& descend(const viewer::StructureNode& node,
                                            std::initializer_list<std::string_view> labels)
{
    const viewer::StructureNode* current = &node;
    for (const std::string_view label : labels) {
        const auto it = std::ranges::find(current->children, label, &viewer::StructureNode::label);
        if (it == current->children.end())
            throw std::runtime_error("there is no \"" + std::string(label) + "\" in \"" + current->label + "\"");
        current = &*it;
    }
    return *current;
}

} // namespace test
