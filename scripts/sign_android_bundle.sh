#!/usr/bin/env bash
# Signs a release Android App Bundle (.aab) or APK with the upload key.
#
#   .aab  copied to <name>-signed.aab and signed with jarsigner
#         (SHA256withRSA / SHA-256), the format Google Play accepts.
#   .apk  zipaligned (16 KB pages) to <name>-signed.apk, with any -unsigned
#         suffix dropped, then signed with apksigner (v1-v3 schemes), as
#         Android 11+ requires for installs.
#
# The signature is verified afterwards; on failure the signed copy is removed.
# The versionName in the AndroidManifest.xml the file was built from must
# match project(zinc VERSION ...) in CMakeLists.txt.
#
# Settings (environment variables):
#   ZINC_ANDROID_KEYSTORE        Keystore path (default: ~/.android/upload.keystore)
#   ZINC_ANDROID_KEY_ALIAS       Key alias (default: upload)
#   ZINC_ANDROID_KEYSTORE_PASS   Keystore password, read from the environment
#                                and never put on the command line.
#                                Unset: the signing tool prompts for it.
#   ZINC_ANDROID_KEY_PASS        Key password, if it differs from the keystore's.
#   ZINC_ANDROID_BUILD_DIR       Build dir to look in when no file is given
#                                (default: build-android-release, then build-android)
#   ZINC_ANDROID_BUILD_TOOLS     SDK build-tools dir with apksigner and zipalign
#                                (default: newest under $ANDROID_SDK_ROOT,
#                                $ANDROID_HOME or ~/Android/Sdk)
#
# Usage: scripts/sign_android_bundle.sh [--dry-run] [--skip-version-check] [FILE]
#   FILE   unsigned .aab or .apk. Default: the newest of
#          <build dir>/android-build/build/outputs/bundle/release/android-build-release.aab
#          <build dir>/android-build/build/outputs/apk/release/android-build-release-unsigned.apk
#   --dry-run    print the commands without running them
#   --skip-version-check  sign even if versionName differs from CMakeLists.txt
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

die() {
  echo "sign_android_bundle: $*" >&2
  exit 1
}

usage() {
  sed -n '2,/^set -euo/p' "${BASH_SOURCE[0]}" | sed '$d; s/^# \{0,1\}//'
}

project_version() {
  sed -nE 's/^project\(zinc VERSION ([0-9]+\.[0-9]+\.[0-9]+).*/\1/p' "${repo_root}/CMakeLists.txt" | head -n 1
}

# Prints the value of android:<attr>="..." from a manifest.
manifest_attr() {
  sed -nE "s/.*android:$2=\"([^\"]*)\".*/\1/p" "$1" | head -n 1
}

# foo.aab -> foo-signed.aab; foo-unsigned.apk -> foo-signed.apk.
signed_path_for() {
  local base="${1%.*}" ext="${1##*.}"
  echo "${base%-unsigned}-signed.${ext}"
}

# Gradle writes outputs under <android-build>/build/outputs/; the manifest it
# packaged sits in <android-build>/.
manifest_for() {
  local dir="${1%%/build/outputs/*}"
  [[ "${dir}" != "$1" ]] || return 0
  echo "${dir%/}/AndroidManifest.xml"
}

# The newest existing release output in the given build dirs.
default_input() {
  local dir path newest=""
  for dir in "$@"; do
    [[ "${dir}" = /* ]] || dir="${repo_root}/${dir}"
    for path in \
        "${dir}/android-build/build/outputs/bundle/release/android-build-release.aab" \
        "${dir}/android-build/build/outputs/apk/release/android-build-release-unsigned.apk"; do
      [[ -f "${path}" ]] || continue
      [[ -n "${newest}" && ! "${path}" -nt "${newest}" ]] || newest="${path}"
    done
  done
  echo "${newest}"
}

# Directory holding apksigner and zipalign, or empty if none was found.
find_build_tools() {
  if [[ -n "${ZINC_ANDROID_BUILD_TOOLS:-}" ]]; then
    echo "${ZINC_ANDROID_BUILD_TOOLS}"
    return
  fi
  local sdk="${ANDROID_SDK_ROOT:-${ANDROID_HOME:-${HOME}/Android/Sdk}}"
  local newest
  newest="$(ls -1 "${sdk}/build-tools" 2>/dev/null | sort -V | tail -n 1)"
  if [[ -n "${newest}" ]]; then
    echo "${sdk}/build-tools/${newest}"
  elif command -v apksigner >/dev/null 2>&1; then
    dirname "$(command -v apksigner)"
  fi
}

run() {
  if [[ "${dry_run}" == 1 ]]; then
    printf '%q ' "$@"
    echo
  else
    "$@"
  fi
}

remove_and_die() {
  rm -f "${signed}"
  die "$1; removed ${signed}"
}

sign_aab() {
  command -v jarsigner >/dev/null 2>&1 || die "jarsigner not found; install a JDK"
  local pass_args=()
  [[ -z "${ZINC_ANDROID_KEYSTORE_PASS:-}" ]] || pass_args+=(-storepass:env ZINC_ANDROID_KEYSTORE_PASS)
  [[ -z "${ZINC_ANDROID_KEY_PASS:-}" ]] || pass_args+=(-keypass:env ZINC_ANDROID_KEY_PASS)

  run cp -f "${input}" "${signed}"
  run jarsigner \
      -keystore "${keystore}" \
      ${pass_args[@]+"${pass_args[@]}"} \
      -sigalg SHA256withRSA \
      -digestalg SHA-256 \
      "${signed}" \
      "${alias_name}" || remove_and_die "jarsigner failed"
  if [[ "${dry_run}" == 1 ]]; then
    run jarsigner -verify "${signed}"
  elif ! jarsigner -verify "${signed}" 2>&1 | grep -q '^jar verified'; then
    remove_and_die "signature verification failed"
  fi
}

sign_apk() {
  local tools
  tools="$(find_build_tools)"
  [[ -n "${tools}" && -x "${tools}/apksigner" && -x "${tools}/zipalign" ]] \
    || die "apksigner/zipalign not found${tools:+ in ${tools}}; install Android SDK build-tools or set ZINC_ANDROID_BUILD_TOOLS"
  local pass_args=()
  [[ -z "${ZINC_ANDROID_KEYSTORE_PASS:-}" ]] || pass_args+=(--ks-pass env:ZINC_ANDROID_KEYSTORE_PASS)
  [[ -z "${ZINC_ANDROID_KEY_PASS:-}" ]] || pass_args+=(--key-pass env:ZINC_ANDROID_KEY_PASS)

  # apksigner signatures cover the whole file, so align first.
  run "${tools}/zipalign" -f -P 16 4 "${input}" "${signed}" || remove_and_die "zipalign failed"
  run "${tools}/apksigner" sign \
      --ks "${keystore}" \
      --ks-key-alias "${alias_name}" \
      ${pass_args[@]+"${pass_args[@]}"} \
      "${signed}" || remove_and_die "apksigner failed"
  run "${tools}/apksigner" verify "${signed}" || remove_and_die "signature verification failed"
  # apksigner may leave an .idsig beside the APK for v4 signing; keep it.
}

dry_run=0
check_version=1
input=""
while (($#)); do
  case "$1" in
    --dry-run) dry_run=1 ;;
    --skip-version-check) check_version=0 ;;
    -h|--help) usage; exit 0 ;;
    -*) die "unknown option: $1 (see --help)" ;;
    *) [[ -z "${input}" ]] || die "only one file may be given"; input="$1" ;;
  esac
  shift
done

if [[ -z "${input}" ]]; then
  if [[ -n "${ZINC_ANDROID_BUILD_DIR:-}" ]]; then
    input="$(default_input "${ZINC_ANDROID_BUILD_DIR}")"
  else
    input="$(default_input build-android-release build-android)"
  fi
  [[ -n "${input}" ]] || die "no release .aab or .apk found; build one (cmake --build ./build-android-release --target aab) or pass its path"
fi
keystore="${ZINC_ANDROID_KEYSTORE:-${HOME}/.android/upload.keystore}"
alias_name="${ZINC_ANDROID_KEY_ALIAS:-upload}"

case "${input}" in
  *-signed.aab|*-signed.apk) die "already a signed copy: ${input}; pass the unsigned file" ;;
  *.aab|*.apk) ;;
  *) die "not an .aab or .apk file: ${input}" ;;
esac
[[ -f "${input}" ]] || die "file not found: ${input}"
[[ -f "${keystore}" ]] || die "keystore not found: ${keystore} (set ZINC_ANDROID_KEYSTORE)"
echo "Signing: ${input}"

manifest="$(manifest_for "${input}")"
expected_version="$(project_version)"
if [[ -n "${manifest}" && -f "${manifest}" ]]; then
  version_name="$(manifest_attr "${manifest}" versionName)"
  version_code="$(manifest_attr "${manifest}" versionCode)"
  echo "Version: ${version_name:-?} (versionCode ${version_code:-?})"
  if [[ "${check_version}" == 1 && "${version_name}" != "${expected_version}" ]]; then
    die "versionName ${version_name:-<none>} != CMakeLists.txt version ${expected_version}; re-run cmake and rebuild, or pass --skip-version-check"
  fi
else
  echo "warning: no AndroidManifest.xml found for ${input}; cannot check the version" >&2
fi

signed="$(signed_path_for "${input}")"
case "${input}" in
  *.aab) sign_aab ;;
  *.apk) sign_apk ;;
esac

echo "Signed: ${signed}"
