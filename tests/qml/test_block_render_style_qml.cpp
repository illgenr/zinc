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

TEST_CASE("QML: rendered block text keeps the editable font size", "[qml][blocks][render]") {
    const auto paragraph = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/blocks/ParagraphBlock.qml"));
    const auto todo = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/blocks/TodoBlock.qml"));
    const auto quote = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/blocks/QuoteBlock.qml"));
    const auto heading = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/blocks/HeadingBlock.qml"));

    REQUIRE(!paragraph.isEmpty());
    REQUIRE(!todo.isEmpty());
    REQUIRE(!quote.isEmpty());
    REQUIRE(!heading.isEmpty());

    REQUIRE(paragraph.contains(QStringLiteral("BlockRenderStyle.bodyText")));
    REQUIRE(todo.contains(QStringLiteral("BlockRenderStyle.bodyText")));
    REQUIRE(quote.contains(QStringLiteral("BlockRenderStyle.bodyText")));
    REQUIRE(heading.contains(QStringLiteral("BlockRenderStyle.headingText")));
    REQUIRE(!heading.contains(QStringLiteral("return hashes + \" \" + raw")));

    REQUIRE(paragraph.contains(QStringLiteral("ThemeManager.fontSizeNormal")));
    REQUIRE(todo.contains(QStringLiteral("ThemeManager.fontSizeNormal")));
    REQUIRE(quote.contains(QStringLiteral("ThemeManager.fontSizeNormal")));
    REQUIRE(heading.contains(QStringLiteral("ThemeManager.fontSizeH1")));
    REQUIRE(heading.contains(QStringLiteral("ThemeManager.fontSizeH2")));
    REQUIRE(heading.contains(QStringLiteral("ThemeManager.fontSizeH3")));
}

TEST_CASE("QML: todo checked styling follows editor preferences", "[qml][blocks][todo]") {
    const auto todo = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/blocks/TodoBlock.qml"));
    REQUIRE(!todo.isEmpty());

    REQUIRE(todo.contains(QStringLiteral("EditorPreferences.todoGreyCheckedItems")));
    REQUIRE(todo.contains(QStringLiteral("EditorPreferences.todoStrikethroughCheckedItems")));
    REQUIRE(todo.contains(QStringLiteral("checkedTextColor()")));
    REQUIRE(todo.contains(QStringLiteral("checkedTextExtraStyle()")));
    REQUIRE(todo.contains(QStringLiteral("font.strikeout: root.checkedTextStrikeout()")));
}
