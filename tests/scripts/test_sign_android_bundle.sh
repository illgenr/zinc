#!/usr/bin/env bash
# Checks scripts/sign_android_bundle.sh against stub jarsigner, zipalign and apksigner
# (no JDK, SDK or keystore needed).
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"

fail() {
  echo "FAIL: $*" >&2
  exit 1
}

assert_contains() {
  grep -Fq -- "$2" "$1" || { echo "--- $1 ---" >&2; cat "$1" >&2; fail "expected '$2' in $1"; }
}

assert_not_contains() {
  if grep -Fq -- "$2" "$1"; then echo "--- $1 ---" >&2; cat "$1" >&2; fail "did not expect '$2' in $1"; fi
}

tmp_dir="$(mktemp -d)"
trap 'rm -rf "${tmp_dir}"' EXIT

repo="${tmp_dir}/repo"
stub_bin="${tmp_dir}/bin"
log="${tmp_dir}/calls.log"
out_dir="${repo}/build-android-release/android-build/build/outputs/bundle/release"
mkdir -p "${repo}/scripts" "${out_dir}" "${stub_bin}" "${tmp_dir}/home/.android"
cp "${repo_root}/scripts/sign_android_bundle.sh" "${repo}/scripts/"
echo 'project(zinc VERSION 3.4.5 LANGUAGES C CXX)' > "${repo}/CMakeLists.txt"
manifest="${repo}/build-android-release/android-build/AndroidManifest.xml"
printf '<manifest\n    android:versionCode="30405"\n    android:versionName="3.4.5">\n' > "${manifest}"
echo bundle > "${out_dir}/android-build-release.aab"
echo key > "${tmp_dir}/home/.android/upload.keystore"

# Stub jarsigner: logs its arguments (and the password env var it can see),
# then signs/verifies according to STUB_SIGN / STUB_VERIFY.
cat > "${stub_bin}/jarsigner" <<STUB
#!/usr/bin/env bash
echo "jarsigner \$* pass=\${ZINC_ANDROID_KEYSTORE_PASS:-}" >> "${log}"
if [[ "\$1" == -verify ]]; then
  if [[ "\${STUB_VERIFY:-ok}" == ok ]]; then echo "jar verified."; else echo "jar is unsigned."; fi
  exit 0
fi
[[ "\${STUB_SIGN:-ok}" == ok ]]
STUB
chmod +x "${stub_bin}/jarsigner"

signed="${out_dir}/android-build-release-signed.aab"

run() {
  : > "${log}"
  rm -f "${signed}"
  env -i PATH="${stub_bin}:/usr/bin:/bin" HOME="${tmp_dir}/home" "$@" \
    bash "${repo}/scripts/sign_android_bundle.sh" ${sign_args[@]+"${sign_args[@]}"} > "${tmp_dir}/out.log" 2>&1
}

# 1. Default paths: copies, signs the copy with SHA-256, verifies.
sign_args=()
run || fail "default signing failed: $(cat "${tmp_dir}/out.log")"
[[ -f "${signed}" ]] || fail "signed copy not written"
assert_contains "${log}" "-keystore ${tmp_dir}/home/.android/upload.keystore -sigalg SHA256withRSA -digestalg SHA-256 ${signed} upload"
assert_contains "${log}" "jarsigner -verify ${signed}"
assert_not_contains "${log}" "-storepass"
assert_contains "${tmp_dir}/out.log" "Version: 3.4.5 (versionCode 30405)"
assert_contains "${tmp_dir}/out.log" "Signed: ${signed}"

# 2. The password goes through the environment, never on the command line.
run ZINC_ANDROID_KEYSTORE_PASS=s3cret ZINC_ANDROID_KEY_ALIAS=other || fail "env password signing failed"
assert_contains "${log}" "-storepass:env ZINC_ANDROID_KEYSTORE_PASS"
assert_contains "${log}" "${signed} other pass=s3cret"
assert_not_contains "${log}" "-storepass s3cret"

# 3. A version mismatch fails before signing, unless skipped.
sed -i 's/3\.4\.5/3.4.4/' "${manifest}"
if run; then fail "version mismatch should fail"; fi
assert_contains "${tmp_dir}/out.log" "versionName 3.4.4 != CMakeLists.txt version 3.4.5"
[[ ! -s "${log}" ]] || fail "jarsigner ran despite the version mismatch"
sign_args=(--skip-version-check)
run || fail "--skip-version-check should sign"
sed -i 's/3\.4\.4/3.4.5/' "${manifest}"
sign_args=()

# 4. Failed signing or verification removes the signed copy.
if run STUB_SIGN=fail; then fail "jarsigner failure should fail"; fi
[[ ! -e "${signed}" ]] || fail "signed copy left after jarsigner failure"
if run STUB_VERIFY=fail; then fail "verify failure should fail"; fi
[[ ! -e "${signed}" ]] || fail "signed copy left after verify failure"

# 5. A dry run prints the commands and writes nothing.
sign_args=(--dry-run)
run || fail "dry run failed"
[[ ! -s "${log}" ]] || fail "dry run called jarsigner"
[[ ! -e "${signed}" ]] || fail "dry run wrote the signed copy"
assert_contains "${tmp_dir}/out.log" "jarsigner -keystore"

# 6. Bad inputs.
echo signed > "${signed}"
sign_args=("${signed}")
if run; then fail "a -signed.aab input should be rejected"; fi
assert_contains "${tmp_dir}/out.log" "already a signed copy"
sign_args=("${tmp_dir}/missing.aab")
if run; then fail "missing bundle should fail"; fi
assert_contains "${tmp_dir}/out.log" "file not found"
sign_args=()
if run ZINC_ANDROID_KEYSTORE="${tmp_dir}/nope.keystore"; then fail "missing keystore should fail"; fi
assert_contains "${tmp_dir}/out.log" "keystore not found"

# 7. APKs are zipaligned and signed with apksigner from the SDK build-tools.
tools="${tmp_dir}/home/Android/Sdk/build-tools"
mkdir -p "${tools}/34.0.0" "${tools}/36.1.0"
for tool in zipalign apksigner; do
  cat > "${tools}/36.1.0/${tool}" <<STUB
#!/usr/bin/env bash
echo "${tool} \$* pass=\${ZINC_ANDROID_KEYSTORE_PASS:-}" >> "${log}"
if [[ "${tool}" == zipalign ]]; then cp "\${@: -2:1}" "\${@: -1}"; fi
[[ "\${STUB_APK:-ok}" == ok || "\$1" != "\${STUB_APK}" ]]
STUB
  chmod +x "${tools}/36.1.0/${tool}"
done
apk_dir="${repo}/build-android/android-build/build/outputs/apk/release"
mkdir -p "${apk_dir}"
cp "${manifest}" "${repo}/build-android/android-build/AndroidManifest.xml"
apk="${apk_dir}/android-build-release-unsigned.apk"
apk_signed="${apk_dir}/android-build-release-signed.apk"
echo apk > "${apk}"
sign_args=("${repo}/build-android/android-build//build/outputs/apk/release/android-build-release-unsigned.apk")
run ZINC_ANDROID_KEYSTORE_PASS=s3cret || fail "apk signing failed: $(cat "${tmp_dir}/out.log")"
[[ -f "${apk_signed}" ]] || fail "signed apk not written"
assert_contains "${log}" "zipalign -f -P 16 4 "
assert_contains "${log}" "apksigner sign --ks ${tmp_dir}/home/.android/upload.keystore --ks-key-alias upload --ks-pass env:ZINC_ANDROID_KEYSTORE_PASS "
assert_contains "${log}" "apksigner verify "
assert_contains "${log}" "pass=s3cret"
assert_not_contains "${log}" "jarsigner"
assert_contains "${tmp_dir}/out.log" "Version: 3.4.5 (versionCode 30405)"

# 8. A failed apksigner removes the signed apk.
rm -f "${apk_signed}"
if run STUB_APK=sign; then fail "apksigner failure should fail"; fi
[[ ! -e "${apk_signed}" ]] || fail "signed apk left after apksigner failure"

# 9. With no file given, the newest release output across the build dirs wins.
rm -f "${apk_signed}"
sign_args=(--dry-run)
touch -d '2001-01-01' "${out_dir}/android-build-release.aab"
run || fail "default apk pick failed"
assert_contains "${tmp_dir}/out.log" "Signing: ${apk}"
touch -d '2001-01-01' "${apk}"
touch "${out_dir}/android-build-release.aab"
run || fail "default aab pick failed"
assert_contains "${tmp_dir}/out.log" "Signing: ${out_dir}/android-build-release.aab"
run ZINC_ANDROID_BUILD_DIR=build-android || fail "build dir override failed"
assert_contains "${tmp_dir}/out.log" "Signing: ${apk}"

echo "PASS: sign_android_bundle"
