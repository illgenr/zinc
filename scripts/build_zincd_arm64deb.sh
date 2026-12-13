#!/usr/bin/env bash
# Builds zincd_<version>_arm64.deb; see scripts/build_zincd_deb.sh --help.
# Usage: scripts/build_zincd_arm64deb.sh [RELEASE_BUILD_DIR] [OUTPUT_DIR]
exec "$(dirname -- "${BASH_SOURCE[0]}")/build_zincd_deb.sh" arm64 "$@"
