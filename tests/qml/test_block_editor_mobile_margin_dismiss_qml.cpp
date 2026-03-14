#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QPoint>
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
