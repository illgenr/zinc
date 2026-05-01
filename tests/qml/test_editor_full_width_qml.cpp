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

TEST_CASE("QML: editor ellipsis menus expose full-width view toggle", "[qml][editor]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(main.contains(QStringLiteral("property bool editorFullWidth: false")));
    REQUIRE(main.contains(QStringLiteral("objectName: \"mobileEditorMenuButton\"")));
    REQUIRE(main.contains(QStringLiteral("objectName: \"desktopEditorMenuButton\"")));
    REQUIRE(main.contains(QStringLiteral("objectName: \"mobileEditorFullWidthMenuItem\"")));
    REQUIRE(main.contains(QStringLiteral("objectName: \"desktopEditorFullWidthMenuItem\"")));
    REQUIRE(main.contains(QStringLiteral("text: \"Full-width view\"")));
    REQUIRE(main.contains(QStringLiteral("checked: root.editorFullWidth")));
    REQUIRE(main.contains(QStringLiteral("root.persistEditorFullWidth(!root.editorFullWidth)")));
    REQUIRE(main.contains(QStringLiteral("DataStore.setEditorFullWidth(root.editorFullWidth)")));
}

TEST_CASE("QML: editor components bind full-width mode into content width", "[qml][editor]") {
    const auto blockEditor = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/BlockEditor.qml"));
    const auto markdownEditor = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/MarkdownEditor.qml"));
    REQUIRE(!blockEditor.isEmpty());
    REQUIRE(!markdownEditor.isEmpty());

    REQUIRE(blockEditor.contains(QStringLiteral("property bool fullWidth: false")));
    REQUIRE(blockEditor.contains(QStringLiteral("readonly property int fullWidthHorizontalGutter: 36 + ThemeManager.spacingLarge")));
    REQUIRE(blockEditor.contains(QStringLiteral("width: root.fullWidth")));
    REQUIRE(blockEditor.contains(QStringLiteral("parent.width - root.fullWidthHorizontalGutter * 2")));

    REQUIRE(markdownEditor.contains(QStringLiteral("property bool fullWidth: false")));
    REQUIRE(markdownEditor.contains(QStringLiteral("readonly property int fullWidthHorizontalGutter: 36 + ThemeManager.spacingLarge")));
    REQUIRE(markdownEditor.contains(QStringLiteral("width: root.fullWidth")));
    REQUIRE(markdownEditor.contains(QStringLiteral("parent.width - root.fullWidthHorizontalGutter * 2")));
}
