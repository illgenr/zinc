import QtQuick
import QtQuick.Controls
import zinc
import "Placeholders.js" as Placeholders

Item {
    id: root

    property string currentPageId: ""
    property string layoutBackend: "force"
    property bool showAllNotebooks: false
    property var graph: ({ nodes: [], edges: [] })
    property var positions: ({})
    property var velocities: ({})
    property real zoom: 1.0
    property real panX: 0
    property real panY: 0
    property real repulsionStrength: 1500
    property real linkStrength: 0.012
    property real gravityStrength: 0.0012
    property real dampingStrength: 0.58
    property real collisionPadding: 28
    property real repulsionStrengthMax: 5000
    property real linkStrengthMax: 0.2
    property real gravityStrengthMax: 0.006
    property real dampingStrengthMax: 0.98
    property real collisionPaddingMax: 180
    property real _dragStartX: 0
    property real _dragStartY: 0
    property string _draggedPageId: ""
    property int _settleTicks: 0
    property bool _graphDirty: true
    property bool _simulationRunning: false
    property bool physicsControlsCollapsed: false
    property int _pairCursor: 0
    readonly property int _allPairsSimulationNodeLimit: 90
    readonly property int _maxPairsPerTick: 3500
    readonly property int _linkedAllNotebooksNodeLimit: 250

    signal openPageRequested(string pageId)

    function refreshGraph() {
        _graphDirty = true
        if (!visible) return
        _graphDirty = false
        _simulationRunning = false
        if (!currentPageId || currentPageId === "" || !PageGraphController) {
            graph = ({ nodes: [], edges: [] })
            positions = ({})
            edgeCanvas.requestPaint()
            return
        }
        graph = PageGraphController.localGraph(
            currentPageId,
            showAllNotebooks,
            showAllNotebooks ? _linkedAllNotebooksNodeLimit : 0)
        const cached = PageGraphController.cachedPositions(graph.nodes || [])
        positions = root.defaultPositionsForGraph(graph, cached)
        velocities = root.initialVelocities(graph.nodes || [])
        _pairCursor = 0
        PageGraphController.cachePositions(positions)
        root.startSimulation(showAllNotebooks ? 160 : 90)
        edgeCanvas.requestPaint()
    }

    function defaultPositionsForGraph(nextGraph, cached) {
        const nodes = (nextGraph && nextGraph.nodes) ? nextGraph.nodes : []
        const useCached = root.cachedPositionsAreUsable(nodes, cached || {}) ? cached : {}
        if (nodes.length > _allPairsSimulationNodeLimit) {
            return PageGraphController.layoutGraph(nextGraph, useCached, "manual")
        }
        return PageGraphController.layoutGraph(nextGraph, useCached, layoutBackend)
    }

    function cachedPositionsAreUsable(nodes, cached) {
        if (!nodes || nodes.length <= 1) return true
        let seen = 0
        let minX = Number.POSITIVE_INFINITY
        let maxX = Number.NEGATIVE_INFINITY
        let minY = Number.POSITIVE_INFINITY
        let maxY = Number.NEGATIVE_INFINITY
        for (let i = 0; i < nodes.length; ++i) {
            const id = nodes[i].id || ""
            const pos = id !== "" ? cached[id] : null
            if (!pos) continue
            seen += 1
            minX = Math.min(minX, pos.x || 0)
            maxX = Math.max(maxX, pos.x || 0)
            minY = Math.min(minY, pos.y || 0)
            maxY = Math.max(maxY, pos.y || 0)
        }
        if (seen < Math.min(nodes.length, 2)) return true
        return (maxX - minX) >= 80 || (maxY - minY) >= 80
    }

    function resetGraphLayout() {
        const nodes = (graph && graph.nodes) ? graph.nodes : []
        if (!PageGraphController || nodes.length === 0) return
        PageGraphController.clearCachedPositions(nodes)
        positions = root.defaultPositionsForGraph(graph, {})
        velocities = root.initialVelocities(nodes)
        zoom = 1.0
        panX = 0
        panY = 0
        _draggedPageId = ""
        _settleTicks = 0
        _pairCursor = 0
        PageGraphController.cachePositions(positions)
        edgeCanvas.requestPaint()
    }

    function initialVelocities(nodes) {
        const out = {}
        for (let i = 0; i < nodes.length; ++i) {
            const id = nodes[i].id || ""
            if (id !== "") out[id] = { x: 0, y: 0 }
        }
        return out
    }

    function nodePosition(node) {
        const id = node && node.id ? node.id : ""
        if (id !== "" && positions && positions[id]) return positions[id]
        return { x: 0, y: 0 }
    }

    function updateNodePosition(pageId, x, y) {
        if (!pageId || pageId === "") return
        const next = Object.assign({}, positions || {})
        next[pageId] = { x: x, y: y }
        positions = next
        PageGraphController.cachePosition(pageId, x, y)
        edgeCanvas.requestPaint()
    }

    function startSimulation(ticks) {
        _settleTicks = Math.max(_settleTicks, ticks || 90)
        _simulationRunning = true
    }

    function forceStep() {
        const nodes = (graph && graph.nodes) ? graph.nodes : []
        if (nodes.length <= 1 || !positions) {
            _simulationRunning = false
            return
        }

        const nextPositions = Object.assign({}, positions || {})
        const nextVelocities = Object.assign({}, velocities || {})
        const forces = {}
        const nodeIds = {}
        const repulsion = repulsionStrength
        const attraction = linkStrength
        const gravity = gravityStrength
        const linkLength = 160
        const damping = dampingStrength
        const maxVelocity = 10
        const nodeWidth = 180 + collisionPadding
        const nodeHeight = 58 + collisionPadding

        function length(x, y) {
            return Math.sqrt(x * x + y * y)
        }

        function limited(x, y, maxLen) {
            const len = length(x, y)
            if (len <= 0.0001 || len <= maxLen) return { x: x, y: y }
            return { x: x * maxLen / len, y: y * maxLen / len }
        }

        for (let i = 0; i < nodes.length; ++i) {
            const id = nodes[i].id || ""
            if (id === "") continue
            nodeIds[id] = true
            if (!nextPositions[id]) nextPositions[id] = { x: 0, y: 0 }
            if (!nextVelocities[id]) nextVelocities[id] = { x: 0, y: 0 }
            forces[id] = { x: 0, y: 0 }
        }

        function applyPairForce(a, b) {
            const aId = nodes[a].id || ""
            const bId = nodes[b].id || ""
            if (aId === "" || bId === "") return
            let dx = nextPositions[aId].x - nextPositions[bId].x
            let dy = nextPositions[aId].y - nextPositions[bId].y
            const distance = Math.max(24, length(dx, dy))
            if (distance <= 24) {
                dx = 1
                dy = 0
            }
            const unit = limited(dx, dy, 1)
            const force = repulsion / (distance * distance)
            forces[aId].x += unit.x * force
            forces[aId].y += unit.y * force
            forces[bId].x -= unit.x * force
            forces[bId].y -= unit.y * force

            const overlapX = nodeWidth - Math.abs(dx)
            const overlapY = nodeHeight - Math.abs(dy)
            if (overlapX > 0 && overlapY > 0) {
                const pushX = dx === 0 ? 1 : Math.sign(dx)
                const pushY = dy === 0 ? 1 : Math.sign(dy)
                if (overlapX < overlapY) {
                    const push = overlapX * 0.08
                    forces[aId].x += pushX * push
                    forces[bId].x -= pushX * push
                } else {
                    const push = overlapY * 0.08
                    forces[aId].y += pushY * push
                    forces[bId].y -= pushY * push
                }
            }
        }

        if (nodes.length <= _allPairsSimulationNodeLimit) {
            for (let a = 0; a < nodes.length; ++a) {
                for (let b = a + 1; b < nodes.length; ++b) {
                    applyPairForce(a, b)
                }
            }
        } else {
            const pairBudget = Math.min(_maxPairsPerTick, nodes.length * 8)
            for (let pair = 0; pair < pairBudget; ++pair) {
                const step = _pairCursor + pair
                const a = step % nodes.length
                const offset = 1 + (Math.floor(step / nodes.length) % (nodes.length - 1))
                const b = (a + offset) % nodes.length
                applyPairForce(a, b)
            }
            _pairCursor = (_pairCursor + pairBudget) % (nodes.length * Math.max(1, nodes.length - 1))
        }

        const edges = (graph && graph.edges) ? graph.edges : []
        for (let e = 0; e < edges.length; ++e) {
            const sourceId = edges[e].sourceId || ""
            const targetId = edges[e].targetId || ""
            if (!nodeIds[sourceId] || !nodeIds[targetId]) continue
            const dx = nextPositions[targetId].x - nextPositions[sourceId].x
            const dy = nextPositions[targetId].y - nextPositions[sourceId].y
            const distance = Math.max(1, length(dx, dy))
            const unit = limited(dx, dy, 1)
            const force = (distance - linkLength) * attraction
            forces[sourceId].x += unit.x * force
            forces[sourceId].y += unit.y * force
            forces[targetId].x -= unit.x * force
            forces[targetId].y -= unit.y * force
        }

        let moving = false
        let totalEnergy = 0
        for (let n = 0; n < nodes.length; ++n) {
            const id = nodes[n].id || ""
            if (id === "") continue
            if (id === _draggedPageId) {
                nextVelocities[id] = { x: 0, y: 0 }
                continue
            }
            forces[id].x -= nextPositions[id].x * gravity
            forces[id].y -= nextPositions[id].y * gravity
            const velocity = limited(
                (nextVelocities[id].x + forces[id].x) * damping,
                (nextVelocities[id].y + forces[id].y) * damping,
                maxVelocity)
            nextVelocities[id] = velocity
            nextPositions[id] = {
                x: nextPositions[id].x + velocity.x,
                y: nextPositions[id].y + velocity.y
            }
            totalEnergy += length(velocity.x, velocity.y)
        }
        moving = totalEnergy > Math.max(0.8, nodes.length * 0.04)

        positions = nextPositions
        velocities = nextVelocities
        edgeCanvas.requestPaint()

        if (_draggedPageId === "") _settleTicks = Math.max(0, _settleTicks - 1)
        if (_draggedPageId === "" && _settleTicks <= 0 && !moving) {
            PageGraphController.cachePositions(positions)
            _simulationRunning = false
        }
    }

    function colorForNode(node) {
        if (node && node.current) return ThemeManager.accent
        if (node && node.backlink && node.outgoing) return ThemeManager.warning
        if (node && node.outgoing) return ThemeManager.success
        if (node && node.backlink) return ThemeManager.accentLight
        return ThemeManager.surface
    }

    onCurrentPageIdChanged: refreshGraph()
    onShowAllNotebooksChanged: refreshGraph()
    onVisibleChanged: {
        if (visible && _graphDirty) refreshGraph()
    }
    Component.onCompleted: refreshGraph()

    Connections {
        target: DataStore
        function onPagesChanged() { root.refreshGraph() }
        function onPageContentChanged(pageId) {
            root.refreshGraph()
        }
    }

    Timer {
        id: forceTimer
        interval: 16
        repeat: true
        running: root.visible && root._simulationRunning
        onTriggered: root.forceStep()
    }

    Rectangle {
        anchors.fill: parent
        color: ThemeManager.background
        clip: true

        Canvas {
            id: edgeCanvas
            anchors.fill: parent
            antialiasing: true
            onPaint: {
                const ctx = getContext("2d")
                ctx.reset()
                ctx.clearRect(0, 0, width, height)
                ctx.save()
                ctx.translate(width / 2 + root.panX, height / 2 + root.panY)
                ctx.scale(root.zoom, root.zoom)
                ctx.strokeStyle = ThemeManager.border
                ctx.lineWidth = Math.max(1.0, 1.5 / root.zoom)
                const edges = (root.graph && root.graph.edges) ? root.graph.edges : []
                for (let i = 0; i < edges.length; ++i) {
                    const edge = edges[i]
                    const source = root.positions[edge.sourceId]
                    const target = root.positions[edge.targetId]
                    if (!source || !target) continue
                    ctx.beginPath()
                    ctx.moveTo(source.x, source.y)
                    ctx.lineTo(target.x, target.y)
                    ctx.stroke()
                }
                ctx.restore()
            }
        }

        Item {
            id: graphContent
            x: parent.width / 2 + root.panX
            y: parent.height / 2 + root.panY
            scale: root.zoom
            transformOrigin: Item.TopLeft

            Repeater {
                model: (root.graph && root.graph.nodes) ? root.graph.nodes : []

                Rectangle {
                    id: nodeItem
                    readonly property var node: modelData
                    readonly property var graphPos: root.nodePosition(node)

                    objectName: node.current ? "pageGraphCurrentNode" : "pageGraphNode"
                    width: Math.max(120, Math.min(220, titleText.implicitWidth + ThemeManager.spacingLarge * 2))
                    height: 44
                    x: graphPos.x - width / 2
                    y: graphPos.y - height / 2
                    radius: ThemeManager.radiusMedium
                    color: root.colorForNode(node)
                    border.width: 1
                    border.color: node.current ? ThemeManager.accent : ThemeManager.border

                    Text {
                        id: titleText
                        anchors.fill: parent
                        anchors.leftMargin: ThemeManager.spacingMedium
                        anchors.rightMargin: ThemeManager.spacingMedium
                        text: Placeholders.pageTitle(node.title)
                        color: node.current ? (ThemeManager.isDark ? ThemeManager.text : ThemeManager.background) : ThemeManager.text
                        font.pixelSize: ThemeManager.fontSizeSmall
                        elide: Text.ElideRight
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }

                    HoverHandler {
                        id: nodeHover
                        cursorShape: Qt.PointingHandCursor
                    }

                    TapHandler {
                        onTapped: root.openPageRequested(node.id || "")
                    }

                    DragHandler {
                        id: nodeDrag
                        target: null
                        onActiveChanged: {
                            if (active) {
                                root._dragStartX = nodeItem.graphPos.x
                                root._dragStartY = nodeItem.graphPos.y
                                root._draggedPageId = node.id || ""
                                root.startSimulation(120)
                            } else if (root._draggedPageId === (node.id || "")) {
                                root._draggedPageId = ""
                                root.startSimulation(90)
                                PageGraphController.cachePositions(root.positions)
                            }
                        }
                        onTranslationChanged: {
                            if (!active) return
                            root.updateNodePosition(
                                node.id || "",
                                root._dragStartX + translation.x / root.zoom,
                                root._dragStartY + translation.y / root.zoom)
                            root.startSimulation(120)
                        }
                    }
                }
            }
        }

        Text {
            anchors.centerIn: parent
            visible: !root.graph || !root.graph.nodes || root.graph.nodes.length === 0
            text: qsTr("No pages")
            color: ThemeManager.textMuted
            font.pixelSize: ThemeManager.fontSizeNormal
        }

        CheckBox {
            id: allNotebooksCheckBox
            objectName: "pageGraphAllNotebooksCheckBox"
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.margins: ThemeManager.spacingMedium
            checked: root.showAllNotebooks
            spacing: ThemeManager.spacingSmall
            onToggled: root.showAllNotebooks = checked

            indicator: Rectangle {
                implicitWidth: 18
                implicitHeight: 18
                radius: ThemeManager.radiusSmall
                border.width: 1
                border.color: allNotebooksCheckBox.hovered ? ThemeManager.accent : ThemeManager.border
                color: allNotebooksCheckBox.checked ? ThemeManager.accent : ThemeManager.surface

                Text {
                    anchors.centerIn: parent
                    text: "✓"
                    visible: allNotebooksCheckBox.checked
                    color: ThemeManager.isDark ? ThemeManager.text : ThemeManager.background
                    font.pixelSize: ThemeManager.fontSizeSmall
                }
            }

            contentItem: Text {
                text: qsTr("All notebooks")
                color: ThemeManager.text
                font.pixelSize: ThemeManager.fontSizeSmall
                verticalAlignment: Text.AlignVCenter
                leftPadding: allNotebooksCheckBox.indicator.width + allNotebooksCheckBox.spacing
            }
        }

        Rectangle {
            objectName: "pageGraphPhysicsControls"
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: ThemeManager.spacingMedium
            width: 260
            height: physicsColumn.implicitHeight + ThemeManager.spacingMedium * 2
            radius: ThemeManager.radiusMedium
            color: ThemeManager.surface
            border.width: 1
            border.color: ThemeManager.border
            clip: true

            Column {
                id: physicsColumn
                anchors.fill: parent
                anchors.margins: ThemeManager.spacingMedium
                spacing: ThemeManager.spacingSmall

                Row {
                    width: physicsColumn.width
                    height: 24

                    Text {
                        width: parent.width - physicsCollapseButton.width
                        //: Page graph physics panel title (node movement settings)
                        text: qsTr("Drift")
                        color: ThemeManager.text
                        font.pixelSize: ThemeManager.fontSizeSmall
                        font.bold: true
                        verticalAlignment: Text.AlignVCenter
                    }

                    ToolButton {
                        id: physicsCollapseButton
                        objectName: "pageGraphPhysicsCollapseButton"
                        width: 24
                        height: 24
                        text: root.physicsControlsCollapsed ? "▾" : "▴"
                        onClicked: root.physicsControlsCollapsed = !root.physicsControlsCollapsed
                    }
                }

                Column {
                    id: physicsBody
                    width: physicsColumn.width
                    visible: !root.physicsControlsCollapsed
                    height: visible ? implicitHeight : 0
                    spacing: ThemeManager.spacingSmall

                    Repeater {
                        model: [
                            //: Page graph physics slider labels
                            { label: qsTr("Repel"), value: "repulsionStrength", maxValue: "repulsionStrengthMax", from: 300, step: 100 },
                            { label: qsTr("Links"), value: "linkStrength", maxValue: "linkStrengthMax", from: 0.001, step: 0.001 },
                            { label: qsTr("Center"), value: "gravityStrength", maxValue: "gravityStrengthMax", from: 0, step: 0.0002 },
                            { label: qsTr("Damping"), value: "dampingStrength", maxValue: "dampingStrengthMax", from: 0.35, step: 0.01 },
                            { label: qsTr("Padding"), value: "collisionPadding", maxValue: "collisionPaddingMax", from: 0, step: 2 }
                        ]

                        Column {
                            width: physicsBody.width
                            spacing: 2

                            Row {
                                width: parent.width

                                Text {
                                    width: parent.width * 0.5
                                    text: modelData.label
                                    color: ThemeManager.text
                                    font.pixelSize: ThemeManager.fontSizeSmall
                                    elide: Text.ElideRight
                                }

                                Text {
                                    width: parent.width * 0.5
                                    text: Number(root[modelData.value]).toFixed(modelData.step < 0.01 ? 4 : (modelData.step < 1 ? 2 : 0))
                                    color: ThemeManager.textMuted
                                    font.pixelSize: ThemeManager.fontSizeSmall
                                    horizontalAlignment: Text.AlignRight
                                }
                            }

                            Row {
                                width: parent.width
                                spacing: ThemeManager.spacingSmall

                                Slider {
                                    objectName: "pageGraphPhysicsSlider"
                                    width: parent.width - maxInput.width - parent.spacing
                                    from: modelData.from
                                    to: Math.max(modelData.from + modelData.step, root[modelData.maxValue])
                                    stepSize: modelData.step
                                    value: Math.min(root[modelData.value], to)
                                    onMoved: {
                                        root[modelData.value] = value
                                        root.startSimulation(80)
                                    }
                                }

                                TextField {
                                    id: maxInput
                                    objectName: "pageGraphPhysicsMaxInput"
                                    width: 72
                                    text: Number(root[modelData.maxValue]).toString()
                                    color: ThemeManager.text
                                    font.pixelSize: ThemeManager.fontSizeSmall
                                    horizontalAlignment: TextInput.AlignRight
                                    validator: DoubleValidator {
                                        bottom: modelData.from + modelData.step
                                        decimals: modelData.step < 0.01 ? 4 : (modelData.step < 1 ? 2 : 0)
                                        notation: DoubleValidator.StandardNotation
                                    }
                                    onEditingFinished: {
                                        const nextMax = Number(text)
                                        if (!isNaN(nextMax) && nextMax > modelData.from) {
                                            root[modelData.maxValue] = nextMax
                                            if (root[modelData.value] > nextMax) root[modelData.value] = nextMax
                                            root.startSimulation(80)
                                        }
                                        text = Number(root[modelData.maxValue]).toString()
                                    }
                                }
                            }

                            Text {
                                width: parent.width
                                //: Upper limit of a page graph physics slider
                                text: qsTr("Max")
                                color: ThemeManager.textMuted
                                font.pixelSize: ThemeManager.fontSizeSmall
                                horizontalAlignment: Text.AlignRight
                            }

                        }
                    }
                }
            }
        }

        WheelHandler {
            target: null
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            onWheel: function(event) {
                const delta = event.angleDelta.y > 0 ? 1.1 : 0.9
                root.zoom = Math.max(0.02, Math.min(2.5, root.zoom * delta))
                edgeCanvas.requestPaint()
            }
        }

        DragHandler {
            id: panDrag
            target: null
            acceptedButtons: Qt.MiddleButton | Qt.RightButton
            property real startX: 0
            property real startY: 0
            onActiveChanged: {
                if (active) {
                    startX = root.panX
                    startY = root.panY
                }
            }
            onTranslationChanged: {
                if (!active) return
                root.panX = startX + translation.x
                root.panY = startY + translation.y
                edgeCanvas.requestPaint()
            }
        }

        Row {
            anchors.left: parent.left
            anchors.bottom: parent.bottom
            anchors.margins: ThemeManager.spacingMedium
            spacing: ThemeManager.spacingSmall

            ToolButton {
                objectName: "pageGraphZoomOutButton"
                text: "-"
                onClicked: {
                    root.zoom = Math.max(0.02, root.zoom * 0.75)
                    edgeCanvas.requestPaint()
                }
            }

            ToolButton {
                objectName: "pageGraphResetLayoutButton"
                text: qsTr("Reset")
                onClicked: root.resetGraphLayout()
            }

            ToolButton {
                objectName: "pageGraphResetViewButton"
                text: "1:1"
                onClicked: {
                    root.zoom = 1.0
                    root.panX = 0
                    root.panY = 0
                    edgeCanvas.requestPaint()
                }
            }

            ToolButton {
                objectName: "pageGraphZoomInButton"
                text: "+"
                onClicked: {
                    root.zoom = Math.min(2.5, root.zoom * 1.1)
                    edgeCanvas.requestPaint()
                }
            }
        }
    }
}
