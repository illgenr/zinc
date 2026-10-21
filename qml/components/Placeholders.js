.pragma library

// Stored placeholders and seed text (L2.2 in docs/localization-spec.md).
// A sentinel is an English word saved in place of a missing value ("Untitled" for an empty
// page title). Storage, Markdown and sync keep it English; it is translated only where shown.
// Seed text fills new user content once, in the UI language, and is never translated again.

const untitledPage = "Untitled"
const untitledNotebook = "Untitled Notebook"
const kanbanName = "Kanban"
const deviceSentinels = {
    "Unknown device": QT_TRANSLATE_NOOP("Placeholders", "Unknown device"),
    "Other device": QT_TRANSLATE_NOOP("Placeholders", "Other device"),
    "Paired device": QT_TRANSLATE_NOOP("Placeholders", "Paired device")
}

function text(value) {
    return value === undefined || value === null ? "" : String(value)
}

function isUntitledPage(title) {
    const t = text(title).trim()
    return t === "" || t === untitledPage
}

function pageTitle(title) {
    //: Shown for a page without a title
    return isUntitledPage(title) ? qsTranslate("Placeholders", "Untitled") : text(title)
}

// Text for a title editor: the sentinel shows as empty so the field's placeholder appears
// and an unedited title is never written back translated.
function editablePageTitle(title) {
    return text(title) === untitledPage ? "" : text(title)
}

function notebookName(name) {
    const n = text(name).trim()
    return n === "" || n === untitledNotebook ? qsTranslate("Placeholders", "Untitled Notebook") : text(name)
}

function editableNotebookName(name) {
    return text(name) === untitledNotebook ? "" : text(name)
}

// Device names saved in place of a missing one; any other name (or "") is returned as is.
function deviceName(name) {
    const n = text(name).trim()
    return deviceSentinels[n] !== undefined ? qsTranslate("Placeholders", deviceSentinels[n]) : text(name)
}

function editableKanbanName(name) {
    return text(name) === kanbanName ? "" : text(name)
}

function kanbanBoard() {
    return [
        //: Default Kanban column
        { title: qsTranslate("Placeholders", "To Do"), cards: [qsTranslate("Placeholders", "Plan project")] },
        //: Default Kanban column
        { title: qsTranslate("Placeholders", "Doing"), cards: [] },
        //: Default Kanban column
        { title: qsTranslate("Placeholders", "Done"), cards: [] }
    ]
}

function kanbanColumnTitle() {
    return qsTranslate("Placeholders", "New", "Kanban column added by the user")
}

function recurringListColumns() {
    //: Default recurring list columns: the item name and its quantity
    return [qsTranslate("Placeholders", "Item"), qsTranslate("Placeholders", "Qty")]
}

function recurringListColumnName(number) {
    //: Name of a column added to a recurring list; %1 is its number
    return qsTranslate("Placeholders", "Column %1").arg(number)
}
