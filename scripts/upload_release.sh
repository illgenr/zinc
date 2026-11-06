#!/usr/bin/env bash
# Uploads release artifacts to a download server with scp over SSH (the server
# needs only sshd and a POSIX shell with awk; no rsync).
#
# Server details are never stored in the repo. They come from environment
# variables, or from ${ZINC_UPLOAD_CONFIG:-~/.config/Zinc/release-upload.env}
# (KEY=VALUE lines; environment variables win):
#   ZINC_UPLOAD_HOST   SSH destination, ideally a Host alias from ~/.ssh/config
#   ZINC_UPLOAD_DIR    Remote base directory; files go to <dir>/v<version>/
#
# Each uploaded file's checksum is merged into <dir>/v<version>/SHA256SUMS
# (`sha256sum -c` format), replacing any older line for the same file name.
#
# Usage: scripts/upload_release.sh [--latest] [--dry-run] [linux|macos|FILE...]
#   linux    build/appimage/Zinc-<version>-x86_64.AppImage
#   macos    build/macos/Zinc-<version>.dmg
#   FILE     any file (e.g. the Windows zip or installer copied over)
#   With no target, picks linux or macos from the host OS.
#   --latest points <dir>/latest at <dir>/v<version> after the upload.
#   --dry-run prints the commands without running them.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

die() {
  echo "upload_release: $*" >&2
  exit 1
}

usage() {
  sed -n '2,/^set -euo/p' "${BASH_SOURCE[0]}" | sed '$d; s/^# \{0,1\}//'
}

# Wraps a string in single quotes for the remote shell.
shell_quote() {
  printf "'%s'" "${1//\'/\'\\\'\'}"
}

# Reads ZINC_UPLOAD_* keys from the config file without executing it.
# Variables already set in the environment are left alone.
load_config() {
  local path="$1" line key value
  [[ -f "${path}" ]] || return 0
  while IFS= read -r line || [[ -n "${line}" ]]; do
    [[ "${line}" =~ ^[[:space:]]*(ZINC_UPLOAD_[A-Z_]+)[[:space:]]*=[[:space:]]*(.*)$ ]] || continue
    key="${BASH_REMATCH[1]}"
    value="${BASH_REMATCH[2]%"${BASH_REMATCH[2]##*[![:space:]]}"}"
    if [[ "${value}" =~ ^\"(.*)\"$ || "${value}" =~ ^\'(.*)\'$ ]]; then
      value="${BASH_REMATCH[1]}"
    fi
    [[ -n "${!key:-}" ]] || printf -v "${key}" '%s' "${value}"
  done < "${path}"
}

project_version() {
  sed -nE 's/^project\(zinc VERSION ([0-9]+\.[0-9]+\.[0-9]+).*/\1/p' "${repo_root}/CMakeLists.txt" | head -n 1
}

host_target() {
  case "$(uname -s)" in
    Linux) echo linux ;;
    Darwin) echo macos ;;
    *) die "no default target for $(uname -s); pass the files to upload" ;;
  esac
}

artifact_for() {
  local target="$1" version="$2"
  case "${target}" in
    linux) echo "${repo_root}/build/appimage/Zinc-${version}-x86_64.AppImage" ;;
    macos) echo "${repo_root}/build/macos/Zinc-${version}.dmg" ;;
    *) echo "${target}" ;;
  esac
}

sha256_of() {
  if command -v sha256sum >/dev/null 2>&1; then
    sha256sum "$1"
  else
    shasum -a 256 "$1"
  fi | awk '{print $1}'
}

# One `sha256sum -c` line: "<hash>  <file name>".
checksum_line() {
  printf '%s  %s' "$(sha256_of "$1")" "$(basename "$1")"
}

# Remote shell command that renames each uploaded <name>.part to <name> (mode
# 644), then rewrites <dir>/SHA256SUMS: drops the lines for the
# given file names (the name starts at column 67, after the hash and two
# separator characters), appends the new lines, and swaps the file in
# atomically. It contains no double quotes, so PowerShell can pass it as is.
# Usage: finalize_command <dir> <name>... -- <line>...
finalize_command() {
  local dir="$1" names="" renames="" lines="" arg
  shift
  while [[ $# -gt 0 && "$1" != "--" ]]; do
    names+="${names:+/}$1"
    renames+=" && chmod 644 $(shell_quote "$1.part") && mv -f $(shell_quote "$1.part") $(shell_quote "$1")"
    shift
  done
  shift
  for arg in "$@"; do
    lines+=" $(shell_quote "${arg}")"
  done
  printf '%s' "cd $(shell_quote "${dir}")${renames} && touch SHA256SUMS && { awk -v sep=/ -v names=$(shell_quote "${names}") 'BEGIN { n = split(names, a, sep); for (i = 1; i <= n; i++) drop[a[i]] = 1 } !(substr(\$0, 67) in drop)' SHA256SUMS && printf '%s\\n'${lines}; } > SHA256SUMS.part && chmod 644 SHA256SUMS.part && mv -f SHA256SUMS.part SHA256SUMS"
}

dry_run=0
update_latest=0
targets=()
while [[ $# -gt 0 ]]; do
  case "$1" in
    --dry-run) dry_run=1 ;;
    --latest) update_latest=1 ;;
    -h|--help) usage; exit 0 ;;
    -*) die "unknown option: $1" ;;
    *) targets+=("$1") ;;
  esac
  shift
done

load_config "${ZINC_UPLOAD_CONFIG:-${XDG_CONFIG_HOME:-${HOME}/.config}/Zinc/release-upload.env}"
[[ -n "${ZINC_UPLOAD_HOST:-}" ]] || die "set ZINC_UPLOAD_HOST (environment or ~/.config/Zinc/release-upload.env)"
[[ -n "${ZINC_UPLOAD_DIR:-}" ]] || die "set ZINC_UPLOAD_DIR (environment or ~/.config/Zinc/release-upload.env)"

version="$(project_version)"
[[ -n "${version}" ]] || die "could not read the project version from CMakeLists.txt"
[[ ${#targets[@]} -gt 0 ]] || targets=("$(host_target)")

files=()
for target in "${targets[@]}"; do
  file="$(artifact_for "${target}" "${version}")"
  [[ -f "${file}" ]] || die "missing artifact: ${file}"
  files+=("${file}")
done

remote_base="${ZINC_UPLOAD_DIR%/}"
version_dir="v${version}"
remote_dir="${remote_base}/${version_dir}"

run() {
  echo "+ $*"
  [[ "${dry_run}" -eq 1 ]] || "$@"
}

names=()
checksums=()
for file in "${files[@]}"; do
  names+=("$(basename "${file}")")
  checksums+=("$(checksum_line "${file}")")
done

run ssh "${ZINC_UPLOAD_HOST}" mkdir -p "$(shell_quote "${remote_dir}")"
# Upload under a temporary name and rename afterwards, so a partial upload
# never appears under the final file name.
for file in "${files[@]}"; do
  run scp -p "${file}" "${ZINC_UPLOAD_HOST}:${remote_dir}/$(basename "${file}").part"
done
run ssh "${ZINC_UPLOAD_HOST}" "$(finalize_command "${remote_dir}" "${names[@]}" -- "${checksums[@]}")"

if [[ "${update_latest}" -eq 1 ]]; then
  run ssh "${ZINC_UPLOAD_HOST}" ln -sfn "$(shell_quote "${version_dir}")" "$(shell_quote "${remote_base}/latest")"
fi

echo "Uploaded to ${ZINC_UPLOAD_HOST}:${remote_dir}/"
