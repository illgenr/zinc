cmake_minimum_required(VERSION 3.20)

# Writes CFBundleLocalizations into a built app's Info.plist, so iOS and macOS offer the
# app's UI languages in per-app language settings (L5.4). Runs after the build, before signing.
# Usage: cmake -DZINC_INFO_PLIST=.../Info.plist -DZINC_LANGUAGES="en;ja" -P ...

set(_plistbuddy /usr/libexec/PlistBuddy)
if(NOT EXISTS "${ZINC_INFO_PLIST}")
  message(FATAL_ERROR "Info.plist not found: ${ZINC_INFO_PLIST}")
endif()

# Delete fails when the key is absent; that is fine.
execute_process(COMMAND "${_plistbuddy}" -c "Delete :CFBundleLocalizations" "${ZINC_INFO_PLIST}"
  OUTPUT_QUIET ERROR_QUIET)
set(_commands -c "Add :CFBundleLocalizations array")
set(_index 0)
foreach(_lang IN LISTS ZINC_LANGUAGES)
  list(APPEND _commands -c "Add :CFBundleLocalizations:${_index} string ${_lang}")
  math(EXPR _index "${_index} + 1")
endforeach()
execute_process(COMMAND "${_plistbuddy}" ${_commands} "${ZINC_INFO_PLIST}" RESULT_VARIABLE _result)
if(NOT _result EQUAL 0)
  message(FATAL_ERROR "PlistBuddy failed (${_result}) on ${ZINC_INFO_PLIST}")
endif()
