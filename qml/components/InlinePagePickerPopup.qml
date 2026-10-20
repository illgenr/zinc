import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc
import "PagePaths.js" as PagePaths

Popup {
    id: root


    function scheduleLater(callback) {
        if (typeof gammaRaySafeMode !== "undefined" && !!gammaRaySafeMode) return
        Qt.callLater(callback)
    }
    property var availablePages: []
    property string queryText: ""
    property string parentPageId: ""
    // When false the picker only selects existing entries (e.g. templates) and never offers creation.
    property bool allowCreate: true
    property string placeholderText: qsTr("Page…")

    signal pageSelected(string pageId, string pageTitle)
    signal createPageRequested(string title)

    property var matches: []
    property var duplicatePaths: ({})
    property int currentIndex: 0

    function updateMatches() {
        const pages = availablePages || []
        duplicatePaths = PagePaths.duplicatePaths(pages, DataStore.getAllNotebooks())
        const q = (queryText || "").trim().toLowerCase()
        if (q === "") {
            matches = pages.slice(0, 20)
        } else {
            matches = pages.filter(p => (p.title || "").toLowerCase().indexOf(q) >= 0).slice(0, 20)
        }
        currentIndex = 0
    }

    function openAt(x, y, initialQuery) {
        queryText = initialQuery || ""
        updateMatches()
        root.x = Math.max(0, Math.min((parent ? parent.width : 10000) - width, x))
        root.y = Math.max(0, Math.min((parent ? parent.height : 10000) - height, y))
        open()
        scheduleLater(() => query.forceActiveFocus())
    }

    function acceptCurrent() {
        const q = (queryText || "").trim()
        const exactMatch = matches.length > 0 &&
            ((matches[currentIndex] && (matches[currentIndex].title || "").trim().toLowerCase()) === q.toLowerCase())
        if (q !== "" && exactMatch && root.allowCreate) {
            createPageRequested(q)
            close()
            return
        }
        if (matches.length > 0) {
            const m = matches[currentIndex]
            if (m && m.pageId) {
                pageSelected(m.pageId, m.title || "Untitled") // stored as link text; not translated (L2.2)
                close()
                return
            }
        }
        if (q !== "" && root.allowCreate) {
            createPageRequested(q)
            close()
        }
    }

    modal: false
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    padding: ThemeManager.spacingSmall
    width: Math.min(420, parent ? parent.width : 420)
    height: Math.min(260, 60 + list.contentHeight)

    background: Rectangle {
        color: ThemeManager.surface
        border.width: 1
        border.color: ThemeManager.border
        radius: ThemeManager.radiusMedium
    }

    contentItem: ColumnLayout {
        spacing: ThemeManager.spacingSmall

        TextField {
            id: query
            Layout.fillWidth: true
            placeholderText: root.placeholderText
            text: root.queryText
            color: ThemeManager.text
            placeholderTextColor: ThemeManager.textMuted

            background: Rectangle {
                radius: ThemeManager.radiusSmall
                color: ThemeManager.surfaceHover
                border.width: 1
                border.color: ThemeManager.border
            }

            onTextChanged: {
                if (text === root.queryText) return
                root.queryText = text
                root.updateMatches()
            }

            Keys.onUpPressed: root.currentIndex = Math.max(0, root.currentIndex - 1)
            Keys.onDownPressed: root.currentIndex = Math.min(list.count - 1, root.currentIndex + 1)
            Keys.onReturnPressed: root.acceptCurrent()
            Keys.onEscapePressed: root.close()
        }

        ListView {
            id: list
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: root.matches
            currentIndex: root.currentIndex

            delegate: Rectangle {
                width: list.width
                height: Math.max(34, labels.implicitHeight + ThemeManager.spacingSmall * 2)
                radius: ThemeManager.radiusSmall
                color: ListView.isCurrentItem ? ThemeManager.surfaceHover : "transparent"

                Column {
                    id: labels
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.left: parent.left
                    anchors.leftMargin: ThemeManager.spacingSmall
                    width: parent.width - ThemeManager.spacingSmall * 2
                    spacing: ThemeManager.spacingTiny

                    Text {
                        width: parent.width
                        text: modelData.title || qsTr("Untitled")
                        color: ThemeManager.text
                        elide: Text.ElideRight
                    }
                    Text {
                        objectName: "pagePath_" + modelData.pageId
                        width: parent.width
                        text: root.duplicatePaths[modelData.pageId] || ""
                        visible: text.length > 0
                        color: ThemeManager.textSecondary
                        font.pixelSize: ThemeManager.fontSizeSmall
                        wrapMode: Text.Wrap
                    }
                }

                MouseArea {
                    anchors.fill: parent
                    hoverEnabled: true
                    onEntered: root.currentIndex = index
                    onClicked: {
                        root.pageSelected(modelData.pageId, modelData.title || "Untitled") // stored as link text; not translated (L2.2)
                        root.close()
                    }
                }
            }

            Keys.onUpPressed: root.currentIndex = Math.max(0, root.currentIndex - 1)
            Keys.onDownPressed: root.currentIndex = Math.min(count - 1, root.currentIndex + 1)
            Keys.onReturnPressed: root.acceptCurrent()
            Keys.onEscapePressed: root.close()
        }

        Button {
            Layout.fillWidth: true
            visible: root.allowCreate && (root.queryText || "").trim().length > 0
            //: %1 is the page title the user typed
            text: qsTr("Create \"%1\" as child page").arg((root.queryText || "").trim())

            background: Rectangle {
                radius: ThemeManager.radiusSmall
                color: parent.pressed ? ThemeManager.surfaceActive : ThemeManager.surfaceHover
                border.width: 1
                border.color: ThemeManager.border
            }

            contentItem: Text {
                text: parent.text
                color: ThemeManager.text
                font.pixelSize: ThemeManager.fontSizeSmall
                elide: Text.ElideRight
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }

            onClicked: {
                root.createPageRequested((root.queryText || "").trim())
                root.close()
            }
        }
    }
}
