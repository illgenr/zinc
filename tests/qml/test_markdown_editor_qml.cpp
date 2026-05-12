#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickTextDocument>
#include <QRegularExpression>
#include <QStringList>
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

} // namespace

TEST_CASE("QML: MarkdownEditor loads", "[qml]") {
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
        "    visible: false\n"
        "    MarkdownEditor { anchors.fill: parent }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/MarkdownEditorHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }

    REQUIRE(component.status() == QQmlComponent::Ready);
}

TEST_CASE("QML: MarkdownEditor treats HTML as plain text", "[qml]") {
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
        "    visible: false\n"
        "    MarkdownEditor { id: editor; objectName: \"markdownEditor\"; anchors.fill: parent }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/MarkdownEditorPlainTextHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* editor = root->findChild<QObject*>(QStringLiteral("markdownEditor"));
    REQUIRE(editor);

    auto* textArea = editor->findChild<QObject*>(QStringLiteral("markdownEditorTextArea"));
    REQUIRE(textArea);

    textArea->setProperty("text", QStringLiteral("<b>Hi</b>"));

    auto* quickDocObj = qvariant_cast<QObject*>(textArea->property("textDocument"));
    REQUIRE(quickDocObj);

    auto* quickDoc = qobject_cast<QQuickTextDocument*>(quickDocObj);
    REQUIRE(quickDoc);
    REQUIRE(quickDoc->textDocument());

    REQUIRE(quickDoc->textDocument()->toPlainText() == QStringLiteral("<b>Hi</b>"));
}

TEST_CASE("QML: MarkdownEditor expands @now after typed space", "[qml][markdowneditor][shortcuts]") {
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
        "    visible: false\n"
        "    MarkdownEditor { id: editor; objectName: \"markdownEditor\"; anchors.fill: parent }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/MarkdownEditorAtNowHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* editor = root->findChild<QObject*>(QStringLiteral("markdownEditor"));
    REQUIRE(editor);
    auto* textArea = editor->findChild<QObject*>(QStringLiteral("markdownEditorTextArea"));
    REQUIRE(textArea);

    textArea->setProperty("text", QStringLiteral("Meet @now "));
    textArea->setProperty("cursorPosition", 10);

    QVariant expanded;
    const bool invoked = QMetaObject::invokeMethod(
        editor,
        "expandAtNowShortcut",
        Q_RETURN_ARG(QVariant, expanded),
        Q_ARG(QVariant, 10));
    REQUIRE(invoked);
    REQUIRE(expanded.toBool());

    const auto text = textArea->property("text").toString();
    const QRegularExpression expected(QStringLiteral("^Meet \\d{4}-\\d{2}-\\d{2} \\d{2}:\\d{2} $"));
    REQUIRE(expected.match(text).hasMatch());
}

TEST_CASE("QML: MarkdownEditor maps todo raw cursor offsets to rendered block offsets", "[qml][markdowneditor][cursor][sync]") {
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
        "    visible: false\n"
        "    MarkdownEditor { id: editor; objectName: \"markdownEditor\"; anchors.fill: parent }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/MarkdownEditorCursorHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* editor = root->findChild<QObject*>(QStringLiteral("markdownEditor"));
    REQUIRE(editor);
    auto* textArea = editor->findChild<QObject*>(QStringLiteral("markdownEditorTextArea"));
    REQUIRE(textArea);

    textArea->setProperty("text", QStringLiteral("- [ ] Task"));

    QVariant parsed;
    REQUIRE(QMetaObject::invokeMethod(editor, "parseMarkdownForCursorSync", Q_RETURN_ARG(QVariant, parsed)));

    QVariant atRawStart;
    REQUIRE(QMetaObject::invokeMethod(editor,
                                      "markdownCursorPresenceAt",
                                      Q_RETURN_ARG(QVariant, atRawStart),
                                      Q_ARG(QVariant, 0)));
    const auto start = atRawStart.toMap();
    REQUIRE(start.value(QStringLiteral("blockIndex")).toInt() == 0);
    REQUIRE(start.value(QStringLiteral("cursorPos")).toInt() == 0);

    QVariant atContentStart;
    REQUIRE(QMetaObject::invokeMethod(editor,
                                      "markdownCursorPresenceAt",
                                      Q_RETURN_ARG(QVariant, atContentStart),
                                      Q_ARG(QVariant, 6)));
    const auto contentStart = atContentStart.toMap();
    REQUIRE(contentStart.value(QStringLiteral("blockIndex")).toInt() == 0);
    REQUIRE(contentStart.value(QStringLiteral("cursorPos")).toInt() == 0);

    QVariant atRawEnd;
    REQUIRE(QMetaObject::invokeMethod(editor,
                                      "markdownCursorPresenceAt",
                                      Q_RETURN_ARG(QVariant, atRawEnd),
                                      Q_ARG(QVariant, 10)));
    const auto end = atRawEnd.toMap();
    REQUIRE(end.value(QStringLiteral("blockIndex")).toInt() == 0);
    REQUIRE(end.value(QStringLiteral("cursorPos")).toInt() == 4);
}
