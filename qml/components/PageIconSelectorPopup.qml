import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import zinc

Popup {
    id: root

    property string currentIcon: "📄"
    property string selectedCategory: "General"
    property string searchText: ""
    signal iconSelected(string icon)

    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    width: Math.min(420, parent ? parent.width - ThemeManager.spacingLarge * 2 : 420)
    height: Math.min(520, parent ? parent.height - ThemeManager.spacingLarge * 2 : 520)
    padding: ThemeManager.spacingMedium

    readonly property var categories: [
        {
            name: "General",
            icons: [
                { icon: "📄", label: "document page paper file" },
                { icon: "📝", label: "note memo write edit" },
                { icon: "📌", label: "pin pinned important" },
                { icon: "⭐", label: "star favorite" },
                { icon: "✅", label: "done check task complete" },
                { icon: "🔖", label: "bookmark saved" },
                { icon: "💡", label: "idea lightbulb insight" },
                { icon: "💬", label: "comment chat conversation" },
                { icon: "❓", label: "question help" },
                { icon: "⚠️", label: "warning alert" },
                { icon: "🔒", label: "lock private secure" },
                { icon: "🔑", label: "key password access" },
                { icon: "📎", label: "attachment paperclip" },
                { icon: "🧭", label: "compass direction" },
                { icon: "🎯", label: "target goal" },
                { icon: "🧩", label: "puzzle component" }
            ]
        },
        {
            name: "Work",
            icons: [
                { icon: "💼", label: "work briefcase business" },
                { icon: "📈", label: "growth chart graph" },
                { icon: "📊", label: "analytics bar chart" },
                { icon: "📉", label: "down chart metrics" },
                { icon: "🧾", label: "receipt invoice" },
                { icon: "📋", label: "clipboard checklist" },
                { icon: "🗂️", label: "folders archive project" },
                { icon: "📁", label: "folder" },
                { icon: "🗃️", label: "file cabinet archive" },
                { icon: "📣", label: "announcement marketing" },
                { icon: "🤝", label: "meeting handshake agreement" },
                { icon: "🏢", label: "office building company" },
                { icon: "💰", label: "money finance budget" },
                { icon: "🧮", label: "calculator accounting" },
                { icon: "📦", label: "package shipping" },
                { icon: "🚀", label: "launch startup" }
            ]
        },
        {
            name: "Time",
            icons: [
                { icon: "📅", label: "calendar date schedule" },
                { icon: "🗓️", label: "calendar month" },
                { icon: "⏰", label: "alarm reminder" },
                { icon: "⏱️", label: "timer stopwatch" },
                { icon: "🕒", label: "clock time" },
                { icon: "⌛", label: "hourglass waiting" },
                { icon: "🌅", label: "morning sunrise" },
                { icon: "🌙", label: "night moon" },
                { icon: "🔁", label: "repeat recurring" },
                { icon: "🔔", label: "bell notification" },
                { icon: "📆", label: "tear calendar day" },
                { icon: "🧠", label: "mind memory reminder" }
            ]
        },
        {
            name: "Personal",
            icons: [
                { icon: "🏠", label: "home house" },
                { icon: "❤️", label: "heart love" },
                { icon: "💪", label: "fitness strength" },
                { icon: "🧘", label: "meditation calm" },
                { icon: "🍳", label: "cooking food recipe" },
                { icon: "☕", label: "coffee" },
                { icon: "🛒", label: "shopping cart groceries" },
                { icon: "🎁", label: "gift present" },
                { icon: "💊", label: "health medicine" },
                { icon: "🏃", label: "run workout" },
                { icon: "🌱", label: "plant garden growth" },
                { icon: "🧹", label: "clean chores" },
                { icon: "💤", label: "sleep rest" },
                { icon: "🧳", label: "luggage trip" },
                { icon: "✈️", label: "travel flight" },
                { icon: "🗺️", label: "map travel plan" }
            ]
        },
        {
            name: "Creative",
            icons: [
                { icon: "🎨", label: "art palette design" },
                { icon: "✏️", label: "pencil sketch draft" },
                { icon: "🖌️", label: "paint brush" },
                { icon: "📷", label: "camera photo" },
                { icon: "🎵", label: "music audio" },
                { icon: "🎬", label: "movie film video" },
                { icon: "🎮", label: "game controller" },
                { icon: "🧵", label: "thread craft sewing" },
                { icon: "🎭", label: "theater drama" },
                { icon: "📐", label: "ruler design measure" },
                { icon: "🖼️", label: "image picture" },
                { icon: "🪄", label: "magic sparkle" }
            ]
        },
        {
            name: "Tech",
            icons: [
                { icon: "💻", label: "computer laptop code" },
                { icon: "🖥️", label: "desktop monitor" },
                { icon: "📱", label: "phone mobile" },
                { icon: "⌨️", label: "keyboard" },
                { icon: "🧪", label: "experiment lab test" },
                { icon: "⚙️", label: "settings gear" },
                { icon: "🔧", label: "tool wrench fix" },
                { icon: "🐞", label: "bug defect issue" },
                { icon: "🛰️", label: "satellite network" },
                { icon: "📡", label: "signal antenna" },
                { icon: "🗄️", label: "database server" },
                { icon: "🔌", label: "plug integration" },
                { icon: "🧬", label: "science dna" },
                { icon: "🤖", label: "robot automation ai" }
            ]
        }
    ]

    function selectedCategoryData() {
        for (let i = 0; i < categories.length; i++) {
            if (categories[i].name === selectedCategory) return categories[i]
        }
        return categories[0]
    }

    function allIcons() {
        let out = []
        for (let i = 0; i < categories.length; i++) {
            out = out.concat(categories[i].icons)
        }
        return out
    }

    function visibleIcons() {
        const q = searchText.trim().toLowerCase()
        const source = q === "" ? selectedCategoryData().icons : allIcons()
        if (q === "") return source
        return source.filter(function(item) {
            return item.icon.indexOf(q) >= 0 || item.label.toLowerCase().indexOf(q) >= 0
        })
    }

    onOpened: {
        searchText = ""
        searchField.text = ""
        searchField.forceActiveFocus()
    }

    background: Rectangle {
        color: ThemeManager.surface
        radius: ThemeManager.radiusMedium
        border.width: 1
        border.color: ThemeManager.border
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: ThemeManager.spacingMedium

        ScrollView {
            Layout.fillWidth: true
            Layout.preferredHeight: 40
            contentHeight: categoryRow.height
            clip: true

            Row {
                id: categoryRow
                spacing: ThemeManager.spacingSmall

                Repeater {
                    model: root.categories

                    delegate: Button {
                        text: modelData.name
                        checkable: true
                        checked: root.selectedCategory === modelData.name && root.searchText.trim() === ""
                        onClicked: {
                            root.selectedCategory = modelData.name
                            root.searchText = ""
                            searchField.text = ""
                        }
                    }
                }
            }
        }

        TextField {
            id: searchField
            Layout.fillWidth: true
            placeholderText: "Search icons"
            text: root.searchText
            onTextChanged: root.searchText = text
        }

        ScrollView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true

            GridLayout {
                width: parent.width
                columns: Math.max(4, Math.floor(width / 48))
                rowSpacing: ThemeManager.spacingSmall
                columnSpacing: ThemeManager.spacingSmall

                Repeater {
                    model: root.visibleIcons()

                    delegate: Rectangle {
                        Layout.preferredWidth: 40
                        Layout.preferredHeight: 40
                        radius: ThemeManager.radiusSmall
                        color: iconMouse.containsMouse || modelData.icon === root.currentIcon
                            ? ThemeManager.surfaceActive
                            : ThemeManager.surfaceHover
                        border.width: modelData.icon === root.currentIcon ? 1 : 0
                        border.color: ThemeManager.accent

                        Text {
                            anchors.centerIn: parent
                            text: modelData.icon
                            font.pixelSize: 22
                        }

                        MouseArea {
                            id: iconMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                root.iconSelected(modelData.icon)
                                root.close()
                            }
                        }
                    }
                }
            }
        }
    }
}
