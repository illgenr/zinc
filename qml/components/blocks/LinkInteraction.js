.pragma library

// Shared desktop link affordances for text blocks: hit testing, raw markdown, hover help.

const hoverDelayMs = 700

function isPageLink(href) {
    return !!href && href.indexOf("zinc://page/") === 0
}

function isExternalHttpLink(href) {
    return !!href && (href.indexOf("http://") === 0 || href.indexOf("https://") === 0)
}

function containsIndex(link, index) {
    return !!link && !!link.href && link.start <= index && index < link.end
}

function modifierLabel(os) {
    return (os === "osx" || os === "macos" || os === "ios") ? "Cmd" : "Ctrl"
}

function hoverText(os) {
    //: %1 is the modifier key, "Ctrl" or "Cmd"
    return qsTranslate("LinkInteraction", "%1+click to edit").arg(modifierLabel(os))
}

// Picks the run carrying href closest to approxPos. Rendered HTML positions differ from the
// plain-text positions, so this is how a rendered hit is mapped back onto the editable runs.
function nearestLinkRun(runs, href, approxPos) {
    const distance = run => approxPos < run.start ? run.start - approxPos
                          : approxPos >= run.end ? approxPos - run.end + 1 : 0
    return (runs || [])
        .filter(run => run && run.attrs && run.attrs.href === href)
        .map(run => ({ start: run.start, end: run.end, href: href }))
        .reduce((best, run) => best === null || distance(run) < distance(best) ? run : best, null)
}

// Returns the index of the character under (x, y) in a TextEdit, or -1 when the point is in
// empty space (past a line end, below the text, etc.). positionAt() alone snaps to the nearest
// caret position, which would make whitespace next to a link behave like the link.
function charIndexAt(textItem, x, y) {
    const length = textItem ? textItem.length : 0
    if (length <= 0) return -1
    const pos = textItem.positionAt(x, y)
    const caret = textItem.positionToRectangle(pos)
    const index = Math.min(length - 1, (x < caret.x && pos > 0) ? pos - 1 : pos)
    const left = textItem.positionToRectangle(index)
    const next = textItem.positionToRectangle(index + 1)
    const right = Math.abs(next.y - left.y) < 1 ? next.x : left.x + left.height
    const inside = y >= left.y && y <= left.y + left.height && x >= left.x && x <= right
    return inside ? index : -1
}

// Locates the first raw `[label](href)` span in markdown source, or null.
function markdownLinkSpan(text, href) {
    const source = text || ""
    const needle = "](" + href + ")"
    const close = href ? source.indexOf(needle) : -1
    const open = close >= 0 ? source.lastIndexOf("[", close) : -1
    return open >= 0 ? { start: open, end: close + needle.length } : null
}

// Finds a `[label](href)` link inside an edited stretch of source text, tolerating text typed
// just before or after it. Returns { start, end, label, href } (offsets into source) or null.
function findMarkdownLink(source) {
    const text = source || ""
    const open = text.indexOf("[")
    const mid = open >= 0 ? text.indexOf("](", open) : -1
    const close = text.lastIndexOf(")")
    if (mid < 0 || close < mid + 2) return null
    const href = text.substring(mid + 2, close)
    if (href === "" || /\s/.test(href)) return null
    return { start: open, end: close + 1, label: text.substring(open + 1, mid), href: href }
}
