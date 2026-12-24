# What the games of Rockstar's engine (RAGE) have in common.

add_library(viewer_shared_rage STATIC
    Joaat.cpp
    Joaat.hpp
    Space.cpp
    Space.hpp
)
target_include_directories(viewer_shared_rage PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(viewer_shared_rage PUBLIC viewer::core)
