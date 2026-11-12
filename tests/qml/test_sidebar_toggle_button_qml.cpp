#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QRegularExpression>
#include <QString>
#include <QJSEngine>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>
#include <memory>
#include "ui/qml_types.hpp"

namespace {

QString readAllText(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    return QString::fromUtf8(file.readAll());
}

bool containsRegex(const QString& text, const QRegularExpression& re) {
    return re.match(text).hasMatch();
}

} // namespace

TEST_CASE("QML: Page tree autohide follows sidebar focus", "[qml][sidebar][autohide]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    const auto prefs = readAllText(QStringLiteral(":/qt/qml/zinc/qml/preferences/GeneralPreferences.qml"));
    const auto settings = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/PageTreeSettingsPage.qml"));
    REQUIRE(prefs.count(QStringLiteral("property bool autoHidePageTree: false")) == 2);
    REQUIRE(prefs.contains(QStringLiteral("root.autoHidePageTree = item.autoHidePageTree")));
    REQUIRE(prefs.count(QStringLiteral("function onAutoHidePageTreeChanged()")) == 2);
    REQUIRE(settings.contains(QStringLiteral("checked: GeneralPreferences.autoHidePageTree")));
    REQUIRE(settings.contains(QStringLiteral("onToggled: GeneralPreferences.autoHidePageTree = checked")));
    REQUIRE(main.contains(QStringLiteral("onActiveFocusItemChanged: root.scheduleLater(root.autoHideUnfocusedPageTree)")));
    REQUIRE(main.contains(QStringLiteral("function onAutoHidePageTreeChanged() { root.scheduleLater(root.autoHideUnfocusedPageTree) }")));

    const auto function = QRegularExpression(QStringLiteral(
        R"(function autoHideUnfocusedPageTree\(\) \{[\s\S]*?\n    \})")).match(main);
    const auto focusHelper = QRegularExpression(QStringLiteral(
        R"(function focusInPageTree\(\) \{[\s\S]*?\n    \})")).match(main);
    REQUIRE(function.hasMatch());
    REQUIRE(focusHelper.hasMatch());
    QJSEngine engine;
    engine.evaluate(QStringLiteral(
        "var GeneralPreferences = { autoHidePageTree: false };"
        "var pageTree = { interactionPopupVisible: false }; var sidebar = {}; var child = { parent: sidebar };"
        "var root = { isMobile: false, sidebarCollapsed: false, activeFocusItem: child };"));
    REQUIRE(!engine.evaluate(focusHelper.captured()).isError());
    engine.evaluate(QStringLiteral("root.focusInPageTree = focusInPageTree;"));
    REQUIRE(!engine.evaluate(function.captured()).isError());
    const auto run = [&](const QString& setup) {
        engine.evaluate(setup);
        REQUIRE(!engine.evaluate(QStringLiteral("autoHideUnfocusedPageTree()")).isError());
        return engine.evaluate(QStringLiteral("root.sidebarCollapsed")).toBool();
    };
    REQUIRE_FALSE(run(QStringLiteral("root.activeFocusItem = {};")));
    REQUIRE_FALSE(run(QStringLiteral("GeneralPreferences.autoHidePageTree = true; root.activeFocusItem = child;")));
    REQUIRE_FALSE(run(QStringLiteral("pageTree.interactionPopupVisible = true; root.activeFocusItem = {};")));
    REQUIRE(run(QStringLiteral("pageTree.interactionPopupVisible = false; root.activeFocusItem = {};")));
    REQUIRE_FALSE(run(QStringLiteral("root.sidebarCollapsed = false; root.isMobile = true;")));
    REQUIRE(run(QStringLiteral("root.isMobile = false; root.activeFocusItem = null;")));
}

TEST_CASE("QML: page tree shortcut moves focus between tree and editor", "[qml][sidebar]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(main.contains(QStringLiteral(
        "sequences: [ShortcutPreferences.focusPageTreeShortcut, \"Meta+E\"]\n        onActivated: root.togglePageTreeFocus()")));
    const auto toggle = QRegularExpression(QStringLiteral(
        R"(function togglePageTreeFocus\(\) \{[\s\S]*?\n    \})")).match(main);
    const auto focusHelper = QRegularExpression(QStringLiteral(
        R"(function focusInPageTree\(\) \{[\s\S]*?\n    \})")).match(main);
    REQUIRE(toggle.hasMatch());
    REQUIRE(focusHelper.hasMatch());
    QJSEngine engine;
    engine.evaluate(QStringLiteral(
        "var GeneralPreferences = { autoHidePageTree: true };"
        "var sidebar = {}; var treeChild = { parent: sidebar }; var editor = {}; var last = '';"
        "var pageTree = { focusTree: function() { last = 'tree' } };"
        "var root = { sidebarCollapsed: false, activeFocusItem: editor,"
        "  focusActiveEditor: function() { last = 'editor' } };"));
    REQUIRE(!engine.evaluate(focusHelper.captured()).isError());
    REQUIRE(!engine.evaluate(toggle.captured()).isError());
    engine.evaluate(QStringLiteral("root.focusInPageTree = focusInPageTree;"));
    const auto press = [&](const QString& setup) {
        engine.evaluate(setup + QStringLiteral("; last = '';"));
        REQUIRE(!engine.evaluate(QStringLiteral("togglePageTreeFocus()")).isError());
        return engine.evaluate(QStringLiteral("(root.sidebarCollapsed ? 'hidden:' : 'shown:') + last")).toString();
    };
    // Auto-hide on: open unfocused tree (startup) -> focus it; focused tree -> hide and go to the editor.
    REQUIRE(press(QStringLiteral("root.sidebarCollapsed = false; root.activeFocusItem = editor")) == QStringLiteral("shown:tree"));
    REQUIRE(press(QStringLiteral("root.activeFocusItem = treeChild")) == QStringLiteral("hidden:editor"));
    REQUIRE(press(QStringLiteral("root.activeFocusItem = editor")) == QStringLiteral("shown:tree"));
    // Auto-hide off: focus moves between tree and editor; the tree stays open.
    REQUIRE(press(QStringLiteral("GeneralPreferences.autoHidePageTree = false; root.sidebarCollapsed = false; root.activeFocusItem = editor"))
            == QStringLiteral("shown:tree"));
    REQUIRE(press(QStringLiteral("root.activeFocusItem = treeChild")) == QStringLiteral("shown:editor"));
    // Auto-hide off, tree hidden with the toggle-sidebar shortcut -> show and focus it.
    REQUIRE(press(QStringLiteral("root.sidebarCollapsed = true; root.activeFocusItem = editor")) == QStringLiteral("shown:tree"));
}

TEST_CASE("QML: Desktop sidebar toggle button collapses left panel", "[qml][sidebar]") {
    const auto contents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!contents.isEmpty());

    const auto marker = QStringLiteral("objectName: \"sidebarToggleButton\"");
    const auto markerPos = contents.indexOf(marker);
    REQUIRE(markerPos >= 0);

    // Keep this intentionally local to the specific button, since other parts of Main.qml
    // still use newNotebookDialog.open() (e.g. mobile header).
    const auto local = contents.mid(markerPos, 2500);
    REQUIRE(containsRegex(local, QRegularExpression(QStringLiteral(R"(onClicked:\s*sidebarCollapsed\s*=\s*!sidebarCollapsed)"))));
    REQUIRE(containsRegex(
        local,
        QRegularExpression(QStringLiteral(R"(text:\s*"⟨")"))));
    REQUIRE(contents.contains(QStringLiteral("objectName: \"sidebarActionsToggleButton\"")));
    REQUIRE(containsRegex(
        contents,
        QRegularExpression(QStringLiteral(R"(onClicked:\s*sidebarActionsCollapsed\s*=\s*!sidebarActionsCollapsed)"))));
    REQUIRE(!local.contains(QStringLiteral("newNotebookDialog.open")));
}

TEST_CASE("QML: collapsed page tree leaves only an editor pull tab", "[qml][sidebar][pull-tab]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    const auto sidebarStart = main.indexOf(QStringLiteral("id: sidebar"));
    REQUIRE(sidebarStart >= 0);
    const auto sidebar = main.mid(sidebarStart, main.indexOf(QStringLiteral("// Main content"), sidebarStart) - sidebarStart);
    REQUIRE(sidebar.contains(QStringLiteral("visible: !sidebarCollapsed")));
    REQUIRE(sidebar.contains(QStringLiteral("SplitView.preferredWidth: root.pageTreeSidebarWidth")));
    REQUIRE_FALSE(sidebar.contains(QStringLiteral("sidebarCollapsed ? ThemeManager.sidebarCollapsedWidth")));
    REQUIRE(sidebar.contains(QStringLiteral("visible: !sidebarCollapsed && !sidebarActionsCollapsed")));
    const auto pullStart = main.indexOf(QStringLiteral("id: sidebarPullTab"));
    REQUIRE(pullStart >= 0);
    const auto pull = main.mid(pullStart, main.indexOf(QStringLiteral("// Desktop layout using SplitView"), pullStart) - pullStart);
    REQUIRE(pull.contains(QStringLiteral("visible: !root.isMobile && root.sidebarCollapsed")));
    REQUIRE(pull.contains(QStringLiteral("anchors.top: desktopHeader.bottom")));
    REQUIRE(pull.contains(QStringLiteral("text: \"☰\"")));
    REQUIRE(pull.contains(QStringLiteral("radius: ThemeManager.radiusMedium")));
    REQUIRE(pull.contains(QStringLiteral("topLeftRadius: 0")));
    REQUIRE(pull.contains(QStringLiteral("bottomLeftRadius: 0")));
    REQUIRE(pull.contains(QStringLiteral("root.sidebarCollapsed = false")));
    REQUIRE(pull.contains(QStringLiteral("sidebar.forceActiveFocus()")));
    REQUIRE_FALSE(pull.contains(QStringLiteral("DesktopSidebarActions")));
}

TEST_CASE("QML: pull tab restores the page tree and transfers focus", "[qml][sidebar][pull-tab]") {
    zinc::ui::registerQmlTypes();
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    const auto start = main.indexOf(QStringLiteral("    ToolButton {\n        id: sidebarPullTab"));
    REQUIRE(start >= 0);
    const auto button = main.mid(start, main.indexOf(QStringLiteral("    // Desktop layout using SplitView"), start) - start);
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData((QStringLiteral(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            id: root
            width: 400; height: 600; visible: true
            property bool isMobile: false
            property bool sidebarCollapsed: true
            property int editorMode: 0
            property bool pageGraphVisible: false
            property var blockEditor: testEditor
            QtObject {
                id: testEditor
                property bool formattingBarCollapsed: true
                property real compactHeaderCenterY: 36
                property int topOverlayReservedHeight: 0
            }
            Item { id: desktopHeader; width: parent.width; height: 56 }
            Item { id: sidebar; objectName: "sidebar"; visible: !root.sidebarCollapsed }
    )") + button + QStringLiteral("}")).toUtf8(), QUrl("qrc:/qt/qml/zinc/PullTabTest.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    QTest::qWait(30);
    auto* pull = host->findChild<QQuickItem*>(QStringLiteral("sidebarPullTab"));
    auto* sidebar = host->findChild<QQuickItem*>(QStringLiteral("sidebar"));
    REQUIRE(pull);
    REQUIRE(sidebar);
    CHECK(pull->isVisible());
    CHECK(pull->x() == 0);
    CHECK(pull->y() >= 56);
    CHECK(pull->y() == 56 + 12);
    const auto initialY = pull->y();
    auto* editor = host->property("blockEditor").value<QObject*>();
    REQUIRE(editor);
    editor->setProperty("compactHeaderCenterY", 400);
    editor->setProperty("topOverlayReservedHeight", 200);
    QTest::qWait(30);
    CHECK(pull->y() == initialY);
    CHECK(pull->property("text").toString() == QStringLiteral("☰"));
    CHECK_FALSE(sidebar->isVisible());
    REQUIRE(QMetaObject::invokeMethod(pull, "clicked"));
    CHECK_FALSE(host->property("sidebarCollapsed").toBool());
    CHECK_FALSE(pull->isVisible());
    CHECK(sidebar->isVisible());
    CHECK(sidebar->hasFocus());
    host->setProperty("sidebarCollapsed", true);
    host->setProperty("isMobile", true);
    CHECK_FALSE(pull->isVisible());
}


TEST_CASE("QML: date picker opens with OK focused", "[qml][date-picker]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            width: 480; height: 800; visible: true
            DatePickerPopup { id: picker; objectName: "picker" }
            SlashMenu {
                id: menu
                objectName: "menu"
                onCommandSelected: function(command) { picker.open() }
            }
        }
    )", QUrl("qrc:/qt/qml/zinc/DatePickerFocusTest.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    auto* window = qobject_cast<QQuickWindow*>(host.get());
    REQUIRE(window);
    auto* picker = host->findChild<QObject*>("picker");
    REQUIRE(picker);
    auto* menu = host->findChild<QObject*>("menu");
    auto* commands = host->findChild<QQuickItem*>("slashMenuCommandList");
    REQUIRE(menu);
    REQUIRE(commands);
    for (bool includeTime : {false, true}) {
        for (auto confirmKey : {Qt::Key_Return, Qt::Key_Enter, Qt::Key_Space}) {
            CAPTURE(includeTime, confirmKey);
            picker->setProperty("includeTime", includeTime);
            REQUIRE(QMetaObject::invokeMethod(menu, "show",
                Q_ARG(QVariant, QVariant()), Q_ARG(QVariant, includeTime ? "datetime" : "date")));
            QTest::qWait(200);
            commands->forceActiveFocus();
            QTest::keyClick(window, Qt::Key_Return);
            QTest::qWait(200);
            auto* focused = window->activeFocusItem();
            REQUIRE(focused);
            REQUIRE(focused->property("text").toString() == "OK");
            REQUIRE(focused->property("highlighted").toBool());
            QTest::keyClick(window, confirmKey);
            QTest::qWait(200);
            REQUIRE_FALSE(picker->property("visible").toBool());
        }
    }
}

TEST_CASE("QML: first mobile return to the tree reveals the open page once", "[qml][mobile][pagetree][reveal]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(main.contains(QStringLiteral("onBusyChanged: scheduleLater(root.revealCurrentPageInMobileTreeIfPending)")));
    REQUIRE(containsRegex(main, QRegularExpression(QStringLiteral(
        R"(function applyStartupPageMobile\(\) \{[\s\S]*?root\.mobilePageTreeRevealPending = true[\s\S]*?restoreEditorTabLayoutIfEnabled)"))));

    const auto function = QRegularExpression(QStringLiteral(
        R"(function revealCurrentPageInMobileTreeIfPending\(\) \{[\s\S]*?\n    \})")).match(main);
    REQUIRE(function.hasMatch());
    QJSEngine engine;
    engine.evaluate(QStringLiteral(
        "var revealed = []; var isMobile = true;"
        "var mobileStack = { depth: 2, busy: false };"
        "var root = { mobilePageTreeRevealPending: true, currentPage: { id: 'startup' },"
        "  mobilePageTreeItem: { revealPage: function(id) { revealed.push(id); return true } } };"));
    const auto result = engine.evaluate(function.captured(0) + QStringLiteral(R"(
        revealCurrentPageInMobileTreeIfPending();          // editor still open
        mobileStack.depth = 1; mobileStack.busy = true;
        revealCurrentPageInMobileTreeIfPending();          // pop transition running
        mobileStack.busy = false;
        revealCurrentPageInMobileTreeIfPending();          // first arrival
        root.currentPage = { id: 'other' };
        revealCurrentPageInMobileTreeIfPending();          // later arrivals keep the user's scroll
        JSON.stringify({ revealed: revealed, pending: root.mobilePageTreeRevealPending });
    )"));
    INFO(result.toString().toStdString());
    REQUIRE_FALSE(result.isError());
    REQUIRE(result.toString() == QStringLiteral(R"({"revealed":["startup"],"pending":false})"));
}
