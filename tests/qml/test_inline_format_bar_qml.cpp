#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QCoreApplication>
#include <QScopeGuard>
#include <QSettings>
#include <QRegularExpression>
#include <QString>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>
#include <memory>
#include <cmath>
#include "editable_text_helpers.hpp"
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
    REQUIRE(qml.contains(QStringLiteral("readonly property int _desktopPadding: ThemeManager.spacingTiny")));
    REQUIRE(qml.contains(QStringLiteral("anchors.margins: root._isMobile ? root._mobilePadding : root._desktopPadding")));
    REQUIRE(qml.contains(QStringLiteral("function controlNaturalWidth(child)")));
    REQUIRE(qml.contains(QStringLiteral("return Math.max(implicit, explicit)")));
    REQUIRE(qml.contains(QStringLiteral("id: fontCombo")));
    REQUIRE(qml.contains(QStringLiteral("id: sizeCombo")));
    REQUIRE(qml.contains(QStringLiteral("text: qsTr(\"Formatting\")")));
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
    REQUIRE(blockEditor.contains(QStringLiteral("if (AndroidUtils.isAndroid() || PlatformInfo.os === \"ios\")")));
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
    // Keep the formatting strip compact above and below its controls.
    CHECK(bar->property("_verticalPadding").toInt() == 2);
    CHECK(bar->parentItem()->y() == 4);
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
    auto labels = breadcrumbs->childItems();
    while (!labels.isEmpty()) {
        auto* label = labels.takeFirst();
        labels.append(label->childItems());
        if (!label->property("text").isValid()) continue;
        CHECK(label->property("elide").toInt() == Qt::ElideLeft);
        CHECK(label->property("lineCount").toInt() <= 1);
        CHECK(label->width() <= breadcrumbs->width());
        wrappedLabel |= label->property("lineCount").toInt() > 1;
    }
    CHECK_FALSE(wrappedLabel);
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
    CHECK(breadcrumbs->height() > 0);
}

TEST_CASE("QML: layout size scales spacing and formatting controls", "[qml][formatting][layout-size]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import zinc
        Item {
            width: 360; height: 600
            property int padding: ThemeManager.spacingLarge
            function resizeLayout(level) { ThemeManager.setFontScale(level) }
            InlineFormatBar { objectName: "bar"; width: parent.width }
        }
    )", QUrl("qrc:/qt/qml/zinc/LayoutSizeTest.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    auto* bar = host->findChild<QQuickItem*>(QStringLiteral("bar"));
    REQUIRE(bar);
    int previousPadding = 0;
    QQuickItem* boldButton = nullptr;
    for (auto* child : bar->findChildren<QQuickItem*>()) {
        if (child->property("text").toString() == "B" && child->property("focusPolicy").isValid()) {
            boldButton = child;
            break;
        }
    }
    REQUIRE(boldButton);
    qreal previousHeight = 0;
    // Preserve the original persisted Small/Medium/Large numeric values.
    for (const int level : {3, 0, 1, 2, 4}) {
        REQUIRE(QMetaObject::invokeMethod(host.get(), "resizeLayout", Q_ARG(QVariant, level)));
        QTest::qWait(20);
        const int padding = host->property("padding").toInt();
        CHECK(padding > previousPadding);
        CHECK(boldButton->height() > previousHeight);
        previousPadding = padding;
        previousHeight = boldButton->height();
    }
    REQUIRE(QMetaObject::invokeMethod(host.get(), "resizeLayout", Q_ARG(QVariant, 1)));
}

TEST_CASE("QML: formatting collapse survives component recreation", "[qml][formatting][format-bar-state]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData("import zinc; InlineFormatBar {}", QUrl("qrc:/qt/qml/zinc/FormatStateTest.qml"));
    std::unique_ptr<QObject> first(component.create());
    REQUIRE(first);
    REQUIRE(first->setProperty("collapsed", true));
    first.reset();
    std::unique_ptr<QObject> second(component.create());
    REQUIRE(second);
    CHECK(second->property("collapsed").toBool());
    second->setProperty("collapsed", false);
}

TEST_CASE("QML: formatting visibility persists across engines", "[qml][formatting][format-bar-state]") {
    zinc::ui::registerQmlTypes();
    const auto originalName = QCoreApplication::applicationName();
    QCoreApplication::setApplicationName("zinc_format_bar_settings_test");
    const auto restoreName = qScopeGuard([&] { QCoreApplication::setApplicationName(originalName); });
    QSettings settings;
    const auto key = QStringLiteral("Appearance/formattingBarCollapsed");
    const auto original = settings.value(key);
    const auto restoreSetting = qScopeGuard([&] {
        if (original.isValid()) settings.setValue(key, original);
        else settings.remove(key);
        settings.sync();
    });
    settings.remove(key);
    settings.sync();
    for (const bool collapsed : {true, false}) {
        {
            QQmlEngine engine;
            QQmlComponent component(&engine);
            component.setData("import zinc; InlineFormatBar {}", QUrl("qrc:/qt/qml/zinc/PersistFormatTest.qml"));
            std::unique_ptr<QObject> bar(component.create());
            REQUIRE(bar);
            REQUIRE(bar->setProperty("collapsed", collapsed));
        }
        settings.sync();
        CHECK(settings.value(key).toBool() == collapsed);
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData("import zinc; InlineFormatBar {}", QUrl("qrc:/qt/qml/zinc/RestoreFormatTest.qml"));
        std::unique_ptr<QObject> restored(component.create());
        REQUIRE(restored);
        CHECK(restored->property("collapsed").toBool() == collapsed);
    }
}

TEST_CASE("QML: desktop page title aligns with content and icon sits in the gutter", "[qml][formatting][page-header]") {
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
                id: editor
                pageId: "align-page"; pageTitle: "Aligned title"
            }
            Component.onCompleted: editor.blocksModel.append({ blockId: "a", blockType: "paragraph", content: "Body", depth: 0, checked: false, collapsed: false, language: "", headingLevel: 0 })
        }
    )", QUrl("qrc:/qt/qml/zinc/TitleAlignTest.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    auto* editor = host->findChild<QQuickItem*>(QStringLiteral("editor"));
    REQUIRE(editor);
    QTest::qWait(50);
    auto* title = host->findChild<QQuickItem*>(QStringLiteral("titleInput"));
    auto* icon = host->findChild<QQuickItem*>(QStringLiteral("pageIconButton"));
    const auto findItem = [](auto&& self, QQuickItem* item, const QString& name) -> QQuickItem* {
        if (!item) return nullptr;
        if (item->objectName() == name) return item;
        for (auto* child : item->childItems()) {
            if (auto* found = self(self, child, name)) return found;
        }
        return nullptr;
    };
    auto* block = ensureEditableText(findItem(findItem, editor, QStringLiteral("blockDelegate_0")));
    REQUIRE(title);
    REQUIRE(icon);
    REQUIRE(block);

    // Full width lets blocks run under the page icon; otherwise body text lines up with the title.
    const auto check = [&](bool fullWidth) {
        const qreal titleX = title->mapToItem(editor, QPointF()).x();
        const qreal blockX = block->mapToItem(editor, QPointF()).x();
        const qreal iconLeft = icon->mapToItem(editor, QPointF()).x();
        const qreal iconRight = icon->mapToItem(editor, QPointF(icon->width(), 0)).x();
        INFO("title x " << titleX << " body text x " << blockX << " icon " << iconLeft << ".." << iconRight);
        if (fullWidth) CHECK(blockX < titleX);
        else CHECK(std::abs(titleX - blockX) <= 1);
        CHECK(iconRight <= titleX);
        CHECK(iconLeft >= 0);
    };
    check(false);
    qobject_cast<QQuickWindow*>(host.get())->setWidth(420);
    QTest::qWait(50);
    check(false);
    REQUIRE(editor->setProperty("fullWidth", true));
    QTest::qWait(50);
    check(true);
}

TEST_CASE("QML: mobile formatting bar can be hidden from the editor menu", "[qml][formatting][format-bar-state]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData("import zinc; InlineFormatBar {}", QUrl("qrc:/qt/qml/zinc/MobileHiddenTest.qml"));
    std::unique_ptr<QObject> first(component.create());
    REQUIRE(first);
    CHECK_FALSE(first->property("mobileHidden").toBool());
    REQUIRE(first->setProperty("mobileHidden", true));
    // Mobile hiding is independent from the desktop collapse state.
    CHECK_FALSE(first->property("collapsed").toBool());
    first.reset();
    std::unique_ptr<QObject> second(component.create());
    REQUIRE(second);
    CHECK(second->property("mobileHidden").toBool());
    second->setProperty("mobileHidden", false);

    const auto bar = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/InlineFormatBar.qml"));
    REQUIRE(bar.contains(QStringLiteral("visible: root._isMobile ? !root.mobileHidden : !root.collapsed")));

    const auto blockEditor = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/BlockEditor.qml"));
    REQUIRE(blockEditor.contains(QStringLiteral("property alias formattingBarHidden: formatBar.mobileHidden")));

    const auto mainQml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    const auto menuStart = mainQml.indexOf(QStringLiteral("id: mobileEditorOptionsMenu"));
    const auto itemStart = mainQml.indexOf(QStringLiteral("objectName: \"mobileEditorFormattingBarMenuItem\""));
    REQUIRE(menuStart >= 0);
    REQUIRE(itemStart > menuStart);
    const auto item = mainQml.mid(itemStart, 600);
    REQUIRE(item.contains(QStringLiteral("qsTr(\"Show formatting bar\") : qsTr(\"Hide formatting bar\")")));
    // The mobile editor isn't root.blockEditor (that is the desktop cache), so toggle the shared setting.
    REQUIRE(item.contains(QStringLiteral("ThemeManager.mobileFormattingBarHidden = !ThemeManager.mobileFormattingBarHidden")));
}
