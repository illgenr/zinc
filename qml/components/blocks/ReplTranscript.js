.pragma library

// Pure helpers for Scheme REPL transcripts (SchemeReplController entries: {kind, text}).

function escapeHtml(text) {
    return String(text === undefined || text === null ? "" : text)
        .replace(/&/g, "&amp;")
        .replace(/</g, "&lt;")
        .replace(/>/g, "&gt;")
        .replace(/"/g, "&quot;")
}

// Prefix shown before an entry: "> " for input, "=> " for a value.
function prefixFor(kind) {
    if (kind === "input") return "> "
    if (kind === "value") return "=> "
    return ""
}

function colorFor(kind, colors) {
    if (kind === "error") return colors.error
    if (kind === "notice" || kind === "input") return colors.muted
    if (kind === "value") return colors.value
    return colors.text
}

// Rich text for a read-only TextEdit. Entry text is escaped, so a transcript never injects markup.
// colors: {text, muted, value, error} as CSS color strings.
function toRichText(entries, colors) {
    const list = entries || []
    const parts = []
    for (let i = 0; i < list.length; i++) {
        const e = list[i] || {}
        const kind = e.kind || "output"
        let body = escapeHtml(e.text)
        if (kind === "input") body = body.replace(/\n/g, "\n  ")
        const style = "white-space:pre-wrap; margin:0; color:" + colorFor(kind, colors)
            + (kind === "notice" ? "; font-style:italic" : "")
        parts.push("<p style=\"" + style + "\">" + escapeHtml(prefixFor(kind)) + body + "</p>")
    }
    return parts.join("")
}
