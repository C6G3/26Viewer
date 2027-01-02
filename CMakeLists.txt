cmake_minimum_required(VERSION 3.25)

project(26Viewer
    VERSION 0.13.0
    DESCRIPTION "Modular game archive viewer"
    LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(ProjectOptions)

# ---- Options ---------------------------------------------------------------
option(VIEWER_BUILD_APP   "Build the Qt desktop application" ON)
option(VIEWER_BUILD_CLI   "Build the command-line tool"      ON)
option(VIEWER_BUILD_TESTS "Build unit tests"                 ON)

# Which game modules get compiled in. Each name maps to src/games/<name>.
# Example: cmake --preset release -DVIEWER_GAMES="blur"
set(VIEWER_GAMES "blur;gta5" CACHE STRING "Semicolon-separated list of game modules to build")

# ---- Dependencies ----------------------------------------------------------
find_package(ZLIB REQUIRED)
find_package(JPEG REQUIRED) # libjpeg-turbo
find_package(Freetype REQUIRED) # fonts; both come with Qt
find_package(harfbuzz CONFIG REQUIRED)

# ---- Targets ---------------------------------------------------------------
add_subdirectory(src/core)
include(Games)          # adds src/games/<name> and the generated registry
add_subdirectory(src/games)
add_subdirectory(src/mcp)      # MCP server for AI assistants (26viewer-cli mcp)

if(VIEWER_BUILD_CLI)
    add_subdirectory(src/cli)
endif()

if(VIEWER_BUILD_APP)
    add_subdirectory(src/app)
endif()

# ---- Packaging -------------------------------------------------------------
# `cmake --build --preset release --target installer` writes the Windows
# installer and a zip to VIEWER_PACKAGE_DIR (cmake/Package.cmake,
# packaging/26Viewer.nsi). The installer needs NSIS:
#   pacman -S mingw-w64-ucrt-x86_64-nsis
if(WIN32 AND VIEWER_BUILD_APP AND VIEWER_BUILD_CLI)
    set(VIEWER_PACKAGE_DIR "${PROJECT_SOURCE_DIR}/dist" CACHE PATH "Where the installer and zip are written")
    find_program(VIEWER_MAKENSIS makensis)
    add_custom_target(installer
        COMMAND "${CMAKE_COMMAND}"
                "-DBUILD_DIR=${CMAKE_BINARY_DIR}" "-DOUT_DIR=${VIEWER_PACKAGE_DIR}" "-DVERSION=${PROJECT_VERSION}"
                "-DMAKENSIS=${VIEWER_MAKENSIS}" "-DNSI=${PROJECT_SOURCE_DIR}/packaging/26Viewer.nsi"
                "-DICON=${CMAKE_BINARY_DIR}/src/app/app.ico" "-DLICENSE=${PROJECT_SOURCE_DIR}/LICENSE"
                -P "${PROJECT_SOURCE_DIR}/cmake/Package.cmake"
        COMMENT "Packaging the installer and zip"
        USES_TERMINAL VERBATIM)
    add_dependencies(installer viewer_app viewer_cli)
endif()

if(VIEWER_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
