# cmake -DSRC=<gambit install dir> -DDEST=<resource dir> -DLICENSES=<dir> [-DSHARED=ON/OFF]
#       [-DSHARED_LIB_DEST=<dir>] [-DMINGW_BIN=<MinGW bin dir>] [-DSTRIP_BINARIES=ON/OFF] [-DSYSTEM_NAME=<name>] -P ZincGambitStage.cmake
# Copies the part of Gambit's install lib/ that `import` needs at run time (module sources
# *.scm/*.sld, the precompiled *.o1 objects in the <name>@gambit<ver>@C folders, which Gambit
# 4.9.8 needs: the sources alone do not load, "Unbound variable: srfi/1#map") into <DEST>/lib.
# Also stages Zinc's own gsi (the Gambit interpreter, which language services can run) as
# <DEST>/bin/gsi (gsi.exe with -DEXE_SUFFIX=.exe). A relocated gsi does not know where its library
# is: start it with `-:~~=<DEST>` as the FIRST argument (ZINC_GAMBIT_DIR is that folder).
# Left out: the generated *.c files, the JavaScript backend (@js folders, *.js), static libraries,
# and libgambitgsc (compiler shared library, unused at runtime).
if(NOT SRC OR NOT DEST)
    message(FATAL_ERROR "ZincGambitStage: SRC and DEST are required")
endif()

set(_exclude_patterns
    PATTERN "*@js" EXCLUDE
    PATTERN "*.c" EXCLUDE
    PATTERN "*.js" EXCLUDE
    PATTERN "*.a" EXCLUDE
    PATTERN "*.txt" EXCLUDE
    PATTERN "libgambitgsc*" EXCLUDE)

if(SHARED)
    # Stage a single copy of libgambit.{so,dylib} into SHARED_LIB_DEST instead of duplicating it in lib/.
    list(APPEND _exclude_patterns
        PATTERN "libgambit.so*" EXCLUDE
        PATTERN "libgambit.dylib" EXCLUDE
        PATTERN "libgambit*.dll" EXCLUDE)
endif()

file(REMOVE_RECURSE "${DEST}")
file(COPY "${SRC}/lib" DESTINATION "${DEST}" ${_exclude_patterns})

set(_gsi "${SRC}/bin/gsi${EXE_SUFFIX}")
if(EXISTS "${_gsi}")
    file(COPY "${_gsi}" DESTINATION "${DEST}/bin"
        FILE_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
else()
    message(FATAL_ERROR "ZincGambitStage: ${_gsi} is missing")
endif()

set(_staged_gsi "${DEST}/bin/gsi${EXE_SUFFIX}")

# MinGW's gsi.exe imports libwinpthread-1.dll, which sits next to the compiler, not on a user's
# PATH. MINGW_BIN is that directory; the DLL goes beside gsi.exe.
if(MINGW_BIN AND EXISTS "${MINGW_BIN}/libwinpthread-1.dll")
    file(COPY "${MINGW_BIN}/libwinpthread-1.dll" DESTINATION "${DEST}/bin")
endif()
set(_staged_shared_lib "")
set(_staged_gsi_lib "")

if(SHARED)
    if(SYSTEM_NAME STREQUAL "Darwin")
        set(_src_lib "${SRC}/lib/libgambit.dylib")
        set(_staged_gsi_lib "${DEST}/lib/libgambitgsi.dylib")
    elseif(WIN32 OR SYSTEM_NAME STREQUAL "Windows")
        set(_src_lib "${SRC}/lib/libgambit.dll")
        set(_staged_gsi_lib "${DEST}/lib/libgambitgsi.dll")
    else()
        set(_src_lib "${SRC}/lib/libgambit.so")
        set(_staged_gsi_lib "${DEST}/lib/libgambitgsi.so")
    endif()

    if(NOT EXISTS "${_src_lib}")
        message(FATAL_ERROR "ZincGambitStage: shared Gambit library is missing: ${_src_lib}")
    endif()

    if(SHARED_LIB_DEST)
        file(MAKE_DIRECTORY "${SHARED_LIB_DEST}")
        file(COPY "${_src_lib}" DESTINATION "${SHARED_LIB_DEST}"
            FILE_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
        get_filename_component(_lib_name "${_src_lib}" NAME)
        set(_staged_shared_lib "${SHARED_LIB_DEST}/${_lib_name}")
    endif()

    if(SYSTEM_NAME STREQUAL "Darwin")
        find_program(_install_name_tool install_name_tool)
        if(_install_name_tool)
            if(_staged_shared_lib AND EXISTS "${_staged_shared_lib}")
                execute_process(COMMAND "${_install_name_tool}" -id "@rpath/libgambit.dylib" "${_staged_shared_lib}"
                    RESULT_VARIABLE _rc)
                if(NOT _rc EQUAL 0)
                    message(FATAL_ERROR "ZincGambitStage: install_name_tool failed on ${_staged_shared_lib}")
                endif()
            endif()
            if(EXISTS "${_staged_gsi_lib}")
                execute_process(COMMAND "${_install_name_tool}"
                    -id "@rpath/libgambitgsi.dylib"
                    -change "${_src_lib}" "@rpath/libgambit.dylib"
                    "${_staged_gsi_lib}"
                    RESULT_VARIABLE _rc)
                if(NOT _rc EQUAL 0)
                    message(FATAL_ERROR "ZincGambitStage: install_name_tool failed on ${_staged_gsi_lib}")
                endif()
            endif()
            execute_process(COMMAND "${_install_name_tool}"
                -change "${_src_lib}" "@rpath/libgambit.dylib"
                -change "${SRC}/lib/libgambitgsi.dylib" "@rpath/libgambitgsi.dylib"
                -add_rpath "@loader_path/../lib"
                -add_rpath "@loader_path/../../../Frameworks"
                "${_staged_gsi}"
                RESULT_VARIABLE _rc)
            if(NOT _rc EQUAL 0)
                message(FATAL_ERROR "ZincGambitStage: install_name_tool failed on ${_staged_gsi}")
            endif()
        endif()
    elseif(UNIX)
        find_program(_patchelf patchelf)
        if(_patchelf)
            # Works in build/bin/gambit/, AppDir/usr/bin/gambit/ (libgambit.so in usr/lib/), and relocation tests.
            execute_process(COMMAND "${_patchelf}" --set-rpath "$ORIGIN/../lib:$ORIGIN/../..:$ORIGIN/../../../lib" "${_staged_gsi}"
                RESULT_VARIABLE _rc)
            if(NOT _rc EQUAL 0)
                message(FATAL_ERROR "ZincGambitStage: patchelf failed on ${_staged_gsi}")
            endif()
            if(EXISTS "${_staged_gsi_lib}")
                execute_process(COMMAND "${_patchelf}" --set-rpath "$ORIGIN:$ORIGIN/../..:$ORIGIN/../../../lib" "${_staged_gsi_lib}"
                    RESULT_VARIABLE _rc)
                if(NOT _rc EQUAL 0)
                    message(FATAL_ERROR "ZincGambitStage: patchelf failed on ${_staged_gsi_lib}")
                endif()
            endif()
        else()
            message(WARNING "ZincGambitStage: patchelf not found; gsi RPATH left unmodified")
        endif()
    endif()
endif()

if(STRIP_BINARIES)
    if(NOT STRIP_TOOL)
        find_program(STRIP_TOOL strip)
    endif()
    if(STRIP_TOOL)
        if(SYSTEM_NAME STREQUAL "Darwin")
            set(_strip_flag -x)
        else()
            set(_strip_flag --strip-unneeded)
        endif()
        file(GLOB_RECURSE _o1_files "${DEST}/lib/*.o1")
        set(_to_strip "${_staged_gsi}" ${_o1_files})
        if(_staged_shared_lib AND EXISTS "${_staged_shared_lib}")
            list(APPEND _to_strip "${_staged_shared_lib}")
        endif()
        if(_staged_gsi_lib AND EXISTS "${_staged_gsi_lib}")
            list(APPEND _to_strip "${_staged_gsi_lib}")
        endif()
        execute_process(COMMAND "${STRIP_TOOL}" ${_strip_flag} ${_to_strip}
            RESULT_VARIABLE _rc)
        if(NOT _rc EQUAL 0)
            message(WARNING "ZincGambitStage: strip returned ${_rc}")
        endif()
    endif()
endif()

foreach(_lic LICENSE-APACHE-2.0 LICENSE-LGPL-2.1)
    if(LICENSES AND EXISTS "${LICENSES}/${_lic}")
        file(COPY "${LICENSES}/${_lic}" DESTINATION "${DEST}")
    endif()
endforeach()
