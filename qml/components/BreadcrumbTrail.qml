import QtQuick
import zinc

Flow {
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
    layoutDirection: root.normalizedAlignment() === "right" ? Qt.RightToLeft : Qt.LeftToRight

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
        return normalizedAlignment() === "right" ? tokens.slice().reverse() : tokens
    }

    Repeater {
        model: root.displayTokens

        delegate: Text {
            width: root.width > 0 ? Math.min(implicitWidth, root.width) : implicitWidth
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
