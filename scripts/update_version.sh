#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

if [[ $# -ne 1 ]]; then
  echo "Usage: $0 X.Y.Z" >&2
  exit 1
fi

version="$1"

if [[ ! "${version}" =~ ^([0-9]+)\.([0-9]+)\.([0-9]+)$ ]]; then
  echo "Version must match X.Y.Z" >&2
  exit 1
fi

major="${BASH_REMATCH[1]}"
minor="${BASH_REMATCH[2]}"
patch="${BASH_REMATCH[3]}"
version_code=$(( major * 10000 + minor * 100 + patch ))

replace_in_file() {
  local path="$1"
  local pattern="$2"
  local replacement="$3"

  if [[ ! -f "${path}" ]]; then
    echo "Missing file: ${path}" >&2
    exit 1
  fi

  sed -E -i "s|${pattern}|${replacement}|g" "${path}"
}

replace_in_file \
  "${repo_root}/CMakeLists.txt" \
  'project\(zinc VERSION [^ ]+ LANGUAGES C CXX\)' \
  "project(zinc VERSION ${version} LANGUAGES C CXX)"

replace_in_file \
  "${repo_root}/android/AndroidManifest.xml" \
  'android:versionCode="[0-9]+"' \
  "android:versionCode=\"${version_code}\""

replace_in_file \
  "${repo_root}/android/AndroidManifest.xml" \
  'android:versionName="[0-9]+\.[0-9]+\.[0-9]+"' \
  "android:versionName=\"${version}\""

replace_in_file \
  "${repo_root}/qml/dialogs/settings/AboutSettingsPage.qml" \
  'text: "Version [0-9]+\.[0-9]+\.[0-9]+"' \
  "text: \"Version ${version}\""

replace_in_file \
  "${repo_root}/src/main.cpp" \
  'app\.setApplicationVersion\("[0-9]+\.[0-9]+\.[0-9]+"\);' \
  "app.setApplicationVersion(\"${version}\");"

replace_in_file \
  "${repo_root}/install/wininstaller/config/config.xml" \
  '<Version>[0-9]+\.[0-9]+\.[0-9]+</Version>' \
  "<Version>${version}</Version>"

replace_in_file \
  "${repo_root}/install/wininstaller/packages/Zinc/meta/package.xml" \
  '<Version>[0-9]+\.[0-9]+\.[0-9]+</Version>' \
  "<Version>${version}</Version>"

echo "Updated app version to ${version} (Android versionCode ${version_code})"
