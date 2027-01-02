# Grand Theft Auto V (Rockstar Games, 2015)

add_library(viewer_game_gta5 STATIC
    Bounds.cpp
    Bounds.hpp
    Cipher.cpp
    Cipher.hpp
    Drawable.cpp
    Drawable.hpp
    Embedded.cpp
    Embedded.hpp
    GameData.cpp
    GameData.hpp
    Gta5Game.cpp
    Guides.cpp
    Guides.hpp
    HashLookup.cpp
    HashLookup.hpp
    KeyFinder.cpp
    KeyFinder.hpp
    Model.cpp
    Model.hpp
    Names.cpp
    Names.hpp
    Resource.cpp
    Resource.hpp
    ResourceBuilder.cpp
    ResourceBuilder.hpp
    Rpf.cpp
    Rpf.hpp
    RpfArchive.cpp
    RpfArchive.hpp
    RpfFile.cpp
    RpfFile.hpp
    Sounds.cpp
    Sounds.hpp
    Structure.cpp
    Structure.hpp
    Textures.cpp
    Textures.hpp
)
target_include_directories(viewer_game_gta5 PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(viewer_game_gta5 PUBLIC viewer::core viewer_shared_rage)
if(WIN32)
    target_link_libraries(viewer_game_gta5 PRIVATE advapi32) # the registry: where the game is installed
endif()
# Built into the program with #embed.
set_property(SOURCE Embedded.cpp APPEND PROPERTY OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/data/cipher-tables.bin"
    "${CMAKE_CURRENT_SOURCE_DIR}/data/names.txt")
set_property(SOURCE Guides.cpp APPEND PROPERTY OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/guide/files.md"
    "${CMAKE_CURRENT_SOURCE_DIR}/guide/vehicles.md"
    "${CMAKE_CURRENT_SOURCE_DIR}/guide/data.md")
