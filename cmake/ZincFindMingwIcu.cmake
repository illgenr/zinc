# Locates a MinGW build of ICU on Windows when ICU_ROOT is not given.
# Nuspell needs ICU's C++ API, so a prebuilt MSVC ICU cannot be used; an
# install only counts when it has the MinGW import library and runtime DLLs.

# Default install locations, per drive: <D>:/code/icu-mingw64, <D>:/icu-mingw64.
function(zinc_mingw_icu_candidates out_var)
    cmake_parse_arguments(ARG "" "" "DRIVES" ${ARGN})
    set(candidates)
    foreach(drive IN LISTS ARG_DRIVES)
        list(APPEND candidates "${drive}:/code/icu-mingw64" "${drive}:/icu-mingw64")
    endforeach()
    set(${out_var} "${candidates}" PARENT_SCOPE)
endfunction()

function(_zinc_is_mingw_icu_root prefix out_var)
    file(GLOB uc_dlls "${prefix}/bin/icuuc[0-9]*.dll")
    if(EXISTS "${prefix}/include/unicode/uvernum.h"
            AND EXISTS "${prefix}/lib/libicuuc.dll.a"
            AND uc_dlls)
        set(${out_var} TRUE PARENT_SCOPE)
    else()
        set(${out_var} FALSE PARENT_SCOPE)
    endif()
endfunction()

# First candidate that is a MinGW ICU install, or "" when none is.
function(zinc_find_mingw_icu_root out_var)
    cmake_parse_arguments(ARG "" "" "CANDIDATES" ${ARGN})
    foreach(candidate IN LISTS ARG_CANDIDATES)
        _zinc_is_mingw_icu_root("${candidate}" valid)
        if(valid)
            set(${out_var} "${candidate}" PARENT_SCOPE)
            return()
        endif()
    endforeach()
    set(${out_var} "" PARENT_SCOPE)
endfunction()
