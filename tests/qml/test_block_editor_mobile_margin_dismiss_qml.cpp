#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QPoint>
#include <QPointingDevice>
#include <QQuickItem>
#include <QQuickWindow>
#include <QStringList>
#include <QTest>
#include <QUrl>
#include <QtGlobal>
#include <functional>
#include <memory>

#include "ui/qml_types.hpp"

namespace {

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

bool waitUntil(const std::function<bool()>& predicate, int timeoutMs = 2000, int stepMs = 20) {
    const int iterations = timeoutMs / stepMs;
    for (int i = 0; i < iterations; ++i) {
        if (predicate()) {
            return true;
        }
        QTest::qWait(stepMs);
    }
    return predicate();
}

QObject* requireObjectProperty(QObject* object, const char* propertyName) {
    REQUIRE(object);
    const QVariant value = object->property(propertyName);
    REQUIRE(value.isValid());
    auto* child = qvariant_cast<QObject*>(value);
    REQUIRE(child);
    return child;
}

QObject* blockItemAt(QObject* editor, int index) {
    QVariant result;
    const bool invoked = QMetaObject::invokeMethod(editor,
                                                   "blockItemAt",
                                                   Q_RETURN_ARG(QVariant, result),
                                                   Q_ARG(QVariant, index));
    REQUIRE(invoked);
    return qvariant_cast<QObject*>(result);
}

QPointingDevice* touchScreen() {
    static auto* device = QTest::createTouchDevice(QInputDevice::DeviceType::TouchScreen);
    return device;
}

void touchSwipe(QQuickWindow* window, QPoint start, QPoint delta) {
    QTest::touchEvent(window, touchScreen()).press(0, start, window).commit();
    constexpr int steps = 12;
    for (int i = 1; i <= steps; ++i) {
        QTest::touchEvent(window, touchScreen()).move(0, start + delta * i / steps, window).commit();
        QTest::qWait(8);
    }
    QTest::touchEvent(window, touchScreen()).release(0, start + delta, window).commit();
    QTest::qWait(50);
}

std::unique_ptr<QObject> createLongMobilePageHost(QQmlEngine& engine) {
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 480\n"
        "    height: 720\n"
        "    visible: true\n"
        "    BlockEditor {\n"
        "        id: editor\n"
        "        objectName: \"blockEditor\"\n"
        "        anchors.fill: parent\n"
        "        mobileKeyboardDismissEnabled: true\n"
        "    }\n"
        "    Component.onCompleted: {\n"
        "        editor.blocksModel.clear()\n"
        "        for (let i = 0; i < 80; i++) {\n"
        "            editor.blocksModel.append({ blockId: \"b\" + i, blockType: \"paragraph\", content: \"Line \" + i,\n"
        "                depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "        }\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorMobileGutterScrollHost.qml")));
    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);
    return std::unique_ptr<QObject>(component.create());
}

} // namespace

TEST_CASE("QML: Mobile right margin tap dismisses editor focus without moving the caret",
          "[qml][blockeditor][mobile]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 480\n"
        "    height: 720\n"
        "    visible: true\n"
        "    BlockEditor {\n"
        "        id: editor\n"
        "        objectName: \"blockEditor\"\n"
        "        anchors.fill: parent\n"
        "        mobileKeyboardDismissEnabled: true\n"
        "    }\n"
        "    Component.onCompleted: {\n"
        "        editor.blocksModel.clear()\n"
        "        editor.blocksModel.append({\n"
        "            blockId: \"a\",\n"
        "            blockType: \"paragraph\",\n"
        "            content: \"Hello mobile margin\",\n"
        "            depth: 0,\n"
        "            checked: false,\n"
        "            collapsed: false,\n"
        "            language: \"\",\n"
        "            headingLevel: 0\n"
        "        })\n"
        "        editor.focusBlockAt(0, 2)\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorMobileMarginDismissHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(150);

    auto* editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
    REQUIRE(editor);

    REQUIRE(waitUntil([&]() {
        return root->findChild<QObject*>(QStringLiteral("mobileRightMarginDismissZone")) != nullptr;
    }));

    auto* dismissZone = root->findChild<QObject*>(QStringLiteral("mobileRightMarginDismissZone"));
    REQUIRE(dismissZone);
    REQUIRE(dismissZone->property("visible").toBool());
    REQUIRE(dismissZone->property("width").toReal() > 0.0);

    REQUIRE(waitUntil([&]() {
        return blockItemAt(editor, 0) != nullptr;
    }));

    auto* blockDelegate = blockItemAt(editor, 0);
    REQUIRE(blockDelegate);

    auto* textControl = requireObjectProperty(blockDelegate, "textControl");
    REQUIRE(textControl->property("activeFocus").toBool());
    REQUIRE(textControl->property("cursorPosition").toInt() == 2);

    const int clickX = qRound(dismissZone->property("x").toReal() + (dismissZone->property("width").toReal() * 0.5));
    const int clickY = qRound(dismissZone->property("y").toReal() + 120.0);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, QPoint(clickX, clickY), 1);
    QTest::qWait(80);

    REQUIRE(editor->property("currentBlockIndex").toInt() == 0);
    REQUIRE(textControl->property("cursorPosition").toInt() == 2);
    REQUIRE(!textControl->property("activeFocus").toBool());
}

TEST_CASE("QML: Mobile touch swipes in the side gutters scroll the page", "[qml][blockeditor][mobile][touch]") {
    registerTypesOnce();

    QQmlEngine engine;
    auto root = createLongMobilePageHost(engine);
    REQUIRE(root);
    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(200);

    auto* editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
    REQUIRE(editor);
    auto* flickable = root->findChild<QQuickItem*>(QStringLiteral("blockEditorFlickable"));
    REQUIRE(flickable);
    auto* column = root->findChild<QQuickItem*>(QStringLiteral("blockEditorContentColumn"));
    REQUIRE(column);
    REQUIRE(flickable->property("contentHeight").toReal() > flickable->height() * 2);

    const auto columnRight = column->mapToScene(QPointF(column->width(), 0)).x();
    REQUIRE(window->width() - columnRight > 8.0);

    const auto contentY = [&]() { return flickable->property("contentY").toReal(); };
    const auto resetScroll = [&]() {
        flickable->setProperty("contentY", 0.0);
        QTest::qWait(30);
    };
    const int y = qRound(flickable->mapToScene(QPointF(0, flickable->height() * 0.7)).y());

    SECTION("right gutter") {
        resetScroll();
        touchSwipe(window, QPoint(qRound((columnRight + window->width()) * 0.5), y), QPoint(0, -240));
        CHECK(waitUntil([&]() { return contentY() > 50.0; }, 1000));
    }

    SECTION("left gutter drag handle") {
        for (int i = 0; i < 80; ++i) {
            auto* block = blockItemAt(editor, i);
            REQUIRE(block);
            block->setProperty("touchPlatform", true);
        }
        resetScroll();

        // Hover the block under the swipe so its drag handle is showing, the worst case for a swipe in the margin.
        const auto columnLeft = column->mapToScene(QPointF(0, 0)).x();
        QTest::mouseMove(window, QPoint(qRound(columnLeft + 30), y));
        QTest::qWait(30);
        QTest::mouseMove(window, QPoint(qRound(columnLeft + 40), y));
        QTest::qWait(100);
        QQuickItem* handle = nullptr;
        for (int i = 0; i < 80 && !handle; ++i) {
            auto* candidate = blockItemAt(editor, i)->findChild<QQuickItem*>(QStringLiteral("blockDragHandleVisual"));
            REQUIRE(candidate);
            const auto topLeft = candidate->mapToScene(QPointF(0, 0));
            if (candidate->isVisible() && y >= topLeft.y() && y <= topLeft.y() + candidate->height()) handle = candidate;
        }
        REQUIRE(handle);
        const auto handleCenter = handle->mapToScene(QPointF(handle->width() * 0.5, handle->height() * 0.5));
        REQUIRE(handleCenter.x() < columnLeft);

        touchSwipe(window, QPoint(qRound(handleCenter.x()), y), QPoint(0, -240));
        CHECK(waitUntil([&]() { return contentY() > 50.0; }, 1000));
        CHECK_FALSE(editor->property("reorderDragging").toBool());
    }
}

TEST_CASE("QML: Mobile scrolling from the side dismisses the keyboard", "[qml][blockeditor][mobile][touch]") {
    registerTypesOnce();

    QQmlEngine engine;
    auto root = createLongMobilePageHost(engine);
    REQUIRE(root);
    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(200);

    auto* editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
    REQUIRE(editor);
    auto* flickable = root->findChild<QQuickItem*>(QStringLiteral("blockEditorFlickable"));
    REQUIRE(flickable);
    auto* scrollBar = root->findChild<QQuickItem*>(QStringLiteral("blockEditorScrollBar"));
    REQUIRE(scrollBar);
    auto* column = root->findChild<QQuickItem*>(QStringLiteral("blockEditorContentColumn"));
    REQUIRE(column);

    REQUIRE(QMetaObject::invokeMethod(editor, "focusBlockAt", Q_ARG(QVariant, 2), Q_ARG(QVariant, 3)));
    QTest::qWait(50);
    auto* textControl = requireObjectProperty(blockItemAt(editor, 2), "textControl");
    REQUIRE(textControl->property("activeFocus").toBool());

    const auto contentY = [&]() { return flickable->property("contentY").toReal(); };
    QPoint start;

    SECTION("scroll bar drag") {
        const auto handleTop = scrollBar->mapToScene(QPointF(scrollBar->width() * 0.5, 0));
        start = QPoint(qRound(handleTop.x()), qRound(handleTop.y() + 20));
    }
    SECTION("right gutter swipe") {
        const auto columnRight = column->mapToScene(QPointF(column->width(), 0)).x();
        const auto scrollBarLeft = scrollBar->mapToScene(QPointF(0, 0)).x();
        start = QPoint(qRound((columnRight + scrollBarLeft) * 0.5),
                       qRound(flickable->mapToScene(QPointF(0, flickable->height() * 0.7)).y()));
    }

    const QPoint delta = scrollBar->mapToScene(QPointF(0, 0)).x() <= start.x() ? QPoint(0, 240) : QPoint(0, -240);
    touchSwipe(window, start, delta);

    CHECK(waitUntil([&]() { return contentY() > 50.0; }, 1000));
    CHECK_FALSE(textControl->property("activeFocus").toBool());
    CHECK(textControl->property("cursorPosition").toInt() == 3);
}
