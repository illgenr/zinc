#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QRegularExpression>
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

bool containsRegex(const QString& text, const QRegularExpression& re) {
    return re.match(text).hasMatch();
}

} // namespace

TEST_CASE("QML: Title editing commits on focus loss", "[qml][editor][title]") {
    const auto blockEditor = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/BlockEditor.qml"));
    REQUIRE(!blockEditor.isEmpty());

    REQUIRE(blockEditor.contains(QStringLiteral("signal titleEditingFinished(")));
    REQUIRE(containsRegex(blockEditor, QRegularExpression(QStringLiteral(R"(Keys\.onPressed:\s*function\s*\(event\).*\bQt\.Key_Tab\b)"),
                                                         QRegularExpression::DotMatchesEverythingOption)));
    REQUIRE(containsRegex(blockEditor, QRegularExpression(QStringLiteral(R"(Keys\.onPressed:\s*function\s*\(event\).*\b(Qt\.Key_Return|Qt\.Key_Enter)\b)"),
                                                         QRegularExpression::DotMatchesEverythingOption)));
    REQUIRE(blockEditor.contains(QStringLiteral("focusContent()")));
    REQUIRE(blockEditor.contains(QStringLiteral("function remoteTitleCursorPos()")));
    REQUIRE(blockEditor.contains(QStringLiteral("visible: root.showRemoteCursor && remotePos >= 0 && !titleInput.activeFocus")));
    REQUIRE(blockEditor.contains(QStringLiteral("root.cursorMoved(-1, cursorPosition)")));
    REQUIRE(blockEditor.contains(QStringLiteral("wrapMode: TextEdit.Wrap")));
    REQUIRE(blockEditor.contains(QStringLiteral("property string pageIcon")));
    REQUIRE(blockEditor.contains(QStringLiteral("signal pageIconSelected(string pageId, string icon)")));
    REQUIRE(!blockEditor.contains(QStringLiteral("Change Icon")));
    REQUIRE(blockEditor.contains(QStringLiteral("PageIconSelectorPopup")));

    const auto markdownEditor = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/MarkdownEditor.qml"));
    REQUIRE(!markdownEditor.isEmpty());

    REQUIRE(markdownEditor.contains(QStringLiteral("signal titleEditingFinished(")));
    REQUIRE(containsRegex(markdownEditor, QRegularExpression(QStringLiteral(R"(Keys\.onPressed:\s*function\s*\(event\).*\bQt\.Key_Tab\b)"),
                                                           QRegularExpression::DotMatchesEverythingOption)));
    REQUIRE(containsRegex(markdownEditor, QRegularExpression(QStringLiteral(R"(Keys\.onPressed:\s*function\s*\(event\).*\b(Qt\.Key_Return|Qt\.Key_Enter)\b)"),
                                                           QRegularExpression::DotMatchesEverythingOption)));
    REQUIRE(markdownEditor.contains(QStringLiteral("focusContent()")));
    REQUIRE(markdownEditor.contains(QStringLiteral("function remoteTitleCursorPos()")));
    REQUIRE(markdownEditor.contains(QStringLiteral("visible: root.showRemoteCursor && remotePos >= 0 && !titleInput.activeFocus")));
    REQUIRE(markdownEditor.contains(QStringLiteral("signal cursorMoved(int blockIndex, int cursorPos)")));
    REQUIRE(markdownEditor.contains(QStringLiteral("root.cursorMoved(-1, cursorPosition)")));
    REQUIRE(markdownEditor.contains(QStringLiteral("property string pageIcon")));
    REQUIRE(markdownEditor.contains(QStringLiteral("signal pageIconSelected(string pageId, string icon)")));
    REQUIRE(!markdownEditor.contains(QStringLiteral("Change Icon")));
    REQUIRE(markdownEditor.contains(QStringLiteral("PageIconSelectorPopup")));

    const auto pageTree = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/PageTree.qml"));
    REQUIRE(!pageTree.isEmpty());
    REQUIRE(pageTree.contains(QStringLiteral("model.icon || \"📄\"")));
    REQUIRE(pageTree.contains(QStringLiteral("function updatePageIconPreview(pageId, icon)")));

    const auto iconSelector = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/PageIconSelectorPopup.qml"));
    REQUIRE(!iconSelector.isEmpty());
    REQUIRE(iconSelector.contains(QStringLiteral("property string selectedCategory")));
    REQUIRE(iconSelector.contains(QStringLiteral("placeholderText: qsTr(\"Search icons…\")")));
    REQUIRE(iconSelector.contains(QStringLiteral("readonly property var visibleIcons")));
    REQUIRE(iconSelector.contains(QStringLiteral("function openNear(anchor)")));
}

TEST_CASE("QML: Long page titles wrap without overlapping breadcrumbs", "[qml][editor][title][history]") {
    zinc::ui::registerQmlTypes();
    for (const auto& type : {QStringLiteral("BlockEditor"), QStringLiteral("MarkdownEditor")}) {
        for (const int width : {360, 900}) {
            QQmlEngine engine;
            QQmlComponent component(&engine);
            component.setData((QStringLiteral(R"(
                import QtQuick
                import QtQuick.Controls
                import zinc
                ApplicationWindow {
                    width: )") + QString::number(width) + "; height: 600; visible: true; " + type + R"(
                    { anchors.fill: parent; pageId: "child"
                      pageTitle: "A very long page title with enough words to wrap across multiple lines even in a desktop editor beside its breadcrumbs"
                      availablePages: [{pageId: "parent", title: "Parent page", parentId: ""},
                                       {pageId: "child", title: pageTitle, parentId: "parent"}]
                    }
                }
            )").toUtf8(), QUrl("qrc:/qt/qml/zinc/tests/WrappingTitle.qml"));
            INFO(component.errorString().toStdString());
            std::unique_ptr<QObject> host(component.create());
            REQUIRE(host);
            QTest::qWait(40);
            auto* title = host->findChild<QQuickItem*>("titleInput");
            REQUIRE(title);
            CHECK(title->property("contentHeight").toReal() > 50);
            CHECK(title->property("contentWidth").toReal() <= title->width() + 1);
            CHECK(title->height() >= title->property("contentHeight").toReal());
            const auto name = type == "BlockEditor" ? "blockEditorBreadcrumbTrail" : "markdownEditorBreadcrumbTrail";
            auto* crumbs = host->findChild<QQuickItem*>(name);
            REQUIRE(crumbs);
            const auto titleRect = title->mapRectToScene(title->boundingRect());
            const auto crumbsRect = crumbs->mapRectToScene(crumbs->boundingRect());
            CHECK_FALSE(titleRect.intersects(crumbsRect));
        }
    }
}

TEST_CASE("QML: Mobile header and window title follow local title edits", "[qml][editor][title][mobile]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    // currentPage is shared (and mutated) by the editor, so header bindings must
    // depend on the local preview to notice edits and their commit.
    REQUIRE(main.contains(QStringLiteral("function currentPageDisplayTitle()")));
    REQUIRE(main.contains(QStringLiteral("if (root.localTitlePreviewPageId === root.currentPage.id) return Placeholders.pageTitle(root.localTitlePreviewValue)")));
    REQUIRE(main.contains(QStringLiteral("title: currentPage ? qsTr(\"%1 - Zinc\").arg(root.currentPageDisplayTitle()) : \"Zinc\"")));
    REQUIRE(main.contains(QStringLiteral("text: root.currentPage ? (root.currentPageIcon() + \" \" + root.currentPageDisplayTitle()) : \"📄 \" + qsTr(\"Note\")")));
    REQUIRE(!main.contains(QStringLiteral("root.currentPageIcon() + \" \" + root.displayPageTitle(root.currentPage.id, root.currentPage.title)")));
}
