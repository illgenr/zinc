#include <catch2/catch_test_macros.hpp>

#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickWindow>
#include <QStringList>
#include <QStyleHints>
#include <QTest>
#include <QUrl>
#include <QWheelEvent>
#include <cmath>
#include <memory>

#include "ui/qml_types.hpp"

namespace {

void registerTypesOnce() {
    static bool registered = false;
    if (registered) return;
    zinc::ui::registerQmlTypes();
    registered = true;
}

QString formatErrors(const QList<QQmlError>& errors) {
    QStringList lines;
    for (const auto& error : errors) lines.append(error.toString());
    return lines.join('\n');
}

// 150 root pages in a tree narrower than the window, so the list scrolls and has room to its right.
constexpr auto kHostQml =
    "import QtQuick\n"
    "import QtQuick.Controls\n"
    "import zinc\n"
    "ApplicationWindow {\n"
    "    width: 600\n"
    "    height: 320\n"
    "    visible: true\n"
    "    property var pageIds: []\n"
    "    property string childId: ''\n"
    "    function listItem() { return findList(pageTree) }\n"
    "    function findList(item) {\n"
    "        if (!item) return null\n"
    "        if (item.objectName === 'pageTree_list') return item\n"
    "        for (let i = 0; i < item.children.length; i++) {\n"
    "            const found = findList(item.children[i])\n"
    "            if (found) return found\n"
    "        }\n"
    "        return null\n"
    "    }\n"
    "    function rowCenter(pageId) {\n"
    "        const list = listItem()\n"
    "        const row = pageTree.listItemAtRow(pageTree.indexOfPageId(pageId))\n"
    "        if (!row) return Qt.point(-1, -1)\n"
    "        return row.mapToItem(null, 40, row.height / 2)\n"
    "    }\n"
    "    function scrollBy(dy) { const list = listItem(); list.contentY = list.contentY + dy }\n"
    "    function contentY() { return listItem().contentY }\n"
    "    function listSceneRect() { const l = listItem(); const p = l.mapToItem(null, 0, 0); return Qt.rect(p.x, p.y, l.width, l.height) }\n"
    "    function autoScrollSpeed(y, h) { return pageTree.autoScrollTargetVelocity(y, h) }\n"
    "    function autoScrollZone() { return pageTree._autoScrollZone }\n"
    "    function glowOpacity(edge) { const g = findNamed(pageTree, 'pageTree_autoScrollGlow' + edge); if (!g) return -1; const l = listItem(); const gp = g.mapToItem(null, 0, 0); const lp = l.mapToItem(null, 0, 0); const top = edge === 'Top' ? lp.y : lp.y + l.height - g.height; return Math.abs(gp.x - lp.x) < 1 && Math.abs(gp.y - top) < 1 && Math.abs(g.width - l.width) < 1 ? g.opacity : -1 }\n"
    "    function findNamed(item, name) {\n"
    "        if (!item) return null\n"
    "        if (item.objectName === name) return item\n"
    "        for (let i = 0; i < item.children.length; i++) {\n"
    "            const found = findNamed(item.children[i], name)\n"
    "            if (found) return found\n"
    "        }\n"
    "        return null\n"
    "    }\n"
    "    function dragActive() { return pageTree._dragActive }\n"
    "    function chipHotSpotInScene() {\n"
    "        const chip = findChip(pageTree)\n"
    "        return chip.mapToItem(null, pageTree._dragHotSpotX, pageTree._dragHotSpotY)\n"
    "    }\n"
    "    function chipVisible() { return findChip(pageTree).visible }\n"
    "    function findChip(item) {\n"
    "        if (!item) return null\n"
    "        if (item.objectName === 'pageTree_dragOverlayChip') return item\n"
    "        for (let i = 0; i < item.children.length; i++) {\n"
    "            const found = findChip(item.children[i])\n"
    "            if (found) return found\n"
    "        }\n"
    "        return null\n"
    "    }\n"
    "    function dropTargetPageId(x, y) { return pageTree.pageListDropTargetAtScene(x, y).pageId || '' }\n"
    "    function parentOf(pageId) { return DataStore.getPage(pageId).parentId || '' }\n"
    "    PageTree {\n"
    "        id: pageTree\n"
    "        objectName: 'pageTree'\n"
    "        width: 300\n"
    "        height: parent.height\n"
    "        showNewPageButton: false\n"
    "        showNewNotebookButton: false\n"
    "        showSortButton: false\n"
    "        Component.onCompleted: {\n"
    "            DataStore.resetDatabase()\n"
    "            const ids = []\n"
    "            for (let i = 0; i < 150; i++) {\n"
    "                ids.push(DataStore.createPage('Page ' + (i < 10 ? '00' : (i < 100 ? '0' : '')) + i, '', '', 0, i))\n"
    "            }\n"
    "            pageIds = ids\n"
    "            childId = DataStore.createPage('Child', ids[0], DataStore.getPage(ids[0]).notebookId, 1, 0)\n"
    "            loadPagesFromStorage()\n"
    "        }\n"
    "    }\n"
    "}\n";

struct Host {
    QQmlEngine engine;
    std::unique_ptr<QObject> root;
    QQuickWindow* window = nullptr;

    QVariant call(const char* method, const QVariantList& args = {}) {
        QVariant result;
        bool ok = false;
        switch (args.size()) {
            case 0:
                ok = QMetaObject::invokeMethod(root.get(), method, Q_RETURN_ARG(QVariant, result));
                break;
            case 1:
                ok = QMetaObject::invokeMethod(root.get(), method, Q_RETURN_ARG(QVariant, result),
                                               Q_ARG(QVariant, args[0]));
                break;
            default:
                ok = QMetaObject::invokeMethod(root.get(), method, Q_RETURN_ARG(QVariant, result),
                                               Q_ARG(QVariant, args[0]), Q_ARG(QVariant, args[1]));
                break;
        }
        REQUIRE(ok);
        return result;
    }

    QString pageId(int index) { return root->property("pageIds").toList().at(index).toString(); }

    QPoint rowCenter(const QString& id) { return call("rowCenter", {id}).toPointF().toPoint(); }

    // Press on a row and move far enough to start the DragHandler.
    void startDrag(const QPoint& start) {
        QTest::mouseMove(window, start);
        // Keep an earlier press from turning this one into a double-click.
        QTest::qWait(QGuiApplication::styleHints()->mouseDoubleClickInterval() + 50);
        QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, start);
        for (int step = 1; step <= 12 && !call("dragActive").toBool(); ++step) {
            QTest::mouseMove(window, start + QPoint(0, step * 4));
            QTest::qWait(20);
        }
        REQUIRE(call("dragActive").toBool());
    }

    void moveTo(const QPoint& pos) {
        QTest::mouseMove(window, pos);
        QTest::qWait(40);
    }

    void wheel(const QPoint& pos, int angleDeltaY) {
        QWheelEvent event(QPointF(pos), QPointF(window->mapToGlobal(pos)), QPoint(), QPoint(0, angleDeltaY),
                          Qt::LeftButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QGuiApplication::sendEvent(window, &event);
        QTest::qWait(60);
    }

    void requireChipUnderCursor(const QPoint& cursor) {
        REQUIRE(call("chipVisible").toBool());
        const auto hotSpot = call("chipHotSpotInScene").toPointF();
        CHECK(std::abs(hotSpot.x() - cursor.x()) <= 1.0);
        CHECK(std::abs(hotSpot.y() - cursor.y()) <= 1.0);
    }
};

std::unique_ptr<Host> createHost() {
    registerTypesOnce();
    auto host = std::make_unique<Host>();
    QQmlComponent component(&host->engine);
    component.setData(QByteArray(kHostQml), QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeDragHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());
    host->root.reset(component.create());
    REQUIRE(host->root);
    host->window = qobject_cast<QQuickWindow*>(host->root.get());
    REQUIRE(host->window);
    host->window->show();
    REQUIRE(QTest::qWaitForWindowExposed(host->window));
    QTest::qWait(80);
    return host;
}

} // namespace

TEST_CASE("QML: PageTree drag chip stays under the cursor while moving and wheel scrolling",
          "[qml][pagetree][drag]") {
    auto host = createHost();
    const auto dragged = host->pageId(1);
    const auto start = host->rowCenter(dragged);
    REQUIRE(start.x() >= 0);

    host->startDrag(start);
    const QPoint cursor(start.x() + 20, start.y() + 90);
    host->moveTo(cursor);
    host->requireChipUnderCursor(cursor);

    // Scrolling beneath a stationary pointer keeps the chip put and retargets the drop.
    const auto contentBefore = host->call("contentY").toReal();
    host->wheel(cursor, -360);
    REQUIRE(host->call("contentY").toReal() > contentBefore + 100);
    host->requireChipUnderCursor(cursor);

    const auto targetId = host->call("dropTargetPageId", {cursor.x(), cursor.y()}).toString();
    REQUIRE_FALSE(targetId.isEmpty());
    REQUIRE(targetId != dragged);

    QTest::mouseRelease(host->window, Qt::LeftButton, Qt::NoModifier, cursor);
    QTest::qWait(80);
    REQUIRE_FALSE(host->call("dragActive").toBool());
    REQUIRE(host->call("parentOf", {dragged}).toString() == targetId);
}

TEST_CASE("QML: PageTree drag released outside the tree leaves the page in place",
          "[qml][pagetree][drag]") {
    auto host = createHost();
    const auto dragged = host->root->property("childId").toString();
    const auto parentId = host->pageId(0);
    REQUIRE(host->call("parentOf", {dragged}).toString() == parentId);
    const auto start = host->rowCenter(dragged);
    REQUIRE(start.x() >= 0);

    host->startDrag(start);
    const QPoint outside(450, start.y() + 60);
    host->moveTo(outside);
    host->requireChipUnderCursor(outside);

    QTest::mouseRelease(host->window, Qt::LeftButton, Qt::NoModifier, outside);
    QTest::qWait(80);
    REQUIRE_FALSE(host->call("dragActive").toBool());
    REQUIRE(host->call("parentOf", {dragged}).toString() == parentId);
}

TEST_CASE("QML: PageTree drag survives scrolling the source row far out of view",
          "[qml][pagetree][drag]") {
    auto host = createHost();
    const auto dragged = host->pageId(1);
    const auto start = host->rowCenter(dragged);
    REQUIRE(start.x() >= 0);

    host->startDrag(start);
    const QPoint cursor(start.x() + 20, start.y() + 120);
    host->moveTo(cursor);

    const auto contentBefore = host->call("contentY").toReal();
    for (int i = 0; i < 12; ++i) host->wheel(cursor, -360);
    REQUIRE(host->call("contentY").toReal() > contentBefore + 3500);
    REQUIRE(host->call("dragActive").toBool());
    host->requireChipUnderCursor(cursor);

    const auto targetId = host->call("dropTargetPageId", {cursor.x(), cursor.y()}).toString();
    REQUIRE_FALSE(targetId.isEmpty());
    QTest::mouseRelease(host->window, Qt::LeftButton, Qt::NoModifier, cursor);
    QTest::qWait(80);
    REQUIRE_FALSE(host->call("dragActive").toBool());
    REQUIRE(host->call("parentOf", {dragged}).toString() == targetId);
}

TEST_CASE("QML: PageTree drag auto-scroll speed ramps up toward the list edges",
          "[qml][pagetree][drag][autoscroll]") {
    auto host = createHost();
    const double height = 300.0;
    const double zone = host->call("autoScrollZone").toReal();
    REQUIRE(zone > 0);
    const auto speed = [&](double y) { return host->call("autoScrollSpeed", {y, height}).toReal(); };

    CHECK(speed(height / 2) == 0.0);
    CHECK(speed(zone + 1) == 0.0);
    CHECK(speed(height - zone - 1) == 0.0);

    // Upward near the top, downward near the bottom, faster the closer the pointer gets.
    CHECK(speed(zone * 0.75) < 0.0);
    CHECK(speed(zone * 0.25) < speed(zone * 0.75));
    CHECK(speed(0) < speed(zone * 0.25));
    CHECK(speed(height - zone * 0.75) > 0.0);
    CHECK(speed(height - zone * 0.25) > speed(height - zone * 0.75));
    CHECK(speed(height) > speed(height - zone * 0.25));

    // Past the edge it holds at full speed rather than growing without bound.
    CHECK(speed(-200) == speed(-1));
    CHECK(speed(height + 200) == speed(height + 1));
    CHECK(speed(-1) == -speed(height + 1));
}

TEST_CASE("QML: PageTree drag auto-scrolls near the edges and stops in the middle",
          "[qml][pagetree][drag][autoscroll]") {
    auto host = createHost();
    const auto dragged = host->pageId(1);
    const auto start = host->rowCenter(dragged);
    REQUIRE(start.x() >= 0);
    host->startDrag(start);

    const auto list = host->call("listSceneRect").toRectF();
    const double zone = host->call("autoScrollZone").toReal();
    const int x = start.x() + 20;
    const auto scrolledOver = [&](const QPoint& pos, int ms) {
        host->moveTo(pos);
        const auto before = host->call("contentY").toReal();
        QTest::qWait(ms);
        return host->call("contentY").toReal() - before;
    };

    // Deep in the bottom zone scrolls faster than at its inner boundary.
    const QPoint shallowBottom(x, static_cast<int>(list.bottom() - zone * 0.7));
    const QPoint deepBottom(x, static_cast<int>(list.bottom() - 3));
    const auto shallow = scrolledOver(shallowBottom, 300);
    const auto deep = scrolledOver(deepBottom, 300);
    CHECK(shallow > 0.0);
    CHECK(deep > shallow * 1.5);
    // The edge being scrolled toward glows over the list; the other stays dark.
    CHECK(host->call("glowOpacity", {QStringLiteral("Bottom")}).toReal() > 0.5);
    CHECK(host->call("glowOpacity", {QStringLiteral("Top")}).toReal() == 0.0);

    // Back in the middle the list glides to a stop.
    const QPoint middle(x, static_cast<int>(list.center().y()));
    host->moveTo(middle);
    QTest::qWait(250);
    CHECK(scrolledOver(middle, 200) == 0.0);

    // Near the top it scrolls back up.
    CHECK(scrolledOver(QPoint(x, static_cast<int>(list.top() + 3)), 300) < 0.0);

    QTest::mouseRelease(host->window, Qt::LeftButton, Qt::NoModifier, middle);
    QTest::qWait(60);
    REQUIRE_FALSE(host->call("dragActive").toBool());
}
