.pragma library
.import "../Placeholders.js" as Placeholders

// Pure helpers for the recurring list block. A list is
// { title, doneCollapsed, progressLabel, hideProgress, columns, items }
// where items keep the invariant "unchecked items first, checked items after"; every helper
// returns a new list and never mutates its input.

// Stored sentinel: the default label is never saved and shows in the UI language.
const defaultProgressLabel = "to get"

function displayProgressLabel(label) {
    //: Words after the remaining-items count, e.g. "3 to get"
    return label === defaultProgressLabel ? qsTranslate("RecurringList", "to get") : label
}

function cloneItem(item, columnCount) {
    const cells = (item && Array.isArray(item.cells) ? item.cells : [])
    const padded = []
    for (let c = 0; c < columnCount; ++c) padded.push(String(cells[c] === undefined || cells[c] === null ? "" : cells[c]))
    return { done: !!(item && item.done), cells: padded }
}

function partition(items) {
    return items.filter(item => !item.done).concat(items.filter(item => item.done))
}

function normalize(parsed) {
    const source = parsed && typeof parsed === "object" ? parsed : {}
    const columns = Array.isArray(source.columns) && source.columns.length > 0
        ? source.columns.map(name => String(name === undefined || name === null ? "" : name))
        : Placeholders.recurringListColumns()
    const items = Array.isArray(source.items) ? source.items.map(item => cloneItem(item, columns.length)) : []
    return {
        title: typeof source.title === "string" ? source.title : "",
        doneCollapsed: !!source.doneCollapsed,
        progressLabel: typeof source.progressLabel === "string" ? source.progressLabel : defaultProgressLabel,
        hideProgress: !!source.hideProgress,
        columns: columns,
        items: partition(items)
    }
}

function parse(content) {
    try {
        return normalize(JSON.parse(content || ""))
    } catch (e) {
        return normalize(null)
    }
}

function serialize(list) {
    const out = {}
    if (list.title.length > 0) out.title = list.title
    if (list.doneCollapsed) out.doneCollapsed = true
    if (list.progressLabel !== defaultProgressLabel) out.progressLabel = list.progressLabel
    if (list.hideProgress) out.hideProgress = true
    out.columns = list.columns
    out.items = list.items
    return JSON.stringify(out)
}

function activeCount(list) {
    return list.items.filter(item => !item.done).length
}

function withItems(list, items) {
    return Object.assign({}, list, { items: partition(items) })
}

function withFields(list, fields) {
    return Object.assign({}, list, fields)
}

function emptyItem(list, primary) {
    return cloneItem({ done: false, cells: [primary || ""] }, list.columns.length)
}

function validIndex(list, index) {
    return index >= 0 && index < list.items.length
}

// Inserts a new unchecked item at `index`, clamped into the unchecked section.
function insertItem(list, index, primary) {
    const at = Math.max(0, Math.min(index, activeCount(list)))
    const items = list.items.slice()
    items.splice(at, 0, emptyItem(list, primary))
    return { list: withItems(list, items), index: at }
}

function removeItem(list, index) {
    if (!validIndex(list, index)) return list
    return withItems(list, list.items.filter((_, i) => i !== index))
}

function setCell(list, index, column, text) {
    if (!validIndex(list, index) || column < 0 || column >= list.columns.length) return list
    const items = list.items.map((item, i) => {
        if (i !== index) return item
        const cells = item.cells.slice()
        cells[column] = String(text)
        return { done: item.done, cells: cells }
    })
    return withFields(list, { items: items })
}

// Checking moves an item to the top of the checked section; unchecking moves it to the end of the
// unchecked section, so a shopping list re-grows in the order things are re-added.
function setDone(list, index, done) {
    if (!validIndex(list, index) || list.items[index].done === !!done) return { list: list, index: index }
    const moved = { done: !!done, cells: list.items[index].cells.slice() }
    const rest = list.items.filter((_, i) => i !== index)
    const boundary = rest.filter(item => !item.done).length
    const items = rest.slice()
    items.splice(boundary, 0, moved)
    return { list: withFields(list, { items: items }), index: boundary }
}

function normalizedName(text) {
    return String(text || "").trim().toLowerCase()
}

function findDone(list, primary) {
    const name = normalizedName(primary)
    if (name.length === 0) return -1
    return list.items.findIndex(item => item.done && normalizedName(item.cells[0]) === name)
}

// Checked items whose name starts with (or contains) the query, best matches first.
function suggestions(list, query, limit) {
    const q = normalizedName(query)
    if (q.length === 0) return []
    const matches = list.items
        .map((item, index) => ({ index: index, name: item.cells[0], key: normalizedName(item.cells[0]) }))
        .filter(entry => list.items[entry.index].done && entry.key.length > 0 && entry.key.indexOf(q) >= 0)
    const ranked = matches.filter(m => m.key.indexOf(q) === 0).concat(matches.filter(m => m.key.indexOf(q) !== 0))
    return ranked.slice(0, limit === undefined ? 5 : limit)
}

// Adding a name that is already checked off re-adds that item (keeping its quantity, etc.).
function addOrRestore(list, primary) {
    const existing = findDone(list, primary)
    if (existing >= 0) return Object.assign(setDone(list, existing, false), { restored: true })
    return Object.assign(insertItem(list, activeCount(list), String(primary || "").trim()), { restored: false })
}

function uncheckAll(list) {
    return withFields(list, { items: list.items.map(item => ({ done: false, cells: item.cells.slice() })) })
}

function clearDone(list) {
    return withFields(list, { items: list.items.filter(item => !item.done) })
}

// Moves an item within its own section (checked items cannot be dragged into the unchecked part).
function moveItem(list, from, to) {
    if (!validIndex(list, from)) return { list: list, index: from }
    const active = activeCount(list)
    const lo = list.items[from].done ? active : 0
    const hi = list.items[from].done ? list.items.length - 1 : active - 1
    const target = Math.max(lo, Math.min(to, hi))
    if (target === from) return { list: list, index: from }
    const items = list.items.slice()
    const moved = items.splice(from, 1)[0]
    items.splice(target, 0, moved)
    return { list: withFields(list, { items: items }), index: target }
}

function addColumn(list, name) {
    return withFields(list, {
        columns: list.columns.concat([String(name || "")]),
        items: list.items.map(item => ({ done: item.done, cells: item.cells.concat([""]) }))
    })
}

function renameColumn(list, column, name) {
    if (column < 0 || column >= list.columns.length) return list
    return withFields(list, { columns: list.columns.map((c, i) => i === column ? String(name) : c) })
}

// The first column is the item name and always stays.
function removeColumn(list, column) {
    if (column < 1 || column >= list.columns.length) return list
    return withFields(list, {
        columns: list.columns.filter((_, i) => i !== column),
        items: list.items.map(item => ({ done: item.done, cells: item.cells.filter((_, i) => i !== column) }))
    })
}
