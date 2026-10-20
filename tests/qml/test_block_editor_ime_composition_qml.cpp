#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QCoreApplication>
#include <QInputMethodEvent>
#include <QMetaObject>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickWindow>
#include <QStringList>
#include <QTest>
#include <QUrl>
#include <memory>
#include <string>

#include "ui/qml_types.hpp"

// L4.1 (docs/localization-spec.md): Japanese IMEs commit a conversion with Enter and use
// Tab, arrows and Backspace to edit the preedit. While the focused editor is composing,
// block handlers must not split, merge, indent, delete or move between blocks.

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

QByteArray hostQml(const QString& blockType, const QString& firstContent) {
    const auto block = [&](const QString& id, const QString& type, const QString& content) {
        return QStringLiteral(
                   "        editor.blocksModel.append({ blockId: \"%1\", blockType: \"%2\", content: \"%3\",\n"
                   "            depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: %4 })\n")
            .arg(id, type, content, type == QStringLiteral("heading") ? QStringLiteral("1") : QStringLiteral("0"));
    };
    return QStringLiteral(
               "import QtQuick\n"
               "import QtQuick.Controls\n"
               "import zinc\n"
               "ApplicationWindow {\n"
               "    width: 800\n"
               "    height: 600\n"
               "    visible: true\n"
               "    function blockCount() { return editor.blocksModel.count }\n"
               "    function blockDepth(i) { return editor.blocksModel.get(i).depth }\n"
               "    function blockType(i) { return editor.blocksModel.get(i).blockType }\n"
               "    BlockEditor {\n"
               "        id: editor\n"
               "        objectName: \"blockEditor\"\n"
               "        anchors.fill: parent\n"
               "    }\n"
               "    Component.onCompleted: {\n"
               "        editor.blocksModel.clear()\n"
               "%1%2"
               "        editor.focusBlockAt(0, %3)\n"
               "    }\n"
               "}\n")
        .arg(block(QStringLiteral("a"), blockType, firstContent),
             block(QStringLiteral("b"), QStringLiteral("paragraph"), QStringLiteral("Next")))
        .arg(firstContent.size())
        .toUtf8();
}

struct Host {
    QQmlEngine engine;
    std::unique_ptr<QObject> root;
    QQuickWindow* window = nullptr;
    QObject* editor = nullptr;

    Host(const QString& blockType, const QString& firstContent) {
        registerTypesOnce();
        QQmlComponent component(&engine);
        component.setData(hostQml(blockType, firstContent),
                          QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorImeCompositionHost.qml")));
        if (component.status() == QQmlComponent::Error) {
            FAIL(formatErrors(component.errors()).toStdString());
        }
        REQUIRE(component.status() == QQmlComponent::Ready);
        root.reset(component.create());
        REQUIRE(root);
        window = qobject_cast<QQuickWindow*>(root.get());
        REQUIRE(window);
        window->show();
        QTest::qWait(150);
        editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
        REQUIRE(editor);
    }

    QVariant call(const char* name, QVariant arg = {}) {
        QVariant result;
        const bool ok = arg.isValid()
            ? QMetaObject::invokeMethod(root.get(), name, Q_RETURN_ARG(QVariant, result), Q_ARG(QVariant, arg))
            : QMetaObject::invokeMethod(root.get(), name, Q_RETURN_ARG(QVariant, result));
        REQUIRE(ok);
        return result;
    }
    int blockCount() { return call("blockCount").toInt(); }
    int blockDepth(int i) { return call("blockDepth", i).toInt(); }
    QString blockType(int i) { return call("blockType", i).toString(); }

    QQuickItem* focusItem() {
        auto* item = window->activeFocusItem();
        REQUIRE(item);
        return item;
    }

    void preedit(const QString& text) {
        QList<QInputMethodEvent::Attribute> attributes{
            {QInputMethodEvent::Cursor, static_cast<int>(text.size()), 1, QVariant()}};
        QInputMethodEvent event(text, attributes);
        QCoreApplication::sendEvent(focusItem(), &event);
        QTest::qWait(30);
    }

    void commit(const QString& text) {
        QInputMethodEvent event;
        event.setCommitString(text);
        QCoreApplication::sendEvent(focusItem(), &event);
        QTest::qWait(30);
    }

    void key(Qt::Key key) {
        QTest::keyClick(window, key);
        QTest::qWait(80);
    }
};

} // namespace

TEST_CASE("QML: BlockEditor ignores block keys while an IME is composing",
          "[qml][blockeditor][ime][i18n]") {
    const QString blockType = GENERATE(QStringLiteral("paragraph"),
                                       QStringLiteral("heading"),
                                       QStringLiteral("quote"),
                                       QStringLiteral("todo"),
                                       QStringLiteral("toggle"),
                                       QStringLiteral("bulleted"),
                                       QStringLiteral("numbered"));
    const std::string typeName = blockType.toStdString();
    CAPTURE(typeName);

    Host host(blockType, QStringLiteral("abc"));
    REQUIRE(host.blockCount() == 2);
    REQUIRE(host.editor->property("currentBlockIndex").toInt() == 0);

    host.preedit(QStringLiteral("にほん"));
    REQUIRE(host.focusItem()->property("inputMethodComposing").toBool());

    host.key(Qt::Key_Return);
    CHECK(host.blockCount() == 2);

    host.key(Qt::Key_Enter);
    CHECK(host.blockCount() == 2);

    host.key(Qt::Key_Tab);
    CHECK(host.blockDepth(0) == 0);

    host.key(Qt::Key_Down);
    CHECK(host.editor->property("currentBlockIndex").toInt() == 0);

    host.commit(QStringLiteral("日本"));
    REQUIRE_FALSE(host.focusItem()->property("inputMethodComposing").toBool());
    CHECK(host.focusItem()->property("text").toString().contains(QStringLiteral("日本")));

    // Once the conversion is committed, Return splits the block as usual.
    host.key(Qt::Key_Return);
    CHECK(host.blockCount() == 3);
}

TEST_CASE("QML: BlockEditor keeps an empty block while Backspace edits the preedit",
          "[qml][blockeditor][ime][i18n]") {
    const QString blockType = GENERATE(QStringLiteral("paragraph"),
                                       QStringLiteral("heading"),
                                       QStringLiteral("quote"),
                                       QStringLiteral("todo"),
                                       QStringLiteral("bulleted"));
    const std::string typeName = blockType.toStdString();
    CAPTURE(typeName);

    Host host(blockType, QString());
    REQUIRE(host.blockCount() == 2);

    host.preedit(QStringLiteral("に"));
    REQUIRE(host.focusItem()->property("inputMethodComposing").toBool());

    host.key(Qt::Key_Backspace);
    CHECK(host.blockCount() == 2);
    CHECK(host.blockType(0).toStdString() == typeName);
}

TEST_CASE("QML: ImeGuard owns editing keys only while composing", "[qml][ime][i18n][logic]") {
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQml\n"
        "import \"qrc:/qt/qml/zinc/qml/components/blocks/ImeGuard.js\" as ImeGuard\n"
        "QtObject {\n"
        "  property bool returnComposing: ImeGuard.ownsKey(true, Qt.Key_Return)\n"
        "  property bool backspaceComposing: ImeGuard.ownsKey(true, Qt.Key_Backspace)\n"
        "  property bool downComposing: ImeGuard.ownsKey(true, Qt.Key_Down)\n"
        "  property bool returnIdle: ImeGuard.ownsKey(false, Qt.Key_Return)\n"
        "  property bool returnUnknown: ImeGuard.ownsKey(undefined, Qt.Key_Return)\n"
        "  property bool letterComposing: ImeGuard.ownsKey(true, Qt.Key_A)\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/ImeGuardHost.qml")));
    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    CHECK(root->property("returnComposing").toBool());
    CHECK(root->property("backspaceComposing").toBool());
    CHECK(root->property("downComposing").toBool());
    CHECK_FALSE(root->property("returnIdle").toBool());
    CHECK_FALSE(root->property("returnUnknown").toBool());
    CHECK_FALSE(root->property("letterComposing").toBool());
}
