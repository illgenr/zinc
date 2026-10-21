#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickWindow>
#include <QColor>
#include <QFile>
#include <QStringList>
#include <QTest>
#include <QUrl>
#include <cmath>
#include <chrono>
#include <memory>

#include "ui/qml_types.hpp"

namespace {

// The tree list shows only visible rows (VisibleRowsProxyModel); these map PageTreeModel rows
// to its view indices and count the rows it hides.
int treeRowToListRow(QObject* pageList, int treeRow) {
    auto* rows = pageList->property("model").value<QObject*>();
    int viewIndex = -1;
    QMetaObject::invokeMethod(rows, "mapFromSourceRow", Q_RETURN_ARG(int, viewIndex), Q_ARG(int, treeRow));
    return viewIndex;
}

int treeRowCount(QObject* pageList) {
    auto* rows = pageList->property("model").value<QObject*>();
    auto* tree = rows ? rows->property("sourceModel").value<QObject*>() : nullptr;
    return tree ? tree->property("count").toInt() : -1;
}

void registerTypesOnce() {
    static bool registered = false;
    if (registered) {
        return;
    }
    zinc::ui::registerQmlTypes();
    registered = true;
}

QString formatErrors(const QList<QQmlError>& errors) {
    QStringList lines;
    lines.reserve(errors.size());
    for (const auto& error : errors) {
        lines.append(error.toString());
    }
    return lines.join('\n');
}

QQuickWindow* requireWindow(QObject* root) {
    auto* window = qobject_cast<QQuickWindow*>(root);
    REQUIRE(window);
    return window;
}

template <typename Predicate>
bool waitUntil(Predicate&& predicate, int timeoutMs = 1500) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        if (predicate()) {
            return true;
        }
        QTest::qWait(10);
    }
    return predicate();
}

QObject* findOrNull(QObject* root, const char* objectName) {
    if (!root) return nullptr;
    return root->findChild<QObject*>(QString::fromLatin1(objectName));
}

QQuickItem* requireItem(QObject* root, const QString& objectName) {
    auto* item = root ? root->findChild<QQuickItem*>(objectName) : nullptr;
    REQUIRE(item);
    return item;
}

QPoint centerPointInWindow(QQuickItem* item) {
    const auto center = item->mapToScene(QPointF(item->width() * 0.5, item->height() * 0.5));
    return QPoint(static_cast<int>(std::lround(center.x())), static_cast<int>(std::lround(center.y())));
}

qreal maxContentY(QObject* pageList) {
    const qreal contentHeight = pageList->property("contentHeight").toReal();
    const qreal height = pageList->property("height").toReal();
    return std::max<qreal>(0.0, contentHeight - height);
}

} // namespace

TEST_CASE("QML: Collapsed descendants do not create row controls", "[qml][pagetree][layout][performance]") {
    registerTypesOnce();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import zinc
        Window {
            width: 500
            height: 600
            visible: true
            PageTree {
                id: tree
                objectName: "tree"
                anchors.fill: parent
            }
            function populate() {
                const pages = []
                for (let i = 0; i < 100; ++i)
                    pages.push({ pageId: "child-" + i, notebookId: "test-notebook", title: "Child " + i })
                tree.rebuildModel(pages, [{ notebookId: "test-notebook", name: "Test" }],
                                  { "notebook:test-notebook": false })
            }
        }
    )", QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/CollapsedRowControls.qml")));
    std::unique_ptr<QObject> root(component.create());
    INFO(formatErrors(component.errors()).toStdString());
    REQUIRE(root);
    QTest::qWait(50);
    REQUIRE(QMetaObject::invokeMethod(root.get(), "populate"));
    auto* tree = findOrNull(root.get(), "tree");
    auto* list = findOrNull(tree, "tree_list");
    REQUIRE(list);
    REQUIRE(waitUntil([&]() { return treeRowCount(list) == 101; }));
    const auto rowAt = [&](int index) {
        QQuickItem* row = nullptr;
        QMetaObject::invokeMethod(list, "forceLayout");
        QMetaObject::invokeMethod(list, "itemAtIndex", Q_RETURN_ARG(QQuickItem*, row), Q_ARG(int, index));
        return row;
    };
    // Only the notebook row reaches the list; its hidden children get no delegate at all.
    REQUIRE(waitUntil([&]() { return list->property("count").toInt() == 1; }));
    CHECK(rowAt(1) == nullptr);

    REQUIRE(QMetaObject::invokeMethod(tree, "setExpandedAtIndex", Q_ARG(QVariant, 0), Q_ARG(QVariant, true)));
    REQUIRE(waitUntil([&]() { return list->property("count").toInt() == 101; }));
    REQUIRE(waitUntil([&]() { return rowAt(1) && rowAt(1)->height() > 0; }));
    CHECK_FALSE(rowAt(1)->childItems().isEmpty());

    REQUIRE(QMetaObject::invokeMethod(tree, "setExpandedAtIndex", Q_ARG(QVariant, 0), Q_ARG(QVariant, false)));
    REQUIRE(waitUntil([&]() { return list->property("count").toInt() == 1; }));
    CHECK(rowAt(1) == nullptr);
}

TEST_CASE("QML: Collapsing a notebook does not leave blank spacing rows", "[qml][pagetree][notebook][layout]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 800\n"
        "    height: 1200\n"
        "    visible: true\n"
        "    property string firstNotebookId: \"\"\n"
        "    property string secondNotebookId: \"\"\n"
        "    PageTree {\n"
        "        id: pageTree\n"
        "        objectName: \"pageTree\"\n"
        "        anchors.fill: parent\n"
        "        Component.onCompleted: {\n"
        "            if (DataStore) DataStore.resetDatabase()\n"
        "            resetToDefaults()\n"
        "            Qt.callLater(() => {\n"
        "                const nbs = DataStore ? DataStore.getAllNotebooks() : []\n"
        "                for (let i = 0; i < nbs.length; i++) {\n"
        "                    if (nbs[i].name === \"My Notebook\") firstNotebookId = nbs[i].notebookId\n"
        "                }\n"
        "                if (DataStore) secondNotebookId = DataStore.createNotebook(\"Second Notebook\")\n"
        "            })\n"
        "        }\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeCollapseSpacingHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(50);

    auto* pageTree = findOrNull(root.get(), "pageTree");
    REQUIRE(pageTree);

    REQUIRE(waitUntil([&]() {
        return !root->property("firstNotebookId").toString().isEmpty()
            && !root->property("secondNotebookId").toString().isEmpty();
    }));
    const auto firstId = root->property("firstNotebookId").toString();
    const auto secondId = root->property("secondNotebookId").toString();

    int firstIndex = -1;
    int secondIndex = -1;
    REQUIRE(waitUntil([&]() {
        QVariant firstIndexVar;
        QVariant secondIndexVar;
        const bool gotFirst = QMetaObject::invokeMethod(pageTree,
            "indexOfNotebookId",
            Q_RETURN_ARG(QVariant, firstIndexVar),
            Q_ARG(QVariant, firstId));
        const bool gotSecond = QMetaObject::invokeMethod(pageTree,
            "indexOfNotebookId",
            Q_RETURN_ARG(QVariant, secondIndexVar),
            Q_ARG(QVariant, secondId));
        if (!gotFirst || !gotSecond) {
            return false;
        }
        firstIndex = firstIndexVar.toInt();
        secondIndex = secondIndexVar.toInt();
        return firstIndex >= 0 && secondIndex >= 0;
    }));

    REQUIRE(firstIndex >= 0);
    REQUIRE(secondIndex >= 0);
    REQUIRE(firstIndex < secondIndex);

    auto* pageList = findOrNull(pageTree, "pageTree_list");
    REQUIRE(pageList);

    // Normalize expansion state, then collapse the first notebook and wait for the second notebook row
    // to "snap" directly below it.
    REQUIRE(QMetaObject::invokeMethod(pageTree,
        "setExpandedAtIndex",
        Q_ARG(QVariant, firstIndex),
        Q_ARG(QVariant, true)));

    REQUIRE(QMetaObject::invokeMethod(pageTree,
        "setExpandedAtIndex",
        Q_ARG(QVariant, firstIndex),
        Q_ARG(QVariant, false)));

    QQuickItem* firstRow = nullptr;
    QQuickItem* secondRow = nullptr;
    REQUIRE(waitUntil([&]() {
        if (pageList) {
            // Force creation of delegates for the indices we care about.
            QMetaObject::invokeMethod(pageList, "positionViewAtIndex", Q_ARG(int, treeRowToListRow(pageList, firstIndex)), Q_ARG(int, 3));
            QMetaObject::invokeMethod(pageList, "positionViewAtIndex", Q_ARG(int, treeRowToListRow(pageList, secondIndex)), Q_ARG(int, 3));
            QMetaObject::invokeMethod(pageList, "forceLayout");
        }
        if (!QMetaObject::invokeMethod(pageList, "itemAtIndex", Q_RETURN_ARG(QQuickItem*, firstRow), Q_ARG(int, treeRowToListRow(pageList, firstIndex)))) {
            return false;
        }
        if (!QMetaObject::invokeMethod(pageList, "itemAtIndex", Q_RETURN_ARG(QQuickItem*, secondRow), Q_ARG(int, treeRowToListRow(pageList, secondIndex)))) {
            return false;
        }
        return firstRow && secondRow;
    }));

    const bool snapped = waitUntil([&]() {
        if (pageList) {
            QMetaObject::invokeMethod(pageList, "forceLayout");
        }
        const qreal delta = secondRow->y() - (firstRow->y() + firstRow->height());
        return std::abs(delta) <= 0.5;
    });

    const qreal finalDelta = secondRow->y() - (firstRow->y() + firstRow->height());
    CAPTURE(pageList->property("spacing").toInt());
    CAPTURE(firstIndex, secondIndex);
    CAPTURE(firstRow->y(), firstRow->height());
    CAPTURE(secondRow->y(), secondRow->height());
    CAPTURE(firstRow->property("rowHeight").toInt(), firstRow->property("rowGap").toInt());
    CAPTURE(secondRow->property("rowHeight").toInt(), secondRow->property("rowGap").toInt());
    CAPTURE(finalDelta);
    REQUIRE(snapped);
}

TEST_CASE("QML: PageTree add page preserves collapsed state and avoids snapping to list bottom", "[qml][pagetree][notebook][scroll]") {
    if (qEnvironmentVariable("QT_QPA_PLATFORM") == QStringLiteral("offscreen")) {
        SKIP("ListView contentHeight is backend-dependent in offscreen mode");
    }
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 520\n"
        "    height: 460\n"
        "    visible: true\n"
        "    property string notebookId: \"\"\n"
        "    property string childPageId: \"\"\n"
        "    PageTree {\n"
        "        id: pageTree\n"
        "        objectName: \"pageTree\"\n"
        "        anchors.fill: parent\n"
        "        showNewPageButton: false\n"
        "        showNewNotebookButton: false\n"
        "        showSortButton: false\n"
        "        Component.onCompleted: {\n"
        "            GeneralPreferences.jumpToNewPageOnCreate = false\n"
        "            if (DataStore) DataStore.resetDatabase()\n"
        "            resetToDefaults()\n"
        "            if (DataStore) notebookId = DataStore.createNotebook(\"Scroll Notebook\")\n"
        "            const parentId = createPageWithNotebook(\"\", notebookId, { selectAfterCreate: false })\n"
        "            updatePageTitle(parentId, \"Parent\")\n"
        "            childPageId = createPage(parentId, { selectAfterCreate: false })\n"
        "            updatePageTitle(childPageId, \"Child\")\n"
        "            for (let i = 0; i < 90; i++) {\n"
        "                const id = createPage(\"\", { selectAfterCreate: false })\n"
        "                updatePageTitle(id, \"Loose \" + i)\n"
        "            }\n"
        "            loadPagesFromStorage()\n"
        "        }\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeAddPreserveStateHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(80);

    auto* pageTree = findOrNull(root.get(), "pageTree");
    REQUIRE(pageTree);
    auto* pageList = findOrNull(pageTree, "pageTree_list");
    REQUIRE(pageList);

    REQUIRE(waitUntil([&]() {
        return !root->property("notebookId").toString().isEmpty()
            && !root->property("childPageId").toString().isEmpty();
    }));
    REQUIRE(waitUntil([&]() {
        return pageList->property("contentHeight").toReal() > pageList->property("height").toReal() + 60.0;
    }, 8000));

    const auto notebookId = root->property("notebookId").toString();
    const auto childPageId = root->property("childPageId").toString();

    QVariant notebookIndexVar;
    REQUIRE(QMetaObject::invokeMethod(pageTree,
        "indexOfNotebookId",
        Q_RETURN_ARG(QVariant, notebookIndexVar),
        Q_ARG(QVariant, notebookId)));
    const int notebookIndex = notebookIndexVar.toInt();
    REQUIRE(notebookIndex >= 0);

    QVariant hasChildrenVar;
    REQUIRE(QMetaObject::invokeMethod(pageTree,
        "hasChildrenAtIndex",
        Q_RETURN_ARG(QVariant, hasChildrenVar),
        Q_ARG(QVariant, notebookIndex)));
    REQUIRE(hasChildrenVar.toBool());

    REQUIRE(QMetaObject::invokeMethod(pageTree,
        "toggleExpandedAtIndex",
        Q_ARG(QVariant, notebookIndex)));

    QVariant childIndexVar;
    REQUIRE(QMetaObject::invokeMethod(pageTree,
        "indexOfPageId",
        Q_RETURN_ARG(QVariant, childIndexVar),
        Q_ARG(QVariant, childPageId)));
    const int childIndex = childIndexVar.toInt();
    REQUIRE(childIndex >= 0);

    QVariant childVisibleBeforeVar;
    REQUIRE(QMetaObject::invokeMethod(pageTree,
        "rowVisible",
        Q_RETURN_ARG(QVariant, childVisibleBeforeVar),
        Q_ARG(QVariant, childIndex)));
    REQUIRE(childVisibleBeforeVar.toBool() == false);

    REQUIRE(waitUntil([&]() {
        const qreal maxY = maxContentY(pageList);
        const qreal target = std::max<qreal>(0.0, std::min(maxY, maxY * 0.5));
        pageList->setProperty("contentY", target);
        return pageList->property("contentY").toReal() > 40.0;
    }));
    const qreal startY = pageList->property("contentY").toReal();

    QVariant pagesBeforeVariant;
    REQUIRE(QMetaObject::invokeMethod(pageTree, "getAllPages", Q_RETURN_ARG(QVariant, pagesBeforeVariant)));
    const int beforeCount = pagesBeforeVariant.toList().size();

    QVariant newPageIdVar;
    QVariantMap options;
    REQUIRE(QMetaObject::invokeMethod(pageTree,
        "createPageWithNotebook",
        Q_RETURN_ARG(QVariant, newPageIdVar),
        Q_ARG(QVariant, QVariant(QStringLiteral(""))),
        Q_ARG(QVariant, QVariant(notebookId)),
        Q_ARG(QVariant, QVariant(options))));
    const QString newPageId = newPageIdVar.toString();
    REQUIRE(!newPageId.isEmpty());

    REQUIRE(waitUntil([&]() {
        QVariant pagesAfterVariant;
        const bool ok = QMetaObject::invokeMethod(pageTree, "getAllPages", Q_RETURN_ARG(QVariant, pagesAfterVariant));
        return ok && pagesAfterVariant.toList().size() == beforeCount + 1;
    }));
    QTest::qWait(60);

    QVariant childVisibleAfterVar;
    REQUIRE(QMetaObject::invokeMethod(pageTree,
        "rowVisible",
        Q_RETURN_ARG(QVariant, childVisibleAfterVar),
        Q_ARG(QVariant, childIndex)));
    const qreal finalY = pageList->property("contentY").toReal();
    const qreal finalGap = std::max<qreal>(0.0, maxContentY(pageList) - finalY);

    CAPTURE(startY, finalY, finalGap, maxContentY(pageList));
    REQUIRE(childVisibleAfterVar.toBool() == false);
    REQUIRE(finalGap >= 40.0);
}

TEST_CASE("QML: PageTree create+rename flow preserves collapsed state and avoids snapping to list bottom", "[qml][pagetree][notebook][scroll][slash]") {
    if (qEnvironmentVariable("QT_QPA_PLATFORM") == QStringLiteral("offscreen")) {
        SKIP("ListView contentHeight is backend-dependent in offscreen mode");
    }
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 520\n"
        "    height: 460\n"
        "    visible: true\n"
        "    property string notebookId: \"\"\n"
        "    property string childPageId: \"\"\n"
        "    PageTree {\n"
        "        id: pageTree\n"
        "        objectName: \"pageTree\"\n"
        "        anchors.fill: parent\n"
        "        showNewPageButton: false\n"
        "        showNewNotebookButton: false\n"
        "        showSortButton: false\n"
        "        Component.onCompleted: {\n"
        "            GeneralPreferences.jumpToNewPageOnCreate = false\n"
        "            if (DataStore) DataStore.resetDatabase()\n"
        "            resetToDefaults()\n"
        "            if (DataStore) notebookId = DataStore.createNotebook(\"Slash Notebook\")\n"
        "            const parentId = createPageWithNotebook(\"\", notebookId, { selectAfterCreate: false })\n"
        "            updatePageTitle(parentId, \"Parent\")\n"
        "            childPageId = createPage(parentId, { selectAfterCreate: false })\n"
        "            updatePageTitle(childPageId, \"Child\")\n"
        "            for (let i = 0; i < 90; i++) {\n"
        "                const id = createPage(\"\", { selectAfterCreate: false })\n"
        "                updatePageTitle(id, \"Loose \" + i)\n"
        "            }\n"
        "            loadPagesFromStorage()\n"
        "        }\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeCreateRenamePreserveStateHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(80);

    auto* pageTree = findOrNull(root.get(), "pageTree");
    REQUIRE(pageTree);
    auto* pageList = findOrNull(pageTree, "pageTree_list");
    REQUIRE(pageList);

    REQUIRE(waitUntil([&]() {
        return !root->property("notebookId").toString().isEmpty()
            && !root->property("childPageId").toString().isEmpty();
    }));
    REQUIRE(waitUntil([&]() {
        return pageList->property("contentHeight").toReal() > pageList->property("height").toReal() + 60.0;
    }, 8000));

    const auto notebookId = root->property("notebookId").toString();
    const auto childPageId = root->property("childPageId").toString();

    QVariant notebookIndexVar;
    REQUIRE(QMetaObject::invokeMethod(pageTree,
        "indexOfNotebookId",
        Q_RETURN_ARG(QVariant, notebookIndexVar),
        Q_ARG(QVariant, notebookId)));
    const int notebookIndex = notebookIndexVar.toInt();
    REQUIRE(notebookIndex >= 0);

    REQUIRE(QMetaObject::invokeMethod(pageTree,
        "toggleExpandedAtIndex",
        Q_ARG(QVariant, notebookIndex)));

    QVariant childIndexVar;
    REQUIRE(QMetaObject::invokeMethod(pageTree,
        "indexOfPageId",
        Q_RETURN_ARG(QVariant, childIndexVar),
        Q_ARG(QVariant, childPageId)));
    const int childIndex = childIndexVar.toInt();
    REQUIRE(childIndex >= 0);

    QVariant childVisibleBeforeVar;
    REQUIRE(QMetaObject::invokeMethod(pageTree,
        "rowVisible",
        Q_RETURN_ARG(QVariant, childVisibleBeforeVar),
        Q_ARG(QVariant, childIndex)));
    REQUIRE(childVisibleBeforeVar.toBool() == false);

    REQUIRE(waitUntil([&]() {
        const qreal maxY = maxContentY(pageList);
        const qreal target = std::max<qreal>(0.0, std::min(maxY, maxY * 0.5));
        pageList->setProperty("contentY", target);
        return pageList->property("contentY").toReal() > 40.0;
    }));
    const qreal startY = pageList->property("contentY").toReal();

    QVariant createdPageIdVar;
    QVariantMap options;
    options.insert(QStringLiteral("selectAfterCreate"), false);
    REQUIRE(QMetaObject::invokeMethod(pageTree,
        "createPage",
        Q_RETURN_ARG(QVariant, createdPageIdVar),
        Q_ARG(QVariant, QVariant(QStringLiteral(""))),
        Q_ARG(QVariant, QVariant(options))));
    const auto createdPageId = createdPageIdVar.toString();
    REQUIRE(!createdPageId.isEmpty());

    REQUIRE(QMetaObject::invokeMethod(pageTree,
        "updatePageTitle",
        Q_ARG(QVariant, QVariant(createdPageId)),
        Q_ARG(QVariant, QVariant(QStringLiteral("Slash created page")))));

    QTest::qWait(80);

    QVariant childVisibleAfterVar;
    REQUIRE(QMetaObject::invokeMethod(pageTree,
        "rowVisible",
        Q_RETURN_ARG(QVariant, childVisibleAfterVar),
        Q_ARG(QVariant, childIndex)));
    const qreal finalY = pageList->property("contentY").toReal();
    const qreal finalGap = std::max<qreal>(0.0, maxContentY(pageList) - finalY);

    CAPTURE(startY, finalY, finalGap, maxContentY(pageList));
    REQUIRE(childVisibleAfterVar.toBool() == false);
    REQUIRE(finalGap >= 40.0);
}

TEST_CASE("QML: PageTree rename clamps viewport when content shrinks", "[qml][pagetree][scroll][rename]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 520\n"
        "    height: 460\n"
        "    visible: true\n"
        "    property string tailPageId: \"\"\n"
        "    PageTree {\n"
        "        id: pageTree\n"
        "        objectName: \"pageTree\"\n"
        "        anchors.fill: parent\n"
        "        showNewPageButton: false\n"
        "        showNewNotebookButton: false\n"
        "        showSortButton: false\n"
        "        sortMode: \"alphabetical\"\n"
        "        Component.onCompleted: {\n"
        "            GeneralPreferences.jumpToNewPageOnCreate = false\n"
        "            if (DataStore) DataStore.resetDatabase()\n"
        "            const notebookId = DataStore ? DataStore.createNotebook(\"Rename Scroll\") : \"\"\n"
        "            for (let i = 0; i < 80; i++) {\n"
        "                const suffix = i < 10 ? (\"0\" + i) : (\"\" + i)\n"
        "                const id = createPageWithNotebook(\"\", notebookId, {\n"
        "                    selectAfterCreate: false,\n"
        "                    initialTitle: \"Page \" + suffix\n"
        "                })\n"
        "                if (i === 79) tailPageId = id\n"
        "            }\n"
        "            loadPagesFromStorage()\n"
        "        }\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeRenameViewportClampHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(80);

    auto* pageTree = findOrNull(root.get(), "pageTree");
    REQUIRE(pageTree);
    auto* pageList = findOrNull(pageTree, "pageTree_list");
    REQUIRE(pageList);

    REQUIRE(waitUntil([&]() {
        return !root->property("tailPageId").toString().isEmpty();
    }));
    REQUIRE(waitUntil([&]() {
        return pageList->property("contentHeight").toReal() > pageList->property("height").toReal() + 300.0;
    }));

    REQUIRE(waitUntil([&]() {
        const qreal initialMax = maxContentY(pageList);
        const qreal target = std::max<qreal>(80.0, std::min(initialMax * 0.3, initialMax - 400.0));
        pageList->setProperty("contentY", target);
        return pageList->property("contentY").toReal() >= target - 0.5;
    }));

    const QString tailPageId = root->property("tailPageId").toString();
    const qreal startY = pageList->property("contentY").toReal();

    REQUIRE(QMetaObject::invokeMethod(pageTree,
        "updatePageTitle",
        Q_ARG(QVariant, QVariant(tailPageId)),
        Q_ARG(QVariant, QVariant(QStringLiteral("AAA Renamed To Top")))));

    REQUIRE(waitUntil([&]() {
        const qreal y = pageList->property("contentY").toReal();
        return y <= maxContentY(pageList) + 0.5;
    }));

    const qreal finalY = pageList->property("contentY").toReal();
    const qreal finalMax = maxContentY(pageList);
    CAPTURE(startY, finalY, finalMax);
    REQUIRE(finalY <= finalMax + 0.5);
}

TEST_CASE("QML: PageTree delete clamps viewport when content shrinks", "[qml][pagetree][scroll][delete]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 520\n"
        "    height: 460\n"
        "    visible: true\n"
        "    property string parentPageId: \"\"\n"
        "    PageTree {\n"
        "        id: pageTree\n"
        "        objectName: \"pageTree\"\n"
        "        anchors.fill: parent\n"
        "        showNewPageButton: false\n"
        "        showNewNotebookButton: false\n"
        "        showSortButton: false\n"
        "        Component.onCompleted: {\n"
        "            GeneralPreferences.jumpToNewPageOnCreate = false\n"
        "            if (DataStore) DataStore.resetDatabase()\n"
        "            const notebookId = DataStore ? DataStore.createNotebook(\"Delete Scroll\") : \"\"\n"
        "            parentPageId = createPageWithNotebook(\"\", notebookId, {\n"
        "                selectAfterCreate: false,\n"
        "                initialTitle: \"Parent\"\n"
        "            })\n"
        "            for (let i = 0; i < 50; i++) {\n"
        "                createPage(parentPageId, {\n"
        "                    selectAfterCreate: false,\n"
        "                    initialTitle: \"Child \" + i\n"
        "                })\n"
        "            }\n"
        "            for (let i = 0; i < 60; i++) {\n"
        "                createPage(\"\", {\n"
        "                    selectAfterCreate: false,\n"
        "                    initialTitle: \"Loose \" + i\n"
        "                })\n"
        "            }\n"
        "            loadPagesFromStorage()\n"
        "        }\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeDeleteViewportClampHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(80);

    auto* pageTree = findOrNull(root.get(), "pageTree");
    REQUIRE(pageTree);
    auto* pageList = findOrNull(pageTree, "pageTree_list");
    REQUIRE(pageList);

    REQUIRE(waitUntil([&]() {
        return !root->property("parentPageId").toString().isEmpty();
    }));
    REQUIRE(waitUntil([&]() {
        return pageList->property("contentHeight").toReal() > pageList->property("height").toReal() + 500.0;
    }));

    REQUIRE(waitUntil([&]() {
        const qreal initialMax = maxContentY(pageList);
        const qreal target = std::max<qreal>(80.0, std::min(initialMax * 0.3, initialMax - 400.0));
        pageList->setProperty("contentY", target);
        return pageList->property("contentY").toReal() >= target - 0.5;
    }));

    const QString parentPageId = root->property("parentPageId").toString();
    const qreal startY = pageList->property("contentY").toReal();

    REQUIRE(QMetaObject::invokeMethod(pageTree,
        "deletePage",
        Q_ARG(QVariant, QVariant(parentPageId))));

    REQUIRE(waitUntil([&]() {
        const qreal y = pageList->property("contentY").toReal();
        return y <= maxContentY(pageList) + 0.5;
    }));

    const qreal finalY = pageList->property("contentY").toReal();
    const qreal finalMax = maxContentY(pageList);
    const qreal finalGap = std::max<qreal>(0.0, finalMax - finalY);
    CAPTURE(startY, finalY, finalMax, finalGap);
    REQUIRE(finalY <= finalMax + 0.5);
    REQUIRE(finalGap >= 40.0);
}

TEST_CASE("QML: PageTree row actions do not reserve title width until hover", "[qml][pagetree][layout][actions]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 360\n"
        "    height: 360\n"
        "    visible: true\n"
        "    PageTree {\n"
        "        id: pageTree\n"
        "        objectName: \"pageTree\"\n"
        "        anchors.fill: parent\n"
        "        showNewPageButton: false\n"
        "        showNewNotebookButton: false\n"
        "        showSortButton: false\n"
        "        titleDisplayMode: \"wrap\"\n"
        "        Component.onCompleted: {\n"
        "            if (DataStore) DataStore.resetDatabase()\n"
        "            resetToDefaults()\n"
        "        }\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeActionWidthHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(80);

    auto* pageTree = findOrNull(root.get(), "pageTree");
    REQUIRE(pageTree);
    auto* pageList = findOrNull(pageTree, "pageTree_list");
    REQUIRE(pageList);

    QQuickItem* row = nullptr;
    REQUIRE(waitUntil([&]() {
        QMetaObject::invokeMethod(pageList, "positionViewAtBeginning");
        QMetaObject::invokeMethod(pageList, "forceLayout");
        return QMetaObject::invokeMethod(pageList, "itemAtIndex", Q_RETURN_ARG(QQuickItem*, row), Q_ARG(int, treeRowToListRow(pageList, 0)))
            && row;
    }));

    auto* actionButtons = requireItem(row, QStringLiteral("pageTreeActionButtons_0"));
    QTest::mouseMove(window, QPoint(350, 350), 1);
    REQUIRE(waitUntil([&]() { return !row->property("rowHovered").toBool(); }));
    REQUIRE(!actionButtons->property("actionsShown").toBool());
    REQUIRE(!actionButtons->property("visible").toBool());

    QTest::mouseMove(window, centerPointInWindow(row), 1);

    REQUIRE(waitUntil([&]() {
        return row->property("rowHovered").toBool()
            && actionButtons->property("actionsShown").toBool()
            && actionButtons->property("visible").toBool()
            && actionButtons->width() >= 20.0;
    }));
}

TEST_CASE("QML: PageTree expandable rows swap node icon for expand glyph on hover", "[qml][pagetree][layout][expand]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 520\n"
        "    height: 460\n"
        "    visible: true\n"
        "    property string notebookId: \"\"\n"
        "    PageTree {\n"
        "        id: pageTree\n"
        "        objectName: \"pageTree\"\n"
        "        anchors.fill: parent\n"
        "        showNewPageButton: false\n"
        "        showNewNotebookButton: false\n"
        "        showSortButton: false\n"
        "        Component.onCompleted: {\n"
        "            if (DataStore) DataStore.resetDatabase()\n"
        "            resetToDefaults()\n"
        "            Qt.callLater(() => {\n"
        "                const nbs = DataStore ? DataStore.getAllNotebooks() : []\n"
        "                for (let i = 0; i < nbs.length; i++) {\n"
        "                    if (nbs[i].name === \"My Notebook\") notebookId = nbs[i].notebookId\n"
        "                }\n"
        "            })\n"
        "        }\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeExpandGlyphAlwaysHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(60);

    auto* pageTree = findOrNull(root.get(), "pageTree");
    REQUIRE(pageTree);
    auto* pageList = findOrNull(pageTree, "pageTree_list");
    REQUIRE(pageList);

    REQUIRE(waitUntil([&]() {
        return !root->property("notebookId").toString().isEmpty();
    }));
    const auto notebookId = root->property("notebookId").toString();

    QVariant notebookIndexVar;
    REQUIRE(QMetaObject::invokeMethod(pageTree,
        "indexOfNotebookId",
        Q_RETURN_ARG(QVariant, notebookIndexVar),
        Q_ARG(QVariant, notebookId)));
    const int notebookIndex = notebookIndexVar.toInt();
    REQUIRE(notebookIndex >= 0);

    REQUIRE(QMetaObject::invokeMethod(pageTree,
        "setExpandedAtIndex",
        Q_ARG(QVariant, notebookIndex),
        Q_ARG(QVariant, true)));

    QQuickItem* notebookRow = nullptr;
    REQUIRE(waitUntil([&]() {
        QMetaObject::invokeMethod(pageList, "positionViewAtIndex", Q_ARG(int, treeRowToListRow(pageList, notebookIndex)), Q_ARG(int, 3));
        QMetaObject::invokeMethod(pageList, "forceLayout");
        return QMetaObject::invokeMethod(pageList, "itemAtIndex", Q_RETURN_ARG(QQuickItem*, notebookRow), Q_ARG(int, treeRowToListRow(pageList, notebookIndex)))
            && notebookRow;
    }));

    const auto expandGlyphName = QStringLiteral("pageTreeExpandGlyph_%1").arg(notebookIndex);
    const auto iconName = QStringLiteral("pageTreeNodeIcon_%1").arg(notebookIndex);
    auto* expandGlyph = requireItem(notebookRow, expandGlyphName);
    auto* nodeIcon = requireItem(notebookRow, iconName);

    const auto expandedGlyph = expandGlyph->property("text").toString();
    REQUIRE(expandedGlyph == QStringLiteral("﹀"));

    // The glyph shares the icon's slot: the icon shows until the row is hovered.
    const auto centerX = [&](QQuickItem* item) {
        return item->mapToItem(notebookRow, QPointF(item->width() / 2, 0)).x();
    };
    REQUIRE(std::abs(centerX(expandGlyph) - centerX(nodeIcon)) < 1.0);
    QTest::mouseMove(window, QPoint(window->width() - 2, window->height() - 2), 1);
    REQUIRE(waitUntil([&]() { return !notebookRow->property("rowHovered").toBool(); }));
    REQUIRE(nodeIcon->isVisible());
    REQUIRE_FALSE(expandGlyph->isVisible());

    QTest::mouseMove(window, centerPointInWindow(notebookRow), 1);
    REQUIRE(waitUntil([&]() { return notebookRow->property("rowHovered").toBool(); }));
    REQUIRE(expandGlyph->isVisible());
    REQUIRE_FALSE(nodeIcon->isVisible());

    // Desktop adds child pages from the context menu, not an inline "+" button.
    auto* addButton = requireItem(notebookRow, QStringLiteral("pageTreeAddChildButton_%1").arg(notebookIndex));
    REQUIRE_FALSE(addButton->isVisible());

    REQUIRE(QMetaObject::invokeMethod(pageTree,
        "setExpandedAtIndex",
        Q_ARG(QVariant, notebookIndex),
        Q_ARG(QVariant, false)));
    QMetaObject::invokeMethod(pageList, "forceLayout");

    const auto collapsedGlyph = expandGlyph->property("text").toString();
    REQUIRE(collapsedGlyph == QStringLiteral("〉"));
}

TEST_CASE("QML: PageTree node icons render stored icons with theme text color", "[qml][pagetree][icon][theme]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 520\n"
        "    height: 460\n"
        "    visible: true\n"
        "    PageTree {\n"
        "        id: pageTree\n"
        "        objectName: \"pageTree\"\n"
        "        anchors.fill: parent\n"
        "        showNewPageButton: false\n"
        "        showNewNotebookButton: false\n"
        "        showSortButton: false\n"
        "        Component.onCompleted: {\n"
        "            ThemeManager.setMode(ThemeManager.Mode.Dark)\n"
        "            if (DataStore) DataStore.resetDatabase()\n"
        "            resetToDefaults()\n"
        "            if (DataStore) {\n"
        "                DataStore.setPageIcon(\"default-getting-started\", \"🧭\")\n"
        "                loadPagesFromStorage()\n"
        "            }\n"
        "        }\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeIconThemeHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(60);

    auto* pageTree = findOrNull(root.get(), "pageTree");
    REQUIRE(pageTree);
    auto* pageList = findOrNull(pageTree, "pageTree_list");
    REQUIRE(pageList);

    int pageIndex = -1;
    REQUIRE(waitUntil([&]() {
        QVariant pageIndexVar;
        const bool gotIndex = QMetaObject::invokeMethod(pageTree,
            "indexOfPageId",
            Q_RETURN_ARG(QVariant, pageIndexVar),
            Q_ARG(QVariant, QStringLiteral("default-getting-started")));
        if (!gotIndex) return false;
        pageIndex = pageIndexVar.toInt();
        return pageIndex >= 0;
    }));

    // Collapsed descendants intentionally have no icon controls.
    REQUIRE(QMetaObject::invokeMethod(pageTree, "setExpandedForAllRows", Q_ARG(QVariant, true)));
    QQuickItem* pageRow = nullptr;
    REQUIRE(waitUntil([&]() {
        QMetaObject::invokeMethod(pageList, "positionViewAtIndex", Q_ARG(int, treeRowToListRow(pageList, pageIndex)), Q_ARG(int, 3));
        QMetaObject::invokeMethod(pageList, "forceLayout");
        return QMetaObject::invokeMethod(pageList, "itemAtIndex", Q_RETURN_ARG(QQuickItem*, pageRow), Q_ARG(int, treeRowToListRow(pageList, pageIndex)))
            && pageRow;
    }));

    auto* nodeIcon = requireItem(pageRow, QStringLiteral("pageTreeNodeIcon_%1").arg(pageIndex));

    REQUIRE(nodeIcon->property("text").toString() == QStringLiteral("🧭"));
    REQUIRE(qvariant_cast<QColor>(nodeIcon->property("color")) == QColor(QStringLiteral("#e6e6e6")));
}

TEST_CASE("QML: PageTree wrapped titles stay vertically centered in their row", "[qml][pagetree][layout][wrap]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 160\n"
        "    height: 360\n"
        "    visible: true\n"
        "    PageTree {\n"
        "        id: pageTree\n"
        "        objectName: \"pageTree\"\n"
        "        anchors.fill: parent\n"
        "        showNewPageButton: false\n"
        "        showNewNotebookButton: false\n"
        "        showSortButton: false\n"
        "        titleDisplayMode: \"wrap\"\n"
        "        Component.onCompleted: {\n"
        "            if (DataStore) DataStore.resetDatabase()\n"
        "            resetToDefaults()\n"
        "        }\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeWrappedTitleHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(80);

    auto* pageTree = findOrNull(root.get(), "pageTree");
    REQUIRE(pageTree);
    auto* pageList = findOrNull(pageTree, "pageTree_list");
    REQUIRE(pageList);

    QQuickItem* row = nullptr;
    REQUIRE(waitUntil([&]() {
        QMetaObject::invokeMethod(pageList, "positionViewAtBeginning");
        QMetaObject::invokeMethod(pageList, "forceLayout");
        return QMetaObject::invokeMethod(pageList, "itemAtIndex", Q_RETURN_ARG(QQuickItem*, row), Q_ARG(int, treeRowToListRow(pageList, 0)))
            && row;
    }));

    auto* title = requireItem(row, QStringLiteral("pageTreeTitleText_0"));
    title->setProperty("text", QStringLiteral("A long page title that wraps onto several lines"));
    REQUIRE(waitUntil([&]() { return title->property("lineCount").toInt() > 1; }));

    REQUIRE(title->property("verticalAlignment").toInt() == Qt::AlignVCenter);
    const qreal painted = title->property("paintedHeight").toReal();
    const qreal slack = title->height() - painted;
    REQUIRE(slack >= 0.0);
    REQUIRE(row->property("rowHeight").toInt() >= static_cast<int>(painted));
}

TEST_CASE("QML: PageTree mobile rows show drag handle only when selected and pack actions tightly",
          "[qml][pagetree][mobile]") {
    QFile file(QStringLiteral(":/qt/qml/zinc/qml/components/PageTree.qml"));
    REQUIRE(file.open(QIODevice::ReadOnly | QIODevice::Text));
    const auto qml = QString::fromUtf8(file.readAll());

    const auto handleStart = qml.indexOf(QStringLiteral("id: mobileDragHandle"));
    REQUIRE(handleStart >= 0);
    const auto handleVisible = qml.indexOf(QStringLiteral("visible:"), handleStart);
    const auto handleBody = qml.indexOf(QStringLiteral("Text {"), handleVisible);
    REQUIRE(handleBody > handleVisible);
    REQUIRE(qml.mid(handleVisible, handleBody - handleVisible).contains(QStringLiteral("rowBackground.selected")));

    REQUIRE(qml.contains(QStringLiteral("readonly property int _actionButtonWidth: _isMobile ?")));
    REQUIRE(qml.contains(QStringLiteral("readonly property int _actionButtonSpacing: _isMobile ? 0 : 2")));
    REQUIRE(qml.count(QStringLiteral("width: root._actionButtonWidth")) == 2);
    REQUIRE(!qml.contains(QStringLiteral("width: root.actionButtonSize\n")));
}

TEST_CASE("QML: revealPage expands ancestors and scrolls the page into view", "[qml][pagetree][mobile][reveal]") {
    registerTypesOnce();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import zinc
        Window {
            width: 400
            height: 300
            visible: true
            PageTree {
                id: tree
                objectName: "tree"
                anchors.fill: parent
            }
            function populate() {
                const pages = []
                for (let i = 0; i < 60; ++i)
                    pages.push({ pageId: "child-" + i, notebookId: "nb", title: "Child " + i })
                pages.push({ pageId: "grandchild", notebookId: "nb", parentId: "child-59", title: "Target" })
                tree.rebuildModel(pages, [{ notebookId: "nb", name: "Notebook" }],
                                  { "notebook:nb": false, "page:child-59": false })
            }
        }
    )", QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/RevealPage.qml")));
    std::unique_ptr<QObject> root(component.create());
    INFO(formatErrors(component.errors()).toStdString());
    REQUIRE(root);
    QTest::qWait(50);
    REQUIRE(QMetaObject::invokeMethod(root.get(), "populate"));
    auto* tree = findOrNull(root.get(), "tree");
    auto* list = qobject_cast<QQuickItem*>(findOrNull(tree, "tree_list"));
    REQUIRE(list);
    REQUIRE(waitUntil([&]() { return treeRowCount(list) == 62; }));
    REQUIRE(list->property("contentY").toReal() <= 1.0);

    QVariant revealed;
    REQUIRE(QMetaObject::invokeMethod(tree, "revealPage", Q_RETURN_ARG(QVariant, revealed),
                                      Q_ARG(QVariant, QStringLiteral("grandchild"))));
    REQUIRE(revealed.toBool());

    QVariant rowIndex;
    REQUIRE(QMetaObject::invokeMethod(tree, "indexOfPageId", Q_RETURN_ARG(QVariant, rowIndex),
                                      Q_ARG(QVariant, QStringLiteral("grandchild"))));
    QMetaObject::invokeMethod(list, "forceLayout");
    QQuickItem* row = nullptr;
    QMetaObject::invokeMethod(list, "itemAtIndex", Q_RETURN_ARG(QQuickItem*, row), Q_ARG(int, treeRowToListRow(list, rowIndex.toInt())));
    REQUIRE(row);
    REQUIRE(row->isVisible());
    const qreal top = row->mapToItem(list, QPointF(0, 0)).y();
    CHECK(top >= 0.0);
    CHECK(top + row->height() <= list->height() + 0.5);
    CHECK(list->property("contentY").toReal() > 0.0);
    CHECK(tree->property("selectedPageId").toString() == QStringLiteral("grandchild"));

    QVariant missing;
    REQUIRE(QMetaObject::invokeMethod(tree, "revealPage", Q_RETURN_ARG(QVariant, missing),
                                      Q_ARG(QVariant, QStringLiteral("does-not-exist"))));
    CHECK_FALSE(missing.toBool());
}
