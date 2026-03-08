cmake_minimum_required(VERSION 3.20)

if(NOT DEFINED ZINC_SOURCE_DIR)
  get_filename_component(_script_dir "${CMAKE_CURRENT_LIST_FILE}" DIRECTORY)
  get_filename_component(ZINC_SOURCE_DIR "${_script_dir}" DIRECTORY)
endif()

function(assert_file_exists path)
  if(NOT EXISTS "${path}")
    message(FATAL_ERROR "Expected file to exist: ${path}")
  endif()
endfunction()

function(assert_contains haystack needle context)
  string(FIND "${haystack}" "${needle}" _pos)
  if(_pos EQUAL -1)
    message(FATAL_ERROR "Missing expected content (${context}): ${needle}")
  endif()
endfunction()

set(_storyboard_path "${ZINC_SOURCE_DIR}/ios/LaunchScreen.storyboard")
set(_launch_icon_path "${ZINC_SOURCE_DIR}/ios/launch-icon.png")
set(_cmakelists_path "${ZINC_SOURCE_DIR}/CMakeLists.txt")

assert_file_exists("${_storyboard_path}")
assert_file_exists("${_launch_icon_path}")
assert_file_exists("${_cmakelists_path}")

file(READ "${_storyboard_path}" _storyboard)
file(READ "${_cmakelists_path}" _cmakelists)

assert_contains("${_storyboard}" "image=\"launch-icon\"" "launch storyboard image reference")
assert_contains("${_cmakelists}" "XCODE_ATTRIBUTE_INFOPLIST_KEY_UILaunchStoryboardName LaunchScreen" "Info.plist launch storyboard key")
assert_contains("${_cmakelists}" "ios/LaunchScreen.storyboard" "launch storyboard included in app target")
assert_contains("${_cmakelists}" "ios/launch-icon.png" "launch icon included in app target")

message(STATUS "iOS launch screen icon wiring looks consistent.")
