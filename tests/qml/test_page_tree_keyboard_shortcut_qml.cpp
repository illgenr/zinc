#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickWindow>
#include <QStringList>
#include <QTest>
#include <QUrl>
#include <chrono>
#include <memory>

#include "ui/qml_types.hpp"

namespace {

constexpr auto kDefaultGettingStartedId = "default-getting-started";
constexpr auto kDefaultProjectsId = "default-projects";
constexpr auto kDefaultWorkProjectId = "default-work-project";
constexpr auto kDefaultPersonalId = "default-personal";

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
    REQUIRE(waitUntil([&]() { return pageList->property("currentIndex").toInt() == 2; }));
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

    QTest::keyPress(window, Qt::Key_E, Qt::ControlModifier);

    QTest::keyClick(window, Qt::Key_End);
    REQUIRE(waitUntil([&]() { return pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultWorkProjectId); }));

    QTest::keyClick(window, Qt::Key_Home);
    REQUIRE(waitUntil([&]() { return pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultGettingStartedId); }));

    QTest::keyClick(window, Qt::Key_PageDown);
    REQUIRE(waitUntil([&]() {
        const auto id = pageTree->property("selectedPageId").toString();
        return id == QString::fromLatin1(kDefaultPersonalId)
            || id == QString::fromLatin1(kDefaultProjectsId)
            || id == QString::fromLatin1(kDefaultWorkProjectId);
    }));

    QTest::keyClick(window, Qt::Key_PageUp);
    REQUIRE(waitUntil([&]() { return pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultGettingStartedId); }));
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
    REQUIRE(waitUntil([&]() { return pageList->property("currentIndex").toInt() == 1; }));

    // Move to notebook row (index 0) without collapsing it.
    QTest::keyClick(window, Qt::Key_Up);
    REQUIRE(waitUntil([&]() { return pageList->property("currentIndex").toInt() == 0; }));

    // Move back down: if notebook had toggled collapsed on Up, this would stay at index 0.
    QTest::keyClick(window, Qt::Key_Down);
    REQUIRE(waitUntil([&]() { return pageList->property("currentIndex").toInt() == 1; }));
}

namespace {

QObject* findOrNull(QObject* root, const char* objectName) {
    if (!root) return nullptr;
    return root->findChild<QObject*>(QString::fromLatin1(objectName));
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
    REQUIRE(waitUntil([&]() { return pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultGettingStartedId); }));

    QTest::keyPress(window, Qt::Key_E, Qt::ControlModifier);

    // Uppercase input still matches lowercase page titles by default.
    QTest::keyClick(window, Qt::Key_P, Qt::ShiftModifier);
    REQUIRE(waitUntil([&]() { return pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultPersonalId); }));

    // No timeout: query becomes "pp", which should not cycle to the next "p..." page.
    QTest::keyClick(window, Qt::Key_P);
    QTest::qWait(20);
    REQUIRE(pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultPersonalId));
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
    REQUIRE(waitUntil([&]() { return pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultGettingStartedId); }));

    QTest::keyPress(window, Qt::Key_E, Qt::ControlModifier);

    QTest::keyClick(window, Qt::Key_P);
    REQUIRE(waitUntil([&]() { return pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultPersonalId); }));

    // Wait beyond the typeahead timeout. A fresh "p" should cycle to the next match.
    QTest::qWait(800);
    QTest::keyClick(window, Qt::Key_P);
    REQUIRE(waitUntil([&]() { return pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultProjectsId); }));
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
    REQUIRE(waitUntil([&]() { return pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultGettingStartedId); }));

    QTest::keyPress(window, Qt::Key_E, Qt::ControlModifier);

    QTest::keyClick(window, Qt::Key_P);
    REQUIRE(waitUntil([&]() { return pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultPersonalId); }));

    QTest::qWait(800);
    QTest::keyClick(window, Qt::Key_P);
    QTest::qWait(20);
    REQUIRE(pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultPersonalId));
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
    REQUIRE(waitUntil([&]() { return pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultGettingStartedId); }));

    QTest::keyPress(window, Qt::Key_E, Qt::ControlModifier);

    QTest::keyClick(window, Qt::Key_P);
    REQUIRE(waitUntil([&]() { return pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultPersonalId); }));

    QTest::keyClick(window, Qt::Key_Down);
    REQUIRE(waitUntil([&]() { return pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultProjectsId); }));
    QTest::qWait(800);
    REQUIRE(pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultProjectsId));
    REQUIRE(pageTree->property("_typeaheadBuffer").toString() == QStringLiteral("p"));

    QTest::keyClick(window, Qt::Key_Up);
    REQUIRE(waitUntil([&]() { return pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultPersonalId); }));

    QTest::keyClick(window, Qt::Key_Return);
    REQUIRE(waitUntil([&]() { return pageTree->property("_typeaheadBuffer").toString().isEmpty(); }));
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
    REQUIRE(waitUntil([&]() { return pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultGettingStartedId); }));

    QTest::keyPress(window, Qt::Key_E, Qt::ControlModifier);

    QTest::keyClick(window, Qt::Key_W);
    QTest::keyClick(window, Qt::Key_O);
    QTest::keyClick(window, Qt::Key_R);
    QTest::keyClick(window, Qt::Key_K);
    QTest::keyClick(window, Qt::Key_Space);
    QTest::keyClick(window, Qt::Key_P);

    REQUIRE(waitUntil([&]() { return pageTree->property("selectedPageId").toString() == QString::fromLatin1(kDefaultWorkProjectId); }));
    REQUIRE(pageTree->property("_typeaheadBuffer").toString() == QStringLiteral("work p"));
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
