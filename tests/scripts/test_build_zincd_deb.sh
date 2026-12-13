#!/usr/bin/env bash
set -euo pipefail

repo_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
script="$repo_dir/scripts/build_zincd_arm64deb.sh"
amd64_script="$repo_dir/scripts/build_zincd_amd64deb.sh"
generic_script="$repo_dir/scripts/build_zincd_deb.sh"

command -v dpkg-deb >/dev/null || { echo "FAIL: dpkg-deb not found" >&2; exit 1; }
for s in "$script" "$amd64_script" "$generic_script"; do
    [[ -x "$s" ]] || { echo "FAIL: $s is not executable" >&2; exit 1; }
done

tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT

stub_bin="$tmp/stub-bin"
mkdir -p "$stub_bin"

cat > "$stub_bin/cmake" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
if [[ "${1:-}" == "--build" ]]; then
    build_dir="$2"
    mkdir -p "$build_dir/bin"
    printf '#!/bin/sh\n' > "$build_dir/bin/zincd"
    printf '#!/bin/sh\n' > "$build_dir/bin/zincctl"
    chmod 0755 "$build_dir/bin/zincd" "$build_dir/bin/zincctl"
    exit 0
fi
exit 1
EOF

cat > "$stub_bin/readelf" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
mode="${1:-}"
if [[ "$mode" == "-h" ]]; then
    printf '  Machine:                           %s\n' "${STUB_ELF_MACHINE:-AArch64}"
    exit 0
fi
if [[ "$mode" == "-d" ]]; then
    if [[ -n "${STUB_NEEDED_LINES:-}" ]]; then
        printf '%s\n' "$STUB_NEEDED_LINES"
    else
        cat <<'DYN'
 0x0000000000000001 (NEEDED)             Shared library: [libQt6Core.so.6]
 0x0000000000000001 (NEEDED)             Shared library: [libQt6Network.so.6]
 0x0000000000000001 (NEEDED)             Shared library: [libQt6Sql.so.6]
DYN
    fi
    if [[ "${STUB_KEEP_RUNPATH:-0}" == "1" ]]; then
        printf ' 0x000000000000001d (RUNPATH)            Library runpath: [/tmp/build]\n'
    fi
    exit 0
fi
exit 1
EOF

cat > "$stub_bin/patchelf" <<'EOF'
#!/usr/bin/env bash
exit 0
EOF

cat > "$stub_bin/dpkg-shlibdeps" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
[[ -f debian/control ]] || { echo "missing debian/control" >&2; exit 1; }
printf 'shlibs:Depends=%s\n' "${STUB_SHLIB_DEPENDS:-libc6 (>= 2.41), libqt6core6t64 (>= 6.8.2), libqt6network6 (>= 6.8.2), libqt6sql6 (>= 6.8.2)}"
EOF

chmod 0755 "$stub_bin"/*

make_build_dir() {
    local name="$1"
    local build_type="${2:-Release}"
    local desktop="${3:-OFF}"
    local daemon="${4:-ON}"
    local qt_ver="${5:-6.8.2}"
    local bdir="$tmp/builds/$name"
    local qt_dir="$tmp/qt/$name"
    mkdir -p "$bdir" "$qt_dir"
    cat > "$qt_dir/Qt6CoreConfigVersionImpl.cmake" <<EOF
set(PACKAGE_VERSION "$qt_ver")
EOF
    cat > "$bdir/CMakeCache.txt" <<EOF
CMAKE_BUILD_TYPE:STRING=$build_type
ZINC_BUILD_DESKTOP:BOOL=$desktop
ZINC_BUILD_DAEMON:BOOL=$daemon
CMAKE_PROJECT_VERSION:STATIC=1.2.3
Qt6Core_DIR:PATH=$qt_dir
EOF
    printf '%s\n' "$bdir"
}

pass() { printf 'PASS: %s\n' "$1"; }
fail() { printf 'FAIL: %s\n' "$1" >&2; exit 1; }

assert_fails() {
    local label="$1"
    shift
    if env PATH="$stub_bin:$PATH" "$@" >/dev/null 2>&1; then
        fail "$label (expected failure, got exit 0)"
    fi
    pass "$label"
}

# 1. Happy path
out_dir="$tmp/out"
happy_build=$(make_build_dir happy)
env PATH="$stub_bin:$PATH" "$script" "$happy_build" "$out_dir" >/dev/null

deb="$out_dir/zincd_1.2.3_arm64.deb"
[[ -f "$deb" ]] || fail "happy path did not create $deb"

control=$(dpkg-deb -f "$deb")
grep -Fxq 'Package: zincd' <<<"$control" || fail "missing Package: zincd"
grep -Fxq 'Architecture: arm64' <<<"$control" || fail "missing Architecture: arm64"
grep -Fxq 'Version: 1.2.3' <<<"$control" || fail "missing Version: 1.2.3"
depends=$(sed -n 's/^Depends: //p' <<<"$control")
[[ "$depends" == *"libqt6core6t64"* ]] || fail "Depends missing libqt6core6t64: $depends"
[[ "$depends" == *"libqt6network6"* ]] || fail "Depends missing libqt6network6: $depends"
[[ "$depends" == *"libqt6sql6"* ]] || fail "Depends missing libqt6sql6: $depends"
[[ "$depends" == *"libqt6sql6-sqlite"* ]] || fail "Depends missing libqt6sql6-sqlite: $depends"

# Verify exact file list (normalize trailing slash on dirs)
files=$(dpkg-deb -c "$deb" | awk '{print $6}' | sed 's|^\./|/|' | grep -v '/$' | LC_ALL=C sort)
expected_files=$(cat <<'EOF'
/usr/bin/zincctl
/usr/bin/zincd
/usr/lib/systemd/user/zincd.service
/usr/share/doc/zincd/GPL-3.0.txt
/usr/share/doc/zincd/copyright
EOF
)
if [[ "$files" != "$expected_files" ]]; then
    printf 'Expected files:\n%s\nActual files:\n%s\n' "$expected_files" "$files" >&2
    fail "deb file list mismatch"
fi

# Verify no maintainer scripts
control_dir="$tmp/control-extract"
mkdir -p "$control_dir"
dpkg-deb -e "$deb" "$control_dir"
for mscript in preinst postinst prerm postrm conffiles triggers; do
    [[ ! -e "$control_dir/$mscript" ]] || fail "unexpected control file: $mscript"
done

# Verify zero overlap with desktop zinc package paths
if grep -Fx '/usr/bin/zinc' <<<"$files" >/dev/null; then
    fail "unexpected desktop path in deb: /usr/bin/zinc"
fi
for path in /usr/lib/zinc/ /usr/share/applications/ /usr/share/doc/zinc/ \
    /usr/lib/sysusers.d/ /usr/lib/tmpfiles.d/; do
    if grep -F "$path" <<<"$files" >/dev/null; then
        fail "unexpected desktop/sysusers/tmpfiles path in deb: $path"
    fi
done
pass "happy path deb contents, control metadata, and no maintainer scripts"

# 2. Failure cases
assert_fails "rejects ZINC_BUILD_DESKTOP=ON" \
    "$script" "$(make_build_dir desktop-on Release ON ON 6.8.2)" "$tmp/out-desktop"

assert_fails "rejects ZINC_BUILD_DAEMON=OFF" \
    "$script" "$(make_build_dir daemon-off Release OFF OFF 6.8.2)" "$tmp/out-daemon"

assert_fails "rejects non-Release build" \
    "$script" "$(make_build_dir debug Debug OFF ON 6.8.2)" "$tmp/out-debug"

assert_fails "rejects non-6.8.2 Qt" \
    "$script" "$(make_build_dir qt-wrong Release OFF ON 6.10.1)" "$tmp/out-qt"

assert_fails "rejects non-AArch64 ELF" \
    env STUB_ELF_MACHINE="Advanced Micro Devices X86-64" \
    "$script" "$(make_build_dir x86)" "$tmp/out-x86"

assert_fails "rejects GUI NEEDED library" \
    env STUB_NEEDED_LINES=$' 0x01 (NEEDED) Shared library: [libQt6Core.so.6]\n 0x01 (NEEDED) Shared library: [libQt6Gui.so.6]' \
    "$script" "$(make_build_dir gui-needed)" "$tmp/out-gui"

assert_fails "rejects leftover RUNPATH" \
    env STUB_KEEP_RUNPATH=1 \
    "$script" "$(make_build_dir runpath)" "$tmp/out-runpath"

assert_fails "rejects GUI package in dpkg-shlibdeps output" \
    env STUB_SHLIB_DEPENDS="libc6 (>= 2.41), libqt6core6t64 (>= 6.8.2), libqt6network6 (>= 6.8.2), libqt6sql6 (>= 6.8.2), libqt6gui6 (>= 6.8.2)" \
    "$script" "$(make_build_dir gui-shlib)" "$tmp/out-gui-shlib"

# 3. amd64 (x86_64)
amd64_out="$tmp/out-amd64"
env PATH="$stub_bin:$PATH" STUB_ELF_MACHINE="Advanced Micro Devices X86-64" \
    "$amd64_script" "$(make_build_dir amd64)" "$amd64_out" >/dev/null
amd64_deb="$amd64_out/zincd_1.2.3_amd64.deb"
[[ -f "$amd64_deb" ]] || fail "amd64 build did not create $amd64_deb"
amd64_control=$(dpkg-deb -f "$amd64_deb")
grep -Fxq 'Architecture: amd64' <<<"$amd64_control" || fail "amd64 deb missing Architecture: amd64"
grep -Fxq 'Package: zincd' <<<"$amd64_control" || fail "amd64 deb missing Package: zincd"
amd64_files=$(dpkg-deb -c "$amd64_deb" | awk '{print $6}' | sed 's|^\./|/|' | grep -v '/$' | LC_ALL=C sort)
[[ "$amd64_files" == "$expected_files" ]] || fail "amd64 deb file list mismatch"
pass "amd64 deb contents and control metadata"

assert_fails "amd64 rejects AArch64 ELF" \
    "$amd64_script" "$(make_build_dir amd64-arm)" "$tmp/out-amd64-arm"

assert_fails "rejects unknown architecture" \
    "$generic_script" i386 "$(make_build_dir i386)" "$tmp/out-i386"

assert_fails "rejects missing architecture" "$generic_script"
