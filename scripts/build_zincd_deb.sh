#!/usr/bin/env bash
set -euo pipefail

usage() {
    cat <<'HELP'
Usage: scripts/build_zincd_deb.sh ARCH [RELEASE_BUILD_DIR] [OUTPUT_DIR]

ARCH is the Debian architecture: arm64 or amd64 (x86_64).

Builds the headless daemon targets (zincd, zincctl) from an existing CMake
Release configuration and creates zincd_<version>_<ARCH>.deb for Debian 13.
The build must use Debian's Qt 6.8.2 for ARCH with ZINC_BUILD_DESKTOP=OFF and
ZINC_BUILD_DAEMON=ON.

Defaults: build/build-zincd-<ARCH>-release and build/deb, relative to the repository.
HELP
}

die() {
    printf 'build_zincd_deb: %s\n' "$*" >&2
    exit 1
}

if [[ ${1:-} == --help || ${1:-} == -h ]]; then
    usage
    exit 0
fi
if (( $# < 1 || $# > 3 )); then
    usage >&2
    exit 2
fi

arch=$1
shift
case "$arch" in
    arm64) elf_machine='AArch64' ;;
    amd64) elf_machine='Advanced Micro Devices X86-64' ;;
    *) die "Unsupported architecture '$arch' (expected arm64 or amd64)." ;;
esac

repo_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
build_dir=${1:-"$repo_dir/build/build-zincd-${arch}-release"}
output_dir=${2:-"$repo_dir/build/deb"}
cache="$build_dir/CMakeCache.txt"

for tool in cmake dpkg-deb dpkg-shlibdeps readelf patchelf; do
    command -v "$tool" >/dev/null || die "Missing required tool: $tool"
done
[[ -f "$cache" ]] || die "No CMake configuration in $build_dir (see --help)."
grep -Fxq 'CMAKE_BUILD_TYPE:STRING=Release' "$cache" || die 'CMake build type must be Release.'
grep -Fxq 'ZINC_BUILD_DESKTOP:BOOL=OFF' "$cache" || die 'ZINC_BUILD_DESKTOP must be OFF.'
grep -Fxq 'ZINC_BUILD_DAEMON:BOOL=ON' "$cache" || die 'ZINC_BUILD_DAEMON must be ON.'
version=$(sed -n 's/^CMAKE_PROJECT_VERSION:STATIC=//p' "$cache")
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || die 'Could not read the Zinc release version.'
qt_core_dir=$(sed -n 's/^Qt6Core_DIR:[^=]*=//p' "$cache")
[[ -n "$qt_core_dir" && -f "$qt_core_dir/Qt6CoreConfigVersionImpl.cmake" ]] &&
    grep -Fxq 'set(PACKAGE_VERSION "6.8.2")' "$qt_core_dir/Qt6CoreConfigVersionImpl.cmake" ||
    die 'This package targets Debian 13 Qt 6.8.2.'

cmake --build "$build_dir" --target zincd zincctl

bin_dir="$build_dir/bin"
for bin in zincd zincctl; do
    [[ -f "$bin_dir/$bin" ]] || die "Missing build output: $bin_dir/$bin"
    elf_header=$(readelf -h "$bin_dir/$bin")
    grep -E "Machine:[[:space:]]+${elf_machine}\$" <<<"$elf_header" >/dev/null ||
        die "Build output is not $arch: $bin_dir/$bin"
    elf_dynamic=$(readelf -d "$bin_dir/$bin")
    needed=$(grep '(NEEDED)' <<<"$elf_dynamic" || true)
    grep -F '[libQt6Core.so.6]' <<<"$needed" >/dev/null ||
        die "Build output must link against libQt6Core.so.6: $bin_dir/$bin"
    if grep -E '\[libQt6(Gui|Qml|Quick|Widgets|Svg)' <<<"$needed" >/dev/null; then
        die "Build output must not link against desktop Qt libraries: $bin_dir/$bin"
    fi
done

mkdir -p -- "$output_dir"
package=$(mktemp -d)
shlib_work=$(mktemp -d)
pending_deb=
cleanup() {
    rm -rf -- "$package" "$shlib_work"
    if [[ -n "$pending_deb" ]]; then
        rm -f -- "$pending_deb"
    fi
}
trap cleanup EXIT
umask 022
chmod 0755 "$package"

install -d "$package/usr/bin" "$package/usr/lib/systemd/user" \
    "$package/usr/share/doc/zincd" "$package/DEBIAN"
install -m 0755 "$bin_dir/zincd" "$bin_dir/zincctl" "$package/usr/bin/"
install -m 0644 "$repo_dir/install/linux/systemd/zincd.service" \
    "$package/usr/lib/systemd/user/zincd.service"
install -m 0644 "$repo_dir/license.txt" "$package/usr/share/doc/zincd/copyright"
install -m 0644 "$repo_dir/LICENSES/GPL-3.0.txt" "$package/usr/share/doc/zincd/GPL-3.0.txt"

for bin in zincd zincctl; do
    patchelf --remove-rpath "$package/usr/bin/$bin"
    staged_dynamic=$(readelf -d "$package/usr/bin/$bin")
    if grep -E '\((RPATH|RUNPATH)\)' <<<"$staged_dynamic" >/dev/null; then
        die "RPATH/RUNPATH remains after stripping: $bin"
    fi
done

mkdir -p "$shlib_work/debian"
cat > "$shlib_work/debian/control" <<SHLIB_CONTROL
Source: zincd

Package: zincd
Architecture: $arch
SHLIB_CONTROL

shlib_args=(-O -e "$package/usr/bin/zincd" -e "$package/usr/bin/zincctl")
if [[ -n ${ZINC_DPKG_ADMINDIR:-} ]]; then
    shlib_args=(--admindir="$ZINC_DPKG_ADMINDIR" "${shlib_args[@]}")
fi
shlib_output=$(cd "$shlib_work" && dpkg-shlibdeps "${shlib_args[@]}")
shlib_depends=$(sed -n 's/^shlibs:Depends=//p' <<<"$shlib_output")
[[ -n "$shlib_depends" ]] || die 'dpkg-shlibdeps returned empty shlibs:Depends.'

if grep -E '(^|,|[[:space:]])libqt6sql6-sqlite([[:space:],(]|$)' <<<"$shlib_depends" >/dev/null; then
    depends="$shlib_depends"
else
    depends="$shlib_depends, libqt6sql6-sqlite"
fi

for req in libqt6core libqt6network libqt6sql libqt6sql6-sqlite; do
    grep -F "$req" <<<"$depends" >/dev/null ||
        die "Derived Depends is missing required package '$req': $depends"
done
for forbidden in libqt6gui libqt6qml libqt6quick libqt6widgets libqt6svg qt6-qpa-plugins qml6-module-; do
    if grep -F "$forbidden" <<<"$depends" >/dev/null; then
        die "Derived Depends contains forbidden desktop Qt package '$forbidden': $depends"
    fi
done

installed_size=$(du -sk "$package" | cut -f1)
cat > "$package/DEBIAN/control" <<CONTROL
Package: zincd
Version: $version
Section: utils
Priority: optional
Architecture: $arch
Maintainer: Zinc project <illgenr@users.noreply.github.com>
Installed-Size: $installed_size
Depends: $depends
Homepage: https://github.com/illgenr/zinc
Description: Headless Zinc daemon and CLI
 zincd runs a headless Zinc workspace service with the local application API
 and optional peer sync, without requiring a display server or desktop Qt
 runtime. Includes zincctl and a systemd user unit.
CONTROL

deb="$output_dir/zincd_${version}_${arch}.deb"
pending_deb=$(mktemp "$output_dir/.zincd-${arch}.XXXXXX")
dpkg-deb --root-owner-group --build "$package" "$pending_deb"
chmod 0644 "$pending_deb"
mv -f -- "$pending_deb" "$deb"
pending_deb=

for bin in zincd zincctl; do
    printf 'NEEDED (%s):\n' "$bin"
    readelf -d "$package/usr/bin/$bin" | grep '(NEEDED)' || true
done
printf 'Built %s\n' "$deb"
