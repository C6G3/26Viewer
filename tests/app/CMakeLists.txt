# The windows of the app, used as a person would: buttons are clicked and dialogs answered, only that nobody sees it.
find_package(Qt6 6.8 REQUIRED COMPONENTS Widgets Concurrent Network Svg OpenGLWidgets Multimedia MultimediaWidgets Test)

qt_add_executable(viewer_app_tests
    main.cpp
    User.cpp
    User.hpp
    Witness.cpp
    Witness.hpp
    test_export.cpp
    test_import.cpp
    test_navigation.cpp
    test_one_way.cpp
    test_buttons.cpp
    test_edit.cpp
    test_loading.cpp
    test_search.cpp
    test_sounds.cpp
    test_steady.cpp
    test_waiting.cpp
    test_windows.cpp
)
target_link_libraries(viewer_app_tests PRIVATE viewer_gui viewer_game_blur ZLIB::ZLIB Catch2::Catch2 Qt6::Test)
target_include_directories(viewer_app_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/..")

# In one go: every start of the app costs more than most of these tests.
add_test(NAME windows COMMAND viewer_app_tests)
set_tests_properties(windows PROPERTIES TIMEOUT 600)
