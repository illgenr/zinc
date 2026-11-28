import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import QtQuick.Window
import "settings" as SettingsPages
import zinc
import "../components/Placeholders.js" as Placeholders
import "../sync/PairingLogic.js" as PairingLogic
import "SettingsGeometry.js" as SettingsGeometry
import "SettingsSearch.js" as SettingsSearch

SettingsPages.ThemedDialog {
    id: root
    

    function scheduleLater(callback) {
        if (typeof gammaRaySafeMode !== "undefined" && !!gammaRaySafeMode) return
        Qt.callLater(callback)
    }
    signal pairDeviceRequested()
    signal pairUserRequested()
    property var changeDatabase: null
    property var resetData: null
    property var syncController: null
    property bool developerConsoleEnabled: false
    property bool focusDebugLogging: true
    property bool connectProbeDebugLogging: true
    property var connectProbePending: null

    signal developerConsoleToggleRequested(bool enabled)

    function logConnectProbe(eventName, details) {
        if (!connectProbeDebugLogging) return
        console.log("SettingsDialog connect probe:", eventName, details ? details : "")
    }

    function resolveConnectProbe(reachable, detail) {
        if (!connectProbePending) return
        logConnectProbe("resolve", {
                            reachable: reachable,
                            detail: detail,
                            pending: connectProbePending
                        })
        connectProbeTimer.stop()
        const pending = connectProbePending
        connectProbePending = null
        const label = PairingLogic.probeLabel(pending)
        connectResultDialog.standardButtons = Dialog.Ok
        connectResultDialog.title = reachable
                ? (pending.mode === "pair" ? qsTr("Device Paired") : qsTr("Device Reachable"))
                : (pending.mode === "pair" ? qsTr("Pairing Failed") : qsTr("Device Unreachable"))
        connectResultDialog.resultText = reachable
                ? (pending.mode === "pair"
                    //: %1 is a device name, %2:%3 its host and port
                    ? qsTr("%1 was paired at %2:%3.").arg(label).arg(pending.host).arg(pending.port)
                    : qsTr("%1 responded at %2:%3.").arg(label).arg(pending.host).arg(pending.port))
                : (pending.mode === "pair"
                    ? qsTr("Could not pair with %1 at %2:%3.").arg(label).arg(pending.host).arg(pending.port)
                    : qsTr("%1 did not respond at %2:%3.").arg(label).arg(pending.host).arg(pending.port))
        connectResultDialog.detailText = detail ? detail : ""
        connectResultDialog.open()
    }

    function showConnectProbeProgress() {
        const pending = connectProbePending
        const label = PairingLogic.probeLabel(pending)
        connectResultDialog.resultText = pending.mode === "pair"
                ? qsTr("Trying to pair with %1 at %2:%3…").arg(label).arg(pending.host).arg(pending.port)
                : qsTr("Trying %1 at %2:%3…").arg(label).arg(pending.host).arg(pending.port)
    }

    function openPairByAddressDialog() {
        pairByAddressDialog.hostText = ""
        pairByAddressDialog.portText = ""
        pairByAddressDialog.statusText = ""
        pairByAddressDialog.open()
    }

    function startConnectProbe(deviceId, deviceName, host, port, mode) {
        const connectMode = mode && mode !== "" ? mode : "connect"
        if (syncController && syncController.isPeerConnected && syncController.isPeerConnected(deviceId)) {
            connectProbePending = {
                deviceId: deviceId,
                deviceName: deviceName ? deviceName : "",
                host: host ? host : "",
                port: port,
                mode: connectMode
            }
            resolveConnectProbe(true, qsTr("Peer is already connected."))
            return
        }
        connectProbePending = {
            deviceId: deviceId,
            deviceName: deviceName ? deviceName : "",
            host: host ? host : "",
            port: port,
            mode: connectMode
        }
        logConnectProbe("start", connectProbePending)
        connectResultDialog.title = qsTr("Checking Device")
        showConnectProbeProgress()
        connectResultDialog.detailText = ""
        connectResultDialog.standardButtons = Dialog.NoButton
        connectResultDialog.open()
        connectProbeTimer.interval = PairingLogic.probeTimeoutMs(connectMode)
        connectProbeTimer.restart()
    }

    function isCurrentConnectProbe(deviceId, host, port) {
        if (!connectProbePending) return false
        if (!deviceId || connectProbePending.deviceId !== deviceId) {
            logConnectProbe("match-miss-device", {
                                probeDeviceId: connectProbePending.deviceId,
                                signalDeviceId: deviceId
                            })
            return false
        }
        if (host && host !== "" && connectProbePending.host && connectProbePending.host !== host) {
            logConnectProbe("match-miss-host", {
                                probeHost: connectProbePending.host,
                                signalHost: host
                            })
            return false
        }
        if (port && port > 0 && connectProbePending.port > 0 && connectProbePending.port !== port) {
            logConnectProbe("match-miss-port", {
                                probePort: connectProbePending.port,
                                signalPort: port
                            })
            return false
        }
        logConnectProbe("match-hit", {
                            deviceId: deviceId,
                            host: host,
                            port: port
                        })
        return true
    }

    function currentWindowFocusItem() {
        const win = (root.contentItem && root.contentItem.Window && root.contentItem.Window.window)
            ? root.contentItem.Window.window
            : Qt.application.activeWindow
        if (win && win.activeFocusItem) return win.activeFocusItem
        return null
    }

    function hasActiveFocusWithin(node) {
        if (!node) return false
        if (node.activeFocus === true) return true
        const descendents = []
        const children = node.children || []
        for (let i = 0; i < children.length; i++) descendents.push(children[i])
        const contentChildren = node.contentChildren || []
        for (let i = 0; i < contentChildren.length; i++) descendents.push(contentChildren[i])
        const data = node.data || []
        for (let i = 0; i < data.length; i++) descendents.push(data[i])
        for (let i = 0; i < descendents.length; i++) {
            if (hasActiveFocusWithin(descendents[i])) return true
        }
        return false
    }

    function stackPages(stack) {
        const children = stack ? (stack.children || []) : []
        const pages = []
        for (let i = 0; i < children.length; i++) {
            const child = children[i]
            // Keep only actual page items, skip layout internals.
            if (child && (typeof child.focusFirstControl === "function" || "forceActiveFocus" in child)) {
                pages.push(child)
            }
        }
        return pages
    }

    function settingsPageAt(index) {
        const pages = stackPages(settingsTabs)
        return (index >= 0 && index < pages.length) ? pages[index] : null
    }

    // Settings search: the field in the header filters the rows and sections
    // of the pages on screen (the mobile or the desktop copy).
    readonly property string searchQuery: searchField.text
    readonly property bool searching: SettingsSearch.queryTerms(searchQuery).length > 0
    property var searchResults: []

    function activePageStack() {
        return isMobile ? mobileSettingsTabs : settingsTabs
    }

    function collectSearchEntries() {
        const pages = stackPages(activePageStack())
        let entries = []
        for (let i = 0; i < pages.length && i < tabModel.length; i++) {
            entries = entries.concat(SettingsSearch.pageEntries(pages[i], i, tabModel[i].label))
        }
        return entries
    }

    function refreshSearchResults() {
        // filterEntries returns nothing for a blank query; `searching` may not be updated yet here.
        searchResults = SettingsSearch.queryTerms(searchQuery).length > 0
            ? SettingsSearch.filterEntries(collectSearchEntries(), searchQuery) : []
    }

    onSearchQueryChanged: refreshSearchResults()

    function openSearchResult(index) {
        const entry = searchResults[index]
        if (!entry) return
        const page = stackPages(activePageStack())[entry.tabIndex]
        searchField.text = ""
        settingsTabs.currentIndex = entry.tabIndex
        if (page && entry.item) scheduleLater(() => page.revealItem(entry.item))
    }

    function isDescendantOf(node, ancestor) {
        let cur = node || null
        while (cur) {
            if (cur === ancestor) return true
            cur = cur.parent || null
        }
        return false
    }

    function activeFocusInDesktopTabList() {
        const focusItem = currentWindowFocusItem()
        return isDescendantOf(focusItem, desktopTabList) || hasActiveFocusWithin(desktopTabList)
    }

    function focusFirstSettingControl() {
        const page = settingsPageAt(settingsTabs.currentIndex)
        if (!page) {
            if (focusDebugLogging) {
                console.log("SettingsDialog focus: no current page for index=", settingsTabs.currentIndex,
                            "children=", settingsTabs.children ? settingsTabs.children.length : 0)
            }
            return
        }

        if (focusDebugLogging) {
            console.log("SettingsDialog focus: current page=", page, "objectName=", page.objectName ? page.objectName : "")
        }

        if (typeof page.focusFirstControl === "function") {
            const handled = page.focusFirstControl()
            if (focusDebugLogging) {
                console.log("SettingsDialog focus: page.focusFirstControl handled=", handled,
                            "activeFocusItem=", currentWindowFocusItem())
            }
            if (handled) return
        }

        function findFocusable(node) {
            if (!node) return null
            const wantsFocus = node.visible !== false
                && node.enabled !== false
                && node.activeFocusOnTab === true
                && ("forceActiveFocus" in node)
            if (wantsFocus) return node
            const descendents = []
            const children = node.children || []
            for (let i = 0; i < children.length; i++) descendents.push(children[i])
            const contentChildren = node.contentChildren || []
            for (let i = 0; i < contentChildren.length; i++) descendents.push(contentChildren[i])
            const data = node.data || []
            for (let i = 0; i < data.length; i++) descendents.push(data[i])
            for (let i = 0; i < descendents.length; i++) {
                const found = findFocusable(descendents[i])
                if (found) return found
            }
            return null
        }

        const target = findFocusable(page)
        if (target) {
            if (focusDebugLogging) {
                console.log("SettingsDialog focus: fallback target=", target,
                            "objectName=", target.objectName ? target.objectName : "")
            }
            target.forceActiveFocus()
            if (focusDebugLogging) {
                console.log("SettingsDialog focus: fallback focused activeFocusItem=", currentWindowFocusItem())
            }
            return
        }
        if ("forceActiveFocus" in page) {
            if (focusDebugLogging) console.log("SettingsDialog focus: focusing page directly")
            page.forceActiveFocus()
            if (focusDebugLogging) {
                console.log("SettingsDialog focus: page focused activeFocusItem=", currentWindowFocusItem())
            }
            return
        }
        if (focusDebugLogging) console.log("SettingsDialog focus: no focusable target found")
    }

    Shortcut {
        sequence: "Tab"
        context: Qt.WindowShortcut
        enabled: !isMobile && root.visible && desktopTabList.activeFocus
        onActivated: {
            if (!root.activeFocusInDesktopTabList()) return
            if (root.focusDebugLogging) {
                console.log("SettingsDialog keys: transfer requested key=", Qt.Key_Tab,
                            "activeFocusItem=", root.currentWindowFocusItem())
            }
            root.focusFirstSettingControl()
        }
    }

    Shortcut {
        sequence: "Return"
        context: Qt.WindowShortcut
        enabled: !isMobile && root.visible && desktopTabList.activeFocus
        onActivated: {
            if (!root.activeFocusInDesktopTabList()) return
            if (root.focusDebugLogging) {
                console.log("SettingsDialog keys: transfer requested key=", Qt.Key_Return,
                            "activeFocusItem=", root.currentWindowFocusItem())
            }
            root.focusFirstSettingControl()
        }
    }

    Shortcut {
        sequence: "Enter"
        context: Qt.WindowShortcut
        enabled: !isMobile && root.visible && desktopTabList.activeFocus
        onActivated: {
            if (!root.activeFocusInDesktopTabList()) return
            if (root.focusDebugLogging) {
                console.log("SettingsDialog keys: transfer requested key=", Qt.Key_Enter,
                            "activeFocusItem=", root.currentWindowFocusItem())
            }
            root.focusFirstSettingControl()
        }
    }

    function openDevicesTab() {
        settingsTabs.currentIndex = tabIndexByKey("devices")
    }

    function openExtensionsTab() {
        settingsTabs.currentIndex = tabIndexByKey("extensions")
    }

    function tabIndexByKey(key) {
        for (let i = 0; i < tabModel.length; i++) {
            if (tabModel[i].key === key) return i
        }
        return 0
    }
    ListModel {
        id: pairedDevicesModel
    }

    ListModel {
        id: availableDevicesModel
    }

    function refreshPairedDevices() {
        pairedDevicesModel.clear()
        var devices = DataStore.getPairedDevices()
        for (var i = 0; i < devices.length; i++) {
            pairedDevicesModel.append(devices[i])
        }
    }

    function refreshAvailableDevices() {
        availableDevicesModel.clear()
        if (!syncController) return
        var devices = syncController.discoveredPeers
        if (!devices) return
        var pairedNames = {}
        var pairedDevices = DataStore ? DataStore.getPairedDevices() : []
        for (var j = 0; j < pairedDevices.length; j++) {
            var paired = pairedDevices[j]
            if (!paired) continue
            if (!paired.deviceId || paired.deviceId === "") continue
            if (!paired.deviceName || paired.deviceName === "") continue
            pairedNames[paired.deviceId] = paired.deviceName
        }
        for (var i = 0; i < devices.length; i++) {
            var d = devices[i]
            if (!d) continue
            availableDevicesModel.append({
                deviceId: d.deviceId,
                deviceName: d.deviceName,
                pairedDeviceName: pairedNames[d.deviceId] ? pairedNames[d.deviceId] : "",
                host: d.host,
                port: d.port,
                lastSeen: d.lastSeen
            })
        }
    }

    Timer {
        id: connectProbeTimer
        interval: 8000
        repeat: false
        running: false
        onTriggered: {
            if (!connectProbePending) return
            logConnectProbe("timeout", connectProbePending)
            resolveConnectProbe(false, qsTr("No response was received before timeout."))
        }
    }

    Connections {
        target: DataStore

        function onPairedDevicesChanged() {
            refreshPairedDevices()
            refreshAvailableDevices()
        }
    }

    Connections {
        target: syncController
        enabled: syncController !== null

        function onDiscoveredPeersChanged() {
            refreshAvailableDevices()
        }

        function onConfiguredChanged() {
            refreshAvailableDevices()
        }

        function onError(message) {
            console.log("SettingsDialog: sync error:", message)
            logConnectProbe("signal-error", message)
            if (endpointEditDialog.visible) endpointEditDialog.statusText = message
            if (PairingLogic.errorConcernsProbe(message, connectProbePending)) {
                resolveConnectProbe(false, message)
            }
        }

        // Warnings never resolve a probe: sync carries on, and Main shows them in its own dialog.
        function onWarning(message) {
            console.log("SettingsDialog: sync warning:", message)
        }

        function onPeerApprovalRequired(deviceId, deviceName, host, port) {
            console.log("SettingsDialog: peerApprovalRequired", deviceId, deviceName, host, port)
            logConnectProbe("signal-peerApprovalRequired", {
                                deviceId: deviceId, deviceName: deviceName, host: host, port: port
                            })
            if (isCurrentConnectProbe(deviceId, host, port)) {
                resolveConnectProbe(true, qsTr("The device responded and requires approval on the remote side."))
            }
        }

        function onPeerHelloReceived(deviceId, deviceName, host, port) {
            console.log("SettingsDialog: peerHelloReceived", deviceId, deviceName, host, port)
            logConnectProbe("signal-peerHelloReceived", {
                                deviceId: deviceId, deviceName: deviceName, host: host, port: port
                            })
            if (DataStore && deviceId && deviceId !== "" && host && host !== "" && port && port > 0) {
                DataStore.updatePairedDeviceEndpoint(deviceId, host, port)
            }
            if (isCurrentConnectProbe(deviceId, host, port) &&
                    (!connectProbePending || connectProbePending.mode !== "pair")) {
                resolveConnectProbe(true, qsTr("Handshake succeeded."))
            }
        }

        function onPeerIdentityMismatch(expectedDeviceId, actualDeviceId, deviceName, host, port) {
            console.log("SettingsDialog: peerIdentityMismatch expected=", expectedDeviceId,
                        "actual=", actualDeviceId, deviceName, host, port)
            logConnectProbe("signal-peerIdentityMismatch", {
                                expectedDeviceId: expectedDeviceId,
                                actualDeviceId: actualDeviceId,
                                deviceName: deviceName,
                                host: host,
                                port: port
                            })
            if (endpointEditDialog.visible) {
                endpointEditDialog.statusText = qsTr("Device was reset/reinstalled. Re-pair is required.")
            }
            if (isCurrentConnectProbe(expectedDeviceId, host, port)) {
                resolveConnectProbe(true, qsTr("Device responded, but identity mismatch means re-pairing is required."))
            }
        }

        function onPeerConnected(deviceId) {
            logConnectProbe("signal-peerConnected", { deviceId: deviceId })
            if (isCurrentConnectProbe(deviceId, "", 0)) {
                resolveConnectProbe(true,
                                    connectProbePending && connectProbePending.mode === "pair"
                                        ? qsTr("Pairing accepted and connection established.")
                                        : qsTr("Connection established."))
            }
        }

        function onBlockedByPeer(deviceId, deviceName) {
            logConnectProbe("signal-blockedByPeer", { deviceId: deviceId })
            if (!isCurrentConnectProbe(deviceId, "", 0)) return
            const label = deviceName && deviceName !== "" ? deviceName
                        : (connectProbePending.deviceName !== "" ? connectProbePending.deviceName : deviceId)
            //: %1 is the other device's name
            resolveConnectProbe(false, qsTr("%1 has blocked this device. Unblock it in Settings → Devices on %1, then try again.")
                                .arg(label))
        }

        function onPeerDisconnected(deviceId) {
            logConnectProbe("signal-peerDisconnected", { deviceId: deviceId })
            if (isCurrentConnectProbe(deviceId, "", 0)) {
                if (connectProbePending && connectProbePending.mode === "pair") {
                    return
                }
                resolveConnectProbe(false, qsTr("Connection failed or was closed before handshake completed."))
            }
        }

        function onPageSnapshotReceived(jsonPayload) {
            if (!connectProbePending) return
            logConnectProbe("signal-pageSnapshotReceived", {
                                bytes: jsonPayload ? jsonPayload.length : 0
                            })
            resolveConnectProbe(true, qsTr("Sync traffic received from a connected peer."))
        }

        function onPageSnapshotReceivedPages(pages) {
            if (!connectProbePending) return
            logConnectProbe("signal-pageSnapshotReceivedPages", {
                                count: pages ? pages.length : 0
                            })
            resolveConnectProbe(true, qsTr("Sync data was received from a connected peer."))
        }

        // A pairing started by network address learns which device it reached from the Hello.
        function onPairingHostResolved(host, port, deviceId, deviceName) {
            logConnectProbe("signal-pairingHostResolved", {
                                host: host, port: port, deviceId: deviceId, deviceName: deviceName
                            })
            if (!PairingLogic.probeAwaitsHost(connectProbePending, host, port)) return
            connectProbePending.deviceId = deviceId
            if (deviceName && deviceName !== "") connectProbePending.deviceName = deviceName
            showConnectProbeProgress()
        }

        function onPairingResponseReceived(deviceId, accepted, reason) {
            if (!connectProbePending || connectProbePending.mode !== "pair") return
            logConnectProbe("signal-pairingResponseReceived", {
                                deviceId: deviceId,
                                accepted: accepted,
                                reason: reason
                            })
            if (!isCurrentConnectProbe(deviceId, "", 0)) return
            if (accepted) {
                const pending = connectProbePending
                if (DataStore && pending && syncController) {
                    DataStore.savePairedDevice(
                        deviceId,
                        pending.deviceName && pending.deviceName !== ""
                            ? pending.deviceName : "Paired device") // stored device name; not translated
                    // A typed network name stays preferred over the addresses later Hellos report.
                    if (pending.byHost) {
                        DataStore.setPairedDevicePreferredEndpoint(deviceId, pending.host, pending.port)
                    } else {
                        DataStore.updatePairedDeviceEndpoint(deviceId, pending.host, pending.port)
                    }
                }
                resolveConnectProbe(true, qsTr("Pairing accepted."))
                return
            }
            resolveConnectProbe(false, reason && reason !== "" ? reason : "Pairing was rejected.")
        }
    }

    
    title: qsTr("Settings")
    modal: true
    standardButtons: Dialog.Close

    
    // Responsive sizing
    property bool isMobile: PlatformInfo.os === "android" || parent.width < 600
    readonly property real parentWidth: parent ? parent.width : 0
    readonly property real parentHeight: parent ? parent.height : 0

    // Desktop geometry chosen by moving/resizing; null keeps the centered default.
    readonly property real minimumDesktopWidth: 420
    readonly property real minimumDesktopHeight: 320
    property var desktopRect: null
    readonly property var effectiveDesktopRect: SettingsGeometry.fitRect(
        desktopRect || SettingsGeometry.centeredRect(
            Math.min(550, parentWidth * 0.9), Math.min(500, parentHeight * 0.85),
            parentWidth, parentHeight),
        minimumDesktopWidth, minimumDesktopHeight, parentWidth, parentHeight)

    readonly property real minimumSidebarWidth: 90
    property real sidebarWidth: 130

    width: isMobile ? parentWidth * 0.95 : effectiveDesktopRect.width
    height: isMobile ? parentHeight * 0.9 : effectiveDesktopRect.height
    x: isMobile ? (parentWidth - width) / 2 : effectiveDesktopRect.x
    y: isMobile ? (parentHeight - height) / 2 : effectiveDesktopRect.y

    function currentDesktopRect() {
        return { x: x, y: y, width: width, height: height }
    }

    function clampedSidebarWidth(value) {
        return SettingsGeometry.clamp(value, minimumSidebarWidth, Math.max(minimumSidebarWidth, width * 0.5))
    }

    // Pointer drag in parent coordinates: start(), then update() with the pointer delta.
    component DesktopDragArea: MouseArea {
        id: dragArea
        property var edges: null  // null moves; otherwise { left, right, top, bottom }
        property var startRect: null
        property point startPoint

        enabled: !root.isMobile
        hoverEnabled: edges !== null
        preventStealing: true
        cursorShape: SettingsGeometry.cursorForEdges(edges)

        onPressed: function(mouse) {
            startRect = root.currentDesktopRect()
            startPoint = mapToItem(root.parent, mouse.x, mouse.y)
        }
        onPositionChanged: function(mouse) {
            if (!pressed || !startRect) return
            const p = mapToItem(root.parent, mouse.x, mouse.y)
            const dx = p.x - startPoint.x
            const dy = p.y - startPoint.y
            root.desktopRect = edges
                ? SettingsGeometry.resizedRect(startRect, edges, dx, dy,
                                               root.minimumDesktopWidth, root.minimumDesktopHeight)
                : SettingsGeometry.movedRect(startRect, dx, dy)
        }
        onReleased: startRect = null
        onCanceled: startRect = null
    }

    // Resize grips along the dialog's edges, above the header and content.
    Item {
        parent: root.contentItem ? root.contentItem.parent : null
        anchors.fill: parent
        z: 100
        visible: !root.isMobile

        readonly property int grip: 6

        DesktopDragArea {
            objectName: "settingsResizeLeft"
            edges: ({ left: true })
            x: 0; y: parent.grip; width: parent.grip; height: parent.height - parent.grip * 2
        }
        DesktopDragArea {
            objectName: "settingsResizeRight"
            edges: ({ right: true })
            x: parent.width - parent.grip; y: parent.grip; width: parent.grip; height: parent.height - parent.grip * 2
        }
        DesktopDragArea {
            objectName: "settingsResizeTop"
            edges: ({ top: true })
            x: parent.grip; y: 0; width: parent.width - parent.grip * 2; height: parent.grip
        }
        DesktopDragArea {
            objectName: "settingsResizeBottom"
            edges: ({ bottom: true })
            x: parent.grip; y: parent.height - parent.grip; width: parent.width - parent.grip * 2; height: parent.grip
        }
        DesktopDragArea {
            objectName: "settingsResizeTopLeft"
            edges: ({ left: true, top: true })
            x: 0; y: 0; width: parent.grip * 2; height: parent.grip * 2
        }
        DesktopDragArea {
            objectName: "settingsResizeTopRight"
            edges: ({ right: true, top: true })
            x: parent.width - parent.grip * 2; y: 0; width: parent.grip * 2; height: parent.grip * 2
        }
        DesktopDragArea {
            objectName: "settingsResizeBottomLeft"
            edges: ({ left: true, bottom: true })
            x: 0; y: parent.height - parent.grip * 2; width: parent.grip * 2; height: parent.grip * 2
        }
        DesktopDragArea {
            objectName: "settingsResizeBottomRight"
            edges: ({ right: true, bottom: true })
            x: parent.width - parent.grip * 3; y: parent.height - parent.grip * 3
            width: parent.grip * 3; height: parent.grip * 3
        }
    }
    
    background: Rectangle {
        color: ThemeManager.surface
        border.width: isMobile ? 0 : 1
        border.color: (parent && parent.visualFocus) ? ThemeManager.accent : ThemeManager.border
        radius: ThemeManager.radiusLarge
    }
    
    header: Rectangle {
        height: 52
        color: "transparent"
        
        // Desktop: drag the title bar to move the dialog.
        DesktopDragArea {
            objectName: "settingsTitleDragArea"
            anchors.fill: parent
            cursorShape: pressed ? Qt.ClosedHandCursor : Qt.ArrowCursor
        }

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: ThemeManager.spacingMedium
            anchors.rightMargin: ThemeManager.spacingMedium
            
            // Back button for mobile (when not on main menu)
            ToolButton {
                visible: isMobile && (settingsTabs.currentIndex >= 0 || root.searching)
                contentItem: Text {
                    text: "←"
                    color: ThemeManager.text
                    font.pixelSize: 20
                }
                background: Rectangle {
                    color: parent.pressed ? ThemeManager.surfaceActive : "transparent"
                    radius: ThemeManager.radiusSmall
                }
                onClicked: {
                    if (root.searching) searchField.text = ""
                    else if (isMobile) settingsTabs.currentIndex = -1
                }
            }
            
            Text {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                elide: Text.ElideRight
                text: {
                    if (isMobile && settingsTabs.currentIndex >= 0) {
                        return tabModel[settingsTabs.currentIndex].label
                    }
                    return root.title
                }
                color: ThemeManager.text
                font.pixelSize: ThemeManager.fontSizeLarge
                font.weight: Font.Medium
                horizontalAlignment: Text.AlignLeft
            }

            TextField {
                id: searchField
                objectName: "settingsSearchField"
                Layout.preferredWidth: Math.min(220, Math.max(140, parent.width * 0.45))
                Layout.alignment: Qt.AlignVCenter
                placeholderText: qsTr("Search settings")
                color: ThemeManager.text
                placeholderTextColor: ThemeManager.textMuted
                font.pixelSize: ThemeManager.fontSizeNormal
                selectByMouse: true
                rightPadding: clearSearchButton.visible ? clearSearchButton.width + 4 : leftPadding
                inputMethodHints: Qt.ImhNoPredictiveText

                Keys.onEscapePressed: function(event) {
                    if (text.length === 0) { event.accepted = false; return }
                    text = ""
                    event.accepted = true
                }
                Keys.onReturnPressed: root.openSearchResult(0)
                Keys.onEnterPressed: root.openSearchResult(0)
                Keys.onDownPressed: {
                    if (searchResultsList.count > 0) {
                        searchResultsList.currentIndex = 0
                        searchResultsList.forceActiveFocus()
                    }
                }

                background: Rectangle {
                    implicitHeight: 32
                    radius: ThemeManager.radiusSmall
                    color: ThemeManager.background
                    border.width: searchField.activeFocus ? 2 : 1
                    border.color: searchField.activeFocus ? ThemeManager.accent : ThemeManager.border
                }

                ToolButton {
                    id: clearSearchButton
                    objectName: "settingsSearchClear"
                    visible: searchField.text.length > 0
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    width: 28
                    height: 28
                    focusPolicy: Qt.NoFocus
                    Accessible.name: qsTr("Clear search")
                    contentItem: Text {
                        text: "✕" // i18n-ignore: icon glyph
                        color: ThemeManager.textMuted
                        font.pixelSize: ThemeManager.fontSizeSmall
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    background: Rectangle {
                        color: clearSearchButton.pressed ? ThemeManager.surfaceActive : "transparent"
                        radius: ThemeManager.radiusSmall
                    }
                    onClicked: searchField.text = ""
                }
            }
        }
        
        Rectangle {
            anchors.bottom: parent.bottom
            width: parent.width
            height: 1
            color: ThemeManager.border
        }
    }
    
    // Tab model
    property var tabModel: [
        { key: "general", label: qsTr("General"), icon: "⚙️" },
        { key: "pageTree", label: qsTr("Page Tree"), icon: "🌲" },
        { key: "user", label: qsTr("User"), icon: "👤" },
        { key: "editor", label: qsTr("Editor"), icon: "✍️" },
        { key: "shortcuts", label: qsTr("Shortcuts"), icon: "⌨️" },
        { key: "llm", label: qsTr("LLM"), icon: "AI" },
        { key: "sync", label: qsTr("Sync"), icon: "🔄" },
        { key: "devices", label: qsTr("Devices"), icon: "📱" },
        //{ key: "security", label: qsTr("Security"), icon: "🔒" },
        { key: "data", label: qsTr("Data"), icon: "💾" },
        { key: "developer", label: qsTr("Developer"), icon: "🛠️" },
        { key: "about", label: qsTr("About"), icon: "ℹ️" }
    ].concat(ExtensionRegistry.available
             // Last, so builds without extensions (mobile) drop the tab without shifting the
             // others; both page stacks end with ExtensionsSettingsPage, unused there.
             ? [{ key: "extensions", label: qsTr("Extensions"), icon: "🧩" }]
             : [])
    
    contentItem: Item {
        // Desktop layout: sidebar + content
        RowLayout {
            anchors.fill: parent
            spacing: 0
            visible: !isMobile
            
            // Sidebar
            Rectangle {
                Layout.preferredWidth: root.clampedSidebarWidth(root.sidebarWidth)
                Layout.fillHeight: true
                color: ThemeManager.background
                
                Flickable {
                    id: desktopTabFlick
                    objectName: "settingsTabFlickable"
                    anchors.fill: parent
                    anchors.margins: ThemeManager.spacingSmall
                    clip: true
                    contentWidth: width
                    contentHeight: desktopTabList.height
                    boundsBehavior: Flickable.StopAtBounds
                    flickableDirection: Flickable.VerticalFlick

                    ScrollBar.vertical: ScrollBar {
                        policy: desktopTabFlick.contentHeight > desktopTabFlick.height
                                ? ScrollBar.AsNeeded : ScrollBar.AlwaysOff
                    }

                    // Keep the selected tab (keyboard or click) inside the viewport.
                    function ensureTabVisible(i) {
                        const item = tabRepeater.itemAt(i)
                        if (!item) return
                        if (item.y < contentY)
                            contentY = item.y
                        else if (item.y + item.height > contentY + height)
                            contentY = item.y + item.height - height
                    }
                    Connections {
                        target: settingsTabs
                        function onCurrentIndexChanged() {
                            desktopTabFlick.ensureTabVisible(settingsTabs.currentIndex)
                        }
                    }

                ColumnLayout {
                    id: desktopTabList
                    width: desktopTabFlick.width
                    height: Math.max(implicitHeight, desktopTabFlick.height)
                    spacing: 2
                    focus: !isMobile && root.visible
                    activeFocusOnTab: !isMobile

                    Keys.onPressed: function(event) {
                        if (root.focusDebugLogging) {
                            console.log("SettingsDialog tablist keys: key=", event.key,
                                        "currentIndex=", settingsTabs.currentIndex,
                                        "activeFocusItem=", root.currentWindowFocusItem())
                        }
                        if (event.key === Qt.Key_Down) {
                            event.accepted = true
                            settingsTabs.currentIndex = Math.min(tabModel.length - 1, settingsTabs.currentIndex + 1)
                            return
                        }
                        if (event.key === Qt.Key_Up) {
                            event.accepted = true
                            settingsTabs.currentIndex = Math.max(0, settingsTabs.currentIndex - 1)
                            return
                        }
                        if (event.key === Qt.Key_Tab
                                || event.key === Qt.Key_Return
                                || event.key === Qt.Key_Enter
                                || event.key === Qt.Key_Right) {
                            event.accepted = true
                            root.focusFirstSettingControl()
                            return
                        }
                    }
                    
                    Repeater {
                        id: tabRepeater
                        model: tabModel
                        
                        delegate: Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: Math.max(32, tabRow.implicitHeight + ThemeManager.spacingSmall * 2)
                            radius: ThemeManager.radiusSmall
                            color: settingsTabs.currentIndex === index ? ThemeManager.surfaceHover : (tabMouse.containsMouse ? ThemeManager.surfaceHover : "transparent")
                            
                            RowLayout {
                                id: tabRow
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                anchors.margins: ThemeManager.spacingSmall
                                spacing: ThemeManager.spacingSmall
                                
                                Text {
                                    objectName: "settingsTabIcon"
                                    text: modelData.icon
                                    color: ThemeManager.text
                                    font.pixelSize: 12
                                }
                                
                                Text {
                                    objectName: "settingsTabLabel"
                                    Layout.fillWidth: true
                                    text: modelData.label
                                    color: ThemeManager.text
                                    font.pixelSize: ThemeManager.fontSizeSmall
                                    wrapMode: Text.Wrap
                                }
                            }
                            
                            MouseArea {
                                id: tabMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: {
                                    settingsTabs.currentIndex = index
                                    desktopTabList.forceActiveFocus()
                                }
                            }
                        }
                    }
                    
                    Item { Layout.fillHeight: true }
                }
                }
            }
            
            // Sidebar divider; drag to resize the tab list.
            Rectangle {
                Layout.preferredWidth: 1
                Layout.fillHeight: true
                color: sidebarSplitter.containsMouse || sidebarSplitter.pressed
                       ? ThemeManager.accent : ThemeManager.border
                z: 1

                MouseArea {
                    id: sidebarSplitter
                    objectName: "settingsSidebarSplitter"
                    property real startWidth: 0
                    property real startX: 0

                    anchors.horizontalCenter: parent.horizontalCenter
                    width: 9
                    height: parent.height
                    hoverEnabled: true
                    preventStealing: true
                    cursorShape: Qt.SplitHCursor
                    onPressed: function(mouse) {
                        startWidth = root.clampedSidebarWidth(root.sidebarWidth)
                        startX = mapToItem(root.parent, mouse.x, mouse.y).x
                    }
                    onPositionChanged: function(mouse) {
                        if (!pressed) return
                        root.sidebarWidth = root.clampedSidebarWidth(
                            startWidth + mapToItem(root.parent, mouse.x, mouse.y).x - startX)
                    }
                }
            }
            
            // Content area
            StackLayout {
                id: settingsTabs
                objectName: "settingsPageStack"
                Layout.fillWidth: true
                Layout.fillHeight: true
                currentIndex: 0

                SettingsPages.GeneralSettingsPage {}
                SettingsPages.PageTreeSettingsPage {}
                SettingsPages.UserSettingsPage {
                    onPairUser: {
                        root.pairUserRequested()
                        root.close()
                    }
                }
                SettingsPages.EditorSettingsPage {}
                SettingsPages.KeyboardShortcutsSettingsPage {}
                SettingsPages.LlmSettingsPage {}
                SettingsPages.SyncSettingsPage { syncController: root.syncController }
                SettingsPages.DevicesSettingsPage {
                    pairedDevicesModel: pairedDevicesModel
                    availableDevicesModel: availableDevicesModel
                    syncController: root.syncController
                    refreshPairedDevices: root.refreshPairedDevices
                    refreshAvailableDevices: root.refreshAvailableDevices
                    connectToPeer: function(deviceId, deviceName, host, port) {
                        if (!root.syncController) return
                        const paired = (function() {
                            for (let i = 0; i < pairedDevicesModel.count; i++) {
                                const d = pairedDevicesModel.get(i)
                                if (d && d.deviceId === deviceId) return true
                            }
                            return false
                        })()
                        root.startConnectProbe(deviceId, deviceName, host, port, paired ? "connect" : "pair")
                        if (paired) {
                            root.syncController.connectToPeer(deviceId, host, port)
                            return
                        }
                        root.syncController.requestDevicePairing(deviceId, host, port)
                    }
                    openEndpointEditor: function(deviceId, deviceName, host, portText) {
                        endpointEditDialog.deviceId = deviceId
                        endpointEditDialog.deviceName = deviceName
                        endpointEditDialog.hostText = host
                        endpointEditDialog.portText = portText
                        endpointEditDialog.open()
                    }
                    openRenameDeviceDialog: function(deviceId, deviceName) {
                        deviceNameEditDialog.deviceId = deviceId
                        deviceNameEditDialog.currentName = deviceName
                        deviceNameEditDialog.nameText = deviceName
                        deviceNameEditDialog.statusText = ""
                        deviceNameEditDialog.open()
                    }
                    openPairByAddressDialog: root.openPairByAddressDialog
                    onPairDevice: { root.pairDeviceRequested(); root.close() }
                }
                SettingsPages.DataSettingsPage {
                    changeDatabase: root.changeDatabase
                    isMobile: root.isMobile
                    onResetAllDataRequested: resetConfirmDialog.open()
                }
                SettingsPages.DeveloperSettingsPage {
                    developerConsoleEnabled: root.developerConsoleEnabled
                    onDeveloperConsoleToggleRequested: function(enabled) {
                        root.developerConsoleToggleRequested(enabled)
                    }
                }
                SettingsPages.AboutSettingsPage {}
                SettingsPages.ExtensionsSettingsPage {}
            }
        }
        
        // Mobile layout: list or content
        Item {
            anchors.fill: parent
            visible: isMobile
            
            // Menu list
            ListView {
                id: settingsMenuList
                anchors.fill: parent
                visible: settingsTabs.currentIndex < 0
                model: tabModel
                clip: true
                activeFocusOnTab: true
                
                delegate: Rectangle {
                    width: ListView.view.width
                    height: 56
                    color: mobileTabMouse.pressed ? ThemeManager.surfaceHover : "transparent"
                    
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: ThemeManager.spacingLarge
                        anchors.rightMargin: ThemeManager.spacingLarge
                        spacing: ThemeManager.spacingMedium
                        
                        Text {
                            objectName: "settingsTabIcon"
                            text: modelData.icon
                            color: ThemeManager.text
                            font.pixelSize: 20
                        }
                        
                        Text {
                            Layout.fillWidth: true
                            text: modelData.label
                            color: ThemeManager.text
                            font.pixelSize: ThemeManager.fontSizeNormal
                        }
                        
                        Text {
                            text: "→"
                            color: ThemeManager.textMuted
                            font.pixelSize: 16
                        }
                    }
                    
                    Rectangle {
                        anchors.bottom: parent.bottom
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.leftMargin: 56
                        height: 1
                        color: ThemeManager.borderLight
                    }
                    
                    MouseArea {
                        id: mobileTabMouse
                        anchors.fill: parent
                        onClicked: settingsTabs.currentIndex = index
                    }
                }
            }
            
            // Content area for mobile
            StackLayout {
                id: mobileSettingsTabs
                anchors.fill: parent
                visible: settingsTabs.currentIndex >= 0
                currentIndex: Math.max(0, settingsTabs.currentIndex)

                SettingsPages.GeneralSettingsPage {}
                SettingsPages.PageTreeSettingsPage {}
                SettingsPages.UserSettingsPage {
                    onPairUser: {
                        root.pairUserRequested()
                        root.close()
                    }
                }
                SettingsPages.EditorSettingsPage {}
                SettingsPages.KeyboardShortcutsSettingsPage {}
                SettingsPages.LlmSettingsPage {}
                SettingsPages.SyncSettingsPage { syncController: root.syncController }
                SettingsPages.DevicesSettingsPage {
                    pairedDevicesModel: pairedDevicesModel
                    availableDevicesModel: availableDevicesModel
                    syncController: root.syncController
                    refreshPairedDevices: root.refreshPairedDevices
                    refreshAvailableDevices: root.refreshAvailableDevices
                    connectToPeer: function(deviceId, deviceName, host, port) {
                        if (!root.syncController) return
                        const paired = (function() {
                            for (let i = 0; i < pairedDevicesModel.count; i++) {
                                const d = pairedDevicesModel.get(i)
                                if (d && d.deviceId === deviceId) return true
                            }
                            return false
                        })()
                        root.startConnectProbe(deviceId, deviceName, host, port, paired ? "connect" : "pair")
                        if (paired) {
                            root.syncController.connectToPeer(deviceId, host, port)
                            return
                        }
                        root.syncController.requestDevicePairing(deviceId, host, port)
                    }
                    openEndpointEditor: function(deviceId, deviceName, host, portText) {
                        endpointEditDialog.deviceId = deviceId
                        endpointEditDialog.deviceName = deviceName
                        endpointEditDialog.hostText = host
                        endpointEditDialog.portText = portText
                        endpointEditDialog.open()
                    }
                    openRenameDeviceDialog: function(deviceId, deviceName) {
                        deviceNameEditDialog.deviceId = deviceId
                        deviceNameEditDialog.currentName = deviceName
                        deviceNameEditDialog.nameText = deviceName
                        deviceNameEditDialog.statusText = ""
                        deviceNameEditDialog.open()
                    }
                    openPairByAddressDialog: root.openPairByAddressDialog
                    onPairDevice: { root.pairDeviceRequested(); root.close() }
                }
                SettingsPages.DataSettingsPage {
                    changeDatabase: root.changeDatabase
                    isMobile: root.isMobile
                    onResetAllDataRequested: resetConfirmDialog.open()
                }
                SettingsPages.DeveloperSettingsPage {
                    developerConsoleEnabled: root.developerConsoleEnabled
                    onDeveloperConsoleToggleRequested: function(enabled) {
                        root.developerConsoleToggleRequested(enabled)
                    }
                }
                SettingsPages.AboutSettingsPage {}
                SettingsPages.ExtensionsSettingsPage {}
            }
        }

        // Search results cover both layouts while a query is typed.
        Rectangle {
            anchors.fill: parent
            visible: root.searching
            color: ThemeManager.surface
            z: 10

            ListView {
                id: searchResultsList
                objectName: "settingsSearchResults"
                anchors.fill: parent
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                flickableDirection: Flickable.VerticalFlick
                model: root.searchResults
                keyNavigationEnabled: true
                Keys.onReturnPressed: root.openSearchResult(currentIndex)
                Keys.onEnterPressed: root.openSearchResult(currentIndex)
                Keys.onUpPressed: function(event) {
                    if (currentIndex <= 0) searchField.forceActiveFocus()
                    else event.accepted = false
                }

                delegate: Rectangle {
                    id: resultRow
                    required property var modelData
                    required property int index
                    width: ListView.view.width
                    height: resultColumn.implicitHeight + ThemeManager.spacingSmall * 2
                    color: resultMouse.pressed || (resultMouse.containsMouse && !root.isMobile)
                           || (ListView.isCurrentItem && ListView.view.activeFocus)
                           ? ThemeManager.surfaceHover : "transparent"

                    ColumnLayout {
                        id: resultColumn
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.leftMargin: ThemeManager.spacingLarge
                        anchors.rightMargin: ThemeManager.spacingLarge
                        spacing: 2

                        Text {
                            Layout.fillWidth: true
                            text: resultRow.modelData.label
                            color: ThemeManager.text
                            font.pixelSize: ThemeManager.fontSizeNormal
                            font.weight: resultRow.modelData.kind === "row" ? Font.Normal : Font.Medium
                            wrapMode: Text.Wrap
                        }
                        Text {
                            Layout.fillWidth: true
                            visible: text.length > 0
                            text: SettingsSearch.breadcrumb(resultRow.modelData)
                            color: ThemeManager.textMuted
                            font.pixelSize: ThemeManager.fontSizeSmall
                            wrapMode: Text.Wrap
                        }
                    }

                    Rectangle {
                        anchors.bottom: parent.bottom
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.leftMargin: ThemeManager.spacingLarge
                        height: 1
                        color: ThemeManager.borderLight
                    }

                    MouseArea {
                        id: resultMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: root.openSearchResult(resultRow.index)
                    }
                }
            }

            Text {
                objectName: "settingsSearchEmpty"
                anchors.centerIn: parent
                width: parent.width - ThemeManager.spacingLarge * 2
                visible: root.searching && searchResultsList.count === 0
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                text: qsTr("No settings match “%1”").arg(root.searchQuery.trim())
                color: ThemeManager.textMuted
                font.pixelSize: ThemeManager.fontSizeNormal
            }
        }
    }
    
    onOpened: {
        searchField.text = ""
        refreshPairedDevices()
        refreshAvailableDevices()
        if (isMobile) {
            settingsTabs.currentIndex = -1  // Show menu first on mobile
            scheduleLater(() => settingsMenuList.forceActiveFocus())
        } else {
            settingsTabs.currentIndex = 0
            scheduleLater(() => desktopTabList.forceActiveFocus())
        }
    }
    
    // Confirmation dialog for reset
    SettingsPages.ThemedDialog {
        id: resetConfirmDialog
        property string workspaceSessionId: ""
        onAboutToShow: workspaceSessionId = DataStore.attachmentSessionId
        onClosed: workspaceSessionId = ""
        title: qsTr("Reset Database?")
        anchors.centerIn: parent
        modal: true
        width: Math.min(300, root.width - 40)
        
        background: Rectangle {
            color: ThemeManager.surface
            border.width: 1
            border.color: (parent && parent.visualFocus) ? ThemeManager.accent : ThemeManager.border
            radius: ThemeManager.radiusMedium
        }
        
        contentItem: ColumnLayout {
            spacing: ThemeManager.spacingLarge
            
            Text {
                Layout.fillWidth: true
                text: qsTr("Are you sure you want to reset?\n\nThis will delete all your notes.")
                color: ThemeManager.text
                font.pixelSize: ThemeManager.fontSizeNormal
                wrapMode: Text.Wrap
            }
            
            RowLayout {
                Layout.fillWidth: true
                spacing: ThemeManager.spacingSmall
                
                SettingsPages.SettingsButton {
                    Layout.fillWidth: true
                    text: qsTr("Cancel")
                    background: Rectangle {
                        implicitHeight: 40
                        radius: ThemeManager.radiusSmall
                        color: parent.pressed ? ThemeManager.surfaceActive : ThemeManager.surfaceHover
                        border.width: 1
                        border.color: (parent && parent.visualFocus) ? ThemeManager.accent : ThemeManager.border
                    }
                    
                    contentItem: Text {
                        text: parent.text
                        color: ThemeManager.text
                        font.pixelSize: ThemeManager.fontSizeNormal
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    
                    onClicked: resetConfirmDialog.close()
                }
                
                SettingsPages.SettingsButton {
                    Layout.fillWidth: true
                    text: qsTr("Reset")
                    enabled: DataStore && DataStore.schemaVersion >= 0
                    
                    background: Rectangle {
                        implicitHeight: 40
                        radius: ThemeManager.radiusSmall
                        color: parent.pressed ? "#7a2020" : ThemeManager.danger
                    }
                    
                    contentItem: Text {
                        text: parent.text
                        color: "white"
                        font.pixelSize: ThemeManager.fontSizeNormal
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    
                    onClicked: {
                        if (resetConfirmDialog.workspaceSessionId !== DataStore.attachmentSessionId) {
                            resetConfirmDialog.close()
                            return
                        }
                        if (!root.resetData || !root.resetData()) return
                        resetConfirmDialog.close()
                        root.close()
                    }
                }
            }
        }
    }
    SettingsPages.ThemedDialog {
        id: connectResultDialog
        objectName: "connectResultDialog"
        modal: true
        anchors.centerIn: parent
        width: Math.min(420, root.width - 40)
        standardButtons: Dialog.Ok
        property string resultText: ""
        property string detailText: ""

        background: Rectangle {
            color: ThemeManager.surface
            border.width: 1
            border.color: (parent && parent.visualFocus) ? ThemeManager.accent : ThemeManager.border
            radius: ThemeManager.radiusMedium
        }

        contentItem: ColumnLayout {
            spacing: ThemeManager.spacingSmall
            anchors.margins: ThemeManager.spacingMedium

            Text {
                Layout.fillWidth: true
                text: connectResultDialog.resultText
                color: ThemeManager.text
                font.pixelSize: ThemeManager.fontSizeNormal
                wrapMode: Text.Wrap
            }

            Text {
                Layout.fillWidth: true
                text: connectResultDialog.detailText
                visible: connectResultDialog.detailText !== ""
                color: ThemeManager.textMuted
                font.pixelSize: ThemeManager.fontSizeSmall
                wrapMode: Text.Wrap
            }
        }
    }

    SettingsPages.ThemedDialog {
        id: deviceNameEditDialog
        objectName: "deviceNameEditDialog"
        title: qsTr("Rename Device")
        modal: true
        anchors.centerIn: parent
        width: Math.min(420, root.width - 40)
        standardButtons: Dialog.NoButton

        property string deviceId: ""
        property string currentName: ""
        property string nameText: ""
        property string statusText: ""

        function trimmed(text) { return text ? text.trim() : "" }

        background: Rectangle {
            color: ThemeManager.surface
            border.width: 1
            border.color: (parent && parent.visualFocus) ? ThemeManager.accent : ThemeManager.border
            radius: ThemeManager.radiusMedium
        }

        contentItem: ColumnLayout {
            spacing: ThemeManager.spacingMedium
            anchors.margins: ThemeManager.spacingMedium

            Text {
                Layout.fillWidth: true
                text: deviceNameEditDialog.currentName
                color: ThemeManager.text
                font.pixelSize: ThemeManager.fontSizeNormal
                font.weight: Font.Medium
                wrapMode: Text.Wrap
            }

            TextField {
                Layout.fillWidth: true
                placeholderText: qsTr("Device name")
                placeholderTextColor: ThemeManager.textMuted
                text: deviceNameEditDialog.nameText
                onTextChanged: deviceNameEditDialog.nameText = text
            }

            Text {
                Layout.fillWidth: true
                text: deviceNameEditDialog.statusText
                visible: deviceNameEditDialog.statusText !== ""
                color: ThemeManager.textMuted
                font.pixelSize: ThemeManager.fontSizeSmall
                wrapMode: Text.Wrap
            }

            Flow {
                Layout.fillWidth: true
                spacing: ThemeManager.spacingSmall

                SettingsPages.SettingsButton {
                    text: qsTr("Cancel")
                    width: Math.max(120, (deviceNameEditDialog.width - ThemeManager.spacingMedium * 3) / 2)
                    onClicked: deviceNameEditDialog.close()
                }

                SettingsPages.SettingsButton {
                    text: qsTr("Save")
                    objectName: "deviceNameEditSaveButton"
                    width: Math.max(120, (deviceNameEditDialog.width - ThemeManager.spacingMedium * 3) / 2)
                    enabled: DataStore && DataStore.schemaVersion >= 0 && deviceNameEditDialog.trimmed(deviceNameEditDialog.nameText).length > 0
                    onClicked: {
                        const name = deviceNameEditDialog.trimmed(deviceNameEditDialog.nameText)
                        if (name === "") {
                            deviceNameEditDialog.statusText = qsTr("Device name is required")
                            return
                        }
                        DataStore.setPairedDeviceName(deviceNameEditDialog.deviceId, name)
                        deviceNameEditDialog.close()
                    }
                }
            }
        }
    }

    SettingsPages.ThemedDialog {
        id: endpointEditDialog
        objectName: "endpointEditDialog"
        title: qsTr("Set Manual Endpoint")
        modal: true
        anchors.centerIn: parent
        width: Math.min(420, root.width - 40)
        standardButtons: Dialog.NoButton

        property string deviceId: ""
        property string deviceName: ""
        property string hostText: ""
        property string portText: ""
        property string statusText: ""

        function trimmed(text) { return text ? text.trim() : "" }
        function parsedPortOrDefault() {
            const t = trimmed(portText)
            if (t === "") return 47888
            const n = parseInt(t, 10)
            if (isNaN(n)) return -1
            return n
        }

        background: Rectangle {
            color: ThemeManager.surface
            border.width: 1
            border.color: (parent && parent.visualFocus) ? ThemeManager.accent : ThemeManager.border
            radius: ThemeManager.radiusMedium
        }

        contentItem: ColumnLayout {
            spacing: ThemeManager.spacingMedium
            anchors.margins: ThemeManager.spacingMedium

            Text {
                Layout.fillWidth: true
                text: Placeholders.deviceName(endpointEditDialog.deviceName)
                color: ThemeManager.text
                font.pixelSize: ThemeManager.fontSizeNormal
                font.weight: Font.Medium
                wrapMode: Text.Wrap
            }

            TextField {
                Layout.fillWidth: true
                placeholderText: qsTr("Host (MagicDNS or Tailscale IP)")
                placeholderTextColor: ThemeManager.textMuted
                text: endpointEditDialog.hostText
                onTextChanged: endpointEditDialog.hostText = text
            }

            TextField {
                Layout.fillWidth: true
                placeholderText: qsTr("Port (optional)")
                placeholderTextColor: ThemeManager.textMuted
                inputMethodHints: Qt.ImhDigitsOnly
                text: endpointEditDialog.portText
                onTextChanged: endpointEditDialog.portText = text
            }

            Text {
                Layout.fillWidth: true
                text: endpointEditDialog.statusText
                visible: endpointEditDialog.statusText !== ""
                color: ThemeManager.textMuted
                font.pixelSize: ThemeManager.fontSizeSmall
                wrapMode: Text.Wrap
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: ThemeManager.spacingSmall

                SettingsPages.SettingsButton {
                    Layout.fillWidth: true
                    text: qsTr("Cancel")
                    onClicked: endpointEditDialog.close()
                }

                SettingsPages.SettingsButton {
                    Layout.fillWidth: true
                    text: qsTr("Save")
                    objectName: "endpointEditSaveButton"
                    enabled: DataStore && DataStore.schemaVersion >= 0 && endpointEditDialog.trimmed(endpointEditDialog.hostText).length > 0
                    onClicked: {
                        const host = endpointEditDialog.trimmed(endpointEditDialog.hostText)
                        const port = endpointEditDialog.parsedPortOrDefault()
                        if (port <= 0 || port > 65535) {
                            endpointEditDialog.statusText = qsTr("Invalid port")
                            return
                        }
                        // Only meaningful for previously paired devices.
                        const paired = (function() {
                            for (let i = 0; i < pairedDevicesModel.count; i++) {
                                const d = pairedDevicesModel.get(i)
                                if (d && d.deviceId === endpointEditDialog.deviceId) return true
                            }
                            return false
                        })()
                        if (!paired) {
                            endpointEditDialog.statusText = qsTr("Device is not paired yet. Pair first, then set a manual endpoint.")
                            return
                        }
                        if (DataStore.setPairedDevicePreferredEndpoint) {
                            DataStore.setPairedDevicePreferredEndpoint(endpointEditDialog.deviceId, host, port)
                        } else {
                            DataStore.updatePairedDeviceEndpoint(endpointEditDialog.deviceId, host, port)
                        }
                        endpointEditDialog.close()
                    }
                }

                SettingsPages.SettingsButton {
                    Layout.fillWidth: true
                    text: qsTr("Save & Connect")
                    enabled: DataStore && DataStore.schemaVersion >= 0 && syncController && syncController.syncing &&
                             endpointEditDialog.trimmed(endpointEditDialog.hostText).length > 0
                    onClicked: {
                        const host = endpointEditDialog.trimmed(endpointEditDialog.hostText)
                        const port = endpointEditDialog.parsedPortOrDefault()
                        if (port <= 0 || port > 65535) {
                            endpointEditDialog.statusText = qsTr("Invalid port")
                            return
                        }
                        const paired = (function() {
                            for (let i = 0; i < pairedDevicesModel.count; i++) {
                                const d = pairedDevicesModel.get(i)
                                if (d && d.deviceId === endpointEditDialog.deviceId) return true
                            }
                            return false
                        })()
                        if (!paired) {
                            endpointEditDialog.statusText = qsTr("Device is not paired yet. Pair first, then connect.")
                            return
                        }
                        if (DataStore.setPairedDevicePreferredEndpoint) {
                            DataStore.setPairedDevicePreferredEndpoint(endpointEditDialog.deviceId, host, port)
                        } else {
                            DataStore.updatePairedDeviceEndpoint(endpointEditDialog.deviceId, host, port)
                        }
                        syncController.connectToPeer(endpointEditDialog.deviceId, host, port)
                        endpointEditDialog.close()
                    }
                }
            }
        }
    }

    SettingsPages.ThemedDialog {
        id: pairByAddressDialog
        objectName: "pairByAddressDialog"
        title: qsTr("Pair by Address")
        modal: true
        anchors.centerIn: parent
        width: Math.min(420, root.width - 40)
        standardButtons: Dialog.NoButton

        property string hostText: ""
        property string portText: ""
        property string statusText: ""
        readonly property string host: hostText.trim()
        readonly property int port: PairingLogic.parsePort(portText)

        function submit() {
            if (pairByAddressDialog.host === "") return
            if (pairByAddressDialog.port <= 0) {
                pairByAddressDialog.statusText = qsTr("Invalid port")
                return
            }
            if (!syncController || !syncController.syncing) {
                pairByAddressDialog.statusText = qsTr("Turn on sync before pairing a device.")
                return
            }
            const host = pairByAddressDialog.host
            const port = pairByAddressDialog.port
            pairByAddressDialog.close()
            root.startConnectProbe("", "", host, port, "pair")
            if (connectProbePending) connectProbePending.byHost = true
            syncController.requestDevicePairingByHost(host, port)
        }

        background: Rectangle {
            color: ThemeManager.surface
            border.width: 1
            border.color: (parent && parent.visualFocus) ? ThemeManager.accent : ThemeManager.border
            radius: ThemeManager.radiusMedium
        }

        contentItem: ColumnLayout {
            spacing: ThemeManager.spacingMedium
            anchors.margins: ThemeManager.spacingMedium

            Text {
                Layout.fillWidth: true
                text: qsTr("Enter the network address of the other device, not its device name. Use a hostname this device can reach, such as a Tailscale name (laptop.tail1234.ts.net), a local name (laptop.local), or an IP address.")
                color: ThemeManager.textSecondary
                font.pixelSize: ThemeManager.fontSizeSmall
                wrapMode: Text.Wrap
            }

            TextField {
                id: pairByAddressHostField
                objectName: "pairByAddressHostField"
                Layout.fillWidth: true
                placeholderText: qsTr("Hostname or IP address")
                placeholderTextColor: ThemeManager.textMuted
                inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText | Qt.ImhUrlCharactersOnly
                text: pairByAddressDialog.hostText
                onTextChanged: {
                    pairByAddressDialog.hostText = text
                    pairByAddressDialog.statusText = ""
                }
                onAccepted: pairByAddressDialog.submit()
            }

            TextField {
                objectName: "pairByAddressPortField"
                Layout.fillWidth: true
                //: %1 is the default sync port number
                placeholderText: qsTr("Port (optional, default %1)").arg(PairingLogic.defaultSyncPort)
                placeholderTextColor: ThemeManager.textMuted
                inputMethodHints: Qt.ImhDigitsOnly
                text: pairByAddressDialog.portText
                onTextChanged: {
                    pairByAddressDialog.portText = text
                    pairByAddressDialog.statusText = ""
                }
                onAccepted: pairByAddressDialog.submit()
            }

            Text {
                Layout.fillWidth: true
                text: qsTr("The other device must have sync turned on. It will ask to accept the pairing.")
                color: ThemeManager.textMuted
                font.pixelSize: ThemeManager.fontSizeSmall
                wrapMode: Text.Wrap
            }

            Text {
                Layout.fillWidth: true
                text: pairByAddressDialog.statusText
                visible: pairByAddressDialog.statusText !== ""
                color: ThemeManager.danger
                font.pixelSize: ThemeManager.fontSizeSmall
                wrapMode: Text.Wrap
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: ThemeManager.spacingSmall

                SettingsPages.SettingsButton {
                    Layout.fillWidth: true
                    text: qsTr("Cancel")
                    onClicked: pairByAddressDialog.close()
                }

                SettingsPages.SettingsButton {
                    objectName: "pairByAddressPairButton"
                    Layout.fillWidth: true
                    text: qsTr("Pair")
                    enabled: pairByAddressDialog.host !== ""
                    onClicked: pairByAddressDialog.submit()
                }
            }
        }

        onOpened: pairByAddressHostField.forceActiveFocus()
    }

}
