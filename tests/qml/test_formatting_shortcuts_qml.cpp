#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QRegularExpression>
#include <QString>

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

    REQUIRE(contents.contains(QStringLiteral("{ key: ShortcutPreferences.navigateBackShortcut, desc: \"Navigate back\" }")));
    REQUIRE(contents.contains(QStringLiteral("{ key: ShortcutPreferences.navigateForwardShortcut, desc: \"Navigate forward\" }")));
}

TEST_CASE("QML: Main accepts shifted slash shortcut for keyboard shortcut help", "[qml][shortcuts]") {
    const auto contents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!contents.isEmpty());

    REQUIRE(contents.contains(
        QStringLiteral("sequences: [ShortcutPreferences.showShortcutHelpShortcut, \"Ctrl+?\", \"Ctrl+Shift+/\"]")));
    REQUIRE(contents.contains(QStringLiteral("onActivated: shortcutsDialog.open()")));
}

TEST_CASE("QML: ShortcutsDialog focuses list for keyboard navigation", "[qml][shortcuts]") {
    const auto contents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/ShortcutsDialog.qml"));
    REQUIRE(!contents.isEmpty());

    REQUIRE(contents.contains(QStringLiteral("onOpened: Qt.callLater(() => shortcutList.forceActiveFocus())")));
    REQUIRE(contents.contains(QStringLiteral("objectName: \"shortcutList\"")));
    REQUIRE(contents.contains(QStringLiteral("activeFocusOnTab: true")));
    REQUIRE(contents.contains(QStringLiteral("event.key === Qt.Key_PageDown")));
    REQUIRE(contents.contains(QStringLiteral("root.standardButton(Dialog.Close)")));
}
