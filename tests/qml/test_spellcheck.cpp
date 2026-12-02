#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickTextDocument>
#include <QQuickWindow>
#include <QImage>
#include <QTemporaryDir>
#include <QStandardPaths>
#include <QFileInfo>
#include <QUuid>
#include <QRegularExpression>
#include <QFile>
#include <QDir>
#include "ui/SpellChecker.hpp"
#include <QTextBlock>
#include <QTextDocument>
#include <QTextLayout>
#include <QTest>
#include <QSignalSpy>
#include <memory>
#include <set>

#include "ui/qml_types.hpp"
#include "ui/InlineRichTextHighlighter.hpp"

namespace {
std::unique_ptr<QObject> create(QQmlEngine& engine, const QByteArray& body) {
    zinc::ui::registerQmlTypes();
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport QtQuick.Controls\nimport zinc\n" + body,
                      QUrl("qrc:/qt/qml/zinc/tests/SpellcheckHost.qml"));
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    auto object = std::unique_ptr<QObject>(component.create());
    INFO(component.errorString().toStdString());
    REQUIRE(object);
    return object;
}

QTextDocument* document(QObject* control) {
    auto* quick = qobject_cast<QQuickTextDocument*>(qvariant_cast<QObject*>(control->property("textDocument")));
    REQUIRE(quick);
    return quick->textDocument();
}

zinc::ui::InlineRichTextHighlighter* checker(QObject* control) {
    auto* highlighter = control->findChild<zinc::ui::InlineRichTextHighlighter*>();
    REQUIRE(highlighter);
    return highlighter;
}

bool hasSpellingUnderline(QObject* control) {
    return !checker(control)->misspellings().isEmpty();
}
}

TEST_CASE("Nuspell detects words and returns UTF-16 ranges and suggestions", "[qml][spellcheck]") {
    QQmlEngine engine;
    auto root = create(engine, R"(
        Item {
            property var errors: SpellChecker.check("😀 hello speling world")
            property var correct: SpellChecker.check("Hello world, don't panic. 123 https://speling.example `speling`")
            property var word: SpellChecker.wordAt("hello speling!", 8)
            property var punctuation: SpellChecker.wordAt("hello speling!", 13)
            property var suggestions: SpellChecker.suggestions("speling")
        }
    )");
    const auto errors = root->property("errors").toList();
    REQUIRE(errors.size() == 1);
    REQUIRE(errors[0].toMap().value("start").toInt() == 9);
    REQUIRE(errors[0].toMap().value("length").toInt() == 7);
    REQUIRE(root->property("correct").toList().isEmpty());
    const auto word = root->property("word").toMap();
    REQUIRE(word.value("start").toInt() == 6);
    REQUIRE(word.value("text").toString() == "speling");
    REQUIRE(root->property("punctuation").toMap().isEmpty());
    REQUIRE(root->property("suggestions").toStringList().contains("spelling"));
}

TEST_CASE("Spellcheck skips Japanese, Chinese and Korean runs", "[qml][spellcheck][i18n]") {
    QQmlEngine engine;
    auto root = create(engine, R"(
        Item {
            property var mixed: SpellChecker.check("今日はhellloです")
            property var cjk: SpellChecker.check("カタカナとひらがなと漢字、コンピューター。한국어 문장")
            property var word: SpellChecker.wordAt("今日はhellloです", 1)
            property var latin: SpellChecker.wordAt("今日はhellloです", 4)
        }
    )");
    const auto mixed = root->property("mixed").toList();
    REQUIRE(mixed.size() == 1);
    CHECK(mixed[0].toMap().value("start").toInt() == 3);
    CHECK(mixed[0].toMap().value("text").toString() == QStringLiteral("helllo"));
    CHECK(root->property("cjk").toList().isEmpty());
    CHECK(root->property("word").toMap().isEmpty());
    CHECK(root->property("latin").toMap().value("text").toString() == QStringLiteral("helllo"));
}

TEST_CASE("Spellchecker loads its dictionary without blocking construction", "[qml][spellcheck]") {
    QTemporaryDir directory;
    REQUIRE(directory.isValid());
    zinc::ui::SpellChecker checker(directory.path(), {});
    QSignalSpy changed(&checker, &zinc::ui::SpellChecker::dictionaryChanged);
    REQUIRE(checker.currentDictionary() == "en_US");
    REQUIRE(checker.dictionaryLoading());
    REQUIRE(checker.checkIfLoaded("hello speling").isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(!checker.dictionaryLoading(), 10000);
    REQUIRE(changed.count() >= 1);
    REQUIRE(checker.checkIfLoaded("hello speling").size() == 1);
}

TEST_CASE("Spellchecker check waits for a dictionary that is still loading", "[qml][spellcheck]") {
    QTemporaryDir directory;
    REQUIRE(directory.isValid());
    zinc::ui::SpellChecker checker(directory.path(), {});
    REQUIRE(checker.dictionaryLoading());
    REQUIRE(checker.check("hello speling").size() == 1);
    REQUIRE(checker.suggestions("speling").contains("spelling"));
}

TEST_CASE("Spellcheck preserves inline formatting and clears underlines when disabled", "[qml][spellcheck]") {
    QQmlEngine engine;
    auto root = create(engine, R"(
        Item {
            TextEdit { id: edit; objectName: "edit"; text: "hello speling" }
            SpellCheckHighlighter {
                parent: edit
                document: edit.textDocument
                runs: [{ start: 6, end: 13, attrs: { bold: true } }]
                spellCheckEnabled: GeneralPreferences.spellCheckEnabled
                spellingColor: ThemeManager.danger
            }
            function disable() { GeneralPreferences.spellCheckEnabled = false }
            function enable() { GeneralPreferences.spellCheckEnabled = true }
        }
    )");
    REQUIRE(QMetaObject::invokeMethod(root.get(), "enable"));
    QTest::qWait(30);
    auto* doc = document(root->findChild<QObject*>("edit"));
    REQUIRE(hasSpellingUnderline(root.get()));
    const auto formats = doc->begin().layout()->formats();
    REQUIRE(std::any_of(formats.begin(), formats.end(), [](const auto& range) {
        return range.start == 6 && range.format.fontWeight() == QFont::Bold;
    }));
    REQUIRE(QMetaObject::invokeMethod(root.get(), "disable"));
    QTest::qWait(30);
    REQUIRE_FALSE(hasSpellingUnderline(root.get()));
    REQUIRE(doc->toPlainText() == "hello speling");
    REQUIRE(QMetaObject::invokeMethod(root.get(), "enable"));
}

TEST_CASE("Spellcheck correction is one undoable edit and refuses stale ranges", "[qml][spellcheck]") {
    QQmlEngine engine;
    auto root = create(engine, R"(
        Item {
            TextEdit { id: edit; objectName: "edit"; text: "hello speling world" }
            property var word: SpellChecker.wordAt(edit.text, 8)
            function correct() { return SpellChecker.replace(edit.textDocument, word, "spelling") }
            function stale() { return SpellChecker.replace(edit.textDocument, {start: 6, length: 7, text: "speling"}, "spelling") }
        }
    )");
    auto* edit = root->findChild<QObject*>("edit");
    auto* doc = document(edit);
    REQUIRE(QMetaObject::invokeMethod(root.get(), "correct"));
    REQUIRE(doc->toPlainText() == "hello spelling world");
    REQUIRE(QMetaObject::invokeMethod(root.get(), "stale"));
    REQUIRE(doc->toPlainText() == "hello spelling world");
    doc->undo();
    REQUIRE(doc->toPlainText() == "hello speling world");
}

TEST_CASE("General spellcheck switch updates both editor modes", "[qml][spellcheck][settings]") {
    QQmlEngine engine;
    auto root = create(engine, R"(
        ApplicationWindow {
            width: 900; height: 700
            ParagraphBlock { id: paragraph; objectName: "paragraph"; width: 400; content: "hello speling" }
            MarkdownEditor { id: markdown; width: 400; height: 300; y: 100 }
            GeneralSettingsPage { width: 400; height: 300; x: 450 }
            function enable() { GeneralPreferences.spellCheckEnabled = true }
        }
    )");
    REQUIRE(QMetaObject::invokeMethod(root.get(), "enable"));
    auto* paragraph = root->findChild<QObject*>("paragraph");
    REQUIRE(paragraph);
    auto* blockControl = qvariant_cast<QObject*>(paragraph->property("textControl"));
    REQUIRE(blockControl);
    auto* markdownControl = root->findChild<QObject*>("markdownEditorTextArea");
    REQUIRE(markdownControl);
    markdownControl->setProperty("text", "hello speling");
    QTest::qWait(30);
    REQUIRE(hasSpellingUnderline(blockControl));
    REQUIRE(hasSpellingUnderline(markdownControl));
    auto* toggle = root->findChild<QObject*>("spellCheckSwitch");
    REQUIRE(toggle);
    REQUIRE(toggle->property("checked").toBool());
    toggle->setProperty("checked", false);
    REQUIRE(QMetaObject::invokeMethod(toggle, "toggled"));
    QTest::qWait(30);
    REQUIRE_FALSE(hasSpellingUnderline(blockControl));
    REQUIRE_FALSE(hasSpellingUnderline(markdownControl));
    toggle->setProperty("checked", true);
    REQUIRE(QMetaObject::invokeMethod(toggle, "toggled"));
    QTest::qWait(30);
    REQUIRE(hasSpellingUnderline(blockControl));
    REQUIRE(hasSpellingUnderline(markdownControl));
}

TEST_CASE("Block spelling menu corrects rich text with independent undo", "[qml][spellcheck]") {
    QQmlEngine engine;
    auto root = create(engine, R"(
        ApplicationWindow {
            width: 900; height: 700
            BlockEditor { id: editor; objectName: "blockEditor"; anchors.fill: parent }
            Component.onCompleted: {
                GeneralPreferences.spellCheckEnabled = true
                editor.blocksModel.clear()
                editor.blocksModel.append({blockId: "spell", blockType: "paragraph", content: "hello **speling**", depth: 0})
            }
            function control() { return editor.blockItemAt(0).ensureTextControl() }
            function typeFirst() { editor.blockItemAt(0).ensureTextControl().insert(0, "New ") }
            function openMenu() {
                const tc = editor.blockItemAt(0).ensureTextControl()
                tc.cursorPosition = 12
                editor.openTextContextMenuForBlock(0, tc)
            }
            function content() { return editor.blocksModel.blockContent(0) }
            function undo() { editor.performUndo() }
        }
    )");
    QTest::qWait(30);
    REQUIRE(QMetaObject::invokeMethod(root.get(), "typeFirst"));
    REQUIRE(QMetaObject::invokeMethod(root.get(), "openMenu"));
    auto* menu = root->findChild<QObject*>("blockSpellingMenu");
    REQUIRE(menu);
    REQUIRE(menu->property("enabled").toBool());
    REQUIRE(QMetaObject::invokeMethod(menu, "replaceWord", Q_ARG(QVariant, "spelling")));
    QVariant content;
    REQUIRE(QMetaObject::invokeMethod(root.get(), "content", Q_RETURN_ARG(QVariant, content)));
    REQUIRE(content.toString() == "New hello **spelling**");
    REQUIRE(QMetaObject::invokeMethod(root.get(), "undo"));
    REQUIRE(QMetaObject::invokeMethod(root.get(), "content", Q_RETURN_ARG(QVariant, content)));
    REQUIRE(content.toString() == "New hello **speling**");
}

TEST_CASE("Markdown spelling menu corrects the clicked word and respects disabled and read-only states", "[qml][spellcheck]") {
    QQmlEngine engine;
    auto root = create(engine, R"(
        ApplicationWindow {
            width: 900; height: 700
            MarkdownEditor { id: editor; anchors.fill: parent }
            function disable() { GeneralPreferences.spellCheckEnabled = false }
            function enable() { GeneralPreferences.spellCheckEnabled = true }
        }
    )");
    REQUIRE(QMetaObject::invokeMethod(root.get(), "enable"));
    auto* control = root->findChild<QObject*>("markdownEditorTextArea");
    REQUIRE(control);
    control->setProperty("text", "speling hello speling");
    auto* menu = root->findChild<QObject*>("markdownSpellingMenu");
    REQUIRE(menu);
    REQUIRE(QMetaObject::invokeMethod(menu, "prepare", Q_ARG(QVariant, QVariant::fromValue(control)), Q_ARG(QVariant, 17)));
    REQUIRE(menu->property("enabled").toBool());
    REQUIRE(QMetaObject::invokeMethod(menu, "replaceWord", Q_ARG(QVariant, "spelling")));
    REQUIRE(control->property("text").toString() == "speling hello spelling");
    REQUIRE(QMetaObject::invokeMethod(root.get(), "disable"));
    REQUIRE_FALSE(menu->property("enabled").toBool());
    REQUIRE(QMetaObject::invokeMethod(root.get(), "enable"));
    control->setProperty("readOnly", true);
    REQUIRE_FALSE(menu->property("enabled").toBool());
}

TEST_CASE("Spelling underlines are visible in the Qt Quick rendered image", "[qml][spellcheck][render]") {
    QQmlEngine engine;
    auto root = create(engine, R"(
        Window {
            width: 400; height: 100; visible: true; color: "black"
            property bool checking: true
            TextEdit {
                id: edit
                x: 10; y: 10; width: 380; height: 80
                text: "hello speling"; color: "white"; font.pixelSize: 32
                renderType: TextEdit.QtRendering
            }
            SpellCheckHighlighter {
                parent: edit
                document: edit.textDocument
                spellCheckEnabled: checking
                spellingColor: "red"
            }
        }
    )");
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    REQUIRE(window);
    QTest::qWait(100);
    const auto enabled = window->grabWindow();
    REQUIRE_FALSE(enabled.isNull());
    int redPixels = 0;
    std::set<int> redRows;
    for (int y = 0; y < enabled.height(); ++y) {
        for (int x = 0; x < enabled.width(); ++x) {
            const auto color = enabled.pixelColor(x, y);
            if (color.red() > 100 && color.red() > color.green() * 2 && color.red() > color.blue() * 2) {
                ++redPixels;
                redRows.insert(y);
            }
        }
    }
    REQUIRE(redPixels > 10);
    REQUIRE(redRows.size() >= 3);
    root->setProperty("checking", false);
    QTest::qWait(100);
    const auto disabled = window->grabWindow();
    REQUIRE_FALSE(disabled.isNull());
    REQUIRE(enabled.size() == disabled.size());
    int changedPixels = 0;
    for (int y = 0; y < enabled.height(); ++y) {
        for (int x = 0; x < enabled.width(); ++x) {
            if (enabled.pixel(x, y) != disabled.pixel(x, y)) ++changedPixels;
        }
    }
    REQUIRE(changedPixels > 10);
}

TEST_CASE("Unfocused paragraph previews retain spelling marks", "[qml][spellcheck]") {
    QQmlEngine engine;
    auto root = create(engine, R"(
        Window {
            width: 500; height: 200
            QtObject { id: preferences; property bool renderBlocksWhenNotFocused: true }
            ParagraphBlock {
                id: paragraph; width: 400; content: "hello speling"; editor: preferences
            }
            function enable() { GeneralPreferences.spellCheckEnabled = true }
        }
    )");
    REQUIRE(QMetaObject::invokeMethod(root.get(), "enable"));
    QTest::qWait(30);
    auto* preview = root->findChild<QObject*>("renderedBlockText");
    REQUIRE(preview);
    REQUIRE(preview->property("visible").toBool());
    REQUIRE(hasSpellingUnderline(preview));
}

TEST_CASE("Opening a saved note checks every existing prose block and Markdown paragraph", "[qml][spellcheck]") {
    QQmlEngine engine;
    auto root = create(engine, R"(
        ApplicationWindow {
            width: 900; height: 700
            visible: true
            BlockEditor { id: blocks; width: 400; height: 600; renderBlocksWhenNotFocused: true }
            property int blockCount: blocks.blocksModel.count
            function preview(index) { return blocks.blockItemAt(index).remoteCursorTextControl }
            MarkdownEditor { id: markdown; x: 450; width: 400; height: 600 }
            function openExisting() {
                GeneralPreferences.spellCheckEnabled = true
                DataStore.resetDatabase()
                DataStore.applyPageUpdates([{pageId: "spell-existing", title: "Spelling", parentId: "", depth: 0,
                    sortOrder: 0, updatedAt: "2026-01-01 00:00:00",
                    contentMarkdown: "speling first\n\nspeling second\n\nspeling third"}])
                blocks.loadPage("spell-existing")
                markdown.loadPage("spell-existing")
            }
        }
    )");
    QTest::qWait(30);
    REQUIRE(QMetaObject::invokeMethod(root.get(), "openExisting"));
    QTest::qWait(100);
    REQUIRE(root->property("blockCount").toInt() == 3);
    for (int i = 0; i < 3; ++i) {
        QVariant value;
        REQUIRE(QMetaObject::invokeMethod(root.get(), "preview", Q_RETURN_ARG(QVariant, value), Q_ARG(QVariant, i)));
        auto* preview = qvariant_cast<QObject*>(value);
        REQUIRE(preview);
        REQUIRE(hasSpellingUnderline(preview));
    }
    auto* markdown = root->findChild<QObject*>("markdownEditorTextArea");
    REQUIRE(markdown);
    REQUIRE(checker(markdown)->misspellings().size() == 3);
}

TEST_CASE("Replacing the underlying text document checks its existing text", "[qml][spellcheck]") {
    QQmlEngine engine;
    auto root = create(engine, R"(
        Item {
            TextEdit {
                id: edit; objectName: "edit"; width: 400; height: 200; text: "hello world"
                SpellCheckHighlighter { document: edit.textDocument; spellCheckEnabled: true }
            }
        }
    )");
    QTest::qWait(30);
    auto* control = root->findChild<QObject*>("edit");
    REQUIRE(control);
    REQUIRE_FALSE(hasSpellingUnderline(control));
    auto* quick = qobject_cast<QQuickTextDocument*>(qvariant_cast<QObject*>(control->property("textDocument")));
    REQUIRE(quick);
    auto* replacement = new QTextDocument(quick);
    replacement->setPlainText("speling first\nspeling second\nspeling third");
    quick->setTextDocument(replacement);
    QTest::qWait(30);
    REQUIRE(checker(control)->misspellings().size() == 3);
}

TEST_CASE("Spelling waves follow wrapped words and retain errors after another paragraph changes", "[qml][spellcheck]") {
    QQmlEngine engine;
    auto root = create(engine, R"(
        Window {
            width: 400; height: 300; visible: true
            TextEdit {
                id: edit; objectName: "edit"; width: 40; height: 250
                text: "speling\nspeling"; wrapMode: TextEdit.WrapAnywhere; font.pixelSize: 24
                SpellCheckHighlighter { id: overlay; document: edit.textDocument; spellCheckEnabled: true }
            }
            property int segmentCount: overlay.segments.length
        }
    )");
    QTest::qWait(50);
    auto* control = root->findChild<QObject*>("edit");
    REQUIRE(control);
    REQUIRE(checker(control)->misspellings().size() == 2);
    REQUIRE(root->property("segmentCount").toInt() >= 4);
    control->setProperty("text", "spelling\nspeling");
    QTest::qWait(50);
    const auto errors = checker(control)->misspellings();
    REQUIRE(errors.size() == 1);
    REQUIRE(errors[0].toMap().value("start").toInt() == 9);
    REQUIRE(root->property("segmentCount").toInt() >= 2);
    control->setProperty("width", 350);
    QTest::qWait(50);
    REQUIRE(root->property("segmentCount").toInt() == 1);
}

TEST_CASE("Dictionaries can be imported, selected, and restored", "[qml][spellcheck]") {
    QTemporaryDir source;
    QTemporaryDir storage;
    auto write = [](const QString& path, const QByteArray& contents) {
        QFile file(path);
        REQUIRE(file.open(QIODevice::WriteOnly));
        REQUIRE(file.write(contents) == contents.size());
    };
    const auto aff = source.filePath("test_language.aff");
    write(aff, "SET UTF-8\n");
    write(source.filePath("test_language.dic"), "2\nzincword\nbonjour\n");
    zinc::ui::SpellChecker spelling(storage.path(), QStringList{});
    REQUIRE(spelling.currentDictionary() == "en_US");
    REQUIRE(spelling.importDictionary(QUrl::fromLocalFile(aff)).isEmpty());
    REQUIRE(spelling.currentDictionary() == "test_language");
    REQUIRE(spelling.dictionaries().size() == 2);
    REQUIRE(spelling.check("zincword bonjour").isEmpty());
    REQUIRE(spelling.check("hello").size() == 1);
    REQUIRE_FALSE(spelling.importDictionary(QUrl::fromLocalFile(aff)).isEmpty());
    REQUIRE(QFile::remove(aff));
    REQUIRE(QFile::remove(source.filePath("test_language.dic")));
    zinc::ui::SpellChecker restored(storage.path(), QStringList{});
    REQUIRE(restored.currentDictionary() == "test_language");
    REQUIRE(restored.check("bonjour").isEmpty());
    restored.setCurrentDictionary("en_US");
    REQUIRE(restored.check("hello").isEmpty());
    restored.setCurrentDictionary("missing");
    REQUIRE(restored.currentDictionary() == "en_US");
    write(source.filePath("missing.aff"), "SET UTF-8\n");
    REQUIRE_FALSE(restored.importDictionary(QUrl::fromLocalFile(source.filePath("missing.aff"))).isEmpty());
    REQUIRE(restored.dictionaries().size() == 2);
    write(source.filePath("invalid.aff"), "SET invalid-encoding\n");
    write(source.filePath("invalid.dic"), "1\nhello\n");
    REQUIRE_FALSE(restored.importDictionary(QUrl::fromLocalFile(source.filePath("invalid.aff"))).isEmpty());
    REQUIRE(restored.currentDictionary() == "en_US");
    REQUIRE(restored.dictionaries().size() == 2);
}

TEST_CASE("Changing the active dictionary rechecks existing documents", "[qml][spellcheck]") {
    QTemporaryDir source;
    const auto id = QFileInfo(source.path()).fileName();
    QFile aff(source.filePath(id + ".aff"));
    REQUIRE(aff.open(QIODevice::WriteOnly));
    aff.write("SET UTF-8\n");
    aff.close();
    QFile dic(source.filePath(id + ".dic"));
    REQUIRE(dic.open(QIODevice::WriteOnly));
    dic.write("1\nspeling\n");
    dic.close();
    auto& spelling = zinc::ui::SpellChecker::instance();
    spelling.setCurrentDictionary("en_US");
    QQmlEngine engine;
    auto root = create(engine, R"(
        Item {
            width: 400; height: 600
            TextEdit {
                text: "speling"
                SpellCheckHighlighter { document: parent.textDocument; spellCheckEnabled: true }
            }
            GeneralSettingsPage { width: parent.width; height: parent.height }
            SpellCheckMenu { objectName: "menu"; word: ({text: "speling"}) }
        }
    )");
    auto* combo = root->findChild<QObject*>("spellCheckDictionaryCombo");
    REQUIRE(combo);
    auto* menu = root->findChild<QObject*>("menu");
    REQUIRE(menu);
    QTest::qWait(50);
    REQUIRE(combo->property("currentValue").toString() == "en_US");
    REQUIRE_FALSE(menu->property("suggestions").toList().isEmpty());
    REQUIRE(hasSpellingUnderline(root.get()));
    REQUIRE(spelling.importDictionary(QUrl::fromLocalFile(aff.fileName())).isEmpty());
    // The process singleton retains the directory from its first initialization,
    // which may precede a workspace fixture changing the application namespace.
    const auto installed = QDir(spelling.dictionaryFolder().toLocalFile()).filePath(id);
    QTest::qWait(50);
    REQUIRE_FALSE(hasSpellingUnderline(root.get()));
    REQUIRE(combo->property("currentValue").toString() == id);
    REQUIRE(menu->property("suggestions").toList().isEmpty());
    combo->setProperty("currentIndex", 0);
    REQUIRE(QMetaObject::invokeMethod(combo, "activated", Q_ARG(int, 0)));
    REQUIRE(spelling.currentDictionary() == "en_US");
    // The dictionary loads in the background; underlines return once it is ready.
    QTRY_VERIFY_WITH_TIMEOUT(hasSpellingUnderline(root.get()), 10000);
    REQUIRE(QFile::remove(installed + ".aff"));
    REQUIRE(QFile::remove(installed + ".dic"));
}

TEST_CASE("Personal words persist per dictionary without editing dictionary files", "[qml][spellcheck]") {
    QTemporaryDir storage;
    const auto affPath = storage.filePath("other.aff");
    QFile aff(affPath);
    REQUIRE(aff.open(QIODevice::WriteOnly));
    aff.write("SET UTF-8\n");
    aff.close();
    QFile dic(storage.filePath("other.dic"));
    REQUIRE(dic.open(QIODevice::WriteOnly));
    dic.write("1\nbonjour\n");
    dic.close();
    zinc::ui::SpellChecker spelling(storage.path(), QStringList{});
    REQUIRE(spelling.check("zincpersonalword").size() == 1);
    REQUIRE(spelling.addWord("zincpersonalword"));
    REQUIRE(spelling.check("zincpersonalword").isEmpty());
    REQUIRE(spelling.suggestions("zincpersonalword").isEmpty());
    REQUIRE(spelling.addWord("zincpersonalword"));
    REQUIRE(spelling.personalWords().size() == 1);
    REQUIRE_FALSE(spelling.addWord("two words"));
    REQUIRE_FALSE(spelling.addWord(""));
    zinc::ui::SpellChecker restored(storage.path(), QStringList{});
    REQUIRE(restored.check("zincpersonalword").isEmpty());
    restored.setCurrentDictionary("other");
    REQUIRE(restored.check("zincpersonalword").size() == 1);
    REQUIRE(restored.personalWords().isEmpty());
    restored.setCurrentDictionary("en_US");
    REQUIRE(restored.check("zincpersonalword").isEmpty());
    REQUIRE(dic.open(QIODevice::ReadOnly));
    REQUIRE(dic.readAll() == "1\nbonjour\n");
    REQUIRE(spelling.dictionaryFolder() == QUrl::fromLocalFile(storage.path()));
    restored.setCurrentDictionary("other");
    REQUIRE(restored.dictionaryFolder() == QUrl::fromLocalFile(storage.path()));
}

TEST_CASE("Spelling menu adds unknown words even without suggestions and rechecks the document", "[qml][spellcheck]") {
    QQmlEngine engine;
    auto& spelling = zinc::ui::SpellChecker::instance();
    const QString word = QString(40, 'z') + QUuid::createUuid().toString().remove(QRegularExpression("[^a-f]"));
    auto root = create(engine, R"(
        Item {
            TextEdit {
                id: edit; objectName: "edit"
                SpellCheckHighlighter { document: edit.textDocument; spellCheckEnabled: true }
            }
            SpellCheckMenu { id: menu; objectName: "menu" }
            GeneralSettingsPage { objectName: "settings"; width: 400; height: 600 }
            Component.onCompleted: GeneralPreferences.spellCheckEnabled = true
            function lastMenuItem() { return menu.itemAt(menu.count - 1) }
        }
    )");
    auto* edit = root->findChild<QObject*>("edit");
    auto* menu = root->findChild<QObject*>("menu");
    REQUIRE(edit);
    REQUIRE(menu);
    edit->setProperty("text", word);
    REQUIRE(QMetaObject::invokeMethod(menu, "prepare", Q_ARG(QVariant, QVariant::fromValue(edit)), Q_ARG(QVariant, 0)));
    QTest::qWait(50);
    REQUIRE(menu->property("suggestions").toList().isEmpty());
    REQUIRE(menu->property("enabled").toBool());
    REQUIRE(hasSpellingUnderline(edit));
    auto* action = root->findChild<QObject*>("addWordToDictionaryAction");
    REQUIRE(action);
    QVariant lastItem;
    REQUIRE(QMetaObject::invokeMethod(root.get(), "lastMenuItem", Q_RETURN_ARG(QVariant, lastItem)));
    REQUIRE(qvariant_cast<QObject*>(lastItem) == action);
    REQUIRE(QMetaObject::invokeMethod(action, "triggered"));
    QTest::qWait(50);
    REQUIRE(spelling.check(word).isEmpty());
    REQUIRE_FALSE(hasSpellingUnderline(edit));
    REQUIRE_FALSE(menu->property("enabled").toBool());
    const auto dialog = qvariant_cast<QObject*>(root->findChild<QObject*>("settings")->property("dictionaryDialog"));
    REQUIRE(dialog);
    REQUIRE(dialog->property("currentFolder").toUrl() == spelling.dictionaryFolder());
}

TEST_CASE("Installed dictionaries are discovered and selected from their actual folder", "[qml][spellcheck]") {
    QTemporaryDir storage;
    QTemporaryDir system;
    const auto write = [](const QString& path, const QByteArray& data) {
        QFile file(path);
        REQUIRE(file.open(QIODevice::WriteOnly));
        REQUIRE(file.write(data) == data.size());
    };
    const auto aff = system.filePath("fr_FR.aff");
    write(aff, "SET UTF-8\n");
    write(system.filePath("fr_FR.dic"), "1\nbonjour\n");
    write(system.filePath("incomplete.aff"), "SET UTF-8\n");
    write(system.filePath("en_US.aff"), "SET UTF-8\n");
    write(system.filePath("en_US.dic"), "1\nsystemword\n");
    zinc::ui::SpellChecker spelling(storage.path(), {system.path(), system.path(), system.filePath("missing")});
    REQUIRE(spelling.dictionaries().size() == 3);
    REQUIRE(spelling.currentDictionary() == "en_US");
    REQUIRE(spelling.check("hello").isEmpty());
    const auto entry = spelling.dictionaries().last().toMap();
    REQUIRE(entry.value("name").toString().contains("fr_FR"));
    const auto id = entry.value("id").toString();
    REQUIRE(id != "en_US");
    spelling.setCurrentDictionary(id);
    REQUIRE(spelling.currentDictionary() == id);
    REQUIRE(spelling.check("bonjour").isEmpty());
    REQUIRE(spelling.dictionaryFolder() == QUrl::fromLocalFile(system.path()));
    zinc::ui::SpellChecker restored(storage.path(), {system.path()});
    REQUIRE(restored.currentDictionary() == id);
    REQUIRE(restored.check("bonjour").isEmpty());
    write(system.filePath("de_DE.aff"), "SET UTF-8\n");
    write(system.filePath("de_DE.dic"), "1\nhallo\n");
    spelling.refreshDictionaries();
    REQUIRE(spelling.dictionaries().size() == 4);
    REQUIRE(QFile::remove(aff));
    REQUIRE(QFile::remove(system.filePath("fr_FR.dic")));
    spelling.refreshDictionaries();
    REQUIRE(spelling.currentDictionary() == "en_US");
    REQUIRE(spelling.check("hello").isEmpty());
    REQUIRE(spelling.dictionaryFolder() == QUrl::fromLocalFile(storage.path()));
}

TEST_CASE("Table cells check existing prose and respect the spelling switch", "[qml][spellcheck][table]") {
    QQmlEngine engine;
    auto root = create(engine, R"QML(
        import "qrc:/qt/qml/zinc/qml/components/blocks"
        ApplicationWindow {
            width: 640; height: 480; visible: true
            TableBlock {
                id: table; width: parent.width
                content: '{"rows":[["hello speling", "=SUM(A2:A2)"],["hello world", "2"]]}'
                onContentEdited: function(value) { content = value }
            }
            Component.onCompleted: GeneralPreferences.spellCheckEnabled = true
            function control() { return table.cellItem(0, 0).control }
            function formula() { return table.cellItem(0, 1).control }
            function setSpelling(enabled) { GeneralPreferences.spellCheckEnabled = enabled }
            function edit() { table.beginEdit(0, 0) }
            function finish() { table.commitEdit() }
        }
    )QML");
    QVariant value;
    REQUIRE(QMetaObject::invokeMethod(root.get(), "control", Q_RETURN_ARG(QVariant, value)));
    auto* control = value.value<QObject*>();
    REQUIRE(control);
    QTest::qWait(80);
    REQUIRE(hasSpellingUnderline(control));
    REQUIRE(QMetaObject::invokeMethod(root.get(), "edit"));
    QTest::qWait(30);
    REQUIRE(hasSpellingUnderline(control));
    control->setProperty("text", "hello world");
    QTest::qWait(80);
    REQUIRE_FALSE(hasSpellingUnderline(control));
    control->setProperty("text", "hello speling");
    QTest::qWait(80);
    REQUIRE(hasSpellingUnderline(control));
    REQUIRE(QMetaObject::invokeMethod(root.get(), "finish"));
    REQUIRE(QMetaObject::invokeMethod(root.get(), "formula", Q_RETURN_ARG(QVariant, value)));
    REQUIRE_FALSE(checker(value.value<QObject*>())->spellCheckEnabled());
    REQUIRE(QMetaObject::invokeMethod(root.get(), "setSpelling", Q_ARG(QVariant, false)));
    QTest::qWait(30);
    REQUIRE_FALSE(hasSpellingUnderline(control));
    REQUIRE(QMetaObject::invokeMethod(root.get(), "setSpelling", Q_ARG(QVariant, true)));
    QTest::qWait(80);
    REQUIRE(hasSpellingUnderline(control));
}

TEST_CASE("Nuspell handles UTF-8, ISO8859-1, CHECKSHARPS, Turkish casing, suggestion casing, and invalid encoding", "[qml][spellcheck]") {
    auto write = [](const QString& path, const QByteArray& contents) {
        QFile file(path);
        REQUIRE(file.open(QIODevice::WriteOnly));
        REQUIRE(file.write(contents) == contents.size());
    };

    SECTION("UTF-8 dictionary with accented Latin") {
        QTemporaryDir source;
        QTemporaryDir storage;
        const auto aff = source.filePath("utf8_latin.aff");
        write(aff, "SET UTF-8\nTRY éïücafnvb\n");
        write(source.filePath("utf8_latin.dic"), QByteArray("3\ncafé\nnaïve\nüber\n"));
        zinc::ui::SpellChecker spelling(storage.path(), QStringList{});
        REQUIRE(spelling.importDictionary(QUrl::fromLocalFile(aff)).isEmpty());
        CHECK(spelling.check(QStringLiteral("café naïve über")).isEmpty());
        CHECK(spelling.check(QStringLiteral("Café Naïve Über CAFÉ")).isEmpty());
        CHECK(spelling.check(QStringLiteral("naiv")).size() == 1);
        CHECK(spelling.suggestions(QStringLiteral("naiv")).contains(QStringLiteral("naïve")));
    }

    SECTION("ISO8859-1 dictionary with Latin-1 bytes") {
        QTemporaryDir source;
        QTemporaryDir storage;
        const auto aff = source.filePath("latin1_dict.aff");
        write(aff, "SET ISO8859-1\n");
        write(source.filePath("latin1_dict.dic"), QByteArray("2\ncaf\xe9\nstra\xdf" "e\n"));
        zinc::ui::SpellChecker spelling(storage.path(), QStringList{});
        REQUIRE(spelling.importDictionary(QUrl::fromLocalFile(aff)).isEmpty());
        CHECK(spelling.check(QStringLiteral("café straße")).isEmpty());
        CHECK(spelling.check(QStringLiteral("Café Straße")).isEmpty());
        CHECK(spelling.check(QStringLiteral("cafe")).size() == 1);
    }

    SECTION("German CHECKSHARPS") {
        QTemporaryDir source;
        QTemporaryDir storage;
        const auto aff = source.filePath("de_sharps.aff");
        write(aff, "SET UTF-8\nCHECKSHARPS\n");
        write(source.filePath("de_sharps.dic"), QByteArray("1\nstraße\n"));
        zinc::ui::SpellChecker spelling(storage.path(), QStringList{});
        REQUIRE(spelling.importDictionary(QUrl::fromLocalFile(aff)).isEmpty());
        CHECK(spelling.check(QStringLiteral("straße STRASSE Straße")).isEmpty());
        CHECK(spelling.check(QStringLiteral("strasse")).size() == 1);
    }

    SECTION("Turkish LANG tr_TR casing") {
        QTemporaryDir source;
        QTemporaryDir storage;
        const auto aff = source.filePath("tr_dict.aff");
        write(aff, "SET UTF-8\nLANG tr_TR\n");
        write(source.filePath("tr_dict.dic"), QByteArray("2\nistanbul\nışık\n"));
        zinc::ui::SpellChecker spelling(storage.path(), QStringList{});
        REQUIRE(spelling.importDictionary(QUrl::fromLocalFile(aff)).isEmpty());
        CHECK(spelling.check(QStringLiteral("istanbul İSTANBUL İstanbul")).isEmpty());
        CHECK(spelling.check(QStringLiteral("ISTANBUL")).size() == 1);
        CHECK(spelling.check(QStringLiteral("ışık IŞIK Işık")).isEmpty());
        CHECK(spelling.check(QStringLiteral("İŞIK")).size() == 1);
    }

    SECTION("Title-casing and all-caps suggestions") {
        QTemporaryDir storage;
        zinc::ui::SpellChecker spelling(storage.path(), QStringList{});
        CHECK(spelling.suggestions(QStringLiteral("Speling")).contains(QStringLiteral("Spelling")));
        CHECK(spelling.suggestions(QStringLiteral("SPELING")).contains(QStringLiteral("SPELLING")));
    }

    SECTION("Invalid encoding is rejected cleanly") {
        QTemporaryDir source;
        QTemporaryDir storage;
        const auto aff = source.filePath("bad_enc.aff");
        write(aff, "SET invalid-encoding\n");
        write(source.filePath("bad_enc.dic"), "1\nhello\n");
        zinc::ui::SpellChecker spelling(storage.path(), QStringList{});
        CHECK_FALSE(spelling.importDictionary(QUrl::fromLocalFile(aff)).isEmpty());
        CHECK(spelling.currentDictionary() == "en_US");
        CHECK(spelling.dictionaries().size() == 1);
    }
}
