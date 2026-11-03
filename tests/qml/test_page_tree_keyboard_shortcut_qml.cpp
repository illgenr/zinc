#include <catch2/catch_test_macros.hpp>

#include <QJSValue>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QQmlProperty>
#include <QColor>
#include <QQuickItem>
#include <QQuickWindow>
#include <QPoint>
#include <QStringList>
#include <QTest>
#include <QSignalSpy>
#include <QUrl>
#include <QVariant>
#include <chrono>
#include <cmath>
#include <memory>

#include "ui/qml_types.hpp"

namespace {

constexpr auto kDefaultGettingStartedId = "default-getting-started";
constexpr auto kDefaultProjectsId = "default-projects";
constexpr auto kDefaultWorkProjectId = "default-work-project";
constexpr auto kDefaultPersonalId = "default-personal";
constexpr auto kTemplateVariablesId = "default-template-variables";

// The tree list shows only visible rows (VisibleRowsProxyModel); these map between its
// view indices and PageTreeModel rows.
int listRowToTreeRow(QObject* pageList, int viewIndex) {
    auto* rows = pageList->property("model").value<QObject*>();
    int row = -1;
    QMetaObject::invokeMethod(rows, "mapToSourceRow", Q_RETURN_ARG(int, row), Q_ARG(int, viewIndex));
    return row;
}

int treeRowToListRow(QObject* pageList, int treeRow) {
    auto* rows = pageList->property("model").value<QObject*>();
    int viewIndex = -1;
    QMetaObject::invokeMethod(rows, "mapFromSourceRow", Q_RETURN_ARG(int, viewIndex), Q_ARG(int, treeRow));
    return viewIndex;
}

int currentTreeRow(QObject* pageList) {
    return listRowToTreeRow(pageList, pageList->property("currentIndex").toInt());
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

QObject* findOrNull(QObject* root, const char* objectName);
int requirePageIndex(QObject* pageTree, const QString& pageId);
void requireCurrentItemVisible(QObject* pageList);
QQuickItem* requireListItemAt(QObject* pageList, int index);
QPoint centerPointInWindow(QQuickItem* item);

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

} // namespace

TEST_CASE("QML: Enter on page triggers keyboard activation signal", "[qml][pagetree][shortcuts]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 800\n"
        "    height: 600\n"
        "    visible: true\n"
        "    property bool activatedByKeyboard: false\n"
        "    Shortcut {\n"
        "        context: Qt.ApplicationShortcut\n"
        "        sequence: \"Ctrl+E\"\n"
        "        onActivated: pageTree.focusTree()\n"
        "    }\n"
        "    PageTree {\n"
        "        id: pageTree\n"
        "        objectName: \"pageTree\"\n"
        "        anchors.fill: parent\n"
        "        Component.onCompleted: {\n"
        "            if (DataStore) DataStore.resetDatabase()\n"
        "            resetToDefaults()\n"
        "            selectPage(\"default-getting-started\")\n"
        "        }\n"
        "        onPageActivatedByKeyboard: (pageId, title) => activatedByKeyboard = true\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeEnterActivationHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(50);

    // Focus the page tree via Ctrl+E.
    QTest::keyPress(window, Qt::Key_E, Qt::ControlModifier);

    // Enter should activate the current page and raise the keyboard-activation signal.
    QTest::keyClick(window, Qt::Key_Return);
    REQUIRE(waitUntil([&]() { return root->property("activatedByKeyboard").toBool(); }));
}

TEST_CASE("QML: Enter activates selected page even when single-tap activation is disabled", "[qml][pagetree][shortcuts]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 800\n"
        "    height: 600\n"
        "    visible: true\n"
        "    property string activatedPageId: \"\"\n"
        "    Shortcut {\n"
        "        context: Qt.ApplicationShortcut\n"
        "        sequence: \"Ctrl+E\"\n"
        "        onActivated: pageTree.focusTree()\n"
        "    }\n"
        "    PageTree {\n"
        "        id: pageTree\n"
        "        objectName: \"pageTree\"\n"
        "        anchors.fill: parent\n"
        "        activateOnSingleTap: false\n"
        "        Component.onCompleted: {\n"
        "            if (DataStore) DataStore.resetDatabase()\n"
        "            resetToDefaults()\n"
        "            selectPage(\"default-getting-started\")\n"
        "        }\n"
        "        onPageSelected: (pageId, title) => activatedPageId = pageId\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeEnterAlwaysActivatesHost.qml")));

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
    auto* pageList = findOrNull(pageTree, "pageTree_list");
    REQUIRE(pageList);

    // Focus the page tree via Ctrl+E.
    QTest::keyPress(window, Qt::Key_E, Qt::ControlModifier);

    // Move highlight down to the next page; this should not activate the page yet.
    QTest::keyClick(window, Qt::Key_Down);
    REQUIRE(waitUntil([&]() { return currentTreeRow(pageList) == 2; }));
    REQUIRE(pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultGettingStartedId));
    REQUIRE(root->property("activatedPageId").toString() == QString::fromLatin1(kDefaultGettingStartedId));

    // Enter should activate the highlighted page.
    QTest::keyClick(window, Qt::Key_Return);
    REQUIRE(waitUntil([&]() { return root->property("activatedPageId").toString() == QString::fromLatin1(kDefaultPersonalId); }));
}

TEST_CASE("QML: Tab from focused PageTree requests editor focus", "[qml][pagetree][shortcuts]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 800\n"
        "    height: 600\n"
        "    visible: true\n"
        "    property bool editorFocusSeen: false\n"
        "    Shortcut {\n"
        "        context: Qt.ApplicationShortcut\n"
        "        sequence: \"Ctrl+E\"\n"
        "        onActivated: pageTree.focusTree()\n"
        "    }\n"
        "    PageTree {\n"
        "        id: pageTree\n"
        "        objectName: \"pageTree\"\n"
        "        anchors.fill: parent\n"
        "        Component.onCompleted: {\n"
        "            if (DataStore) DataStore.resetDatabase()\n"
        "            resetToDefaults()\n"
        "            selectPage(\"default-getting-started\")\n"
        "        }\n"
        "        onEditorFocusRequested: editorFocusSeen = true\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeTabFocusHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(50);

    QTest::keyPress(window, Qt::Key_E, Qt::ControlModifier);
    QTest::keyClick(window, Qt::Key_Tab);

    REQUIRE(waitUntil([&]() { return root->property("editorFocusSeen").toBool(); }));
}

TEST_CASE("QML: PageTree left click defaults to editor focus request", "[qml][pagetree][focus]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 800\n"
        "    height: 600\n"
        "    visible: true\n"
        "    property bool editorFocusSeen: false\n"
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
        "            selectPage(\"default-getting-started\")\n"
        "        }\n"
        "        onEditorFocusRequested: editorFocusSeen = true\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeLeftClickEditorFocusHost.qml")));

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
    auto* pageList = findOrNull(pageTree, "pageTree_list");
    REQUIRE(pageList);
    REQUIRE(waitUntil([&]() { return pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultGettingStartedId); }));

    const int personalIndex = requirePageIndex(pageTree, QString::fromLatin1(kDefaultPersonalId));
    auto* personalRow = requireListItemAt(pageList, personalIndex);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerPointInWindow(personalRow));

    REQUIRE(waitUntil([&]() { return root->property("editorFocusSeen").toBool(); }));
    REQUIRE(pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultPersonalId));
}

TEST_CASE("QML: PageTree left click can keep focus for keyboard navigation", "[qml][pagetree][focus]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 800\n"
        "    height: 600\n"
        "    visible: true\n"
        "    property bool editorFocusSeen: false\n"
        "    PageTree {\n"
        "        id: pageTree\n"
        "        objectName: \"pageTree\"\n"
        "        anchors.fill: parent\n"
        "        showNewPageButton: false\n"
        "        showNewNotebookButton: false\n"
        "        showSortButton: false\n"
        "        leftClickFocusBehavior: \"tree\"\n"
        "        Component.onCompleted: {\n"
        "            if (DataStore) DataStore.resetDatabase()\n"
        "            resetToDefaults()\n"
        "            selectPage(\"default-getting-started\")\n"
        "        }\n"
        "        onEditorFocusRequested: editorFocusSeen = true\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeLeftClickTreeFocusHost.qml")));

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
    auto* pageList = findOrNull(pageTree, "pageTree_list");
    REQUIRE(pageList);
    REQUIRE(waitUntil([&]() { return pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultGettingStartedId); }));

    const int personalIndex = requirePageIndex(pageTree, QString::fromLatin1(kDefaultPersonalId));
    auto* personalRow = requireListItemAt(pageList, personalIndex);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerPointInWindow(personalRow));

    REQUIRE(!root->property("editorFocusSeen").toBool());
    REQUIRE(waitUntil([&]() { return pageList->property("activeFocus").toBool(); }));

    QTest::keyClick(window, Qt::Key_PageDown);
    REQUIRE(waitUntil([&]() { return currentTreeRow(pageList) != personalIndex; }));
}

TEST_CASE("QML: PageTree PageUp/PageDown/Home/End navigate visible rows", "[qml][pagetree][shortcuts]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 480\n"
        "    height: 220\n"
        "    visible: true\n"
        "    Shortcut {\n"
        "        context: Qt.ApplicationShortcut\n"
        "        sequence: \"Ctrl+E\"\n"
        "        onActivated: pageTree.focusTree()\n"
        "    }\n"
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
        "            selectPage(\"default-getting-started\")\n"
        "        }\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreePagingKeysHost.qml")));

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
    REQUIRE(waitUntil([&]() { return pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultGettingStartedId); }));

    auto* list = findOrNull(pageTree, "pageTree_list");
    REQUIRE(list);
    REQUIRE(QMetaObject::invokeMethod(pageTree, "expandAll"));
    REQUIRE(QMetaObject::invokeMethod(pageTree, "focusTree"));
    REQUIRE(list->property("activeFocus").toBool());
    QSignalSpy pageSelected(pageTree, SIGNAL(pageSelected(QString,QString)));
    REQUIRE(pageSelected.isValid());

    const int first = requirePageIndex(pageTree, QString::fromLatin1(kDefaultGettingStartedId));
    // The Templates notebook, with the template variable reference, follows My Notebook.
    const int last = requirePageIndex(pageTree, QString::fromLatin1(kTemplateVariablesId));
    for (auto key : {Qt::Key_End, Qt::Key_Home, Qt::Key_PageDown, Qt::Key_PageUp}) {
        QTest::keyClick(window, key);
        QTest::qWait(30);
        REQUIRE(pageSelected.isEmpty());
        REQUIRE(list->property("activeFocus").toBool());
        const int index = currentTreeRow(list);
        if (key == Qt::Key_End) REQUIRE(index == last);
        else if (key == Qt::Key_PageDown) REQUIRE(index > first);
        else REQUIRE(index == first);
    }
    QTest::keyClick(window, Qt::Key_Return);
    REQUIRE(pageSelected.count() == 1);
    REQUIRE(pageSelected.first().first().toString() == QString::fromLatin1(kDefaultGettingStartedId));
}

TEST_CASE("QML: PageTree Up/Down traverses notebook rows without toggling collapse", "[qml][pagetree][shortcuts]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 480\n"
        "    height: 220\n"
        "    visible: true\n"
        "    Shortcut {\n"
        "        context: Qt.ApplicationShortcut\n"
        "        sequence: \"Ctrl+E\"\n"
        "        onActivated: pageTree.focusTree()\n"
        "    }\n"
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
        "            selectPage(\"default-getting-started\")\n"
        "        }\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeArrowNotebookTraversalHost.qml")));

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
    auto* pageList = findOrNull(pageTree, "pageTree_list");
    REQUIRE(pageList);

    REQUIRE(waitUntil([&]() { return pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultGettingStartedId); }));
    QTest::keyPress(window, Qt::Key_E, Qt::ControlModifier);
    REQUIRE(waitUntil([&]() { return currentTreeRow(pageList) == 1; }));

    // Move to notebook row (index 0) without collapsing it.
    QTest::keyClick(window, Qt::Key_Up);
    REQUIRE(waitUntil([&]() { return currentTreeRow(pageList) == 0; }));

    // Move back down: if notebook had toggled collapsed on Up, this would stay at index 0.
    QTest::keyClick(window, Qt::Key_Down);
    REQUIRE(waitUntil([&]() { return currentTreeRow(pageList) == 1; }));
}

namespace {

QObject* findOrNull(QObject* root, const char* objectName) {
    if (!root) return nullptr;
    return root->findChild<QObject*>(QString::fromLatin1(objectName));
}

int requirePageIndex(QObject* pageTree, const QString& pageId) {
    QVariant value;
    REQUIRE(QMetaObject::invokeMethod(
        pageTree,
        "indexOfPageId",
        Q_RETURN_ARG(QVariant, value),
        Q_ARG(QVariant, QVariant(pageId))));
    return value.toInt();
}

void requireCurrentItemVisible(QObject* pageList) {
    REQUIRE(pageList);
    auto* currentItem = pageList->property("currentItem").value<QObject*>();
    REQUIRE(currentItem);
    const auto itemTop = currentItem->property("y").toDouble();
    const auto itemBottom = itemTop + currentItem->property("height").toDouble();
    const auto viewportTop = pageList->property("contentY").toDouble();
    const auto viewportBottom = viewportTop + pageList->property("height").toDouble();
    REQUIRE(itemTop >= viewportTop - 0.5);
    REQUIRE(itemBottom <= viewportBottom + 0.5);
}

QQuickItem* requireListItemAt(QObject* pageList, int index) {
    REQUIRE(pageList);
    QQuickItem* item = nullptr;
    REQUIRE(waitUntil([&]() {
        item = nullptr;
        return QMetaObject::invokeMethod(pageList, "itemAtIndex", Q_RETURN_ARG(QQuickItem*, item),
                                         Q_ARG(int, treeRowToListRow(pageList, index)))
            && item;
    }));
    return item;
}

QPoint centerPointInWindow(QQuickItem* item) {
    REQUIRE(item);
    const auto center = item->mapToScene(QPointF(item->width() * 0.5, item->height() * 0.5));
    return QPoint(qRound(center.x()), qRound(center.y()));
}

double pageListMinContentY(QObject* pageList) {
    REQUIRE(pageList);
    return pageList->property("originY").toDouble();
}

QVariantList requireAllPagesEventually(QObject* pageTree) {
    QVariant value;
    REQUIRE(waitUntil([&]() {
        value = {};
        const bool ok = QMetaObject::invokeMethod(pageTree, "getAllPages", Q_RETURN_ARG(QVariant, value));
        if (!ok) {
            return false;
        }
        const auto pages = value.toList();
        return pages.size() >= 4;
    }));
    return value.toList();
}

} // namespace

TEST_CASE("QML: PageTree sortMode alphabetical orders siblings by title", "[qml][pagetree][sort]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 800\n"
        "    height: 600\n"
        "    visible: true\n"
        "    PageTree {\n"
        "        id: pageTree\n"
        "        objectName: \"pageTree\"\n"
        "        anchors.fill: parent\n"
        "        sortMode: \"alphabetical\"\n"
        "        Component.onCompleted: {\n"
        "            if (DataStore) DataStore.resetDatabase()\n"
        "            resetToDefaults()\n"
        "        }\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeSortAlphaHost.qml")));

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
    const auto pages = requireAllPagesEventually(pageTree);

    // With defaults inside "My Notebook", the notebook's root pages should be alphabetical:
    // Getting Started, Personal, Projects with Work Project under Projects.
    REQUIRE(pages[0].toMap().value("pageId").toString() == QString::fromLatin1(kDefaultGettingStartedId));
    REQUIRE(pages[1].toMap().value("pageId").toString() == QString::fromLatin1(kDefaultPersonalId));
    REQUIRE(pages[2].toMap().value("pageId").toString() == QString::fromLatin1(kDefaultProjectsId));
    REQUIRE(pages[3].toMap().value("pageId").toString() == QString::fromLatin1(kDefaultWorkProjectId));
}

TEST_CASE("QML: PageTree live title preview updates text without re-sorting until commit", "[qml][pagetree][sort][title]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 800\n"
        "    height: 600\n"
        "    visible: true\n"
        "    PageTree {\n"
        "        id: pageTree\n"
        "        objectName: \"pageTree\"\n"
        "        anchors.fill: parent\n"
        "        sortMode: \"alphabetical\"\n"
        "        Component.onCompleted: {\n"
        "            if (DataStore) {\n"
        "                DataStore.resetDatabase()\n"
        "                DataStore.saveAllPages([\n"
        "                    { pageId: \"a\", title: \"Alpha\", parentId: \"\", depth: 0, sortOrder: 0 },\n"
        "                    { pageId: \"b\", title: \"Beta\", parentId: \"\", depth: 0, sortOrder: 1 }\n"
        "                ])\n"
        "            }\n"
        "        }\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeLiveTitlePreviewHost.qml")));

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
        QVariant value;
        if (!QMetaObject::invokeMethod(pageTree, "getAllPages", Q_RETURN_ARG(QVariant, value))) {
            return false;
        }
        const auto pages = value.toList();
        if (pages.size() < 2) return false;
        return pages[0].toMap().value("pageId").toString() == QStringLiteral("a")
            && pages[1].toMap().value("pageId").toString() == QStringLiteral("b");
    }));

    QMetaObject::invokeMethod(pageTree,
                              "updatePageTitlePreview",
                              Q_ARG(QVariant, QStringLiteral("a")),
                              Q_ARG(QVariant, QStringLiteral("Zulu")));

    QVariant previewValue;
    REQUIRE(QMetaObject::invokeMethod(pageTree, "getAllPages", Q_RETURN_ARG(QVariant, previewValue)));
    const auto previewPages = previewValue.toList();
    REQUIRE(previewPages.size() >= 2);
    REQUIRE(previewPages[0].toMap().value("pageId").toString() == QStringLiteral("a"));
    REQUIRE(previewPages[0].toMap().value("title").toString() == QStringLiteral("Zulu"));

    QMetaObject::invokeMethod(pageTree,
                              "updatePageTitle",
                              Q_ARG(QVariant, QStringLiteral("a")),
                              Q_ARG(QVariant, QStringLiteral("Zulu")));

    REQUIRE(waitUntil([&]() {
        QVariant value;
        if (!QMetaObject::invokeMethod(pageTree, "getAllPages", Q_RETURN_ARG(QVariant, value))) {
            return false;
        }
        const auto pages = value.toList();
        if (pages.size() < 2) return false;
        return pages[0].toMap().value("pageId").toString() == QStringLiteral("b")
            && pages[1].toMap().value("pageId").toString() == QStringLiteral("a");
    }));
}

TEST_CASE("QML: PageTree sortMode updatedAt puts recently updated pages first", "[qml][pagetree][sort]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 800\n"
        "    height: 600\n"
        "    visible: true\n"
        "    PageTree {\n"
        "        id: pageTree\n"
        "        objectName: \"pageTree\"\n"
        "        anchors.fill: parent\n"
        "        sortMode: \"updatedAt\"\n"
        "        Component.onCompleted: {\n"
        "            if (DataStore) DataStore.resetDatabase()\n"
        "            resetToDefaults()\n"
        "            Qt.callLater(() => {\n"
        "                const pages = DataStore ? DataStore.getAllPages() : []\n"
        "                for (let i = 0; i < pages.length; i++) {\n"
        "                    if (pages[i].pageId === \"default-personal\") pages[i].title = \"Personal (edited)\"\n"
        "                }\n"
        "                if (DataStore) DataStore.saveAllPages(pages)\n"
        "            })\n"
        "        }\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeSortUpdatedHost.qml")));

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
    REQUIRE(pageTree->property("sortMode").toString() == QStringLiteral("updatedAt"));
    REQUIRE(waitUntil([&]() {
        QVariant value;
        if (!QMetaObject::invokeMethod(pageTree, "getAllPages", Q_RETURN_ARG(QVariant, value))) {
            return false;
        }
        const auto pages = value.toList();
        if (pages.isEmpty()) return false;
        return pages[0].toMap().value("pageId").toString() == QString::fromLatin1(kDefaultPersonalId);
    }));
}

TEST_CASE("QML: PageTree sortMode createdAt puts newly created pages first", "[qml][pagetree][sort]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 800\n"
        "    height: 600\n"
        "    visible: true\n"
        "    property string newPageId: \"\"\n"
        "    PageTree {\n"
        "        id: pageTree\n"
        "        objectName: \"pageTree\"\n"
        "        anchors.fill: parent\n"
        "        sortMode: \"createdAt\"\n"
        "        Component.onCompleted: {\n"
        "            if (DataStore) DataStore.resetDatabase()\n"
        "            resetToDefaults()\n"
        "            newPageId = createPage(\"\")\n"
        "        }\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeSortCreatedHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(50);

    REQUIRE(waitUntil([&]() { return !root->property("newPageId").toString().isEmpty(); }));
    const auto newId = root->property("newPageId").toString();

    auto* pageTree = findOrNull(root.get(), "pageTree");
    REQUIRE(pageTree);
    REQUIRE(waitUntil([&]() {
        QVariant value;
        if (!QMetaObject::invokeMethod(pageTree, "getAllPages", Q_RETURN_ARG(QVariant, value))) {
            return false;
        }
        const auto pages = value.toList();
        if (pages.isEmpty()) return false;
        return pages[0].toMap().value("pageId").toString() == newId;
    }));
}

TEST_CASE("QML: Ctrl+N creates a new page", "[qml][pagetree][shortcuts]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 800\n"
        "    height: 600\n"
        "    visible: true\n"
        "    property int pageCount: 0\n"
        "    Shortcut {\n"
        "        context: Qt.ApplicationShortcut\n"
        "        sequence: \"Ctrl+N\"\n"
        "        onActivated: pageTree.createPage(\"\")\n"
        "    }\n"
        "    PageTree {\n"
        "        id: pageTree\n"
        "        objectName: \"pageTree\"\n"
        "        anchors.fill: parent\n"
        "        Component.onCompleted: {\n"
        "            if (DataStore) DataStore.resetDatabase()\n"
        "            resetToDefaults()\n"
        "            pageCount = getAllPages().length\n"
        "        }\n"
        "        onPagesChanged: pageCount = getAllPages().length\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeCtrlNHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(50);

    REQUIRE(waitUntil([&]() { return root->property("pageCount").toInt() >= 4; }));
    const auto before = root->property("pageCount").toInt();

    QTest::keyPress(window, Qt::Key_N, Qt::ControlModifier);
    REQUIRE(waitUntil([&]() { return root->property("pageCount").toInt() == before + 1; }));
}

TEST_CASE("QML: Inline new notebook creates notebook without dialog", "[qml][pagetree][notebook]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 800\n"
        "    height: 600\n"
        "    visible: true\n"
        "    property int notebookCount: 0\n"
        "    property bool hasNewNotebook: false\n"
        "    PageTree {\n"
        "        id: pageTree\n"
        "        objectName: \"pageTree\"\n"
        "        anchors.fill: parent\n"
        "        Component.onCompleted: {\n"
        "            if (DataStore) DataStore.resetDatabase()\n"
        "            resetToDefaults()\n"
        "            notebookCount = DataStore ? DataStore.getAllNotebooks().length : 0\n"
        "            beginNewNotebook()\n"
        "        }\n"
        "        Connections {\n"
        "            target: DataStore\n"
        "            function onNotebooksChanged() {\n"
        "                const nbs = DataStore ? DataStore.getAllNotebooks() : []\n"
        "                notebookCount = nbs.length\n"
        "                for (let i = 0; i < nbs.length; i++) {\n"
        "                    if (nbs[i].name === \"My New Notebook\") hasNewNotebook = true\n"
        "                }\n"
        "            }\n"
        "        }\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeInlineNewNotebookHost.qml")));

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

    QObject* field = nullptr;
    REQUIRE(waitUntil([&]() {
        field = pageTree->findChild<QObject*>(QStringLiteral("pageTree_newNotebookField"));
        return field != nullptr;
    }));
    field->setProperty("text", QStringLiteral("My New Notebook"));

    const auto before = root->property("notebookCount").toInt();
    QTest::keyClick(window, Qt::Key_Return);
    REQUIRE(waitUntil([&]() { return root->property("notebookCount").toInt() == before + 1; }));
    REQUIRE(waitUntil([&]() { return root->property("hasNewNotebook").toBool(); }));
}

TEST_CASE("QML: Rename notebook updates DataStore and page tree", "[qml][pagetree][notebook]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 800\n"
        "    height: 600\n"
        "    visible: true\n"
        "    property string targetNotebookId: \"\"\n"
        "    property bool renamedOk: false\n"
        "    property bool renameStarted: false\n"
        "    PageTree {\n"
        "        id: pageTree\n"
        "        objectName: \"pageTree\"\n"
        "        anchors.fill: parent\n"
        "        Component.onCompleted: {\n"
        "            if (DataStore) DataStore.resetDatabase()\n"
        "            resetToDefaults()\n"
        "            Qt.callLater(() => {\n"
        "                if (DataStore) targetNotebookId = DataStore.createNotebook(\"Old Name\")\n"
        "                Qt.callLater(() => {\n"
        "                    beginRenameNotebook(targetNotebookId, \"Old Name\")\n"
        "                    renameStarted = true\n"
        "                    _inlineText = \"New Name\"\n"
        "                    commitInlineEdit()\n"
        "                })\n"
        "            })\n"
        "        }\n"
        "        Connections {\n"
        "            target: DataStore\n"
        "            function onNotebooksChanged() {\n"
        "                const nbs = DataStore ? DataStore.getAllNotebooks() : []\n"
        "                for (let i = 0; i < nbs.length; i++) {\n"
        "                    if (nbs[i].name === \"New Name\") renamedOk = true\n"
        "                }\n"
        "            }\n"
        "        }\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeRenameNotebookHost.qml")));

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

    REQUIRE(waitUntil([&]() { return root->property("renameStarted").toBool(); }));
    REQUIRE(waitUntil([&]() { return root->property("renamedOk").toBool(); }));
}

TEST_CASE("QML: PageTree typeahead keeps continuous repeated chars as a sequence", "[qml][pagetree][shortcuts][typeahead]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 800\n"
        "    height: 600\n"
        "    visible: true\n"
        "    Shortcut {\n"
        "        context: Qt.ApplicationShortcut\n"
        "        sequence: \"Ctrl+E\"\n"
        "        onActivated: pageTree.focusTree()\n"
        "    }\n"
        "    PageTree {\n"
        "        id: pageTree\n"
        "        objectName: \"pageTree\"\n"
        "        anchors.fill: parent\n"
        "        Component.onCompleted: {\n"
        "            if (DataStore) DataStore.resetDatabase()\n"
        "            resetToDefaults()\n"
        "            selectPage(\"default-getting-started\")\n"
        "        }\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeTypeaheadContinuousHost.qml")));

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
    auto* pageList = findOrNull(root.get(), "pageTree_list");
    REQUIRE(pageList);
    REQUIRE(waitUntil([&]() { return pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultGettingStartedId); }));

    QTest::keyPress(window, Qt::Key_E, Qt::ControlModifier);

    // Uppercase input still matches lowercase page titles by default.
    QTest::keyClick(window, Qt::Key_P, Qt::ShiftModifier);
    REQUIRE(waitUntil([&]() { return currentTreeRow(pageList) == requirePageIndex(pageTree, QString::fromLatin1(kDefaultPersonalId)); }));
    REQUIRE(pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultGettingStartedId));

    // No timeout: query becomes "pp", which should not cycle to the next "p..." page.
    QTest::keyClick(window, Qt::Key_P);
    QTest::qWait(20);
    REQUIRE(pageTree->property("_typeaheadBuffer").toString() == QStringLiteral("pp"));
    REQUIRE(pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultGettingStartedId));
}

TEST_CASE("QML: PageTree typeahead cycles same-letter matches after timeout", "[qml][pagetree][shortcuts][typeahead]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 800\n"
        "    height: 600\n"
        "    visible: true\n"
        "    Shortcut {\n"
        "        context: Qt.ApplicationShortcut\n"
        "        sequence: \"Ctrl+E\"\n"
        "        onActivated: pageTree.focusTree()\n"
        "    }\n"
        "    PageTree {\n"
        "        id: pageTree\n"
        "        objectName: \"pageTree\"\n"
        "        anchors.fill: parent\n"
        "        Component.onCompleted: {\n"
        "            if (DataStore) DataStore.resetDatabase()\n"
        "            resetToDefaults()\n"
        "            selectPage(\"default-getting-started\")\n"
        "        }\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeTypeaheadTimeoutHost.qml")));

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
    auto* pageList = findOrNull(root.get(), "pageTree_list");
    REQUIRE(pageList);
    REQUIRE(waitUntil([&]() { return pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultGettingStartedId); }));

    QTest::keyPress(window, Qt::Key_E, Qt::ControlModifier);

    QTest::keyClick(window, Qt::Key_P);
    REQUIRE(waitUntil([&]() { return currentTreeRow(pageList) == requirePageIndex(pageTree, QString::fromLatin1(kDefaultPersonalId)); }));
    REQUIRE(pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultGettingStartedId));

    // Wait beyond the typeahead timeout. A fresh "p" should cycle to the next match.
    QTest::qWait(800);
    QTest::keyClick(window, Qt::Key_P);
    REQUIRE(waitUntil([&]() { return currentTreeRow(pageList) == requirePageIndex(pageTree, QString::fromLatin1(kDefaultProjectsId)); }));
    REQUIRE(pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultGettingStartedId));
}

TEST_CASE("QML: PageTree typeahead timeout is configurable", "[qml][pagetree][shortcuts][typeahead]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 800\n"
        "    height: 600\n"
        "    visible: true\n"
        "    Shortcut {\n"
        "        context: Qt.ApplicationShortcut\n"
        "        sequence: \"Ctrl+E\"\n"
        "        onActivated: pageTree.focusTree()\n"
        "    }\n"
        "    PageTree {\n"
        "        id: pageTree\n"
        "        objectName: \"pageTree\"\n"
        "        anchors.fill: parent\n"
        "        typeaheadTimeoutMs: 1200\n"
        "        Component.onCompleted: {\n"
        "            if (DataStore) DataStore.resetDatabase()\n"
        "            resetToDefaults()\n"
        "            selectPage(\"default-getting-started\")\n"
        "        }\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeTypeaheadConfigurableTimeoutHost.qml")));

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
    auto* pageList = findOrNull(root.get(), "pageTree_list");
    REQUIRE(pageList);
    REQUIRE(waitUntil([&]() { return pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultGettingStartedId); }));

    QTest::keyPress(window, Qt::Key_E, Qt::ControlModifier);

    QTest::keyClick(window, Qt::Key_P);
    REQUIRE(waitUntil([&]() { return currentTreeRow(pageList) == requirePageIndex(pageTree, QString::fromLatin1(kDefaultPersonalId)); }));
    REQUIRE(pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultGettingStartedId));

    QTest::qWait(800);
    QTest::keyClick(window, Qt::Key_P);
    QTest::qWait(20);
    REQUIRE(currentTreeRow(pageList) == requirePageIndex(pageTree, QString::fromLatin1(kDefaultPersonalId)));
    REQUIRE(pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultGettingStartedId));
}

TEST_CASE("QML: PageTree typeahead popup uses up and down for previous and next matches", "[qml][pagetree][shortcuts][typeahead]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 800\n"
        "    height: 600\n"
        "    visible: true\n"
        "    Shortcut {\n"
        "        context: Qt.ApplicationShortcut\n"
        "        sequence: \"Ctrl+E\"\n"
        "        onActivated: pageTree.focusTree()\n"
        "    }\n"
        "    PageTree {\n"
        "        id: pageTree\n"
        "        objectName: \"pageTree\"\n"
        "        anchors.fill: parent\n"
        "        Component.onCompleted: {\n"
        "            if (DataStore) DataStore.resetDatabase()\n"
        "            resetToDefaults()\n"
        "            selectPage(\"default-getting-started\")\n"
        "        }\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeTypeaheadArrowMatchHost.qml")));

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
    auto* pageList = findOrNull(root.get(), "pageTree_list");
    REQUIRE(pageList);
    REQUIRE(waitUntil([&]() { return pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultGettingStartedId); }));

    QTest::keyPress(window, Qt::Key_E, Qt::ControlModifier);

    QTest::keyClick(window, Qt::Key_P);
    REQUIRE(waitUntil([&]() { return currentTreeRow(pageList) == requirePageIndex(pageTree, QString::fromLatin1(kDefaultPersonalId)); }));
    REQUIRE(pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultGettingStartedId));

    REQUIRE(pageTree->property("interactionPopupVisible").toBool());

    QTest::keyClick(window, Qt::Key_Down);
    REQUIRE(waitUntil([&]() { return currentTreeRow(pageList) == requirePageIndex(pageTree, QString::fromLatin1(kDefaultProjectsId)); }));
    QTest::qWait(800);
    REQUIRE(pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultGettingStartedId));
    REQUIRE(pageTree->property("_typeaheadBuffer").toString() == QStringLiteral("p"));

    QTest::keyClick(window, Qt::Key_Up);
    REQUIRE(waitUntil([&]() { return currentTreeRow(pageList) == requirePageIndex(pageTree, QString::fromLatin1(kDefaultPersonalId)); }));
    REQUIRE(pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultGettingStartedId));

    QTest::keyClick(window, Qt::Key_Return);
    REQUIRE(waitUntil([&]() { return pageTree->property("_typeaheadBuffer").toString().isEmpty(); }));
    REQUIRE(waitUntil([&]() { return pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultPersonalId); }));
    REQUIRE_FALSE(pageTree->property("interactionPopupVisible").toBool());
    for (auto key : {Qt::Key_Menu, Qt::Key_F10}) {
        REQUIRE(QMetaObject::invokeMethod(pageList, "forceActiveFocus"));
        QTest::keyClick(window, key, key == Qt::Key_F10 ? Qt::ShiftModifier : Qt::NoModifier);
        REQUIRE(waitUntil([&]() { return pageTree->property("interactionPopupVisible").toBool(); }));
        QTest::keyClick(window, Qt::Key_Escape);
        REQUIRE(waitUntil([&]() { return !pageTree->property("interactionPopupVisible").toBool(); }));
    }
}

TEST_CASE("QML: PageTree typeahead accepts spaces in page titles", "[qml][pagetree][shortcuts][typeahead]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 800\n"
        "    height: 600\n"
        "    visible: true\n"
        "    Shortcut {\n"
        "        context: Qt.ApplicationShortcut\n"
        "        sequence: \"Ctrl+E\"\n"
        "        onActivated: pageTree.focusTree()\n"
        "    }\n"
        "    PageTree {\n"
        "        id: pageTree\n"
        "        objectName: \"pageTree\"\n"
        "        anchors.fill: parent\n"
        "        Component.onCompleted: {\n"
        "            if (DataStore) DataStore.resetDatabase()\n"
        "            resetToDefaults()\n"
        "            selectPage(\"default-getting-started\")\n"
        "        }\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeTypeaheadSpaceHost.qml")));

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
    auto* pageList = findOrNull(root.get(), "pageTree_list");
    REQUIRE(pageList);
    REQUIRE(waitUntil([&]() { return pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultGettingStartedId); }));

    QTest::keyPress(window, Qt::Key_E, Qt::ControlModifier);

    QTest::keyClick(window, Qt::Key_W);
    QTest::keyClick(window, Qt::Key_O);
    QTest::keyClick(window, Qt::Key_R);
    QTest::keyClick(window, Qt::Key_K);
    QTest::keyClick(window, Qt::Key_Space);
    QTest::keyClick(window, Qt::Key_P);

    REQUIRE(waitUntil([&]() { return currentTreeRow(pageList) == requirePageIndex(pageTree, QString::fromLatin1(kDefaultWorkProjectId)); }));
    REQUIRE(pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultGettingStartedId));
    REQUIRE(pageTree->property("_typeaheadBuffer").toString() == QStringLiteral("work p"));
}

TEST_CASE("QML: PageTree typeahead jumps immediately to distant matches", "[qml][pagetree][shortcuts][typeahead][scroll]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 420\n"
        "    height: 180\n"
        "    visible: true\n"
        "    Shortcut {\n"
        "        context: Qt.ApplicationShortcut\n"
        "        sequence: \"Ctrl+E\"\n"
        "        onActivated: pageTree.focusTree()\n"
        "    }\n"
        "    PageTree {\n"
        "        id: pageTree\n"
        "        objectName: \"pageTree\"\n"
        "        anchors.fill: parent\n"
        "        showNewPageButton: false\n"
        "        showNewNotebookButton: false\n"
        "        showSortButton: false\n"
        "        sortMode: \"alphabetical\"\n"
        "        Component.onCompleted: {\n"
        "            if (DataStore) DataStore.resetDatabase()\n"
        "            resetToDefaults()\n"
        "            let pages = getAllPages()\n"
        "            let baseOrder = pages.length\n"
        "            for (let i = 0; i < 140; i++) {\n"
        "                pages.push({\n"
        "                    pageId: \"typeahead_bulk_\" + i,\n"
        "                    notebookId: \"\",\n"
        "                    title: \"Middle Row \" + String(i).padStart(3, \"0\"),\n"
        "                    parentId: \"\",\n"
        "                    depth: 0,\n"
        "                    sortOrder: baseOrder + i\n"
        "                })\n"
        "            }\n"
        "            pages.push({ pageId: \"typeahead_far_target\", notebookId: \"\", title: \"Zzz Typeahead Target\", parentId: \"\", depth: 0, sortOrder: baseOrder + 140 })\n"
        "            if (DataStore) DataStore.saveAllPages(pages)\n"
        "            loadPagesFromStorage()\n"
        "            selectPage(\"default-getting-started\")\n"
        "        }\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeTypeaheadJumpHost.qml")));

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
    auto* pageList = findOrNull(root.get(), "pageTree_list");
    REQUIRE(pageList);
    REQUIRE(waitUntil([&]() { return pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultGettingStartedId); }));

    QTest::keyPress(window, Qt::Key_E, Qt::ControlModifier);
    pageList->setProperty("contentY", 0);
    const double before = pageList->property("contentY").toDouble();

    QTest::keyClick(window, Qt::Key_Z);

    REQUIRE(currentTreeRow(pageList) == requirePageIndex(pageTree, QStringLiteral("typeahead_far_target")));
    REQUIRE(pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultGettingStartedId));
    REQUIRE(pageList->property("contentY").toDouble() > before + 1000.0);

    QTest::qWait(800);
    QTest::keyClick(window, Qt::Key_M);

    REQUIRE(currentTreeRow(pageList) == requirePageIndex(pageTree, QStringLiteral("typeahead_bulk_0")));
    REQUIRE(pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultGettingStartedId));
    REQUIRE(pageList->property("contentY").toDouble() >= pageListMinContentY(pageList) - 0.5);
    REQUIRE(pageList->property("contentY").toDouble() <= 1.0);
}

TEST_CASE("QML: PageTree typeahead reveals near-top matches below wrapped rows", "[qml][pagetree][shortcuts][typeahead][scroll][wrap]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 220\n"
        "    height: 150\n"
        "    visible: true\n"
        "    Shortcut {\n"
        "        context: Qt.ApplicationShortcut\n"
        "        sequence: \"Ctrl+E\"\n"
        "        onActivated: pageTree.focusTree()\n"
        "    }\n"
        "    PageTree {\n"
        "        id: pageTree\n"
        "        objectName: \"pageTree\"\n"
        "        anchors.fill: parent\n"
        "        showNewPageButton: false\n"
        "        showNewNotebookButton: false\n"
        "        showSortButton: false\n"
        "        titleDisplayMode: \"wrap\"\n"
        "        sortMode: \"alphabetical\"\n"
        "        Component.onCompleted: {\n"
        "            if (DataStore) DataStore.resetDatabase()\n"
        "            const longSuffix = \" alpha alpha alpha alpha alpha alpha alpha alpha alpha alpha alpha alpha\"\n"
        "            let pages = []\n"
        "            for (let i = 0; i < 8; i++) {\n"
        "                pages.push({ pageId: \"wrapped_before_\" + i, notebookId: \"\", title: \"A Aardvark \" + i + longSuffix, parentId: \"\", depth: 0, sortOrder: i })\n"
        "            }\n"
        "            pages.push({ pageId: \"wrapped_target\", notebookId: \"\", title: \"A Better Page\", parentId: \"\", depth: 0, sortOrder: 8 })\n"
        "            pages.push({ pageId: \"wrapped_selected\", notebookId: \"\", title: \"Z Selected Page\", parentId: \"\", depth: 0, sortOrder: 9 })\n"
        "            if (DataStore) DataStore.saveAllPages(pages)\n"
        "            loadPagesFromStorage()\n"
        "            selectPage(\"wrapped_selected\")\n"
        "        }\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeTypeaheadWrappedRowsHost.qml")));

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
    auto* pageList = findOrNull(root.get(), "pageTree_list");
    REQUIRE(pageList);
    REQUIRE(waitUntil([&]() { return pageTree->property("selectedPageId").toString() == QStringLiteral("wrapped_selected"); }));

    QTest::keyPress(window, Qt::Key_E, Qt::ControlModifier);
    pageList->setProperty("contentY", 0);
    QTest::keyClick(window, Qt::Key_A);
    QTest::keyClick(window, Qt::Key_Space);
    QTest::keyClick(window, Qt::Key_B);

    REQUIRE(currentTreeRow(pageList) == requirePageIndex(pageTree, QStringLiteral("wrapped_target")));
    REQUIRE(pageTree->property("selectedPageId").toString() == QStringLiteral("wrapped_selected"));
    requireCurrentItemVisible(pageList);
}

TEST_CASE("QML: PageTree typeahead honors case-sensitive matching when enabled", "[qml][pagetree][shortcuts][typeahead]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 800\n"
        "    height: 600\n"
        "    visible: true\n"
        "    Shortcut {\n"
        "        context: Qt.ApplicationShortcut\n"
        "        sequence: \"Ctrl+E\"\n"
        "        onActivated: pageTree.focusTree()\n"
        "    }\n"
        "    PageTree {\n"
        "        id: pageTree\n"
        "        objectName: \"pageTree\"\n"
        "        anchors.fill: parent\n"
        "        typeaheadCaseSensitive: true\n"
        "        Component.onCompleted: {\n"
        "            if (DataStore) DataStore.resetDatabase()\n"
        "            resetToDefaults()\n"
        "            selectPage(\"default-getting-started\")\n"
        "        }\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeTypeaheadCaseSensitiveHost.qml")));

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
    REQUIRE(waitUntil([&]() { return pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultGettingStartedId); }));

    QVariant normalized;
    REQUIRE(QMetaObject::invokeMethod(
        pageTree,
        "normalizeTypeaheadText",
        Q_RETURN_ARG(QVariant, normalized),
        Q_ARG(QVariant, QVariant(QStringLiteral("P")))));
    REQUIRE(normalized.toString() == QStringLiteral("P"));

    pageTree->setProperty("typeaheadCaseSensitive", false);
    REQUIRE(QMetaObject::invokeMethod(
        pageTree,
        "normalizeTypeaheadText",
        Q_RETURN_ARG(QVariant, normalized),
        Q_ARG(QVariant, QVariant(QStringLiteral("P")))));
    REQUIRE(normalized.toString() == QStringLiteral("p"));
}


TEST_CASE("QML: PageTree instant navigation, collapsed search and focus outline", "[qml][pagetree][navigation]") {
    registerTypesOnce();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"QML(
import QtQuick
import QtQuick.Controls
import zinc
ApplicationWindow {
    width: 420
    height: 180
    visible: true
    property color accent: ThemeManager.accent
    function searchCollapsed(enabled) { GeneralPreferences.pageTreeTypeaheadSearchCollapsed = enabled }
    TextField { id: otherFocus; visible: false }
    PageTreeSettingsPage { visible: false; width: 400; height: 600 }
    function blurTree() { otherFocus.forceActiveFocus() }
    PageTree {
        id: tree
        objectName: "pageTree"
        anchors.fill: parent
        showNewPageButton: false
        showNewNotebookButton: false
        showSortButton: false
        Component.onCompleted: {
            DataStore.resetDatabase()
            resetToDefaults()
            let pages = getAllPages()
            const notebookId = DataStore.createNotebook("Search notebook")
            pages.push({ pageId: "search_parent", notebookId: notebookId, title: "Parent", parentId: "", depth: 0 })
            pages.push({ pageId: "search_child", notebookId: notebookId, title: "Nested", parentId: "search_parent", depth: 1 })
            pages.push({ pageId: "search_target", notebookId: notebookId, title: "Xylophone", parentId: "search_child", depth: 2 })
            pages.push({ pageId: "search_after", notebookId: notebookId, title: "Zzz After", parentId: "", depth: 0 })
            for (let i = 0; i < 140; i++) {
                pages.push({ pageId: "bulk_" + i, notebookId: "", title: "Middle " + String(i).padStart(3, "0"), parentId: "", depth: 0 })
            }
            pages.push({ pageId: "last", notebookId: "", title: "Zzz Last", parentId: "", depth: 0 })
            DataStore.saveAllPages(pages)
            loadPagesFromStorage()
            expandAll()
            selectPage("default-getting-started")
        }
    }
}
)QML", QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeNavigationHost.qml")));
    INFO(formatErrors(component.errors()).toStdString());
    REQUIRE(component.status() == QQmlComponent::Ready);
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(50);
    auto* tree = findOrNull(root.get(), "pageTree");
    auto* list = findOrNull(root.get(), "pageTree_list");
    REQUIRE(tree);
    REQUIRE(list);
    REQUIRE(QMetaObject::invokeMethod(tree, "focusTree"));

    SECTION("left and right only collapse and expand the current node") {
        QTest::qWait(100);
        const auto checkNode = [&](int index, bool hasChildren) {
            REQUIRE(QMetaObject::invokeMethod(tree, "highlightIndex", Q_ARG(QVariant, QVariant(index))));
            for (auto key : {Qt::Key_Right, Qt::Key_Right, Qt::Key_Left, Qt::Key_Left, Qt::Key_Right}) {
                CAPTURE(key, index);
                QTest::keyClick(window, key);
                QTest::qWait(50);
                REQUIRE(currentTreeRow(list) == index);
                REQUIRE(tree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultGettingStartedId));
                if (hasChildren) {
                    QVariant expanded;
                    REQUIRE(QMetaObject::invokeMethod(tree, "expandedAtIndex", Q_RETURN_ARG(QVariant, expanded),
                        Q_ARG(QVariant, QVariant(index))));
                    REQUIRE(expanded.toBool() == (key == Qt::Key_Right));
                }
            }
        };
        checkNode(requirePageIndex(tree, QStringLiteral("search_parent")), true);
        QVariant notebookIndex;
        REQUIRE(QMetaObject::invokeMethod(tree, "parentIndexForRow", Q_RETURN_ARG(QVariant, notebookIndex),
            Q_ARG(QVariant, QVariant(requirePageIndex(tree, QStringLiteral("search_parent"))))));
        REQUIRE(notebookIndex.toInt() >= 0);
        checkNode(notebookIndex.toInt(), true);
        checkNode(requirePageIndex(tree, QStringLiteral("search_target")), false);
    }

    SECTION("keyboard and mouse expansion keep the node at the same screen position") {
        QTest::qWait(100);
        const auto parent = requirePageIndex(tree, QStringLiteral("search_parent"));
        REQUIRE(QMetaObject::invokeMethod(tree, "highlightIndex", Q_ARG(QVariant, QVariant(parent))));
        REQUIRE(QMetaObject::invokeMethod(tree, "jumpToRow", Q_ARG(QVariant, QVariant(parent))));
        QTest::qWait(100);
        const auto screenY = [&]() {
            return requireListItemAt(list, parent)->mapToScene(QPointF(0, 0)).y();
        };
        const auto before = screenY();
        for (auto key : {Qt::Key_Left, Qt::Key_Right}) {
            QTest::keyClick(window, key);
            REQUIRE(std::abs(screenY() - before) < 0.5);
            QTest::qWait(100);
            REQUIRE(std::abs(screenY() - before) < 0.5);
            REQUIRE_FALSE(list->property("moving").toBool());
        }
        for (int i = 0; i < 2; ++i) {
            auto* row = requireListItemAt(list, parent);
            auto* arrow = row->findChild<QQuickItem*>(QStringLiteral("pageTreeExpandButton_%1").arg(parent));
            REQUIRE(arrow);
            QTest::mouseMove(window, centerPointInWindow(arrow));
            QTest::qWait(100);
            const auto beforeClick = screenY();
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerPointInWindow(arrow));
            REQUIRE(std::abs(screenY() - beforeClick) < 0.5);
            QTest::qWait(100);
            REQUIRE(std::abs(screenY() - beforeClick) < 0.5);
            REQUIRE_FALSE(list->property("moving").toBool());
        }
    }

    SECTION("expansion changes preserve the viewport without animated scrolling") {
        QTest::qWait(100);
        const auto parent = requirePageIndex(tree, QStringLiteral("search_parent"));
        REQUIRE(QMetaObject::invokeMethod(tree, "highlightIndex", Q_ARG(QVariant, QVariant(parent))));
        QTest::qWait(300);
        list->setProperty("contentY", 1000.0);
        const auto verifyViewport = [&]() {
            REQUIRE_FALSE(list->property("moving").toBool());
            REQUIRE(std::abs(list->property("contentY").toDouble() - 1000.0) < 0.5);
            for (int i = 0; i < 10; ++i) {
                QTest::qWait(20);
                REQUIRE_FALSE(list->property("moving").toBool());
                REQUIRE(std::abs(list->property("contentY").toDouble() - 1000.0) < 0.5);
            }
        };
        for (auto key : {Qt::Key_Left, Qt::Key_Right}) {
            QTest::keyClick(window, key);
            verifyViewport();
            REQUIRE(currentTreeRow(list) == parent);
        }
        for (bool expanded : {false, true}) {
            REQUIRE(QMetaObject::invokeMethod(tree, "setExpandedAtIndex",
                Q_ARG(QVariant, QVariant(parent)), Q_ARG(QVariant, QVariant(expanded))));
            verifyViewport();
        }
        for (auto method : {"collapseAll", "expandAll"}) {
            REQUIRE(QMetaObject::invokeMethod(tree, method));
            verifyViewport();
        }
    }

    SECTION("collapse at the bottom clamps to the shorter list immediately") {
        list->setProperty("cacheBuffer", 10000);
        QTest::qWait(100);
        QVariant bottom;
        REQUIRE(QMetaObject::invokeMethod(tree, "maxPageListContentY", Q_RETURN_ARG(QVariant, bottom)));
        list->setProperty("contentY", bottom.toDouble());
        REQUIRE(QMetaObject::invokeMethod(tree, "collapseAll"));
        QVariant newBottom;
        REQUIRE(QMetaObject::invokeMethod(tree, "maxPageListContentY", Q_RETURN_ARG(QVariant, newBottom)));
        REQUIRE(newBottom.toDouble() < bottom.toDouble());
        REQUIRE(std::abs(list->property("contentY").toDouble() - newBottom.toDouble()) < 0.5);
        REQUIRE_FALSE(list->property("moving").toBool());
        QTest::qWait(200);
        REQUIRE(std::abs(list->property("contentY").toDouble() - newBottom.toDouble()) < 0.5);
        REQUIRE_FALSE(list->property("moving").toBool());
    }

    SECTION("paging and boundary keys reveal their destination immediately") {
        for (auto key : {Qt::Key_End, Qt::Key_Home, Qt::Key_PageDown, Qt::Key_PageDown, Qt::Key_PageUp}) {
            QTest::keyClick(window, key);
            requireCurrentItemVisible(list);
            REQUIRE_FALSE(list->property("moving").toBool());
            const auto y = list->property("contentY").toDouble();
            QTest::qWait(100);
            REQUIRE(list->property("contentY").toDouble() == y);
        }
    }

    SECTION("search setting controls hidden matches and expands all ancestors") {
        REQUIRE(QMetaObject::invokeMethod(tree, "collapseAll"));
        const auto target = requirePageIndex(tree, QStringLiteral("search_target"));
        REQUIRE(target >= 0);
        REQUIRE(QMetaObject::invokeMethod(root.get(), "searchCollapsed", Q_ARG(QVariant, QVariant(false))));
        QTest::keyClick(window, Qt::Key_X);
        REQUIRE(currentTreeRow(list) != target);
        REQUIRE(QMetaObject::invokeMethod(tree, "clearTypeaheadSearch", Q_ARG(QVariant, QVariant(true))));
        REQUIRE(QMetaObject::invokeMethod(root.get(), "searchCollapsed", Q_ARG(QVariant, QVariant(true))));
        QTest::keyClick(window, Qt::Key_X);
        REQUIRE(currentTreeRow(list) == target);
        REQUIRE(tree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultGettingStartedId));
        for (auto pageId : {"search_parent", "search_child"}) {
            QVariant expanded;
            REQUIRE(QMetaObject::invokeMethod(tree, "expandedAtIndex", Q_RETURN_ARG(QVariant, expanded),
                Q_ARG(QVariant, QVariant(requirePageIndex(tree, QString::fromLatin1(pageId))))));
            REQUIRE(expanded.toBool());
        }
        QTest::qWait(50);
        requireCurrentItemVisible(list);
        QTest::keyClick(window, Qt::Key_Return);
        REQUIRE(tree->property("selectedPageId").toString() == QStringLiteral("search_target"));
    }

    SECTION("page tree settings toggle updates the tree") {
        auto* toggle = findOrNull(root.get(), "pageTreeSearchCollapsedSwitch");
        REQUIRE(toggle);
        for (bool enabled : {false, true}) {
            toggle->setProperty("checked", enabled);
            REQUIRE(QMetaObject::invokeMethod(toggle, "toggled"));
            REQUIRE(tree->property("typeaheadSearchCollapsed").toBool() == enabled);
        }
    }

    SECTION("only the focused keyboard row has a theme colored outline") {
        auto* item = list->property("currentItem").value<QObject*>();
        REQUIRE(item);
        QObject* background = nullptr;
        for (auto* child : qobject_cast<QQuickItem*>(item)->childItems()) {
            if (child->objectName() == QStringLiteral("pageTree_rowBackground")) background = child;
        }
        REQUIRE(background);
        REQUIRE(QQmlProperty::read(background, "border.width").toInt() == 2);
        REQUIRE(QQmlProperty::read(background, "border.color").value<QColor>() == root->property("accent").value<QColor>());
        REQUIRE(QMetaObject::invokeMethod(root.get(), "blurTree"));
        REQUIRE(QQmlProperty::read(background, "border.width").toInt() == 0);
    }
}

TEST_CASE("QML: tree copy paste shortcuts and move picker transfer subtrees", "[qml][pagetree][tree-transfer][shortcuts]") {
    registerTypesOnce();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"QML(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            width: 800; height: 600; visible: true
            property string sourceId: ""
            property string targetId: ""
            property string childId: ""
            property string targetNotebook: ""
            property color themeText: ThemeManager.text
            property int targetCount: DataStore.getPagesForNotebook(targetNotebook).length
            function refreshCount() { targetCount = DataStore.getPagesForNotebook(targetNotebook).length }
            function collapseTarget() { tree.setExpandedAtIndex(tree.indexOfPageId(targetId), false) }
            function pastedVisible() { return tree.rowVisible(tree.indexOfPageId(tree.selectedPageId)) }
            function pastedParent() { return DataStore.getPage(tree.selectedPageId).parentId }
            function copiedContent() {
                const pages = DataStore.getPagesForNotebook(targetNotebook)
                return pages.some(p => p.title === "Child" && DataStore.getPageContentMarkdown(p.pageId) === "Body")
            }
            TextField { objectName: "transferEditor"; visible: false; text: "Editor text" }
            PageTree {
                id: tree; objectName: "transferTree"; anchors.fill: parent
                leftClickFocusBehavior: "tree"
                Component.onCompleted: {
                    ThemeManager.currentMode = ThemeManager.Mode.Dark
                    DataStore.resetDatabase()
                    const notebook = DataStore.createNotebook("Source")
                    targetNotebook = DataStore.createNotebook("Target")
                    sourceId = DataStore.createPage("Parent", "", notebook, 1, 0)
                    childId = DataStore.createPage("Child", sourceId, notebook, 2, 0)
                    DataStore.savePageContentMarkdown(childId, "Body")
                    targetId = DataStore.createPage("Destination", "", targetNotebook, 1, 0)
                    DataStore.createPage("Existing child", targetId, targetNotebook, 2, 0)
                    loadPagesFromStorage()
                    selectPage(sourceId)
                    focusTree()
                }
            }
        }
    )QML", QUrl("qrc:/qt/qml/zinc/tests/TreeTransferHost.qml"));
    INFO(formatErrors(component.errors()).toStdString());
    REQUIRE(component.status() == QQmlComponent::Ready);
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    auto* window = requireWindow(root.get());
    auto* tree = findOrNull(root.get(), "transferTree");
    REQUIRE(tree);
    SECTION("desktop") { window->setWidth(800); }
    SECTION("mobile width") { window->setWidth(360); }
    window->show();
    QTest::qWait(50);
    REQUIRE(QMetaObject::invokeMethod(tree, "focusTree"));
    QTest::keyClick(window, Qt::Key_C, Qt::ControlModifier);
    REQUIRE(tree->property("_copiedTreeNode").value<QJSValue>().property("kind").toString() == "page");
    REQUIRE(QMetaObject::invokeMethod(tree, "selectPage", Q_ARG(QVariant, root->property("targetId"))));
    REQUIRE(QMetaObject::invokeMethod(tree, "focusTree"));
    REQUIRE(QMetaObject::invokeMethod(root.get(), "collapseTarget"));
    QTest::keyClick(window, Qt::Key_V, Qt::ControlModifier);
    REQUIRE(tree->property("selectedPageId").toString() != root->property("targetId").toString());
    QVariant pastedParent;
    REQUIRE(QMetaObject::invokeMethod(root.get(), "pastedParent", Q_RETURN_ARG(QVariant, pastedParent)));
    REQUIRE(pastedParent.toString() == root->property("targetId").toString());
    QVariant pastedVisible;
    REQUIRE(QMetaObject::invokeMethod(root.get(), "pastedVisible", Q_RETURN_ARG(QVariant, pastedVisible)));
    REQUIRE(pastedVisible.toBool());
    REQUIRE(QMetaObject::invokeMethod(root.get(), "refreshCount"));
    REQUIRE(root->property("targetCount").toInt() == 4);
    QVariant content;
    REQUIRE(QMetaObject::invokeMethod(root.get(), "copiedContent", Q_RETURN_ARG(QVariant, content)));
    REQUIRE(content.toBool());
    auto* editor = qobject_cast<QQuickItem*>(findOrNull(root.get(), "transferEditor"));
    REQUIRE(editor);
    editor->setVisible(true);
    editor->forceActiveFocus();
    REQUIRE(QMetaObject::invokeMethod(editor, "selectAll"));
    QTest::keyClick(window, Qt::Key_C, Qt::ControlModifier);
    QTest::keyClick(window, Qt::Key_V, Qt::ControlModifier);
    REQUIRE(editor->property("text").toString() == "Editor text");
    REQUIRE(QMetaObject::invokeMethod(root.get(), "refreshCount"));
    REQUIRE(root->property("targetCount").toInt() == 4);
    editor->setVisible(false);

    REQUIRE(QMetaObject::invokeMethod(tree, "beginMoveTreeNode",
        Q_ARG(QVariant, "page"), Q_ARG(QVariant, root->property("sourceId"))));
    auto* picker = findOrNull(root.get(), "pageTreeMoveDialog");
    REQUIRE(picker);
    REQUIRE(picker->property("visible").toBool());
    REQUIRE(picker->property("modal").toBool());
    REQUIRE(picker->property("width").toDouble() <= window->width());
    const auto destinations = picker->property("pages").value<QJSValue>().toVariant().toList();
    REQUIRE_FALSE(destinations.isEmpty());
    for (const auto& entry : destinations) {
        const auto id = entry.toMap().value("pageId").toString();
        REQUIRE(id != "page:" + root->property("sourceId").toString());
        REQUIRE(id != "page:" + root->property("childId").toString());
    }
    REQUIRE(QMetaObject::invokeMethod(picker, "pageSelected",
        Q_ARG(QString, "notebook:" + root->property("targetNotebook").toString()),
        Q_ARG(QString, "Target")));
    REQUIRE(QMetaObject::invokeMethod(root.get(), "refreshCount"));
    REQUIRE(root->property("targetCount").toInt() == 6);
    REQUIRE(QMetaObject::invokeMethod(picker, "close"));
    REQUIRE(QMetaObject::invokeMethod(tree, "openContextMenu",
        Q_ARG(QVariant, "page"), Q_ARG(QVariant, root->property("sourceId")),
        Q_ARG(QVariant, root->property("targetNotebook")), Q_ARG(QVariant, "Parent")));
    auto* copyItem = findOrNull(root.get(), "pageTreeCopyMenuItem");
    auto* pasteItem = findOrNull(root.get(), "pageTreePasteMenuItem");
    auto* moveItem = findOrNull(root.get(), "pageTreeMoveMenuItem");
    REQUIRE(copyItem);
    REQUIRE(pasteItem);
    REQUIRE(moveItem);
    REQUIRE(QQmlProperty::read(copyItem, "palette.windowText").value<QColor>()
        == root->property("themeText").value<QColor>());
    REQUIRE(QQmlProperty::read(pasteItem, "palette.windowText").value<QColor>()
        == root->property("themeText").value<QColor>());
    REQUIRE(moveItem->property("text").toString() == "Move page to…");
    REQUIRE(QMetaObject::invokeMethod(copyItem, "triggered"));
    REQUIRE(QMetaObject::invokeMethod(tree, "openContextMenu",
        Q_ARG(QVariant, "notebook"), Q_ARG(QVariant, ""),
        Q_ARG(QVariant, root->property("targetNotebook")), Q_ARG(QVariant, "Target")));
    REQUIRE(moveItem->property("text").toString() == "Move notebook to…");
    REQUIRE(pasteItem->property("enabled").toBool());
    REQUIRE(QMetaObject::invokeMethod(pasteItem, "triggered"));
    REQUIRE(QMetaObject::invokeMethod(root.get(), "refreshCount"));
    REQUIRE(root->property("targetCount").toInt() == 8);
}

TEST_CASE("QML: PageTree keeps the built-in template variable reference fixed", "[qml][pagetree][template]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 800\n"
        "    height: 600\n"
        "    visible: true\n"
        "    PageTree {\n"
        "        id: pageTree\n"
        "        objectName: \"pageTree\"\n"
        "        anchors.fill: parent\n"
        "        Component.onCompleted: {\n"
        "            if (DataStore) DataStore.resetDatabase()\n"
        "            resetToDefaults()\n"
        "        }\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeBuiltInHost.qml")));
    REQUIRE(component.status() == QQmlComponent::Ready);
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    requireWindow(root.get())->show();
    auto* pageTree = findOrNull(root.get(), "pageTree");
    REQUIRE(pageTree);
    const auto builtInId = QString::fromLatin1(kTemplateVariablesId);
    REQUIRE(waitUntil([&]() {
        QVariant index;
        QMetaObject::invokeMethod(pageTree, "indexOfPageId", Q_RETURN_ARG(QVariant, index), Q_ARG(QVariant, builtInId));
        return index.toInt() >= 0;
    }));

    const auto call = [&](const char* method, std::initializer_list<QVariant> args) {
        QVariant out;
        const auto list = std::vector<QVariant>(args);
        if (list.size() == 1) {
            REQUIRE(QMetaObject::invokeMethod(pageTree, method, Q_RETURN_ARG(QVariant, out), Q_ARG(QVariant, list[0])));
        } else if (list.size() == 2) {
            REQUIRE(QMetaObject::invokeMethod(pageTree, method, Q_RETURN_ARG(QVariant, out),
                                              Q_ARG(QVariant, list[0]), Q_ARG(QVariant, list[1])));
        } else {
            REQUIRE(QMetaObject::invokeMethod(pageTree, method, Q_RETURN_ARG(QVariant, out)));
        }
        return out;
    };

    // Not offered as a template, but still copyable as a starting point.
    for (const auto& page : call("templatePages", {}).toList()) {
        CHECK(page.toMap().value("pageId").toString() != builtInId);
    }
    CHECK(call("canTransferTreeNode", {QStringLiteral("page"), builtInId}).toBool());
    CHECK_FALSE(call("canChangeTreeNode", {QStringLiteral("page"), builtInId}).toBool());
    CHECK(call("canChangeTreeNode", {QStringLiteral("page"), QString::fromLatin1(kDefaultPersonalId)}).toBool());

    call("beginRenamePage", {builtInId, QStringLiteral("Template Variables")});
    CHECK(pageTree->property("_inlineMode").toString().isEmpty());
    CHECK(call("createPage", {builtInId, QVariant()}).toString().isEmpty());
    call("deletePage", {builtInId});
    QVariant index;
    QMetaObject::invokeMethod(pageTree, "indexOfPageId", Q_RETURN_ARG(QVariant, index), Q_ARG(QVariant, builtInId));
    CHECK(index.toInt() >= 0);
}
