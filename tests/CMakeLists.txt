find_package(Catch2 3 REQUIRED)

add_executable(viewer_tests
    test_bytes.cpp
    test_compression.cpp
    test_environment.cpp
    test_image.cpp
    test_blur_addon.cpp
    test_blur_pak.cpp
    test_blur_chunks.cpp
    test_blur_animation.cpp
    test_blur_media.cpp
    test_blur_physics.cpp
    test_blur_level.cpp
    test_blur_data.cpp
    test_blur_fonts.cpp
    test_blur_mapbuilder.cpp
    test_blur_sounds.cpp
    test_blur_ui.cpp
    test_export.cpp
    test_gltf.cpp
    test_mcp.cpp
    test_media.cpp
    test_self_update.cpp
    test_team.cpp
    test_text.cpp
    test_vfs.cpp
    test_vfs_update.cpp
    test_zip.cpp
    FontSheets.hpp
    TestUtil.hpp
)
target_link_libraries(viewer_tests PRIVATE
    viewer::core viewer_game_blur viewer::mcp viewer::options
    ZLIB::ZLIB Catch2::Catch2WithMain)
target_include_directories(viewer_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
# The guides and tables for AI assistants are checked as well, where there are any.
target_compile_definitions(viewer_tests PRIVATE VIEWER_AGENTS_DIR="${PROJECT_SOURCE_DIR}/private/agents")

# GTA V's tests, when that game is compiled in (VIEWER_GAMES).
if(TARGET viewer_game_gta5)
    target_sources(viewer_tests PRIVATE
        test_gta5_files.cpp
        test_gta5_rpf.cpp
        test_gta5_sounds.cpp
    )
    target_link_libraries(viewer_tests PRIVATE viewer_game_gta5)
endif()

# A game module can also bring its tests along.
foreach(game IN LISTS VIEWER_GAMES)
    include("${VIEWER_GAME_DIR_${game}}/tests/tests.cmake" OPTIONAL)
endforeach()

include(Catch)
# PRE_TEST: list tests when ctest runs (DLLs are on PATH via the test preset).
catch_discover_tests(viewer_tests DISCOVERY_MODE PRE_TEST)

if(TARGET viewer_gui)
    add_subdirectory(app)
endif()
