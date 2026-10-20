cmake_minimum_required(VERSION 3.20)

# Checks that the Linux desktop entry and AppStream metainfo carry each translated UI language
# (L5.2). Usage: cmake -DZINC_DESKTOP_FILE=... -DZINC_METAINFO_FILE=... -DZINC_LANGUAGES="ja;..." -P ...

function(assert_contains haystack needle context)
  string(FIND "${haystack}" "${needle}" _pos)
  if(_pos EQUAL -1)
    message(FATAL_ERROR "Missing expected content (${context}): ${needle}")
  endif()
endfunction()

foreach(_var ZINC_DESKTOP_FILE ZINC_METAINFO_FILE)
  if(NOT EXISTS "${${_var}}")
    message(FATAL_ERROR "Expected file to exist: ${${_var}}")
  endif()
endforeach()

file(READ "${ZINC_DESKTOP_FILE}" _desktop)
file(READ "${ZINC_METAINFO_FILE}" _metainfo)

foreach(_lang IN LISTS ZINC_LANGUAGES)
  assert_contains("${_desktop}" "\nComment[${_lang}]=" "desktop entry comment")
  assert_contains("${_desktop}" "\nGenericName[${_lang}]=" "desktop entry generic name")
  assert_contains("${_metainfo}" "<summary xml:lang=\"${_lang}\">" "AppStream summary")
  assert_contains("${_metainfo}" "<p xml:lang=\"${_lang}\">" "AppStream description")
  assert_contains("${_metainfo}" "<lang>${_lang}</lang>" "AppStream languages")
endforeach()

message(STATUS "Linux metadata has entries for: ${ZINC_LANGUAGES}")
