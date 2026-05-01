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
    REQUIRE(qml.contains(QStringLiteral("readonly property int desktopMinWidth: root.collapsed ? 0 : 400")));
    REQUIRE(qml.contains(QStringLiteral("readonly property int expandedNaturalWidth")));
    REQUIRE(qml.contains(QStringLiteral("implicitWidth: root.collapsed ? collapsedRow.implicitWidth : expandedNaturalWidth")));
    REQUIRE(qml.contains(QStringLiteral("readonly property int _desktopPadding: 4")));
    REQUIRE(qml.contains(QStringLiteral("anchors.margins: root._isMobile ? root._mobilePadding : root._desktopPadding")));
    REQUIRE(qml.contains(QStringLiteral("function controlNaturalWidth(child)")));
    REQUIRE(qml.contains(QStringLiteral("return Math.max(implicit, explicit)")));
    REQUIRE(qml.contains(QStringLiteral("anchors.verticalCenter: parent.verticalCenter")));
    REQUIRE(qml.contains(QStringLiteral("id: fontCombo")));
    REQUIRE(qml.contains(QStringLiteral("id: sizeCombo")));
    REQUIRE(qml.contains(QStringLiteral("text: \"Formatting\"")));
    REQUIRE(qml.contains(QStringLiteral("text: \"▾\"")));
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
    REQUIRE(blockEditor.contains(QStringLiteral("return formatBar.collapsed ? Math.min(expanded, 320) : expanded")));
    REQUIRE(blockEditor.contains(QStringLiteral("Math.min(desktopAvailableWidth,")));
    REQUIRE(blockEditor.contains(QStringLiteral("return Math.round(desktopCenterX - width / 2)")));

    // Formatting changes coming from toolbar pickers should not steal focus back to the editor.
    REQUIRE(blockEditor.contains(QStringLiteral("focusTarget")));
    REQUIRE(blockEditor.contains(QStringLiteral("toolbar")));

    const auto mainQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!mainQml.isEmpty());
    REQUIRE(mainQml.contains(QStringLiteral("topLeftReservedWidth: ThemeManager.spacingMedium")));
    REQUIRE(mainQml.contains(QStringLiteral("readonly property int editorHeaderActionsFirstRowWidth")));
    REQUIRE(mainQml.contains(QStringLiteral("readonly property bool editorHeaderActionsUnderFormatBar")));
    REQUIRE(mainQml.contains(QStringLiteral("topRightReservedWidth: editorContent.editorHeaderActionsUnderFormatBar")));
    REQUIRE(mainQml.contains(QStringLiteral("anchors.topMargin: editorContent.editorHeaderActionsUnderFormatBar")));
    REQUIRE(mainQml.contains(QStringLiteral("blockEditor.topOverlayReservedHeight")));
    REQUIRE(mainQml.contains(QStringLiteral("id: viewHistoryBackButton")));
    REQUIRE(mainQml.contains(QStringLiteral("id: viewHistoryForwardButton")));
    REQUIRE(mainQml.contains(QStringLiteral("id: editorModeToggleButton")));
    REQUIRE(mainQml.contains(QStringLiteral("text: \"←\"")));
    REQUIRE(mainQml.contains(QStringLiteral("text: \"→\"")));
    REQUIRE(mainQml.contains(QStringLiteral("color: ThemeManager.text")));
    REQUIRE(mainQml.contains(QStringLiteral("parent.hovered ? ThemeManager.surfaceHover")));
}
