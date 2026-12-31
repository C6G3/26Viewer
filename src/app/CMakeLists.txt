# 26Viewer desktop application (Qt 6 Widgets).

# Svg is linked so deployment picks up the SVG icon engine plugin.
find_package(Qt6 6.8 REQUIRED COMPONENTS Widgets Concurrent Network Svg OpenGLWidgets Multimedia MultimediaWidgets)
qt_standard_project_setup()

# Everything but main(): the tests of the windows (tests/app) are made of it, too.
qt_add_library(viewer_gui STATIC
    AddOnWindow.cpp
    AddOnWindow.hpp
    Application.cpp
    Application.hpp
    AssetEditor.cpp
    AssetEditor.hpp
    Background.cpp
    Background.hpp
    BackupBanner.cpp
    BackupBanner.hpp
    BusyOverlay.cpp
    BusyOverlay.hpp
    Extractor.cpp
    Extractor.hpp
    FolderView.cpp
    FolderView.hpp
    FolderWatcher.cpp
    FolderWatcher.hpp
    GamePickerDialog.cpp
    GamePickerDialog.hpp
    HashWindow.cpp
    HashWindow.hpp
    History.cpp
    History.hpp
    McpWindow.cpp
    McpWindow.hpp
    Icons.cpp
    Icons.hpp
    Importer.cpp
    Importer.hpp
    ImportExportDialogs.cpp
    ImportExportDialogs.hpp
    MainWindow.cpp
    MainWindow.hpp
    MainWindowAddOns.cpp
    MainWindowArchives.cpp
    MainWindowImport.cpp
    MainWindowRefresh.cpp
    MainWindowUpdates.cpp
    Media.cpp
    Media.hpp
    MediaFiles.cpp
    MediaFiles.hpp
    MenuBar.cpp
    MenuBar.hpp
    NameLists.hpp
    PicturePanel.cpp
    PicturePanel.hpp
    PreviewWindow.cpp
    PreviewWindow.hpp
    SeekSlider.cpp
    SeekSlider.hpp
    SettingsDialog.cpp
    SettingsDialog.hpp
    QtConvert.hpp
    Reflections.cpp
    Reflections.hpp
    Session.cpp
    Session.hpp
    ShowroomPage.cpp
    ShowroomPage.hpp
    SideButtons.cpp
    SideButtons.hpp
    SongReader.cpp
    SongReader.hpp
    SoundBanks.cpp
    SoundBanks.hpp
    SoundDialogs.cpp
    SoundDialogs.hpp
    SoundPanel.cpp
    SoundPanel.hpp
    Steady.cpp
    Steady.hpp
    TextEditorWindow.cpp
    TextEditorWindow.hpp
    TextureBrowser.cpp
    TextureBrowser.hpp
    ToggleButton.hpp
    ToolWindow.cpp
    ToolWindow.hpp
    Updater.cpp
    Updater.hpp
    UpdateWindow.cpp
    UpdateWindow.hpp
    Theme.cpp
    Theme.hpp
    VfsModel.cpp
    VfsModel.hpp
    Windows.cpp
    Windows.hpp
    preview/AnimationSupport.cpp
    preview/AnimationSupport.hpp
    preview/AnimationView.cpp
    preview/AnimationView.hpp
    preview/BackgroundGraphics.cpp
    preview/BackgroundGraphics.hpp
    preview/Checkerboard.cpp
    preview/Checkerboard.hpp
    preview/DetailsPanel.cpp
    preview/DetailsPanel.hpp
    preview/FontView.cpp
    preview/FontView.hpp
    preview/HexView.cpp
    preview/HexView.hpp
    preview/ImageView.cpp
    preview/ImageView.hpp
    preview/ModelCanvas.cpp
    preview/ModelCanvas.hpp
    preview/ModelOnCard.cpp
    preview/ModelOnCard.hpp
    preview/ModelView.cpp
    preview/ModelView.hpp
    preview/PreviewPane.cpp
    preview/PreviewPane.hpp
    preview/SoundBankView.cpp
    preview/SoundBankView.hpp
    preview/SyntaxHighlighter.cpp
    preview/SyntaxHighlighter.hpp
    preview/TextView.cpp
    preview/TextView.hpp
    preview/TextureFileList.cpp
    preview/TextureFileList.hpp
    preview/VideoView.cpp
    preview/VideoView.hpp
)

file(GLOB _type_icons CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/resources/icons/types/*.svg")
qt_add_resources(viewer_gui "app_resources"
    PREFIX "/"
    BASE "${PROJECT_SOURCE_DIR}/resources"
    FILES
        "${PROJECT_SOURCE_DIR}/resources/icons/app.svg"
        "${PROJECT_SOURCE_DIR}/resources/icons/edit-mode.svg"
        "${PROJECT_SOURCE_DIR}/resources/icons/support.svg"
        "${PROJECT_SOURCE_DIR}/resources/icons/textures.svg"
        ${_type_icons})

target_include_directories(viewer_gui PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(viewer_gui PUBLIC
    VIEWER_VERSION="${PROJECT_VERSION}"
    QT_DISABLE_DEPRECATED_UP_TO=0x060800)
target_link_libraries(viewer_gui PUBLIC
    viewer::core viewer::games viewer::options
    Qt6::Widgets Qt6::Concurrent Qt6::Network Qt6::Svg Qt6::OpenGLWidgets Qt6::Multimedia Qt6::MultimediaWidgets)

qt_add_executable(viewer_app WIN32 main.cpp)
set_target_properties(viewer_app PROPERTIES OUTPUT_NAME "26Viewer")
target_link_libraries(viewer_app PRIVATE viewer_gui)

if(WIN32)
    get_target_property(_qmake Qt6::qmake IMPORTED_LOCATION)
    get_filename_component(_qt_bin "${_qmake}" DIRECTORY)
endif()

# ---- Windows .exe icon + version info ----------------------------------------------
# tools/icongen renders resources/icons/app.svg into a multi-size .ico at build
# time, which app.rc embeds together with VERSIONINFO.
if(WIN32)
    enable_language(RC)
    add_executable(viewer_icongen "${PROJECT_SOURCE_DIR}/tools/icongen/main.cpp")
    target_link_libraries(viewer_icongen PRIVATE Qt6::Gui Qt6::Svg)

    set(VIEWER_ICON_FILE "${CMAKE_CURRENT_BINARY_DIR}/app.ico")
    add_custom_command(
        OUTPUT "${VIEWER_ICON_FILE}"
        COMMAND "${CMAKE_COMMAND}" -E env --modify "PATH=path_list_prepend:${_qt_bin}"
                "$<TARGET_FILE:viewer_icongen>" "${PROJECT_SOURCE_DIR}/resources/icons/app.svg" "${VIEWER_ICON_FILE}"
        DEPENDS viewer_icongen "${PROJECT_SOURCE_DIR}/resources/icons/app.svg"
        COMMENT "Rendering app.ico from app.svg"
        VERBATIM)

    configure_file(app.rc.in "${CMAKE_CURRENT_BINARY_DIR}/app.rc" @ONLY)
    target_sources(viewer_app PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/app.rc" "${VIEWER_ICON_FILE}")
    set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/app.rc" PROPERTIES OBJECT_DEPENDS "${VIEWER_ICON_FILE}")
endif()

# ---- Install / deploy ------------------------------------------------------------
# `cmake --install build/<preset>` copies the app into dist/<preset> and makes
# the folder self-contained (see cmake/Deploy.cmake and docs/BUILDING.md).
install(TARGETS viewer_app RUNTIME DESTINATION .)
install(FILES "${PROJECT_SOURCE_DIR}/LICENSE" DESTINATION . RENAME LICENSE.txt)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/packaging/licenses/" DESTINATION licenses) # of code that ours follows

if(WIN32)
    find_program(VIEWER_WINDEPLOYQT NAMES windeployqt6 windeployqt HINTS "${_qt_bin}")
    get_filename_component(_cxx_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
    install(CODE "
        set(VIEWER_WINDEPLOYQT \"${VIEWER_WINDEPLOYQT}\")
        set(VIEWER_DLL_DIRS \"${_qt_bin};${_cxx_bin}\")
        include(\"${PROJECT_SOURCE_DIR}/cmake/Deploy.cmake\")")
endif()
