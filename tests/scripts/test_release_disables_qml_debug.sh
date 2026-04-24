#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cmakelists="${repo_root}/CMakeLists.txt"

if grep -Fq 'target_compile_definitions(appzinc PRIVATE QT_QML_DEBUG)' "${cmakelists}"; then
  echo "QT_QML_DEBUG is still enabled unconditionally" >&2
  exit 1
fi

if ! grep -Fq 'set_property(TARGET appzinc PROPERTY QT_ENABLE_QML_DEBUG FALSE)' "${cmakelists}"; then
  echo "Expected Qt auto QML debugging to be disabled" >&2
  exit 1
fi

if ! grep -Fq 'target_compile_definitions(appzinc PRIVATE $<$<CONFIG:Debug>:QT_QML_DEBUG>)' "${cmakelists}"; then
  echo "Expected QT_QML_DEBUG to be limited to Debug builds" >&2
  exit 1
fi

echo "release disables QT_QML_DEBUG"
