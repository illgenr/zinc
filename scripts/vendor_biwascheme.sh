#!/usr/bin/env bash
# Regenerates third_party/biwascheme/biwascheme-core.js from the pinned npm release.
# Usage: bash scripts/vendor_biwascheme.sh
set -euo pipefail

VERSION=0.8.3
SHA256=7b20db9cef647130490f987fbf01f75eac952a6e24c371e453c6944639cec30f
URL="https://registry.npmjs.org/biwascheme/-/biwascheme-${VERSION}.tgz"
MARKER='^Console\.puts = function'

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
out="${repo_root}/third_party/biwascheme/biwascheme-core.js"
work="$(mktemp -d)"
trap 'rm -rf "${work}"' EXIT

curl -fsSL -o "${work}/biwascheme.tgz" "${URL}"
echo "${SHA256}  ${work}/biwascheme.tgz" | sha256sum -c -
tar -xzf "${work}/biwascheme.tgz" -C "${work}" package/release/node_biwascheme.js

src="${work}/package/release/node_biwascheme.js"
line="$(grep -n -m1 -E "${MARKER}" "${src}" | cut -d: -f1)"
if [[ -z "${line}" ]]; then
    echo "vendor_biwascheme: marker not found; the upstream layout changed" >&2
    exit 1
fi
# QJSEngine (Qt 6.10) cannot parse async functions. The core's only ones are two unused
# Pair methods (eachAsync, mapAsync); drop them, from their header to their closing brace.
head -n "$((line - 1))" "${src}" \
    | awk '/^  async [A-Za-z]+\(func\) \{$/ { skipping = 1; removed++; next }
           skipping && /^  }$/ { skipping = 0; next }
           !skipping { print }
           END { if (removed != 2) { print "expected 2 async methods, found " removed > "/dev/stderr"; exit 1 } }' \
    > "${out}"
if grep -nE '(^|[^A-Za-z_])(async|await)[[:space:]]' "${out}" | grep -v '^[0-9]*:[[:space:]]*//'; then
    echo "vendor_biwascheme: async code remains; QJSEngine cannot parse it" >&2
    exit 1
fi
if grep -nE 'require\(|process\.' "${out}"; then
    echo "vendor_biwascheme: Node.js references remain in the core" >&2
    exit 1
fi
echo "Wrote ${out} ($(wc -c < "${out}") bytes)"
