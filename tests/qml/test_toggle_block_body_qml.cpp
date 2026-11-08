#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>
#include <QSignalSpy>
#include <QStringList>
#include <QUrl>
#include <memory>

#include "ui/qml_types.hpp"

namespace {

void registerTypesOnce() {
    static bool registered = false;
    if (registered) return;
    zinc::ui::registerQmlTypes();
    registered = true;
}

QString formatErrors(const QList<QQmlError>& errors) {
    QStringList lines;
    for (const auto& error : errors) lines.append(error.toString());
    return lines.join('\n');
}

std::unique_ptr<QObject> create(QQmlEngine& engine, const QByteArray& qml, const char* name) {
    QQmlComponent component(&engine);
    component.setData(qml, QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/%1.qml").arg(QLatin1String(name))));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());
    REQUIRE(component.status() == QQmlComponent::Ready);
    return std::unique_ptr<QObject>(component.create());
}

std::unique_ptr<QObject> createToggle(QQmlEngine& engine, bool collapsed) {
    return create(engine, QByteArray(
        "import QtQuick\n"
        "import zinc\n"
        "import \"qrc:/qt/qml/zinc/qml/components/blocks\"\n"
        "ToggleBlock {\n"
        "    width: 400\n"
        "    content: \"Thinking\\nFirst thought.\\nSecond.\"\n"
        "    isCollapsed: ") + (collapsed ? "true" : "false") + "\n}\n",
        "ToggleBodyHost");
}

// An editor with a paragraph, a toggle with a body, and a reply paragraph; focus goes to `focusIndex`.
std::unique_ptr<QObject> createEditorWithToggle(QQmlEngine& engine, int focusIndex) {
    return create(engine, QByteArray(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 800\n"
        "    height: 600\n"
        "    visible: true\n"
        "    BlockEditor { id: editor; objectName: \"blockEditor\"; anchors.fill: parent }\n"
        "    Component.onCompleted: {\n"
        "        editor.blocksModel.clear()\n"
        "        editor.blocksModel.append({ blockId: \"a\", blockType: \"paragraph\", content: \"Before\", depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "        editor.blocksModel.append({ blockId: \"t\", blockType: \"toggle\", content: \"Thinking\\nreasoning\", depth: 0, checked: false, collapsed: true, language: \"\", headingLevel: 0 })\n"
        "        editor.blocksModel.append({ blockId: \"r\", blockType: \"paragraph\", content: \"Answer\", depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n"
        "        editor.focusBlockAt(") + QByteArray::number(focusIndex) + ", 0)\n"
        "    }\n"
        "}\n",
        "ToggleEditorHost");
}

// Repeater delegates have no QObject parent, so this walks the visual item tree.
QQuickItem* findItem(QQuickItem* item, const QString& name) {
    if (!item) return nullptr;
    if (item->objectName() == name) return item;
    for (auto* child : item->childItems()) {
        if (auto* found = findItem(child, name)) return found;
    }
    return nullptr;
}

QStringList blockIds(QObject* model) {
    QStringList ids;
    const int count = model->property("count").toInt();
    for (int i = 0; i < count; ++i) {
        QString id;
        QMetaObject::invokeMethod(model, "blockId", Q_RETURN_ARG(QString, id), Q_ARG(int, i));
        ids << id;
    }
    return ids;
}

} // namespace

TEST_CASE("QML: ToggleContent splits a toggle's summary from its body", "[qml][toggle]") {
    QQmlEngine engine;
    auto root = create(engine,
        "import QtQml\n"
        "import \"qrc:/qt/qml/zinc/qml/components/blocks/ToggleContent.js\" as Toggle\n"
        "QtObject {\n"
        "    property string summary: Toggle.summaryOf(\"S\\nline 1\\nline 2\")\n"
        "    property string body: Toggle.bodyOf(\"S\\nline 1\\nline 2\")\n"
        "    property string plainSummary: Toggle.summaryOf(\"Only\")\n"
        "    property string plainBody: Toggle.bodyOf(\"Only\")\n"
        "    property bool withBody: Toggle.hasBody(\"S\\nx\")\n"
        "    property bool blankBody: Toggle.hasBody(\"S\\n  \\n\")\n"
        "    property string composed: Toggle.compose(\"a\\nb\", \"body\")\n"
        "    property string composedEmpty: Toggle.compose(\"a\", \"\")\n"
        "}\n",
        "ToggleContentHost");
    REQUIRE(root);
    CHECK(root->property("summary").toString() == QStringLiteral("S"));
    CHECK(root->property("body").toString() == QStringLiteral("line 1\nline 2"));
    CHECK(root->property("plainSummary").toString() == QStringLiteral("Only"));
    CHECK(root->property("plainBody").toString().isEmpty());
    CHECK(root->property("withBody").toBool());
    CHECK_FALSE(root->property("blankBody").toBool());
    CHECK(root->property("composed").toString() == QStringLiteral("a b\nbody"));
    CHECK(root->property("composedEmpty").toString() == QStringLiteral("a"));
}

TEST_CASE("QML: ToggleBlock shows its body only when expanded", "[qml][toggle]") {
    registerTypesOnce();
    QQmlEngine engine;

    auto collapsed = createToggle(engine, true);
    REQUIRE(collapsed);
    auto* summary = qvariant_cast<QObject*>(collapsed->property("textControl"));
    REQUIRE(summary);
    CHECK(summary->property("text").toString() == QStringLiteral("Thinking"));
    auto* hiddenBody = collapsed->findChild<QObject*>(QStringLiteral("toggleBody"));
    REQUIRE(hiddenBody);
    CHECK_FALSE(hiddenBody->property("visible").toBool());

    auto expanded = createToggle(engine, false);
    REQUIRE(expanded);
    auto* body = expanded->findChild<QObject*>(QStringLiteral("toggleBody"));
    REQUIRE(body);
    CHECK(body->property("visible").toBool());
    CHECK(body->property("text").toString() == QStringLiteral("First thought.\nSecond."));
}

TEST_CASE("QML: editing a toggle's summary or body keeps the other part", "[qml][toggle]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto root = createToggle(engine, false);
    REQUIRE(root);
    QSignalSpy edits(root.get(), SIGNAL(contentEdited(QString)));

    auto* summary = qvariant_cast<QObject*>(root->property("textControl"));
    REQUIRE(summary);
    summary->setProperty("text", QStringLiteral("Reasoning"));
    REQUIRE(edits.size() == 1);
    CHECK(edits.takeFirst().at(0).toString() == QStringLiteral("Reasoning\nFirst thought.\nSecond."));

    auto* body = root->findChild<QObject*>(QStringLiteral("toggleBody"));
    REQUIRE(body);
    body->setProperty("text", QStringLiteral("Rewritten"));
    REQUIRE(edits.size() == 1);
    CHECK(edits.takeFirst().at(0).toString() == QStringLiteral("Reasoning\nRewritten"));
}

TEST_CASE("QML: Backspace at the start of the block below a toggle with a body deletes the toggle",
          "[qml][toggle][backspace]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto root = createEditorWithToggle(engine, 2);
    REQUIRE(root);
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    REQUIRE(window);
    QTest::qWait(150);
    auto* editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
    auto* model = root->findChild<QObject*>(QStringLiteral("blockModel"));
    REQUIRE(editor);
    REQUIRE(model);

    QTest::keyClick(window, Qt::Key_Backspace);
    QTest::qWait(150);
    CHECK(blockIds(model) == QStringList({QStringLiteral("a"), QStringLiteral("r")}));
    CHECK(editor->property("currentBlockIndex").toInt() == 1);
}

TEST_CASE("QML: Backspace at the start of a toggle with a body deletes it", "[qml][toggle][backspace]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto root = createEditorWithToggle(engine, 1);
    REQUIRE(root);
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    REQUIRE(window);
    QTest::qWait(150);
    auto* editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
    auto* model = root->findChild<QObject*>(QStringLiteral("blockModel"));
    REQUIRE(editor);
    REQUIRE(model);

    QTest::keyClick(window, Qt::Key_Backspace);
    QTest::qWait(150);
    CHECK(blockIds(model) == QStringList({QStringLiteral("a"), QStringLiteral("r")}));
    CHECK(editor->property("currentBlockIndex").toInt() == 0);
}

TEST_CASE("QML: the toggle delete button removes a toggle with a body", "[qml][toggle]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto root = createEditorWithToggle(engine, 1);
    REQUIRE(root);
    QTest::qWait(150);
    auto* model = root->findChild<QObject*>(QStringLiteral("blockModel"));
    REQUIRE(model);
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    REQUIRE(window);
    auto* button = findItem(window->contentItem(), QStringLiteral("toggleDeleteButton"));
    REQUIRE(button);
    CHECK(button->property("visible").toBool());
    CHECK(button->property("enabled").toBool());

    QMetaObject::invokeMethod(button, "clicked");
    QTest::qWait(150);
    CHECK(blockIds(model) == QStringList({QStringLiteral("a"), QStringLiteral("r")}));
}

TEST_CASE("QML: a toggle without a body has no delete button", "[qml][toggle]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto root = create(engine,
        "import QtQuick\n"
        "import zinc\n"
        "import \"qrc:/qt/qml/zinc/qml/components/blocks\"\n"
        "ToggleBlock { width: 400; content: \"Only a summary\" }\n",
        "ToggleNoBodyHost");
    REQUIRE(root);
    auto* button = root->findChild<QObject*>(QStringLiteral("toggleDeleteButton"));
    REQUIRE(button);
    CHECK_FALSE(button->property("visible").toBool());
}
