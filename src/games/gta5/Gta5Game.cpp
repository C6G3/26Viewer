// Grand Theft Auto V (Rockstar Games, 2015 on PC) — game module entry point.

#include "GameData.hpp"
#include "Guides.hpp"
#include "HashLookup.hpp"
#include "KeyFinder.hpp"
#include "Model.hpp"
#include "RpfArchive.hpp"
#include "Sounds.hpp"
#include "Structure.hpp"
#include "Textures.hpp"

#include "viewer/core/GameRegistry.hpp"

#include <charconv>

namespace viewer::games::gta5 {

namespace fs = std::filesystem;

namespace {

/// The number behind `prefix` in `text` ("dlcpacks/patchday27ng" → 27), or 0.
int numberBehind(std::string_view text, std::string_view prefix)
{
    const std::size_t at = text.find(prefix);
    int number = 0;
    if (at != std::string_view::npos)
        std::from_chars(text.data() + at + prefix.size(), text.data() + text.size(), number);
    return number;
}

} // namespace

class Gta5Game final : public Game {
public:
    const GameInfo& info() const noexcept override
    {
        static const GameInfo kInfo{
            .id = "gta5",
            .title = "Grand Theft Auto V",
            .developer = "Rockstar Games",
            .year = 2015,
            .description = "Open world — browses and edits the .rpf archives, DLC packs and the mods folder.",
            .executable = "GTA5.exe",
        };
        return kInfo;
    }

    bool detectInstall(const fs::path& directory) const override
    {
        std::error_code ec;
        return gameProgram(directory) && fs::is_regular_file(directory / "common.rpf", ec);
    }

    std::vector<fs::path> suggestInstallPaths() const override { return likelyGameFolders(); }

    int loadOrder(std::string_view virtualPath) const override
    {
        // The mods folder wins (that is what the mod loader does); then the newest patch; then the updates of
        // the game, the other packs, and last what the game came with.
        const std::string path = toLower(virtualPath);
        int order = path.starts_with("mods/") ? 10'000 : 0;
        if (path.contains("dlcpacks/patchday"))
            order += 1'000 + 10 * numberBehind(path, "dlcpacks/patchday");
        else if (path.contains("dlcpacks/patch20"))
            order += 2'000 + 10 * numberBehind(path, "dlcpacks/patch20");
        else if (path.contains("dlcpacks/mp"))
            order += 300;
        else if (path.contains("update/update"))
            order += 500;
        else if (path.contains("dlcpacks/"))
            order += 100;
        return order;
    }

    std::span<const GameGuide> guides() const noexcept override { return gta5::guides(); }
    std::string_view quickFolders() const noexcept override { return gta5::quickFolders(); }

    std::optional<fs::path> modCopyOf(const fs::path& install, const fs::path& file) const override
    {
        const fs::path inside = file.lexically_relative(install);
        if (inside.empty() || *inside.begin() == ".." || toLower(inside.begin()->string()) == "mods")
            return std::nullopt;
        return install / "mods" / inside;
    }

    void registerContent(ContentRegistry& registry) const override
    {
        registry.addArchiveFormat(std::make_shared<RpfFormat>());
        registry.addMeshDecoder(std::make_shared<ModelDecoder>());
        registry.addTextureDictionary(std::make_shared<TextureFile>());
        registry.addSoundBankFormat(std::make_shared<SoundFileFormat>());
        registry.addStructureParser(std::make_shared<ResourceStructure>());
        registry.addDecompiler(std::make_shared<GameDataDecompiler>());
        registry.addDecompiler(std::make_shared<TextTableDecompiler>());
        registry.addHashTool(std::make_shared<HashLookup>());

        auto& t = registry.fileTypes();
        t.add({"rpf", "GTA V archive (RPF7)", FileCategory::Archive});
        t.add({"ytd", "Texture dictionary", FileCategory::Texture});
        t.add({"ydr", "3D model (drawable)", FileCategory::Model});
        t.add({"ydd", "3D models (drawable dictionary)", FileCategory::Model});
        t.add({"yft", "3D model with parts (fragment)", FileCategory::Model});
        t.add({"ybn", "Collision (bounds)", FileCategory::Model});
        t.add({"ypt", "Particle effects", FileCategory::Model});
        t.add({"ycd", "Animations (clip dictionary)", FileCategory::Animation});
        t.add({"yed", "Expressions (moving bones)", FileCategory::Animation});
        t.add({"yfd", "Frame filters", FileCategory::Animation});
        t.add({"yld", "Cloth", FileCategory::Model});
        t.add({"ymap", "Map: what stands where", FileCategory::Level});
        t.add({"ytyp", "Object definitions", FileCategory::Data});
        t.add({"ymt", "Game data (binary)", FileCategory::Data});
        t.add({"ymf", "Map manifest", FileCategory::Data});
        t.add({"ynd", "Paths for traffic", FileCategory::Level});
        t.add({"ynv", "Paths for people (navmesh)", FileCategory::Level});
        t.add({"ywr", "Recorded waypoints", FileCategory::Data});
        t.add({"yvr", "Recorded driving", FileCategory::Data});
        t.add({"ysc", "Script", FileCategory::Data});
        t.add({"ypdb", "Pose matching data", FileCategory::Data});
        t.add({"meta", "Game data", FileCategory::Text});
        t.add({"pso", "Game data (binary)", FileCategory::Data});
        t.add({"gxt2", "Texts", FileCategory::Data});
        t.add({"awc", "Sounds", FileCategory::Audio});
        t.add({"rel", "Sound settings", FileCategory::Data});
        t.add({"nametable", "Names of sound settings", FileCategory::Text});
        t.add({"fxc", "Compiled shaders", FileCategory::Shader});
        t.add({"gfx", "Menu graphics (Scaleform)", FileCategory::Data});
        t.add({"cut", "Cutscene", FileCategory::Data});
        t.add({"mrf", "Animation network", FileCategory::Data});
        t.add({"ide", "Object definitions (text)", FileCategory::Text});
        t.add({"ipl", "Map (text)", FileCategory::Text});
        t.add({"dat", "Game data", FileCategory::Data});
        t.add({"gtxd", "Texture dictionary parents", FileCategory::Data});
        t.add({"bik", "Video (Bink)", FileCategory::Video});
    }
};

void registerModule(GameRegistry& registry)
{
    registry.add(std::make_unique<Gta5Game>());
}

} // namespace viewer::games::gta5
