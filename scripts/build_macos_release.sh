#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

die() {
  echo "error: $*" >&2
  exit 1
}

warn() {
  echo "warning: $*" >&2
}

require_command() {
  command -v "$1" >/dev/null 2>&1 || die "$1 is required on PATH"
}

require_developer_id_identity() {
  local identity_line

  identity_line="$(security find-identity -v -p codesigning | grep -F -- "${identity}" | head -n 1 || true)"
  [[ -n "${identity_line}" ]] || die "codesigning identity not found in the keychain: ${identity}"

  if [[ "${identity_line}" != *"Developer ID Application:"* ]]; then
    die "notarization requires a Developer ID Application certificate; matched identity was: ${identity_line}"
  fi
}

assert_developer_id_signature() {
  local path="$1"
  local details

  details="$(codesign -dv --verbose=4 "${path}" 2>&1 || true)"

  if [[ "${details}" != *"Authority=Developer ID Application:"* ]]; then
    echo "${details}" >&2
    die "not signed with a Developer ID Application certificate: ${path}"
  fi

  if [[ "${details}" != *"Authority=Developer ID Certification Authority"* ]]; then
    echo "${details}" >&2
    die "missing Developer ID certificate authority chain: ${path}"
  fi
}

sign_final_bundle() {
  local app_path="$1"

  if command -v xattr >/dev/null 2>&1; then
    xattr -cr "${app_path}"
  fi

  while IFS= read -r -d '' binary; do
    codesign --force --options runtime --timestamp --sign "${identity}" "${binary}"
  done < <(find "${app_path}/Contents" -type f \( -name '*.dylib' -o -perm -111 \) -print0)

  while IFS= read -r -d '' framework; do
    codesign --force --options runtime --timestamp --sign "${identity}" "${framework}"
  done < <(find "${app_path}/Contents" -type d -name '*.framework' -print0)

  codesign --force --options runtime --timestamp --sign "${identity}" "${app_path}"
}

verify_final_bundle() {
  local app_path="$1"

  codesign --verify --deep --strict --verbose=2 "${app_path}"
  assert_developer_id_signature "${app_path}"
  assert_developer_id_signature "${app_path}/Contents/MacOS/zinc"
}

run_notarytool_submit() {
  local output_path="$1"
  shift

  if xcrun notarytool submit "$@" --wait 2>&1 | tee "${output_path}"; then
    return 0
  fi

  return $?
}

run_macdeployqt() {
  local output_path="$1"
  shift

  if "$@" >"${output_path}" 2>&1; then
    grep -Ev \
      'libqsql(odbc|psql)\.dylib|Skip plugin "libqsql(odbc|psql)\.dylib"|libmimerapi\.dylib|no file at "/usr/local/lib/libmimerapi\.dylib"' \
      "${output_path}" || true
    return 0
  fi

  cat "${output_path}" >&2
  return 1
}

fetch_notary_log_if_possible() {
  local submit_output="$1"
  local log_output="$2"
  local submission_id

  submission_id="$(sed -n 's/^  id: //p' "${submit_output}" | head -n 1)"
  [[ -n "${submission_id}" ]] || return 0

  if [[ -n "${profile:-}" ]]; then
    xcrun notarytool log "${submission_id}" --keychain-profile "${profile}" "${log_output}" || true
  else
    xcrun notarytool log "${submission_id}" \
      --apple-id "${apple_id}" \
      --team-id "${team_id}" \
      --password "${password}" \
      "${log_output}" || true
  fi
}

if [[ "$(uname -s)" != "Darwin" ]]; then
  die "macOS release signing must run on macOS"
fi

identity="${ZINC_MACOS_CODESIGN_IDENTITY:-}"
[[ -n "${identity}" ]] || die "set ZINC_MACOS_CODESIGN_IDENTITY to your 'Developer ID Application: ...' certificate name"

require_command cmake
require_command codesign
require_command security
require_command spctl

require_developer_id_identity

qt_root="${QT_ROOT:-${HOME}/Qt/6.10.2/macos}"
cmake_prefix_path="${CMAKE_PREFIX_PATH:-${qt_root}/lib/cmake}"
macdeployqt="${MACDEPLOYQT:-${qt_root}/bin/macdeployqt}"
build_dir="${ZINC_MACOS_BUILD_DIR:-${repo_root}/build/build-macos-release}"
output_dir="${ZINC_MACOS_OUTPUT_DIR:-${repo_root}/build/macos}"
bundle_name="${ZINC_MACOS_BUNDLE_NAME:-zinc.app}"
source_app="${build_dir}/bin/${bundle_name}"
signed_app="${output_dir}/${bundle_name}"
zip_path="${output_dir}/zinc-notarization.zip"
notary_submit_output="${output_dir}/zinc-notarization-submit.txt"
notary_log_output="${output_dir}/zinc-notarization-log.json"
macdeployqt_output="${output_dir}/zinc-macdeployqt.txt"

[[ -x "${macdeployqt}" ]] || die "macdeployqt not found or not executable: ${macdeployqt}"

cmake -S "${repo_root}" -B "${build_dir}" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="${cmake_prefix_path}" \
  -DZINC_BUILD_TESTS=OFF

cmake --build "${build_dir}" --parallel

[[ -d "${source_app}" ]] || die "expected app bundle was not produced: ${source_app}"

mkdir -p "${output_dir}"
rm -rf "${signed_app}" "${zip_path}"
ditto "${source_app}" "${signed_app}"

deploy_args=(
  "${signed_app}"
  "-qmldir=${repo_root}/qml"
  -always-overwrite
  -appstore-compliant
  -verbose=1
  "-sign-for-notarization=${identity}"
)

run_macdeployqt "${macdeployqt_output}" "${macdeployqt}" "${deploy_args[@]}"

sql_driver_dir="${signed_app}/Contents/PlugIns/sqldrivers"
if [[ -d "${sql_driver_dir}" ]]; then
  while IFS= read -r -d '' driver; do
    case "$(basename "${driver}")" in
      libqsqlite.dylib) ;;
      *) rm -f "${driver}" ;;
    esac
  done < <(find "${sql_driver_dir}" -type f -name 'libqsql*.dylib' -print0)
fi

sign_final_bundle "${signed_app}"
verify_final_bundle "${signed_app}"
spctl --assess --type execute --verbose=4 "${signed_app}" || {
  warn "Gatekeeper assessment did not accept the app before notarization."
  warn "This is expected for a new Developer ID build until it is notarized and stapled."
}

if [[ "${ZINC_MACOS_NOTARIZE:-OFF}" == "ON" ]]; then
  require_command xcrun

  profile="${ZINC_MACOS_NOTARY_PROFILE:-}"
  apple_id="${ZINC_MACOS_NOTARY_APPLE_ID:-}"
  team_id="${ZINC_MACOS_NOTARY_TEAM_ID:-}"
  password="${ZINC_MACOS_NOTARY_PASSWORD:-}"
  ditto -c -k --keepParent "${signed_app}" "${zip_path}"

  if [[ -n "${profile}" ]]; then
    if ! run_notarytool_submit "${notary_submit_output}" "${zip_path}" --keychain-profile "${profile}"; then
      fetch_notary_log_if_possible "${notary_submit_output}" "${notary_log_output}"
      die "notarization submission failed; see ${notary_submit_output} and ${notary_log_output}"
    fi
  else
    [[ -n "${apple_id}" ]] || die "set ZINC_MACOS_NOTARY_APPLE_ID or ZINC_MACOS_NOTARY_PROFILE"
    [[ -n "${team_id}" ]] || die "set ZINC_MACOS_NOTARY_TEAM_ID or ZINC_MACOS_NOTARY_PROFILE"
    [[ -n "${password}" ]] || die "set ZINC_MACOS_NOTARY_PASSWORD or ZINC_MACOS_NOTARY_PROFILE"
    if ! run_notarytool_submit "${notary_submit_output}" "${zip_path}" \
      --apple-id "${apple_id}" \
      --team-id "${team_id}" \
      --password "${password}"; then
      fetch_notary_log_if_possible "${notary_submit_output}" "${notary_log_output}"
      die "notarization submission failed; see ${notary_submit_output} and ${notary_log_output}"
    fi
  fi

  if grep -F "status: Invalid" "${notary_submit_output}" >/dev/null; then
    fetch_notary_log_if_possible "${notary_submit_output}" "${notary_log_output}"
    die "notarization failed; see ${notary_submit_output} and ${notary_log_output}"
  fi

  xcrun stapler staple "${signed_app}"
  spctl --assess --type execute --verbose=4 "${signed_app}"
fi

echo "macOS release bundle is ready: ${signed_app}"
