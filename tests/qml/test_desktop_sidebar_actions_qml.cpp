#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QRegularExpression>
#include <QString>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>
#include <memory>
#include <utility>
#include "ui/LocaleManager.hpp"
#include "ui/qml_types.hpp"
#include <QLocale>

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

TEST_CASE("QML: Desktop sidebar actions are grouped and responsive", "[qml][sidebar]") {
    const auto actions = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/DesktopSidebarActions.qml"));
    REQUIRE(!actions.isEmpty());
    REQUIRE(actions.contains(QStringLiteral("desktopRowTop")));
    REQUIRE(actions.contains(QStringLiteral("desktopRowBottom")));
    REQUIRE(actions.contains(QStringLiteral("desktopNewPageButton")));
    REQUIRE(actions.contains(QStringLiteral("desktopFindButton")));
    REQUIRE(actions.contains(QStringLiteral("desktopGraphButton")));
    REQUIRE(actions.contains(QStringLiteral("desktopNewNotebookButton")));
    REQUIRE(actions.contains(QStringLiteral("desktopSortButton")));
    REQUIRE(actions.contains(QStringLiteral("desktopSortCollapseGroup")));
    REQUIRE(actions.contains(QStringLiteral("function _labelMinButtonWidth")));
    REQUIRE(actions.contains(QStringLiteral("property bool debugResizeLogging: false")));
    REQUIRE(actions.contains(QStringLiteral("function _debugLogResizeState(source)")));
    REQUIRE(actions.contains(QStringLiteral("console.log(\"SIDEBAR_RESIZE:\"")));
    REQUIRE(actions.contains(QStringLiteral("FontMetrics {")));
    REQUIRE(actions.contains(QStringLiteral("_newPageMinButtonWidth")));
    REQUIRE(actions.contains(QStringLiteral("_findMinButtonWidth")));
    REQUIRE(actions.contains(QStringLiteral("_graphMinButtonWidth")));
    REQUIRE(actions.contains(QStringLiteral("_newNotebookMinButtonWidth")));
    REQUIRE(actions.contains(QStringLiteral("_sortMinButtonWidth")));
    REQUIRE(actions.contains(QStringLiteral("visible: newPageButton.width >= root._newPageMinButtonWidth")));
    REQUIRE(actions.contains(QStringLiteral("visible: findButton.width >= root._findMinButtonWidth")));
    REQUIRE(actions.contains(QStringLiteral("visible: graphButton.width >= root._graphMinButtonWidth")));
    REQUIRE(actions.contains(QStringLiteral("visible: newNotebookButton.width >= root._newNotebookMinButtonWidth")));
    REQUIRE(actions.contains(QStringLiteral("visible: sortButton.width >= root._sortMinButtonWidth")));
    REQUIRE(!actions.contains(QStringLiteral("TextMetrics {")));
    REQUIRE(!actions.contains(QStringLiteral("desktopCollapseButton")));
    REQUIRE(!actions.contains(QStringLiteral("signal collapseRequested")));

    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());
    REQUIRE(main.contains(QStringLiteral("DesktopSidebarActions {")));
    REQUIRE(containsRegex(main, QRegularExpression(QStringLiteral(R"(property bool sidebarActionsCollapsed:\s*false)"))));
    REQUIRE(containsRegex(main, QRegularExpression(QStringLiteral(R"(property bool pageGraphVisible:\s*false)"))));
    REQUIRE(containsRegex(main, QRegularExpression(QStringLiteral(R"(collapsed:\s*sidebarActionsCollapsed)"))));
    REQUIRE(main.contains(QStringLiteral("onGraphRequested: root.pageGraphVisible = !root.pageGraphVisible")));
    REQUIRE(main.contains(QStringLiteral("PageGraphView {")));
    REQUIRE(main.contains(QStringLiteral("objectName: \"pageGraphView\"")));

    const auto graphView = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/PageGraphView.qml"));
    REQUIRE(!graphView.isEmpty());
    REQUIRE(graphView.contains(QStringLiteral("objectName: \"pageGraphAllNotebooksCheckBox\"")));
    REQUIRE(graphView.contains(QStringLiteral("property bool showAllNotebooks: false")));
    REQUIRE(graphView.contains(QStringLiteral("PageGraphController.localGraph(")));
    REQUIRE(graphView.contains(QStringLiteral("_linkedAllNotebooksNodeLimit")));
    REQUIRE(graphView.contains(QStringLiteral("function forceStep()")));
    REQUIRE(graphView.contains(QStringLiteral("root._draggedPageId = node.id || \"\"")));
    REQUIRE(graphView.contains(QStringLiteral("readonly property int _allPairsSimulationNodeLimit")));
    REQUIRE(graphView.contains(QStringLiteral("readonly property int _maxPairsPerTick")));
    REQUIRE(graphView.contains(QStringLiteral("function resetGraphLayout()")));
    REQUIRE(graphView.contains(QStringLiteral("objectName: \"pageGraphResetLayoutButton\"")));
    REQUIRE(graphView.contains(QStringLiteral("objectName: \"pageGraphPhysicsControls\"")));
    REQUIRE(graphView.contains(QStringLiteral("property bool physicsControlsCollapsed: false")));
    REQUIRE(graphView.contains(QStringLiteral("objectName: \"pageGraphPhysicsCollapseButton\"")));
    REQUIRE(graphView.contains(QStringLiteral("objectName: \"pageGraphPhysicsSlider\"")));
    REQUIRE(graphView.contains(QStringLiteral("objectName: \"pageGraphPhysicsMaxInput\"")));
    REQUIRE(graphView.contains(QStringLiteral("property real linkStrengthMax: 0.2")));
    REQUIRE(graphView.contains(QStringLiteral("function cachedPositionsAreUsable")));
    REQUIRE(graphView.contains(QStringLiteral("collisionPadding")));
    REQUIRE(graphView.contains(QStringLiteral("Math.max(0.02")));
    REQUIRE(!graphView.contains(QStringLiteral("ToolTip.text: node.title")));
    REQUIRE(main.contains(QStringLiteral("objectName: \"sidebarActionsToggleButton\"")));
    REQUIRE(containsRegex(main, QRegularExpression(QStringLiteral(R"(onClicked:\s*sidebarActionsCollapsed\s*=\s*!sidebarActionsCollapsed)"))));

    // Desktop pageTree should hide its own top controls to avoid duplicating the actions.
    const auto pageTreeMarker = QStringLiteral("objectName: \"pageTree\"");
    const auto pageTreePos = main.indexOf(pageTreeMarker);
    REQUIRE(pageTreePos >= 0);
    const auto local = main.mid(pageTreePos, 1200);
    REQUIRE(containsRegex(local, QRegularExpression(QStringLiteral(R"(showNewNotebookButton:\s*false)"))));
    REQUIRE(containsRegex(local, QRegularExpression(QStringLiteral(R"(showSortButton:\s*false)"))));

    const auto pageTreeQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/PageTree.qml"));
    REQUIRE(!pageTreeQml.isEmpty());
    REQUIRE(pageTreeQml.contains(QStringLiteral("property bool showSortButton")));
    REQUIRE(containsRegex(pageTreeQml,
        QRegularExpression(QStringLiteral(
            R"(visible:\s*root\.showNewPageButton\s*\|\|\s*root\.showNewNotebookButton\s*\|\|\s*root\.showSortButton)"))));
}

TEST_CASE("QML: desktop header spans sidebar and editor", "[qml][desktop-header]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    const auto headerStart = main.indexOf(QStringLiteral("id: desktopHeader"));
    const auto splitStart = main.indexOf(QStringLiteral("// Desktop layout using SplitView"));
    REQUIRE(headerStart >= 0);
    REQUIRE(splitStart > headerStart);
    const auto header = main.mid(headerStart, splitStart - headerStart);
    REQUIRE(header.contains(QStringLiteral("anchors.left: parent.left")));
    REQUIRE(header.contains(QStringLiteral("anchors.right: parent.right")));
    REQUIRE(header.contains(QStringLiteral("objectName: \"desktopZincLogo\"")));
    REQUIRE(header.contains(QStringLiteral("objectName: \"editorTabBar\"")));
    const auto settings = header.indexOf(QStringLiteral("objectName: \"desktopSettingsButton\""));
    const auto back = header.indexOf(QStringLiteral("id: viewHistoryBackButton"));
    REQUIRE(settings >= 0);
    REQUIRE(back > settings);
    REQUIRE(header.contains(QStringLiteral("onClicked: settingsDialog.open()")));
    REQUIRE(main.mid(splitStart).contains(QStringLiteral("anchors.top: desktopHeader.bottom")));
    const auto sidebar = main.mid(splitStart, main.indexOf(QStringLiteral("// Main content")) - splitStart);
    REQUIRE_FALSE(sidebar.contains(QStringLiteral("text: \"Z\"")));
    REQUIRE(sidebar.contains(QStringLiteral("showSettings: false")));
}

TEST_CASE("QML: desktop header controls fit resized windows", "[qml][desktop-header]") {
    zinc::ui::registerQmlTypes();
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    const auto start = main.indexOf(QStringLiteral("    Rectangle {\n        id: desktopHeader"));
    REQUIRE(start >= 0);
    const auto header = main.mid(start, main.indexOf(QStringLiteral("    // Desktop layout using SplitView"), start) - start);
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData((QStringLiteral(R"(
        import QtQuick
        import QtQuick.Controls
        import QtQuick.Controls.Material
        import QtQuick.Layouts
        import zinc
        ApplicationWindow {
            id: root
            width: 1200; height: 800; visible: true
            property bool isMobile: false
            property bool sidebarCollapsed: false
            Item { id: sidebar }
            property bool databaseActive: true
            property var currentPage: null
            property bool shouldShowEditorTabDropTarget: false
            property var editorTabs: [
                { tabId: "a", pageId: "a", title: "First" },
                { tabId: "b", pageId: "b", title: "Second" }
            ]
            property string draggingEditorTabId: ""
            property string activeEditorTabId: ""
            function canSetPageFullWidth(pageId) { return false }
            function pageFullWidth(pageId) { return false }
            function togglePageFullWidth(pageId) {}
            property int editorMode: 0
            property bool pageGraphVisible: false
            property var blockEditor: testEditor
            QtObject { id: testEditor; property bool formattingBarCollapsed: false }
            QtObject { id: shortcutsDialog; objectName: "shortcutsDialog"; property bool opened: false; function open() { opened = true } }
            function editorModeToggleLabel() { return "Markdown" }
            function displayPageTitle(pageId, title) { return title }
            function menuShortcutLabel(text, shortcut) { return isMobile || !shortcut ? text : text + "    " + shortcut }
            QtObject { id: settingsDialog; objectName: "settingsDialog"; property bool opened: false; function open() { opened = true } }
    )") + header + QStringLiteral("}" )).toUtf8(), QUrl("qrc:/qt/qml/zinc/HeaderTest.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    auto* window = qobject_cast<QQuickWindow*>(host.get());
    REQUIRE(window);
    auto* headerItem = host->findChild<QQuickItem*>(QStringLiteral("desktopHeader"));
    auto* logo = host->findChild<QQuickItem*>(QStringLiteral("desktopZincLogo"));
    auto* settings = host->findChild<QQuickItem*>(QStringLiteral("desktopSettingsButton"));
    auto* menu = host->findChild<QQuickItem*>(QStringLiteral("desktopEditorMenuButton"));
    auto* tabs = host->findChild<QQuickItem*>(QStringLiteral("editorTabBar"));
    REQUIRE(headerItem);
    REQUIRE(logo);
    REQUIRE(settings);
    REQUIRE(menu);
    REQUIRE(tabs);
    auto* formatting = host->findChild<QObject*>(QStringLiteral("zincFormattingBarMenuItem"));
    auto* settingsEntry = host->findChild<QObject*>(QStringLiteral("zincSettingsMenuItem"));
    auto* shortcutsEntry = host->findChild<QObject*>(QStringLiteral("zincKeyboardShortcutsMenuItem"));
    REQUIRE(formatting);
    REQUIRE(settingsEntry);
    REQUIRE(shortcutsEntry);
    auto* pageTreeEntry = host->findChild<QObject*>(QStringLiteral("zincPageTreeMenuItem"));
    REQUIRE(pageTreeEntry);
    CHECK(pageTreeEntry->property("text").toString() == QStringLiteral("Hide page tree"));
    REQUIRE(QMetaObject::invokeMethod(pageTreeEntry, "triggered"));
    CHECK(host->property("sidebarCollapsed").toBool());
    CHECK(pageTreeEntry->property("text").toString() == QStringLiteral("Show page tree"));
    REQUIRE(QMetaObject::invokeMethod(pageTreeEntry, "triggered"));
    CHECK_FALSE(host->property("sidebarCollapsed").toBool());
    auto* zincMenu = host->findChild<QObject*>(QStringLiteral("zincMenu"));
    REQUIRE(zincMenu);
    for (const auto& entry : {std::pair{formatting, QStringLiteral("Ctrl+Shift+M")},
                              std::pair{settingsEntry, QStringLiteral("Ctrl+Alt+S")},
                              std::pair{shortcutsEntry, QStringLiteral("Ctrl+/")},
                              std::pair{pageTreeEntry, QStringLiteral("Ctrl+\\")}}) {
        const auto menuName = entry.first == settingsEntry ? QStringLiteral("zincMenu")
            : entry.first == shortcutsEntry ? QStringLiteral("zincHelpMenu") : QStringLiteral("zincViewMenu");
        auto* popup = host->findChild<QObject*>(menuName);
        REQUIRE(popup);
        window->setWidth(400);
        REQUIRE(QMetaObject::invokeMethod(logo, "clicked"));
        QTest::qWait(30);
        if (popup != zincMenu)
            REQUIRE(QMetaObject::invokeMethod(popup, "open"));
        QTest::qWait(30);
        auto* label = entry.first->property("contentItem").value<QObject*>();
        REQUIRE(label);
        CHECK(label->property("text").toString().contains(entry.second));
        auto* textItem = qobject_cast<QQuickItem*>(label);
        REQUIRE(textItem);
        CHECK(textItem->width() >= textItem->implicitWidth());
        CHECK(popup->property("width").toDouble() <= window->width());
        REQUIRE(QMetaObject::invokeMethod(zincMenu, "close"));
        QTest::qWait(30);
    }
    REQUIRE(QMetaObject::invokeMethod(logo, "clicked"));
    CHECK(zincMenu->property("visible").toBool());
    REQUIRE(QMetaObject::invokeMethod(zincMenu, "close"));
    window->requestActivate();
    QTest::qWait(30);
    QTest::keyClick(window, Qt::Key_F, Qt::AltModifier);
    QTest::qWait(30);
    CHECK(zincMenu->property("visible").toBool());
    REQUIRE(QMetaObject::invokeMethod(zincMenu, "close"));
    auto* editor = host->property("blockEditor").value<QObject*>();
    REQUIRE(editor);
    CHECK(formatting->property("text").toString() == QStringLiteral("Hide formatting bar"));
    REQUIRE(QMetaObject::invokeMethod(formatting, "triggered"));
    CHECK(editor->property("formattingBarCollapsed").toBool());
    CHECK(formatting->property("text").toString() == QStringLiteral("Show formatting bar"));
    REQUIRE(QMetaObject::invokeMethod(formatting, "triggered"));
    CHECK_FALSE(editor->property("formattingBarCollapsed").toBool());
    host->setProperty("editorMode", 1);
    CHECK_FALSE(formatting->property("enabled").toBool());
    host->setProperty("editorMode", 0);
    REQUIRE(QMetaObject::invokeMethod(settingsEntry, "triggered"));
    CHECK(host->findChild<QObject*>(QStringLiteral("settingsDialog"))->property("opened").toBool());
    REQUIRE(QMetaObject::invokeMethod(shortcutsEntry, "triggered"));
    CHECK(host->findChild<QObject*>(QStringLiteral("shortcutsDialog"))->property("opened").toBool());
    REQUIRE(!logo->childItems().isEmpty());
    auto* logoText = logo->property("contentItem").value<QObject*>();
    REQUIRE(logoText);
    CHECK(logoText->property("color").value<QColor>() == QColor(Qt::white));
    CHECK(tabs->childItems().size() == 1); // The scrolling strip.
    const auto buttons = settings->parentItem()->childItems();
    REQUIRE(buttons.size() == 5);
    for (const auto width : {400, 900, 1200}) {
        window->setWidth(width);
        for (const auto showTabs : {false, true}) {
            host->setProperty("shouldShowEditorTabDropTarget", showTabs);
            QTest::qWait(30);
            CHECK(headerItem->width() == width);
            CHECK(logo->width() == 28);
            CHECK(logo->height() == 28);
            CHECK(headerItem->height() >= settings->height());
            CHECK(logo->mapToItem(headerItem, QPointF()).x() >= 0);
            CHECK(settings->mapToItem(headerItem, QPointF()).x() >= logo->x() + logo->width());
            CHECK(menu->mapToItem(headerItem, QPointF(menu->width(), 0)).x() <= width);
            CHECK(tabs->isVisible() == showTabs);
            const auto centerY = logo->mapToItem(headerItem, QPointF(0, logo->height() / 2)).y();
            for (auto* button : buttons) {
                CHECK(button->height() == 32);
                CHECK(button->mapToItem(headerItem, QPointF(0, button->height() / 2)).y() == centerY);
                if (button->property("text").toString() != QStringLiteral("Markdown")) {
                    CHECK(button->width() == 32);
                }
            }
            if (showTabs) {
                QQuickItem* tab = nullptr;
                auto* tabRow = tabs->childItems().first()->property("tabRow").value<QQuickItem*>();
                REQUIRE(tabRow);
                for (auto* item : tabRow->childItems()) {
                    if (item->objectName() == QStringLiteral("editorTabDelegate")) tab = item;
                }
                REQUIRE(tab);
                CHECK(tab->width() < 112);
                CHECK(tab->mapToItem(headerItem, QPointF(0, tab->height() / 2)).y() == centerY);
                CHECK(tabs->mapToItem(headerItem, QPointF(tabs->width(), 0)).x()
                      <= settings->mapToItem(headerItem, QPointF()).x());
            }
        }
    }
}

TEST_CASE("QML: header tabs are compact and mode labels have tooltips", "[qml][compact-header]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    for (const auto* id : {"mobileTabRow", "tabRow", "poppedTabButtonRow"}) {
        const auto start = main.indexOf(QStringLiteral("id: ") + id + "\n");
        REQUIRE(start >= 0);
        const auto row = main.mid(start, main.indexOf(QStringLiteral("onClicked:"), start) - start);
        CHECK_FALSE(row.contains(QStringLiteral("text: modelData.icon")));
        CHECK(row.contains(QStringLiteral("anchors.rightMargin: 0")));
        CHECK(row.contains(QStringLiteral("spacing: 0")));
    }
    for (const auto* id : {"mobileEditorTabFlow", "editorTabFlow", "poppedTabRow"}) {
        const auto start = main.indexOf(QStringLiteral("id: ") + id + "\n");
        REQUIRE(start >= 0);
        CHECK(main.mid(start, main.indexOf(QStringLiteral("Repeater {"), start) - start)
                  .contains(QStringLiteral("spacing: 0")));
    }
    CHECK(main.contains(QStringLiteral("return root.editorMode === 1 ? qsTr(\"Hy\") : qsTr(\"MD\")")));
    CHECK(main.count(QStringLiteral("ToolTip.text: root.editorMode === 1 ? qsTr(\"Hybrid\") : qsTr(\"Markdown\")")) == 2);
}

TEST_CASE("QML: tab strip scrolls and reveals the active tab", "[qml][tab-scroll]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import zinc
        import "qrc:/qt/qml/zinc/qml/components"
        Item {
            width: 200; height: 34
            property alias activeTabId: strip.activeTabId
            ScrollableTabStrip {
                id: strip; objectName: "strip"; anchors.fill: parent
                activeTabId: "0"; tabRow: row
                Row {
                    id: row
                    Repeater {
                        model: 10
                        Rectangle { property string tabId: String(index); width: 80; height: 32 }
                    }
                }
            }
        }
    )", QUrl("qrc:/qt/qml/zinc/TabScrollTest.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    auto* strip = host->findChild<QQuickItem*>("strip");
    auto* viewport = host->findChild<QQuickItem*>("tabViewport");
    auto* left = host->findChild<QQuickItem*>("scrollTabsLeft");
    auto* right = host->findChild<QQuickItem*>("scrollTabsRight");
    REQUIRE(strip); REQUIRE(viewport); REQUIRE(left); REQUIRE(right);
    QTest::qWait(30);
    CHECK_FALSE(left->isEnabled());
    CHECK(right->isEnabled());
    REQUIRE(QMetaObject::invokeMethod(right, "clicked"));
    CHECK(viewport->property("contentX").toReal() > 0);
    host->setProperty("activeTabId", "9");
    QTest::qWait(30);
    CHECK(viewport->property("contentX").toReal() + viewport->width() >= 800);
    host->setProperty("width", 160);
    QTest::qWait(30);
    CHECK(viewport->property("contentX").toReal() + viewport->width() >= 800);
    host->setProperty("activeTabId", "0");
    QTest::qWait(30);
    CHECK(viewport->property("contentX").toReal() == 0);
    host->setProperty("width", 900);
    QTest::qWait(30);
    CHECK_FALSE(left->isVisible());
    CHECK_FALSE(right->isVisible());
}

TEST_CASE("QML: primary sidebar labels fit the default width in every language", "[qml][sidebar][i18n]") {
    zinc::ui::registerQmlTypes();
    auto& manager = zinc::ui::LocaleManager::instance();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import zinc
        Window {
            width: 400; height: 100; visible: true
            property alias actions: actions
            DesktopSidebarActions { id: actions; width: ThemeManager.sidebarWidth; height: implicitHeight }
        }
    )", QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/SidebarLabelWidthHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(component.errorString().toStdString());
    std::unique_ptr<QObject> window(component.create());
    REQUIRE(window);
    auto* actions = window->property("actions").value<QQuickItem*>();
    REQUIRE(actions);

    const auto label = [&](const char* button, const QString& text) -> QQuickItem* {
        auto* item = actions->findChild<QQuickItem*>(QString::fromLatin1(button));
        if (!item) return nullptr;
        for (auto* child : item->findChildren<QQuickItem*>()) {
            if (child->property("text").toString() == text) return child;
        }
        return nullptr;
    };
    const auto buttonWidth = [&](const char* button) {
        auto* item = actions->findChild<QQuickItem*>(QString::fromLatin1(button));
        return item ? item->width() : 0.0;
    };

    struct Expected { const char* lang; QString newPage; QString newNotebook; };
    const Expected cases[] = {
        {"en", QStringLiteral("New Page"), QStringLiteral("New Notebook")},
        {"ja", QStringLiteral("新しいページ"), QStringLiteral("新しいノートブック")},
    };
    for (const auto& expected : cases) {
        INFO(expected.lang);
        manager.setLanguage(QString::fromLatin1(expected.lang));
        engine.retranslate();
        QTest::qWait(20);
        auto* newPage = label("desktopNewPageButton", expected.newPage);
        auto* newNotebook = label("desktopNewNotebookButton", expected.newNotebook);
        REQUIRE(newPage);
        REQUIRE(newNotebook);
        CHECK(newPage->isVisible());
        CHECK(newNotebook->isVisible());
        // The secondary buttons give way but keep room for their icons.
        CHECK(buttonWidth("desktopFindButton") >= 24);
        CHECK(buttonWidth("desktopTodayButton") >= 24);
        CHECK(buttonWidth("desktopGraphButton") >= 24);
        CHECK(buttonWidth("desktopSortButton") >= 24);
    }
    manager.setLanguage(QStringLiteral("en"));
    QLocale::setDefault(QLocale(QLocale::English, QLocale::UnitedStates));
}
