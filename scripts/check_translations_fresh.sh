#!/usr/bin/env bash
# Fails when i18n/*.ts is out of date with the sources (L6.3 in docs/localization-spec.md).
#
# Runs lupdate with the build's lupdate project on temporary copies of the .ts files, the same
# way the update_translations target does, and compares the result with the committed files.
# The source tree is not modified. Fix a failure with: ninja -C <build dir> update_translations
#
# Usage: check_translations_fresh.sh --build-dir DIR --lupdate PATH --lconvert PATH --generator PATH
#   --build-dir  a configured build directory (holds .lupdate/zinc_lupdate_project.cmake)
#   --generator  Qt's GenerateLUpdateProject.cmake (in the Qt6LinguistTools CMake directory)
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build_dir="" lupdate="" lconvert="" generator=""

while (( $# > 0 )); do
  case "$1" in
    --build-dir) build_dir="$(cd "$2" && pwd)"; shift 2 ;;
    --lupdate) lupdate="$2"; shift 2 ;;
    --lconvert) lconvert="$2"; shift 2 ;;
    --generator) generator="$2"; shift 2 ;;
    -h|--help) sed -n '2,11p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "unknown argument: $1" >&2; exit 2 ;;
  esac
done
for arg in build_dir lupdate lconvert generator; do
  [[ -n "${!arg}" ]] || { echo "missing --${arg//_/-}" >&2; exit 2; }
done

project_in="${build_dir}/.lupdate/zinc_lupdate_project.cmake"
[[ -f "${project_in}" ]] || { echo "no lupdate project in ${build_dir}; configure it first" >&2; exit 2; }

work="$(mktemp -d)"
trap 'rm -rf "${work}"' EXIT

cmake -DIN_FILE="${project_in}" -DOUT_FILE="${work}/project.json" -P "${generator}" >/dev/null
cp "${root}"/i18n/*.ts "${work}/"

# Point the project at the copies: i18n/zinc_<lang>.ts and the build's .lupdate/zinc_en.ts staging file.
I18N_DIR="${root}/i18n/" STAGING_DIR="${build_dir}/.lupdate/" WORK_DIR="${work}/" \
  perl -0pi -e 's/\Q$ENV{I18N_DIR}\E|\Q$ENV{STAGING_DIR}\E/$ENV{WORK_DIR}/g' "${work}/project.json"

"${lupdate}" -project "${work}/project.json" -no-obsolete -locations none -silent >/dev/null
# zinc_en.ts holds plural forms only (update_translations does the same).
"${lconvert}" -pluralonly -i "${work}/zinc_en.ts" -o "${work}/zinc_en.ts"

stale=0
for committed in "${root}"/i18n/*.ts; do
  name="$(basename "${committed}")"
  if ! diff -u --label "i18n/${name}" --label "lupdate" "${committed}" "${work}/${name}"; then
    stale=1
  fi
done

if (( stale )); then
  echo "Translation files are out of date; run: ninja -C <build dir> update_translations" >&2
  exit 1
fi
echo "Translation files are up to date"
