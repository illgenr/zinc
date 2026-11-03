#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

if [[ $# -lt 1 || $# -gt 2 ]]; then
  echo "Usage: $0 X.Y.Z [YYYY-MM-DD]" >&2
  exit 1
fi

version="$1"
release_date="${2:-$(date +%Y-%m-%d)}"

if [[ ! "${release_date}" =~ ^[0-9]{4}-[0-9]{2}-[0-9]{2}$ ]]; then
  echo "Release date must match YYYY-MM-DD" >&2
  exit 1
fi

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

  # -i.bak works with both GNU and BSD (macOS) sed.
  sed -E -i.bak "s|${pattern}|${replacement}|g" "${path}"
  rm -f "${path}.bak"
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
  "${repo_root}/install/wininstaller/config/config.xml" \
  '<Version>[0-9]+\.[0-9]+\.[0-9]+</Version>' \
  "<Version>${version}</Version>"

replace_in_file \
  "${repo_root}/install/wininstaller/packages/Zinc/meta/package.xml" \
  '<Version>[0-9]+\.[0-9]+\.[0-9]+</Version>' \
  "<Version>${version}</Version>"

replace_in_file \
  "${repo_root}/install/wininstaller/packages/Zinc/meta/package.xml" \
  '<ReleaseDate>[0-9]{4}-[0-9]{2}-[0-9]{2}</ReleaseDate>' \
  "<ReleaseDate>${release_date}</ReleaseDate>"

# The AppStream release entry takes its version from CMake; only the date is stored here.
replace_in_file \
  "${repo_root}/install/linux/zinc.metainfo.xml.in" \
  '(<release version="@PROJECT_VERSION@" date=")[0-9]{4}-[0-9]{2}-[0-9]{2}(")' \
  "\\1${release_date}\\2"

echo "Updated app version to ${version} (Android versionCode ${version_code}, release date ${release_date})"
