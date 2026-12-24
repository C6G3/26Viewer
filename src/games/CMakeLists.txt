# Builds each selected game module, then `viewer_games`, which bundles them
# behind a single registerBuiltinGames() entry point (see cmake/Games.cmake).

# Code that several games of one engine use (built only when one of them asks for it).
add_subdirectory(shared/rage EXCLUDE_FROM_ALL)

foreach(game IN LISTS VIEWER_GAMES)
    add_subdirectory("${VIEWER_GAME_DIR_${game}}" "${CMAKE_CURRENT_BINARY_DIR}/${game}")
endforeach()

add_library(viewer_games STATIC
    GameModules.hpp
    "${VIEWER_GENERATED_GAME_SOURCE}")
add_library(viewer::games ALIAS viewer_games)

target_include_directories(viewer_games PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(viewer_games
    PUBLIC  viewer::core
    PRIVATE viewer::options ${VIEWER_GAME_TARGETS})
