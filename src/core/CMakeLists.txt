# viewer_core — game-agnostic foundation shared by every game module, the
# CLI and the GUI. It must never depend on Qt so that it stays reusable
# (command-line tools, tests, future front-ends).

add_library(viewer_core STATIC
    include/viewer/core/AddOns.hpp
    include/viewer/core/Animation.hpp
    include/viewer/core/Archive.hpp
    include/viewer/core/Audio.hpp
    include/viewer/core/ByteSource.hpp
    include/viewer/core/Bytes.hpp
    include/viewer/core/Compression.hpp
    include/viewer/core/ContentRegistry.hpp
    include/viewer/core/Drawing.hpp
    include/viewer/core/Environment.hpp
    include/viewer/core/Error.hpp
    include/viewer/core/Export.hpp
    include/viewer/core/FileContext.hpp
    include/viewer/core/FileTypes.hpp
    include/viewer/core/Font.hpp
    include/viewer/core/FontImport.hpp
    include/viewer/core/Game.hpp
    include/viewer/core/GameRegistry.hpp
    include/viewer/core/Gltf.hpp
    include/viewer/core/Hash.hpp
    include/viewer/core/Image.hpp
    include/viewer/core/Json.hpp
    include/viewer/core/Mesh.hpp
    include/viewer/core/Pack.hpp
    include/viewer/core/RandomAccessFile.hpp
    include/viewer/core/SelfUpdate.hpp
    include/viewer/core/SoundPlayers.hpp
    include/viewer/core/Text.hpp
    include/viewer/core/TextEdit.hpp
    include/viewer/core/Trash.hpp
    include/viewer/core/Vfs.hpp
    include/viewer/core/WriteProgress.hpp
    include/viewer/core/Zip.hpp
    src/AddOns.cpp
    src/Animation.cpp
    src/AnimationMotion.cpp
    src/Archive.cpp
    src/Audio.cpp
    src/Bc7.cpp
    src/Bc7.hpp
    src/ByteSource.cpp
    src/Bytes.cpp
    src/Compression.cpp
    src/Environment.cpp
    src/ContentRegistry.cpp
    src/Drawing.cpp
    src/Export.cpp
    src/FileTypes.cpp
    src/Font.cpp
    src/FontDraw.cpp
    src/FontImport.cpp
    src/FontRead.cpp
    src/FontWrite.cpp
    src/GameRegistry.cpp
    src/Gltf.cpp
    src/GltfRead.cpp
    src/Hash.cpp
    src/Image.cpp
    src/ImageEncode.cpp
    src/Jpeg.cpp
    src/Json.cpp
    src/Mesh.cpp
    src/Obj.cpp
    src/Pack.cpp
    src/Png.cpp
    src/RandomAccessFile.cpp
    src/SelfUpdate.cpp
    src/Text.cpp
    src/TextEdit.cpp
    src/Trash.cpp
    src/Vfs.cpp
    src/VfsBuilder.hpp
    src/VfsUpdate.cpp
    src/Zip.cpp
)
add_library(viewer::core ALIAS viewer_core)

# The panoramas are built in, as lists of numbers.
foreach(place IN ITEMS street studio)
    set(picture "${CMAKE_CURRENT_SOURCE_DIR}/surroundings/${place}.jpg")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${picture}")
    file(READ "${picture}" numbers HEX)
    string(REGEX REPLACE "(..)" "0x\\1," numbers "${numbers}")
    file(CONFIGURE OUTPUT "surroundings/${place}.inc" CONTENT "@numbers@\n" @ONLY)
endforeach()

target_include_directories(viewer_core PUBLIC include PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(viewer_core
    PUBLIC  viewer::options
    PRIVATE ZLIB::ZLIB JPEG::JPEG Freetype::Freetype harfbuzz::harfbuzz)
