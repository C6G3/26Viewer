// What somebody should know about Blur's files who sees them for the first time. The texts are in the folder "guide".

#include "Guides.hpp"

namespace viewer::games::blur {

namespace {

// #embed is part of C++26; GCC and Clang have it already.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wc++26-extensions"
constexpr unsigned char kFiles[] = {
#embed "guide/files.md"
};
constexpr unsigned char kData[] = {
#embed "guide/data.md"
};
constexpr unsigned char kCars[] = {
#embed "guide/cars.md"
};
constexpr unsigned char kModels[] = {
#embed "guide/models.md"
};
constexpr unsigned char kSounds[] = {
#embed "guide/sounds.md"
};
constexpr unsigned char kTracks[] = {
#embed "guide/tracks.md"
};
constexpr unsigned char kMenus[] = {
#embed "guide/menus.md"
};
constexpr unsigned char kAddons[] = {
#embed "guide/addons.md"
};
#pragma GCC diagnostic pop

std::string_view textOf(const auto& bytes) noexcept { return {reinterpret_cast<const char*>(bytes), sizeof(bytes)}; }

} // namespace

std::span<const GameGuide> guides() noexcept
{
    static const GameGuide kGuides[] = {
        {"files", "Start here: the archives and folders, where each kind of thing is, which tool reads which type of file, what can be changed",
         textOf(kFiles)},
        {"data", "The tables with all numbers and the texts: how records look and refer to each other, and what is in which table",
         textOf(kData)},
        {"cars", "From the name of a car to all its files and records. Its 3D model: names of parts, wheels, lamps, materials",
         textOf(kCars)},
        {"models", "3D models, textures, collision and animations of everything else, and what the tools say about them",
         textOf(kModels)},
        {"sounds", "Who plays what: graphs (.dat), sound banks (.baf), engines, music, the showroom",
         textOf(kSounds)},
        {"tracks", "The files of a track, its objects, routes, maps and names",
         textOf(kTracks)},
        {"menus", "Pictures, drawings, fonts and screens of the menus",
         textOf(kMenus)},
        {"addons", "What is not from the game: add-on cars, plugins, and files of other tools",
         textOf(kAddons)},
    };
    return kGuides;
}

std::string_view quickFolders() noexcept
{
    return "\"cache/gamedata.pak\" (tables and texts, 5 seconds), \"cache/root.pak/audio/dat\" (what plays which sound, 1 second)";
}

} // namespace viewer::games::blur
