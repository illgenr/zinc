#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QRegularExpression>
#include <QString>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>
#include <memory>
#include <cmath>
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

TEST_CASE("QML: InlineFormatBar mobile is full-width and shows font controls", "[qml][formatting]") {
    const auto qml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/InlineFormatBar.qml"));
    REQUIRE(!qml.isEmpty());

    // Qt QML's JS subset doesn't guarantee ES2021 APIs like String.prototype.replaceAll.
    REQUIRE(!qml.contains(QStringLiteral("replaceAll(")));

    // Formatting is run-based (WYSIWYG) and should not rely on injecting raw HTML tags.
    REQUIRE(qml.contains(QStringLiteral("InlineRichText.applyFormat")));

    REQUIRE(qml.contains(QStringLiteral("id: mobileContent")));
    REQUIRE(qml.contains(QStringLiteral("sourceComponent: root._isMobile ? mobileContent : desktopContent")));
    REQUIRE(qml.contains(QStringLiteral("anchors.horizontalCenter: root._isMobile ? undefined : parent.horizontalCenter")));
    REQUIRE(qml.contains(QStringLiteral("width: root._isMobile")));
    REQUIRE(qml.contains(QStringLiteral("implicitWidth: root._isMobile")));
    REQUIRE(qml.contains(QStringLiteral("readonly property int desktopMinWidth: 400")));
    REQUIRE(qml.contains(QStringLiteral("readonly property int expandedNaturalWidth")));
    REQUIRE(qml.contains(QStringLiteral("implicitWidth: expandedNaturalWidth")));
    REQUIRE(qml.contains(QStringLiteral("readonly property int _desktopPadding: 4")));
    REQUIRE(qml.contains(QStringLiteral("anchors.margins: root._isMobile ? root._mobilePadding : root._desktopPadding")));
    REQUIRE(qml.contains(QStringLiteral("function controlNaturalWidth(child)")));
    REQUIRE(qml.contains(QStringLiteral("return Math.max(implicit, explicit)")));
    REQUIRE(qml.contains(QStringLiteral("id: fontCombo")));
    REQUIRE(qml.contains(QStringLiteral("id: sizeCombo")));
    REQUIRE(qml.contains(QStringLiteral("text: \"Formatting\"")));
    REQUIRE(qml.contains(QStringLiteral("text: \"▴\"")));
    REQUIRE(qml.contains(QStringLiteral("color: ThemeManager.text")));
    REQUIRE(qml.contains(QStringLiteral("parent.hovered ? ThemeManager.surfaceHover")));

    // Mobile layout should be multi-row, not purely horizontally scrolled.
    REQUIRE(qml.contains(QStringLiteral("id: mobileContent")));
    REQUIRE(qml.contains(QStringLiteral("Flow {")));
    REQUIRE(qml.contains(QStringLiteral("width: parent.width")));
    REQUIRE(containsRegex(qml, QRegularExpression(QStringLiteral(R"(implicitHeight:\s*root\._isMobile)"))));

    const auto blockEditor = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/BlockEditor.qml"));
    REQUIRE(!blockEditor.isEmpty());
    REQUIRE(!blockEditor.contains(QStringLiteral("replaceAll(")));
    REQUIRE(blockEditor.contains(QStringLiteral("id: formatBarContainer")));
    REQUIRE(blockEditor.contains(QStringLiteral("if (AndroidUtils.isAndroid() || Qt.platform.os === \"ios\")")));
    REQUIRE(blockEditor.contains(QStringLiteral("property int topLeftReservedWidth: 0")));
    REQUIRE(blockEditor.contains(QStringLiteral("property int topRightReservedWidth: 0")));
    REQUIRE(blockEditor.contains(QStringLiteral("readonly property int topOverlayReservedHeight: formatBarWrap.height")));
    REQUIRE(blockEditor.contains(QStringLiteral("readonly property int desktopLeftInset")));
    REQUIRE(blockEditor.contains(QStringLiteral("readonly property int desktopRightInset")));
    REQUIRE(blockEditor.contains(QStringLiteral("readonly property int desktopAvailableWidth")));
    REQUIRE(blockEditor.contains(QStringLiteral("readonly property real desktopCenterX")));
    REQUIRE(blockEditor.contains(QStringLiteral("const natural = Math.min(available, Math.ceil(formatBar.implicitWidth || 0))")));
    REQUIRE(blockEditor.contains(QStringLiteral("const expanded = Math.max(base, natural)")));
    REQUIRE(blockEditor.contains(QStringLiteral("return expanded")));
    REQUIRE(blockEditor.contains(QStringLiteral("Math.min(desktopAvailableWidth,")));
    REQUIRE(blockEditor.contains(QStringLiteral("return Math.round(desktopCenterX - width / 2)")));

    // Formatting changes coming from toolbar pickers should not steal focus back to the editor.
    REQUIRE(blockEditor.contains(QStringLiteral("focusTarget")));
    REQUIRE(blockEditor.contains(QStringLiteral("toolbar")));

    const auto mainQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!mainQml.isEmpty());
    REQUIRE(mainQml.contains(QStringLiteral("topLeftReservedWidth: ThemeManager.spacingMedium")));
    REQUIRE(mainQml.contains(QStringLiteral("topRightReservedWidth: ThemeManager.spacingMedium")));
    REQUIRE_FALSE(mainQml.contains(QStringLiteral("editorHeaderActionsUnderFormatBar")));
    REQUIRE(mainQml.contains(QStringLiteral("id: viewHistoryBackButton")));
    REQUIRE(mainQml.contains(QStringLiteral("id: viewHistoryForwardButton")));
    REQUIRE(mainQml.contains(QStringLiteral("id: editorModeToggleButton")));
    REQUIRE(mainQml.contains(QStringLiteral("text: \"←\"")));
    REQUIRE(mainQml.contains(QStringLiteral("text: \"→\"")));
    REQUIRE(mainQml.contains(QStringLiteral("color: ThemeManager.text")));
    REQUIRE(mainQml.contains(QStringLiteral("parent.hovered ? ThemeManager.surfaceHover")));
}

TEST_CASE("QML: hiding desktop formatting reclaims editor space", "[qml][formatting][format-bar-hidden]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            width: 900; height: 640; visible: true
            BlockEditor {
                objectName: "editor"; anchors.fill: parent
                pageId: "header-page"; pageTitle: "A longer page title for alignment"
                availablePages: [
                    { pageId: "header-parent", title: "Parent" },
                    { pageId: "header-page", parentId: "header-parent", title: pageTitle }
                ]
            }
        }
    )", QUrl("qrc:/qt/qml/zinc/FormatBarTest.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    auto* editor = host->findChild<QQuickItem*>(QStringLiteral("editor"));
    auto* bar = host->findChild<QQuickItem*>(QStringLiteral("blockEditorInlineFormatBar"));
    auto* content = host->findChild<QQuickItem*>(QStringLiteral("blockEditorFlickable"));
    REQUIRE(editor);
    REQUIRE(bar);
    REQUIRE(content);
    auto* title = host->findChild<QQuickItem*>(QStringLiteral("titleInput"));
    auto* icon = host->findChild<QQuickItem*>(QStringLiteral("pageIconButton"));
    auto* breadcrumbs = host->findChild<QQuickItem*>(QStringLiteral("blockEditorBreadcrumbTrail"));
    REQUIRE(title);
    REQUIRE(icon);
    REQUIRE(breadcrumbs);
    const auto centerY = [editor](QQuickItem* item) {
        return item->mapToItem(editor, QPointF(0, item->height() / 2)).y();
    };
    QTest::qWait(30);
    CHECK(std::abs(centerY(icon) - centerY(title)) <= 1);
    CHECK(std::abs(centerY(breadcrumbs) - centerY(title)) <= 1);
    CHECK(icon->mapToItem(editor, QPointF()).x() < breadcrumbs->mapToItem(editor, QPointF()).x());
    CHECK(breadcrumbs->property("alignment").toString() == QStringLiteral("right"));
    const auto shownHeight = content->height();
    REQUIRE(editor->property("topOverlayReservedHeight").toInt() > 0);
    REQUIRE(editor->setProperty("formattingBarCollapsed", true));
    QTest::qWait(30);
    CHECK_FALSE(bar->isVisible());
    CHECK(editor->property("topOverlayReservedHeight").toInt() == 0);
    CHECK(content->y() == 0);
    CHECK(content->height() > shownHeight);
    CHECK(std::abs(centerY(icon) - centerY(title)) <= 1);
    CHECK(std::abs(centerY(breadcrumbs) - centerY(title)) <= 1);
    INFO("Title center: " << centerY(title) << ", title height: " << title->height() << ", breadcrumb height: " << breadcrumbs->height() << ", header height: " << title->parentItem()->height());
    CHECK(icon->mapToItem(editor, QPointF()).x() < breadcrumbs->mapToItem(editor, QPointF()).x());
    CHECK(breadcrumbs->property("alignment").toString() == QStringLiteral("right"));
    qobject_cast<QQuickWindow*>(host.get())->setWidth(400);
    QTest::qWait(30);
    CHECK(std::abs(centerY(icon) - centerY(title)) <= 1);
    CHECK(std::abs(centerY(breadcrumbs) - centerY(title)) <= 1);
    INFO("Title center: " << centerY(title) << ", title height: " << title->height() << ", breadcrumb height: " << breadcrumbs->height() << ", header height: " << title->parentItem()->height());
    CHECK(icon->mapToItem(editor, QPointF()).x() < breadcrumbs->mapToItem(editor, QPointF()).x());
    CHECK(breadcrumbs->property("alignment").toString() == QStringLiteral("right"));
    CHECK(title->width() > 0);
    bool wrappedLabel = false;
    for (auto* label : breadcrumbs->childItems()) {
        if (!label->property("text").isValid()) continue;
        CHECK(label->property("elide").toInt() == Qt::ElideNone);
        CHECK_FALSE(label->property("truncated").toBool());
        CHECK(label->width() <= breadcrumbs->width());
        wrappedLabel |= label->property("lineCount").toInt() > 1;
    }
    CHECK(wrappedLabel);
    qobject_cast<QQuickWindow*>(host.get())->setWidth(900);
    QTest::qWait(30);
    auto* window = qobject_cast<QQuickWindow*>(host.get());
    REQUIRE(window);
    window->requestActivate();
    editor->forceActiveFocus();
    QTest::qWait(30);
    QTest::keyClick(window, Qt::Key_M, Qt::ControlModifier | Qt::ShiftModifier);
    QTest::qWait(30);
    CHECK_FALSE(editor->property("formattingBarCollapsed").toBool());
    CHECK(bar->isVisible());
    CHECK(content->height() == shownHeight);
    CHECK(std::abs(centerY(breadcrumbs) - centerY(title)) <= 1);
    window->setWidth(400);
    QTest::qWait(30);
    CHECK(std::abs(centerY(breadcrumbs) - centerY(title)) <= 1);
    CHECK(breadcrumbs->height() > 20);
}
