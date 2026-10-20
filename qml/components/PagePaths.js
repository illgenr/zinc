.pragma library

function duplicatePaths(pages, notebooks) {
    const byId = Object.create(null)
    const counts = Object.create(null)
    const notebookNames = Object.create(null)
    const paths = Object.create(null)
    notebooks.forEach(n => notebookNames[n.notebookId] = n.name)
    pages.forEach(p => {
        byId[p.pageId] = p
        const title = (p.title || "Untitled").trim().toLowerCase()
        counts[title] = (counts[title] || 0) + 1
    })
    pages.forEach(p => {
        if (counts[(p.title || "Untitled").trim().toLowerCase()] < 2) return
        const parts = []
        const visited = Object.create(null)
        let ancestor = p
        while (ancestor && !visited[ancestor.pageId]) {
            visited[ancestor.pageId] = true
            parts.unshift(ancestor.title || qsTranslate("PagePaths", "Untitled"))
            ancestor = byId[ancestor.parentId]
        }
        if (notebookNames[p.notebookId]) parts.unshift(notebookNames[p.notebookId])
        paths[p.pageId] = parts.join(" > ")
    })
    return paths
}
