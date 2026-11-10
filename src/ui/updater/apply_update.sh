#!/bin/sh
# Installs a downloaded, checksum-verified Zinc update after Zinc exits, then optionally
# relaunches it. Zinc extracts this script from its resources and starts it detached.
#
# Usage: apply_update.sh <pid> <appimage|macos> <package> <target> <relaunch 0|1> <log>
#   appimage  <package> is the new .AppImage; it replaces the <target> file in place, so
#             menu entries and shortcuts pointing at <target> keep working.
#   macos     <package> is the release .dmg; its .app replaces the <target> bundle. The new
#             app must pass `codesign --verify` and, when the installed app is signed, carry
#             the same Team ID.
# The old version is kept untouched when any step fails.
set -u

pid="$1"
kind="$2"
package="$3"
target="$4"
relaunch="$5"
log="$6"

# Appended, not prepended: entries from the old AppImage mount simply stop existing.
PATH="${PATH:-}:/usr/bin:/bin:/usr/sbin:/sbin"
export PATH

log() {
  printf '%s %s\n' "$(date '+%Y-%m-%dT%H:%M:%S')" "$*" >> "${log}" 2>/dev/null || true
}

fail() {
  log "update failed: $*"
  relaunch_app
  exit 1
}

relaunch_app() {
  [ "${relaunch}" = "1" ] || return 0
  log "relaunching ${target}"
  case "${kind}" in
    macos) open "${target}" >/dev/null 2>&1 || log "could not relaunch ${target}" ;;
    *) nohup "${target}" >/dev/null 2>&1 & ;;
  esac
}

# Waits up to two minutes for Zinc to exit, so its files and database are closed.
wait_for_exit() {
  tries=0
  while kill -0 "${pid}" 2>/dev/null; do
    tries=$((tries + 1))
    [ "${tries}" -le 600 ] || fail "Zinc (pid ${pid}) did not exit"
    sleep 0.2
  done
}

team_id() {
  codesign -dv "$1" 2>&1 | sed -n 's/^TeamIdentifier=//p' | grep -v '^not set$' | head -n 1
}

install_appimage() {
  staged="${target}.zinc-new"
  cp "${package}" "${staged}" || fail "could not copy ${package} beside ${target}"
  chmod 755 "${staged}" || fail "could not make ${staged} executable"
  # Same directory, so the rename is atomic.
  mv -f "${staged}" "${target}" || { rm -f "${staged}"; fail "could not replace ${target}"; }
}

install_macos() {
  mount_point="$(mktemp -d "${TMPDIR:-/tmp}/zinc-update.XXXXXX")" || fail "could not create a mount point"
  hdiutil attach -nobrowse -readonly -noautoopen -mountpoint "${mount_point}" "${package}" >/dev/null \
    || fail "could not mount ${package}"
  source_app="$(find "${mount_point}" -maxdepth 1 -name '*.app' -type d | head -n 1)"
  if [ -z "${source_app}" ]; then
    hdiutil detach "${mount_point}" -quiet
    fail "no app bundle in ${package}"
  fi
  if ! codesign --verify --deep --strict "${source_app}" >/dev/null 2>&1; then
    hdiutil detach "${mount_point}" -quiet
    fail "the new app's code signature is not valid"
  fi
  old_team="$(team_id "${target}")"
  new_team="$(team_id "${source_app}")"
  if [ -n "${old_team}" ] && [ "${old_team}" != "${new_team}" ]; then
    hdiutil detach "${mount_point}" -quiet
    fail "the new app is signed by team '${new_team}', not '${old_team}'"
  fi

  staged="${target}.zinc-new"
  previous="${target}.zinc-old"
  rm -rf "${staged}" "${previous}"
  if ! ditto "${source_app}" "${staged}"; then
    rm -rf "${staged}"
    hdiutil detach "${mount_point}" -quiet
    fail "could not copy the new app beside ${target}"
  fi
  hdiutil detach "${mount_point}" -quiet
  mv "${target}" "${previous}" || { rm -rf "${staged}"; fail "could not move ${target} aside"; }
  if ! mv "${staged}" "${target}"; then
    mv "${previous}" "${target}"
    rm -rf "${staged}"
    fail "could not move the new app into place"
  fi
  rm -rf "${previous}"
}

log "installing ${package} over ${target} (${kind})"
wait_for_exit
case "${kind}" in
  appimage) install_appimage ;;
  macos) install_macos ;;
  *) fail "unknown update kind ${kind}" ;;
esac
rm -f "${package}"
log "update installed"
relaunch_app
exit 0
