cmake_minimum_required(VERSION 3.20)

# Checks the iOS local network wiring without an Apple build: the app's Info.plist template
# explains local network use (the iOS permission prompt), every UI language translates that
# text, and the multicast entitlement that device discovery needs is available to the build.
# Usage: cmake -DZINC_SOURCE_DIR=... -DZINC_LANGUAGES="en;ja" -P cmake/check_ios_local_network.cmake

if(NOT DEFINED ZINC_SOURCE_DIR)
  get_filename_component(_script_dir "${CMAKE_CURRENT_LIST_FILE}" DIRECTORY)
  get_filename_component(ZINC_SOURCE_DIR "${_script_dir}" DIRECTORY)
endif()

function(assert_contains path needle context)
  if(NOT EXISTS "${path}")
    message(FATAL_ERROR "Expected file to exist: ${path}")
  endif()
  file(READ "${path}" _contents)
  string(FIND "${_contents}" "${needle}" _pos)
  if(_pos EQUAL -1)
    message(FATAL_ERROR "Missing expected content (${context}) in ${path}: ${needle}")
  endif()
endfunction()

set(_plist "${ZINC_SOURCE_DIR}/ios/Info.plist.in")
set(_entitlements "${ZINC_SOURCE_DIR}/ios/zinc-multicast.entitlements")
set(_cmakelists "${ZINC_SOURCE_DIR}/CMakeLists.txt")

assert_contains("${_plist}" "<key>NSLocalNetworkUsageDescription</key>" "local network prompt text")
assert_contains("${_plist}" "<key>UILaunchStoryboardName</key>" "launch storyboard key")
assert_contains("${_entitlements}" "<key>com.apple.developer.networking.multicast</key>"
  "multicast entitlement")
assert_contains("${_cmakelists}" "ios/Info.plist.in" "Info.plist template used by the app")
assert_contains("${_cmakelists}" "ios/zinc-multicast.entitlements" "entitlements used by the app")
# The multicast entitlement is enabled per App ID, so the bundle ID must be the registered one.
assert_contains("${_cmakelists}" "set(ZINC_APPLE_BUNDLE_ID com.zincnotes.zinc" "registered iOS and macOS bundle ID")
assert_contains("${_cmakelists}" "XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER \"\${ZINC_APPLE_BUNDLE_ID}\""
  "bundle ID used for signing")

foreach(_lang IN LISTS ZINC_LANGUAGES)
  assert_contains("${ZINC_SOURCE_DIR}/install/apple/${_lang}.lproj/InfoPlist.strings"
    "NSLocalNetworkUsageDescription" "translated local network prompt text")
endforeach()

message(STATUS "iOS local network wiring looks consistent.")
