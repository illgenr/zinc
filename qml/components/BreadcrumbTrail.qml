import QtQuick
import zinc
import "Placeholders.js" as Placeholders

Item {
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
    implicitHeight: displayRows.length * crumbMetrics.height + Math.max(0, displayRows.length - 1) * spacing
    property real titleHeight: 0
    readonly property int maximumRows: Math.max(3, Math.ceil((titleHeight + spacing) / (crumbMetrics.height + spacing)))
    property real spacing: ThemeManager.spacingSmall
    readonly property var displayRows: buildDisplayRows(displayTokens, width)

    FontMetrics {
        id: crumbMetrics
        font.pixelSize: ThemeManager.fontSizeSmall
        font.weight: Font.Medium
    }

    function buildDisplayRows(tokens, availableWidth) {
        if (tokens.length === 0 || availableWidth <= 0) return []
        const measured = tokens.map(token => Object.assign({}, token, {
            width: Math.ceil(crumbMetrics.advanceWidth(token.text)) + 1
        }))
        function packRows(source) {
            const rows = []
            let row = []
            let rowWidth = 0
            for (const token of source) {
                const tokenWidth = Math.min(token.width, availableWidth)
                if (row.length > 0 && rowWidth + spacing + tokenWidth > availableWidth) {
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
        let first = 0
        let rows = packRows(measured)
        while (rows.length > maximumRows && first + 2 < measured.length) {
            first += 2
            rows = packRows(measured.slice(first))
        }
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
        return Placeholders.pageTitle(title)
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
        const out = []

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
            out.unshift({ pageId: "", title: Placeholders.notebookName(notebook.name), current: false })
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
                text: Placeholders.pageTitle(source[i].title),
                current: !!source[i].current
            })
        }
        return tokens
    }

    Repeater {
        model: root.displayRows

        delegate: Flow {
            y: index * (crumbMetrics.height + root.spacing)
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
                    elide: Text.ElideLeft
                    maximumLineCount: 1
                    wrapMode: Text.NoWrap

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
