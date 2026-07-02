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
    REQUIRE(pageTreeQml.contains(QStringLiteral("if (!root._cursorPageSet[pid]) return model.title || \"\"")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("return root.titleWithCursorSuffix(pid, model.title || \"\")")));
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
    REQUIRE(pageTreeQml.contains(QStringLiteral("const preserveKeyboardCurrent = pageList && pageList.activeFocus")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("pageList.currentIndex = -1")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("const snapshotKey = root.treeSnapshotKey(")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("if (snapshotKey !== root._lastTreeSnapshotKey) {")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("ScrollBar.vertical: ScrollBar {")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("active: pageTreeHoverHandler.hovered || pageList.moving || pageList.flicking")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("HoverHandler {")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("id: pageTreeHoverHandler")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("function jumpToTypeaheadMatch(rowIndex)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("function setTypeaheadViewportY(y, label)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("function minPageListContentY()")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("return pageList.originY !== undefined ? pageList.originY : 0")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("function clampPageListContentY(y)")));
    REQUIRE(!pageTreeQml.contains(QStringLiteral("pageList.positionViewAtBeginning()")));
    REQUIRE(!pageTreeQml.contains(QStringLiteral("pageList.positionViewAtEnd()")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("pageList.positionViewAtIndex(rowIndex, ListView.Contain)")));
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
    REQUIRE(pageTreeQml.contains(QStringLiteral("readonly property bool rowIsVisible: model.rowVisible")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("readonly property bool rowHasKids: model.hasChildren")));
}

TEST_CASE("QML: PageTree drag hotspot follows the active pointer", "[qml][pagetree][drag]") {
    const auto pageTreeQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/PageTree.qml"));
    REQUIRE(!pageTreeQml.isEmpty());

    REQUIRE(pageTreeQml.contains(QStringLiteral("property real _dragHotSpotX: 0")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("property real _dragHotSpotY: 0")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("property string _draggedPageId: \"\"")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("property string _dragSource: \"\"")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("property var _pendingDragVerification: null")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("Drag.hotSpot.x: root._dragActive ? root._dragHotSpotX : width / 2")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("Drag.hotSpot.y: root._dragActive ? root._dragHotSpotY : height / 2")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("root._dragHotSpotX = desktopDragHandler.centroid.position.x")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("root._dragHotSpotY = desktopDragHandler.centroid.position.y")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("const activeDraggedPageId = root._draggedPageId")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("mobileDragHandle.mapToItem(")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("rowBackground,")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("function pageListDropTargetAtScene(sceneX, sceneY)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("function finishPageDragFromScene(draggedPageId, sceneX, sceneY, source)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("root.finishPageDragFromScene(activeDraggedPageId, releaseSceneX, releaseSceneY, \"desktopRelease\")")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("root.finishPageDragFromScene(activeDraggedPageId, releaseSceneX, releaseSceneY, \"mobileRelease\")")));
    REQUIRE(!pageTreeQml.contains(QStringLiteral("Drag.hotSpot.x: width / 2")));
    REQUIRE(!pageTreeQml.contains(QStringLiteral("Drag.hotSpot.y: height / 2")));
}

TEST_CASE("QML: PageTree drag emits debug-ui diagnostics", "[qml][pagetree][drag]") {
    const auto pageTreeQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/PageTree.qml"));
    REQUIRE(!pageTreeQml.isEmpty());

    REQUIRE(pageTreeQml.contains(QStringLiteral("function dragDebugPayload(source, extra)")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("drag:rowMousePressed")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("drag:rowMousePressAndHold")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("drag:desktopActiveChanged")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("drag:desktopCentroid")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("drag:mobileActiveChanged")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("drag:mobileCentroid")));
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
}

TEST_CASE("QML: PageTree keeps cursor suffix stable", "[qml][pagetree][cursor]") {
    const auto pageTreeQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/PageTree.qml"));
    REQUIRE(!pageTreeQml.isEmpty());
    REQUIRE(pageTreeQml.contains(QStringLiteral("if (matches.length > 1) return \" (\" + matches.length + \" cursors)\"")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("return \" (cursor)\"")));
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
    REQUIRE(pageTreeQml.contains(QStringLiteral("text: \"Collapse all\"")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("text: \"Expand all\"")));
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
    REQUIRE(pageTreeQml.contains(QStringLiteral("text: \"Create Template from Page\"")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("text: \"Create a Subpage from Template\"")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("dialogTitle: \"Create a Subpage from Template\"")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("searchPlaceholderText: \"Search templates...\"")));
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
    REQUIRE(pageTreeQml.contains(QStringLiteral("text: \"Create Template from Page\"")));
    REQUIRE(pageTreeQml.contains(QStringLiteral("text: \"Create a Subpage from Template\"")));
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
    REQUIRE(pageTreeQml.contains(QStringLiteral("? \"Delete selected items\"")));
}
