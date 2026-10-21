#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QString>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QTest>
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

} // namespace

TEST_CASE("QML: editor ellipsis menus expose full-width view toggle", "[qml][editor]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(main.contains(QStringLiteral("objectName: \"mobileEditorMenuButton\"")));
    REQUIRE(main.contains(QStringLiteral("objectName: \"desktopEditorMenuButton\"")));
    REQUIRE(main.contains(QStringLiteral("objectName: \"mobileEditorFullWidthMenuItem\"")));
    REQUIRE(main.contains(QStringLiteral("objectName: \"desktopEditorFullWidthMenuItem\"")));
    REQUIRE(main.contains(QStringLiteral("text: qsTr(\"Full-width view\")")));
    REQUIRE(main.contains(QStringLiteral("checked: root.pageFullWidth(root.currentPage ? root.currentPage.id : \"\")")));
    REQUIRE(main.contains(QStringLiteral("onTriggered: root.togglePageFullWidth(root.currentPage ? root.currentPage.id : \"\")")));
    REQUIRE_FALSE(main.contains(QStringLiteral("root.editorFullWidth")));
}

TEST_CASE("QML: editor full-width layout responds to viewport and line numbers", "[qml][editor][full-width]") {
    zinc::ui::registerQmlTypes();
    for (const auto& type : {QStringLiteral("BlockEditor"), QStringLiteral("MarkdownEditor")}) {
        INFO(type.toStdString());
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData((QStringLiteral(R"(
            import QtQuick
            import QtQuick.Controls
            import zinc
            ApplicationWindow {
                width: 1600; height: 600; visible: true
                %1 { objectName: "editor"; anchors.fill: parent }
                function lineNumbers(enabled) { EditorPreferences.showLineNumbers = enabled }
            }
        )").arg(type)).toUtf8(), QUrl("qrc:/qt/qml/zinc/tests/FullWidth.qml"));
        INFO(component.errorString().toStdString());
        std::unique_ptr<QObject> host(component.create());
        REQUIRE(host);
        auto* editor = host->findChild<QQuickItem*>("editor");
        REQUIRE(editor);
        auto* trail = editor->findChild<QQuickItem*>(type == "BlockEditor"
            ? "blockEditorBreadcrumbTrail" : "markdownEditorBreadcrumbTrail");
        REQUIRE(trail);
        auto* column = trail->parentItem();
        if (type == "BlockEditor") column = column->parentItem(); // Header GridLayout.
        REQUIRE(column);
        for (const bool numbers : {false, true}) {
            REQUIRE(QMetaObject::invokeMethod(host.get(), "lineNumbers", Q_ARG(QVariant, numbers)));
            for (const int width : {480, 1600}) {
                REQUIRE(host->setProperty("width", width));
                REQUIRE(editor->setProperty("fullWidth", false));
                QTest::qWait(30);
                const auto normalWidth = column->width();
                REQUIRE(editor->setProperty("fullWidth", true));
                QTest::qWait(30);
                const auto gutter = editor->property("fullWidthHorizontalGutter").toReal();
                const auto numberMargin = type == "BlockEditor" ? column->property("lineNumberMargin").toReal() : 0;
                CHECK(qAbs(column->width() - (column->parentItem()->width() - 2 * (gutter + numberMargin))) < 1);
                CHECK(column->width() > 0);
                CHECK(column->x() >= 0);
                CHECK(column->x() + column->width() <= editor->width());
                if (width == 1600) CHECK(column->width() > normalWidth);
                CHECK(column->width() >= normalWidth);
                if (type == "BlockEditor") {
                    auto* icon = editor->findChild<QQuickItem*>("pageIconButton");
                    REQUIRE(icon);
                    CHECK(icon->mapToItem(editor, QPointF(0, 0)).x() >= 0);
                }
                REQUIRE(editor->setProperty("fullWidth", false));
                QTest::qWait(30);
                CHECK(qAbs(column->width() - normalWidth) < 1);
            }
        }
        REQUIRE(QMetaObject::invokeMethod(host.get(), "lineNumbers", Q_ARG(QVariant, false)));
    }
}
