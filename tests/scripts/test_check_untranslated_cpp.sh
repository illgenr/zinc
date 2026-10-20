#!/usr/bin/env bash
# Self-test for scripts/check_untranslated_cpp.sh (L2.1 in docs/localization-spec.md).
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
lint="${repo_root}/scripts/check_untranslated_cpp.sh"
work="$(mktemp -d)"
trap 'rm -rf "${work}"' EXIT

failures=0
fail() {
  echo "FAIL: $*" >&2
  failures=$((failures + 1))
}

mkdir -p "${work}/src/ui/cli" "${work}/src/network"

# Each line marked FLAG must be reported; nothing else may be.
cat > "${work}/src/ui/Flagged.cpp" <<'EOF'
void Store::run() {
    emit error("Export failed: no folder");                       // FLAG
    emit error(QStringLiteral("Import failed: bad file"));        // FLAG
    emit error("Failed to save page: " + query.lastError().text()); // FLAG
    error = "Cannot read file: " + source;                        // FLAG
    const auto label = cond ? QString("Copy received") : tr("Copy rejected"); // FLAG
    emit status(tr("Sending changes")
                + " · Already current");                          // FLAG
}
EOF

cat > "${work}/src/network/Clean.cpp" <<'EOF'
void Sync::run() {
    emit error(tr("Peer not found"));
    emit error(tr("Failed to connect to %1:%2").arg(host).arg(port));
    error = WorkspaceDirectory::tr("Cannot write workspace metadata.");
    emit requestFailed(id, QString(QT_TRANSLATE_NOOP("LlmController", "Prompt is empty.")));
    error = tr("Rename \"%1\" before copying: synced workspace files need portable names "
               "(no control characters) "
               "and paths up to 1024 characters.").arg(relative);
    qInfo() << "SYNC: Hello identity mismatch; disconnecting"
            << "Remote name is" << name;
    qCWarning(syncLog) << "Failed to send page snapshot";
    query.prepare("SELECT title FROM pages WHERE page_id = ?");
    query.prepare("UPDATE pages SET title = ? "
                  "WHERE page_id = ?");
    return Result<void, Error>::err(Error{"Not connected"});
    const auto name = QStringLiteral("This Device"); // i18n-ignore: advertised to peers
    // emit error("Commented out");
    const auto kind = QStringLiteral("shared-root");
    out.replace('"', QStringLiteral("&quot;"));
    out.replace('\'', QStringLiteral("&#39;"));
    out.replace('<', QStringLiteral("&lt; Not a sentence"));  // i18n-ignore
    emit error(tr("Saved workspace is unavailable: %1").arg(path)); // a comment with "Quoted words"
}
EOF

# CLI output stays English, so src/ui/cli is not scanned.
cat > "${work}/src/ui/cli/Output.cpp" <<'EOF'
void print() { out << "No workspace is open."; }
EOF

expected_flagged=6

# --report lists findings and always exits 0.
report="$("${lint}" --root "${work}" --report)" || fail "--report exited non-zero"
flagged_count="$(grep -c '^src/ui/Flagged.cpp:' <<<"${report}" || true)"
[[ "${flagged_count}" == "${expected_flagged}" ]] \
  || fail "expected ${expected_flagged} findings in Flagged.cpp, got ${flagged_count}:"$'\n'"${report}"
grep -q '^src/network/Clean.cpp:' <<<"${report}" && fail "Clean.cpp should have no findings:"$'\n'"${report}"
grep -q '^src/ui/cli/' <<<"${report}" && fail "CLI sources should not be scanned:"$'\n'"${report}"
grep -q '"Export failed: no folder"' <<<"${report}" || fail "report should quote the literal"
grep -q 'Flagged.cpp:2:' <<<"${report}" || fail "report should give line numbers"

# Any finding fails the check; none passes it.
if out="$("${lint}" --root "${work}" 2>&1)"; then
  fail "lint should fail when a literal is untranslated"
fi
grep -q 'Cannot read file' <<<"${out}" || fail "failure output should list the findings"
rm "${work}/src/ui/Flagged.cpp"
"${lint}" --root "${work}" >/dev/null || fail "lint should pass with no findings"

if (( failures > 0 )); then
  echo "${failures} check(s) failed" >&2
  exit 1
fi
echo "check_untranslated_cpp self-test passed"
