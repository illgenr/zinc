// Typing triggers (slash commands, to-do markers, @now) that accept full-width input
// (L4.2 in docs/localization-spec.md).
.pragma library

// A Japanese IME in full-width mode types ／ for /, ［ ］ for [ ], ＠ｎｏｗ for @now and the
// ideographic space U+3000 for space. normalize() maps those forms (U+FF01–U+FF5E) and U+3000 to
// ASCII, one UTF-16 unit for one, so positions in the result match the input: match triggers on
// the normalized text and cut replacements and remaining content from the original.
// ー and ・ are left alone: both are common in ordinary Japanese text.
function normalize(text) {
    const s = text || ""
    let out = ""
    for (let i = 0; i < s.length; i++) {
        const code = s.charCodeAt(i)
        if (code >= 0xFF01 && code <= 0xFF5E) out += String.fromCharCode(code - 0xFEE0)
        else if (code === 0x3000) out += " "
        else out += s[i]
    }
    return out
}

// The slash command being typed before `cursorPosition`: a / or ／ at the start of the text or after
// whitespace, up to the cursor. Returns { start, end, filter } with the filter as typed, or null.
function slashTokenAt(text, cursorPosition) {
    const s = text || ""
    const pos = Math.max(0, Math.min(cursorPosition === undefined ? s.length : cursorPosition, s.length))
    const prefix = normalize(s.substring(0, pos))
    const start = Math.max(prefix.lastIndexOf(" "), prefix.lastIndexOf("\n"), prefix.lastIndexOf("\t")) + 1
    if (start >= prefix.length || prefix[start] !== "/") return null
    return { start: start, end: pos, filter: s.substring(start + 1, pos) }
}
