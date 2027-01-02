// What somebody should know about GTA V's files who sees them for the first time. The texts are in the folder "guide".

#include "Guides.hpp"

namespace viewer::games::gta5 {

namespace {

// #embed is part of C++26; GCC and Clang have it already.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wc++26-extensions"
constexpr unsigned char kFiles[] = {
#embed "guide/files.md"
};
constexpr unsigned char kVehicles[] = {
#embed "guide/vehicles.md"
};
constexpr unsigned char kData[] = {
#embed "guide/data.md"
};
#pragma GCC diagnostic pop

std::string_view textOf(const auto& bytes) noexcept { return {reinterpret_cast<const char*>(bytes), sizeof(bytes)}; }

} // namespace

std::span<const GameGuide> guides() noexcept
{
    static const GameGuide kGuides[] = {
        {"files", "Start here: the archives, which copy of a file counts, where each kind of thing is, which tool reads which type of file",
         textOf(kFiles)},
        {"vehicles", "The files and the data of a vehicle, and how they connect. Its 3D model: bones, parts, materials",
         textOf(kVehicles)},
        {"data", "Data, texts, textures and sounds: their forms, and where they are",
         textOf(kData)},
    };
    return kGuides;
}

std::string_view quickFolders() noexcept
{
    return "\"update/update.rpf/common/data\" (the data that counts), \"common.rpf/data\" (the first version of it)";
}

} // namespace viewer::games::gta5
