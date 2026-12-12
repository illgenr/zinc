#!/usr/bin/env bash
set -euo pipefail

usage() {
    cat <<'HELP'
Usage: scripts/build_arm64deb.sh [ARM64_RELEASE_BUILD_DIR] [OUTPUT_DIR]

Builds the desktop targets from an existing CMake Release configuration and
creates zinc_<version>_arm64.deb for Debian 13. The build must use Debian's ARM64
Qt 6.8.2 and have desktop extensions and the shared Gambit helper enabled.
Use a Qt 6.8.2 configuration with the QTP0004 workaround for Zinc's QML imports.

Defaults: build/build-arm64-release and build/deb, relative to the repository.
HELP
}

die() {
    printf 'build_arm64deb: %s\n' "$*" >&2
    exit 1
}

if [[ ${1:-} == --help || ${1:-} == -h ]]; then
    usage
    exit 0
fi
if (( $# > 2 )); then
    usage >&2
    exit 2
fi

repo_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
build_dir=${1:-"$repo_dir/build/build-arm64-release"}
output_dir=${2:-"$repo_dir/build/deb"}
cache="$build_dir/CMakeCache.txt"

for tool in cmake dpkg-deb readelf patchelf; do
    command -v "$tool" >/dev/null || die "Missing required tool: $tool"
done
[[ -f "$cache" ]] || die "No CMake configuration in $build_dir (see --help)."
grep -Fxq 'CMAKE_BUILD_TYPE:STRING=Release' "$cache" || die 'CMake build type must be Release.'
for setting in ZINC_BUILD_DESKTOP ZINC_EXTENSIONS ZINC_GAMBIT_HELPER ZINC_GAMBIT_SHARED; do
    grep -Fxq "$setting:BOOL=ON" "$cache" || die "$setting must be ON."
done
version=$(sed -n 's/^CMAKE_PROJECT_VERSION:STATIC=//p' "$cache")
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || die 'Could not read the Zinc release version.'
qt_core_dir=$(sed -n 's/^Qt6Core_DIR:[^=]*=//p' "$cache")
[[ -n "$qt_core_dir" ]] &&
    grep -Fxq 'set(PACKAGE_VERSION "6.8.2")' "$qt_core_dir/Qt6CoreConfigVersionImpl.cmake" ||
    die 'This package targets Debian 13 Qt 6.8.2.'

cmake --build "$build_dir" --target appzinc zinc_extension_host zinc_extension_host_gambit

bin_dir="$build_dir/bin"
for file in zinc zinc-extension-host zinc-extension-host-gambit libgambit.so \
    gambit/bin/gsi gambit/lib/libgambitgsi.so; do
    [[ -f "$bin_dir/$file" ]] || die "Missing build output: $bin_dir/$file"
    readelf -h "$bin_dir/$file" | grep -E 'Machine:[[:space:]]+AArch64$' >/dev/null ||
        die "Build output is not ARM64: $bin_dir/$file"
done
readelf -d "$bin_dir/zinc" | grep -F '[libQt6Core.so.6]' >/dev/null ||
    die 'The executable must link against the system Qt 6 libraries.'

mkdir -p -- "$output_dir"
package=$(mktemp -d)
pending_deb=
cleanup() {
    rm -rf -- "$package"
    if [[ -n "$pending_deb" ]]; then
        rm -f -- "$pending_deb"
    fi
}
trap cleanup EXIT
umask 022
chmod 0755 "$package"

private_dir="$package/usr/lib/zinc"
install -d "$private_dir" "$package/usr/bin" "$package/DEBIAN"
install -m 0755 "$bin_dir/"{zinc,zinc-extension-host,zinc-extension-host-gambit} "$private_dir/"
install -m 0644 "$bin_dir/libgambit.so" "$private_dir/"
cp -a "$bin_dir/gambit" "$private_dir/"
ln -s ../lib/zinc/zinc "$package/usr/bin/zinc"

# Keep the runtime and its libraries together and remove build-tree search paths.
patchelf --remove-rpath "$private_dir/zinc"
patchelf --remove-rpath "$private_dir/zinc-extension-host"
patchelf --set-rpath '$ORIGIN' "$private_dir/zinc-extension-host-gambit"
patchelf --set-rpath '$ORIGIN/../lib:$ORIGIN/../..' "$private_dir/gambit/bin/gsi"
patchelf --set-rpath '$ORIGIN/../..' "$private_dir/gambit/lib/libgambitgsi.so"

app_id=io.github.illgenr.zinc
share="$package/usr/share"
install -Dm644 "$build_dir/dist/$app_id.desktop" "$share/applications/$app_id.desktop"
install -Dm644 "$build_dir/dist/$app_id.metainfo.xml" "$share/metainfo/$app_id.metainfo.xml"
install -Dm644 "$repo_dir/src/assets/icon.png" "$share/icons/hicolor/512x512/apps/zinc.png"
install -Dm644 "$repo_dir/src/assets/icon.svg" "$share/icons/hicolor/scalable/apps/zinc.svg"
install -Dm644 "$repo_dir/license.txt" "$share/doc/zinc/copyright"
install -m 0644 "$repo_dir/LICENSES/GPL-3.0.txt" "$share/doc/zinc/"

installed_size=$(du -sk "$package" | cut -f1)
cat > "$package/DEBIAN/control" <<CONTROL
Package: zinc
Version: $version
Section: editors
Priority: optional
Architecture: arm64
Maintainer: Zinc project <illgenr@users.noreply.github.com>
Installed-Size: $installed_size
Depends: libc6 (>= 2.41), libgcc-s1, libstdc++6 (>= 14), libavahi-client3, libavahi-common3, libqt6core6t64 (>= 6.8.2), libqt6gui6, libqt6network6, libqt6qml6, libqt6quick6, libqt6quickcontrols2-6, libqt6sql6, libqt6sql6-sqlite, qt6-qpa-plugins, qt6-svg-plugins, qml6-module-qt-labs-folderlistmodel, qml6-module-qtcore, qml6-module-qtqml, qml6-module-qtqml-models, qml6-module-qtqml-workerscript, qml6-module-qtquick, qml6-module-qtquick-controls, qml6-module-qtquick-dialogs, qml6-module-qtquick-layouts, qml6-module-qtquick-window
Recommends: qt6-wayland
Homepage: https://github.com/illgenr/zinc
Description: Local-first note taking with peer sync
 Zinc is a Qt Quick note app with Markdown-based pages and peer sync.
 This package includes the Gambit Scheme helper and its runtime.
CONTROL

deb="$output_dir/zinc_${version}_arm64.deb"
pending_deb=$(mktemp "$output_dir/.zinc-arm64.XXXXXX")
dpkg-deb --root-owner-group --build "$package" "$pending_deb"
chmod 0644 "$pending_deb"
mv -f -- "$pending_deb" "$deb"
pending_deb=
printf 'Built %s\n' "$deb"
