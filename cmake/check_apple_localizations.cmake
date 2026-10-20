cmake_minimum_required(VERSION 3.20)

# Checks the iOS/macOS localization wiring without an Apple build (L5.4): every UI language has
# an InfoPlist.strings, and CMakeLists.txt bundles them and writes CFBundleLocalizations.
# Usage: cmake -DZINC_SOURCE_DIR=... -DZINC_LANGUAGES="en;ja" -P cmake/check_apple_localizations.cmake

if(NOT DEFINED ZINC_SOURCE_DIR)
  get_filename_component(_script_dir "${CMAKE_CURRENT_LIST_FILE}" DIRECTORY)
  get_filename_component(ZINC_SOURCE_DIR "${_script_dir}" DIRECTORY)
endif()

foreach(_lang IN LISTS ZINC_LANGUAGES)
  set(_strings "${ZINC_SOURCE_DIR}/install/apple/${_lang}.lproj/InfoPlist.strings")
  if(NOT EXISTS "${_strings}")
    message(FATAL_ERROR "Missing ${_strings}")
  endif()
  file(READ "${_strings}" _contents)
  string(FIND "${_contents}" "CFBundleDisplayName" _pos)
  if(_pos EQUAL -1)
    message(FATAL_ERROR "${_strings} has no CFBundleDisplayName")
  endif()
endforeach()

file(READ "${ZINC_SOURCE_DIR}/CMakeLists.txt" _cmakelists)
foreach(_needle "install/apple/" "cmake/set_bundle_localizations.cmake")
  string(FIND "${_cmakelists}" "${_needle}" _pos)
  if(_pos EQUAL -1)
    message(FATAL_ERROR "CMakeLists.txt does not reference ${_needle}")
  endif()
endforeach()

message(STATUS "Apple bundle localizations: ${ZINC_LANGUAGES}")
