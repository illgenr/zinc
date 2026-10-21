#!/usr/bin/env bash
# Self-test for scripts/pseudo_translate.pl (L6.1 in docs/localization-spec.md).
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
generator="${repo_root}/scripts/pseudo_translate.pl"
work="$(mktemp -d)"
trap 'rm -rf "${work}"' EXIT

failures=0
fail() {
  echo "FAIL: $*" >&2
  failures=$((failures + 1))
}

cat > "${work}/sources.ts" <<'TS'
<?xml version="1.0" encoding="utf-8"?>
<!DOCTYPE TS>
<TS version="2.1" language="ja" sourcelanguage="en">
<context>
    <name>Sample</name>
    <message>
        <source>Save</source>
        <translation>保存</translation>
    </message>
    <message>
        <source>Open &quot;%1&quot; in %L2 tabs</source>
        <extracomment>A translator comment.</extracomment>
        <translation type="unfinished"></translation>
    </message>
    <message>
        <source>&lt;b&gt;Bold&lt;/b&gt; text&#xa;Next line</source>
        <translation>x</translation>
    </message>
    <message>
        <source>MMMM yyyy</source>
        <translation>yyyy年M月</translation>
    </message>
    <message>
        <source>Ctrl+K</source>
        <translation>Ctrl+K</translation>
    </message>
    <message numerus="yes">
        <source>%Ln word(s)</source>
        <translation>
            <numerusform>%Ln 語</numerusform>
        </translation>
    </message>
</context>
</TS>
TS

cat > "${work}/plurals.ts" <<'TS'
<?xml version="1.0" encoding="utf-8"?>
<!DOCTYPE TS>
<TS version="2.1" language="en" sourcelanguage="en">
<context>
    <name>Sample</name>
    <message numerus="yes">
        <source>%Ln word(s)</source>
        <translation>
            <numerusform>%Ln word</numerusform>
            <numerusform>%Ln words</numerusform>
        </translation>
    </message>
</context>
</TS>
TS

perl "${generator}" --sources "${work}/sources.ts" --plurals "${work}/plurals.ts" \
  --language en_XA --output "${work}/out.ts" >/dev/null
out="$(cat "${work}/out.ts")"

expect() {
  grep -qF -- "$1" <<<"${out}" || fail "missing: $1"
}

expect '<TS version="2.1" language="en_XA" sourcelanguage="en">'
expect '<translation>[Šàṽé ~~]</translation>'
expect '<translation>[Öƥéñ &quot;%1&quot; îñ %L2 ţàƀš ~~~]</translation>'
expect '<extracomment>A translator comment.</extracomment>'
expect '<translation>[&lt;b&gt;Ɓöļď&lt;/b&gt; ţéẋţ'
expect 'Ñéẋţ ļîñé ~~~~~]</translation>'
expect '<translation>MMMM yyyy</translation>'
expect '<translation>Ctrl+K</translation>'
expect '<numerusform>[%Ln ŵöŕď ~~]</numerusform>'
expect '<numerusform>[%Ln ŵöŕďš ~~]</numerusform>'
grep -qF 'type="unfinished"' <<<"${out}" && fail "left an unfinished translation"
grep -qF '保存' <<<"${out}" && fail "kept a source-language translation"

if command -v lrelease >/dev/null 2>&1 || [[ -n "${LRELEASE:-}" ]]; then
  "${LRELEASE:-lrelease}" -silent "${work}/out.ts" -qm "${work}/out.qm" || fail "lrelease rejected the output"
fi

if (( failures > 0 )); then
  echo "${failures} failure(s)" >&2
  echo "${out}" >&2
  exit 1
fi
echo "pseudo_translate selftest passed"
