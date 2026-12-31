#pragma once

#include "viewer/core/ContentRegistry.hpp"

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace viewer::mcp {

/// The pictures in a game file: a model's textures, those in a menu pack, or the
/// one a texture file is. Lets one be looked at and replaced on its own.
class PictureFile {
public:
    /// `name` is the file's name in the game, which says what kind it is.
    [[nodiscard]] static Result<PictureFile> open(const ContentRegistry& content, std::string_view name,
                                                  ByteBuffer data);

    /// Its pictures with their sizes and formats; with `filter`, those whose name
    /// contains it.
    [[nodiscard]] std::string list(std::string_view filter) const;

    /// Writes them into `folder` as .png, and says which.
    [[nodiscard]] Result<std::string> save(const std::filesystem::path& folder, std::string_view filter) const;

    /// Puts the picture in `source` (.png or .dds) in the place of every one called
    /// `name` (left out: the only one), and says what was done. It is brought to
    /// their format and levels; its size has to fit, unless the file can be written anew.
    Result<std::string> replace(std::string_view name, const std::filesystem::path& source);
    /// Puts it in as a new picture `name` (left out: the name of the file), for files that can be written anew.
    Result<std::string> add(std::string_view name, const std::filesystem::path& source);

    [[nodiscard]] const ByteBuffer& data() const noexcept { return m_data; }

private:
    struct Entry {
        std::string name;
        std::string format;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        std::uint32_t levels = 1;
    };

    Result<void> readEntries();
    /// True if the file can be written anew: pictures of any size fit, also new ones.
    [[nodiscard]] bool isFree() const { return m_dictionary && m_dictionary->canRebuild(m_data); }
    [[nodiscard]] Result<image::Surfaces> surfaces(std::size_t index) const;
    [[nodiscard]] Result<Image> picture(std::size_t index) const;
    /// All of them, to write the file anew with.
    [[nodiscard]] Result<std::vector<NamedTexture>> textures() const;
    Result<void> rebuild(const std::vector<NamedTexture>& textures);
    [[nodiscard]] std::vector<std::size_t> matching(std::string_view filter) const;
    [[nodiscard]] Result<std::vector<std::size_t>> called(std::string_view name) const;

    std::string m_name;
    ByteBuffer m_data;
    const TextureDictionaryFormat* m_dictionary = nullptr; ///< When it holds several…
    const ImageDecoder* m_texture = nullptr;               ///< …and when it is one.
    std::vector<Entry> m_entries;
    mutable std::vector<Result<image::Surfaces>> m_surfaces; ///< Of all pictures, once one was asked for.
};

} // namespace viewer::mcp
