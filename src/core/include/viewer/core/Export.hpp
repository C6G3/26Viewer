#pragma once

#include "viewer/core/ContentRegistry.hpp"
#include "viewer/core/Vfs.hpp"

#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

/// Turning a game's files into ones that other programs open. The app, the command line and the server for assistants all
/// export with this.
namespace viewer::exporting {

/// What a file can be turned into.
enum class Kind {
    Plain,    ///< Nothing: it is copied as it is.
    Sounds,   ///< A bank: a folder with a .wav for each sound.
    Model,    ///< A shape with its materials and textures.
    Picture,  ///< One texture.
    Pictures, ///< A pack of textures: a folder with a picture for each.
    Drawing,  ///< A vector drawing (menus, minimaps).
    Font,     ///< Outlines of letters.
    Text,     ///< Data that can be read as text.
};
inline constexpr Kind kKinds[] = {Kind::Model, Kind::Picture, Kind::Pictures, Kind::Drawing, Kind::Font, Kind::Sounds, Kind::Text, Kind::Plain};

/// A kind of file that something can be exported as.
struct Format {
    std::string_view key;         ///< Also its extension: "glb"
    std::string_view name;        ///< "glTF"
    std::string_view description; ///< What it is good for, a sentence or two.
};
/// What there is to choose from, the best first. Pictures and packs of pictures share theirs. One or none: no question.
[[nodiscard]] std::span<const Format> formatsOf(Kind kind) noexcept;

/// The formats that were chosen, by their keys.
struct Formats {
    std::string models = "glb";
    std::string pictures = "png";
    std::string drawings = "svg";
    std::string fonts = "ttf";

    /// The one for files of this kind, "" for those without a choice.
    [[nodiscard]] const std::string& of(Kind kind) const noexcept;
    /// Chooses it. Nothing for a kind without a choice.
    void set(Kind kind, std::string_view key);
};

struct Found {
    Kind kind = Kind::Plain;
    /// Of a plain file: other programs open it as it is (.png, .txt, .mp3), so there is nothing to turn it into.
    bool isOrdinary = false;
    /// Of a model that takes two files: the other one, beside this, which makes the same (MeshDecoder::sameAs()).
    std::string sameAs{};
};
/// Tells from the name and the first bytes. Reads up to 4 KB.
[[nodiscard]] Found look(const Vfs& vfs, const ContentRegistry& content, const VfsNode& node);

struct Item {
    const VfsNode* node = nullptr;
    std::string relativePath; ///< Where the file itself would go, below the folder for the export.
    Found found;
    std::filesystem::path target; ///< Where what is made of it goes: a file, or a folder for several.
};
/// Leaves out the files that would only make the same model again as another one in the list (Found::sameAs).
void leaveOutDoubles(std::vector<Item>& items);
/// Says for every item where it goes (Item::target). Two files that would end up under the same name ("car.texture" and
/// "car.dds" as car.png) keep their extension: car.texture.png.
void setTargets(std::vector<Item>& items, const Formats& formats);

struct Written {
    std::vector<std::filesystem::path> files;
    bool isConverted = false;
    std::vector<std::string> problems; ///< What of it couldn't be read, when the rest was.
};
/// Exports `item` into `folder`. A file that can't be converted is an error, and isn't copied instead.
[[nodiscard]] Result<Written> write(const Vfs& vfs, const ContentRegistry& content, const Item& item, const std::filesystem::path& folder,
                                    const Formats& formats);

/// A picture as a file of this format ("png", "jpg", "bmp"; not "dds", which wants the stored pixels).
[[nodiscard]] Result<ByteBuffer> encode(const Image& picture, std::string_view format);
/// Writes one texture with its stored pixels as `target`, in this format. Cube maps and layers get a file each.
[[nodiscard]] Result<std::vector<std::filesystem::path>> writeTexture(const image::Surfaces& texture, const std::filesystem::path& target,
                                                                      std::string_view format);
/// What the files are called that the textures of a pack become, without an extension: like the textures, as far as files can be, and
/// no two the same.
[[nodiscard]] std::vector<std::string> fileNames(std::span<const DictionaryTexture> textures);
/// Writes a model: `target` is the .glb or .obj file, and the .mtl and the folder with the textures come beside it.
[[nodiscard]] Result<std::vector<std::filesystem::path>> writeModel(const Mesh& mesh, const std::filesystem::path& target, std::string_view format);

} // namespace viewer::exporting
