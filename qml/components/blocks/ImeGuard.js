// Keys an input method owns while it is composing (L4.1 in docs/localization-spec.md).
.pragma library

// Japanese and other CJK IMEs commit a conversion with Enter and edit or navigate the
// preedit with Tab, Backspace, Delete and the arrows. When such a key reaches a block
// handler during composition, the handler must accept it and do nothing, or the editor
// splits, merges, indents or leaves the block under the IME.
const IME_KEYS = [
    Qt.Key_Return, Qt.Key_Enter,
    Qt.Key_Tab, Qt.Key_Backtab,
    Qt.Key_Backspace, Qt.Key_Delete,
    Qt.Key_Up, Qt.Key_Down, Qt.Key_Left, Qt.Key_Right,
    Qt.Key_Home, Qt.Key_End, Qt.Key_PageUp, Qt.Key_PageDown,
    Qt.Key_Escape
]

function ownsKey(composing, key) {
    return composing === true && IME_KEYS.indexOf(key) >= 0
}
