#!/usr/bin/env bash
# Checks src/ui/updater/apply_update.sh (the updater's install helper) with stub hdiutil,
# codesign, ditto and open binaries, so the macOS path also runs on Linux.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
script="${repo_root}/src/ui/updater/apply_update.sh"

fail() {
  echo "FAIL: $*" >&2
  [[ -f "${update_log:-}" ]] && { echo "--- update log ---" >&2; cat "${update_log}" >&2; }
  exit 1
}

tmp_dir="$(mktemp -d)"
trap 'rm -rf "${tmp_dir}"' EXIT
stub_bin="${tmp_dir}/bin"
calls="${tmp_dir}/calls.log"
mkdir -p "${stub_bin}"

# hdiutil attach mounts by copying $STUB_DMG_CONTENT into the mount point.
cat > "${stub_bin}/hdiutil" <<EOF
#!/usr/bin/env bash
echo "hdiutil \$*" >> "${calls}"
if [[ "\$1" == attach ]]; then
  while [[ \$# -gt 0 && "\$1" != -mountpoint ]]; do shift; done
  cp -R "\${STUB_DMG_CONTENT}/." "\$2/"
fi
EOF
# codesign: --verify fails when the bundle contains BADSIG; -dv prints TeamIdentifier from TEAM.
cat > "${stub_bin}/codesign" <<EOF
#!/usr/bin/env bash
echo "codesign \$*" >> "${calls}"
app="\${@: -1}"
if [[ "\$1" == --verify ]]; then
  [[ ! -e "\${app}/BADSIG" ]]
else
  if [[ -f "\${app}/TEAM" ]]; then echo "TeamIdentifier=\$(cat "\${app}/TEAM")" >&2; else echo "TeamIdentifier=not set" >&2; fi
fi
EOF
cat > "${stub_bin}/ditto" <<EOF
#!/usr/bin/env bash
echo "ditto \$*" >> "${calls}"
cp -R "\$1" "\$2"
EOF
cat > "${stub_bin}/open" <<EOF
#!/usr/bin/env bash
echo "open \$*" >> "${calls}"
EOF
chmod +x "${stub_bin}"/*

run_helper() {
  : > "${calls}"
  update_log="${tmp_dir}/update.log"
  : > "${update_log}"
  local status=0
  PATH="${stub_bin}:${PATH}" sh "${script}" "$@" "${update_log}" || status=$?
  return "${status}"
}

# 1. AppImage: replaced in place (same path, executable), package removed, relaunched.
apps="${tmp_dir}/Applications"
mkdir -p "${apps}"
appimage="${apps}/Zinc-2.1.0-x86_64.AppImage"
printf '#!/bin/sh\necho relaunched >> "%s"\n' "${tmp_dir}/relaunch.log" > "${tmp_dir}/new.AppImage"
echo old > "${appimage}"
sleep 30 & waiter=$!
( sleep 0.5; kill "${waiter}" ) &
run_helper "${waiter}" appimage "${tmp_dir}/new.AppImage" "${appimage}" 1 || fail "appimage install failed"
grep -q relaunched "${appimage}" || fail "AppImage was not replaced"
[[ -x "${appimage}" ]] || fail "new AppImage is not executable"
[[ ! -e "${tmp_dir}/new.AppImage" ]] || fail "downloaded package was not removed"
[[ ! -e "${appimage}.zinc-new" ]] || fail "staging file left behind"
for _ in $(seq 1 50); do [[ -f "${tmp_dir}/relaunch.log" ]] && break; sleep 0.1; done
[[ -f "${tmp_dir}/relaunch.log" ]] || fail "AppImage was not relaunched"
grep -q "update installed" "${update_log}" || fail "log does not record the install"

# 2. AppImage without relaunch.
rm -f "${tmp_dir}/relaunch.log"
echo new > "${tmp_dir}/new2.AppImage"
run_helper 999999 appimage "${tmp_dir}/new2.AppImage" "${appimage}" 0 || fail "appimage install (no relaunch) failed"
sleep 0.3
[[ ! -e "${tmp_dir}/relaunch.log" ]] || fail "relaunched although relaunch was 0"
[[ "$(cat "${appimage}")" == new ]] || fail "second AppImage was not installed"

# 3. macOS: bundle from the DMG replaces the installed bundle when the Team IDs match.
dmg_content="${tmp_dir}/dmg"
mkdir -p "${dmg_content}/zinc.app/Contents" "${apps}/zinc.app/Contents"
echo ABCDE12345 > "${dmg_content}/zinc.app/TEAM"
echo new > "${dmg_content}/zinc.app/Contents/version"
echo ABCDE12345 > "${apps}/zinc.app/TEAM"
echo old > "${apps}/zinc.app/Contents/version"
echo dmg > "${tmp_dir}/Zinc-2.2.0.dmg"
STUB_DMG_CONTENT="${dmg_content}" run_helper 999999 macos "${tmp_dir}/Zinc-2.2.0.dmg" "${apps}/zinc.app" 1 \
  || fail "macOS install failed"
[[ "$(cat "${apps}/zinc.app/Contents/version")" == new ]] || fail "app bundle was not replaced"
[[ ! -e "${apps}/zinc.app.zinc-old" && ! -e "${apps}/zinc.app.zinc-new" ]] || fail "staging bundles left behind"
grep -q "hdiutil detach" "${calls}" || fail "DMG was not detached"
grep -q "open ${apps}/zinc.app" "${calls}" || fail "app was not relaunched with open"

# 4. macOS: a different Team ID is refused, the old app is kept and still relaunched.
echo old > "${apps}/zinc.app/Contents/version"
echo OTHERTEAM1 > "${dmg_content}/zinc.app/TEAM"
echo dmg > "${tmp_dir}/Zinc-2.2.0.dmg"
if STUB_DMG_CONTENT="${dmg_content}" run_helper 999999 macos "${tmp_dir}/Zinc-2.2.0.dmg" "${apps}/zinc.app" 1; then
  fail "a bundle from another team was installed"
fi
[[ "$(cat "${apps}/zinc.app/Contents/version")" == old ]] || fail "old app was not kept after a Team ID mismatch"
grep -q "signed by team" "${update_log}" || fail "Team ID mismatch was not logged"
grep -q "open ${apps}/zinc.app" "${calls}" || fail "old app was not relaunched after a failure"
grep -q "hdiutil detach" "${calls}" || fail "DMG was not detached after a failure"

# 5. macOS: an invalid signature is refused.
echo ABCDE12345 > "${dmg_content}/zinc.app/TEAM"
touch "${dmg_content}/zinc.app/BADSIG"
if STUB_DMG_CONTENT="${dmg_content}" run_helper 999999 macos "${tmp_dir}/Zinc-2.2.0.dmg" "${apps}/zinc.app" 0; then
  fail "a bundle with an invalid signature was installed"
fi
[[ "$(cat "${apps}/zinc.app/Contents/version")" == old ]] || fail "old app was not kept after a bad signature"
grep -q "signature is not valid" "${update_log}" || fail "bad signature was not logged"

echo "apply_update.sh selftest passed"
