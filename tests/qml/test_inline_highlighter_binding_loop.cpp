#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickWindow>
#include <QQuickItem>
#include <QFile>
#include <QPointingDevice>
#include <QTest>
#include <QUrl>
#include <atomic>
#include <memory>

#include "editable_text_helpers.hpp"
#include "ui/qml_types.hpp"

namespace {

std::atomic<bool>* gSawBindingLoop = nullptr;
QtMessageHandler gPreviousHandler = nullptr;

void messageHandler(QtMsgType type, const QMessageLogContext& ctx, const QString& msg) {
    if (type == QtWarningMsg &&
        msg.contains(QStringLiteral("Binding loop detected for property \"runs\""))) {
        if (gSawBindingLoop) {
            gSawBindingLoop->store(true);
        }
    }
    if (gPreviousHandler) {
        gPreviousHandler(type, ctx, msg);
    }
}

void registerTypesOnce() {
    static bool registered = false;
    if (registered) {
        return;
    }
    zinc::ui::registerQmlTypes();
    registered = true;
}

QString formatErrors(const QList<QQmlError>& errors) {
    QStringList lines;
    lines.reserve(errors.size());
    for (const auto& error : errors) {
        lines.append(error.toString());
    }
    return lines.join('\n');
}

QQuickWindow* requireWindow(QObject* root) {
    auto* window = qobject_cast<QQuickWindow*>(root);
    REQUIRE(window);
    return window;
}

} // namespace

TEST_CASE("QML: InlineRichTextHighlighter does not cause runs binding loop warnings", "[qml][inlinerichtext]") {
    registerTypesOnce();

    std::atomic<bool> sawBindingLoop{false};
    gSawBindingLoop = &sawBindingLoop;
    gPreviousHandler = qInstallMessageHandler(messageHandler);

    auto restoreHandler = [&]() {
        qInstallMessageHandler(gPreviousHandler);
        gPreviousHandler = nullptr;
        gSawBindingLoop = nullptr;
    };

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "  width: 800\n"
        "  height: 600\n"
        "  visible: true\n"
        "  ParagraphBlock {\n"
        "    id: p\n"
        "    objectName: \"paragraph\"\n"
        "    anchors.fill: parent\n"
        "    content: \"Hello **world**\"\n"
        "    editor: null\n"
        "    blockIndex: 0\n"
        "  }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/InlineHighlighterBindingLoopHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        restoreHandler();
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(50);

    // Stress a few content changes to drive runs updates.
    auto* paragraph = root->findChild<QObject*>(QStringLiteral("paragraph"));
    REQUIRE(paragraph);
    paragraph->setProperty("content", QStringLiteral("Hello *there*"));
    QTest::qWait(10);
    paragraph->setProperty("content", QStringLiteral("Hello **again**"));
    QTest::qWait(10);
    paragraph->setProperty("content", QStringLiteral("Plain text"));
    QTest::qWait(50);

    restoreHandler();
    REQUIRE_FALSE(sawBindingLoop.load());
}

TEST_CASE("QML: imported links keep their labels when focused and remain editable", "[qml][links][importedlinks]") {
    registerTypesOnce();
    QString blockType;
    SECTION("Paragraph") { blockType = "ParagraphBlock"; }
    SECTION("Heading") { blockType = "HeadingBlock"; }
    SECTION("Quote") { blockType = "QuoteBlock"; }
    SECTION("Todo") { blockType = "TodoBlock"; }
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData((R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            width: 800; height: 600; visible: true
            property string followed: ""
            QtObject {
                id: mockEditor
                property bool renderBlocksWhenNotFocused: true
                property var contextMenuTextControl: null
                function externalLinkRequested(url) { followed = url }
            }
    )" + blockType + R"( {
                anchors.fill: parent
                editor: mockEditor
                content: "Before [Imported](https://example.com/a_(b)) after"
            }
        }
    )").toUtf8(), QUrl("qrc:/qt/qml/zinc/tests/ImportedLinkFocusHost.qml"));
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    auto* window = requireWindow(root.get());
    QTest::qWait(50);
    auto* text = ensureEditableText(root.get());
    REQUIRE(text);
    text->forceActiveFocus();
    for (int pos = 0; pos <= 21; ++pos) {
        text->setProperty("cursorPosition", pos);
        REQUIRE(text->property("text").toString() == "Before Imported after");
    }
    text->setProperty("cursorPosition", 9);
    QTest::keyClick(window, Qt::Key_Return, Qt::ControlModifier);
    REQUIRE(root->property("followed").toString() == "https://example.com/a_(b)");
    QTest::keyClick(window, Qt::Key_E, Qt::ControlModifier);
    REQUIRE(text->property("text").toString() == "Before [Imported](https://example.com/a_(b)) after");
}

TEST_CASE("QML: mobile link taps follow and holds edit at the pressed position", "[qml][links][mobilelinks]") {
    registerTypesOnce();
    const auto blockType = GENERATE("ParagraphBlock", "HeadingBlock", "QuoteBlock", "TodoBlock");
    const auto href = GENERATE("https://example.com", "zinc://page/child");
    const auto gesture = GENERATE(0, 1, 2, 3, 4);
    const bool mobile = gesture < 4;
    const bool initiallyEditing = mobile && (gesture & 1);
    const bool hold = mobile && (gesture & 2);
    INFO(blockType << " " << href << " editing=" << initiallyEditing << " hold=" << hold << " mobile=" << mobile);
    QQmlEngine engine;
    QQmlComponent hostComponent(&engine);
    hostComponent.setData(R"(
        import QtQuick
        import QtQuick.Controls
        ApplicationWindow {
            id: host
            width: 480; height: 320; visible: true
            property string followed: ""
            QtObject {
                objectName: "mockEditor"
                property bool renderBlocksWhenNotFocused: true
                property var contextMenuTextControl: null
                function externalLinkRequested(url) { host.followed = url }
                function navigateToPage(id) { host.followed = "zinc://page/" + id }
            }
        }
    )", QUrl("qrc:/qt/qml/zinc/tests/MobileLinkHost.qml"));
    std::unique_ptr<QObject> host(hostComponent.create());
    REQUIRE(host);
    auto* window = requireWindow(host.get());
    const auto sourceUrl = QStringLiteral("qrc:/qt/qml/zinc/qml/components/blocks/%1.qml").arg(blockType);
    QFile source(QStringLiteral(":/qt/qml/zinc/qml/components/blocks/%1.qml").arg(blockType));
    REQUIRE(source.open(QIODevice::ReadOnly));
    auto qml = source.readAll();
    // Exercise the production mobile handlers on the offscreen desktop platform.
    if (mobile) qml.replace("PlatformInfo.os === \"android\" || PlatformInfo.os === \"ios\"", "true");
    QQmlComponent component(&engine);
    component.setData(qml, QUrl(sourceUrl));
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> block(component.createWithInitialProperties({
        {"editor", QVariant::fromValue(host->findChild<QObject*>("mockEditor"))},
        {"content", QStringLiteral("Before [Imported](%1) after").arg(href)},
        {"width", 480}, {"height", 200}
    }));
    REQUIRE(block);
    auto* item = qobject_cast<QQuickItem*>(block.get());
    REQUIRE(item);
    item->setParentItem(window->contentItem());
    auto* edit = ensureEditableText(block.get());
    auto* rendered = block->findChild<QQuickItem*>("renderedBlockText");
    REQUIRE(edit);
    REQUIRE(rendered);
    if (initiallyEditing) edit->forceActiveFocus();
    QTest::qWait(50);
    auto* target = initiallyEditing ? edit : rendered;
    QRectF rect;
    REQUIRE(QMetaObject::invokeMethod(target, "positionToRectangle", Q_RETURN_ARG(QRectF, rect), Q_ARG(int, 10)));
    const auto point = target->mapToScene(QPointF(rect.x() + 1, rect.center().y())).toPoint();
    if (!mobile) {
        // Desktop: plain click follows, Ctrl+click swaps the link for its raw markdown.
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, point);
        REQUIRE(host->property("followed").toString() == href);
        host->setProperty("followed", QString());
        REQUIRE(rendered->isVisible());
        QTest::mouseClick(window, Qt::LeftButton, Qt::ControlModifier, point);
        QTest::qWait(50);
        REQUIRE(host->property("followed").toString().isEmpty());
        REQUIRE(edit->hasActiveFocus());
        REQUIRE(edit->property("text").toString() == QStringLiteral("Before [Imported](%1) after").arg(href));
        return;
    }
    static auto* touch = QTest::createTouchDevice(QInputDevice::DeviceType::TouchScreen);
    QTest::touchEvent(window, touch).press(0, point, window).commit();
    if (hold) QTest::qWait(1100);
    QTest::touchEvent(window, touch).release(0, point, window).commit();
    QTest::qWait(50);
    if (hold) {
        REQUIRE(host->property("followed").toString().isEmpty());
        REQUIRE(edit->hasActiveFocus());
        REQUIRE(edit->property("cursorPosition").toInt() == 10);
        REQUIRE(edit->property("selectionStart") == edit->property("selectionEnd"));
    } else {
        REQUIRE(host->property("followed").toString() == href);
    }
    REQUIRE(edit->property("text").toString() == "Before Imported after");
}
