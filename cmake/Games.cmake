# Game module selection.
#
# Every directory in src/games/<name> is a self-contained module that builds a
# static library `viewer_game_<name>` and defines
#     void viewer::games::<name>::registerModule(viewer::GameRegistry&);
# Modules can also lie in other folders: VIEWER_GAMES_DIR names these.
# VIEWER_GAME_DIR_<name> says where a module was found.
#
# VIEWER_GAMES picks which modules are compiled in. This file validates the list
# and generates GameModules.cpp, which calls each module's registerModule().
# Adding a game therefore never requires editing shared code: create the folder,
# then add its name to VIEWER_GAMES.

set(VIEWER_GAMES_DIR "" CACHE STRING "More folders with game modules, besides src/games")
set(_games_roots "${CMAKE_SOURCE_DIR}/src/games" ${VIEWER_GAMES_DIR})
set(VIEWER_GAME_TARGETS "")
set(_decls "")
set(_calls "")

foreach(game IN LISTS VIEWER_GAMES)
    if(NOT game MATCHES "^[a-z][a-z0-9_]*$")
        message(FATAL_ERROR "Invalid game module name '${game}' (use lowercase identifiers)")
    endif()
    set(VIEWER_GAME_DIR_${game} "")
    foreach(_root IN LISTS _games_roots)
        if(NOT VIEWER_GAME_DIR_${game} AND EXISTS "${_root}/${game}/CMakeLists.txt")
            set(VIEWER_GAME_DIR_${game} "${_root}/${game}")
        endif()
    endforeach()
    if(NOT VIEWER_GAME_DIR_${game})
        message(FATAL_ERROR "Game module '${game}' not found in ${_games_roots}")
    endif()
    list(APPEND VIEWER_GAME_TARGETS "viewer_game_${game}")
    string(APPEND _decls "namespace viewer::games::${game} { void registerModule(GameRegistry&); }\n")
    string(APPEND _calls "    viewer::games::${game}::registerModule(registry);\n")
endforeach()

list(LENGTH VIEWER_GAMES _game_count)
message(STATUS "26Viewer game modules (${_game_count}): ${VIEWER_GAMES}")

set(VIEWER_GAME_DECLARATIONS "${_decls}")
set(VIEWER_GAME_REGISTRATIONS "${_calls}")
set(VIEWER_GENERATED_GAME_SOURCE "${CMAKE_BINARY_DIR}/generated/GameModules.cpp")
configure_file("${CMAKE_SOURCE_DIR}/cmake/GameModules.cpp.in" "${VIEWER_GENERATED_GAME_SOURCE}" @ONLY)
