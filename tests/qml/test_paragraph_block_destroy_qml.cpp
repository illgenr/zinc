#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickWindow>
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
