import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts
import zinc

Popup {
    id: root

    property date selectedDate: new Date()
    property bool includeTime: false
    property date viewDate: new Date(selectedDate.getFullYear(), selectedDate.getMonth(), 1)
    readonly property bool debugLayout: Qt.application.arguments.indexOf("--debug-date-picker") !== -1
    // The default locale follows the UI language; reading LocaleManager.language re-evaluates on a switch.
    readonly property var uiLocale: {
        LocaleManager.language
        return Qt.locale()
    }
    //: Month and year above the date picker's calendar. A Qt date format: MMMM is the month name, M the month number, yyyy the year.
    readonly property string monthTitle: viewDate.toLocaleDateString(uiLocale, qsTr("MMMM yyyy"))
    signal accepted(date selectedDate)
    signal canceled()

    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    // Positioned against the window, not the declaring item (a Kanban card, an indented
    // editor), and never wider than the window, so the OK button stays on a phone screen.
    parent: Overlay.overlay
    width: parent ? Math.min(340, parent.width - 2 * ThemeManager.spacingMedium) : 340
    padding: ThemeManager.spacingMedium

    onSelectedDateChanged: {
        if (viewDate.getFullYear() !== selectedDate.getFullYear() || viewDate.getMonth() !== selectedDate.getMonth()) {
            viewDate = new Date(selectedDate.getFullYear(), selectedDate.getMonth(), 1)
        }
        if (debugLayout) {
            console.log("DatePickerPopup: selectedDate=", selectedDate)
        }
    }

    // The checkbox and buttons are drawn from ThemeManager: the Android style showed dark text
    // on a grey field in dark mode and a small OK button.
    component PickerButton: Basic.Button {
        id: pickerButton
        readonly property bool focusVisible: pickerButton.visualFocus || pickerButton.activeFocus
        implicitWidth: Math.max(88, implicitContentWidth + leftPadding + rightPadding)
        implicitHeight: 40
        leftPadding: ThemeManager.spacingLarge
        rightPadding: ThemeManager.spacingLarge
        font.pixelSize: ThemeManager.fontSizeNormal

        background: Rectangle {
            radius: ThemeManager.radiusSmall
            color: pickerButton.highlighted
                ? (pickerButton.pressed ? Qt.darker(ThemeManager.accentHover, 1.15) : ThemeManager.accentHover)
                : (pickerButton.pressed ? ThemeManager.surfaceActive : ThemeManager.surfaceHover)
            border.width: pickerButton.focusVisible && !pickerButton.highlighted ? 2 : 1
            border.color: pickerButton.focusVisible || pickerButton.highlighted ? ThemeManager.accent : ThemeManager.border
        }

        contentItem: Text {
            text: pickerButton.text
            font: pickerButton.font
            color: pickerButton.highlighted ? "#ffffff" : ThemeManager.text
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }
    }

    function clamp(value, minValue, maxValue) {
        return Math.max(minValue, Math.min(value, maxValue))
    }

    function keyboardTopY() {
        const kb = Qt.inputMethod.keyboardRectangle
        if (!Qt.inputMethod.visible || !kb || kb.height <= 0) {
            return parent ? parent.height : 0
        }
        return kb.y
    }

    function updatePosition() {
        if (!parent) return
        const margin = ThemeManager.spacingMedium
        const kbTop = keyboardTopY()

        const centerX = (parent.width - root.width) / 2
        const maxX = parent.width - root.width - margin
        root.x = clamp(centerX, margin, Math.max(margin, maxX))

        const desiredY = (kbTop - root.height) / 2
        const maxY = kbTop - root.height - margin
        root.y = clamp(desiredY, margin, Math.max(margin, maxY))
    }

    onOpened: {
        updatePosition()
        okButton.forceActiveFocus(Qt.TabFocusReason)
    }
    onWidthChanged: updatePosition()
    onHeightChanged: updatePosition()

    Connections {
        target: Qt.inputMethod
        function onVisibleChanged() { root.updatePosition() }
        function onKeyboardRectangleChanged() { root.updatePosition() }
    }

    background: Rectangle {
        color: ThemeManager.surface
        border.width: 1
        border.color: ThemeManager.border
        radius: ThemeManager.radiusMedium
    }

    contentItem: ColumnLayout {
        objectName: "datePickerContent"
        spacing: ThemeManager.spacingMedium

        Text {
            text: qsTr("Pick a date")
            color: ThemeManager.text
            font.pixelSize: ThemeManager.fontSizeNormal
            font.weight: Font.DemiBold
        }

        Basic.CheckBox {
            id: includeTimeCheckbox
            objectName: "datePickerIncludeTimeCheckBox"
            text: qsTr("Include time")
            checked: root.includeTime
            spacing: ThemeManager.spacingSmall
            onToggled: root.includeTime = checked

            indicator: Rectangle {
                x: includeTimeCheckbox.leftPadding
                y: (includeTimeCheckbox.height - height) / 2
                implicitWidth: 20
                implicitHeight: 20
                radius: ThemeManager.radiusSmall
                border.width: includeTimeCheckbox.visualFocus ? 2 : 1
                border.color: includeTimeCheckbox.checked || includeTimeCheckbox.visualFocus
                    ? ThemeManager.accent : ThemeManager.border
                color: includeTimeCheckbox.checked ? ThemeManager.accent : ThemeManager.surfaceHover

                Text {
                    anchors.centerIn: parent
                    text: "✓" // i18n-ignore: check mark
                    visible: includeTimeCheckbox.checked
                    color: "#ffffff"
                    font.pixelSize: ThemeManager.fontSizeSmall
                }
            }

            contentItem: Text {
                text: includeTimeCheckbox.text
                color: ThemeManager.text
                font.pixelSize: ThemeManager.fontSizeNormal
                verticalAlignment: Text.AlignVCenter
                leftPadding: includeTimeCheckbox.indicator.width + includeTimeCheckbox.spacing
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: ThemeManager.spacingSmall
            visible: root.includeTime

            Text {
                text: qsTr("Time")
                color: ThemeManager.textSecondary
            }

            TimeSpinBox {
                id: hourSpin
                objectName: "datePickerHourSpin"
                from: 0
                to: 23
                value: root.selectedDate.getHours()
            }

            Text { text: ":"; color: ThemeManager.textSecondary }

            TimeSpinBox {
                id: minuteSpin
                objectName: "datePickerMinuteSpin"
                from: 0
                to: 59
                value: root.selectedDate.getMinutes()
            }

            Item { Layout.fillWidth: true }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: ThemeManager.spacingSmall

            ToolButton {
                text: "‹"
                onClicked: {
                    const d = new Date(root.viewDate.getFullYear(), root.viewDate.getMonth(), 1)
                    d.setMonth(d.getMonth() - 1)
                    root.viewDate = d
                }
            }

            Text {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                text: root.monthTitle
                color: ThemeManager.text
                font.pixelSize: ThemeManager.fontSizeNormal
            }

            ToolButton {
                text: "›"
                onClicked: {
                    const d = new Date(root.viewDate.getFullYear(), root.viewDate.getMonth(), 1)
                    d.setMonth(d.getMonth() + 1)
                    root.viewDate = d
                }
            }
        }

        Basic.DayOfWeekRow {
            objectName: "datePickerDayOfWeekRow"
            Layout.fillWidth: true
            locale: root.uiLocale
            spacing: ThemeManager.spacingMedium
        }

        Basic.MonthGrid {
            id: monthGrid
            objectName: "datePickerMonthGrid"
            locale: root.uiLocale
            Layout.fillWidth: true
            Layout.preferredHeight: topPadding + bottomPadding + (6 * cellHeight) + (5 * spacing)
            Layout.minimumHeight: Layout.preferredHeight
            spacing: 0
            topPadding: 0
            bottomPadding: 0
            leftPadding: 0
            rightPadding: 0
            font.pixelSize: ThemeManager.fontSizeSmall

            readonly property real cellWidth: Math.max(
                36,
                Math.floor((width - leftPadding - rightPadding - 6 * spacing) / 7)
            )
            readonly property real cellHeight: 48
            onWidthChanged: if (root.debugLayout) console.log("MonthGrid size=", width, "x", height, "cell=", cellWidth, "x", cellHeight)

            month: root.viewDate.getMonth()
            year: root.viewDate.getFullYear()

            delegate: Item {
                required property var model
                visible: model.month === monthGrid.month
                implicitWidth: monthGrid.cellWidth
                implicitHeight: monthGrid.cellHeight
                width: implicitWidth
                height: implicitHeight

                readonly property int dayNumber: Number(model.day)
                readonly property bool isSelected: root.selectedDate.getFullYear() === root.viewDate.getFullYear() &&
                    root.selectedDate.getMonth() === root.viewDate.getMonth() &&
                    root.selectedDate.getDate() === dayNumber

                Rectangle {
                    anchors.fill: parent
                    anchors.margins: 4
                    radius: ThemeManager.radiusSmall
                    color: parent.isSelected
                        ? ThemeManager.accentLight
                        : (dayMouse.containsMouse ? ThemeManager.surfaceHover : "transparent")
                    border.width: parent.isSelected ? 2 : 0
                    border.color: ThemeManager.accent
                }

                Text {
                    anchors.fill: parent
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    text: dayNumber
                    color: parent.isSelected ? ThemeManager.accent : ThemeManager.text
                    font.pixelSize: ThemeManager.fontSizeSmall
                }

                MouseArea {
                    id: dayMouse
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    hoverEnabled: true
                    onPressed: {
                        root.selectedDate = new Date(
                            root.viewDate.getFullYear(),
                            root.viewDate.getMonth(),
                            dayNumber,
                            root.selectedDate.getHours(),
                            root.selectedDate.getMinutes()
                        )
                        if (root.debugLayout) {
                            console.log("DatePickerPopup: press day=", dayNumber, "delegate=", width, "x", height, "mouse=", dayMouse.width, "x", dayMouse.height)
                        }
                    }
                }

                Rectangle {
                    anchors.fill: parent
                    visible: root.debugLayout
                    color: "transparent"
                    border.width: 1
                    border.color: dayMouse.containsMouse ? "#ff00ff" : "#00ff00"
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: ThemeManager.spacingSmall

            Item { Layout.fillWidth: true }

            PickerButton {
                objectName: "datePickerCancelButton"
                text: qsTr("Cancel")
                onClicked: {
                    root.close()
                    root.canceled()
                }
            }

            PickerButton {
                id: okButton
                objectName: "datePickerOkButton"
                text: qsTr("OK")
                highlighted: activeFocus
                Keys.onReturnPressed: clicked()
                Keys.onEnterPressed: clicked()
                onClicked: {
                    const d = root.selectedDate
                    const out = new Date(
                        d.getFullYear(),
                        d.getMonth(),
                        d.getDate(),
                        root.includeTime ? hourSpin.value : 0,
                        root.includeTime ? minuteSpin.value : 0
                    )
                    root.close()
                    root.accepted(out)
                }
            }
        }
    }
}
