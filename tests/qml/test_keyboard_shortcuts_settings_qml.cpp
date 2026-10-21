#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QJSEngine>
#include <QRegularExpression>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QQuickItem>
#include <QTest>
#include <memory>
#include "ui/qml_types.hpp"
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

TEST_CASE("QML: SettingsDialog exposes keyboard shortcuts settings page", "[qml][settings][shortcuts]") {
    const auto dialogContents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/SettingsDialog.qml"));
    REQUIRE(!dialogContents.isEmpty());

    REQUIRE(dialogContents.contains(QStringLiteral("label: qsTr(\"Shortcuts\")")));
    REQUIRE(dialogContents.contains(QStringLiteral("SettingsPages.KeyboardShortcutsSettingsPage {}")));
}

TEST_CASE("QML: Keyboard shortcuts settings page supports modal key capture", "[qml][settings][shortcuts]") {
    const auto pageContents =
        readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/KeyboardShortcutsSettingsPage.qml"));
    REQUIRE(!pageContents.isEmpty());

    REQUIRE(pageContents.contains(QStringLiteral("id: shortcutCaptureDialog")));
    REQUIRE(pageContents.contains(QStringLiteral("Keys.onPressed")));
    REQUIRE(pageContents.contains(QStringLiteral("ThemeManager.borderLight")));
    REQUIRE(pageContents.contains(QStringLiteral("Qt.Key_Escape")));
    REQUIRE(pageContents.contains(QStringLiteral("shortcutCaptureDialog.close()")));
    REQUIRE(pageContents.contains(QStringLiteral("text: qsTr(\"Set\")")));
    REQUIRE(pageContents.contains(QStringLiteral("text: qsTr(\"Cancel\")")));
    REQUIRE(pageContents.contains(QStringLiteral("ShortcutPreferences")));
}

TEST_CASE("QML: Keyboard shortcuts settings lists history navigation shortcuts", "[qml][settings][shortcuts]") {
    const auto prefsContents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/preferences/ShortcutPreferences.qml"));
    REQUIRE(!prefsContents.isEmpty());
    REQUIRE(prefsContents.contains(QStringLiteral("property string navigateBackShortcut: \"Ctrl+Alt+Left\"")));
    REQUIRE(prefsContents.contains(QStringLiteral("property string navigateForwardShortcut: \"Ctrl+Alt+Right\"")));
    REQUIRE(prefsContents.contains(QStringLiteral("onNavigateBackShortcutChanged")));
    REQUIRE(prefsContents.contains(QStringLiteral("onNavigateForwardShortcutChanged")));

    const auto pageContents =
        readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/KeyboardShortcutsSettingsPage.qml"));
    REQUIRE(!pageContents.isEmpty());
    REQUIRE(pageContents.contains(QStringLiteral("{ key: \"navigateBackShortcut\", label: qsTr(\"Navigate back\") }")));
    REQUIRE(pageContents.contains(QStringLiteral("{ key: \"navigateForwardShortcut\", label: qsTr(\"Navigate forward\") }")));
    REQUIRE(pageContents.contains(QStringLiteral("case \"navigateBackShortcut\": return ShortcutPreferences.navigateBackShortcut")));
    REQUIRE(pageContents.contains(QStringLiteral("case \"navigateForwardShortcut\": return ShortcutPreferences.navigateForwardShortcut")));
    REQUIRE(pageContents.contains(QStringLiteral("case \"navigateBackShortcut\": ShortcutPreferences.navigateBackShortcut = sequence; break")));
    REQUIRE(pageContents.contains(QStringLiteral("case \"navigateForwardShortcut\": ShortcutPreferences.navigateForwardShortcut = sequence; break")));
}

TEST_CASE("QML: Keyboard shortcut help defaults to unshifted slash", "[qml][settings][shortcuts]") {
    const auto prefsContents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/preferences/ShortcutPreferences.qml"));
    REQUIRE(!prefsContents.isEmpty());

    REQUIRE(prefsContents.contains(QStringLiteral("property string showShortcutHelpShortcut: \"Ctrl+/\"")));
    REQUIRE_FALSE(prefsContents.contains(QStringLiteral("property string showShortcutHelpShortcut: \"Ctrl+Shift+?\"")));
}

TEST_CASE("QML: settings controls support forward and reverse tab traversal", "[qml][settings][keyboard-regression]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            width: 900; height: 700; visible: true
            SettingsDialog { id: settings; objectName: "settings" }
            Component.onCompleted: settings.open()
        }
    )", QUrl("qrc:/qt/qml/zinc/tests/SettingsKeyboardHost.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    auto* window = qobject_cast<QQuickWindow*>(host.get());
    REQUIRE(window);
    window->requestActivate();
    QTest::qWait(100);
    auto* settings = host->findChild<QObject*>("settings");
    REQUIRE(settings);
    REQUIRE(QMetaObject::invokeMethod(settings, "focusFirstSettingControl"));
    auto* first = window->activeFocusItem();
    REQUIRE(first);
    QTest::keyClick(window, Qt::Key_Tab);
    auto* second = window->activeFocusItem();
    REQUIRE(second != first);
    QTest::keyClick(window, Qt::Key_Tab);
    REQUIRE(window->activeFocusItem() != second);
    QTest::keyClick(window, Qt::Key_Tab, Qt::ShiftModifier);
    REQUIRE(window->activeFocusItem() == second);
    QTest::keyClick(window, Qt::Key_Tab, Qt::ShiftModifier);
    REQUIRE(window->activeFocusItem() == first);
}

TEST_CASE("QML: Zinc menu shortcut is configurable and listed", "[qml][settings][shortcuts][zinc-menu]") {
    const auto prefs = readAllText(QStringLiteral(":/qt/qml/zinc/qml/preferences/ShortcutPreferences.qml"));
    const auto help = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/ShortcutsDialog.qml"));
    const auto settings = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/KeyboardShortcutsSettingsPage.qml"));
    REQUIRE(prefs.count(QStringLiteral("property string openZincMenuShortcut: \"Alt+F\"")) == 2);
    REQUIRE(prefs.contains(QStringLiteral("root.openZincMenuShortcut = item.openZincMenuShortcut")));
    REQUIRE(prefs.count(QStringLiteral("function onOpenZincMenuShortcutChanged()")) == 2);
    REQUIRE(help.contains(QStringLiteral("{ key: ShortcutPreferences.openZincMenuShortcut, desc: qsTr(\"Open Zinc menu\") }")));
    REQUIRE(settings.contains(QStringLiteral("{ key: \"openZincMenuShortcut\", label: qsTr(\"Open Zinc menu\") }")));
    REQUIRE(settings.contains(QStringLiteral("case \"openZincMenuShortcut\": return ShortcutPreferences.openZincMenuShortcut")));
    REQUIRE(settings.contains(QStringLiteral("case \"openZincMenuShortcut\": ShortcutPreferences.openZincMenuShortcut = sequence; break")));
}

TEST_CASE("QML: shortcut search filters names and keys and receives opening focus", "[qml][shortcuts][shortcut-search]") {
    zinc::ui::registerQmlTypes();
    for (const bool helpDialog : {true, false}) {
        QQmlEngine engine;
        QQmlComponent component(&engine);
        const auto body = helpDialog
            ? QStringLiteral("ShortcutsDialog { id: target; objectName: 'target' } Component.onCompleted: target.open()")
            : QStringLiteral("Pages.KeyboardShortcutsSettingsPage { id: target; objectName: 'target'; anchors.fill: parent } Component.onCompleted: target.focusFirstControl()");
        component.setData((QStringLiteral(R"(
            import QtQuick
            import QtQuick.Controls
            import zinc
            import "qrc:/qt/qml/zinc/qml/dialogs/settings" as Pages
            ApplicationWindow { width: 500; height: 650; visible: true;
        )") + body + "}").toUtf8(), QUrl("qrc:/qt/qml/zinc/tests/ShortcutSearch.qml"));
        INFO(component.errorString().toStdString());
        std::unique_ptr<QObject> host(component.create());
        REQUIRE(host);
        auto* window = qobject_cast<QQuickWindow*>(host.get());
        window->requestActivate();
        QTest::qWait(100);
        auto* target = host->findChild<QObject*>("target");
        auto* search = host->findChild<QQuickItem*>("shortcutSearch");
        REQUIRE(target);
        REQUIRE(search);
        CHECK(search->hasActiveFocus());
        const char* rows = helpDialog ? "filteredShortcuts" : "filteredShortcutRows";
        const auto count = [&] { return target->property(rows).toList().size(); };
        const auto total = count();
        REQUIRE(total > 20);
        search->setProperty("text", "LAYOUT");
        QTest::qWait(20);
        CHECK(count() == 2);
        search->setProperty("text", "Ctrl+-");
        QTest::qWait(20);
        CHECK(count() == 1);
        search->setProperty("text", "no matching command");
        QTest::qWait(20);
        CHECK(count() == 0);
        search->setProperty("text", "");
        CHECK(count() == total);
        if (helpDialog) {
            QMetaObject::invokeMethod(target, "close");
            QTest::qWait(100);
            QMetaObject::invokeMethod(target, "open");
            QTest::qWait(100);
            CHECK(search->hasActiveFocus());
        }
    }
}

TEST_CASE("QML: layout size shortcuts step through all levels and stop at limits", "[qml][shortcuts][layout-shortcuts]") {
    zinc::ui::registerQmlTypes();
    const auto main = readAllText(":/qt/qml/zinc/qml/Main.qml");
    QString shortcuts;
    for (const auto& id : {"increaseLayoutSizeShortcut", "decreaseLayoutSizeShortcut"}) {
        const auto start = main.lastIndexOf("Shortcut {", main.indexOf(QString("id: ") + id));
        REQUIRE(start >= 0);
        const auto end = main.indexOf("}", start);
        shortcuts += main.mid(start, end - start + 1);
    }
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData((QStringLiteral(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            id: root; width: 500; height: 600; visible: true
            property int level: ThemeManager.fontSizeScale
            Component.onCompleted: ThemeManager.setFontScale(ThemeManager.FontScale.Medium)
    )") + shortcuts + "}").toUtf8(), QUrl("qrc:/qt/qml/zinc/tests/LayoutShortcuts.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    auto* window = qobject_cast<QQuickWindow*>(host.get());
    window->requestActivate();
    QTest::qWait(50);
    for (const int expected : {2, 4, 4}) {
        QTest::keyClick(window, Qt::Key_Plus, Qt::ControlModifier);
        CHECK(host->property("level").toInt() == expected);
    }
    for (const int expected : {2, 1, 0, 3, 3}) {
        QTest::keyClick(window, Qt::Key_Minus, Qt::ControlModifier);
        CHECK(host->property("level").toInt() == expected);
    }
    // On keyboards where '+' requires Shift, accept the physical key combination too.
    QTest::keyClick(window, Qt::Key_Equal, Qt::ControlModifier | Qt::ShiftModifier);
    CHECK(host->property("level").toInt() == 0);
}

TEST_CASE("QML: console focus shortcut is configurable and listed", "[qml][settings][shortcuts][console-focus]") {
    const auto prefs = readAllText(":/qt/qml/zinc/qml/preferences/ShortcutPreferences.qml");
    const auto page = readAllText(":/qt/qml/zinc/qml/dialogs/settings/KeyboardShortcutsSettingsPage.qml");
    const auto help = readAllText(":/qt/qml/zinc/qml/dialogs/ShortcutsDialog.qml");
    REQUIRE(prefs.count("property string focusConsoleShortcut: \"Ctrl+`\"") == 2);
    REQUIRE(page.contains("case \"focusConsoleShortcut\": return ShortcutPreferences.focusConsoleShortcut"));
    REQUIRE(page.contains("case \"focusConsoleShortcut\": ShortcutPreferences.focusConsoleShortcut = sequence; break"));
    REQUIRE(help.contains("ShortcutPreferences.focusConsoleShortcut"));
}

TEST_CASE("QML: console focus shortcut selects command input from the log tab", "[qml][developer-console][console-focus]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            width: 800; height: 600; visible: true
            DeveloperConsolePane { id: pane; objectName: "pane"; anchors.fill: parent }
            Shortcut {
                context: Qt.ApplicationShortcut
                sequence: ShortcutPreferences.focusConsoleShortcut
                onActivated: pane.focusCommandInput()
            }
        }
    )", QUrl("qrc:/qt/qml/zinc/tests/ConsoleFocusHost.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    auto* window = qobject_cast<QQuickWindow*>(host.get());
    REQUIRE(window);
    window->requestActivate();
    QTest::qWait(80);
    auto* input = host->findChild<QQuickItem*>("consoleCommandInput");
    REQUIRE(input);
    auto* tabs = host->findChild<QObject*>("consoleTabs");
    REQUIRE(tabs);
    tabs->setProperty("currentIndex", 1);
    QTest::keyClick(window, Qt::Key_QuoteLeft, Qt::ControlModifier);
    QTest::qWait(80);
    REQUIRE(tabs->property("currentIndex").toInt() == 0);
    REQUIRE(input->hasActiveFocus());
}

TEST_CASE("QML: console shortcut hides a visible docked pane", "[qml][console-focus]") {
    const auto main = readAllText(":/qt/qml/zinc/qml/Main.qml");
    const auto function = QRegularExpression(QStringLiteral(
        R"(function focusConsoleCommandInput\(\) \{[\s\S]*?\n    \})")).match(main);
    REQUIRE(function.hasMatch());
    QJSEngine engine;
    engine.evaluate(R"(
        var focused = 0, raised = 0;
        var root = {
            developerConsoleVisible: false, developerConsolePoppedOut: false,
            scheduleLater: function(callback) { callback(); },
            consoleCommandFocusRequested: function() { focused++; }
        };
        var developerConsoleWindow = {
            raise: function() { raised++; }, requestActivate: function() {}
        };
    )");
    REQUIRE_FALSE(engine.evaluate(function.captured()).isError());
    REQUIRE_FALSE(engine.evaluate("focusConsoleCommandInput()").isError());
    REQUIRE(engine.evaluate("root.developerConsoleVisible && focused === 1").toBool());
    REQUIRE_FALSE(engine.evaluate("focusConsoleCommandInput()").isError());
    REQUIRE(engine.evaluate("!root.developerConsoleVisible && focused === 1").toBool());
    REQUIRE_FALSE(engine.evaluate("focusConsoleCommandInput()").isError());
    REQUIRE(engine.evaluate("root.developerConsoleVisible && focused === 2").toBool());
    engine.evaluate("root.developerConsolePoppedOut = true");
    REQUIRE_FALSE(engine.evaluate("focusConsoleCommandInput()").isError());
    REQUIRE(engine.evaluate("root.developerConsoleVisible && focused === 3 && raised === 1").toBool());
}
