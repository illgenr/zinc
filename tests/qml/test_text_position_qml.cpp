#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QStringList>
#include <QUrl>
#include <QVariant>
#include <memory>

namespace {

QStringList g_capturedLogLines;

void captureLogLine(QtMsgType, const QMessageLogContext&, const QString& message) {
    g_capturedLogLines.append(message);
}

QString formatErrors(const QList<QQmlError>& errors) {
    QStringList lines;
    lines.reserve(errors.size());
    for (const auto& error : errors) {
        lines.append(error.toString());
    }
    return lines.join('\n');
}

// A rich-text TextEdit like the rendered block controls: its `text` is HTML, far longer
// than the document positionToRectangle() indexes into.
std::unique_ptr<QObject> createHost(QQmlEngine& engine) {
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import \"qrc:/qt/qml/zinc/qml/components/TextPosition.js\" as TextPosition\n"
        "TextEdit {\n"
        "    width: 400\n"
        "    textFormat: TextEdit.RichText\n"
        "    readOnly: true\n"
        "    text: \"<b>hello</b> world\"\n"
        "    function clamp(pos) { return TextPosition.clamp(this, pos) }\n"
        "    function rectAt(pos) { return TextPosition.rectangleAt(this, pos) }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/TextPositionHost.qml")));
    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);
    auto root = std::unique_ptr<QObject>(component.create());
    REQUIRE(root);
    return root;
}

int clampAt(QObject* host, int pos) {
    QVariant result;
    REQUIRE(QMetaObject::invokeMethod(host, "clamp", Q_RETURN_ARG(QVariant, result), Q_ARG(QVariant, pos)));
    return result.toInt();
}

} // namespace

TEST_CASE("QML: TextPosition clamps to the document length, not the rich-text source", "[qml][cursor][sync]") {
    QQmlEngine engine;
    auto host = createHost(engine);

    REQUIRE(clampAt(host.get(), -1) == 0);
    REQUIRE(clampAt(host.get(), 5) == 5);
    REQUIRE(clampAt(host.get(), 119) == QStringLiteral("hello world").size());
}

TEST_CASE("QML: TextPosition rectangleAt does not warn for stale remote cursor positions", "[qml][cursor][sync]") {
    QQmlEngine engine;
    auto host = createHost(engine);

    g_capturedLogLines.clear();
    const auto previous = qInstallMessageHandler(captureLogLine);
    QVariant ignored;
    for (const int pos : {-1, 119}) {
        QMetaObject::invokeMethod(host.get(), "rectAt", Q_RETURN_ARG(QVariant, ignored), Q_ARG(QVariant, pos));
    }
    qInstallMessageHandler(previous);

    INFO(g_capturedLogLines.join(QLatin1Char('\n')).toStdString());
    REQUIRE(g_capturedLogLines.isEmpty());
}

TEST_CASE("QML: remote cursor overlays position through TextPosition", "[qml][cursor][sync]") {
    // Source checks, matching test_multi_remote_cursor_qml: the overlays must not call
    // positionToRectangle with an unclamped remote position.
    for (const auto& path : {QStringLiteral(":/qt/qml/zinc/qml/components/Block.qml"),
                             QStringLiteral(":/qt/qml/zinc/qml/components/BlockEditor.qml"),
                             QStringLiteral(":/qt/qml/zinc/qml/components/MarkdownEditor.qml")}) {
        QFile file(path);
        REQUIRE(file.open(QIODevice::ReadOnly | QIODevice::Text));
        const auto source = QString::fromUtf8(file.readAll());
        INFO(path.toStdString());
        REQUIRE_FALSE(source.contains(QStringLiteral("positionToRectangle(remotePos)")));
        REQUIRE_FALSE(source.contains(QStringLiteral("cursorControl.positionToRectangle(pos)")));
    }
}
