import QtQuick

// Creates its popup on first use so hidden dialogs cost nothing at startup.
QtObject {
    property Component component: null
    property Item parentItem: null
    property var item: null
    readonly property bool visible: !!item && item.visible

    function ensure() {
        if (!item && component) item = component.createObject(parentItem)
        return item
    }

    function open() {
        const popup = ensure()
        if (popup) popup.open()
    }

    function close() {
        if (item) item.close()
    }
}
