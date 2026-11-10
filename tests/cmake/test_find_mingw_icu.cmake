# Self-test for cmake/ZincFindMingwIcu.cmake (cmake -P, runs on any host).
# Builds fake ICU install trees in a temporary directory and checks which one
# the finder picks.
cmake_minimum_required(VERSION 3.16)

include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ZincFindMingwIcu.cmake")

set(_root "${CMAKE_CURRENT_BINARY_DIR}/zinc_find_mingw_icu_test")
file(REMOVE_RECURSE "${_root}")

function(_make_icu prefix)
    cmake_parse_arguments(ARG "MINGW;MSVC" "" "" ${ARGN})
    file(WRITE "${prefix}/include/unicode/uvernum.h" "#define U_ICU_VERSION_MAJOR_NUM 77\n")
    file(WRITE "${prefix}/bin/icuuc77.dll" "")
    file(WRITE "${prefix}/bin/icudt77.dll" "")
    if(ARG_MINGW)
        file(WRITE "${prefix}/lib/libicuuc.dll.a" "")
    endif()
    if(ARG_MSVC)
        file(WRITE "${prefix}/lib/icuuc.lib" "")
    endif()
endfunction()

function(_expect name actual expected)
    if(NOT "${actual}" STREQUAL "${expected}")
        message(FATAL_ERROR "${name}: expected '${expected}', got '${actual}'")
    endif()
    message(STATUS "ok: ${name}")
endfunction()

# The candidate list covers <drive>:/code/icu-mingw64 and <drive>:/icu-mingw64.
zinc_mingw_icu_candidates(_candidates DRIVES C F)
_expect("candidates"
    "${_candidates}"
    "C:/code/icu-mingw64;C:/icu-mingw64;F:/code/icu-mingw64;F:/icu-mingw64")

# No candidate exists: empty result.
zinc_find_mingw_icu_root(_found CANDIDATES "${_root}/none" "${_root}/also-none")
_expect("nothing found" "${_found}" "")

# An MSVC ICU build is skipped; a later MinGW build is taken.
_make_icu("${_root}/msvc" MSVC)
_make_icu("${_root}/mingw" MINGW)
zinc_find_mingw_icu_root(_found CANDIDATES "${_root}/msvc" "${_root}/mingw")
_expect("skips MSVC build" "${_found}" "${_root}/mingw")

# The first valid MinGW build wins.
_make_icu("${_root}/mingw2" MINGW)
zinc_find_mingw_icu_root(_found CANDIDATES "${_root}/mingw2" "${_root}/mingw")
_expect("first valid wins" "${_found}" "${_root}/mingw2")

# A tree without the runtime DLLs is skipped.
file(WRITE "${_root}/nodll/include/unicode/uvernum.h" "")
file(WRITE "${_root}/nodll/lib/libicuuc.dll.a" "")
zinc_find_mingw_icu_root(_found CANDIDATES "${_root}/nodll" "${_root}/mingw")
_expect("needs runtime DLLs" "${_found}" "${_root}/mingw")

file(REMOVE_RECURSE "${_root}")
message(STATUS "All ZincFindMingwIcu tests passed")
