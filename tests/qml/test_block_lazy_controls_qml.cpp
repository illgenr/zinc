#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRectF>
#include <QTest>
#include <memory>

#include "ui/qml_types.hpp"

namespace {

std::unique_ptr<QObject> create(QQmlEngine& engine, const QByteArray& body) {
    zinc::ui::registerQmlTypes();
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport QtQuick.Controls\nimport zinc\n" + body,
                      QUrl("qrc:/qt/qml/zinc/tests/LazyBlockControlsHost.qml"));
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    auto object = std::unique_ptr<QObject>(component.create());
    REQUIRE(object);
    return object;
}

QQuickItem* blockAt(QObject* editor, int index) {
    QVariant block;
    REQUIRE(QMetaObject::invokeMethod(editor, "blockItemAt", Q_RETURN_ARG(QVariant, block), Q_ARG(QVariant, index)));
    return qobject_cast<QQuickItem*>(block.value<QObject*>());
}

// Objects of the given class (or a QML subclass of it) owned by the block delegate.
int countInBlock(QObject* block, const char* className) {
    int count = 0;
    for (auto* child : block->findChildren<QObject*>()) {
        if (child->inherits(className)) ++count;
    }
    return count;
}

int editableTextCount(QObject* block) {
    return int(block->findChildren<QQuickItem*>(QStringLiteral("editableBlockText")).size());
}

} // namespace

TEST_CASE("Unfocused text blocks build only their rendered text", "[qml][editor][memory]") {
    QQmlEngine engine;
    auto root = create(engine, R"QML(
        ApplicationWindow {
            width: 900; height: 2400; visible: true
            BlockEditor { id: editor; objectName: "blockEditor"; anchors.fill: parent }
            Component.onCompleted: {
                const types = ["paragraph", "heading", "quote", "todo"]
                editor.blocksModel.clear()
                for (let i = 0; i < 16; ++i)
                    editor.blocksModel.append({ blockId: "b" + i, blockType: types[i % types.length], depth: 0,
                                                content: "Block " + i + " [link](https://example.com/" + i + ")" })
            }
        }
    )QML");
    auto* editor = root->findChild<QObject*>("blockEditor");
    REQUIRE(editor);
    QTest::qWait(100);

    for (int i = 0; i < 16; ++i) {
        INFO("block " << i);
        auto* block = blockAt(editor, i);
        REQUIRE(block);
        REQUIRE(block->findChild<QQuickItem*>(QStringLiteral("renderedBlockText")));
        CHECK(editableTextCount(block) == 0);
        // Link menu and hover tooltip popups are created on first use.
        CHECK(countInBlock(block, "QQuickMenu") == 0);
        CHECK(countInBlock(block, "QQuickToolTip") == 0);
    }

    // Focusing a block builds its editable control; its neighbours stay rendered-only.
    REQUIRE(QMetaObject::invokeMethod(editor, "focusBlockAt", Q_ARG(QVariant, 2), Q_ARG(QVariant, 0)));
    QTest::qWait(50);
    auto* focused = blockAt(editor, 2);
    CHECK(editableTextCount(focused) == 1);
    auto* control = qvariant_cast<QQuickItem*>(focused->property("textControl"));
    REQUIRE(control);
    CHECK(control->hasActiveFocus());
    CHECK(control->property("text").toString() == QStringLiteral("Block 2 link"));
    CHECK(editableTextCount(blockAt(editor, 1)) == 0);
    CHECK(editableTextCount(blockAt(editor, 3)) == 0);
}

TEST_CASE("A tap on unfocused rendered text puts the caret under the tap", "[qml][editor][mobile]") {
    QQmlEngine engine;
    auto root = create(engine, R"QML(
        ApplicationWindow {
            width: 900; height: 800; visible: true
            BlockEditor { id: editor; objectName: "blockEditor"; anchors.fill: parent }
            Component.onCompleted: {
                const types = ["paragraph", "heading", "quote", "todo"]
                editor.blocksModel.clear()
                for (let i = 0; i < types.length; ++i)
                    editor.blocksModel.append({ blockId: "b" + i, blockType: types[i], depth: 0, headingLevel: 2,
                                                content: "Tap somewhere in the middle of this block" })
            }
        }
    )QML");
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    REQUIRE(window);
    auto* editor = root->findChild<QObject*>("blockEditor");
    REQUIRE(editor);
    QTest::qWait(100);

    for (int i = 0; i < 4; ++i) {
        INFO("block " << i);
        auto* block = blockAt(editor, i);
        REQUIRE(block);
        auto* rendered = block->findChild<QQuickItem*>(QStringLiteral("renderedBlockText"));
        REQUIRE(rendered);
        // Just right of "Tap somewhere in the middle" (27 characters).
        QRectF target;
        REQUIRE(QMetaObject::invokeMethod(rendered, "positionToRectangle", Q_RETURN_ARG(QRectF, target), Q_ARG(int, 27)));
        const QPointF scenePoint = rendered->mapToScene(QPointF(target.x() + 1, target.center().y()));
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, scenePoint.toPoint());
        QTest::qWait(50);

        auto* control = qvariant_cast<QQuickItem*>(block->property("textControl"));
        REQUIRE(control);
        CHECK(control->hasActiveFocus());
        CHECK(control->property("cursorPosition").toInt() == 27);
    }
}

TEST_CASE("A tap on a rendered nested list puts the caret on the tapped character", "[qml][editor][mobile]") {
    QQmlEngine engine;
    auto root = create(engine, R"QML(
        ApplicationWindow {
            width: 900; height: 800; visible: true
            BlockEditor { id: editor; objectName: "blockEditor"; anchors.fill: parent }
            Component.onCompleted: {
                editor.blocksModel.clear()
                editor.blocksModel.append({ blockId: "list", blockType: "paragraph", depth: 0,
                                            content: "- first item\n    - nested words here" })
            }
        }
    )QML");
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    REQUIRE(window);
    auto* editor = root->findChild<QObject*>("blockEditor");
    REQUIRE(editor);
    QTest::qWait(100);

    auto* block = blockAt(editor, 0);
    REQUIRE(block);
    auto* rendered = block->findChild<QQuickItem*>(QStringLiteral("renderedBlockText"));
    REQUIRE(rendered);
    QString renderedText;
    REQUIRE(QMetaObject::invokeMethod(rendered, "getText", Q_RETURN_ARG(QString, renderedText),
                                      Q_ARG(int, 0), Q_ARG(int, rendered->property("length").toInt())));
    const int renderedPos = int(renderedText.indexOf(QStringLiteral("words")));
    REQUIRE(renderedPos > 0);
    QRectF target;
    REQUIRE(QMetaObject::invokeMethod(rendered, "positionToRectangle", Q_RETURN_ARG(QRectF, target), Q_ARG(int, renderedPos)));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                      rendered->mapToScene(QPointF(target.x() + 1, target.center().y())).toPoint());
    QTest::qWait(50);

    auto* control = qvariant_cast<QQuickItem*>(block->property("textControl"));
    REQUIRE(control);
    CHECK(control->hasActiveFocus());
    const QString text = control->property("text").toString();
    INFO(text.toStdString());
    CHECK(control->property("cursorPosition").toInt() == text.indexOf(QStringLiteral("words")));
}
