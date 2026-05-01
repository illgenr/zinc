#include <catch2/catch_test_macros.hpp>

#include <QFile>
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

TEST_CASE("QML: SettingsDialog exposes editor gutter setting", "[qml][settings][editor]") {
    const auto dialogContents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/SettingsDialog.qml"));
    const auto editorContents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/EditorSettingsPage.qml"));
    REQUIRE(!dialogContents.isEmpty());
    REQUIRE(!editorContents.isEmpty());

    REQUIRE(dialogContents.contains(QStringLiteral("Editor")));
    REQUIRE(editorContents.contains(QStringLiteral("Gutter position")));
    REQUIRE(editorContents.contains(QStringLiteral("gutterPositionPx")));
}

TEST_CASE("QML: SettingsDialog exposes todo behavior settings", "[qml][settings][editor]") {
    const auto editorContents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/EditorSettingsPage.qml"));
    const auto preferencesContents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/editor/EditorPreferences.qml"));
    REQUIRE(!editorContents.isEmpty());
    REQUIRE(!preferencesContents.isEmpty());

    REQUIRE(editorContents.contains(QStringLiteral("To Do behavior")));
    REQUIRE(editorContents.contains(QStringLiteral("Grey out checked items")));
    REQUIRE(editorContents.contains(QStringLiteral("Strikethrough checked items")));
    REQUIRE(editorContents.contains(QStringLiteral("todoGreyCheckedItems")));
    REQUIRE(editorContents.contains(QStringLiteral("todoStrikethroughCheckedItems")));

    REQUIRE(preferencesContents.contains(QStringLiteral("property bool todoGreyCheckedItems: true")));
    REQUIRE(preferencesContents.contains(QStringLiteral("property bool todoStrikethroughCheckedItems: true")));
}

TEST_CASE("QML: SettingsDialog exposes jump-to-new-page setting", "[qml][settings][general]") {
    const auto contents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/GeneralSettingsPage.qml"));
    const auto preferencesContents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/preferences/GeneralPreferences.qml"));
    REQUIRE(!contents.isEmpty());
    REQUIRE(!preferencesContents.isEmpty());

    REQUIRE(contents.contains(QStringLiteral("Jump to new page on creation")));
    REQUIRE(contents.contains(QStringLiteral("jumpToNewPageOnCreate")));
    REQUIRE(contents.contains(QStringLiteral("Page tree left click")));
    REQUIRE(contents.contains(QStringLiteral("Focus editor")));
    REQUIRE(contents.contains(QStringLiteral("Focus page tree")));
    REQUIRE(preferencesContents.contains(QStringLiteral("property string pageTreeLeftClickFocusBehavior: \"editor\"")));
}
