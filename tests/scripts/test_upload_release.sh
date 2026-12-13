#!/usr/bin/env bash
# Checks scripts/upload_release.sh against stub scp/ssh binaries (no network),
# then runs the logged remote commands against a local directory.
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

mode_of() {
  stat -c '%a' "$1" 2>/dev/null || stat -f '%Lp' "$1"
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
  cat > "${stub_bin}/${tool}" <<STUB
#!/usr/bin/env bash
echo "${tool} \$*" >> "${log}"
STUB
  chmod +x "${stub_bin}/${tool}"
done

printf '#!/usr/bin/env bash\necho Linux\n' > "${stub_bin}/uname"
chmod +x "${stub_bin}/uname"

run() {
  : > "${log}"
  env -i PATH="${stub_bin}:${PATH}" HOME="${tmp_dir}/home" "$@" \
    bash "${repo}/scripts/upload_release.sh" "${upload_args[@]}" > "${tmp_dir}/out.log" 2>&1
}

# Runs the logged ssh commands (prepare, then finalize) against <local base>,
# copying each scp'd file into place in between, as the server would.
replay_remote() {
  local base="$1" line cmd src dest
  while IFS= read -r line; do
    case "${line}" in
      "ssh "*)
        cmd="${line#ssh * }"
        cmd="${cmd//\/srv\/releases/${base}}"
        sh -c "${cmd}" || fail "remote command failed: ${cmd}"
        ;;
      "scp "*)
        src="$(awk '{print $2}' <<< "${line}")"
        dest="${line##*:}"
        dest="${dest//\/srv\/releases/${base}}"
        cp "${src}" "${dest}" || fail "copy to ${dest} failed"
        ;;
    esac
  done < "${log}"
}

# 1. Missing configuration fails before touching the network.
upload_args=(linux)
if run; then fail "expected failure without configuration"; fi
assert_contains "${tmp_dir}/out.log" "ZINC_UPLOAD_HOST"
[[ ! -s "${log}" ]] || fail "scp/ssh ran without configuration"

# 2. Config file: uploads the current version's AppImage into the hidden staging
#    folder, then publishes it as <dir>/v<version>/.
mkdir -p "${tmp_dir}/home/.config/Zinc"
cat > "${tmp_dir}/home/.config/Zinc/release-upload.env" <<'CONF'
# comment
ZINC_UPLOAD_HOST=zinc-release
ZINC_UPLOAD_DIR="/srv/releases/"
NOT_ZINC=ignored
CONF
upload_args=()
run || { cat "${tmp_dir}/out.log" >&2; fail "default Linux upload failed without the optional .deb"; }
assert_contains "${log}" "ssh zinc-release umask 002 && cd '/srv/releases' && rm -rf '.v3.4.5.partial' && mkdir '.v3.4.5.partial' && chmod 2775 '.v3.4.5.partial'"
assert_contains "${log}" "/build/appimage/Zinc-3.4.5-x86_64.AppImage zinc-release:/srv/releases/.v3.4.5.partial/Zinc-3.4.5-x86_64.AppImage"
assert_contains "${log}" "mv '.v3.4.5.partial' 'v3.4.5'"
assert_not_contains "${log}" "_site"
assert_not_contains "${log}" "rsync"
assert_not_contains "${log}" "Zinc-3.4.4"
assert_not_contains "${log}" "ln -sfn"
assert_not_contains "${log}" "chmod 644"
appimage_sum="$(sha256sum "${repo}/build/appimage/Zinc-3.4.5-x86_64.AppImage" | awk '{print $1}')"
assert_contains "${log}" "'${appimage_sum}  Zinc-3.4.5-x86_64.AppImage'"
assert_contains "${tmp_dir}/out.log" "npm run release:update -- --build"

# 2b. New version folder: the staging folder is renamed into place with the file
#     and a SHA256SUMS that verifies; files are 664 and the folder 2775 (the
#     setgid bit is checked only where the file system allows it).
remote="${tmp_dir}/remote"
mkdir -p "${remote}"
mkdir "${remote}/.v3.4.5.partial" && echo stale > "${remote}/.v3.4.5.partial/junk.exe"
(umask 022 && replay_remote "${remote}")
[[ -f "${remote}/v3.4.5/Zinc-3.4.5-x86_64.AppImage" ]] || fail "AppImage not published"
[[ ! -e "${remote}/.v3.4.5.partial" ]] || fail "staging folder left behind"
[[ ! -e "${remote}/v3.4.5/junk.exe" ]] || fail "stale staging contents published"
[[ "$(cat "${remote}/v3.4.5/SHA256SUMS")" == "${appimage_sum}  Zinc-3.4.5-x86_64.AppImage" ]] \
  || fail "new SHA256SUMS has unexpected contents"
(cd "${remote}/v3.4.5" && sha256sum -c --quiet SHA256SUMS) || fail "SHA256SUMS does not verify"
[[ "$(mode_of "${remote}/v3.4.5/Zinc-3.4.5-x86_64.AppImage")" == 664 ]] || fail "AppImage is not 664"
[[ "$(mode_of "${remote}/v3.4.5/SHA256SUMS")" == 664 ]] || fail "SHA256SUMS is not 664"
[[ "$(mode_of "${remote}/v3.4.5")" =~ ^2?775$ ]] || fail "version folder is not 2775"

# 2c. Existing version folder: the upload replaces its namesake by rename, keeps
#     the other files and their SHA256SUMS lines, and drops the stale line.
printf '%s  %s\n' \
  "$(printf 'a%.0s' {1..64})" Zinc-3.4.5.dmg \
  "$(printf 'b%.0s' {1..64})" Zinc-3.4.5-x86_64.AppImage > "${remote}/v3.4.5/SHA256SUMS"
echo dmg > "${remote}/v3.4.5/Zinc-3.4.5.dmg"
echo previous > "${remote}/v3.4.5/Zinc-3.4.5-x86_64.AppImage"
old_inode="$(ls -i "${remote}/v3.4.5/Zinc-3.4.5-x86_64.AppImage" | awk '{print $1}')"
assert_contains "${log}" "if [ -d 'v3.4.5' ]; then mv -f '.v3.4.5.partial/Zinc-3.4.5-x86_64.AppImage' '.v3.4.5.partial/SHA256SUMS' 'v3.4.5'/ && rmdir '.v3.4.5.partial'"
replay_remote "${remote}"
[[ ! -e "${remote}/.v3.4.5.partial" ]] || fail "staging folder left behind"
[[ ! -e "${remote}/v3.4.5/.v3.4.5.partial" ]] || fail "staging folder moved inside the version folder"
[[ "$(cat "${remote}/v3.4.5/Zinc-3.4.5-x86_64.AppImage")" == appimage ]] || fail "AppImage not replaced"
[[ "$(ls -i "${remote}/v3.4.5/Zinc-3.4.5-x86_64.AppImage" | awk '{print $1}')" != "${old_inode}" ]] \
  || fail "published file was modified in place instead of replaced"
[[ -f "${remote}/v3.4.5/Zinc-3.4.5.dmg" ]] || fail "other platform's file removed"
assert_contains "${remote}/v3.4.5/SHA256SUMS" "$(printf 'a%.0s' {1..64})  Zinc-3.4.5.dmg"
assert_contains "${remote}/v3.4.5/SHA256SUMS" "${appimage_sum}  Zinc-3.4.5-x86_64.AppImage"
assert_not_contains "${remote}/v3.4.5/SHA256SUMS" "$(printf 'b%.0s' {1..64})"
[[ "$(wc -l < "${remote}/v3.4.5/SHA256SUMS")" -eq 2 ]] || fail "SHA256SUMS should have two lines"

# 3. Environment overrides the config file; macos target.
upload_args=(macos)
run ZINC_UPLOAD_HOST=other-host || { cat "${tmp_dir}/out.log" >&2; fail "macos upload failed"; }
assert_contains "${log}" "other-host:/srv/releases/.v3.4.5.partial/Zinc-3.4.5.dmg"

# 4. --dry-run plans Linux artifacts and runs nothing.
mkdir -p "${repo}/build/deb"
echo deb > "${repo}/build/deb/zinc_3.4.5_arm64.deb"
echo zincd-deb > "${repo}/build/deb/zincd_3.4.5_arm64.deb"
echo zincd-amd64-deb > "${repo}/build/deb/zincd_3.4.5_amd64.deb"
zincd_amd64_sum="$(sha256sum "${repo}/build/deb/zincd_3.4.5_amd64.deb" | awk '{print $1}')"
deb_sum="$(sha256sum "${repo}/build/deb/zinc_3.4.5_arm64.deb" | awk '{print $1}')"
zincd_deb_sum="$(sha256sum "${repo}/build/deb/zincd_3.4.5_arm64.deb" | awk '{print $1}')"
upload_args=(--dry-run)
run || { cat "${tmp_dir}/out.log" >&2; fail "dry run failed"; }
[[ ! -s "${log}" ]] || fail "dry run executed commands"
assert_contains "${tmp_dir}/out.log" "scp ${repo}/build/deb/zinc_3.4.5_arm64.deb"
assert_contains "${tmp_dir}/out.log" "scp ${repo}/build/deb/zincd_3.4.5_arm64.deb"
assert_contains "${tmp_dir}/out.log" "${deb_sum}  zinc_3.4.5_arm64.deb"
assert_contains "${tmp_dir}/out.log" "${zincd_deb_sum}  zincd_3.4.5_arm64.deb"
assert_contains "${tmp_dir}/out.log" "scp ${repo}/build/deb/zincd_3.4.5_amd64.deb"
assert_contains "${tmp_dir}/out.log" "${zincd_amd64_sum}  zincd_3.4.5_amd64.deb"
assert_contains "${tmp_dir}/out.log" "${appimage_sum}  Zinc-3.4.5-x86_64.AppImage"
assert_contains "${tmp_dir}/out.log" "Dry run: would upload"
assert_not_contains "${tmp_dir}/out.log" "Uploaded to"

# 5. Explicit files; a missing artifact fails.
echo zip > "${tmp_dir}/Zinc-3.4.5-windows-x64.zip"
upload_args=("${tmp_dir}/Zinc-3.4.5-windows-x64.zip")
run || { cat "${tmp_dir}/out.log" >&2; fail "explicit file upload failed"; }
assert_contains "${log}" "Zinc-3.4.5-windows-x64.zip"
rm "${repo}/build/macos/Zinc-3.4.5.dmg"
upload_args=(macos)
if run; then fail "expected failure for a missing dmg"; fi
assert_contains "${tmp_dir}/out.log" "Zinc-3.4.5.dmg"

# 6. File names the site ignores, a _site/ destination, a suffixed version and
#    the removed --latest option fail before touching the network.
echo x > "${tmp_dir}/Zinc-3.4.5.tar.gz"
upload_args=("${tmp_dir}/Zinc-3.4.5.tar.gz")
if run; then fail "expected failure for an unrecognised file name"; fi
assert_contains "${tmp_dir}/out.log" "ignores Zinc-3.4.5.tar.gz"
[[ ! -s "${log}" ]] || fail "uploaded an unrecognised file name"
upload_args=(linux)
if run ZINC_UPLOAD_DIR=/var/www/site/_site/release; then fail "expected failure for a _site/ destination"; fi
assert_contains "${tmp_dir}/out.log" "_site"
[[ ! -s "${log}" ]] || fail "uploaded into _site/"
upload_args=(--latest linux)
if run; then fail "expected failure for --latest"; fi
echo 'project(zinc VERSION 3.4.5-rc1 LANGUAGES C CXX)' > "${repo}/CMakeLists.txt"
upload_args=(linux)
if run; then fail "expected failure for a suffixed version"; fi
[[ ! -s "${log}" ]] || fail "uploaded a suffixed version"
echo 'project(zinc VERSION 3.4.5 LANGUAGES C CXX)' > "${repo}/CMakeLists.txt"

# 7. Remote paths with a single quote are quoted safely for ssh.
upload_args=(linux)
run "ZINC_UPLOAD_DIR=/srv/it's" || { cat "${tmp_dir}/out.log" >&2; fail "quoting run failed"; }
assert_contains "${log}" "cd '/srv/it'\\''s'"

# 8. Default Linux upload works without the x86_64 AppImage when .deb packages
#    are present, explicit `linux` still fails, and having no Linux artifacts fails.
rm "${repo}/build/appimage/Zinc-3.4.5-x86_64.AppImage"
upload_args=()
run || { cat "${tmp_dir}/out.log" >&2; fail "default Linux upload failed without AppImage"; }
assert_contains "${log}" "scp ${repo}/build/deb/zinc_3.4.5_arm64.deb"
assert_contains "${log}" "scp ${repo}/build/deb/zincd_3.4.5_arm64.deb"
assert_contains "${log}" "${deb_sum}  zinc_3.4.5_arm64.deb"
assert_contains "${log}" "${zincd_deb_sum}  zincd_3.4.5_arm64.deb"
assert_not_contains "${log}" "Zinc-3.4.5-x86_64.AppImage"

upload_args=(linux)
if run; then fail "expected explicit linux target to fail without AppImage"; fi
assert_contains "${tmp_dir}/out.log" "Zinc-3.4.5-x86_64.AppImage"
[[ ! -s "${log}" ]] || fail "explicit linux target ran scp/ssh without AppImage"

upload_args=(zincd-amd64deb)
run || { cat "${tmp_dir}/out.log" >&2; fail "explicit zincd-amd64deb upload failed"; }
assert_contains "${log}" "scp ${repo}/build/deb/zincd_3.4.5_amd64.deb"
assert_not_contains "${log}" "zincd_3.4.5_arm64.deb"
rm "${repo}/build/deb/zincd_3.4.5_amd64.deb"

rm "${repo}/build/deb/zinc_3.4.5_arm64.deb"
upload_args=()
run || { cat "${tmp_dir}/out.log" >&2; fail "default Linux upload failed with only zincd .deb"; }
assert_contains "${log}" "scp ${repo}/build/deb/zincd_3.4.5_arm64.deb"
assert_contains "${log}" "${zincd_deb_sum}  zincd_3.4.5_arm64.deb"
assert_not_contains "${log}" "Zinc-3.4.5-x86_64.AppImage"
assert_not_contains "${log}" "zinc_3.4.5_arm64.deb"

rm "${repo}/build/deb/zincd_3.4.5_arm64.deb"
upload_args=()
if run; then fail "expected failure when no Linux artifacts exist"; fi
assert_contains "${tmp_dir}/out.log" "Zinc-3.4.5-x86_64.AppImage"
assert_contains "${tmp_dir}/out.log" "zincd_3.4.5_arm64.deb"
assert_contains "${tmp_dir}/out.log" "zincd_3.4.5_amd64.deb"
[[ ! -s "${log}" ]] || fail "ran scp/ssh with no Linux artifacts"

echo "test_upload_release: OK"
