.pragma library

// Settings search: collects searchable rows and sections from a settings page
// and filters them by a query. Rows and sections mark themselves with
// `searchKind` and `searchLabel`; `available: false` hides one with its contents.

function normalized(text) {
    return String(text || "").toLocaleLowerCase().trim()
}

function queryTerms(query) {
    return normalized(query).split(/\s+/).filter(term => term.length > 0)
}

// Entries for one page: the tab itself, then each available section and row
// in page order, with the title of the section that holds it.
function pageEntries(page, tabIndex, tabLabel) {
    const entries = [{ kind: "tab", label: tabLabel, tabIndex: tabIndex, tabLabel: tabLabel,
                       section: "", item: null }]
    function walk(node, section) {
        if (!node || node.available === false) return
        const kind = node.searchKind
        let childSection = section
        if ((kind === "row" || kind === "section") && normalized(node.searchLabel).length > 0) {
            entries.push({ kind: kind, label: String(node.searchLabel), tabIndex: tabIndex,
                           tabLabel: tabLabel, section: kind === "row" ? section : "", item: node })
            if (kind === "section") childSection = String(node.searchLabel)
        }
        const children = node.children || []
        for (let i = 0; i < children.length; i++) walk(children[i], childSection)
    }
    walk(page, "")
    return entries
}

// Lower is better: label starts with the query, a word in the label starts
// with it, the label contains it, then only the section or tab matches.
function rank(entry, query, terms) {
    const label = normalized(entry.label)
    const haystack = [label, normalized(entry.section), normalized(entry.tabLabel)].join(" ")
    if (!terms.every(term => haystack.indexOf(term) >= 0)) return -1
    if (label.startsWith(query)) return 0
    if (label.split(/\s+/).some(word => word.startsWith(terms[0]))) return 1
    if (terms.every(term => label.indexOf(term) >= 0)) return 2
    return 3
}

function filterEntries(entries, query) {
    const terms = queryTerms(query)
    if (terms.length === 0) return []
    const q = terms.join(" ")
    return entries
        .map((entry, order) => ({ entry: entry, order: order, rank: rank(entry, q, terms) }))
        .filter(scored => scored.rank >= 0)
        .sort((a, b) => a.rank - b.rank
              || (a.entry.kind === "tab" ? 0 : 1) - (b.entry.kind === "tab" ? 0 : 1)
              || a.order - b.order)
        .map(scored => scored.entry)
}

// "Tab › Section" shown under a result's label.
function breadcrumb(entry) {
    if (entry.kind === "tab") return ""
    return entry.section ? entry.tabLabel + " › " + entry.section : entry.tabLabel
}
