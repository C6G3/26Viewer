# Packages the app for sharing (run by the `installer` target, see the root
# CMakeLists.txt):
#
#   <OUT_DIR>/26Viewer-<version>-windows-x64-setup.exe   installer (NSIS)
#   <OUT_DIR>/26Viewer-<version>-windows-x64.zip         the same files, unzip and run
#
# Steps: install the app into a clean folder (cmake --install, which also
# deploys Qt and the DLLs), list its files for the uninstaller and for updates
# (files.txt, see core/SelfUpdate.hpp), run makensis on packaging/26Viewer.nsi,
# zip the folder.
#
# Inputs: BUILD_DIR, OUT_DIR, VERSION, MAKENSIS (may be NOTFOUND: zip only),
#         NSI, ICON, LICENSE

set(_name "26Viewer-${VERSION}-windows-x64")
set(_root "${BUILD_DIR}/package")
set(_stage "${_root}/26Viewer")

file(REMOVE_RECURSE "${_root}")
file(MAKE_DIRECTORY "${OUT_DIR}")
execute_process(COMMAND "${CMAKE_COMMAND}" --install "${BUILD_DIR}" --prefix "${_stage}"
                RESULT_VARIABLE _rc OUTPUT_QUIET)
if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "Package: installing into ${_stage} failed (${_rc})")
endif()

# The uninstall list: every file, then every folder deepest first (RMDir only
# removes empty folders, so nothing the user added is lost).
file(GLOB_RECURSE _files LIST_DIRECTORIES false RELATIVE "${_stage}" "${_stage}/*")
list(APPEND _files "files.txt")
list(JOIN _files "\n" _text)
file(WRITE "${_stage}/files.txt" "${_text}\n")
file(GLOB_RECURSE _all LIST_DIRECTORIES true RELATIVE "${_stage}" "${_stage}/*")
set(_dirs ${_all})
list(REMOVE_ITEM _dirs ${_files})
list(SORT _dirs ORDER DESCENDING) # "a/b" before "a"
set(_lines "")
foreach(_f IN LISTS _files)
    string(REPLACE "/" "\\" _f "${_f}")
    string(APPEND _lines "    Delete \"$INSTDIR\\${_f}\"\n")
endforeach()
foreach(_d IN LISTS _dirs)
    string(REPLACE "/" "\\" _d "${_d}")
    string(APPEND _lines "    RMDir \"$INSTDIR\\${_d}\"\n")
endforeach()
set(_list "${_root}/uninstall-files.nsh")
file(WRITE "${_list}" "${_lines}")
list(LENGTH _files _count)
message(STATUS "Package: ${_count} files")

if(MAKENSIS AND NOT MAKENSIS MATCHES "NOTFOUND$")
    set(_setup "${OUT_DIR}/${_name}-setup.exe")
    foreach(_v _stage _list ICON LICENSE _setup NSI)
        file(TO_NATIVE_PATH "${${_v}}" _native${_v})
    endforeach()
    execute_process(
        COMMAND "${MAKENSIS}" -V2 "-DVERSION=${VERSION}" "-DSTAGE=${_native_stage}" "-DFILES=${_native_list}"
                "-DICON=${_nativeICON}" "-DLICENSE=${_nativeLICENSE}" "-DOUTFILE=${_native_setup}" "${_nativeNSI}"
        RESULT_VARIABLE _rc)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "Package: makensis failed (${_rc})")
    endif()
    message(STATUS "Package: ${_setup}")
else()
    message(WARNING "Package: makensis not found (pacman -S mingw-w64-ucrt-x86_64-nsis), so no installer; "
                    "making the zip only")
endif()

set(_zip "${OUT_DIR}/${_name}.zip")
file(REMOVE "${_zip}")
execute_process(COMMAND "${CMAKE_COMMAND}" -E tar cf "${_zip}" --format=zip 26Viewer
                WORKING_DIRECTORY "${_root}" RESULT_VARIABLE _rc)
if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "Package: zipping failed (${_rc})")
endif()
message(STATUS "Package: ${_zip}")
