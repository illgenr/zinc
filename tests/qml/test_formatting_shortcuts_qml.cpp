#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <QTest>
#include <QUrl>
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

void registerTypesOnce() {
    static bool registered = false;
    if (registered) return;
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

} // namespace

TEST_CASE("QML: BlockEditor defines inline formatting shortcuts", "[qml][editor][shortcuts]") {
    const auto contents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/BlockEditor.qml"));
    REQUIRE(!contents.isEmpty());

    REQUIRE(contents.contains(QStringLiteral("ShortcutPreferences.boldShortcut")));
    REQUIRE(contents.contains(QStringLiteral("ShortcutPreferences.italicShortcut")));
    REQUIRE(contents.contains(QStringLiteral("ShortcutPreferences.underlineShortcut")));
    REQUIRE(contents.contains(QStringLiteral("ShortcutPreferences.linkShortcut")));
    REQUIRE(contents.contains(QStringLiteral("ShortcutPreferences.toggleFormatBarShortcut")));

    REQUIRE(containsRegex(contents, QRegularExpression(QStringLiteral(R"(onActivated:\s*formatBar\.bold\(\))"))));
    REQUIRE(containsRegex(contents, QRegularExpression(QStringLiteral(R"(onActivated:\s*formatBar\.italic\(\))"))));
    REQUIRE(containsRegex(contents, QRegularExpression(QStringLiteral(R"(onActivated:\s*formatBar\.underline\(\))"))));
    REQUIRE(containsRegex(contents, QRegularExpression(QStringLiteral(R"(onActivated:\s*formatBar\.link\(\))"))));
    REQUIRE(containsRegex(
        contents, QRegularExpression(QStringLiteral(R"(onActivated:\s*formatBar\.collapsed\s*=\s*!\s*formatBar\.collapsed)"))));
}

TEST_CASE("QML: ShortcutsDialog lists inline formatting shortcuts", "[qml][shortcuts]") {
    const auto contents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/ShortcutsDialog.qml"));
    REQUIRE(!contents.isEmpty());

    REQUIRE(contents.contains(QStringLiteral("{ key: ShortcutPreferences.boldShortcut")));
    REQUIRE(contents.contains(QStringLiteral("{ key: ShortcutPreferences.italicShortcut")));
    REQUIRE(contents.contains(QStringLiteral("{ key: ShortcutPreferences.underlineShortcut")));
    REQUIRE(contents.contains(QStringLiteral("{ key: ShortcutPreferences.linkShortcut")));
    REQUIRE(contents.contains(QStringLiteral("{ key: ShortcutPreferences.toggleFormatBarShortcut")));
}

TEST_CASE("QML: ShortcutsDialog lists history navigation shortcuts", "[qml][shortcuts][history]") {
    const auto contents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/ShortcutsDialog.qml"));
    REQUIRE(!contents.isEmpty());

    REQUIRE(contents.contains(QStringLiteral("{ key: ShortcutPreferences.navigateBackShortcut, desc: qsTr(\"Navigate back\") }")));
    REQUIRE(contents.contains(QStringLiteral("{ key: ShortcutPreferences.navigateForwardShortcut, desc: qsTr(\"Navigate forward\") }")));
}

TEST_CASE("QML: Main accepts shifted slash shortcut for keyboard shortcut help", "[qml][shortcuts]") {
    const auto contents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!contents.isEmpty());

    REQUIRE(contents.contains(
        QStringLiteral("sequences: [ShortcutPreferences.showShortcutHelpShortcut, \"Ctrl+?\", \"Ctrl+Shift+/\", \"Ctrl+Shift+?\"]")));
    REQUIRE(contents.contains(QStringLiteral("enabled: root.visible && root.shortcutWindowActive\n        context: Qt.ApplicationShortcut\n        sequences: [ShortcutPreferences.showShortcutHelpShortcut")));
    REQUIRE(contents.contains(QStringLiteral("onActivated: shortcutsDialog.open()")));
    REQUIRE(contents.contains(QStringLiteral("onActivatedAmbiguously: shortcutsDialog.open()")));
}

TEST_CASE("QML: physical Ctrl+Shift+Slash opens keyboard shortcut help in narrow desktop layout", "[qml][shortcuts]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    id: window\n"
        "    width: 500\n"
        "    height: 600\n"
        "    visible: true\n"
        "    ShortcutsDialog { id: dialog; objectName: \"shortcutDialog\" }\n"
        "    Shortcut {\n"
        "        enabled: window.visible\n"
        "        context: Qt.ApplicationShortcut\n"
        "        sequences: [ShortcutPreferences.showShortcutHelpShortcut, \"Ctrl+?\", \"Ctrl+Shift+/\", \"Ctrl+Shift+?\"]\n"
        "        onActivated: dialog.open()\n"
        "        onActivatedAmbiguously: dialog.open()\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/ShortcutHelpHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    REQUIRE(window);
    window->show();
    QTest::qWait(100);

    auto* dialog = root->findChild<QObject*>(QStringLiteral("shortcutDialog"));
    REQUIRE(dialog);
    REQUIRE_FALSE(dialog->property("visible").toBool());

    QTest::keyClick(window, Qt::Key_Slash, Qt::ControlModifier | Qt::ShiftModifier);
    QTest::qWait(100);

    REQUIRE(dialog->property("visible").toBool());
}

TEST_CASE("QML: ShortcutsDialog focuses search for keyboard navigation", "[qml][shortcuts]") {
    const auto contents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/ShortcutsDialog.qml"));
    REQUIRE(!contents.isEmpty());

    REQUIRE(contents.contains(QStringLiteral("onOpened: Qt.callLater(() => shortcutSearch.forceActiveFocus())")));
    REQUIRE(contents.contains(QStringLiteral("objectName: \"shortcutList\"")));
    REQUIRE(contents.contains(QStringLiteral("activeFocusOnTab: true")));
    REQUIRE(contents.contains(QStringLiteral("event.key === Qt.Key_PageDown")));
    REQUIRE(contents.contains(QStringLiteral("root.standardButton(Dialog.Close)")));
}
