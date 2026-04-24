#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
script_path="${repo_root}/scripts/update_version.sh"

assert_contains() {
  local path="$1"
  local expected="$2"

  if ! grep -Fq "$expected" "$path"; then
    echo "Expected '$expected' in $path" >&2
    echo "--- $path ---" >&2
    cat "$path" >&2
    exit 1
  fi
}

tmp_dir="$(mktemp -d)"
trap 'rm -rf "${tmp_dir}"' EXIT

mkdir -p \
  "${tmp_dir}/scripts" \
  "${tmp_dir}/qml/dialogs/settings" \
  "${tmp_dir}/android" \
  "${tmp_dir}/install/wininstaller/config" \
  "${tmp_dir}/install/wininstaller/packages/Zinc/meta" \
  "${tmp_dir}/src"

cp "${script_path}" "${tmp_dir}/scripts/update_version.sh"
chmod +x "${tmp_dir}/scripts/update_version.sh"

cat <<'EOF' > "${tmp_dir}/CMakeLists.txt"
project(zinc VERSION 0.6.0 LANGUAGES C CXX)
set_target_properties(appzinc PROPERTIES
    MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
    MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}
)
EOF

cat <<'EOF' > "${tmp_dir}/android/AndroidManifest.xml"
<manifest android:versionCode="600" android:versionName="0.6.0"></manifest>
EOF

cat <<'EOF' > "${tmp_dir}/qml/dialogs/settings/AboutSettingsPage.qml"
Text {
    text: "Version 0.6.0"
}
EOF

cat <<'EOF' > "${tmp_dir}/src/main.cpp"
app.setApplicationVersion("0.1.0");
EOF

cat <<'EOF' > "${tmp_dir}/install/wininstaller/config/config.xml"
<Installer>
    <Version>0.6.0</Version>
</Installer>
EOF

cat <<'EOF' > "${tmp_dir}/install/wininstaller/packages/Zinc/meta/package.xml"
<Package>
    <Version>0.6.0</Version>
</Package>
EOF

"${tmp_dir}/scripts/update_version.sh" 1.2.3

assert_contains "${tmp_dir}/CMakeLists.txt" "project(zinc VERSION 1.2.3 LANGUAGES C CXX)"
assert_contains "${tmp_dir}/android/AndroidManifest.xml" 'android:versionCode="10203"'
assert_contains "${tmp_dir}/android/AndroidManifest.xml" 'android:versionName="1.2.3"'
assert_contains "${tmp_dir}/qml/dialogs/settings/AboutSettingsPage.qml" 'text: "Version 1.2.3"'
assert_contains "${tmp_dir}/src/main.cpp" 'app.setApplicationVersion("1.2.3");'
assert_contains "${tmp_dir}/install/wininstaller/config/config.xml" "<Version>1.2.3</Version>"
assert_contains "${tmp_dir}/install/wininstaller/packages/Zinc/meta/package.xml" "<Version>1.2.3</Version>"

if "${tmp_dir}/scripts/update_version.sh" 1.2 >/dev/null 2>&1; then
  echo "Expected invalid version format to fail" >&2
  exit 1
fi

echo "update_version.sh test passed"
