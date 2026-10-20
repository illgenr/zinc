#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTest>
#include <QUrl>
#include <memory>

#include "ui/qml_types.hpp"

namespace {

QString formatErrors(const QList<QQmlError>& errors) {
    QStringList lines;
    for (const auto& error : errors) lines.append(error.toString());
    return lines.join('\n');
}

std::unique_ptr<QObject> createHost(QQmlEngine& engine, const QByteArray& qml, const char* name) {
    QQmlComponent component(&engine);
    component.setData(qml, QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/%1.qml").arg(QLatin1String(name))));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    return host;
}

QVariant call(QObject* object, const char* method, const QVariant& a, const QVariant& b = {}, const QVariant& c = {}) {
    QVariant result;
    const bool invoked = c.isValid()
        ? QMetaObject::invokeMethod(object, method, Q_RETURN_ARG(QVariant, result), Q_ARG(QVariant, a), Q_ARG(QVariant, b), Q_ARG(QVariant, c))
        : b.isValid()
            ? QMetaObject::invokeMethod(object, method, Q_RETURN_ARG(QVariant, result), Q_ARG(QVariant, a), Q_ARG(QVariant, b))
            : QMetaObject::invokeMethod(object, method, Q_RETURN_ARG(QVariant, result), Q_ARG(QVariant, a));
    REQUIRE(invoked);
    return result;
}

QString readAll(const QString& path) {
    QFile file(path);
    REQUIRE(file.open(QIODevice::ReadOnly));
    return QString::fromUtf8(file.readAll());
}

} // namespace

TEST_CASE("InputTriggers: full-width forms map to ASCII without moving positions", "[qml][i18n][ime][triggers]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    auto host = createHost(engine, R"(
        import QtQuick
        import "qrc:/qt/qml/zinc/qml/components/blocks/InputTriggers.js" as InputTriggers
        QtObject {
            function normalize(text) { return InputTriggers.normalize(text) }
            function token(text, position) { return InputTriggers.slashTokenAt(text, position) }
        }
    )", "InputTriggersHost");

    struct Row { QString input; QString expected; };
    const Row rows[] = {
        {QStringLiteral("／"), QStringLiteral("/")},
        {QStringLiteral("＃＠［］－ｘＸ"), QStringLiteral("#@[]-xX")},
        {QStringLiteral("ａ　ｚ"), QStringLiteral("a z")},
        // Japanese text, kana punctuation and the list-like ー and ・ are left alone.
        {QStringLiteral("今日は・メモー。、"), QStringLiteral("今日は・メモー。、")},
        {QStringLiteral("😀／"), QStringLiteral("😀/")},
    };
    for (const auto& row : rows) {
        CAPTURE(row.input.toStdString());
        const auto normalized = call(host.get(), "normalize", row.input).toString();
        CHECK(normalized == row.expected);
        CHECK(normalized.size() == row.input.size());
    }

    struct TokenRow { QString text; int position; int start; QString filter; };
    const TokenRow tokens[] = {
        {QStringLiteral("/todo"), 5, 0, QStringLiteral("todo")},
        {QStringLiteral("／みだし"), 4, 0, QStringLiteral("みだし")},
        {QStringLiteral("メモ　／ｈ"), 5, 3, QStringLiteral("ｈ")},
        {QStringLiteral("a /"), 3, 2, QString()},
        {QStringLiteral("line\n/x"), 7, 5, QStringLiteral("x")},
    };
    for (const auto& row : tokens) {
        CAPTURE(row.text.toStdString(), row.position);
        const auto token = call(host.get(), "token", row.text, row.position).toMap();
        REQUIRE_FALSE(token.isEmpty());
        CHECK(token.value(QStringLiteral("start")).toInt() == row.start);
        CHECK(token.value(QStringLiteral("end")).toInt() == row.position);
        CHECK(token.value(QStringLiteral("filter")).toString() == row.filter);
    }
    // A slash inside a word, the middle dot and an empty prefix are not commands.
    for (const auto& text : {QStringLiteral("and/or"), QStringLiteral("・メモ"), QStringLiteral("メモ")}) {
        CAPTURE(text.toStdString());
        CHECK(call(host.get(), "token", text, int(text.size())).isNull());
    }
}

TEST_CASE("QML: BlockEditor accepts full-width triggers from a Japanese IME", "[qml][blockeditor][i18n][ime][triggers]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    auto host = createHost(engine, R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            width: 900; height: 700; visible: true
            BlockEditor { id: editor; objectName: "blockEditor"; anchors.fill: parent }
            Component.onCompleted: {
                editor.blocksModel.clear()
                editor.blocksModel.append({ blockId: "a", blockType: "paragraph", content: "", depth: 0,
                    checked: false, collapsed: false, language: "", headingLevel: 0 })
                editor.blocksModel.append({ blockId: "b", blockType: "paragraph", content: "会議\u3000＠ｎｏｗ\u3000",
                    depth: 0, checked: false, collapsed: false, language: "", headingLevel: 0 })
            }
        }
    )", "BlockEditorFullWidthTriggerHost");
    auto* editor = host->findChild<QObject*>(QStringLiteral("blockEditor"));
    REQUIRE(editor);
    auto* blockModel = host->findChild<QObject*>(QStringLiteral("blockModel"));
    REQUIRE(blockModel);

    const auto token = call(editor, "slashTokenAt", QStringLiteral("メモ　／みだし"), 7).toMap();
    CHECK(token.value(QStringLiteral("start")).toInt() == 3);
    CHECK(token.value(QStringLiteral("filter")).toString() == QStringLiteral("みだし"));

    // Full-width brackets and an ideographic space make a to-do; the content keeps its own characters.
    const auto marker = call(editor, "leadingTodoMarker", QStringLiteral("［ｘ］　牛乳／卵"), 8).toMap();
    REQUIRE_FALSE(marker.isEmpty());
    CHECK(marker.value(QStringLiteral("checked")).toBool());
    CHECK(marker.value(QStringLiteral("content")).toString() == QStringLiteral("牛乳／卵"));
    CHECK(marker.value(QStringLiteral("cursorAfter")).toInt() == 4);
    CHECK(call(editor, "leadingTodoMarker", QStringLiteral("－　［　］　"), 6).toMap().value(QStringLiteral("content")) == QString());

    const auto text = QStringLiteral("会議　＠ｎｏｗ　");
    QTest::qWait(150);
    REQUIRE(call(editor, "expandAtNowShortcut", 1, text, int(text.size())).toBool());
    QTest::qWait(80);
    QVariantMap row;
    REQUIRE(QMetaObject::invokeMethod(blockModel, "get", Q_RETURN_ARG(QVariantMap, row), Q_ARG(int, 1)));
    const QRegularExpression expected(QStringLiteral("^会議　\\d{4}-\\d{2}-\\d{2} \\d{2}:\\d{2}　$"));
    const auto content = row.value(QStringLiteral("content")).toString();
    CAPTURE(content.toStdString());
    CHECK(expected.match(content).hasMatch());
}

TEST_CASE("QML: every slash trigger uses the shared full-width helper", "[qml][i18n][triggers]") {
    for (const auto* path : {":/qt/qml/zinc/qml/components/blocks/ColumnsBlock.qml",
                             ":/qt/qml/zinc/qml/components/blocks/KanbanBlock.qml",
                             ":/qt/qml/zinc/qml/components/BlockEditor.qml"}) {
        CAPTURE(path);
        CHECK(readAll(QString::fromLatin1(path)).contains(QStringLiteral("return InputTriggers.slashTokenAt(")));
    }
    const auto markdown = readAll(QStringLiteral(":/qt/qml/zinc/qml/components/MarkdownEditor.qml"));
    CHECK(markdown.contains(QStringLiteral("const line = InputTriggers.normalize(rawLine)")));
    CHECK(markdown.contains(QStringLiteral("if (InputTriggers.normalize(content).startsWith(\"/\")) content = \"\"")));
    CHECK(markdown.contains(QStringLiteral("const s = InputTriggers.normalize(text || \"\")")));
}
