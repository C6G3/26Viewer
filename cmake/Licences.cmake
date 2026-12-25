# The licences of the libraries that go along with the app (included by Deploy.cmake):
#
#   <prefix>/licenses/LIBRARIES.txt   which libraries, their versions and licences, where their source code is
#   <prefix>/licenses/<library>/...   the texts of the licences
#
# MSYS2's package manager knows which package every DLL came from. Without it (another toolchain) nothing is written;
# whoever shares such a build has to add the licences himself.
#
# Inputs: _prefix, VIEWER_DLL_DIRS

set(_bin "")
foreach(_dir IN LISTS VIEWER_DLL_DIRS)
    if(NOT _bin AND EXISTS "${_dir}/../../usr/bin/pacman.exe")
        get_filename_component(_bin "${_dir}" ABSOLUTE)
    endif()
endforeach()
if(NOT _bin)
    message(WARNING "Licences: this isn't MSYS2, so the licences of the libraries aren't collected")
    return()
endif()
get_filename_component(_msys "${_bin}/../.." ABSOLUTE)
set(_pacman "${_msys}/usr/bin/pacman.exe")

set(_from_msys "")
file(GLOB _deployed RELATIVE "${_prefix}" "${_prefix}/*.dll")
foreach(_dll IN LISTS _deployed)
    if(EXISTS "${_bin}/${_dll}")
        list(APPEND _from_msys "${_bin}/${_dll}")
    endif()
endforeach()
execute_process(COMMAND "${_pacman}" -Qqo ${_from_msys}
                OUTPUT_VARIABLE _packages RESULT_VARIABLE _rc OUTPUT_STRIP_TRAILING_WHITESPACE)
if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "Licences: pacman doesn't know where some libraries came from")
endif()
string(REGEX REPLACE "[\r\n]+" ";" _packages "${_packages}")
list(REMOVE_DUPLICATES _packages)
list(SORT _packages)

# The texts.
execute_process(COMMAND "${_pacman}" -Qlq ${_packages} OUTPUT_VARIABLE _files)
string(REGEX MATCHALL "/[^\r\n]*/share/licenses/[^\r\n]*[^\r\n/]" _files "${_files}")
foreach(_file IN LISTS _files)
    if(EXISTS "${_msys}${_file}" AND NOT IS_DIRECTORY "${_msys}${_file}")
        string(REGEX REPLACE "^.*/share/licenses/" "" _name "${_file}")
        get_filename_component(_folder "${_name}" DIRECTORY)
        file(COPY "${_msys}${_file}" DESTINATION "${_prefix}/licenses/${_folder}")
    endif()
endforeach()

# The list.
set(_list "")
foreach(_package IN LISTS _packages)
    execute_process(COMMAND "${CMAKE_COMMAND}" -E env LC_ALL=C "${_pacman}" -Qi "${_package}" OUTPUT_VARIABLE _about)
    foreach(_field Version Licenses URL)
        set(_${_field} "")
        if(_about MATCHES "(^|\n)${_field} *: ([^\r\n]*)")
            string(STRIP "${CMAKE_MATCH_2}" _${_field})
        endif()
    endforeach()
    string(REPLACE "spdx:" "" _Licenses "${_Licenses}")
    string(REGEX REPLACE "^mingw-w64-[a-z0-9]+-x86_64-" "" _short "${_package}")
    string(APPEND _list "${_short} ${_Version}\n    ${_Licenses}\n    ${_URL}\n"
                        "    https://packages.msys2.org/packages/${_package}\n\n")
endforeach()
list(LENGTH _packages _count)
file(WRITE "${_prefix}/licenses/LIBRARIES.txt"
"The libraries that come with 26Viewer
=====================================

26Viewer's own code is under the MIT License: LICENSE.txt, one folder higher. The part that works out the roads of custom
tracks for Blur follows the source code of Blur Map Builder (https://github.com/MdPro64/blur-map-builder), Copyright (c)
2026 MDPRO, also under the MIT License: blur-map-builder/LICENSE.

The libraries are the work of others, taken unchanged from MSYS2 (https://www.msys2.org). Each is a file of its own, so
you can put another version in its place. Below, for each: its licence, its home page, and its page at MSYS2, which links
to its source code (that of every version: https://repo.msys2.org/mingw/sources). The texts of the licences are in the
folders beside this file, as far as the packages bring them along.

FFmpeg is built with parts that are under the GNU General Public License. So whoever passes on 26Viewer together with
these libraries does that under the terms of the GNU General Public License, version 3:
qt6-base/GPL-3.0-only.txt, or https://www.gnu.org/licenses/gpl-3.0.txt

${_list}")
message(STATUS "Licences: ${_count} packages in licenses/LIBRARIES.txt")
