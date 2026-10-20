#!/usr/bin/env bash
# Flags bare string literals in user-facing QML properties (L1.0 in docs/localization-spec.md).
#
# Checked keys: text, title, label, placeholderText, ToolTip.text, Accessible.name,
# Accessible.description, description, dialogTitle, emptyText, searchPlaceholderText.
# A literal counts when it contains a letter and is not an argument of qsTr, qsTranslate,
# qsTrId, QT_TR_NOOP, QT_TRANSLATE_NOOP or QT_TRID_NOOP. Add "// i18n-ignore" to a line
# to skip it (product names, test-only text). Not counted: one-character literals (glyph
# labels such as "B" or "v"), operands of ==/!=/===/!== and keys declared as a
# non-string property type ("property color text: ..."). Only the first line of a
# multi-line expression is scanned.
#
# The baseline file (scripts/i18n_untranslated_baseline.txt) holds "<count> <path>" per
# file still being wrapped. The lint fails when a file has more findings than its
# baseline (a new untranslated string) or fewer (the baseline is stale: run with
# --update-baseline and commit it). Remove files from it as Phase 1 areas land.
#
# Usage: check_untranslated_qml.sh [--root DIR] [--baseline FILE] [--report | --update-baseline]
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
baseline=""
mode="check"

while (( $# > 0 )); do
  case "$1" in
    --root) root="$(cd "$2" && pwd)"; shift 2 ;;
    --baseline) baseline="$2"; shift 2 ;;
    --report) mode="report"; shift ;;
    --update-baseline) mode="update"; shift ;;
    -h|--help) sed -n '2,16p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "unknown argument: $1" >&2; exit 2 ;;
  esac
done
[[ -n "${baseline}" ]] || baseline="${root}/scripts/i18n_untranslated_baseline.txt"

# Prints "path:line: "literal"" for each finding, sorted by path then line.
scan() {
  (cd "${root}" && find qml -name '*.qml' -print0 | sort -z | xargs -0 -r perl -CSD -ne '
    BEGIN {
      $str  = qr/"(?:[^"\\]|\\.)*"|\x27(?:[^\x27\\]|\\.)*\x27/;
      $call = qr/\b(?:qsTr|qsTranslate|qsTrId|QT_TR_NOOP|QT_TRANSLATE_NOOP|QT_TRID_NOOP)\s*(\((?:[^()"\x27]++|$str|(?-1))*\))/;
      $key  = qr/(?<![\w.])(?:text|title|label|placeholderText|ToolTip\.text|Accessible\.name|Accessible\.description|description|dialogTitle|emptyText|searchPlaceholderText)\s*:(?!:)/;
    }
    close ARGV if eof;    # resets $. per file
    next if /i18n-ignore/;
    my $line = $_;
    # Drop the trailing comment, skipping "//" inside string literals.
    $line =~ s{\G(?:$str|[^"\x27/]|/(?!/))*\K//.*}{}s;
    next if $line =~ /^\s*$/;
    $line =~ s/$call/qsTr()/g;
    $line =~ s/(?:$str)\s*[!=]==?|[!=]==?\s*(?:$str)/ /g;
    $line =~ s/\bproperty\s+(?!string\b|var\b)[\w.<>]+\s+$key//g;
    while ($line =~ /$key/g) {
      my $rest = substr($line, pos($line));
      # The value ends at a top-level comma, semicolon or closing bracket.
      my ($value) = $rest =~ /^((?:$str|[^,;(){}\[\]"\x27]|(\((?:[^()"\x27]++|$str|(?-1))*\))|\[(?:[^\[\]"\x27]++|$str)*\])*)/;
      while ($value =~ /($str)/g) {
        my $lit = $1;
        (my $plain = substr($lit, 1, -1)) =~ s/\\(?:u\{?[0-9a-fA-F]+\}?|x[0-9a-fA-F]{2}|.)/\x{FFFD}/g;
        print "$ARGV:$.: $lit\n" if $plain =~ /\p{L}/ && length($plain) > 1;
      }
    }
  ')
}

findings="$(scan)"

if [[ "${mode}" == "report" ]]; then
  [[ -n "${findings}" ]] && printf '%s\n' "${findings}"
  count="$(grep -c . <<<"${findings}" || true)"
  echo "${count} untranslated literal(s)" >&2
  exit 0
fi

# "<count> <path>" per file, sorted by path.
counts="$( [[ -n "${findings}" ]] && printf '%s\n' "${findings}" | cut -d: -f1 | sort | uniq -c | awk '{print $1, $2}' || true)"

if [[ "${mode}" == "update" ]]; then
  printf '%s' "${counts}" > "${baseline}"
  [[ -n "${counts}" ]] && echo >> "${baseline}"
  echo "wrote ${baseline}" >&2
  exit 0
fi

[[ -f "${baseline}" ]] || { echo "baseline not found: ${baseline}" >&2; exit 2; }

status=0
while read -r path; do
  [[ -n "${path}" ]] || continue
  actual="$(awk -v p="${path}" '$2 == p {print $1}' <<<"${counts}")"
  expected="$(awk -v p="${path}" '$2 == p {print $1}' "${baseline}")"
  actual="${actual:-0}"
  expected="${expected:-0}"
  if (( actual > expected )); then
    echo "${path}: ${actual} untranslated literal(s), baseline allows ${expected}. Wrap them in qsTr():" >&2
    awk -F: -v p="${path}" '$1 == p' <<<"${findings}" | sed 's/^/  /' >&2
    status=1
  elif (( actual < expected )); then
    echo "${path}: ${actual} untranslated literal(s), baseline says ${expected}. Run scripts/check_untranslated_qml.sh --update-baseline and commit it." >&2
    status=1
  fi
done < <( { awk '{print $2}' "${baseline}"; awk '{print $2}' <<<"${counts}"; } | sort -u )

if (( status == 0 )); then
  total="$(awk '{s += $1} END {print s + 0}' "${baseline}")"
  echo "i18n lint passed (${total} literal(s) still allowed by the baseline)"
fi
exit "${status}"
