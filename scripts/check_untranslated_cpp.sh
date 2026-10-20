#!/usr/bin/env bash
# Flags sentence-like string literals in user-facing C++ (L2.1 in docs/localization-spec.md).
#
# Scans src/ui and src/network (*.cpp, *.hpp). A literal counts when its first letter is
# upper case and it has a lowercase letter and a space ("Export failed: ..."), and it is
# not an argument of tr, QCoreApplication::translate, QT_TR_NOOP or QT_TRANSLATE_NOOP.
# Not counted: log statements (qDebug, qInfo, qWarning, qCritical, qFatal, qC*, including
# their continuation lines), SQL text, zinc::Error{...} diagnostics and lines marked
# "// i18n-ignore" (stored data, protocol text, file names). A translate call may span lines. Excluded files print English on purpose (decision 4): CLI
# output (src/ui/cli/**), the developer console and the hello-policy log reasons.
#
# Usage: check_untranslated_cpp.sh [--root DIR] [--report]
#   default   fails when any literal is found
#   --report  lists every finding as path:line: "literal" and exits 0
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
mode="check"

while (( $# > 0 )); do
  case "$1" in
    --root) root="$(cd "$2" && pwd)"; shift 2 ;;
    --report) mode="report"; shift ;;
    -h|--help) sed -n '2,15p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "unknown argument: $1" >&2; exit 2 ;;
  esac
done

# Prints "path:line: "literal"" for each finding, sorted by path then line.
scan() {
  (cd "${root}" && find src/ui src/network \( -name '*.cpp' -o -name '*.hpp' \) \
      -not -path 'src/ui/cli/*' \
      -not -name 'DeveloperConsoleController.cpp' \
      -not -name 'hello_policy.hpp' -print0 2>/dev/null \
    | sort -z | xargs -0 -r perl -CSD -ne '
    BEGIN {
      $str  = qr/"(?:[^"\\]|\\.)*"/;
      $call = qr/\b(?:tr|translate|QT_TR_NOOP|QT_TRANSLATE_NOOP|QT_TR_N_NOOP|QT_TRANSLATE_N_NOOP)\s*(\((?:[^()"]++|$str|(?-1))*\))/;
      $log  = qr/\b(?:qDebug|qInfo|qWarning|qCritical|qFatal|qC(?:Debug|Info|Warning|Critical))\b/;
      $open = qr/\b(?:tr|translate|QT_TR_NOOP|QT_TRANSLATE_NOOP|QT_TR_N_NOOP|QT_TRANSLATE_N_NOOP)\s*\(/;
      $sql  = qr/^"\s*(?:SELECT|INSERT|UPDATE|DELETE|CREATE|DROP|ALTER|PRAGMA|WITH|BEGIN|COMMIT|COALESCE|FROM|WHERE|JOIN|LEFT|ORDER|GROUP|VALUES|AND|OR|ON|SET|CASE|WHEN)\b/;
    }
    if ($ARGV ne $file) { $file = $ARGV; $inlog = 0; $depth = 0; }
    close ARGV if eof;    # resets $. per file
    my $line = $_;
    $line =~ s/\x27(?:[^\x27\\]|\\.)\x27/\x27\x27/g;    # char literals such as \x27"\x27
    $line =~ s{\G(?:$str|[^"/]|/(?!/))*\K//.*}{}s unless /i18n-ignore/;
    # A log statement runs until its semicolon.
    if ($inlog || $line =~ $log) {
      $inlog = ($line =~ /;\s*$/) ? 0 : 1;
      next;
    }
    next if /i18n-ignore/;
    # Inside a translate call that started on an earlier line: skip until its parentheses close.
    if ($depth > 0) {
      (my $bare = $line) =~ s/$str//g;
      $depth += ($bare =~ tr/(//) - ($bare =~ tr/)//);
      next if $depth > 0;
      $depth = 0;
      next;
    }
    $line =~ s/$call/tr()/g;
    if ($line =~ /$open(.*)$/) {
      (my $bare = $1) =~ s/$str//g;
      $depth = 1 + ($bare =~ tr/(//) - ($bare =~ tr/)//);
      $line = substr($line, 0, $-[0]);
    }
    # zinc::Error values are internal diagnostics (Result errors), shown only inside other messages.
    $line =~ s/\bError\{.*//;
    while ($line =~ /($str)/g) {
      my $lit = $1;
      next if $lit =~ $sql;
      my $plain = substr($lit, 1, -1);
      print "$ARGV:$.: $lit\n" if $plain =~ /^[^\p{L}]*[A-Z][^ ]*[a-z]/ && $plain =~ / \S/;
    }
  ')
}

findings="$(scan)"
count="$(grep -c . <<<"${findings}" || true)"

if [[ "${mode}" == "report" ]]; then
  [[ -n "${findings}" ]] && printf '%s\n' "${findings}"
  echo "${count} untranslated C++ literal(s)" >&2
  exit 0
fi

if (( count > 0 )); then
  echo "${count} untranslated C++ literal(s). Wrap them in tr() or mark stored text with // i18n-ignore:" >&2
  printf '%s\n' "${findings}" | sed 's/^/  /' >&2
  exit 1
fi
echo "C++ i18n lint passed"
