import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import zinc

// Settings > Extensions: the packages in this device's extensions folder, read from their
// manifests, with a switch to turn each one off. Nothing here runs extension code.
SettingsPage {
    id: page

    property var registry: ExtensionRegistry

    function focusFirstControl() {
        if (!page.registry.available) return false
        const firstSwitch = extensionList.itemAt(0)
        if (firstSwitch && firstSwitch.toggle.enabled) {
            firstSwitch.toggle.forceActiveFocus()
            return true
        }
        openFolderButton.forceActiveFocus()
        return true
    }

    // ---- Install, trust and remove -------------------------------------------------------------
    // A message about the last attempt ("" = none), the preview the dialog shows, and what it is
    // for: "install" (a staged copy waits for a yes) or "trust" (an installed package is reviewed).
    property string installError: ""
    property var preview: ({})
    property string reviewMode: "install"
    property string reviewPackageId: ""
    property string removeFolder: ""
    property string removeName: ""
    readonly property bool canChange: page.registry.available && !page.registry.discoveryDisabled
    readonly property alias reviewDialogItem: reviewDialog
    readonly property alias removeDialogItem: removeDialog

    // Called with the folder the user picked (also by tests, instead of the file dialog).
    function beginInstall(folder) {
        installError = ""
        const result = page.registry.prepareInstall(folder)
        if (!result.ok) {
            installError = result.error
            return false
        }
        preview = result.preview
        reviewMode = "install"
        reviewPackageId = result.preview.id
        reviewDialog.open()
        return true
    }

    function beginTrust(packageId) {
        installError = ""
        const described = page.registry.describeExtension(packageId)
        if (!described || !described.id) return false
        preview = described
        reviewMode = "trust"
        reviewPackageId = packageId
        reviewDialog.open()
        return true
    }

    function confirmReview() {
        if (reviewMode === "install") {
            const result = page.registry.confirmInstall()
            if (!result.ok) installError = result.error
        } else if (!page.registry.trustExtension(reviewPackageId)) {
            installError = qsTr("This extension cannot be trusted yet: it needs an interpreter that can be found. Choose one first.")
        }
        reviewDialog.close()
    }

    function beginRemove(card) {
        removeFolder = card.folderName
        removeName = card.name
        removeDialog.open()
    }

    function trustLabel(trust) {
        if (trust === "trusted") return qsTr("Trusted")
        if (trust === "changed") return qsTr("Changed since you trusted it")
        if (trust === "unverifiable") return qsTr("Too large to verify")
        if (trust === "unresolved") return qsTr("Needs an interpreter")
        return qsTr("Not trusted yet")
    }

    function needsTrust(modelData) {
        const launches = modelData.contributes.repls.concat(modelData.contributes.languageServices || [])
        for (const item of launches) {
            const t = item.launch ? item.launch.trust : ""
            if (item.launch && item.launch.hasEntry && (t === "untrusted" || t === "changed")) return true
        }
        return false
    }

    // Language services: "REPL fences" in plain words, and the live state of a service. Bumped when
    // a service starts, stops or fails, so the bindings below read the registry again.
    property int serviceStatusTick: 0
    property QtObject _serviceStatusConnections: Connections {
        target: page.registry
        function onLanguageServiceStatusChanged() { page.serviceStatusTick++ }
    }

    // Everything wrong with one package, as plain text for a bug report or a chat.
    function issueDetails(entry) {
        const lines = [qsTr("Extension: %1").arg(entry.id || entry.folderName),
                       qsTr("Folder: %1").arg(entry.folderPath)]
        for (const issue of entry.issues || []) {
            lines.push("%1 %2: %3".arg(issue.code).arg(issue.path).arg(issue.message))
        }
        return lines.join("\n")
    }

    function copyIssueDetails(entry) {
        Clipboard.setText(page.issueDetails(entry))
    }

    function fenceLabel(fence) {
        if (fence === "zinc-repl") return qsTr("Scheme REPL")
        if (fence === "zinc-repl-gambit") return qsTr("Scheme REPL (Gambit)")
        return fence.indexOf("zinc-repl:") === 0 ? fence.substring(10) : fence
    }

    function fencesText(fences) {
        const names = []
        for (const f of fences || []) names.push(fenceLabel(f))
        return names.join(qsTr(", "))
    }

    function serviceStatus(packageId, serviceId) {
        const tick = page.serviceStatusTick  // re-evaluate when a service changes state
        return page.registry.languageServiceStatus(packageId, serviceId)
    }

    function serviceStateText(state) {
        if (state === "running") return qsTr("Running")
        if (state === "starting") return qsTr("Starting")
        if (state === "failed") return qsTr("Failed")
        return qsTr("Stopped")
    }

    function interpreterText(launch) {
        if (launch.interpreterChosen !== "") return qsTr("Interpreter: %1 (your choice)").arg(launch.interpreterChosen)
        if (launch.interpreterFound !== "") return qsTr("Interpreter: %1").arg(launch.interpreterFound)
        return qsTr("%1 was not found. Choose an interpreter below.").arg(launch.command)
    }

    function capabilityLabel(capability) {
        if (capability === "selection.read") return qsTr("Reads the selection")
        if (capability === "selection.replace") return qsTr("Replaces the selection")
        return capability
    }

    function commandSummary(command) {
        const caps = (command.capabilities || []).map(capabilityLabel)
        return caps.length > 0
            ? qsTr("%1 (%2)").arg(command.title).arg(caps.join(qsTr(", ")))
            : command.title
    }

    SettingsSection {
        title: qsTr("Extensions")

        Text {
            Layout.fillWidth: true
            text: page.registry.available
                  ? qsTr("Extensions add commands to Zinc. They are kept on this device and never sync to other devices.")
                  : qsTr("Extensions are not available in this version of Zinc.")
            color: ThemeManager.textSecondary
            font.pixelSize: ThemeManager.fontSizeNormal
            wrapMode: Text.Wrap
        }

        Text {
            objectName: "extensionsDiscoveryDisabled"
            Layout.fillWidth: true
            visible: page.registry.available && page.registry.discoveryDisabled
            text: qsTr("Extensions are turned off for this session (ZINC_DISABLE_EXTENSIONS is set).")
            color: ThemeManager.danger
            font.pixelSize: ThemeManager.fontSizeNormal
            wrapMode: Text.Wrap
        }
    }

    SettingsSection {
        title: qsTr("Extensions Folder")
        available: page.registry.available

        TextEdit {
            objectName: "extensionsFolderPath"
            Layout.fillWidth: true
            text: page.registry.directory
            readOnly: true
            selectByMouse: true
            wrapMode: TextEdit.WrapAnywhere
            color: ThemeManager.textSecondary
            selectionColor: ThemeManager.accent
            font.pixelSize: ThemeManager.fontSizeSmall
        }

        RowLayout {
            spacing: ThemeManager.spacingSmall

            SettingsButton {
                id: openFolderButton
                objectName: "extensionsOpenFolderButton"
                text: qsTr("Open Folder")
                onClicked: page.registry.openDirectory()
            }

            SettingsButton {
                objectName: "extensionsReloadButton"
                text: qsTr("Reload")
                onClicked: page.registry.reload()
            }

            SettingsButton {
                id: installButton
                objectName: "extensionsInstallButton"
                text: qsTr("Install from Folder…")
                enabled: page.canChange
                onClicked: installFolderDialog.open()
            }
        }

        TextEdit {
            objectName: "extensionsInstallError"
                readOnly: true
                selectByMouse: true
                textFormat: TextEdit.PlainText
                selectedTextColor: ThemeManager.text
                selectionColor: ThemeManager.accent
            Layout.fillWidth: true
            visible: page.installError !== ""
            text: page.installError
            color: ThemeManager.danger
            font.pixelSize: ThemeManager.fontSizeNormal
            wrapMode: TextEdit.Wrap
        }
    }

    SettingsSection {
        id: gambitSection
        objectName: "gambitSection"
        title: qsTr("Gambit Scheme")
        available: page.registry.available && page.registry.gambitAvailable

        Text {
            objectName: "gambitFullAccessNote"
            Layout.fillWidth: true
            text: qsTr("Gambit cells and extensions run with full access to your files, programs and network, as you.")
            color: ThemeManager.textSecondary
            font.pixelSize: ThemeManager.fontSizeNormal
            wrapMode: Text.Wrap
        }

        Text {
            Layout.fillWidth: true
            text: qsTr("Init file")
            color: ThemeManager.text
            font.pixelSize: ThemeManager.fontSizeNormal
            wrapMode: Text.Wrap
        }

        TextEdit {
            objectName: "gambitInitPath"
            Layout.fillWidth: true
            text: page.registry.gambitInitPath !== ""
                  ? page.registry.gambitInitPath
                  : qsTr("Disabled by ZINC_GAMBIT_NO_INIT")
            readOnly: true
            selectByMouse: true
            wrapMode: TextEdit.WrapAnywhere
            color: ThemeManager.textSecondary
            selectionColor: ThemeManager.accent
            font.pixelSize: ThemeManager.fontSizeSmall
        }

        Text {
            objectName: "gambitInitStatus"
            Layout.fillWidth: true
            visible: page.registry.gambitInitPath !== ""
            text: page.registry.gambitInitExists
                  ? qsTr("The init file exists. It runs at the start of each Gambit session on this device and never syncs.")
                  : qsTr("There is no init file yet.")
            color: ThemeManager.textMuted
            font.pixelSize: ThemeManager.fontSizeSmall
            wrapMode: Text.Wrap
        }

        RowLayout {
            spacing: ThemeManager.spacingSmall

            SettingsButton {
                objectName: "gambitOpenInitButton"
                text: qsTr("Open init file")
                enabled: page.registry.gambitInitPath !== ""
                onClicked: page.registry.openGambitInit()
            }

            SettingsButton {
                objectName: "gambitShowFolderButton"
                text: qsTr("Show folder")
                enabled: page.registry.gambitInitPath !== ""
                onClicked: page.registry.showGambitInitFolder()
            }
        }

        Text {
            objectName: "gambitGitStatus"
            Layout.fillWidth: true
            text: page.registry.gitFound
                  ? qsTr("Git was found. Importing packages from Git repositories is available.")
                  : qsTr("Git was not found on PATH. Importing packages needs Git; install it and restart Zinc.")
            color: page.registry.gitFound ? ThemeManager.textSecondary : ThemeManager.danger
            font.pixelSize: ThemeManager.fontSizeNormal
            wrapMode: Text.Wrap
        }

        RowLayout {
            spacing: ThemeManager.spacingSmall

            SettingsSwitch {
                id: gambitLimitSwitch
                objectName: "gambitLimitSwitch"
                text: qsTr("Limit evaluation time")
                checked: page.registry.gambitTimeoutMs > 0
                onToggled: page.registry.gambitTimeoutMs = checked ? 10000 : 0
            }

            SpinBox {
                id: gambitLimitSpin
                objectName: "gambitLimitSpinBox"
                enabled: gambitLimitSwitch.checked
                from: 1
                to: 60
                editable: true
                value: Math.max(1, Math.round(page.registry.gambitTimeoutMs / 1000))
                textFromValue: function(v) { return qsTr("%1 s").arg(v) }
                valueFromText: function(t) {
                    const n = parseInt(t, 10)
                    return isNaN(n) ? gambitLimitSpin.value : Math.max(1, Math.min(60, n))
                }
                onValueModified: page.registry.gambitTimeoutMs = value * 1000
            }
        }

        Text {
            Layout.fillWidth: true
            text: qsTr("Without a limit, a Gambit cell runs until it finishes or you press Stop.")
            color: ThemeManager.textMuted
            font.pixelSize: ThemeManager.fontSizeSmall
            wrapMode: Text.Wrap
        }
    }

    SettingsSection {
        id: languageServicesSection
        objectName: "languageServicesSection"
        title: qsTr("Language Services")
        available: page.registry.available

        Text {
            Layout.fillWidth: true
            text: qsTr("A language service helps you write code in a REPL cell: completions and hover text. It starts the first time you ask for help in a cell it supports, and never runs your code.")
            color: ThemeManager.textSecondary
            font.pixelSize: ThemeManager.fontSizeNormal
            wrapMode: Text.Wrap
        }

        SettingsSwitch {
            id: languageServicesSwitch
            objectName: "languageServicesSwitch"
            text: qsTr("Language services")
            enabled: page.canChange
            checked: page.registry.languageServicesEnabled
            onToggled: page.registry.languageServicesEnabled = checked
        }

        Text {
            Layout.fillWidth: true
            text: qsTr("Turning this off stops running services and keeps them from starting.")
            color: ThemeManager.textMuted
            font.pixelSize: ThemeManager.fontSizeSmall
            wrapMode: Text.Wrap
        }
    }

    SettingsSection {
        title: qsTr("Installed Extensions")
        available: page.registry.available

        Text {
            objectName: "extensionsEmptyState"
            Layout.fillWidth: true
            visible: extensionList.count === 0
            text: qsTr("No extensions installed. Use Install from Folder to add one, or copy its folder (with manifest.json) into the extensions folder.")
            color: ThemeManager.textMuted
            font.pixelSize: ThemeManager.fontSizeNormal
            wrapMode: Text.Wrap
        }

        Repeater {
            id: extensionList
            model: page.registry.extensions

            delegate: Rectangle {
                id: card
                objectName: "extensionCard"

                required property var modelData
                property alias toggle: enabledSwitch
                readonly property string folderName: modelData.folderName
                readonly property string name: modelData.name
                readonly property string searchKind: "row"
                readonly property string searchLabel: modelData.name

                Layout.fillWidth: true
                implicitHeight: cardRow.implicitHeight + ThemeManager.spacingMedium * 2
                radius: ThemeManager.radiusLarge
                color: ThemeManager.surface
                border.width: 1
                border.color: modelData.valid ? ThemeManager.borderLight : ThemeManager.danger
                opacity: modelData.valid && !modelData.enabled ? 0.75 : 1

                RowLayout {
                    id: cardRow
                    anchors.fill: parent
                    anchors.margins: ThemeManager.spacingMedium
                    spacing: ThemeManager.spacingMedium

                    Text {
                        Layout.alignment: Qt.AlignTop
                        text: "🧩" // i18n-ignore: icon glyph
                        font.pixelSize: 20
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2

                        Text {
                            objectName: "extensionName"
                            Layout.fillWidth: true
                            text: card.modelData.version !== ""
                                  ? qsTr("%1 %2").arg(card.modelData.name).arg(card.modelData.version)
                                  : card.modelData.name
                            color: ThemeManager.text
                            font.pixelSize: ThemeManager.fontSizeNormal
                            font.weight: Font.Medium
                            wrapMode: Text.Wrap
                        }

                        Text {
                            Layout.fillWidth: true
                            text: card.modelData.id !== "" ? card.modelData.id : card.modelData.folderName
                            color: ThemeManager.textMuted
                            font.pixelSize: ThemeManager.fontSizeSmall
                            wrapMode: Text.WrapAnywhere
                        }

                        Text {
                            Layout.fillWidth: true
                            visible: text !== ""
                            text: card.modelData.description
                            color: ThemeManager.textSecondary
                            font.pixelSize: ThemeManager.fontSizeSmall
                            wrapMode: Text.Wrap
                        }

                        Repeater {
                            model: card.modelData.commands
                            delegate: Text {
                                objectName: "extensionCommand"
                                required property var modelData
                                Layout.fillWidth: true
                                text: qsTr("• %1").arg(page.commandSummary(modelData))
                                color: ThemeManager.textSecondary
                                font.pixelSize: ThemeManager.fontSizeSmall
                                wrapMode: Text.Wrap
                            }
                        }

                        Repeater {
                            model: card.modelData.contributes.repls
                            delegate: ColumnLayout {
                                id: replRow
                                objectName: "extensionRepl"
                                required property var modelData
                                readonly property var launch: modelData.launch || ({})
                                Layout.fillWidth: true
                                spacing: 2

                                Text {
                                    objectName: "extensionReplTitle"
                                    Layout.fillWidth: true
                                    text: qsTr("• REPL language: %1").arg(replRow.modelData.label)
                                    color: ThemeManager.textSecondary
                                    font.pixelSize: ThemeManager.fontSizeSmall
                                    wrapMode: Text.Wrap
                                }

                                Text {
                                    objectName: "extensionReplLaunch"
                                    Layout.fillWidth: true
                                    Layout.leftMargin: ThemeManager.spacingMedium
                                    text: replRow.launch.hasEntry
                                          ? qsTr("Runs: %1").arg(replRow.launch.commandLine)
                                          : qsTr("No launch for this system.")
                                    color: ThemeManager.textMuted
                                    font.pixelSize: ThemeManager.fontSizeSmall
                                    wrapMode: Text.WrapAnywhere
                                }

                                Text {
                                    objectName: "extensionReplTrust"
                                    Layout.fillWidth: true
                                    Layout.leftMargin: ThemeManager.spacingMedium
                                    visible: replRow.launch.hasEntry === true
                                    text: page.trustLabel(replRow.launch.trust)
                                    color: replRow.launch.trust === "trusted" ? ThemeManager.textSecondary : ThemeManager.danger
                                    font.pixelSize: ThemeManager.fontSizeSmall
                                    wrapMode: Text.Wrap
                                }

                                Text {
                                    objectName: "extensionReplInterpreter"
                                    Layout.fillWidth: true
                                    Layout.leftMargin: ThemeManager.spacingMedium
                                    visible: replRow.launch.needsInterpreter === true
                                    text: page.interpreterText(replRow.launch)
                                    color: replRow.launch.interpreterFound !== "" ? ThemeManager.textMuted : ThemeManager.danger
                                    font.pixelSize: ThemeManager.fontSizeSmall
                                    wrapMode: Text.WrapAnywhere
                                }

                                RowLayout {
                                    Layout.leftMargin: ThemeManager.spacingMedium
                                    visible: replRow.launch.needsInterpreter === true
                                    spacing: ThemeManager.spacingSmall

                                    SettingsButton {
                                        objectName: "extensionChooseInterpreterButton"
                                        text: qsTr("Choose Interpreter…")
                                        enabled: page.canChange
                                        onClicked: {
                                            interpreterDialog.packageId = card.modelData.id
                                            interpreterDialog.providerId = replRow.modelData.id
                                            interpreterDialog.open()
                                        }
                                    }

                                    SettingsButton {
                                        objectName: "extensionUsePathButton"
                                        text: qsTr("Use PATH")
                                        visible: replRow.launch.interpreterChosen !== ""
                                        enabled: page.canChange
                                        onClicked: page.registry.setInterpreter(card.modelData.id, replRow.modelData.id, "")
                                    }
                                }
                            }
                        }

                        Repeater {
                            model: card.modelData.contributes.languageServices || []
                            delegate: ColumnLayout {
                                id: serviceRow
                                objectName: "extensionService"
                                required property var modelData
                                readonly property var launch: modelData.launch || ({})
                                readonly property var status: page.serviceStatus(card.modelData.id, modelData.id)
                                Layout.fillWidth: true
                                spacing: 2

                                Text {
                                    objectName: "extensionServiceTitle"
                                    Layout.fillWidth: true
                                    text: qsTr("• Language service: %1").arg(serviceRow.modelData.label)
                                    color: ThemeManager.textSecondary
                                    font.pixelSize: ThemeManager.fontSizeSmall
                                    wrapMode: Text.Wrap
                                }

                                Text {
                                    objectName: "extensionServiceFences"
                                    Layout.fillWidth: true
                                    Layout.leftMargin: ThemeManager.spacingMedium
                                    text: qsTr("Helps in: %1").arg(page.fencesText(serviceRow.modelData.fences))
                                    color: ThemeManager.textMuted
                                    font.pixelSize: ThemeManager.fontSizeSmall
                                    wrapMode: Text.Wrap
                                }

                                Text {
                                    objectName: "extensionServiceLaunch"
                                    Layout.fillWidth: true
                                    Layout.leftMargin: ThemeManager.spacingMedium
                                    text: serviceRow.launch.hasEntry
                                          ? qsTr("Runs: %1").arg(serviceRow.launch.commandLine)
                                          : qsTr("No launch for this system.")
                                    color: ThemeManager.textMuted
                                    font.pixelSize: ThemeManager.fontSizeSmall
                                    wrapMode: Text.WrapAnywhere
                                }

                                Text {
                                    objectName: "extensionServiceTrust"
                                    Layout.fillWidth: true
                                    Layout.leftMargin: ThemeManager.spacingMedium
                                    visible: serviceRow.launch.hasEntry === true
                                    text: page.trustLabel(serviceRow.launch.trust)
                                    color: serviceRow.launch.trust === "trusted" ? ThemeManager.textSecondary : ThemeManager.danger
                                    font.pixelSize: ThemeManager.fontSizeSmall
                                    wrapMode: Text.Wrap
                                }

                                Text {
                                    objectName: "extensionServiceState"
                                    Layout.fillWidth: true
                                    Layout.leftMargin: ThemeManager.spacingMedium
                                    visible: serviceRow.launch.hasEntry === true
                                    text: page.serviceStateText(serviceRow.status.state)
                                    color: serviceRow.status.state === "failed" ? ThemeManager.danger : ThemeManager.textSecondary
                                    font.pixelSize: ThemeManager.fontSizeSmall
                                    wrapMode: Text.Wrap
                                }

                                TextEdit {
                                    objectName: "extensionServiceError"
                readOnly: true
                selectByMouse: true
                textFormat: TextEdit.PlainText
                selectedTextColor: ThemeManager.text
                selectionColor: ThemeManager.accent
                                    Layout.fillWidth: true
                                    Layout.leftMargin: ThemeManager.spacingMedium
                                    visible: serviceRow.status.error !== ""
                                    text: serviceRow.status.error
                                    color: ThemeManager.danger
                                    font.pixelSize: ThemeManager.fontSizeSmall
                                    wrapMode: TextEdit.WrapAnywhere
                                }

                                TextEdit {
                                    objectName: "extensionServiceStderr"
                readOnly: true
                selectByMouse: true
                textFormat: TextEdit.PlainText
                selectedTextColor: ThemeManager.text
                selectionColor: ThemeManager.accent
                                    Layout.fillWidth: true
                                    Layout.leftMargin: ThemeManager.spacingMedium
                                    visible: serviceRow.status.state === "failed" && serviceRow.status.stderr !== ""
                                    text: serviceRow.status.stderr
                                    color: ThemeManager.textMuted
                                    font.family: "monospace"
                                    font.pixelSize: ThemeManager.fontSizeSmall
                                    wrapMode: TextEdit.WrapAnywhere
                                }

                                Text {
                                    objectName: "extensionServiceInterpreter"
                                    Layout.fillWidth: true
                                    Layout.leftMargin: ThemeManager.spacingMedium
                                    visible: serviceRow.launch.needsInterpreter === true
                                    text: page.interpreterText(serviceRow.launch)
                                    color: serviceRow.launch.interpreterFound !== "" ? ThemeManager.textMuted : ThemeManager.danger
                                    font.pixelSize: ThemeManager.fontSizeSmall
                                    wrapMode: Text.WrapAnywhere
                                }

                                RowLayout {
                                    Layout.leftMargin: ThemeManager.spacingMedium
                                    spacing: ThemeManager.spacingSmall

                                    SettingsButton {
                                        objectName: "extensionServiceChooseInterpreterButton"
                                        visible: serviceRow.launch.needsInterpreter === true
                                        text: qsTr("Choose Interpreter…")
                                        enabled: page.canChange
                                        onClicked: {
                                            interpreterDialog.packageId = card.modelData.id
                                            interpreterDialog.providerId = "service:" + serviceRow.modelData.id
                                            interpreterDialog.open()
                                        }
                                    }

                                    SettingsButton {
                                        objectName: "extensionServiceUsePathButton"
                                        visible: serviceRow.launch.needsInterpreter === true && serviceRow.launch.interpreterChosen !== ""
                                        text: qsTr("Use PATH")
                                        enabled: page.canChange
                                        onClicked: page.registry.setInterpreter(card.modelData.id, "service:" + serviceRow.modelData.id, "")
                                    }

                                    SettingsButton {
                                        objectName: "extensionServiceRetryButton"
                                        visible: serviceRow.status.state === "failed"
                                        text: qsTr("Try Again")
                                        enabled: page.canChange
                                        onClicked: page.registry.retryLanguageService(card.modelData.id, serviceRow.modelData.id)
                                    }
                                }
                            }
                        }

                        Text {
                            Layout.fillWidth: true
                            visible: card.modelData.contributes.repls.length > 0
                            text: qsTr("A REPL language runs a program on your computer, as you.")
                            color: ThemeManager.textMuted
                            font.pixelSize: ThemeManager.fontSizeSmall
                            wrapMode: Text.Wrap
                        }

                        Text {
                            Layout.fillWidth: true
                            visible: (card.modelData.contributes.languageServices || []).length > 0
                            text: qsTr("A language service runs a program on your computer, as you, while you work in the cells it supports.")
                            color: ThemeManager.textMuted
                            font.pixelSize: ThemeManager.fontSizeSmall
                            wrapMode: Text.Wrap
                        }

                        RowLayout {
                            spacing: ThemeManager.spacingSmall

                            SettingsButton {
                                objectName: "extensionTrustButton"
                                visible: card.modelData.valid && page.needsTrust(card.modelData)
                                text: qsTr("Trust and Enable…")
                                enabled: page.canChange
                                onClicked: page.beginTrust(card.modelData.id)
                            }

                            SettingsButton {
                                objectName: "extensionRemoveButton"
                                text: qsTr("Remove…")
                                enabled: page.canChange
                                onClicked: page.beginRemove(card)
                            }
                        }

                        Repeater {
                            model: card.modelData.issues
                            delegate: TextEdit {
                                objectName: "extensionIssue"
                readOnly: true
                selectByMouse: true
                textFormat: TextEdit.PlainText
                selectedTextColor: ThemeManager.text
                selectionColor: ThemeManager.accent
                                required property var modelData
                                Layout.fillWidth: true
                                text: qsTr("%1: %2").arg(modelData.path).arg(modelData.message)
                                color: ThemeManager.danger
                                font.pixelSize: ThemeManager.fontSizeSmall
                                wrapMode: TextEdit.Wrap
                            }
                        }

                        SettingsButton {
                            objectName: "extensionCopyDetailsButton"
                            visible: card.modelData.issues.length > 0
                            text: qsTr("Copy Details")
                            onClicked: page.copyIssueDetails(card.modelData)
                        }
                    }

                    SettingsSwitch {
                        id: enabledSwitch
                        objectName: "extensionEnabledSwitch"
                        Layout.alignment: Qt.AlignTop
                        enabled: card.modelData.valid && !page.registry.discoveryDisabled
                        checked: card.modelData.enabled
                        Accessible.name: qsTr("Enable %1").arg(card.modelData.name)
                        onToggled: page.registry.setExtensionEnabled(card.modelData.id, checked)
                    }
                }
            }
        }
    }

    // Not items, so they are properties of the page, as in DataSettingsPage.
    property FolderDialog _installFolderDialog: FolderDialog {
        id: installFolderDialog
        objectName: "extensionsInstallFolderDialog"
        title: qsTr("Install Extension from Folder")
        onAccepted: page.beginInstall(selectedFolder.toString())
    }

    property FileDialog _interpreterDialog: FileDialog {
        id: interpreterDialog
        objectName: "extensionsInterpreterDialog"
        property string packageId: ""
        property string providerId: ""
        title: qsTr("Choose Interpreter")
        fileMode: FileDialog.OpenFile
        onAccepted: {
            if (!page.registry.setInterpreter(packageId, providerId, selectedFile.toString())) {
                page.installError = qsTr("That file cannot be used as an interpreter. Choose an executable program.")
            } else {
                page.installError = ""
            }
        }
    }

    property ThemedDialog _reviewDialog: ThemedDialog {
        id: reviewDialog
        objectName: "extensionReviewDialog"
        parent: Overlay.overlay
        anchors.centerIn: parent
        modal: true
        title: page.reviewMode === "install" ? qsTr("Install Extension") : qsTr("Trust Extension")
        width: Math.min(520, parent ? parent.width - 2 * ThemeManager.spacingLarge : 520)
        standardButtons: Dialog.NoButton
        closePolicy: Popup.CloseOnEscape
        onClosed: if (page.registry.installPending()) page.registry.cancelInstall()

        background: Rectangle {
            color: ThemeManager.surface
            border.width: 1
            border.color: ThemeManager.border
            radius: ThemeManager.radiusLarge
        }

        contentItem: ColumnLayout {
            spacing: ThemeManager.spacingSmall

            Text {
                objectName: "reviewName"
                Layout.fillWidth: true
                text: qsTr("%1 %2").arg(page.preview.name || "").arg(page.preview.version || "")
                color: ThemeManager.text
                font.pixelSize: ThemeManager.fontSizeLarge
                font.weight: Font.Medium
                wrapMode: Text.Wrap
            }

            Text {
                objectName: "reviewId"
                Layout.fillWidth: true
                text: page.preview.id || ""
                color: ThemeManager.textMuted
                font.pixelSize: ThemeManager.fontSizeSmall
                wrapMode: Text.WrapAnywhere
            }

            Text {
                objectName: "reviewReplaces"
                Layout.fillWidth: true
                visible: page.reviewMode === "install" && page.preview.replaces === true
                text: qsTr("This replaces the installed version %1. You will be asked to trust the new files again.")
                          .arg(page.preview.replacedVersion || "")
                color: ThemeManager.textSecondary
                font.pixelSize: ThemeManager.fontSizeNormal
                wrapMode: Text.Wrap
            }

            Text {
                Layout.fillWidth: true
                visible: (page.preview.description || "") !== ""
                text: page.preview.description || ""
                color: ThemeManager.textSecondary
                font.pixelSize: ThemeManager.fontSizeNormal
                wrapMode: Text.Wrap
            }

            Text {
                Layout.fillWidth: true
                visible: (page.preview.commandCount || 0) > 0
                text: qsTr("Adds %n command(s) to the Extensions menu.", "", page.preview.commandCount || 0)
                color: ThemeManager.textSecondary
                font.pixelSize: ThemeManager.fontSizeNormal
                wrapMode: Text.Wrap
            }

            Repeater {
                model: page.preview.providers || []
                delegate: ColumnLayout {
                    id: reviewProvider
                    objectName: "reviewProvider"
                    required property var modelData
                    Layout.fillWidth: true
                    spacing: 2

                    Text {
                        Layout.fillWidth: true
                        text: qsTr("REPL language: %1").arg(reviewProvider.modelData.label)
                        color: ThemeManager.text
                        font.pixelSize: ThemeManager.fontSizeNormal
                        wrapMode: Text.Wrap
                    }

                    Text {
                        objectName: "reviewLaunch"
                        Layout.fillWidth: true
                        text: reviewProvider.modelData.hasEntry
                              ? qsTr("Runs: %1").arg(reviewProvider.modelData.commandLine)
                              : qsTr("Has no launch for this system and cannot run here.")
                        color: ThemeManager.textSecondary
                        font.pixelSize: ThemeManager.fontSizeSmall
                        wrapMode: Text.WrapAnywhere
                    }

                    Text {
                        objectName: "reviewInterpreter"
                        Layout.fillWidth: true
                        visible: reviewProvider.modelData.needsInterpreter === true
                        text: reviewProvider.modelData.interpreterFound !== ""
                              ? qsTr("Needs an interpreter. Found: %1").arg(reviewProvider.modelData.interpreterFound)
                              : qsTr("Needs an interpreter. %1 was not found; you can choose one after installing.")
                                    .arg(reviewProvider.modelData.command)
                        color: reviewProvider.modelData.interpreterFound !== "" ? ThemeManager.textSecondary : ThemeManager.danger
                        font.pixelSize: ThemeManager.fontSizeSmall
                        wrapMode: Text.WrapAnywhere
                    }
                }
            }

            Repeater {
                model: page.preview.services || []
                delegate: ColumnLayout {
                    id: reviewService
                    objectName: "reviewService"
                    required property var modelData
                    Layout.fillWidth: true
                    spacing: 2

                    Text {
                        Layout.fillWidth: true
                        text: qsTr("Language service: %1").arg(reviewService.modelData.label)
                        color: ThemeManager.text
                        font.pixelSize: ThemeManager.fontSizeNormal
                        wrapMode: Text.Wrap
                    }

                    Text {
                        objectName: "reviewServiceFences"
                        Layout.fillWidth: true
                        text: qsTr("Helps in: %1").arg(page.fencesText(reviewService.modelData.fences))
                        color: ThemeManager.textSecondary
                        font.pixelSize: ThemeManager.fontSizeSmall
                        wrapMode: Text.Wrap
                    }

                    Text {
                        objectName: "reviewServiceLaunch"
                        Layout.fillWidth: true
                        text: reviewService.modelData.hasEntry
                              ? qsTr("Runs: %1").arg(reviewService.modelData.commandLine)
                              : qsTr("Has no launch for this system and cannot run here.")
                        color: ThemeManager.textSecondary
                        font.pixelSize: ThemeManager.fontSizeSmall
                        wrapMode: Text.WrapAnywhere
                    }

                    Text {
                        objectName: "reviewServiceInterpreter"
                        Layout.fillWidth: true
                        visible: reviewService.modelData.needsInterpreter === true
                        text: reviewService.modelData.interpreterFound !== ""
                              ? qsTr("Needs an interpreter. Found: %1").arg(reviewService.modelData.interpreterFound)
                              : qsTr("Needs an interpreter. %1 was not found; you can choose one after installing.")
                                    .arg(reviewService.modelData.command)
                        color: reviewService.modelData.interpreterFound !== "" ? ThemeManager.textSecondary : ThemeManager.danger
                        font.pixelSize: ThemeManager.fontSizeSmall
                        wrapMode: Text.WrapAnywhere
                    }
                }
            }

            Text {
                objectName: "reviewWarning"
                Layout.fillWidth: true
                visible: (page.preview.providers || []).length > 0 || (page.preview.services || []).length > 0
                text: qsTr("This extension starts programs on your computer with your privileges: it can read and change your files and use the network, like any program you run yourself. Zinc does not restrict it. Only continue if you trust where it came from.")
                color: ThemeManager.danger
                font.pixelSize: ThemeManager.fontSizeNormal
                wrapMode: Text.Wrap
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: ThemeManager.spacingSmall

                Item { Layout.fillWidth: true }

                SettingsButton {
                    objectName: "reviewCancelButton"
                    text: qsTr("Cancel")
                    onClicked: reviewDialog.close()
                }

                SettingsButton {
                    objectName: "reviewConfirmButton"
                    text: page.reviewMode === "install" ? qsTr("Install and Trust") : qsTr("Trust and Enable")
                    onClicked: page.confirmReview()
                }
            }
        }
    }

    property ThemedDialog _removeDialog: ThemedDialog {
        id: removeDialog
        objectName: "extensionRemoveDialog"
        parent: Overlay.overlay
        anchors.centerIn: parent
        modal: true
        title: qsTr("Remove Extension")
        width: Math.min(440, parent ? parent.width - 2 * ThemeManager.spacingLarge : 440)
        standardButtons: Dialog.NoButton

        background: Rectangle {
            color: ThemeManager.surface
            border.width: 1
            border.color: ThemeManager.border
            radius: ThemeManager.radiusLarge
        }

        contentItem: ColumnLayout {
            spacing: ThemeManager.spacingMedium

            Text {
                Layout.fillWidth: true
                text: qsTr("Remove %1? Its folder is deleted from this device, along with the trust you gave it. Notes that use it keep their text.").arg(page.removeName)
                color: ThemeManager.text
                font.pixelSize: ThemeManager.fontSizeNormal
                wrapMode: Text.Wrap
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: ThemeManager.spacingSmall

                Item { Layout.fillWidth: true }

                SettingsButton {
                    objectName: "removeCancelButton"
                    text: qsTr("Cancel")
                    onClicked: removeDialog.close()
                }

                SettingsButton {
                    objectName: "removeConfirmButton"
                    text: qsTr("Remove")
                    textColor: ThemeManager.danger
                    onClicked: {
                        if (!page.registry.removeExtension(page.removeFolder)) {
                            page.installError = qsTr("The extension could not be removed.")
                        }
                        removeDialog.close()
                    }
                }
            }
        }
    }
}
