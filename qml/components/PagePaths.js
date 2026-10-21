.pragma library
.import "Placeholders.js" as Placeholders

function duplicatePaths(pages, notebooks) {
    const byId = Object.create(null)
    const counts = Object.create(null)
    const notebookNames = Object.create(null)
    const paths = Object.create(null)
    notebooks.forEach(n => notebookNames[n.notebookId] = n.name)
    pages.forEach(p => {
        byId[p.pageId] = p
        const title = (p.title || Placeholders.untitledPage).trim().toLowerCase()
        counts[title] = (counts[title] || 0) + 1
    })
    pages.forEach(p => {
        if (counts[(p.title || Placeholders.untitledPage).trim().toLowerCase()] < 2) return
        const parts = []
        const visited = Object.create(null)
        let ancestor = p
        while (ancestor && !visited[ancestor.pageId]) {
            visited[ancestor.pageId] = true
            parts.unshift(Placeholders.pageTitle(ancestor.title))
            ancestor = byId[ancestor.parentId]
        }
        if (notebookNames[p.notebookId] !== undefined) parts.unshift(Placeholders.notebookName(notebookNames[p.notebookId]))
        paths[p.pageId] = parts.join(" > ")
    })
    return paths
}
