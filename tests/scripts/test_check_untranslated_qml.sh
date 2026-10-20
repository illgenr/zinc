#!/usr/bin/env bash
# Self-test for scripts/check_untranslated_qml.sh (L1.0 in docs/localization-spec.md).
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
lint="${repo_root}/scripts/check_untranslated_qml.sh"
work="$(mktemp -d)"
trap 'rm -rf "${work}"' EXIT

failures=0
fail() {
  echo "FAIL: $*" >&2
  failures=$((failures + 1))
}

mkdir -p "${work}/qml/sub"

# Each line marked FLAG must be reported; nothing else may be.
cat > "${work}/qml/Flagged.qml" <<'EOF'
import QtQuick
Item {
    Text { text: "Hello" }                                  // FLAG
    property string title: "Window"                         // FLAG
    title: 'Single quoted'                                  // FLAG
    placeholderText: "Search..."                            // FLAG
    ToolTip.text: "Close"                                   // FLAG
    Accessible.name: "Close button"                         // FLAG
    label: cond ? "Yes" : "No"                              // FLAG x2
    text: qsTr("Saved") + " now"                            // FLAG
    text: count + " words"                                  // FLAG
    readonly property var items: [{ label: "Text", value: "paragraph" }] // FLAG
    text: collapsed
        ? "Expand"                                          // FLAG
        //: translator comment between continuation lines
        : "Collapse"                                        // FLAG
    ToolTip.text: qsTr("Saved")
        + " just now"                                       // FLAG
}
EOF

cat > "${work}/qml/sub/Clean.qml" <<'EOF'
import QtQuick
Item {
    text: qsTr("Hello")
    text: qsTr("Open", "menu action")
    text: qsTr("%n word(s)", "", count)
    text: qsTr("%1 of %2").arg(a).arg(b)
    text: qsTranslate("Ctx", "Thing")
    readonly property var items: [{ label: QT_TR_NOOP("Text"), value: "paragraph" }]
    text: "‹"
    text: ":"
    text: "📝 "
    text: "1."
    text: model.name
    objectName: "saveButton"
    color: "red"
    text: "Brand"  // i18n-ignore: product name
    // text: "Commented out"
    text: url + "://"  // a comment with "quotes"
    text: "tab\"quoted\"" === x ? qsTr("A") : qsTr("B")  // i18n-ignore
    text: kind === "notebook" ? qsTr("Move notebook") : qsTr("Move page")
    text: "dark" !== mode ? qsTr("Light") : qsTr("Dark")
    readonly property color text: mode === "dark" ? "#e6e6e6" : "#1a1a1a"
    property int label: 3
    ToolButton { text: "B"; onClicked: root.bold() }
    text: "\u2194"
    text: collapsed
        ? qsTr("Expand")
        : qsTr("Collapse")
    color: dark
        ? "#e6e6e6"
        : "#1a1a1a"
    text: hasShortcut
        ? qsTr("Expand (%1)").arg("Ctrl+\\")  // i18n-ignore: shortcut
        : qsTr("Expand")
    text: folder.toString().replace("file://", "")
    text: hasFolder
        ? folder.toString().replace("file://", "")
        : qsTr("No folder selected")
    width: 10
    property string mode: dark
        ? "dark"
        : "light"
}
EOF

expected_flagged=14

# --report lists findings and always exits 0.
report="$("${lint}" --root "${work}" --report)" || fail "--report exited non-zero"
flagged_count="$(grep -c '^qml/Flagged.qml:' <<<"${report}" || true)"
[[ "${flagged_count}" == "${expected_flagged}" ]] \
  || fail "expected ${expected_flagged} findings in Flagged.qml, got ${flagged_count}:"$'\n'"${report}"
grep -q '^qml/sub/Clean.qml:' <<<"${report}" && fail "Clean.qml should have no findings:"$'\n'"${report}"
grep -q '"Hello"' <<<"${report}" || fail "report should quote the literal"
grep -q 'Flagged.qml:3:' <<<"${report}" || fail "report should give line numbers"

# No baseline: any finding fails.
baseline="${work}/baseline.txt"
: > "${baseline}"
if "${lint}" --root "${work}" --baseline "${baseline}" >/dev/null 2>&1; then
  fail "lint should fail when findings are not in the baseline"
fi

# --update-baseline writes per-file counts; the lint then passes.
"${lint}" --root "${work}" --baseline "${baseline}" --update-baseline >/dev/null
grep -qx "${expected_flagged} qml/Flagged.qml" "${baseline}" \
  || fail "baseline should hold '${expected_flagged} qml/Flagged.qml', got: $(cat "${baseline}")"
"${lint}" --root "${work}" --baseline "${baseline}" >/dev/null \
  || fail "lint should pass against a fresh baseline"

# A new untranslated string fails (the ratchet).
echo 'Item { text: "Another" }' >> "${work}/qml/Flagged.qml"
if out="$("${lint}" --root "${work}" --baseline "${baseline}" 2>&1)"; then
  fail "lint should fail when a file exceeds its baseline"
fi
grep -q 'Another' <<<"${out}" || fail "failure output should list the findings of the offending file"

# Fewer findings than the baseline also fails, so the baseline is tightened.
cat > "${work}/qml/Flagged.qml" <<'EOF'
Item { text: qsTr("Hello") }
EOF
if out="$("${lint}" --root "${work}" --baseline "${baseline}" 2>&1)"; then
  fail "lint should fail when the baseline is stale"
fi
grep -q 'update-baseline' <<<"${out}" || fail "stale baseline message should mention --update-baseline"

"${lint}" --root "${work}" --baseline "${baseline}" --update-baseline >/dev/null
[[ ! -s "${baseline}" ]] || fail "baseline should be empty once everything is translated: $(cat "${baseline}")"
"${lint}" --root "${work}" --baseline "${baseline}" >/dev/null \
  || fail "lint should pass with no findings and an empty baseline"

if (( failures > 0 )); then
  echo "${failures} check(s) failed" >&2
  exit 1
fi
echo "check_untranslated_qml self-test passed"
