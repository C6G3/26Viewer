#pragma once

#include "viewer/core/Bytes.hpp"
#include "viewer/core/ContentRegistry.hpp"

#include <zlib.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace test {

/// Little-endian byte builder for synthetic test files.
struct Writer {
    viewer::ByteBuffer bytes;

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

/// A file in the system temp dir, removed when the guard dies.
struct TempFile {
    std::filesystem::path path;
    explicit TempFile(const std::string& name, viewer::ByteSpan data)
        : path(std::filesystem::temp_directory_path() / ("26viewer_test_" + name))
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
    explicit TempDir(const std::string& name)
        : path(std::filesystem::temp_directory_path() / ("26viewer_test_" + name))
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
