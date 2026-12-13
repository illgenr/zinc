#!/usr/bin/env bash
# Builds zincd_<version>_amd64.deb; see scripts/build_zincd_deb.sh --help.
# Usage: scripts/build_zincd_amd64deb.sh [RELEASE_BUILD_DIR] [OUTPUT_DIR]
exec "$(dirname -- "${BASH_SOURCE[0]}")/build_zincd_deb.sh" amd64 "$@"
