#include <catch2/catch_test_macros.hpp>

#include <QFile>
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

    REQUIRE(dialogContents.contains(QStringLiteral("{ label: \"Shortcuts\"")));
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
    REQUIRE(pageContents.contains(QStringLiteral("text: \"Set\"")));
    REQUIRE(pageContents.contains(QStringLiteral("text: \"Cancel\"")));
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
    REQUIRE(pageContents.contains(QStringLiteral("{ key: \"navigateBackShortcut\", label: \"Navigate back\" }")));
    REQUIRE(pageContents.contains(QStringLiteral("{ key: \"navigateForwardShortcut\", label: \"Navigate forward\" }")));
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
    REQUIRE(help.contains(QStringLiteral("{ key: ShortcutPreferences.openZincMenuShortcut, desc: \"Open Zinc menu\" }")));
    REQUIRE(settings.contains(QStringLiteral("{ key: \"openZincMenuShortcut\", label: \"Open Zinc menu\" }")));
    REQUIRE(settings.contains(QStringLiteral("case \"openZincMenuShortcut\": return ShortcutPreferences.openZincMenuShortcut")));
    REQUIRE(settings.contains(QStringLiteral("case \"openZincMenuShortcut\": ShortcutPreferences.openZincMenuShortcut = sequence; break")));
}
