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

TEST_CASE("QML: SettingsDialog exposes editor statistics settings", "[qml][settings][editor]") {
    const auto editorContents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/EditorSettingsPage.qml"));
    const auto preferencesContents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/editor/EditorPreferences.qml"));
    const auto blockEditorContents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/BlockEditor.qml"));
    const auto markdownEditorContents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/MarkdownEditor.qml"));
    REQUIRE(!editorContents.isEmpty());
    REQUIRE(!preferencesContents.isEmpty());
    REQUIRE(!blockEditorContents.isEmpty());
    REQUIRE(!markdownEditorContents.isEmpty());

    REQUIRE(editorContents.contains(QStringLiteral("Statistics")));
    REQUIRE(editorContents.contains(QStringLiteral("Status bar location")));
    REQUIRE(editorContents.contains(QStringLiteral("Under page title")));
    REQUIRE(editorContents.contains(QStringLiteral("Bottom")));
    REQUIRE(editorContents.contains(QStringLiteral("Display word count")));
    REQUIRE(editorContents.contains(QStringLiteral("Display character count")));
    REQUIRE(editorContents.contains(QStringLiteral("Display created date/time")));
    REQUIRE(editorContents.contains(QStringLiteral("Display last updated date/time")));

    REQUIRE(preferencesContents.contains(QStringLiteral("property bool showWordCount: false")));
    REQUIRE(preferencesContents.contains(QStringLiteral("property bool showCharacterCount: false")));
    REQUIRE(preferencesContents.contains(QStringLiteral("property bool showCreatedDateTime: false")));
    REQUIRE(preferencesContents.contains(QStringLiteral("property bool showUpdatedDateTime: false")));
    REQUIRE(preferencesContents.contains(QStringLiteral("property string editorStatsBarLocation: \"title\"")));

    REQUIRE(blockEditorContents.contains(QStringLiteral("function shouldUpdateEditorStats()")));
    REQUIRE(blockEditorContents.contains(QStringLiteral("if (!shouldUpdateEditorStats()) return")));
    REQUIRE(blockEditorContents.contains(QStringLiteral("editorStatsBarLocation === \"bottom\"")));
    REQUIRE(markdownEditorContents.contains(QStringLiteral("function shouldUpdateEditorStats()")));
    REQUIRE(markdownEditorContents.contains(QStringLiteral("if (!shouldUpdateEditorStats()) return")));
    REQUIRE(markdownEditorContents.contains(QStringLiteral("editorStatsBarLocation === \"bottom\"")));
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

TEST_CASE("QML: General settings expose editor breadcrumb alignment", "[qml][settings][general]") {
    const auto generalContents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/GeneralSettingsPage.qml"));
    const auto preferencesContents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/preferences/GeneralPreferences.qml"));
    const auto blockEditorContents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/BlockEditor.qml"));
    const auto markdownEditorContents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/MarkdownEditor.qml"));
    const auto breadcrumbContents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/BreadcrumbTrail.qml"));
    REQUIRE(!generalContents.isEmpty());
    REQUIRE(!preferencesContents.isEmpty());
    REQUIRE(!blockEditorContents.isEmpty());
    REQUIRE(!markdownEditorContents.isEmpty());
    REQUIRE(!breadcrumbContents.isEmpty());

    REQUIRE(generalContents.contains(QStringLiteral("Breadcrumb alignment")));
    REQUIRE(generalContents.contains(QStringLiteral("breadcrumbAlignment")));
    REQUIRE(generalContents.contains(QStringLiteral("\"Left\", \"Right\"")));

    REQUIRE(preferencesContents.contains(QStringLiteral("property string breadcrumbAlignment: \"left\"")));
    REQUIRE(preferencesContents.contains(QStringLiteral("item.breadcrumbAlignment === \"right\" ? \"right\" : \"left\"")));

    REQUIRE(blockEditorContents.contains(QStringLiteral("objectName: \"blockEditorBreadcrumbTrail\"")));
    REQUIRE(markdownEditorContents.contains(QStringLiteral("objectName: \"markdownEditorBreadcrumbTrail\"")));
    REQUIRE(blockEditorContents.contains(QStringLiteral("alignment: GeneralPreferences.breadcrumbAlignment")));
    REQUIRE(markdownEditorContents.contains(QStringLiteral("alignment: GeneralPreferences.breadcrumbAlignment")));

    REQUIRE(breadcrumbContents.contains(QStringLiteral("signal pageSelected(string pageId)")));
    REQUIRE(breadcrumbContents.contains(QStringLiteral("function buildBreadcrumbPages()")));
    REQUIRE(breadcrumbContents.contains(QStringLiteral("layoutDirection: root.normalizedAlignment() === \"right\" ? Qt.RightToLeft : Qt.LeftToRight")));
    REQUIRE(breadcrumbContents.contains(QStringLiteral("root.pageSelected(modelData.pageId || \"\")")));
    REQUIRE(breadcrumbContents.contains(QStringLiteral("color: crumbMouse.enabled ? ThemeManager.accent : ThemeManager.textMuted")));
}
