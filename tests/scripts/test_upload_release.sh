#!/usr/bin/env bash
# Checks scripts/upload_release.sh against stub scp/ssh binaries (no network).
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
script_path="${repo_root}/scripts/upload_release.sh"

fail() {
  echo "FAIL: $*" >&2
  exit 1
}

assert_contains() {
  local path="$1"
  local expected="$2"
  grep -Fq -- "${expected}" "${path}" || {
    echo "--- ${path} ---" >&2
    cat "${path}" >&2
    fail "expected '${expected}' in ${path}"
  }
}

assert_not_contains() {
  local path="$1"
  local unexpected="$2"
  if grep -Fq -- "${unexpected}" "${path}"; then
    echo "--- ${path} ---" >&2
    cat "${path}" >&2
    fail "did not expect '${unexpected}' in ${path}"
  fi
}

tmp_dir="$(mktemp -d)"
trap 'rm -rf "${tmp_dir}"' EXIT

repo="${tmp_dir}/repo"
stub_bin="${tmp_dir}/bin"
log="${tmp_dir}/calls.log"
mkdir -p "${repo}/scripts" "${repo}/build/appimage" "${repo}/build/macos" "${stub_bin}" "${tmp_dir}/home"
cp "${script_path}" "${repo}/scripts/upload_release.sh"
echo 'project(zinc VERSION 3.4.5 LANGUAGES C CXX)' > "${repo}/CMakeLists.txt"
echo appimage > "${repo}/build/appimage/Zinc-3.4.5-x86_64.AppImage"
echo old > "${repo}/build/appimage/Zinc-3.4.4-x86_64.AppImage"
echo dmg > "${repo}/build/macos/Zinc-3.4.5.dmg"

for tool in scp ssh; do
  cat > "${stub_bin}/${tool}" <<EOF
#!/usr/bin/env bash
echo "${tool} \$*" >> "${log}"
EOF
  chmod +x "${stub_bin}/${tool}"
done

run() {
  : > "${log}"
  env -i PATH="${stub_bin}:${PATH}" HOME="${tmp_dir}/home" "$@" \
    bash "${repo}/scripts/upload_release.sh" "${upload_args[@]}" > "${tmp_dir}/out.log" 2>&1
}

# 1. Missing configuration fails before touching the network.
upload_args=(linux)
if run; then fail "expected failure without configuration"; fi
assert_contains "${tmp_dir}/out.log" "ZINC_UPLOAD_HOST"
[[ ! -s "${log}" ]] || fail "scp/ssh ran without configuration"

# 2. Config file: uploads the current version's AppImage into <dir>/v<version>/ and
#    merges its checksum into that directory's SHA256SUMS.
mkdir -p "${tmp_dir}/home/.config/Zinc"
cat > "${tmp_dir}/home/.config/Zinc/release-upload.env" <<'EOF'
# comment
ZINC_UPLOAD_HOST=zinc-release
ZINC_UPLOAD_DIR="/srv/downloads/zinc"
NOT_ZINC=ignored
EOF
upload_args=(linux)
run || { cat "${tmp_dir}/out.log" >&2; fail "linux upload failed"; }
assert_contains "${log}" "ssh zinc-release mkdir -p '/srv/downloads/zinc/v3.4.5'"
assert_contains "${log}" "/build/appimage/Zinc-3.4.5-x86_64.AppImage zinc-release:/srv/downloads/zinc/v3.4.5/Zinc-3.4.5-x86_64.AppImage.part"
assert_contains "${log}" "chmod 644 'Zinc-3.4.5-x86_64.AppImage.part' && mv -f 'Zinc-3.4.5-x86_64.AppImage.part' 'Zinc-3.4.5-x86_64.AppImage'"
assert_not_contains "${log}" "rsync"
assert_not_contains "${log}" ".sha256"
assert_not_contains "${log}" "Zinc-3.4.4"
assert_not_contains "${log}" "ln -sfn"
appimage_sum="$(sha256sum "${repo}/build/appimage/Zinc-3.4.5-x86_64.AppImage" | awk '{print $1}')"
assert_contains "${log}" "'${appimage_sum}  Zinc-3.4.5-x86_64.AppImage'"
assert_contains "${log}" "SHA256SUMS"
[[ ! -e "${repo}/build/appimage/Zinc-3.4.5-x86_64.AppImage.sha256" ]] || fail "unexpected local .sha256 file"

# 2b. The final remote command renames the uploaded .part file into place, and the
#     SHA256SUMS merge keeps other files' lines and replaces a stale line for the
#     uploaded file. Run the logged remote command against a local directory.
remote="${tmp_dir}/remote/v3.4.5"
mkdir -p "${remote}"
printf '%s  %s\n' \
  "$(printf 'a%.0s' {1..64})" Zinc-3.4.5.dmg \
  "$(printf 'b%.0s' {1..64})" Zinc-3.4.5-x86_64.AppImage > "${remote}/SHA256SUMS"
merge_cmd="$(grep -F 'SHA256SUMS' "${log}" | sed 's/^ssh zinc-release //')"
merge_cmd="${merge_cmd//\/srv\/downloads\/zinc\/v3.4.5/${remote}}"
cp "${repo}/build/appimage/Zinc-3.4.5-x86_64.AppImage" "${remote}/Zinc-3.4.5-x86_64.AppImage.part"
sh -c "${merge_cmd}" || fail "remote SHA256SUMS merge failed"
[[ -f "${remote}/Zinc-3.4.5-x86_64.AppImage" && ! -e "${remote}/Zinc-3.4.5-x86_64.AppImage.part" ]] \
  || fail "the .part upload was not renamed into place"
assert_contains "${remote}/SHA256SUMS" "$(printf 'a%.0s' {1..64})  Zinc-3.4.5.dmg"
assert_contains "${remote}/SHA256SUMS" "${appimage_sum}  Zinc-3.4.5-x86_64.AppImage"
assert_not_contains "${remote}/SHA256SUMS" "$(printf 'b%.0s' {1..64})"
[[ "$(wc -l < "${remote}/SHA256SUMS")" -eq 2 ]] || fail "SHA256SUMS should have two lines"
(cd "${remote}" && grep AppImage SHA256SUMS | sha256sum -c --quiet) || fail "SHA256SUMS line does not verify"

# 2c. The merge creates SHA256SUMS when the directory has none.
rm "${remote}/SHA256SUMS"
mv "${remote}/Zinc-3.4.5-x86_64.AppImage" "${remote}/Zinc-3.4.5-x86_64.AppImage.part"
sh -c "${merge_cmd}" || fail "remote SHA256SUMS create failed"
[[ "$(cat "${remote}/SHA256SUMS")" == "${appimage_sum}  Zinc-3.4.5-x86_64.AppImage" ]] \
  || fail "new SHA256SUMS has unexpected contents"

# 3. Environment overrides the config file; --latest repoints the latest symlink.
upload_args=(--latest macos)
run ZINC_UPLOAD_HOST=other-host || { cat "${tmp_dir}/out.log" >&2; fail "macos upload failed"; }
assert_contains "${log}" "Zinc-3.4.5.dmg"
assert_contains "${log}" "other-host:/srv/downloads/zinc/v3.4.5/Zinc-3.4.5.dmg.part"
assert_contains "${log}" "ssh other-host ln -sfn 'v3.4.5' '/srv/downloads/zinc/latest'"

# 4. --dry-run prints the commands and runs nothing.
upload_args=(--dry-run linux)
run || { cat "${tmp_dir}/out.log" >&2; fail "dry run failed"; }
[[ ! -s "${log}" ]] || fail "dry run executed commands"
assert_contains "${tmp_dir}/out.log" "scp"

# 5. Explicit files; a missing artifact fails.
echo zip > "${tmp_dir}/Zinc-3.4.5-windows-x64.zip"
upload_args=("${tmp_dir}/Zinc-3.4.5-windows-x64.zip")
run || { cat "${tmp_dir}/out.log" >&2; fail "explicit file upload failed"; }
assert_contains "${log}" "Zinc-3.4.5-windows-x64.zip"
rm "${repo}/build/macos/Zinc-3.4.5.dmg"
upload_args=(macos)
if run; then fail "expected failure for a missing dmg"; fi
assert_contains "${tmp_dir}/out.log" "Zinc-3.4.5.dmg"

# 6. Remote paths with a single quote are quoted safely for ssh.
upload_args=(linux)
run "ZINC_UPLOAD_DIR=/srv/it's" || { cat "${tmp_dir}/out.log" >&2; fail "quoting run failed"; }
assert_contains "${log}" "mkdir -p '/srv/it'\\''s/v3.4.5'"

echo "test_upload_release: OK"
