#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QFont>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QQmlExpression>
#include <QQuickTextDocument>
#include <QQuickWindow>
#include <QQuickItem>
#include <QTest>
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

TEST_CASE("QML: Markdown context menu key navigates enabled commands", "[qml][editor][keyboard-regression]") {
    registerTypesOnce();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            width: 800; height: 600; visible: true
            MarkdownEditor { anchors.fill: parent }
        }
    )", QUrl("qrc:/qt/qml/zinc/tests/MarkdownMenuKeyboardHost.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    auto* window = qobject_cast<QQuickWindow*>(host.get());
    auto* text = host->findChild<QQuickItem*>("markdownEditorTextArea");
    REQUIRE(window);
    REQUIRE(text);
    window->requestActivate();
    QTest::qWait(100);
    text->setProperty("text", "hello");
    text->forceActiveFocus();
    SECTION("selected text") { REQUIRE(QMetaObject::invokeMethod(text, "selectAll")); }
    SECTION("unselected text") {}
    const bool selected = text->property("selectedText").toString() != "";
    QTest::keyClick(window, Qt::Key_Menu);
    QTest::qWait(100);
    QStringList visited;
    for (int i = 0; i < 5; ++i) {
        QTest::keyClick(window, Qt::Key_Down);
        auto* focus = window->activeFocusItem();
        REQUIRE(focus);
        visited.append(focus->property("text").toString());
    }
    if (selected) {
        REQUIRE(visited.contains("Cut"));
        REQUIRE(visited.contains("Copy"));
    }
    REQUIRE(visited.contains("Paste"));
    REQUIRE(visited.contains("Select all"));
    QTest::keyClick(window, Qt::Key_Escape);
}

TEST_CASE("QML: Markdown context menu keeps selection and mutes disabled clipboard actions", "[qml][editor][menu-selection]") {
    const auto selected = GENERATE(false, true);
    const auto mouse = GENERATE(false, true);
    const auto themeMode = GENERATE(0, 1);
    registerTypesOnce();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            width: 800; height: 600; visible: true
            MarkdownEditor { anchors.fill: parent }
        }
    )", QUrl("qrc:/qt/qml/zinc/tests/MarkdownMenuSelectionHost.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    QQmlExpression theme(qmlContext(host.get()), host.get(), QString("ThemeManager.setMode(%1)").arg(themeMode));
    theme.evaluate();
    REQUIRE_FALSE(theme.hasError());
    auto* window = qobject_cast<QQuickWindow*>(host.get());
    auto* text = host->findChild<QQuickItem*>("markdownEditorTextArea");
    REQUIRE(window);
    REQUIRE(text);
    window->requestActivate();
    QTest::qWait(100);
    text->setProperty("text", "selected text");
    text->forceActiveFocus();
    if (selected) REQUIRE(QMetaObject::invokeMethod(text, "selectAll"));
    if (mouse) {
        const auto point = text->mapToScene(QPointF(20, 20)).toPoint();
        QTest::mouseClick(window, Qt::RightButton, Qt::NoModifier, point);
    } else {
        QTest::keyClick(window, Qt::Key_Menu);
    }
    QTest::qWait(100);
    auto* spelling = host->findChild<QObject*>("markdownSpellingMenu");
    REQUIRE(spelling);
    auto* menu = spelling->parent();
    REQUIRE(menu);
    REQUIRE(menu->property("visible").toBool());
    QQmlExpression expected(qmlContext(host.get()), host.get(), selected ? "ThemeManager.text" : "ThemeManager.textMuted");
    const auto expectedColor = expected.evaluate().value<QColor>();
    for (const int index : {1, 2}) {
        QQuickItem* action = nullptr;
        REQUIRE(QMetaObject::invokeMethod(menu, "itemAt", Q_RETURN_ARG(QQuickItem*, action), Q_ARG(int, index)));
        REQUIRE(action);
        REQUIRE(action->isEnabled() == selected);
        auto* label = action->property("contentItem").value<QObject*>();
        REQUIRE(label);
        INFO("Theme " << themeMode << ", selected " << selected << ", mouse " << mouse
             << ", actual " << label->property("color").value<QColor>().name().toStdString()
             << ", expected " << expectedColor.name().toStdString());
        REQUIRE(label->property("color").value<QColor>() == expectedColor);
    }
    if (selected) {
        REQUIRE_FALSE(text->hasActiveFocus());
        REQUIRE(text->isVisible());
        REQUIRE(text->property("persistentSelection").toBool());
        REQUIRE(text->property("selectedText").toString() == "selected text");
    }
    QTest::keyClick(window, Qt::Key_Escape);
}

TEST_CASE("QML: MarkdownEditor slash conversion strips the old block markers", "[qml][markdowneditor][slash]") {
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
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/MarkdownEditorStripMarkersHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    auto* editor = root->findChild<QObject*>(QStringLiteral("markdownEditor"));
    REQUIRE(editor);

    const auto strip = [editor](const QString& raw) {
        QVariant result;
        REQUIRE(QMetaObject::invokeMethod(editor, "stripBlockMarkers", Q_RETURN_ARG(QVariant, result), Q_ARG(QVariant, raw)));
        return result.toString();
    };

    CHECK(strip(QStringLiteral("# Title")) == QStringLiteral("Title"));
    CHECK(strip(QStringLiteral("## Title")) == QStringLiteral("Title"));
    CHECK(strip(QStringLiteral("###\tTitle")) == QStringLiteral("Title"));
    CHECK(strip(QStringLiteral("#hashtag")) == QStringLiteral("#hashtag"));
    CHECK(strip(QStringLiteral("- [ ] Task")) == QStringLiteral("Task"));
    CHECK(strip(QStringLiteral("- [x] Done")) == QStringLiteral("Done"));
    CHECK(strip(QStringLiteral("- Item")) == QStringLiteral("Item"));
    CHECK(strip(QStringLiteral("> one\n> two")) == QStringLiteral("one\ntwo"));
    CHECK(strip(QStringLiteral("/heading")) == QString());
    CHECK(strip(QStringLiteral("／みだし")) == QString());
    CHECK(strip(QStringLiteral("Plain text")) == QStringLiteral("Plain text"));
}

TEST_CASE("QML: MarkdownEditor uses an installed font family, not the preference list", "[qml][markdowneditor][fonts]") {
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
        "    readonly property var preferred: ThemeManager.fontFamilies\n"
        "    readonly property var preferredMono: ThemeManager.monoFontFamilies\n"
        "    readonly property string resolved: FontUtils.resolveFamily(ThemeManager.fontFamilies)\n"
        "    readonly property string resolvedMono: FontUtils.resolveFamily(ThemeManager.monoFontFamilies, true)\n"
        "    readonly property string themeFamily: ThemeManager.fontFamily\n"
        "    MarkdownEditor { id: editor; objectName: \"markdownEditor\"; anchors.fill: parent }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/MarkdownEditorFontHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    auto* textArea = root->findChild<QObject*>(QStringLiteral("markdownEditorTextArea"));
    REQUIRE(textArea);

    CHECK(root->property("preferred").toStringList().value(0) == QStringLiteral("Inter"));
    CHECK(root->property("preferredMono").toStringList().value(0) == QStringLiteral("JetBrains Mono"));
    CHECK(root->property("themeFamily").toString() == root->property("resolved").toString());
    CHECK_FALSE(root->property("themeFamily").toString().contains(QLatin1Char(',')));
    // The Markdown source is edited in the monospace font.
    const auto family = textArea->property("font").value<QFont>().family();
    CHECK(family == root->property("resolvedMono").toString());
    CHECK_FALSE(family.contains(QLatin1Char(',')));
}

TEST_CASE("QML: MarkdownEditor calendar slash command writes the calendar tables", "[qml][markdowneditor][slashmenu][calendar]") {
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
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/MarkdownEditorCalendarHost.qml")));
    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    auto* editor = root->findChild<QObject*>(QStringLiteral("markdownEditor"));
    auto* textArea = editor ? editor->findChild<QObject*>(QStringLiteral("markdownEditorTextArea")) : nullptr;
    auto* slashMenu = editor ? editor->findChild<QObject*>(QStringLiteral("markdownSlashMenu")) : nullptr;
    REQUIRE(textArea);
    REQUIRE(slashMenu);

    textArea->setProperty("text", QStringLiteral("Before\n\n/cal\n"));
    textArea->setProperty("cursorPosition", 9);
    REQUIRE(QMetaObject::invokeMethod(editor, "parseMarkdownForCursorSync"));
    QVariant blockIndex;
    REQUIRE(QMetaObject::invokeMethod(editor, "currentBlockIndex", Q_RETURN_ARG(QVariant, blockIndex)));
    REQUIRE(blockIndex.toInt() == 1);

    const QVariantMap command{{QStringLiteral("type"), QStringLiteral("calendar")}, {QStringLiteral("view"), QStringLiteral("week")}};
    REQUIRE(QMetaObject::invokeMethod(slashMenu, "commandSelected", Q_ARG(QVariant, command)));

    const auto text = textArea->property("text").toString();
    INFO(text.toStdString());
    REQUIRE(text.startsWith(QStringLiteral("Before\n\n<!-- zinc-calendar v1 {\"source\":\"journal\",\"start\":\"")));
    REQUIRE(text.contains(QStringLiteral("\"view\":\"week\"} -->\n**")));
    REQUIRE(text.contains(QStringLiteral("\n| Sun | Mon | Tue | Wed | Thu | Fri | Sat |\n| :-: |")));
    REQUIRE_FALSE(text.contains(QStringLiteral("/cal")));
    REQUIRE(text.endsWith(QStringLiteral(" |\n")));
}
