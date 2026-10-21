cmake_minimum_required(VERSION 3.20)

# Checks that Android's per-app language list matches the UI languages (L5.3).
# Usage: cmake -DZINC_SOURCE_DIR=... -DZINC_LANGUAGES="en;ja" -P cmake/check_android_locales.cmake

if(NOT DEFINED ZINC_SOURCE_DIR)
  get_filename_component(_script_dir "${CMAKE_CURRENT_LIST_FILE}" DIRECTORY)
  get_filename_component(ZINC_SOURCE_DIR "${_script_dir}" DIRECTORY)
endif()

set(_config_path "${ZINC_SOURCE_DIR}/android/res/xml/locales_config.xml")
set(_manifest_path "${ZINC_SOURCE_DIR}/android/AndroidManifest.xml")
foreach(_path "${_config_path}" "${_manifest_path}")
  if(NOT EXISTS "${_path}")
    message(FATAL_ERROR "Expected file to exist: ${_path}")
  endif()
endforeach()

file(READ "${_config_path}" _config)
file(READ "${_manifest_path}" _manifest)

string(FIND "${_manifest}" "android:localeConfig=\"@xml/locales_config\"" _pos)
if(_pos EQUAL -1)
  message(FATAL_ERROR "AndroidManifest.xml does not set android:localeConfig=\"@xml/locales_config\"")
endif()

string(REGEX MATCHALL "<locale android:name=\"[^\"]+\"" _entries "${_config}")
set(_listed)
foreach(_entry IN LISTS _entries)
  string(REGEX REPLACE "<locale android:name=\"([^\"]+)\"" "\\1" _code "${_entry}")
  list(APPEND _listed "${_code}")
endforeach()
set(_expected ${ZINC_LANGUAGES})
list(SORT _listed)
list(SORT _expected)
if(NOT _listed STREQUAL _expected)
  message(FATAL_ERROR "locales_config.xml lists '${_listed}', the UI languages are '${_expected}'")
endif()

message(STATUS "Android per-app languages: ${_listed}")
