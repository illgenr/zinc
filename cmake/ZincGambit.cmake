# Gambit Scheme runtime (plan/gambit-scheme.md). Default ON on desktop, always OFF on Android and iOS.
#
# ZINC_GAMBIT_HELPER=ON downloads the pinned Gambit release (or uses ZINC_GAMBIT_SOURCE_TARBALL
# for offline builds), builds it into ${CMAKE_BINARY_DIR}/gambit/ and exposes:
#   zinc_gambit          INTERFACE target: gambit.h include dir, libgambit.a and system libs
#   ZINC_GAMBIT_GSC      the host gsc compiler (a build-time tool, never shipped)
#   zinc_gambit_add_scheme(...)   compile Scheme files with gsc and produce a link file
# Biwa stays the default `/repl` runtime; -DZINC_GAMBIT_HELPER=OFF skips Gambit entirely.
# See third_party/gambit/README.md.

if(ANDROID OR IOS)
    set(ZINC_GAMBIT_HELPER OFF CACHE BOOL "Build the Gambit Scheme runtime and helper" FORCE)
    set(ZINC_GAMBIT_SHARED OFF CACHE BOOL "Build Gambit runtime as a shared library" FORCE)
else()
    option(ZINC_GAMBIT_HELPER "Build the Gambit Scheme runtime and helper" ON)
    if(UNIX)
        option(ZINC_GAMBIT_SHARED "Build Gambit runtime as a shared library" ON)
    else()
        option(ZINC_GAMBIT_SHARED "Build Gambit runtime as a shared library" OFF)
    endif()
endif()

if(NOT ZINC_GAMBIT_HELPER)
    return()
endif()

include(ExternalProject)

set(ZINC_GAMBIT_VERSION "4.9.8")
set(ZINC_GAMBIT_URL "https://gambitscheme.org/latest/gambit-v4_9_8.tgz")
set(ZINC_GAMBIT_SHA256 "15738206b4d3b313bb395a8620feabd357d50d6539e825e18e6f9b25998ed373")
set(ZINC_GAMBIT_SOURCE_TARBALL "" CACHE FILEPATH
    "Local gambit-v4_9_8.tgz to use instead of downloading it (offline builds)")

if(ZINC_GAMBIT_SOURCE_TARBALL)
    set(_zinc_gambit_url "${ZINC_GAMBIT_SOURCE_TARBALL}")
else()
    set(_zinc_gambit_url "${ZINC_GAMBIT_URL}")
endif()

cmake_host_system_information(RESULT _zinc_gambit_jobs QUERY NUMBER_OF_LOGICAL_CORES)

# Windows host: Gambit's configure and makefiles need a POSIX shell and GNU make. They come from
# MSYS2 (ZINC_GAMBIT_MSYS_ROOT, default C:/msys64: `sh` and `make` only), while the C compiler stays
# the one building Zinc (Qt's MinGW), so the ABI matches. Every Gambit command runs through a small
# generated wrapper script that puts that compiler and MSYS /usr/bin on PATH.
if(CMAKE_HOST_WIN32)
    set(ZINC_GAMBIT_MSYS_ROOT "C:/msys64" CACHE PATH
        "MSYS2 root; its usr/bin provides sh and make for building Gambit on Windows")
    find_program(ZINC_GAMBIT_SH NAMES sh
        PATHS "${ZINC_GAMBIT_MSYS_ROOT}/usr/bin" NO_DEFAULT_PATH)
    find_program(ZINC_GAMBIT_MAKE NAMES make
        PATHS "${ZINC_GAMBIT_MSYS_ROOT}/usr/bin" NO_DEFAULT_PATH)
    if(NOT ZINC_GAMBIT_SH OR NOT ZINC_GAMBIT_MAKE)
        message(WARNING "Gambit helper disabled: MSYS2 sh and make were not found under "
            "${ZINC_GAMBIT_MSYS_ROOT}/usr/bin (install MSYS2, or pass -DZINC_GAMBIT_MSYS_ROOT=<dir>, "
            "or -DZINC_GAMBIT_HELPER=OFF to silence this)")
        set(ZINC_GAMBIT_HELPER OFF CACHE BOOL "Build the Gambit Scheme runtime and helper" FORCE)
        return()
    endif()
    # "C:/x/y" -> "/c/x/y" (the form MSYS tools understand).
    function(_zinc_gambit_msys_path out in)
        set(_p "${in}")
        if(_p MATCHES "^([A-Za-z]):(.*)$")
            string(TOLOWER "${CMAKE_MATCH_1}" _drive)
            set(_p "/${_drive}${CMAKE_MATCH_2}")
        endif()
        set(${out} "${_p}" PARENT_SCOPE)
    endfunction()
    get_filename_component(_zinc_gambit_cc_dir "${CMAKE_C_COMPILER}" DIRECTORY)
    _zinc_gambit_msys_path(_zinc_gambit_cc_dir_msys "${_zinc_gambit_cc_dir}")
    set(_zinc_gambit_msys_wrapper "${CMAKE_BINARY_DIR}/gambit/msys_run.sh")
    file(WRITE "${_zinc_gambit_msys_wrapper}"
        "#!/bin/sh\nexport PATH=\"${_zinc_gambit_cc_dir_msys}:/usr/bin:$PATH\"\nexec \"$@\"\n")
    set(_zinc_gambit_run "${ZINC_GAMBIT_SH}" "${_zinc_gambit_msys_wrapper}")
    # MSYS `env` sets the compiler for configure; `sh` runs the script (CMake cannot exec it).
    set(_zinc_gambit_configure_cmd env "CC=${CMAKE_C_COMPILER}" "CFLAGS=-O2" sh)
else()
    find_program(ZINC_GAMBIT_MAKE NAMES gmake make REQUIRED)
    set(_zinc_gambit_run)
    set(_zinc_gambit_configure_cmd ${CMAKE_COMMAND} -E env "CC=${CMAKE_C_COMPILER}" "CFLAGS=-O2")
endif()

set(ZINC_GAMBIT_ROOT "${CMAKE_BINARY_DIR}/gambit")
set(ZINC_GAMBIT_INSTALL "${ZINC_GAMBIT_ROOT}/install")
set(ZINC_GAMBIT_GSC "${ZINC_GAMBIT_INSTALL}/bin/gsc${CMAKE_EXECUTABLE_SUFFIX}")
set(ZINC_GAMBIT_INCLUDE_DIR "${ZINC_GAMBIT_INSTALL}/include")
file(MAKE_DIRECTORY "${ZINC_GAMBIT_INCLUDE_DIR}")

if(ZINC_GAMBIT_SHARED)
    set(_zinc_gambit_shared_args --enable-shared --disable-absolute-shared-libs)
    set(ZINC_GAMBIT_LIBRARY "${ZINC_GAMBIT_INSTALL}/lib/libgambit${CMAKE_SHARED_LIBRARY_SUFFIX}")
    set(ZINC_GAMBIT_GSI_LIBRARY "${ZINC_GAMBIT_INSTALL}/lib/libgambitgsi${CMAKE_SHARED_LIBRARY_SUFFIX}")
    set(_zinc_gambit_byproducts "${ZINC_GAMBIT_LIBRARY}" "${ZINC_GAMBIT_GSI_LIBRARY}" "${ZINC_GAMBIT_GSC}")
else()
    set(_zinc_gambit_shared_args --disable-shared)
    set(ZINC_GAMBIT_LIBRARY "${ZINC_GAMBIT_INSTALL}/lib/libgambit.a")
    set(_zinc_gambit_byproducts "${ZINC_GAMBIT_LIBRARY}" "${ZINC_GAMBIT_GSC}")
endif()

set(_zinc_gambit_install_commands
    COMMAND ${_zinc_gambit_run} ${ZINC_GAMBIT_MAKE} install)
if(APPLE AND ZINC_GAMBIT_SHARED)
    list(APPEND _zinc_gambit_install_commands
        COMMAND install_name_tool -id "@rpath/libgambit.dylib" "${ZINC_GAMBIT_LIBRARY}")
endif()

# Gambit's makefiles do not support out-of-tree builds of the release tarball, so the build runs
# inside the extracted sources (under the build tree). Flags:
#   --enable-shared / --disable-shared   shared libgambit when ZINC_GAMBIT_SHARED=ON
#   --enable-pic       position-independent objects, so the library can go in PIE executables
# Everything else keeps Gambit's defaults (UTF-8 aware 4-byte chars, bignums, interpreter + eval).
# --enable-default-runtime-options is deliberately not used: the build's own gsc runs would
# inherit it and fail; an embedding application controls runtime options through
# ___setup_params_struct instead.
ExternalProject_Add(zinc_gambit_build
    PREFIX "${ZINC_GAMBIT_ROOT}"
    URL "${_zinc_gambit_url}"
    URL_HASH SHA256=${ZINC_GAMBIT_SHA256}
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    BUILD_IN_SOURCE TRUE
    CONFIGURE_COMMAND ${_zinc_gambit_run} ${_zinc_gambit_configure_cmd}
        <SOURCE_DIR>/configure
            --prefix=${ZINC_GAMBIT_INSTALL}
            ${_zinc_gambit_shared_args}
            --enable-pic
    BUILD_COMMAND ${_zinc_gambit_run} ${ZINC_GAMBIT_MAKE} -j${_zinc_gambit_jobs}
    INSTALL_COMMAND ${_zinc_gambit_install_commands}
    BUILD_BYPRODUCTS ${_zinc_gambit_byproducts}
    USES_TERMINAL_BUILD TRUE
)

add_library(zinc_gambit INTERFACE)
add_dependencies(zinc_gambit zinc_gambit_build)
target_include_directories(zinc_gambit SYSTEM INTERFACE "${ZINC_GAMBIT_INCLUDE_DIR}")
target_link_libraries(zinc_gambit INTERFACE "${ZINC_GAMBIT_LIBRARY}" m)
if(UNIX)
    target_link_libraries(zinc_gambit INTERFACE ${CMAKE_DL_LIBS} pthread)
    if(NOT APPLE)
        target_link_libraries(zinc_gambit INTERFACE util)
    endif()
endif()
if(WIN32)
    # LIBS of Gambit's own makefile on MinGW (sockets, network info).
    target_link_libraries(zinc_gambit INTERFACE ws2_32 netapi32)
endif()

# zinc_gambit_add_scheme(<out-var> LINK_NAME <name> SOURCES <a.scm> [<b.scm> ...])
# Compiles each Scheme file to C with gsc (-c), then generates the link file <name>_.c
# (gsc -link) that initialises them together with Gambit's runtime. <out-var> receives every
# generated C file to add to an executable. The linker entry point to pass as
# ___setup_params_struct.linker is ___LNK_<mangled last module>__ , e.g. module
# zinc_gambit_glue -> ___LNK_zinc__gambit__glue__ (each "_" in the name doubles).
# gsc runs with -f (no ~/.gambini initialisation file) and without GAMBOPT.
# "cmake -E env --unset" needs CMake 3.24; older versions just inherit GAMBOPT.
if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.24)
    set(_zinc_gambit_env ${CMAKE_COMMAND} -E env --unset=GAMBOPT)
else()
    set(_zinc_gambit_env ${CMAKE_COMMAND} -E env)
endif()

# Shared Gambit builds use relative library names without an executable RPATH.
# Give the build-time compiler its private libraries without changing the user's
# environment or the runtime helper's library lookup.
if(ZINC_GAMBIT_SHARED AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(_zinc_gambit_library_path "${ZINC_GAMBIT_INSTALL}/lib")
    if(NOT "$ENV{LD_LIBRARY_PATH}" STREQUAL "")
        string(APPEND _zinc_gambit_library_path ":$ENV{LD_LIBRARY_PATH}")
    endif()
    list(APPEND _zinc_gambit_env "LD_LIBRARY_PATH=${_zinc_gambit_library_path}")
endif()

function(zinc_gambit_add_scheme out_var)
    cmake_parse_arguments(ARG "" "LINK_NAME" "SOURCES" ${ARGN})
    set(_generated)
    foreach(_src IN LISTS ARG_SOURCES)
        get_filename_component(_name "${_src}" NAME_WE)
        get_filename_component(_abs "${_src}" ABSOLUTE)
        set(_c "${CMAKE_CURRENT_BINARY_DIR}/gambit_gen/${_name}.c")
        add_custom_command(OUTPUT "${_c}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/gambit_gen"
            COMMAND ${_zinc_gambit_env}
                "${ZINC_GAMBIT_GSC}" -f -c -o "${_c}" "${_abs}"
            DEPENDS "${_abs}" zinc_gambit_build
            COMMENT "gsc -c ${_name}.scm"
            VERBATIM)
        list(APPEND _generated "${_c}")
    endforeach()
    set(_link "${CMAKE_CURRENT_BINARY_DIR}/gambit_gen/${ARG_LINK_NAME}_.c")
    add_custom_command(OUTPUT "${_link}"
        COMMAND ${_zinc_gambit_env}
            "${ZINC_GAMBIT_GSC}" -f -link -o "${_link}" ${_generated}
        DEPENDS ${_generated} zinc_gambit_build
        COMMENT "gsc -link ${ARG_LINK_NAME}_.c"
        VERBATIM)
    set(${out_var} ${_generated} "${_link}" PARENT_SCOPE)
endfunction()

# Proof that the runtime embeds and evaluates Scheme (ctest zinc_gambit_embed_smoke).
if(ZINC_BUILD_TESTS)
    zinc_gambit_add_scheme(_zinc_gambit_smoke_c
        LINK_NAME zinc_gambit_glue
        SOURCES "${CMAKE_SOURCE_DIR}/src/extensions/gambit/zinc_gambit_glue.scm")
    add_executable(zinc_gambit_embed_smoke
        "${CMAKE_SOURCE_DIR}/tests/extensions/gambit_embed_smoke.cpp"
        ${_zinc_gambit_smoke_c})
    # The generated C is Gambit's, not ours: no project warning flags on it.
    set_source_files_properties(${_zinc_gambit_smoke_c} PROPERTIES
        LANGUAGE C COMPILE_FLAGS "-w -D___LIBRARY")
    target_compile_definitions(zinc_gambit_embed_smoke PRIVATE
        ZINC_GAMBIT_GLUE_LINKER=___LNK_zinc__gambit__glue__)
    target_link_libraries(zinc_gambit_embed_smoke PRIVATE zinc_gambit)
    set_target_properties(zinc_gambit_embed_smoke PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/tests")
    if(ZINC_GAMBIT_SHARED)
        set_target_properties(zinc_gambit_embed_smoke PROPERTIES
            BUILD_RPATH "${ZINC_GAMBIT_INSTALL}/lib")
    endif()
    add_test(NAME zinc_gambit_embed_smoke COMMAND zinc_gambit_embed_smoke)
endif()

# zinc_gambit_stage_resources(<dest-dir> [SHARED_LIB_DEST <dir>])
# Stages Gambit's run-time library sources (what `import` loads) into <dest-dir>/lib beside the
# helper, so a build tree and an installed or packaged build look alike. Creates the target
# zinc_gambit_resources; dest-dir may use generator expressions. The helper finds it through
# src/extensions/GambitDir.hpp.
function(zinc_gambit_stage_resources dest)
    cmake_parse_arguments(ARG "" "SHARED_LIB_DEST" "" ${ARGN})
    set(_stamp "${CMAKE_BINARY_DIR}/gambit/resources.stamp")
    set(_strip_binaries $<OR:$<CONFIG:Release>,$<CONFIG:MinSizeRel>>)
    add_custom_command(OUTPUT "${_stamp}"
        COMMAND ${CMAKE_COMMAND}
            -DSRC=${ZINC_GAMBIT_INSTALL} -DDEST=${dest} -DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}
            -DLICENSES=${CMAKE_SOURCE_DIR}/third_party/gambit
            -DSHARED=${ZINC_GAMBIT_SHARED}
            "-DSHARED_LIB_DEST=${ARG_SHARED_LIB_DEST}"
            -DSTRIP_BINARIES=${_strip_binaries}
            -DSYSTEM_NAME=${CMAKE_SYSTEM_NAME}
            "-DMINGW_BIN=$<$<BOOL:${MINGW}>:${_zinc_gambit_cc_dir}>"
            "-DSTRIP_TOOL=${CMAKE_STRIP}"
            -P "${CMAKE_SOURCE_DIR}/cmake/ZincGambitStage.cmake"
        COMMAND ${CMAKE_COMMAND} -E touch "${_stamp}"
        DEPENDS zinc_gambit_build "${CMAKE_SOURCE_DIR}/cmake/ZincGambitStage.cmake"
        COMMENT "Staging Gambit library sources"
        VERBATIM)
    add_custom_target(zinc_gambit_resources DEPENDS "${_stamp}")
endfunction()
