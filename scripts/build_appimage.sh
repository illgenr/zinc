#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build_dir="${BUILD_DIR:-${repo_root}/build/build-release}"
appdir="${APPDIR:-${repo_root}/build/AppDir}"
output_dir="${OUTPUT_DIR:-${repo_root}/build/appimage}"
cmake_prefix_path="${CMAKE_PREFIX_PATH:-${HOME}/Qt/6.10.1/gcc_64/lib/cmake}"
qt_root="${QT_ROOT:-${HOME}/Qt/6.10.1/gcc_64}"
backend="${APPIMAGE_BACKEND:-auto}"
appimage_builder_bin="${APPIMAGE_BUILDER:-}"
appimage_builder_recipe="${APPIMAGE_BUILDER_RECIPE:-${repo_root}/build/AppImageBuilder.generated.yml}"
appimage_builder_workdir="${APPIMAGE_BUILDER_BUILD_DIR:-${repo_root}/build/appimage-builder}"

linuxdeploy_bin="${LINUXDEPLOY:-}"
linuxdeploy_plugin_qt_bin="${LINUXDEPLOY_PLUGIN_QT:-}"
linuxdeployqt_bin="${LINUXDEPLOYQT:-}"

app_id="io.github.illgenr.zinc"
desktop_file="${appdir}/usr/share/applications/${app_id}.desktop"
metainfo_file="${appdir}/usr/share/metainfo/${app_id}.metainfo.xml"
icon_png="${repo_root}/src/assets/icon.png"
icon_svg="${repo_root}/src/assets/icon.svg"
executable="${appdir}/usr/bin/zinc"
# Desktop extension helper, installed beside zinc (src/extensions/host_main.cpp).
extension_host="${appdir}/usr/bin/zinc-extension-host"

if [[ -z "${appimage_builder_bin}" ]] && command -v appimage-builder >/dev/null 2>&1; then
  appimage_builder_bin="$(command -v appimage-builder)"
fi

if [[ -z "${appimage_builder_bin}" ]] && [[ -x "${HOME}/Applications/appimage-builder-x86_64.AppImage" ]]; then
  appimage_builder_bin="${HOME}/Applications/appimage-builder-x86_64.AppImage"
fi

if [[ -z "${linuxdeploy_bin}" ]] && command -v linuxdeploy >/dev/null 2>&1; then
  linuxdeploy_bin="$(command -v linuxdeploy)"
fi

if [[ -z "${linuxdeploy_plugin_qt_bin}" ]] && command -v linuxdeploy-plugin-qt >/dev/null 2>&1; then
  linuxdeploy_plugin_qt_bin="$(command -v linuxdeploy-plugin-qt)"
fi

if [[ -z "${linuxdeployqt_bin}" ]] && command -v linuxdeployqt >/dev/null 2>&1; then
  linuxdeployqt_bin="$(command -v linuxdeployqt)"
fi

if [[ "${backend}" == "auto" ]]; then
  if [[ -x "${appimage_builder_bin:-}" ]]; then
    backend="appimage-builder"
  elif [[ -x "${linuxdeploy_bin:-}" ]]; then
    backend="linuxdeploy"
  elif [[ -x "${linuxdeployqt_bin:-}" ]]; then
    backend="linuxdeployqt"
  else
    backend="missing"
  fi
fi

if [[ "${backend}" == "missing" ]]; then
  cat >&2 <<'EOF'
Missing AppImage deployment tooling.

Install or provide one of:
  - appimage-builder
  - linuxdeploy + linuxdeploy-plugin-qt
  - linuxdeployqt

Then rerun this script.
EOF
  exit 1
fi

if [[ ! -d "${qt_root}" ]]; then
  echo "Missing Qt root: ${qt_root}" >&2
  exit 1
fi

mkdir -p "${output_dir}"
rm -rf "${appdir}" "${appimage_builder_workdir}"

validate_installed_metadata() {
  if [[ ! -f "${desktop_file}" ]]; then
    echo "Missing desktop file after install: ${desktop_file}" >&2
    exit 1
  fi

  if [[ ! -x "${executable}" ]]; then
    echo "Missing installed executable: ${executable}" >&2
    exit 1
  fi

  if command -v desktop-file-validate >/dev/null 2>&1; then
    desktop-file-validate "${desktop_file}"
  fi

  if command -v appstreamcli >/dev/null 2>&1 && [[ -f "${metainfo_file}" ]]; then
    appstreamcli validate --no-net "${metainfo_file}"
  fi
}

if [[ "${backend}" == "appimage-builder" ]]; then
  app_version="$(sed -nE 's/^project\(zinc VERSION ([^ ]+) LANGUAGES.*$/\1/p' "${repo_root}/CMakeLists.txt" | head -1)"
  if [[ -z "${app_version}" ]]; then
    echo "Unable to determine app version from CMakeLists.txt" >&2
    exit 1
  fi

  mkdir -p "$(dirname "${appimage_builder_recipe}")"
  sed \
    -e "s|{{REPO_ROOT}}|${repo_root}|g" \
    -e "s|{{CMAKE_PREFIX_PATH}}|${cmake_prefix_path}|g" \
    -e "s|{{QT_ROOT}}|${qt_root}|g" \
    -e "s|{{APP_VERSION}}|${app_version}|g" \
    "${repo_root}/install/linux/AppImageBuilder.yml.in" > "${appimage_builder_recipe}"

  "${appimage_builder_bin}" \
    --recipe "${appimage_builder_recipe}" \
    --build-dir "${appimage_builder_workdir}" \
    --appdir "${appdir}" \
    --skip-tests
else
  cmake -S "${repo_root}" -B "${build_dir}" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_PREFIX_PATH="${cmake_prefix_path}" \
    -DZINC_BUILD_TESTS=OFF \
    -DZINC_EXTENSIONS=ON

  cmake --build "${build_dir}" --parallel
  cmake --install "${build_dir}" --prefix "${appdir}/usr"
  validate_installed_metadata
  if [[ ! -x "${extension_host}" ]]; then
    echo "Missing ${extension_host}; the release build must ship the extension helper." >&2
    exit 1
  fi
fi

if [[ "${backend}" == "linuxdeploy" ]]; then
  if [[ ! -x "${linuxdeploy_plugin_qt_bin:-}" ]]; then
    echo "Missing linuxdeploy Qt plugin (need 'linuxdeploy-plugin-qt' on PATH or LINUXDEPLOY_PLUGIN_QT)." >&2
    exit 1
  fi

  export QML_SOURCES_PATHS="${repo_root}/qml"
  export EXTRA_PLATFORM_PLUGINS="libqxcb.so"

  "${linuxdeploy_bin}" \
    --appdir "${appdir}" \
    --desktop-file "${desktop_file}" \
    --icon-file "${icon_png}" \
    --icon-file "${icon_svg}" \
    --executable "${executable}" \
    --executable "${extension_host}" \
    --plugin qt \
    --output appimage
elif [[ "${backend}" == "linuxdeployqt" ]]; then
  export QML_SOURCES_PATHS="${repo_root}/qml"

  "${linuxdeployqt_bin}" "${desktop_file}" \
    -qmldir="${repo_root}/qml" \
    -executable="${executable}" \
    -executable="${extension_host}" \
    -appimage
fi

find "${repo_root}" -maxdepth 1 -type f -name 'Zinc*.AppImage' -exec mv -f {} "${output_dir}/" \;
find "${repo_root}" -maxdepth 1 -type f -name 'zinc*.AppImage' -exec mv -f {} "${output_dir}/" \;
find "${appimage_builder_workdir}" -maxdepth 1 -type f -name '*.AppImage' -exec mv -f {} "${output_dir}/" \; 2>/dev/null || true
if [[ ! -x "${extension_host}" ]]; then
  echo "AppDir is missing ${extension_host}; extensions would not run from the AppImage." >&2
  exit 1
fi
find "${output_dir}" -maxdepth 1 -type f -name '*.AppImage' -print
