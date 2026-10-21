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

TEST_CASE("QML: Block supports multiple remote cursor indicators", "[qml][cursor][sync]") {
    const auto blockQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/Block.qml"));
    REQUIRE(!blockQml.isEmpty());
    REQUIRE(blockQml.contains(QStringLiteral("property var activeRemoteCursors")));
    REQUIRE(blockQml.contains(QStringLiteral("id: remoteCursorRepeater")));
    REQUIRE(blockQml.contains(QStringLiteral("function onRemoteCursorsChanged()")));
}

TEST_CASE("QML: Block refreshes remote cursor indicators after text layout moves", "[qml][cursor][sync]") {
    const auto blockQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/Block.qml"));
    REQUIRE(!blockQml.isEmpty());

    REQUIRE(blockQml.contains(QStringLiteral("property var remoteCursorTextControl")));
    REQUIRE(blockQml.contains(QStringLiteral("const cursorControl = root.remoteCursorTextControl")));
    REQUIRE(blockQml.contains(QStringLiteral("const controlOrigin = cursorControl.mapToItem(root, 0, 0)")));
    REQUIRE(blockQml.contains(QStringLiteral("x: Math.max(p.x, controlOrigin.x) + (slotIndex * 3)")));
    REQUIRE(blockQml.contains(QStringLiteral("function scheduleRemoteCursorRefresh()")));
    REQUIRE(blockQml.contains(QStringLiteral("function onXChanged() { root.scheduleRemoteCursorRefresh() }")));
    REQUIRE(blockQml.contains(QStringLiteral("function onYChanged() { root.scheduleRemoteCursorRefresh() }")));
    REQUIRE(blockQml.contains(QStringLiteral("function onWidthChanged() { root.scheduleRemoteCursorRefresh() }")));
    REQUIRE(blockQml.contains(QStringLiteral("function onHeightChanged() { root.scheduleRemoteCursorRefresh() }")));
    REQUIRE(blockQml.contains(QStringLiteral("onLoaded: root.scheduleRemoteCursorRefresh()")));
}

TEST_CASE("QML: rendered text blocks expose visible controls for remote cursor geometry", "[qml][cursor][sync]") {
    const auto paragraphQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/blocks/ParagraphBlock.qml"));
    const auto todoQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/blocks/TodoBlock.qml"));
    const auto headingQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/blocks/HeadingBlock.qml"));
    const auto quoteQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/blocks/QuoteBlock.qml"));

    REQUIRE(!paragraphQml.isEmpty());
    REQUIRE(!todoQml.isEmpty());
    REQUIRE(!headingQml.isEmpty());
    REQUIRE(!quoteQml.isEmpty());

    REQUIRE(paragraphQml.contains(QStringLiteral("property var remoteCursorTextControl: root.showRendered ? rendered : textEdit")));
    REQUIRE(todoQml.contains(QStringLiteral("property var remoteCursorTextControl: root.showRendered ? rendered : textEdit")));
    REQUIRE(headingQml.contains(QStringLiteral("property var remoteCursorTextControl: root.showRendered ? rendered : textEdit")));
    REQUIRE(quoteQml.contains(QStringLiteral("property var remoteCursorTextControl: root.showRendered ? rendered : textEdit")));
}

TEST_CASE("QML: Main passes remoteCursors into block editors", "[qml][cursor][sync]") {
    const auto mainQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!mainQml.isEmpty());
    REQUIRE(mainQml.contains(QStringLiteral("remoteCursors: appSyncController ? appSyncController.remoteCursors : []")));
    REQUIRE(mainQml.contains(QStringLiteral("showRemoteCursor: root.bothAutoSyncEnabled")));
}

TEST_CASE("QML: Main passes remoteCursors into page trees", "[qml][cursor][sync]") {
    const auto mainQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!mainQml.isEmpty());
    REQUIRE(mainQml.contains(QStringLiteral("id: pageTree")));
    REQUIRE(mainQml.contains(QStringLiteral("id: mobilePageTree")));
    REQUIRE(mainQml.contains(QStringLiteral("remoteCursors: appSyncController ? appSyncController.remoteCursors : []")));
}
