// Blur (Bizarre Creations, 2010) — game module entry point.

#include "AddOns.hpp"
#include "AudioEntity.hpp"
#include "BafBank.hpp"
#include "BankPlayers.hpp"
#include "ChunkFile.hpp"
#include "Animation.hpp"
#include "CustomCar.hpp"
#include "FlaskTable.hpp"
#include "FontFile.hpp"
#include "Guides.hpp"
#include "HashTool.hpp"
#include "Level.hpp"
#include "Localisation.hpp"
#include "MapBuilder.hpp"
#include "TrackModel.hpp"
#include "UiFontSheets.hpp"
#include "UiFontTable.hpp"
#include "UiLayout.hpp"
#include "UiPack.hpp"
#include "ModelDecoder.hpp"
#include "PakArchive.hpp"
#include "ParticleMesh.hpp"
#include "Physics.hpp"

#include "viewer/core/GameRegistry.hpp"

namespace viewer::games::blur {

namespace fs = std::filesystem;

class BlurGame final : public Game {
public:
    const GameInfo& info() const noexcept override
    {
        static const GameInfo kInfo{
            .id = "blur",
            .title = "Blur",
            .developer = "Bizarre Creations",
            .year = 2010,
            .description = "Arcade racer — browses cache/*.pak packages and loose level data.",
            .executable = "Blur.exe",
        };
        return kInfo;
    }

    bool detectInstall(const fs::path& directory) const override
    {
        std::error_code ec;
        return fs::is_regular_file(directory / "Blur.exe", ec)
               && fs::is_regular_file(directory / "cache" / "root.pak", ec);
    }

    std::vector<fs::path> suggestInstallPaths() const override
    {
        return {
            "C:/Program Files (x86)/Activision/Blur(TM)",
            "C:/Program Files (x86)/Activision/Blur",
            "C:/Program Files/Activision/Blur(TM)",
            "C:/Games/Blur",
        };
    }

    std::span<const GameGuide> guides() const noexcept override { return blur::guides(); }
    std::string_view quickFolders() const noexcept override { return blur::quickFolders(); }

    const AddOnTools* addOnTools() const noexcept override
    {
        static const BlurAddOnTools kTools;
        return &kTools;
    }

    void registerContent(ContentRegistry& registry) const override
    {
        registry.addArchiveFormat(std::make_shared<PakFormat>());
        registry.addImageDecoder(std::make_shared<TextureDecoder>());
        registry.addStructureParser(std::make_shared<ChunkStructureParser>());
        registry.addMeshDecoder(std::make_shared<ModelDecoder>());
        registry.addMeshDecoder(std::make_shared<ParticleMeshDecoder>());
        registry.addMeshDecoder(std::make_shared<LevelPhysicsDecoder>());
        registry.addMeshDecoder(std::make_shared<LevelDecoder>());
        registry.addTextureDictionary(std::make_shared<ModelTextureDictionary>());
        registry.addSkeletonDecoder(std::make_shared<SkeletonFileDecoder>());
        registry.addAnimationDecoder(std::make_shared<CycleDecoder>());
        registry.addFontDecoder(std::make_shared<PfFontDecoder>());
        registry.addSheetFontFormat(std::make_shared<UiFontSheets>());
        registry.addTextureDictionary(std::make_shared<UiPackTextures>());
        registry.addDecompiler(std::make_shared<UiFontTableDecompiler>());
        registry.addDrawingDecoder(std::make_shared<IpfDecoder>());
        registry.addSoundBankFormat(std::make_shared<BafFormat>());
        registry.addSoundPlayers(std::make_shared<BankPlayers>());
        registry.addListKeeper(std::make_shared<BankListKeeper>());
        registry.addDecompiler(std::make_shared<AudioEntityDecompiler>());
        registry.addStructureParser(std::make_shared<AudioEntityStructureParser>());
        registry.addDecompiler(std::make_shared<FlaskDecompiler>());
        registry.addDecompiler(std::make_shared<LocTableDecompiler>());
        registry.addHashTool(std::make_shared<BlurHashTool>());
        // Cars, tracks, skins, icons and music that players give to each other
        registry.addArchiveFormat(std::make_shared<MapBuilderFormat>());
        registry.addArchiveFormat(std::make_shared<PictureAndMusicFormat>());
        registry.addMeshDecoder(std::make_shared<CustomCarDecoder>());
        registry.addMeshDecoder(std::make_shared<CustomTrackDecoder>());
        registry.addTextureDictionary(std::make_shared<MapBuilderPictures>());
        registry.addStructureParser(std::make_shared<MapBuilderStructure>());

        auto& t = registry.fileTypes();
        t.add({"pak", "Blur package", FileCategory::Archive});
        t.add({"texture", "Blur texture", FileCategory::Texture});
        t.add({"model", "Blur model", FileCategory::Model});
        t.add({"particlemesh", "Particle mesh", FileCategory::Model});
        t.add({"cycle", "Animation cycle", FileCategory::Animation});
        t.add({"skeleton", "Skeleton", FileCategory::Animation});
        t.add({"level", "Level definition", FileCategory::Level});
        t.add({"levelrender", "Level render data", FileCategory::Level});
        t.add({"levelphysics", "Level collision (physics)", FileCategory::Level});
        t.add({"levelstream", "Level streaming archive (ARCH)", FileCategory::Level});
        t.add({"baf", "Audio bank (BANK)", FileCategory::Audio});
        t.add({"dat", "Audio/data table", FileCategory::Data});
        t.add({"ipf", "UI vector layout", FileCategory::Texture});
        t.add({"bpr", "UI texture pack", FileCategory::Texture});
        t.add({"pf", "Font (outlines)", FileCategory::Font});
        t.add({"font", "Font", FileCategory::Font});
        t.add({"fxb", "Compiled shader effect", FileCategory::Shader});
        t.add({"loc", "Text table (all languages)", FileCategory::Data});
        t.add({"bin", "Game data table", FileCategory::Data});
        t.add({"xt", "Game data table", FileCategory::Data});
        t.add({"aid", "AI data", FileCategory::Data});
        t.add({"wbl", "Audio bank list", FileCategory::Text});
        t.add({"raw", "Raw data", FileCategory::Data});
        t.add({"sig", "Signature", FileCategory::Data});
        t.add({"blurcar", "Custom car", FileCategory::Model});
        t.add({"blurmap", "Custom track", FileCategory::Level});
        t.add({"blurskin", "Car skins", FileCategory::Texture});
        t.add({"blurpowerups", "Power-up icons", FileCategory::Texture});
        t.add({"blurmusic", "Music pack", FileCategory::Audio});
    }
};

void registerModule(GameRegistry& registry)
{
    registry.add(std::make_unique<BlurGame>());
}

} // namespace viewer::games::blur
