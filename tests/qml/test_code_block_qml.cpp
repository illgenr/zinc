#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QClipboard>
#include <QQuickWindow>
#include <QQuickItem>
#include <QTest>
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlExpression>
#include <QQmlContext>
#include <QQmlError>
#include <QSignalSpy>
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

std::unique_ptr<QObject> createCodeBlock(QQmlEngine& engine) {
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "import \"qrc:/qt/qml/zinc/qml/components/blocks\"\n"
        "CodeBlock {\n"
        "    objectName: \"codeBlockRoot\"\n"
        "    content: \"line1\\nline2\"\n"
        "    codeLanguage: \"\"\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/CodeBlockHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);
    return std::unique_ptr<QObject>(component.create());
}

} // namespace

TEST_CASE("QML: CodeBlock copy button copies full code content", "[qml][codeblock]") {
    registerTypesOnce();

    QQmlEngine engine;
    auto root = createCodeBlock(engine);
    REQUIRE(root);

    auto* copyButton = root->findChild<QObject*>(QStringLiteral("codeBlockCopyButton"));
    REQUIRE(copyButton);

    const bool clicked = QMetaObject::invokeMethod(copyButton, "click");
    REQUIRE(clicked);
    REQUIRE(QGuiApplication::clipboard()->text() == QStringLiteral("line1\nline2"));
}

TEST_CASE("QML: CodeBlock emits languageEdited when language field changes", "[qml][codeblock]") {
    registerTypesOnce();

    QQmlEngine engine;
    auto root = createCodeBlock(engine);
    REQUIRE(root);

    QSignalSpy spy(root.get(), SIGNAL(languageEdited(QString)));
    REQUIRE(spy.isValid());

    auto* languageField = root->findChild<QObject*>(QStringLiteral("codeBlockLanguageField"));
    REQUIRE(languageField);

    languageField->setProperty("text", QStringLiteral("python"));

    REQUIRE(spy.count() == 1);
    const QList<QVariant> args = spy.takeFirst();
    REQUIRE(args.size() == 1);
    REQUIRE(args.at(0).toString() == QStringLiteral("python"));
}

TEST_CASE("QML: CodeBlock editor wraps text by default", "[qml][codeblock]") {
    registerTypesOnce();

    QQmlEngine engine;
    auto root = createCodeBlock(engine);
    REQUIRE(root);

    auto* textControl = root->property("textControl").value<QObject*>();
    REQUIRE(textControl);

    const int wrapMode = textControl->property("wrapMode").toInt();
    REQUIRE(wrapMode != 0);
}

TEST_CASE("QML: code block keyboard navigation reaches language and adjacent blocks", "[qml][codeblock][navigation]") {
    const auto width = GENERATE(480, 900);
    registerTypesOnce();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(QString(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            width: %1; height: 640; visible: true
            property alias editor: editor
            function focusCode() { editor.focusBlockAt(1, 0) }
            BlockEditor { id: editor; anchors.fill: parent }
            Component.onCompleted: {
                editor.blocksModel.clear()
                editor.blocksModel.append({blockId: "a", blockType: "paragraph", content: "Before"})
                editor.blocksModel.append({blockId: "b", blockType: "code", content: "line1\nline2", language: "cpp"})
                editor.blocksModel.append({blockId: "c", blockType: "paragraph", content: "After"})
            }
        }
    )").arg(width).toUtf8(), QUrl("qrc:/qt/qml/zinc/tests/CodeNavigationHost.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    auto* window = qobject_cast<QQuickWindow*>(host.get());
    REQUIRE(window);
    window->requestActivate();
    QTest::qWait(150);
    REQUIRE(QMetaObject::invokeMethod(host.get(), "focusCode"));
    auto* code = window->activeFocusItem();
    REQUIRE(code);
    REQUIRE(code->property("text").toString() == "line1\nline2");
    SECTION("Ctrl Shift Home and End select through code blocks") {
        const auto key = GENERATE(Qt::Key_Home, Qt::Key_End);
        code->setProperty("cursorPosition", 3);
        QTest::keyClick(window, key, Qt::ControlModifier | Qt::ShiftModifier);
        QTest::qWait(120);
        auto* editor = host->property("editor").value<QObject*>();
        REQUIRE(editor->property("hasCrossBlockSelection").toBool());
        REQUIRE(editor->property("selectionAnchorPos").toInt() == 3);
        REQUIRE(code->property("selectedText").toString() == (key == Qt::Key_Home ? "lin" : "e1\nline2"));
        REQUIRE(window->activeFocusItem()->property("selectedText").toString() == (key == Qt::Key_Home ? "Before" : "After"));
    }
    SECTION("Shift arrows extend selection out of code and preserve selected text") {
        const auto key = GENERATE(Qt::Key_Up, Qt::Key_Down);
        REQUIRE(QMetaObject::invokeMethod(code, "selectAll"));
        QTest::keyClick(window, key, Qt::ShiftModifier);
        QTest::qWait(120);
        auto* editor = host->property("editor").value<QObject*>();
        REQUIRE(editor->property("hasCrossBlockSelection").toBool());
        REQUIRE(window->activeFocusItem()->property("selectedText").toString() == (key == Qt::Key_Up ? "Before" : "After"));
    }
    SECTION("code block range selection has a visible theme highlight") {
        auto* editor = host->property("editor").value<QObject*>();
        QQmlExpression select(QQmlEngine::contextForObject(editor), editor, "startBlockRangeSelection(1); endBlockRangeSelection()");
        select.evaluate();
        REQUIRE_FALSE(select.hasError());
        QQmlExpression control(QQmlEngine::contextForObject(editor), editor, "blockItemAt(1).blockControl");
        auto* block = control.evaluate().value<QObject*>();
        REQUIRE(block);
        const auto normal = block->property("color");
        REQUIRE(QMetaObject::invokeMethod(editor, "clearCrossBlockSelection"));
        REQUIRE(block->property("color") != normal);
    }
    SECTION("copy and paste a code block restores a formatted code block") {
        auto* editor = host->property("editor").value<QObject*>();
        QQmlExpression copy(QQmlEngine::contextForObject(editor), editor,
            "startBlockRangeSelection(1); endBlockRangeSelection()");
        copy.evaluate();
        REQUIRE_FALSE(copy.hasError());
        QTest::keyClick(window, Qt::Key_C, Qt::ControlModifier);
        REQUIRE(QGuiApplication::clipboard()->text().contains("```cpp"));
        QQmlExpression paste(QQmlEngine::contextForObject(editor), editor, "pasteFromClipboard(2)");
        REQUIRE(paste.evaluate().toBool());
        QQmlExpression snapshot(QQmlEngine::contextForObject(editor), editor,
            "JSON.stringify([blocksModel.get(3).blockType, blocksModel.get(3).content, blocksModel.get(3).language])");
        REQUIRE(snapshot.evaluate().toString() == "[\"code\",\"line1\\nline2\",\"cpp\"]");
    }
    SECTION("language and neighboring blocks remain reachable") {
        QTest::keyClick(window, Qt::Key_Up);
        auto* copyButton = window->activeFocusItem();
        REQUIRE(copyButton);
        REQUIRE(copyButton->objectName() == "codeBlockCopyButton");
        const auto activateKey = GENERATE(Qt::Key_Return, Qt::Key_Enter, Qt::Key_Space);
        QGuiApplication::clipboard()->clear();
        QTest::keyClick(window, activateKey);
        REQUIRE(QGuiApplication::clipboard()->text() == "line1\nline2");
        REQUIRE(window->activeFocusItem() == copyButton);
        QTest::keyClick(window, Qt::Key_Up);
        auto* language = window->activeFocusItem();
        REQUIRE(language);
        REQUIRE(language->objectName() == "codeBlockLanguageField");
        QTest::keyClick(window, Qt::Key_Up);
        REQUIRE(window->activeFocusItem()->property("text").toString() == "Before");
        REQUIRE(QMetaObject::invokeMethod(host.get(), "focusCode"));
        QTest::keyClick(window, Qt::Key_Up);
        REQUIRE(window->activeFocusItem() == copyButton);
        QTest::keyClick(window, Qt::Key_Up);
        REQUIRE(window->activeFocusItem() == language);
        QTest::keyClick(window, Qt::Key_Tab);
        REQUIRE(window->activeFocusItem() == code);
        QTest::keyClick(window, Qt::Key_Down);
        REQUIRE(window->activeFocusItem() == code);
        REQUIRE(code->property("cursorPosition").toInt() >= 6);
        code->setProperty("cursorPosition", 0);
        QTest::keyClick(window, Qt::Key_Tab);
        REQUIRE(code->property("text").toString().startsWith("\t"));
        code->setProperty("cursorPosition", code->property("text").toString().size());
        QTest::keyClick(window, Qt::Key_Down);
        REQUIRE(window->activeFocusItem()->property("text").toString() == "After");
        QTest::keyClick(window, Qt::Key_Up);
        REQUIRE(window->activeFocusItem() == code);
        code->setProperty("cursorPosition", 0);
        QTest::keyClick(window, Qt::Key_Up);
        REQUIRE(window->activeFocusItem() == copyButton);
        QTest::keyClick(window, Qt::Key_Up);
        REQUIRE(window->activeFocusItem() == language);
        QTest::keyClick(window, Qt::Key_Down);
        REQUIRE(window->activeFocusItem() == copyButton);
        QTest::keyClick(window, Qt::Key_Down);
        REQUIRE(window->activeFocusItem() == code);
    }
    SECTION("Shift+Tab unindents the current line without leaving code") {
        const auto indentation = GENERATE(QString("\t"), QString("    "), QString("  "), QString("        "), QString(""));
        code->setProperty("text", "first\n" + indentation + "second");
        code->setProperty("cursorPosition", 6 + indentation.size() + 2);
        QTest::keyClick(window, Qt::Key_Backtab, Qt::ShiftModifier);
        REQUIRE(window->activeFocusItem() == code);
        const auto remaining = indentation.startsWith('\t') ? QString() : indentation.mid(4);
        REQUIRE(code->property("text").toString() == "first\n" + remaining + "second");
        REQUIRE(code->property("cursorPosition").toInt() == 8 + remaining.size());
    }
    SECTION("Page Up and Down navigate the page from the code header controls") {
        auto* editor = host->property("editor").value<QObject*>();
        REQUIRE(editor);
        QQmlExpression pad(QQmlEngine::contextForObject(editor), editor,
            "for (let i = 0; i < 40; ++i) blocksModel.append({blockId: 'pad' + i, blockType: 'paragraph', content: 'Paragraph ' + i})");
        pad.evaluate();
        REQUIRE_FALSE(pad.hasError());
        QTest::qWait(100);
        QTest::keyClick(window, Qt::Key_Up);
        const auto fromLanguage = GENERATE(false, true);
        if (fromLanguage) QTest::keyClick(window, Qt::Key_Up);
        REQUIRE(window->activeFocusItem()->objectName() == (fromLanguage ? "codeBlockLanguageField" : "codeBlockCopyButton"));
        auto* language = window->activeFocusItem();
        auto* view = editor->findChild<QObject*>("blockEditorFlickable");
        REQUIRE(view);
        QTest::keyClick(window, Qt::Key_PageDown);
        QTest::qWait(100);
        REQUIRE(view->property("contentY").toReal() > 0);
        REQUIRE(window->activeFocusItem() != language);
        language->forceActiveFocus();
        view->setProperty("contentY", 600);
        QTest::keyClick(window, Qt::Key_PageUp);
        REQUIRE(view->property("contentY").toReal() < 600);
        REQUIRE(window->activeFocusItem() != language);
    }
    SECTION("Shift+Enter at the end inserts and focuses a paragraph below") {
        const auto enterKey = GENERATE(Qt::Key_Return, Qt::Key_Enter);
        const auto content = GENERATE(QString("code"), QString(""), QString("1. "));
        code->setProperty("text", content);
        code->setProperty("cursorPosition", content.size());
        auto* editor = host->property("editor").value<QObject*>();
        REQUIRE(editor);
        editor->setProperty("dirty", false);
        QTest::keyClick(window, enterKey, Qt::ShiftModifier);
        QTest::qWait(150);
        REQUIRE(editor->property("dirty").toBool());
        QQmlExpression snapshot(QQmlEngine::contextForObject(editor), editor,
            "JSON.stringify([blocksModel.count, blocksModel.get(1).content, blocksModel.get(1).blockType, blocksModel.get(2).content, blocksModel.get(2).blockType, blocksModel.get(3).content])");
        REQUIRE(snapshot.evaluate().toString() == "[4,\"" + content + "\",\"code\",\"\",\"paragraph\",\"After\"]");
        REQUIRE(window->activeFocusItem()->property("text").toString().isEmpty());
        REQUIRE(editor->property("currentBlockIndex").toInt() == 2);
    }
    SECTION("Enter and Shift+Enter inside code keep inserting newlines") {
        const auto modifiers = GENERATE(Qt::NoModifier, Qt::ShiftModifier);
        code->setProperty("cursorPosition", 2);
        QTest::keyClick(window, Qt::Key_Return, modifiers);
        REQUIRE(window->activeFocusItem() == code);
        REQUIRE(code->property("text").toString() == "li\nne1\nline2");
    }
}
