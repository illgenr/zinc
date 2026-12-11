#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickWindow>
#include <QQuickItem>
#include <QStringList>
#include <QTest>
#include <QUrl>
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

} // namespace

TEST_CASE("QML: page link newline is plain and rename refreshes without editing the note", "[qml][paragraph][links]") {
    registerTypesOnce();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            width: 800; height: 600; visible: true
            property string targetId: ""
            property int edits: 0
            property string renamedTitle: ""
            function renameTarget() {
                DataStore.renamePage(targetId, "Renamed child")
                renamedTitle = DataStore.getPage(targetId).title
            }
            ParagraphBlock {
                id: paragraph
                objectName: "paragraph"
                width: 600
                onContentEdited: function(markup) { content = markup; edits++ }
            }
            Component.onCompleted: {
                DataStore.initialize()
                targetId = DataStore.createPage("Child", "", "", 0, 0)
                paragraph.content = "<a href='zinc://page/" + targetId + "'>Child</a>"
            }
        }
    )", QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/ParagraphLinkNewline.qml")));
    INFO(formatErrors(component.errors()).toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    auto* window = requireWindow(root.get());
    REQUIRE_FALSE(root->property("targetId").toString().isEmpty());
    auto* paragraph = root->findChild<QObject*>(QStringLiteral("paragraph"));
    REQUIRE(paragraph);
    auto* text = paragraph->findChild<QQuickItem*>(QStringLiteral("editableBlockText"));
    REQUIRE(text);
    QTest::qWait(50);
    text->forceActiveFocus();
    text->setProperty("cursorPosition", 5);
    QTest::keyClick(window, Qt::Key_Return, Qt::ShiftModifier);
    for (const auto ch : QByteArray("Plain")) QTest::keyClick(window, ch);
    const auto stored = paragraph->property("content").toString();
    REQUIRE(stored.endsWith(QStringLiteral("</a>\nPlain")));
    text->setProperty("cursorPosition", text->property("text").toString().size());
    const auto edits = root->property("edits").toInt();
    REQUIRE(QMetaObject::invokeMethod(root.get(), "renameTarget"));
    REQUIRE(root->property("renamedTitle").toString() == QStringLiteral("Renamed child"));
    QTest::qWait(20);
    INFO(text->property("text").toString().toStdString());
    REQUIRE(text->property("text").toString() == QStringLiteral("Renamed child\nPlain"));
    REQUIRE(text->property("cursorPosition").toInt() == QStringLiteral("Renamed child\nPlain").size());
    REQUIRE(paragraph->property("content").toString() == stored);
    REQUIRE(root->property("edits").toInt() == edits);
}

TEST_CASE("QML: Destroying a ParagraphBlock does not abort", "[qml][paragraph]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 800\n"
        "    height: 600\n"
        "    visible: true\n"
        "    Loader {\n"
        "        id: loader\n"
        "        objectName: \"loader\"\n"
        "        active: true\n"
        "        anchors.fill: parent\n"
        "        sourceComponent: ParagraphBlock {\n"
        "            objectName: \"paragraph\"\n"
        "            content: \"\"\n"
        "            editor: null\n"
        "            blockIndex: 0\n"
        "        }\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/ParagraphBlockDestroyHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(150);

    SUCCEED();
}

TEST_CASE("QML: ParagraphBlock renders numbered markers as markdown lists", "[qml][paragraph][render]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 800\n"
        "    height: 600\n"
        "    visible: true\n"
        "    ParagraphBlock {\n"
        "        id: paragraph\n"
        "        objectName: \"paragraph\"\n"
        "        content: \"2. item\"\n"
        "        editor: null\n"
        "        blockIndex: 0\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/ParagraphBlockNumberedRenderHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* paragraph = root->findChild<QObject*>(QStringLiteral("paragraph"));
    REQUIRE(paragraph);

    QVariant renderedMarkdown;
    const bool invoked = QMetaObject::invokeMethod(
        paragraph,
        "markdownForRender",
        Q_RETURN_ARG(QVariant, renderedMarkdown));
    REQUIRE(invoked);
    REQUIRE(renderedMarkdown.toString() == QStringLiteral("2. item"));
}

TEST_CASE("QML: ParagraphBlock indents list lines with leading spaces", "[qml][paragraph][lists]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 800\n"
        "    height: 600\n"
        "    visible: true\n"
        "    ParagraphBlock {\n"
        "        id: paragraph\n"
        "        objectName: \"paragraph\"\n"
        "        content: \"- item\"\n"
        "        editor: null\n"
        "        blockIndex: 0\n"
        "        onContentEdited: function(newContent) { content = newContent }\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/ParagraphBlockListIndentHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* paragraph = root->findChild<QObject*>(QStringLiteral("paragraph"));
    REQUIRE(paragraph);
    QTest::qWait(80);

    QVariant indented;
    bool invoked = QMetaObject::invokeMethod(
        paragraph,
        "indentCurrentListLine",
        Q_RETURN_ARG(QVariant, indented));
    REQUIRE(invoked);
    REQUIRE(indented.toBool());
    QTest::qWait(80);
    REQUIRE(paragraph->property("content").toString() == QStringLiteral("  - item"));

    QVariant outdented;
    invoked = QMetaObject::invokeMethod(
        paragraph,
        "outdentCurrentListLine",
        Q_RETURN_ARG(QVariant, outdented));
    REQUIRE(invoked);
    REQUIRE(outdented.toBool());
    QTest::qWait(80);
    REQUIRE(paragraph->property("content").toString() == QStringLiteral("- item"));
}

TEST_CASE("QML: ParagraphBlock list render keeps stable markers and font", "[qml][paragraph][lists]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 800\n"
        "    height: 600\n"
        "    visible: true\n"
        "    ParagraphBlock {\n"
        "        id: paragraph\n"
        "        objectName: \"paragraph\"\n"
        "        content: \"- top\\n  - child\\n    - grandchild\\n      - great grandchild\"\n"
        "        editor: null\n"
        "        blockIndex: 0\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/ParagraphBlockListRenderHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* paragraph = root->findChild<QObject*>(QStringLiteral("paragraph"));
    REQUIRE(paragraph);

    QVariant renderedHtml;
    const bool invoked = QMetaObject::invokeMethod(
        paragraph,
        "htmlForRender",
        Q_RETURN_ARG(QVariant, renderedHtml));
    REQUIRE(invoked);

    const auto html = renderedHtml.toString();
    REQUIRE(!html.contains(QStringLiteral("<ul")));
    REQUIRE(!html.contains(QStringLiteral("<li")));
    REQUIRE(!html.contains(QStringLiteral(">-<")));
    REQUIRE(html.contains(QStringLiteral("margin-left:0px")));
    REQUIRE(html.contains(QStringLiteral("margin-left:22px")));
    REQUIRE(html.contains(QStringLiteral("margin-left:44px")));
    REQUIRE(html.contains(QStringLiteral("margin-left:66px")));
    REQUIRE(html.contains(QStringLiteral("•&nbsp;")));
    REQUIRE(html.count(QStringLiteral("•")) == 4);
    REQUIRE(html.count(QStringLiteral("font-family:")) == 4);
}

TEST_CASE("QML: ParagraphBlock list render formats inline markdown when unfocused", "[qml][paragraph][lists]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 800\n"
        "    height: 600\n"
        "    visible: true\n"
        "    ParagraphBlock {\n"
        "        id: paragraph\n"
        "        objectName: \"paragraph\"\n"
        "        content: \"- **Stdio JSON-RPC 2.0:** `stdin`/`stdout`\\n  - *italic* ~~strike~~ [link](https://example.com)\\n1. **10 tools** <u>underline</u> <script>alert(1)</script>\"\n"
        "        editor: null\n"
        "        blockIndex: 0\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/ParagraphBlockListInlineRenderHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* paragraph = root->findChild<QObject*>(QStringLiteral("paragraph"));
    REQUIRE(paragraph);

    QVariant renderedHtml;
    const bool invoked = QMetaObject::invokeMethod(
        paragraph,
        "htmlForRender",
        Q_RETURN_ARG(QVariant, renderedHtml));
    REQUIRE(invoked);

    const auto html = renderedHtml.toString();
    REQUIRE(html.contains(QStringLiteral("<strong>Stdio JSON-RPC 2.0:</strong>")));
    REQUIRE(html.contains(QStringLiteral("<code>stdin</code>/<code>stdout</code>")));
    REQUIRE(html.contains(QStringLiteral("<em>italic</em>")));
    REQUIRE(html.contains(QStringLiteral("<del>strike</del>")));
    REQUIRE(html.contains(QStringLiteral("<a href=\"https://example.com\">link</a>")));
    REQUIRE(html.contains(QStringLiteral("<strong>10 tools</strong>")));
    REQUIRE(html.contains(QStringLiteral("<u>underline</u>")));
    REQUIRE(html.contains(QStringLiteral("•&nbsp;")));
    REQUIRE(html.contains(QStringLiteral("1.&nbsp;")));
    REQUIRE(html.contains(QStringLiteral("margin-left:0px")));
    REQUIRE(html.contains(QStringLiteral("margin-left:22px")));
    REQUIRE(!html.contains(QStringLiteral("**")));
    REQUIRE(!html.contains(QStringLiteral("`")));
    REQUIRE(!html.contains(QStringLiteral("<p>")));
    REQUIRE(!html.contains(QStringLiteral("<ul")));
    REQUIRE(!html.contains(QStringLiteral("<li")));
    REQUIRE(!html.contains(QStringLiteral("<script")));
    REQUIRE(!html.contains(QStringLiteral("alert(1)")));
}
