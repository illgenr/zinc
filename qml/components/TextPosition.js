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
