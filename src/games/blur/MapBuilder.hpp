#pragma once

#include "viewer/core/ContentRegistry.hpp"
#include "viewer/core/Json.hpp"
#include "viewer/core/Zip.hpp"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace viewer::games::blur {

/// A car (.blurcar), a track (.blurmap) or the skins of a car (.blurskin) in one file, as players of Blur give them to
/// each other. Blur Map Builder (https://github.com/MdPro64/blur-map-builder) writes them: a .zip with a description in
/// JSON and the models, pictures and sounds it names. See docs/formats/blur.md, "Blur Map Builder".
struct MapBuilderFile {
    enum class Kind { Car, Track, Skins };

    Kind kind = Kind::Car;
    ZipFile zip;
    json::Value content; ///< car.json, map.json or skins.json: everything about it.
    json::Value info;    ///< info.json: when it was written, a track's name and place. Null for skins.

    /// `extension` says which kind it is ("blurcar").
    [[nodiscard]] static Result<MapBuilderFile> open(std::shared_ptr<const ByteSource> source, std::string_view extension);
    [[nodiscard]] static Result<MapBuilderFile> open(ByteSpan file, std::string_view extension);

    /// "Custom car", "Custom track", "Car skins".
    [[nodiscard]] std::string_view kindName() const noexcept;
    /// What its maker called it.
    [[nodiscard]] std::string name() const;
    /// A file in it, or nothing when it isn't there or is damaged.
    [[nodiscard]] std::optional<ByteBuffer> read(std::string_view path) const;
    /// The file that the description calls `name`, from the folder for its kind ("body"). Names with unusual letters
    /// can differ; the only file in the folder is the one that is meant.
    [[nodiscard]] std::optional<ByteBuffer> readNamed(std::string_view folder, std::string_view name) const;
};

/// Whether a file is one of the three, by its extension and its first bytes.
[[nodiscard]] bool isMapBuilderFile(std::string_view extension, ByteSpan header) noexcept;

/// What is worth knowing about it: a car's class, stats, wheels and what it takes the place of; a track's length…
[[nodiscard]] PropertyList describe(const MapBuilderFile& file);

/// The name the map builder gives a file inside of the .zip: "my car!.glb" → "my car_.glb".
[[nodiscard]] std::string packedName(std::string_view name);
/// The game's name for a car as people write it: "Opel_AstraExtreme_Stock" → "Opel Astra Extreme".
[[nodiscard]] std::string carName(std::string_view engineName);
/// "#1e9bff" → 0x1E9BFF.
[[nodiscard]] std::optional<std::uint32_t> colorFrom(std::string_view text) noexcept;

/// Opens these files as archives, so that what is in them can be looked at and taken out one by one.
class MapBuilderFormat final : public ArchiveFormat {
public:
    std::string_view name() const noexcept override { return "Blur Map Builder file"; }
    std::vector<std::string> extensions() const override { return {"blurcar", "blurmap", "blurskin"}; }
    bool probe(ByteSpan header, const std::filesystem::path& path) const override;
    Result<std::unique_ptr<Archive>> open(const std::filesystem::path& path) const override;
    bool usesGameFiles() const noexcept override { return true; }
};

/// The pictures in one of these files: skins, a car's logo and icon, a track's menu picture, the pictures of the
/// models in it.
class MapBuilderPictures final : public TextureDictionaryFormat {
public:
    std::string_view name() const noexcept override { return "Pictures of a Blur Map Builder file"; }
    bool canRead(std::string_view extension, ByteSpan data) const override;
    Result<std::vector<DictionaryTexture>> list(ByteSpan data) const override;
    Result<image::Surfaces> surfaces(ByteSpan data, std::size_t index) const override;
    std::vector<Result<image::Surfaces>> allSurfaces(ByteSpan data) const override;
    Result<ByteBuffer> replace(ByteSpan data, std::size_t index, const image::Surfaces& surfaces) const override;
};

/// The files in it, and its description value by value.
class MapBuilderStructure final : public StructureParser {
public:
    std::string_view name() const noexcept override { return "Blur Map Builder file"; }
    bool canParse(std::string_view extension, ByteSpan data) const override;
    Result<StructureNode> parse(ByteSpan data) const override;
};

} // namespace viewer::games::blur
