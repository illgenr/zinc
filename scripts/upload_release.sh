#!/usr/bin/env bash
# Uploads release artifacts to the download server with scp over SSH (the
# server needs only sshd and a POSIX shell with awk; no rsync).
#
# Server details are never stored in the repo. They come from environment
# variables, or from ${ZINC_UPLOAD_CONFIG:-~/.config/Zinc/release-upload.env}
# (KEY=VALUE lines; environment variables win):
#   ZINC_UPLOAD_HOST   SSH destination, ideally a Host alias from ~/.ssh/config
#   ZINC_UPLOAD_DIR    The site's releases directory (not the generated _site/);
#                      files go to <dir>/v<version>/
#
# Files are uploaded into the hidden staging folder <dir>/.v<version>.partial/,
# which the site neither serves nor scans, and moved into <dir>/v<version>/ once
# all of them are there (the whole folder is renamed when it is new; otherwise
# each file replaces its namesake by rename, so no published file is modified in
# place). Everything is written with umask 002: files 664, folders 2775, so the
# site maintainer (group of the releases folder) can overwrite them. Each file's
# checksum is merged into v<version>/SHA256SUMS (`sha256sum -c` format); the site
# regenerates that file anyway.
#
# Accepted release names: *x86_64.AppImage, *aarch64.AppImage, *_arm64.deb,
# *_amd64.deb, *mac.zip, *.dmg, *.exe, *win.7z, *windows-x64.zip.
#
# Usage: scripts/upload_release.sh [--dry-run] [linux|arm64deb|zincd-arm64deb|zincd-amd64deb|macos|FILE]...
#   linux          build/appimage/Zinc-<version>-x86_64.AppImage
#   arm64deb       build/deb/zinc_<version>_arm64.deb
#   zincd-arm64deb build/deb/zincd_<version>_arm64.deb
#   zincd-amd64deb build/deb/zincd_<version>_amd64.deb
#   macos          build/macos/Zinc-<version>.dmg
#   FILE           any file (e.g. the Windows zip or installer copied over)
#   With no target, Linux includes any present AppImage and .deb packages.
#   With no target on macOS, selects the macos artifact.
#   --dry-run prints the commands without running them.
# Afterwards, ask the site maintainer to publish the version
# (npm run release:update -- --build).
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

# Plain X.Y.Z only: the site ignores version folders with suffixes like -rc1.
project_version() {
  sed -nE 's/^project\(zinc VERSION ([0-9]+\.[0-9]+\.[0-9]+)[ )].*/\1/p' "${repo_root}/CMakeLists.txt" | head -n 1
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
    arm64deb) echo "${repo_root}/build/deb/zinc_${version}_arm64.deb" ;;
    zincd-arm64deb) echo "${repo_root}/build/deb/zincd_${version}_arm64.deb" ;;
    zincd-amd64deb) echo "${repo_root}/build/deb/zincd_${version}_amd64.deb" ;;
    macos) echo "${repo_root}/build/macos/Zinc-${version}.dmg" ;;
    *) echo "${target}" ;;
  esac
}

# Release artifact file names accepted by this uploader.
is_recognised_name() {
  case "$1" in
    SHA256SUMS) return 1 ;;
    *x86_64.AppImage | *aarch64.AppImage | *_arm64.deb | *_amd64.deb | *mac.zip | *.dmg | *.exe | *win.7z | *windows-x64.zip) return 0 ;;
    *) return 1 ;;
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

# Remote shell command that empties the staging folder <base>/<staging>
# (left over from an interrupted upload) and creates it 2775.
prepare_command() {
  local base="$1" staging="$2"
  printf '%s' "umask 002 && cd $(shell_quote "${base}") && rm -rf $(shell_quote "${staging}") && mkdir $(shell_quote "${staging}") && chmod 2775 $(shell_quote "${staging}")"
}

# Remote shell command that publishes the uploaded files from <base>/<staging>
# to <base>/<final>. It writes <staging>/SHA256SUMS from <final>/SHA256SUMS
# without the lines for the given file names (the name starts at column 67,
# after the hash and two separator characters) plus the new lines, makes the
# files 664, then renames <staging> to <final>, or, when <final> exists, renames
# each file into it. It contains no double quotes, so PowerShell can pass it as
# is (upload_release.ps1 builds the same command).
# Usage: finalize_command <base> <staging> <final> <name>... -- <line>...
finalize_command() {
  local base="$1" staging="$2" final="$3" names="" staged="" lines="" arg
  shift 3
  while [[ $# -gt 0 && "$1" != "--" ]]; do
    names+="${names:+/}$1"
    staged+=" $(shell_quote "${staging}/$1")"
    shift
  done
  shift
  for arg in "$@"; do
    lines+=" $(shell_quote "${arg}")"
  done
  local q_staging q_final q_old_sums
  q_staging="$(shell_quote "${staging}")"
  q_final="$(shell_quote "${final}")"
  q_old_sums="$(shell_quote "${final}/SHA256SUMS")"
  staged+=" $(shell_quote "${staging}/SHA256SUMS")"
  printf '%s' "umask 002 && cd $(shell_quote "${base}") && { if [ -f ${q_old_sums} ]; then awk -v sep=/ -v names=$(shell_quote "${names}") 'BEGIN { n = split(names, a, sep); for (i = 1; i <= n; i++) drop[a[i]] = 1 } !(substr(\$0, 67) in drop)' ${q_old_sums}; fi && printf '%s\\n'${lines}; } > $(shell_quote "${staging}/SHA256SUMS") && chmod 664${staged} && if [ -d ${q_final} ]; then mv -f${staged} ${q_final}/ && rmdir ${q_staging}; else mv ${q_staging} ${q_final}; fi"
}

dry_run=0
targets=()
while [[ $# -gt 0 ]]; do
  case "$1" in
    --dry-run) dry_run=1 ;;
    -h|--help) usage; exit 0 ;;
    -*) die "unknown option: $1" ;;
    *) targets+=("$1") ;;
  esac
  shift
done

load_config "${ZINC_UPLOAD_CONFIG:-${XDG_CONFIG_HOME:-${HOME}/.config}/Zinc/release-upload.env}"
[[ -n "${ZINC_UPLOAD_HOST:-}" ]] || die "set ZINC_UPLOAD_HOST (environment or ~/.config/Zinc/release-upload.env)"
[[ -n "${ZINC_UPLOAD_DIR:-}" ]] || die "set ZINC_UPLOAD_DIR (environment or ~/.config/Zinc/release-upload.env)"
case "/${ZINC_UPLOAD_DIR}/" in
  */_site/*) die "ZINC_UPLOAD_DIR (${ZINC_UPLOAD_DIR}) is inside _site/, the site's build output, which is wiped on every build; use the releases directory" ;;
esac

version="$(project_version)"
[[ -n "${version}" ]] || die "could not read a plain X.Y.Z project version from CMakeLists.txt"
if [[ ${#targets[@]} -eq 0 ]]; then
  default_target="$(host_target)"
  if [[ "${default_target}" == linux ]]; then
    for candidate in linux arm64deb zincd-arm64deb zincd-amd64deb; do
      if [[ -f "$(artifact_for "${candidate}" "${version}")" ]]; then
        targets+=("${candidate}")
      fi
    done
    if [[ ${#targets[@]} -eq 0 ]]; then
      die "missing Linux artifacts for ${version}: none of $(artifact_for linux "${version}"), $(artifact_for arm64deb "${version}"), $(artifact_for zincd-arm64deb "${version}"), $(artifact_for zincd-amd64deb "${version}") exist"
    fi
  else
    targets=("${default_target}")
  fi
fi

files=()
names=()
for target in "${targets[@]}"; do
  file="$(artifact_for "${target}" "${version}")"
  [[ -f "${file}" ]] || die "missing artifact: ${file}"
  name="$(basename "${file}")"
  is_recognised_name "${name}" \
    || die "the uploader ignores ${name}; names must end in x86_64.AppImage, aarch64.AppImage, _arm64.deb, _amd64.deb, mac.zip, .dmg, .exe, win.7z or windows-x64.zip"
  files+=("${file}")
  names+=("${name}")
done

remote_base="${ZINC_UPLOAD_DIR%/}"
version_dir="v${version}"
staging_dir=".${version_dir}.partial"

run() {
  echo "+ $*"
  [[ "${dry_run}" -eq 1 ]] || "$@"
}

checksums=()
for file in "${files[@]}"; do
  checksums+=("$(checksum_line "${file}")")
done

run ssh "${ZINC_UPLOAD_HOST}" "$(prepare_command "${remote_base}" "${staging_dir}")"
for file in "${files[@]}"; do
  run scp "${file}" "${ZINC_UPLOAD_HOST}:${remote_base}/${staging_dir}/$(basename "${file}")"
done
run ssh "${ZINC_UPLOAD_HOST}" "$(finalize_command "${remote_base}" "${staging_dir}" "${version_dir}" "${names[@]}" -- "${checksums[@]}")"

if [[ "${dry_run}" -eq 1 ]]; then
  echo "Dry run: would upload to ${ZINC_UPLOAD_HOST}:${remote_base}/${version_dir}/"
else
  echo "Uploaded to ${ZINC_UPLOAD_HOST}:${remote_base}/${version_dir}/"
  echo "Next: ask the site maintainer to publish ${version_dir} (npm run release:update -- --build)."
fi
