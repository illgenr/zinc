#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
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
