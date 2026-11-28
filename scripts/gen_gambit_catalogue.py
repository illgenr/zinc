#!/usr/bin/env python3
"""Regenerates src/extensions/assist/gambit_catalogue.txt from Gambit's own manual.

Usage: python3 -I scripts/gen_gambit_catalogue.py <gambit install>/doc/gambit.txt > src/extensions/assist/gambit_catalogue.txt

The manual (built with Gambit 4.9.8, see third_party/gambit/README.md) documents every Gambit
procedure and special form as " -- procedure: NAME ARGS" / " -- special form: NAME ARGS" followed
by a paragraph. One line per entry: kind TAB name TAB signature TAB first sentence of the text.
R7RS names are not in that manual; src/extensions/assist/scheme_signatures.txt has them.
"""
import re
import sys

HEAD = re.compile(r"^ -- (procedure|special form|variable|undefined): (.*)$")


def clean(text):
    return re.sub(r"\s+", " ", text.replace("‘", "").replace("’", "").replace("`", "")).strip()


def first_sentence(paragraph):
    text = clean(paragraph)
    match = re.match(r"(.{20,}?(?<!i\.e)(?<!e\.g)[.!?])(\s+(?=[A-Z\u2018(])|$)", text)
    sentence = match.group(1) if match else text
    return sentence[:240]


def main(path):
    lines = open(path, encoding="utf-8").read().split("\n")
    entries = {}
    i = 0
    while i < len(lines):
        match = HEAD.match(lines[i])
        if not match:
            i += 1
            continue
        group = []
        while i < len(lines) and HEAD.match(lines[i]):
            kind, rest = HEAD.match(lines[i]).groups()
            i += 1
            # Signature lines wrap onto indented continuation lines.
            while i < len(lines) and lines[i].startswith("         ") and lines[i].strip():
                rest += " " + lines[i].strip()
                i += 1
            group.append((kind, clean(rest)))
        while i < len(lines) and not lines[i].strip():
            i += 1
        if i < len(lines) and HEAD.match(lines[i]):
            # Heads separated by a blank line document the same paragraph.
            pending = group
            while i < len(lines) and HEAD.match(lines[i]):
                kind, rest = HEAD.match(lines[i]).groups()
                i += 1
                while i < len(lines) and lines[i].startswith("         ") and lines[i].strip():
                    rest += " " + lines[i].strip()
                    i += 1
                pending.append((kind, clean(rest)))
                while i < len(lines) and not lines[i].strip():
                    i += 1
            group = pending
        para = []
        while i < len(lines) and lines[i].strip():
            para.append(lines[i].strip())
            i += 1
        doc = first_sentence(" ".join(para))
        if doc.startswith("-- ") or re.match(r"^[0-9.]+ |^[-=]{3,}", doc):
            doc = ""  # a section heading, not a description
        for kind, rest in group:
            if kind == "undefined":
                continue
            parts = rest.split(" ", 1)
            name = parts[0]
            if not name or name.startswith(("#", "six.")) or not re.fullmatch(r"[^\s()\[\]\t]+", name):
                continue
            args = parts[1] if len(parts) > 1 else ""
            sig = "(" + name + (" " + args if args else "") + ")" if kind != "variable" else name
            entries.setdefault(name, ("syntax" if kind == "special form" else
                                      "variable" if kind == "variable" else "procedure", sig, doc))
    for name in sorted(entries):
        kind, sig, doc = entries[name]
        print("\t".join([kind, name, sig, doc]))


if __name__ == "__main__":
    main(sys.argv[1])
