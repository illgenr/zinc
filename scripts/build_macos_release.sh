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
  done < <(find "${app_path}/Contents" -type f \( -name '*.dylib' -o -name '*.o1' -o -perm -111 \) -print0)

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
  assert_developer_id_signature "${app_path}/Contents/MacOS/zinc-extension-host"
  if [[ "${package_gambit}" == "ON" ]]; then
    # The Gambit helper and every precompiled library object (*.o1) it dlopens must carry our
    # signature: the hardened runtime's library validation refuses anything else.
    assert_developer_id_signature "${app_path}/Contents/MacOS/zinc-extension-host-gambit"
    if [[ -f "${app_path}/Contents/Frameworks/libgambit.dylib" ]]; then
      assert_developer_id_signature "${app_path}/Contents/Frameworks/libgambit.dylib"
    fi
    # Zinc's own gsi, which language services run (the signing loop signs it: it is executable).
    assert_developer_id_signature "${app_path}/Contents/Resources/gambit/bin/gsi"
    local object count=0
    while IFS= read -r -d '' object; do
      assert_developer_id_signature "${object}"
      count=$((count + 1))
    done < <(find "${app_path}/Contents/Resources/gambit/lib" -type f -name '*.o1' -print0)
    [[ "${count}" -gt 0 ]] || die "no signed Gambit library objects found in the bundle"
  fi
}

prune_and_strip_bundle() {
  local app_path="$1"
  local qml_dir="${app_path}/Contents/Resources/qml"
  if [[ -d "${qml_dir}" ]]; then
    find "${qml_dir}" -type f -name '*.qmltypes' -delete
    local rel_dir
    for rel_dir in \
      QtNetwork \
      QtQml/XmlListModel \
      QtQuick/Effects \
      QtQuick/LocalStorage \
      QtQuick/Particles \
      QtQuick/Shapes \
      QtQuick/Timeline \
      QtQuick/VectorImage \
      QtQuick/tooling \
      QtQuick/Controls/FluentWinUI3 \
      QtQuick/Controls/Imagine \
      QtQuick/Controls/Universal \
      QtQuick/Controls/Material \
      QtQuick/Controls/designer
    do
      rm -rf "${qml_dir:?}/${rel_dir}"
    done
  fi

  strip -x "${app_path}/Contents/MacOS/zinc"
  strip -x "${app_path}/Contents/MacOS/zinc-extension-host"
  if [[ "${package_gambit}" == "ON" ]]; then
    strip -x "${app_path}/Contents/MacOS/zinc-extension-host-gambit"
    if [[ -f "${app_path}/Contents/Frameworks/libgambit.dylib" ]]; then
      strip -x "${app_path}/Contents/Frameworks/libgambit.dylib"
    fi
    strip -x "${app_path}/Contents/Resources/gambit/bin/gsi"
    if [[ -f "${app_path}/Contents/Resources/gambit/lib/libgambitgsi.dylib" ]]; then
      strip -x "${app_path}/Contents/Resources/gambit/lib/libgambitgsi.dylib"
    fi
    find "${app_path}/Contents/Resources/gambit/lib" -type f -name '*.o1' -exec strip -x {} +
  fi
}

run_notarytool_submit() {
  local output_path="$1"
  shift

  xcrun notarytool submit "$@" --wait 2>&1 | tee "${output_path}"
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

  xcrun notarytool log "${submission_id}" "${notary_auth_args[@]}" "${log_output}" || true
}

notary_auth_args_from_env() {
  local profile="${ZINC_MACOS_NOTARY_PROFILE:-}"
  local apple_id="${ZINC_MACOS_NOTARY_APPLE_ID:-}"
  local team_id="${ZINC_MACOS_NOTARY_TEAM_ID:-}"
  local password="${ZINC_MACOS_NOTARY_PASSWORD:-}"

  if [[ -n "${profile}" ]]; then
    notary_auth_args=(--keychain-profile "${profile}")
    return 0
  fi

  [[ -n "${apple_id}" ]] || die "set ZINC_MACOS_NOTARY_APPLE_ID or ZINC_MACOS_NOTARY_PROFILE"
  [[ -n "${team_id}" ]] || die "set ZINC_MACOS_NOTARY_TEAM_ID or ZINC_MACOS_NOTARY_PROFILE"
  [[ -n "${password}" ]] || die "set ZINC_MACOS_NOTARY_PASSWORD or ZINC_MACOS_NOTARY_PROFILE"
  notary_auth_args=(--apple-id "${apple_id}" --team-id "${team_id}" --password "${password}")
}

# Submits a .zip or .dmg, waits for the result, and dies with Apple's log on failure.
notarize_upload() {
  local upload_path="$1"
  local submit_output="$2"
  local log_output="$3"

  if ! run_notarytool_submit "${submit_output}" "${upload_path}" "${notary_auth_args[@]}"; then
    fetch_notary_log_if_possible "${submit_output}" "${log_output}"
    die "notarization submission failed; see ${submit_output} and ${log_output}"
  fi

  if ! grep -F "status: Accepted" "${submit_output}" >/dev/null; then
    fetch_notary_log_if_possible "${submit_output}" "${log_output}"
    die "notarization was not accepted; see ${submit_output} and ${log_output}"
  fi
}

bundle_version() {
  /usr/libexec/PlistBuddy -c "Print :CFBundleVersion" "$1/Contents/Info.plist"
}

create_dmg() {
  local app_path="$1"
  local dmg_path="$2"
  local staging_dir="$3"

  rm -rf "${staging_dir}" "${dmg_path}"
  mkdir -p "${staging_dir}"
  ditto "${app_path}" "${staging_dir}/$(basename "${app_path}")"
  ln -s /Applications "${staging_dir}/Applications"

  hdiutil create -volname "${dmg_volume_name}" \
    -srcfolder "${staging_dir}" \
    -fs HFS+ -format ULMO -ov \
    "${dmg_path}"
  rm -rf "${staging_dir}"

  codesign --force --timestamp --sign "${identity}" "${dmg_path}"
  codesign --verify --verbose=2 "${dmg_path}"
  assert_developer_id_signature "${dmg_path}"
}

if [[ "$(uname -s)" != "Darwin" ]]; then
  die "macOS release signing must run on macOS"
fi

# Gambit helper and library sources are packaged unless ZINC_PACKAGE_GAMBIT=OFF.
package_gambit="${ZINC_PACKAGE_GAMBIT:-ON}"
[[ "${package_gambit}" == "ON" || "${package_gambit}" == "OFF" ]] || die "ZINC_PACKAGE_GAMBIT must be ON or OFF"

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
dmg_volume_name="${ZINC_MACOS_DMG_VOLUME_NAME:-Zinc}"
dmg_staging_dir="${output_dir}/dmg-staging"
dmg_notary_submit_output="${output_dir}/zinc-dmg-notarization-submit.txt"
dmg_notary_log_output="${output_dir}/zinc-dmg-notarization-log.json"
notarize="${ZINC_MACOS_NOTARIZE:-OFF}"
make_dmg="${ZINC_MACOS_DMG:-OFF}"
notary_auth_args=()

if [[ "${notarize}" == "ON" ]]; then
  require_command xcrun
  notary_auth_args_from_env
fi
if [[ "${make_dmg}" == "ON" ]]; then
  require_command hdiutil
fi

[[ -x "${macdeployqt}" ]] || die "macdeployqt not found or not executable: ${macdeployqt}"

cmake -S "${repo_root}" -B "${build_dir}" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="${cmake_prefix_path}" \
  -DZINC_BUILD_TESTS=OFF \
  -DZINC_EXTENSIONS=ON \
  -DZINC_GAMBIT_HELPER="${package_gambit}" \
  -DZINC_LTO=ON

cmake --build "${build_dir}" --parallel

[[ -d "${source_app}" ]] || die "expected app bundle was not produced: ${source_app}"
# Desktop extension helper (src/extensions), built into the bundle beside zinc.
[[ -x "${source_app}/Contents/MacOS/zinc-extension-host" ]] \
  || die "expected extension helper was not produced: ${source_app}/Contents/MacOS/zinc-extension-host"

if [[ "${package_gambit}" == "ON" ]]; then
  # Gambit helper beside zinc and the library sources `import` loads (Contents/Resources/gambit).
  [[ -x "${source_app}/Contents/MacOS/zinc-extension-host-gambit" ]] \
    || die "expected Gambit helper was not produced: ${source_app}/Contents/MacOS/zinc-extension-host-gambit"
  [[ -f "${source_app}/Contents/Resources/gambit/lib/srfi/1/1.sld" ]] \
    || die "expected Gambit library sources are missing: ${source_app}/Contents/Resources/gambit/lib"
  [[ -x "${source_app}/Contents/Resources/gambit/bin/gsi" ]] \
    || die "expected Gambit interpreter is missing: ${source_app}/Contents/Resources/gambit/bin/gsi"
fi

mkdir -p "${output_dir}"
rm -rf "${signed_app}" "${zip_path}"
ditto "${source_app}" "${signed_app}"

deploy_args=(
  "${signed_app}"
  "-qmldir=${repo_root}/qml"
  "-executable=${signed_app}/Contents/MacOS/zinc-extension-host"
  -always-overwrite
  -appstore-compliant
  -verbose=1
  "-sign-for-notarization=${identity}"
)

if [[ "${package_gambit}" == "ON" ]]; then
  deploy_args+=("-executable=${signed_app}/Contents/MacOS/zinc-extension-host-gambit")
fi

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

prune_and_strip_bundle "${signed_app}"

sign_final_bundle "${signed_app}"
verify_final_bundle "${signed_app}"
spctl --assess --type execute --verbose=4 "${signed_app}" || {
  warn "Gatekeeper assessment did not accept the app before notarization."
  warn "This is expected for a new Developer ID build until it is notarized and stapled."
}

if [[ "${notarize}" == "ON" ]]; then
  ditto -c -k --keepParent "${signed_app}" "${zip_path}"
  notarize_upload "${zip_path}" "${notary_submit_output}" "${notary_log_output}"
  xcrun stapler staple "${signed_app}"
  spctl --assess --type execute --verbose=4 "${signed_app}"
fi

echo "macOS release bundle is ready: ${signed_app}"

if [[ "${make_dmg}" == "ON" ]]; then
  dmg_path="${ZINC_MACOS_DMG_PATH:-${output_dir}/Zinc-$(bundle_version "${signed_app}").dmg}"
  create_dmg "${signed_app}" "${dmg_path}" "${dmg_staging_dir}"

  if [[ "${notarize}" == "ON" ]]; then
    notarize_upload "${dmg_path}" "${dmg_notary_submit_output}" "${dmg_notary_log_output}"
    xcrun stapler staple "${dmg_path}"
    xcrun stapler validate "${dmg_path}"
    spctl --assess --type open --context context:primary-signature --verbose=4 "${dmg_path}"
  else
    warn "DMG is signed but not notarized; set ZINC_MACOS_NOTARIZE=ON before distributing it."
  fi

  echo "macOS DMG is ready: ${dmg_path}"
fi
