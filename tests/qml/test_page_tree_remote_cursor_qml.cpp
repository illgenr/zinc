#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QString>

namespace {

QString readAllText(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    return QString::fromUtf8(file.readAll());
}

} // namespace

TEST_CASE("QML: PageTree supports remote cursor title suffix", "[qml][cursor][sync]") {
    const auto pageTreeQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/PageTree.qml"));
    REQUIRE(!pageTreeQml.isEmpty());
    REQUIRE(pageTreeQml.contains(QStringLiteral("property var remoteCursors: []")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("property int remoteCursorsRevision: 0")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("onRemoteCursorsChanged: {")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("remoteCursorsRevision++")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("function cursorTitleSuffixForPage(pageId)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("function remoteTitlePreviewForPage(pageId)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("function titleWithCursorSuffix(pageId, title)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("c.titlePreview")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("const _rev = root._cursorPageSetRevision")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("const title = root.rowDisplayTitle(model.kind || \"\", model.title || \"\")")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("if (!root._cursorPageSet[pid]) return title")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("return root.titleWithCursorSuffix(pid, title)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("property string titleDisplayMode: GeneralPreferences.pageTreeTitleDisplayMode")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("wrapMode: root.titleDisplayMode === \"truncate\" ? Text.NoWrap : Text.Wrap")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("elide: root.titleDisplayMode === \"truncate\" ? Text.ElideRight : Text.ElideNone")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("readonly property int rowHeight: Math.max(baseRowHeight")));
}

TEST_CASE("QML: PageTree preserves scroll position when reloading pages", "[qml][pagetree]") {
    const auto pageTreeQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/PageTree.qml"));
    REQUIRE(!pageTreeQml.isEmpty());
    REQUIRE(pageTreeQml.contains(QStringLiteral("property int _suppressNextStoragePageReloads: 0")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("if (root._suppressNextStoragePageReloads > 0) {")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("PageTreeModel {")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("refreshTreeDerivedState()")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("const preserveKeyboardCurrent = pageList && (pageList.activeFocus || typeaheadPopup.opened)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("setCurrentListRow(-1)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("const snapshotKey = root.treeSnapshotKey(")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("if (snapshotKey !== root._lastTreeSnapshotKey) {")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("ScrollBar.vertical: ScrollBar {")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("active: pageTreeHoverHandler.hovered || pageList.moving || pageList.flicking")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("HoverHandler {")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("id: pageTreeHoverHandler")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("function jumpToRow(rowIndex)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("function setTypeaheadViewportY(y, label)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("function minPageListContentY()")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("return pageList.originY !== undefined ? pageList.originY : 0")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("function clampPageListContentY(y)")));
    REQUIRE(!pageTreeQml.contains(QStringLiteral("pageList.positionViewAtBeginning()")));
    REQUIRE(!pageTreeQml.contains(QStringLiteral("pageList.positionViewAtEnd()")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("positionListAtRow(rowIndex, ListView.Contain)")));
    REQUIRE(!pageTreeQml.contains(QStringLiteral("rowIndex < visibleRows")));
    REQUIRE(!pageTreeQml.contains(QStringLiteral("Math.max(0, Math.min(pageList.contentY")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("Keys.onPressed: function(event) { root.handleTypeaheadPopupKey(event) }")));
    REQUIRE(!pageTreeQml.contains(QStringLiteral("Keys.onPressed: root.handleTypeaheadPopupKey(event)")));
    REQUIRE(!pageTreeQml.contains(QStringLiteral("root.uiDebugPageTree(\"pageList.contentHeightChanged\")")));
    REQUIRE(!pageTreeQml.contains(QStringLiteral("dragAutoScrollTimer")));
    REQUIRE(!pageTreeQml.contains(QStringLiteral("pageList.contentY =")));
}

TEST_CASE("QML: PageTree derives hasChildren and rowVisible roles", "[qml][pagetree][perf]") {
    const auto pageTreeQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/PageTree.qml"));
    REQUIRE(!pageTreeQml.isEmpty());
    REQUIRE(pageTreeQml.contains(QStringLiteral("function refreshTreeDerivedState()")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("hasChildren: false")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("rowVisible: true")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("readonly property bool rowIsVisible: !!model.rowVisible")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("readonly property bool rowHasKids: !!model.hasChildren")));
    // Collapsed rows are filtered out before the ListView rather than kept as zero-height delegates.
    REQUIRE(pageTreeQml.contains(QStringLiteral("model: visibleRows")));
    REQUIRE(!pageTreeQml.contains(QStringLiteral("DelegateChooser")));
}

TEST_CASE("QML: PageTree drag uses a fixed compact chip hotspot", "[qml][pagetree][drag]") {
    const auto pageTreeQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/PageTree.qml"));
    REQUIRE(!pageTreeQml.isEmpty());

    REQUIRE(pageTreeQml.contains(QStringLiteral("property real _dragHotSpotX: 0")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("property real _dragHotSpotY: 0")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("property string _draggedPageId: \"\"")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("property string _dragSource: \"\"")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("property var _pendingDragVerification: null")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("Drag.hotSpot.x: root._dragHotSpotX")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("Drag.hotSpot.y: root._dragHotSpotY")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("const hotSpot = dragChip.mapFromItem(rowBackground,")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("const hotSpot = dragChip.mapFromItem(mobileDragHandle,")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("desktopDragHandler.centroid.pressPosition.x")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("mobileDragHandler.centroid.pressPosition.x")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("const draggedPageId = root._draggedPageId")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("function pageListDropTargetAtScene(sceneX, sceneY)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("function finishPageDragFromScene(draggedPageId, sceneX, sceneY, source)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("root.finishPageDragFromScene(draggedPageId, sceneX, sceneY, source + \"Release\")")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("root.endPageDrag(\"desktop\", sceneX, sceneY)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("root.endPageDrag(\"mobile\", sceneX, sceneY)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("root.updateDragPlaceholderAtScene(")));
    REQUIRE(!pageTreeQml.contains(QStringLiteral("root._dragHotSpotX = desktopDragHandler.centroid.position.x")));
    REQUIRE(!pageTreeQml.contains(QStringLiteral("root._dragHotSpotY = desktopDragHandler.centroid.position.y")));
    REQUIRE(!pageTreeQml.contains(QStringLiteral("root._dragY = delegateItem.y + desktopDragHandler.centroid.position.y")));
    REQUIRE(!pageTreeQml.contains(QStringLiteral("root._dragY = delegateItem.y + mobileDragHandler.centroid.position.y")));
    REQUIRE(!pageTreeQml.contains(QStringLiteral("Drag.hotSpot.x: width / 2")));
    REQUIRE(!pageTreeQml.contains(QStringLiteral("Drag.hotSpot.y: height / 2")));
}

TEST_CASE("QML: PageTree drag lifts the node visual while held or dragged", "[qml][pagetree][drag][visual]") {
    const auto pageTreeQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/PageTree.qml"));
    REQUIRE(!pageTreeQml.isEmpty());

    REQUIRE(pageTreeQml.contains(QStringLiteral("property bool rowPressHeld: false")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("readonly property bool draggingThisRow: root._isMobile ? mobileDragHandler.active : desktopDragHandler.active")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("readonly property bool rowLifted: draggingThisRow || delegateItem.rowPressHeld")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("id: dragChip")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("readonly property real chipX:")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("readonly property real chipWidth:")));
    // The in-row chip only shows a press-and-hold; a root overlay chip follows the pointer while dragging.
    REQUIRE(pageTreeQml.contains(QStringLiteral("visible: rowBackground.rowLifted && !rowBackground.draggingThisRow")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("id: dragOverlayChip")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("x: root._dragPointerX - root._dragHotSpotX")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("y: root._dragPointerY - root._dragHotSpotY")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("opacity: delegateItem.rowIsDraggedSource ? 0 : 1")));
    REQUIRE(!pageTreeQml.contains(QStringLiteral("x: chipX + (rowBackground.draggingThisRow")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("opacity: rowBackground.rowLifted ? 0 : 1")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("border.width: 1")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("border.color: ThemeManager.accent")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("readonly property bool actionsShown: (root.actionsAlwaysVisible || delegateItem.rowHovered) && !collapsed && !rowBackground.rowLifted")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("grabPermissions: PointerHandler.CanTakeOverFromAnything")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("delegateItem.rowPressHeld = true")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("delegateItem.rowPressHeld = false")));
    REQUIRE(!pageTreeQml.contains(QStringLiteral("rowLifted ? 1.02")));
    REQUIRE(!pageTreeQml.contains(QStringLiteral("rowLifted ? 0.96")));
    REQUIRE(!pageTreeQml.contains(QStringLiteral("visible: rowLifted")));
    REQUIRE(!pageTreeQml.contains(QStringLiteral("x: chipX + (draggingThisRow")));
}

TEST_CASE("QML: PageTree drag placeholder gives rows a smooth gap", "[qml][pagetree][drag][visual]") {
    const auto pageTreeQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/PageTree.qml"));
    REQUIRE(!pageTreeQml.isEmpty());

    REQUIRE(pageTreeQml.contains(QStringLiteral("property int _dragPlaceholderIndex: -1")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("readonly property bool showsDragPlaceholder:")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("readonly property int dragPlaceholderGap: showsDragPlaceholder")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("readonly property bool rowIsDraggedSource: root._dragActive && (model.pageId || \"\") === root._draggedPageId")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("height: rowIsVisible ? (rowIsDraggedSource ? 0 : (rowHeight + rowGap + dragPlaceholderGap)) : 0")));
    REQUIRE(pageTreeQml.contains(QStringLiteral(
        "Behavior on height {\n"
        "                    enabled: root._dragActive\n"
        "                    NumberAnimation { duration: 90; easing.type: Easing.OutCubic }\n"
        "                }")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("Behavior on y { NumberAnimation { duration: 90; easing.type: Easing.OutCubic } }")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("function updateDragPlaceholderAtScene(sceneX, sceneY)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("root._dragPlaceholderIndex = nextIndex")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("root._dragPlaceholderIndex = -1")));
}

TEST_CASE("QML: PageTree gap drops resolve as sibling drops instead of page children", "[qml][pagetree][drag][drop]") {
    const auto pageTreeQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/PageTree.qml"));
    REQUIRE(!pageTreeQml.isEmpty());

    REQUIRE(pageTreeQml.contains(QStringLiteral("function pointInsideDragPlaceholderGap(rowIndex, localY, contentY)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("function gapDropTargetForRow(row, fallbackIndex)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("if (row.parentId && row.parentId !== \"\")")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("kind: \"page\"")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("pageId: row.parentId || \"\"")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("gapDropParentId: row.parentId || \"\"")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("kind: row.notebookId && row.notebookId !== \"\" ? \"notebook\" : \"root\"")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("const viewportTop = rowItem.mapToItem(pageList, 0, 0).y")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("const rowLocalY = rowItem.mapFromItem(pageList, 0, localY).y")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("const inRowLocalGap = rowLocalY >= 0 && rowLocalY < gapHeight")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("const inViewportGap = localY >= viewportTop && localY < viewportTop + gapHeight")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("const inContentGap = contentY >= rowItem.y && contentY < rowItem.y + gapHeight")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("const insideGap = root.pointInsideDragPlaceholderGap(root._dragPlaceholderIndex, local.y, contentY)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("if (insideGap) {")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("const gapTarget = root.gapDropTargetForRow(pageModel.get(root._dragPlaceholderIndex), root._dragPlaceholderIndex)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("return gapTarget")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("gapDrop: true")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("targetGapDrop: target.gapDrop")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("targetGapDropParentId: target.gapDropParentId")));
    REQUIRE(!pageTreeQml.contains(QStringLiteral("const insideGap = activeGapDrop ||")));

    const auto desktopHandlerStart = pageTreeQml.indexOf(QStringLiteral("id: desktopDragHandler"));
    const auto mobileHandlerStart = pageTreeQml.indexOf(QStringLiteral("id: mobileDragHandler"));
    REQUIRE(desktopHandlerStart >= 0);
    REQUIRE(mobileHandlerStart > desktopHandlerStart);
    const auto desktopHandler = pageTreeQml.mid(desktopHandlerStart, mobileHandlerStart - desktopHandlerStart);
    REQUIRE(desktopHandler.contains(QStringLiteral("root.endPageDrag(\"desktop\", sceneX, sceneY)")));
    REQUIRE(!desktopHandler.contains(QStringLiteral("root._dragActive = desktopDragHandler.active")));

    // The drag stays active (placeholder open) until the release has been resolved.
    const auto endDragStart = pageTreeQml.indexOf(QStringLiteral("function endPageDrag(source, sceneX, sceneY)"));
    REQUIRE(endDragStart >= 0);
    const auto endDrag = pageTreeQml.mid(endDragStart, pageTreeQml.indexOf(QStringLiteral("\n    }\n"), endDragStart) - endDragStart);
    const auto release = endDrag.indexOf(QStringLiteral("root.finishPageDragFromScene("));
    const auto reset = endDrag.indexOf(QStringLiteral("root.resetPageDragState()"));
    REQUIRE(release >= 0);
    REQUIRE(reset > release);
}

TEST_CASE("QML: PageTree drag emits debug-ui diagnostics", "[qml][pagetree][drag]") {
    const auto pageTreeQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/PageTree.qml"));
    REQUIRE(!pageTreeQml.isEmpty());

    REQUIRE(pageTreeQml.contains(QStringLiteral("function dragDebugPayload(source, extra)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("function beginDragProfile(source, pageId)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("function recordDragProfileSkippedMove(source)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("function recordDragProfileMove(source, targetLookupMs, placeholderChanged, targetIndex)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("function finishDragProfile(source, reason)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("property int _dragProfileSlowFrameMs: 24")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("property int _dragProfileSlowLookupMs: 4")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("property real _dragProfileStartedAtMs: 0")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("property real _dragProfileLastMoveAtMs: 0")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("property int _dragProfileSkippedMoveCount: 0")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("skippedMoveCount: root._dragProfileSkippedMoveCount")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("readonly property int _desktopDragPlaceholderIntervalMs: 16")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("root.recordDragProfileSkippedMove(\"desktop\")")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("drag:profileStart")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("drag:profileSlowMove")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("drag:profileSlowLookup")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("drag:profileSummary")));
    REQUIRE(!pageTreeQml.contains(QStringLiteral("property int _dragProfileStartedAtMs: 0")));
    REQUIRE(!pageTreeQml.contains(QStringLiteral("property int _dragProfileLastMoveAtMs: 0")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("drag:rowMousePressed")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("drag:rowMousePressAndHold")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("drag:desktopActiveChanged")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("drag:mobileActiveChanged")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("drag:releaseResolved")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("drag:movePageTo:start")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("drag:movePageTo:abort")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("drag:movePageTo:save")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("function verifyPendingDragMove(stage)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("drag:verify:")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("root.verifyPendingDragMove(\"afterSaveCall\")")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("root.verifyPendingDragMove(\"pagesChanged\")")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("root.verifyPendingDragMove(\"afterReload\")")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("DataStore.updatePageTreePlacements(updated)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("pageModel.setProperty(parentIndex, \"expanded\", true)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("drag:rowDropPage")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("drag:rootDropPage")));
    REQUIRE(!pageTreeQml.contains(QStringLiteral("drag:desktopCentroid")));
    REQUIRE(!pageTreeQml.contains(QStringLiteral("drag:mobileCentroid")));
}

TEST_CASE("QML: PageTree keeps cursor suffix stable", "[qml][pagetree][cursor]") {
    const auto pageTreeQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/PageTree.qml"));
    REQUIRE(!pageTreeQml.isEmpty());
    REQUIRE(pageTreeQml.contains(QStringLiteral("if (matches.length > 1) return qsTr(\" (%Ln cursors)\", \"\", matches.length)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("return qsTr(\" (cursor)\")")));
    REQUIRE(!pageTreeQml.contains(QStringLiteral("return \" (cursor \" + (block + 1) + \":\" + (pos + 1) + \")\"")));
}

TEST_CASE("QML: PageTree context menu exposes expand and collapse all actions", "[qml][pagetree][menu]") {
    const auto pageTreeQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/PageTree.qml"));
    REQUIRE(!pageTreeQml.isEmpty());
    REQUIRE(pageTreeQml.contains(QStringLiteral("function collapseAll()")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("function expandAll()")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("function refreshExpansionActions()")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("onAboutToShow: refreshExpansionActions()")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("enabled: pageContextMenu.canCollapseAll")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("enabled: pageContextMenu.canExpandAll")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("text: qsTr(\"Collapse all\")")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("text: qsTr(\"Expand all\")")));
}

TEST_CASE("QML: PageTree handles keyboard context menu key", "[qml][pagetree][menu][keyboard]") {
    const auto pageTreeQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/PageTree.qml"));
    REQUIRE(!pageTreeQml.isEmpty());

    REQUIRE(pageTreeQml.contains(QStringLiteral("function openContextMenuForCurrentRow()")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("event.key === Qt.Key_Menu")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("openContextMenuForCurrentRow()")));
}

TEST_CASE("QML: PageTree context menu exposes template creation actions", "[qml][pagetree][menu][template]") {
    const auto pageTreeQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/PageTree.qml"));
    REQUIRE(!pageTreeQml.isEmpty());
    REQUIRE(pageTreeQml.contains(QStringLiteral("property string templatesNotebookName: \"Templates\"")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("function createTemplateFromPage(pageId)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("function beginCreateSubpageFromTemplate(parentPageId)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("function createPageFromTemplate(parentId, notebookId, templatePageId, options)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("text: qsTr(\"Create Template from Page\")")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("text: qsTr(\"Create a Subpage from Template\")")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("dialogTitle: qsTr(\"Create a Subpage from Template\")")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("searchPlaceholderText: qsTr(\"Search templates...\")")));
}

TEST_CASE("QML: PagePickerDialog renders page icons when provided", "[qml][pagepicker][template]") {
    const auto dialogQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/PagePickerDialog.qml"));
    REQUIRE(!dialogQml.isEmpty());
    REQUIRE(dialogQml.contains(QStringLiteral("function pageIcon(page)")));
    REQUIRE(dialogQml.contains(QStringLiteral("page && page.icon")));
    REQUIRE(dialogQml.contains(QStringLiteral("text: root.pageIcon(modelData)")));
}

TEST_CASE("QML: PageTree notebook context menu does not reserve template action gap", "[qml][pagetree][menu][template][spacing]") {
    const auto pageTreeQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/PageTree.qml"));
    REQUIRE(!pageTreeQml.isEmpty());
    REQUIRE(pageTreeQml.contains(QStringLiteral("text: qsTr(\"Create Template from Page\")")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("text: qsTr(\"Create a Subpage from Template\")")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("visible: pageContextMenu.targetKind === \"page\"")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("height: visible ? implicitHeight : 0")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("MenuSeparator {\n                visible: pageContextMenu.targetKind === \"page\"\n                height: visible ? implicitHeight : 0")));
}

TEST_CASE("QML: PageTree supports shift/ctrl multi-select and bulk delete label", "[qml][pagetree][menu][selection]") {
    const auto pageTreeQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/PageTree.qml"));
    REQUIRE(!pageTreeQml.isEmpty());
    REQUIRE(pageTreeQml.contains(QStringLiteral("property var selectedNodeKeys: []")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("function selectRangeToIndex(rowIndex)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("function toggleSelectionAtIndex(rowIndex)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("if (mouse.modifiers & Qt.ShiftModifier)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("if (mouse.modifiers & Qt.ControlModifier)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("function deleteSelectedItems()")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("function selectedNotebookIdsForDelete()")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("? qsTr(\"Delete selected items\")")));
}
