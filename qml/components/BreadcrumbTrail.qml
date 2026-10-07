import QtQuick
import zinc

Column {
    id: root

    property string pageId: ""
    property string pageTitle: ""
    property var availablePages: []
    property var availableNotebooks: DataStore.getAllNotebooks()

    Connections {
        target: DataStore
        function onNotebooksChanged() { root.availableNotebooks = DataStore.getAllNotebooks() }
    }
    property string alignment: "left"
    readonly property var breadcrumbPages: buildBreadcrumbPages()
    readonly property var displayTokens: buildDisplayTokens(breadcrumbPages)

    signal pageSelected(string pageId)

    visible: breadcrumbPages.length > 0
    spacing: ThemeManager.spacingSmall
    readonly property var displayRows: buildDisplayRows(displayTokens, width)

    FontMetrics {
        id: crumbMetrics
        font.pixelSize: ThemeManager.fontSizeSmall
        font.weight: Font.Medium
    }

    function buildDisplayRows(tokens, availableWidth) {
        const rows = []
        let row = []
        let rowWidth = 0
        for (const token of tokens) {
            const tokenWidth = Math.min(Math.ceil(crumbMetrics.advanceWidth(token.text)) + 1,
                                        availableWidth > 0 ? availableWidth : Infinity)
            const nextWidth = rowWidth + (row.length > 0 ? spacing : 0) + tokenWidth
            if (row.length > 0 && availableWidth > 0 && nextWidth > availableWidth) {
                rows.push(row)
                row = []
                rowWidth = 0
            }
            rowWidth += (row.length > 0 ? spacing : 0) + tokenWidth
            row.push(Object.assign({}, token, { width: tokenWidth }))
        }
        if (row.length > 0) rows.push(row)
        return rows
    }

    function normalizedAlignment() {
        return alignment === "right" ? "right" : "left"
    }

    function pageKey(page) {
        if (!page) return ""
        return page.pageId || page.id || ""
    }

    function pageLabel(page, fallbackTitle) {
        const title = fallbackTitle || (page ? (page.title || "") : "")
        return title === "" ? "Untitled" : title
    }

    function findPage(pages, id) {
        if (!id || id === "") return null
        const source = pages || []
        for (let i = 0; i < source.length; i++) {
            const page = source[i] || {}
            if (pageKey(page) === id) return page
        }
        return null
    }

    function buildBreadcrumbPages() {
        if (!pageId || pageId === "") return []

        const pages = availablePages || []
        const current = findPage(pages, pageId) || ({ pageId: pageId, title: pageTitle, parentId: "" })
        const seen = ({})
        const out = [{
            pageId: pageId,
            title: pageLabel(current, pageTitle),
            current: true
        }]

        seen[pageId] = true
        let parentId = current.parentId || ""
        while (parentId !== "" && !seen[parentId]) {
            seen[parentId] = true
            const parentPage = findPage(pages, parentId)
            if (!parentPage) break
            out.unshift({
                pageId: pageKey(parentPage),
                title: pageLabel(parentPage, ""),
                current: false
            })
            parentId = parentPage.parentId || ""
        }

        const notebookId = current.notebookId || ""
        const notebook = (availableNotebooks || []).find(book => (book.id || book.notebookId) === notebookId)
        if (notebookId !== "" && notebook) {
            out.unshift({ pageId: "", title: notebook.name, current: false })
        }
        return out
    }

    function buildDisplayTokens(pages) {
        const source = pages || []
        const tokens = []
        for (let i = 0; i < source.length; i++) {
            if (i > 0) {
                tokens.push({ kind: "separator", text: ">" })
            }
            tokens.push({
                kind: "page",
                pageId: source[i].pageId || "",
                text: source[i].title || "Untitled",
                current: !!source[i].current
            })
        }
        return tokens
    }

    Repeater {
        model: root.displayRows

        delegate: Flow {
            width: root.width
            spacing: root.spacing
            layoutDirection: root.normalizedAlignment() === "right" ? Qt.RightToLeft : Qt.LeftToRight

            Repeater {
                model: root.normalizedAlignment() === "right" ? modelData.slice().reverse() : modelData

                delegate: Text {
                    width: modelData.width
                    text: modelData.text || ""
                    color: crumbMouse.enabled ? ThemeManager.accent : ThemeManager.textMuted
                    font.pixelSize: ThemeManager.fontSizeSmall
                    font.weight: modelData.current ? Font.Medium : Font.Normal
                    wrapMode: Text.Wrap

                    MouseArea {
                        id: crumbMouse
                        anchors.fill: parent
                        enabled: modelData.kind === "page" && !!modelData.pageId && !modelData.current
                        hoverEnabled: enabled
                        cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                        onClicked: root.pageSelected(modelData.pageId || "")
                    }
                }
            }
        }
    }
}
