// Position helpers for TextEdit/TextInput controls.
.pragma library

// Clamps pos into the control's document. `length` counts document characters, while
// `text` on a rich-text control is HTML and far longer, so clamping by text.length lets
// positionToRectangle() see out-of-range positions (and log QTextCursor warnings).
function clamp(control, pos) {
    if (!control) return 0
    const length = ("length" in control) ? control.length : (control.text || "").length
    return Math.max(0, Math.min(pos === undefined ? 0 : pos, length))
}

// positionToRectangle() for positions that may be stale, e.g. a peer's cursor after an edit.
function rectangleAt(control, pos) {
    return control.positionToRectangle(clamp(control, pos))
}

// Maps position `pos` in `fromText` to the same character in `toText`, where the two hold the
// same words but may differ in whitespace (a rendered block drops list indents and turns soft
// line breaks into spaces) or in single glyphs (list markers).
function mapPosition(fromText, toText, pos) {
    const isSpace = c => /\s/.test(c)
    let i = 0
    let j = 0
    while (i < pos && j < toText.length) {
        const a = fromText[i]
        const b = toText[j]
        if (a === b || isSpace(a) === isSpace(b)) { i++; j++ }
        else if (isSpace(b)) j++
        else i++
    }
    return j
}

// Focuses `control` with its caret on the character under the point (x, y) of `rendered`,
// e.g. a tap on a block's rendered text that hands over to its editable control.
function focusAtPoint(control, rendered, x, y) {
    if (!control) return
    const pos = mapPosition(rendered.getText(0, rendered.length), control.text, rendered.positionAt(x, y))
    control.forceActiveFocus()
    control.cursorPosition = clamp(control, pos)
}
