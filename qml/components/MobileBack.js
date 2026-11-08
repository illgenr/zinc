.pragma library

// What the Android back button does on the mobile page tree (the bottom of the stack, where
// back would close the app). Stored as GeneralPreferences.mobileBackAtPageTree.
//   "ask"    - show a confirmation dialog (default)
//   "close"  - close the app
//   "ignore" - do nothing
var modes = ["ask", "close", "ignore"]

function normalizeMode(mode) {
    return modes.indexOf(mode) >= 0 ? mode : "ask"
}

// The action for a back press at the page tree. Once the user has confirmed closing in the
// dialog, the close it starts goes through.
function rootBackAction(mode, closeConfirmed) {
    return closeConfirmed ? "close" : normalizeMode(mode)
}

// The mode to store after the user answers the dialog. "Don't ask again" keeps their answer.
function modeAfterAnswer(mode, closeApp, remember) {
    if (!remember) return normalizeMode(mode)
    return closeApp ? "close" : "ignore"
}
