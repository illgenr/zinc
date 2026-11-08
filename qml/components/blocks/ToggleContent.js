.pragma library

// A toggle block's content is its one-line summary, optionally followed by "\n" and a
// plain-text body that shows when the toggle is expanded. Stored and synced as one string;
// MarkdownBlocks saves the body inside <details>.

function summaryOf(content) {
    const text = String(content || "")
    const newline = text.indexOf("\n")
    return newline < 0 ? text : text.slice(0, newline)
}

function bodyOf(content) {
    const text = String(content || "")
    const newline = text.indexOf("\n")
    return newline < 0 ? "" : text.slice(newline + 1)
}

function hasBody(content) {
    return bodyOf(content).trim() !== ""
}

// The summary is one line, so any newline typed or pasted into it becomes a space.
function compose(summary, body) {
    const line = String(summary || "").replace(/\r?\n/g, " ")
    const rest = String(body || "")
    return rest === "" ? line : line + "\n" + rest
}
