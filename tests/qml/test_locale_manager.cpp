#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QFile>
#include <QLocale>
#include <QSettings>
#include <QSignalSpy>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>
#include <memory>

#include "ui/DataStore.hpp"
#include "ui/LocaleManager.hpp"
#include "ui/MarkdownBlocks.hpp"
#include "ui/models/PageTreeModel.hpp"
#include "ui/qml_types.hpp"

using zinc::ui::LocaleManager;
using zinc::ui::resolveLanguage;
using zinc::ui::startupLanguagePreference;

namespace {

const QStringList kAvailable{QStringLiteral("en"), QStringLiteral("ja")};

// Tests run in English; restore that whatever a test switched to.
struct RestoreEnglish {
    ~RestoreEnglish() { QLocale::setDefault(QLocale(QLocale::English, QLocale::UnitedStates)); }
};

QString formatErrors(const QList<QQmlError>& errors) {
    QStringList lines;
    for (const auto& error : errors) lines.append(error.toString());
    return lines.join('\n');
}

} // namespace

TEST_CASE("resolveLanguage: system preference follows the OS UI languages", "[i18n][locale]") {
    CHECK(resolveLanguage(QStringLiteral("system"), {QStringLiteral("ja-JP"), QStringLiteral("en-US")}, kAvailable)
          == QStringLiteral("ja"));
    CHECK(resolveLanguage(QStringLiteral("system"), {QStringLiteral("ja_JP")}, kAvailable) == QStringLiteral("ja"));
    CHECK(resolveLanguage(QStringLiteral("system"), {QStringLiteral("fr-FR"), QStringLiteral("ja")}, kAvailable)
          == QStringLiteral("ja"));
    CHECK(resolveLanguage(QStringLiteral("system"), {QStringLiteral("fr-FR")}, kAvailable) == QStringLiteral("en"));
    CHECK(resolveLanguage(QStringLiteral("system"), {}, kAvailable) == QStringLiteral("en"));
    CHECK(resolveLanguage(QString(), {QStringLiteral("ja-JP")}, kAvailable) == QStringLiteral("ja"));
}

TEST_CASE("resolveLanguage: explicit preference overrides the OS", "[i18n][locale]") {
    CHECK(resolveLanguage(QStringLiteral("en"), {QStringLiteral("ja-JP")}, kAvailable) == QStringLiteral("en"));
    CHECK(resolveLanguage(QStringLiteral("ja"), {QStringLiteral("en-US")}, kAvailable) == QStringLiteral("ja"));
    CHECK(resolveLanguage(QStringLiteral("JA-jp"), {QStringLiteral("en-US")}, kAvailable) == QStringLiteral("ja"));
}

TEST_CASE("resolveLanguage: unknown preference falls back like system", "[i18n][locale]") {
    CHECK(resolveLanguage(QStringLiteral("xx"), {QStringLiteral("en-US")}, kAvailable) == QStringLiteral("en"));
    CHECK(resolveLanguage(QStringLiteral("fr"), {QStringLiteral("fr-FR")}, kAvailable) == QStringLiteral("en"));
    CHECK(resolveLanguage(QStringLiteral("xx"), {QStringLiteral("ja-JP")}, kAvailable) == QStringLiteral("ja"));
}

TEST_CASE("Translations are embedded for every shipped language", "[i18n][locale]") {
    for (const auto& code : LocaleManager::translatedLanguages()) {
        INFO(code.toStdString());
        CHECK(QFile::exists(QStringLiteral(":/i18n/zinc_%1.qm").arg(code)));
    }
    CHECK(LocaleManager::translatedLanguages().contains(QStringLiteral("en")));
    CHECK(LocaleManager::translatedLanguages().contains(QStringLiteral("ja")));
}

TEST_CASE("LocaleManager lists languages by native name", "[i18n][locale]") {
    LocaleManager manager;
    QStringList codes;
    QStringList names;
    for (const auto& entry : manager.availableLanguages()) {
        const auto map = entry.toMap();
        codes.append(map.value(QStringLiteral("code")).toString());
        names.append(map.value(QStringLiteral("name")).toString());
    }
    CHECK(codes == QStringList{QStringLiteral("en"), QStringLiteral("ja")});
    CHECK(names == QStringList{QStringLiteral("English"), QString::fromUtf8("日本語")});
}

TEST_CASE("LocaleManager switches language, default locale and Qt translations", "[i18n][locale]") {
    RestoreEnglish restore;
    LocaleManager manager;
    manager.setSystemUiLanguages({QStringLiteral("en-US")});
    QSignalSpy changed(&manager, &LocaleManager::languageChanged);

    manager.setLanguage(QStringLiteral("en"));
    CHECK(manager.language() == QStringLiteral("en"));
    const auto afterEnglish = changed.count();

    manager.setLanguage(QStringLiteral("ja"));
    CHECK(manager.preference() == QStringLiteral("ja"));
    CHECK(manager.language() == QStringLiteral("ja"));
    CHECK(changed.count() == afterEnglish + 1);
    CHECK(QLocale().language() == QLocale::Japanese);
    // Qt's own catalogs come with the app translator, so standard buttons are translated.
    CHECK(QCoreApplication::translate("QPlatformTheme", "Cancel") != QStringLiteral("Cancel"));

    manager.setLanguage(QStringLiteral("ja"));
    CHECK(changed.count() == afterEnglish + 1);

    manager.setLanguage(QStringLiteral("system"));
    CHECK(manager.preference() == QStringLiteral("system"));
    CHECK(manager.language() == QStringLiteral("en"));
    CHECK(QCoreApplication::translate("QPlatformTheme", "Cancel") == QStringLiteral("Cancel"));
}

TEST_CASE("LocaleManager loads Qt's translations from the app's resources", "[i18n][locale]") {
    RestoreEnglish restore;
    // Embedded, so packages need no Qt translations folder (L5.3, L5.5).
    for (const auto& language : LocaleManager::translatedLanguages()) {
        // English and the en_XA pseudo-locale (L6.1) have no Qt catalogs.
        if (language.startsWith(QStringLiteral("en"))) continue;
        INFO(language.toStdString());
        CHECK(QFile::exists(QStringLiteral(":/i18n/qt/qtbase_%1.qm").arg(language)));
        CHECK(QFile::exists(QStringLiteral(":/i18n/qt/qtdeclarative_%1.qm").arg(language)));
    }

    LocaleManager manager;
    manager.setLanguage(QStringLiteral("ja"));
    CHECK(QCoreApplication::translate("QPlatformTheme", "Cancel") == QString::fromUtf8("キャンセル"));
    CHECK(QCoreApplication::translate("QQmlPropertyValidator", "Invalid grouped property access")
          != QStringLiteral("Invalid grouped property access"));
    manager.setLanguage(QStringLiteral("en"));
    CHECK(QCoreApplication::translate("QQmlPropertyValidator", "Invalid grouped property access")
          == QStringLiteral("Invalid grouped property access"));
}

TEST_CASE("LocaleManager removes its translators when destroyed", "[i18n][locale]") {
    RestoreEnglish restore;
    {
        LocaleManager manager;
        manager.setLanguage(QStringLiteral("ja"));
        REQUIRE(QCoreApplication::translate("QPlatformTheme", "Cancel") != QStringLiteral("Cancel"));
    }
    CHECK(QCoreApplication::translate("QPlatformTheme", "Cancel") == QStringLiteral("Cancel"));
}

TEST_CASE("LocaleManager persists the preference only when asked to", "[i18n][locale]") {
    RestoreEnglish restore;
    const auto key = QStringLiteral("General/uiLanguage");
    QSettings().remove(key);

    {
        LocaleManager transient;
        transient.setLanguage(QStringLiteral("ja"));
        CHECK_FALSE(QSettings().contains(key));
    }
    {
        LocaleManager persistent;
        persistent.setPersistent(true);
        persistent.setLanguage(QStringLiteral("ja"));
        CHECK(QSettings().value(key).toString() == QStringLiteral("ja"));
    }
    {
        LocaleManager restored;
        restored.setSystemUiLanguages({QStringLiteral("en-US")});
        restored.loadPreference();
        CHECK(restored.preference() == QStringLiteral("ja"));
        CHECK(restored.language() == QStringLiteral("ja"));
    }
    QSettings().remove(key);
    LocaleManager fresh;
    fresh.loadPreference();
    CHECK(fresh.preference() == QStringLiteral("system"));
}

TEST_CASE("Test harness runs in English", "[i18n][locale]") {
    CHECK(LocaleManager::instance().language() == QStringLiteral("en"));
    CHECK(QLocale().language() == QLocale::English);
}

TEST_CASE("QML: Language setting calls LocaleManager", "[qml][i18n][settings]") {
    RestoreEnglish restore;
    zinc::ui::registerQmlTypes();
    auto& manager = LocaleManager::instance();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            width: 500; height: 900
            GeneralSettingsPage { anchors.fill: parent }
            readonly property string mirrored: GeneralPreferences.uiLanguage
        }
    )", QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/LanguageSettingHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* combo = root->findChild<QObject*>(QStringLiteral("languageCombo"));
    REQUIRE(combo);
    REQUIRE(combo->property("count").toInt() == 3);
    CHECK(combo->property("currentValue").toString() == manager.preference());

    const auto selectValue = [&](const QString& value) {
        int index = -1;
        REQUIRE(QMetaObject::invokeMethod(combo, "indexOfValue", Q_RETURN_ARG(int, index), Q_ARG(QVariant, value)));
        REQUIRE(index >= 0);
        combo->setProperty("currentIndex", index);
        REQUIRE(QMetaObject::invokeMethod(combo, "activated", Q_ARG(int, index)));
    };

    selectValue(QStringLiteral("ja"));
    CHECK(manager.preference() == QStringLiteral("ja"));
    CHECK(manager.language() == QStringLiteral("ja"));
    CHECK(root->property("mirrored").toString() == QStringLiteral("ja"));

    selectValue(QStringLiteral("en"));
    CHECK(manager.preference() == QStringLiteral("en"));
    CHECK(manager.language() == QStringLiteral("en"));
    CHECK(root->property("mirrored").toString() == QStringLiteral("en"));
}

TEST_CASE("QML: dialog strings follow the UI language live", "[qml][i18n][locale]") {
    RestoreEnglish restore;
    zinc::ui::registerQmlTypes();
    auto& manager = LocaleManager::instance();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            width: 500; height: 650
            ShortcutsDialog { objectName: "target" }
        }
    )", QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/DialogLanguageHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    auto* dialog = root->findChild<QObject*>(QStringLiteral("target"));
    REQUIRE(dialog);
    const auto firstShortcut = [&] {
        return dialog->property("shortcuts").toList().value(0).toMap().value(QStringLiteral("desc")).toString();
    };
    REQUIRE(dialog->property("title").toString() == QStringLiteral("Keyboard shortcuts"));
    REQUIRE(firstShortcut() == QStringLiteral("New page"));

    manager.setLanguage(QStringLiteral("ja"));
    engine.retranslate();
    CHECK(dialog->property("title").toString() == QStringLiteral("キーボードショートカット"));
    CHECK(firstShortcut() == QStringLiteral("新しいページ"));
    CHECK(QCoreApplication::translate("SettingsDialog", "Settings") == QStringLiteral("設定"));

    manager.setLanguage(QStringLiteral("en"));
    engine.retranslate();
    CHECK(dialog->property("title").toString() == QStringLiteral("Keyboard shortcuts"));
    CHECK(firstShortcut() == QStringLiteral("New page"));
}

TEST_CASE("QML: page icons search in both English and the UI language", "[qml][i18n][locale][pageicons]") {
    RestoreEnglish restore;
    auto& manager = LocaleManager::instance();
    manager.setLanguage(QStringLiteral("ja"));
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQml
        import "qrc:/qt/qml/zinc/qml/components/PageIconCatalog.js" as Catalog
        QtObject {
            property var byName: Catalog.search("ロケット").map(i => i.icon)
            property var byKeyword: Catalog.search("発射").map(i => i.icon)
            property var byEnglish: Catalog.search("launch").map(i => i.icon)
            property string name: Catalog.iconName("🚀")
            property string page: Catalog.iconName("📄")
        }
    )", QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageIconLanguageHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    CHECK(root->property("byName").toStringList().contains(QStringLiteral("🚀")));
    CHECK(root->property("byKeyword").toStringList().contains(QStringLiteral("🚀")));
    CHECK(root->property("byEnglish").toStringList().contains(QStringLiteral("🚀")));
    CHECK(root->property("name").toString() == QStringLiteral("ロケット"));
    CHECK(root->property("page").toString() == QStringLiteral("ページ"));
    manager.setLanguage(QStringLiteral("en"));
}

TEST_CASE("English plural forms are embedded", "[i18n][locale]") {
    const auto queued = [](int count) {
        return QCoreApplication::translate(
            "WorkspaceFilesPane",
            "Copy queued for %Ln device(s) · awaiting receipt; older devices cannot confirm", nullptr, count);
    };
    CHECK(queued(1).startsWith(QStringLiteral("Copy queued for 1 device ·")));
    CHECK(queued(3).startsWith(QStringLiteral("Copy queued for 3 devices ·")));
    const auto checked = QCoreApplication::translate("WorkspaceFilesPane", "Files checked · %Ln updated", nullptr, 1500);
    CHECK(checked == QStringLiteral("Files checked · 1,500 updated"));
    CHECK(QCoreApplication::translate("PageTree", " (%Ln cursors)", nullptr, 2) == QStringLiteral(" (2 cursors)"));

    const auto history = [](const char* source, int count) {
        return QCoreApplication::translate("PageHistoryView", source, nullptr, count);
    };
    CHECK(history("%Ln grouped change(s)", 1) == QStringLiteral("1 grouped change"));
    CHECK(history("%Ln grouped change(s)", 4) == QStringLiteral("4 grouped changes"));
    CHECK(history("%Ln grouped change(s)", 1234) == QStringLiteral("1,234 grouped changes"));
    CHECK(history("Recording every 30 seconds · Keeping %Ln day(s)", 1)
          == QStringLiteral("Recording every 30 seconds · Keeping 1 day"));
    CHECK(history("Recording every 30 seconds · Keeping %Ln day(s)", 30)
          == QStringLiteral("Recording every 30 seconds · Keeping 30 days"));

    // Counts use %Ln, so they get the locale's digit grouping.
    const auto stats = [](const char* source, int count) {
        return QCoreApplication::translate("EditorStats", source, nullptr, count);
    };
    CHECK(stats("%Ln block(s)", 1) == QStringLiteral("1 block"));
    CHECK(stats("%Ln block(s)", 2) == QStringLiteral("2 blocks"));
    CHECK(stats("%Ln word(s)", 1) == QStringLiteral("1 word"));
    CHECK(stats("%Ln word(s)", 1234) == QStringLiteral("1,234 words"));
    CHECK(stats("%Ln character(s)", 1) == QStringLiteral("1 character"));
    CHECK(stats("%Ln character(s)", 0) == QStringLiteral("0 characters"));

    const auto retention = [](int count) {
        return QCoreApplication::translate("PageHistoryMenu", "Retention: %Ln day(s)…", nullptr, count);
    };
    CHECK(retention(1) == QStringLiteral("Retention: 1 day…"));
    CHECK(retention(7) == QStringLiteral("Retention: 7 days…"));
}

TEST_CASE("QML: block labels from data arrays follow the UI language live", "[qml][i18n][locale]") {
    RestoreEnglish restore;
    zinc::ui::registerQmlTypes();
    auto& manager = LocaleManager::instance();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import zinc
        import "qrc:/qt/qml/zinc/qml/components/blocks"
        TableBlock {
            width: 600; height: 300
            content: '{"rows":[["A","B"],["1","2"]]}'
        }
    )", QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/TableBlockLanguageHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());
    std::unique_ptr<QObject> table(component.create());
    REQUIRE(table);
    auto* bordersMenu = table->findChild<QObject*>(QStringLiteral("tableBordersMenu"));
    REQUIRE(bordersMenu);
    // The objectName keys on the side, not on its (translated) label.
    auto* topBorder = bordersMenu->findChild<QObject*>(QStringLiteral("tableBordersTop"));
    REQUIRE(topBorder);
    REQUIRE(topBorder->property("text").toString() == QStringLiteral("Top border"));

    manager.setLanguage(QStringLiteral("ja"));
    engine.retranslate();
    CHECK(topBorder->property("text").toString() == QStringLiteral("上の罫線"));
    CHECK(bordersMenu->property("title").toString() == QStringLiteral("セルの罫線"));

    manager.setLanguage(QStringLiteral("en"));
    engine.retranslate();
    CHECK(topBorder->property("text").toString() == QStringLiteral("Top border"));
}

TEST_CASE("QML: script helpers and stored statuses translate at display time", "[qml][i18n][locale]") {
    RestoreEnglish restore;
    zinc::ui::registerQmlTypes();
    auto& manager = LocaleManager::instance();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import zinc
        import "qrc:/qt/qml/zinc/qml/components/blocks"
        import "qrc:/qt/qml/zinc/qml/components/blocks/LinkInteraction.js" as LinkInteraction
        Item {
            property string help: LinkInteraction.hoverText("linux")
            property alias chat: chat
            ChatBlock {
                id: chat
                width: 600; height: 200
                content: '{"prompt":"Hi","status":"Sending..."}'
            }
        }
    )", QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/DisplayTimeTranslationHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    auto* chat = qvariant_cast<QObject*>(host->property("chat"));
    REQUIRE(chat);
    auto* status = chat->findChild<QObject*>(QStringLiteral("chatStatusText"));
    REQUIRE(status);
    REQUIRE(host->property("help").toString() == QStringLiteral("Ctrl+click to edit"));
    REQUIRE(status->property("text").toString() == QStringLiteral("Sending..."));

    manager.setLanguage(QStringLiteral("ja"));
    engine.retranslate();
    CHECK(host->property("help").toString() == QStringLiteral("Ctrl+クリックで編集"));
    CHECK(status->property("text").toString() == QStringLiteral("送信中..."));
    // The block keeps the English value it saves.
    CHECK(chat->property("status").toString() == QStringLiteral("Sending..."));
    // LlmController failures are saved in English too and translated for display.
    chat->setProperty("status", QStringLiteral("Prompt is empty."));
    CHECK(status->property("text").toString() == QStringLiteral("プロンプトが空です。"));
    chat->setProperty("status", QStringLiteral("Sending..."));

    manager.setLanguage(QStringLiteral("en"));
    engine.retranslate();
    CHECK(host->property("help").toString() == QStringLiteral("Ctrl+click to edit"));
    CHECK(status->property("text").toString() == QStringLiteral("Sending..."));
}

TEST_CASE("QML: slash commands show and match in both English and the UI language", "[qml][i18n][locale][slashmenu]") {
    RestoreEnglish restore;
    zinc::ui::registerQmlTypes();
    auto& manager = LocaleManager::instance();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            width: 800; height: 600; visible: false
            property alias menu: menu
            function firstMatch(filter) {
                menu.filterText = filter
                const first = menu.filteredCommands[0]
                return first ? first.type + (first.level ? first.level : "") : ""
            }
            SlashMenu { id: menu; objectName: "slashMenu" }
        }
    )", QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/SlashMenuLanguageHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    auto* menu = root->findChild<QObject*>(QStringLiteral("slashMenu"));
    REQUIRE(menu);
    const auto firstMatch = [&](const QString& filter) {
        QVariant result;
        REQUIRE(QMetaObject::invokeMethod(root.get(), "firstMatch", Q_RETURN_ARG(QVariant, result), Q_ARG(QVariant, filter)));
        return result.toString();
    };
    const auto label = [&](const QVariantMap& command) {
        QVariant result;
        REQUIRE(QMetaObject::invokeMethod(menu, "displayLabel", Q_RETURN_ARG(QVariant, result), Q_ARG(QVariant, command)));
        return result.toString();
    };
    const QVariantMap heading1{{QStringLiteral("type"), QStringLiteral("heading")},
                               {QStringLiteral("label"), QStringLiteral("Heading 1")}};

    CHECK(label(heading1) == QStringLiteral("Heading 1"));
    CHECK(firstMatch(QStringLiteral("photo")) == QStringLiteral("image"));

    manager.setLanguage(QStringLiteral("ja"));
    engine.retranslate();
    // Labels stay English in the data and are translated for display (ColumnsBlock shares the context).
    CHECK(label(heading1) == QStringLiteral("見出し1"));
    CHECK(firstMatch(QStringLiteral("見出し")) == QStringLiteral("heading1"));
    CHECK(firstMatch(QStringLiteral("みだし")) == QStringLiteral("heading1"));
    CHECK(firstMatch(QStringLiteral("表")) == QStringLiteral("table"));
    CHECK(firstMatch(QStringLiteral("ひょう")) == QStringLiteral("table"));
    // English names, types and aliases keep working in every language.
    CHECK(firstMatch(QStringLiteral("table")) == QStringLiteral("table"));
    CHECK(firstMatch(QStringLiteral("todo")) == QStringLiteral("todo"));
    CHECK(firstMatch(QStringLiteral("h2")) == QStringLiteral("heading2"));
    CHECK(firstMatch(QStringLiteral("shopping")) == QStringLiteral("recurring"));

    manager.setLanguage(QStringLiteral("en"));
    engine.retranslate();
    CHECK(label(heading1) == QStringLiteral("Heading 1"));
    CHECK(firstMatch(QStringLiteral("みだし")).isEmpty());
}

TEST_CASE("C++ error messages follow the UI language", "[i18n][locale][datastore]") {
    RestoreEnglish restore;
    LocaleManager manager;
    manager.setSystemUiLanguages({QStringLiteral("en-US")});
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    QTemporaryDir destination;
    REQUIRE(destination.isValid());
    QSignalSpy errors(&store, &zinc::ui::DataStore::error);
    const auto exportError = [&] {
        errors.clear();
        store.exportNotebooks({}, QUrl::fromLocalFile(destination.path()), QStringLiteral("docx"));
        return errors.isEmpty() ? QString() : errors.takeLast().at(0).toString();
    };

    manager.setLanguage(QStringLiteral("en"));
    CHECK(exportError() == QStringLiteral("Export failed: unsupported format"));
    manager.setLanguage(QStringLiteral("ja"));
    CHECK(exportError() == QStringLiteral("エクスポートに失敗しました: 対応していない形式です"));
    manager.setLanguage(QStringLiteral("en"));
    CHECK(exportError() == QStringLiteral("Export failed: unsupported format"));
}

TEST_CASE("QML: Files pane picks copy statuses by kind and not by their text", "[qml][i18n][locale]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import zinc
        import "qrc:/qt/qml/zinc/qml/components"
        Item {
            property alias pane: pane
            property alias sync: sync
            QtObject {
                id: sync
                property bool syncing: true
                signal documentCopyStatus(string documentId, string message, string kind)
            }
            WorkspaceFilesPane { id: pane; syncController: sync }
        }
    )", QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/CopyStatusKindHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    auto* pane = qvariant_cast<QObject*>(host->property("pane"));
    auto* sync = qvariant_cast<QObject*>(host->property("sync"));
    REQUIRE(pane);
    REQUIRE(sync);
    const auto status = [&](const QString& documentId, const QString& message, const QString& kind) {
        REQUIRE(QMetaObject::invokeMethod(sync, "documentCopyStatus", Q_ARG(QString, documentId),
                                          Q_ARG(QString, message), Q_ARG(QString, kind)));
        return pane->property("refreshSummary").toString();
    };

    // Incoming copies are shown whatever language their text is in.
    CHECK(status(QStringLiteral("doc-in"), QStringLiteral("コピーを受信中 · 50%"), QStringLiteral("incoming"))
          == QStringLiteral("コピーを受信中 · 50%"));
    // Outgoing statuses only show for the document this pane sent.
    CHECK(status(QStringLiteral("doc-other"), QStringLiteral("Receiving copy · 10%"), QStringLiteral("outgoing"))
          == QStringLiteral("コピーを受信中 · 50%"));
    pane->setProperty("sentDocumentId", QStringLiteral("doc-sent"));
    CHECK(status(QStringLiteral("doc-sent"), QStringLiteral("Copy received · device x"), QStringLiteral("outgoing"))
          == QStringLiteral("Copy received · device x"));
}

TEST_CASE("PageTreeModel section labels follow the UI language live", "[i18n][locale][pagetree]") {
    RestoreEnglish restore;
    auto& manager = LocaleManager::instance();
    manager.setLanguage(QStringLiteral("en"));
    zinc::ui::PageTreeModel model;
    const QVariantMap incoming{
        {QStringLiteral("pageId"), QStringLiteral("from-alice")}, {QStringLiteral("title"), QStringLiteral("Recipes")},
        {QStringLiteral("isShared"), true}, {QStringLiteral("isIncomingSharedPage"), true},
        {QStringLiteral("shareOwnerContactId"), QStringLiteral("alice-id")}, {QStringLiteral("shareOwnerName"), QStringLiteral("Alice")},
        {QStringLiteral("sourcePageId"), QStringLiteral("alice-source")}};
    const QVariantMap local{{QStringLiteral("pageId"), QStringLiteral("mine")}, {QStringLiteral("title"), QStringLiteral("Mine")}};
    const QVariantMap grant{{QStringLiteral("kind"), QStringLiteral("page")}, {QStringLiteral("id"), QStringLiteral("mine")},
        {QStringLiteral("contactId"), QStringLiteral("bob-id")}, {QStringLiteral("displayName"), QStringLiteral("Bob")}};
    model.rebuild({incoming, local}, {}, {}, QStringLiteral("alphabetical"), {}, {grant});
    const auto titles = [&] {
        QStringList result;
        for (int i = 0; i < model.count(); ++i) {
            const auto row = model.get(i);
            // Section, contact and notebook rows; page rows and page references carry user titles.
            static const QStringList groupKinds{QStringLiteral("shared-root"), QStringLiteral("shared-direction"),
                                                QStringLiteral("shared-user")};
            if (groupKinds.contains(row.value(QStringLiteral("kind")).toString()))
                result.append(row.value(QStringLiteral("title")).toString());
        }
        return result;
    };
    REQUIRE(titles() == QStringList{QStringLiteral("Shared"), QStringLiteral("Shared with me"), QStringLiteral("Alice"),
                                    QStringLiteral("Shared by me"), QStringLiteral("Bob")});
    QSignalSpy changed(&model, &QAbstractItemModel::dataChanged);

    manager.setLanguage(QStringLiteral("ja"));
    CHECK(titles() == QStringList{QStringLiteral("共有"), QStringLiteral("自分と共有"), QStringLiteral("Alice"),
                                  QStringLiteral("自分が共有"), QStringLiteral("Bob")});
    CHECK_FALSE(changed.isEmpty());

    manager.setLanguage(QStringLiteral("en"));
    CHECK(titles() == QStringList{QStringLiteral("Shared"), QStringLiteral("Shared with me"), QStringLiteral("Alice"),
                                  QStringLiteral("Shared by me"), QStringLiteral("Bob")});
}

TEST_CASE("QML: stored placeholders stay English and show in the UI language", "[qml][i18n][locale][placeholders]") {
    RestoreEnglish restore;
    zinc::ui::registerQmlTypes();
    auto& manager = LocaleManager::instance();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import "qrc:/qt/qml/zinc/qml/components/Placeholders.js" as Placeholders
        import "qrc:/qt/qml/zinc/qml/components/blocks/RecurringList.js" as RecurringList
        QtObject {
            property string page: Placeholders.pageTitle("Untitled")
            property string emptyPage: Placeholders.pageTitle("")
            property string realPage: Placeholders.pageTitle("Plans")
            property string editable: Placeholders.editablePageTitle("Untitled")
            property string notebook: Placeholders.notebookName("Untitled Notebook")
            property string device: Placeholders.deviceName("Other device")
            property string unknownDevice: Placeholders.deviceName("Unknown device")
            property string realDevice: Placeholders.deviceName("Laptop")
            property string progress: RecurringList.displayProgressLabel(RecurringList.parse("{}").progressLabel)
            function seeds() {
                return JSON.stringify({
                    board: Placeholders.kanbanBoard(),
                    column: Placeholders.kanbanColumnTitle(),
                    list: Placeholders.recurringListColumns(),
                    added: Placeholders.recurringListColumnName(3)
                })
            }
            function storedProgress() {
                return RecurringList.serialize(RecurringList.parse("{}"))
            }
        }
    )", QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PlaceholdersHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    const auto call = [&](const char* name) {
        QVariant result;
        REQUIRE(QMetaObject::invokeMethod(host.get(), name, Q_RETURN_ARG(QVariant, result)));
        return result.toString();
    };

    CHECK(host->property("page").toString() == QStringLiteral("Untitled"));
    CHECK(host->property("editable").toString().isEmpty());
    CHECK(host->property("device").toString() == QStringLiteral("Other device"));
    CHECK(call("seeds") == QStringLiteral(
        R"({"board":[{"title":"To Do","cards":["Plan project"]},{"title":"Doing","cards":[]},{"title":"Done","cards":[]}],)"
        R"("column":"New","list":["Item","Qty"],"added":"Column 3"})"));

    manager.setLanguage(QStringLiteral("ja"));
    engine.retranslate();
    CHECK(host->property("page").toString() == QStringLiteral("無題"));
    CHECK(host->property("emptyPage").toString() == QStringLiteral("無題"));
    CHECK(host->property("realPage").toString() == QStringLiteral("Plans"));
    CHECK(host->property("editable").toString().isEmpty());
    CHECK(host->property("notebook").toString() == QStringLiteral("無題のノートブック"));
    CHECK(host->property("device").toString() == QStringLiteral("他のデバイス"));
    CHECK(host->property("unknownDevice").toString() == QStringLiteral("不明なデバイス"));
    CHECK(host->property("realDevice").toString() == QStringLiteral("Laptop"));
    CHECK(host->property("progress").toString() == QStringLiteral("件残り"));
    // Seed text for new content is created in the UI language.
    CHECK(call("seeds") == QStringLiteral(
        R"({"board":[{"title":"未着手","cards":["プロジェクトを計画する"]},{"title":"進行中","cards":[]},{"title":"完了","cards":[]}],)"
        R"("column":"新規","list":["項目","数量"],"added":"列 3"})"));
    // The default progress label is still not saved.
    CHECK(call("storedProgress") == QStringLiteral(R"({"columns":["項目","数量"],"items":[]})"));

    manager.setLanguage(QStringLiteral("en"));
    engine.retranslate();
    CHECK(host->property("page").toString() == QStringLiteral("Untitled"));
    CHECK(host->property("progress").toString() == QStringLiteral("to get"));
}

TEST_CASE("A Japanese UI stores placeholders and Markdown in English", "[i18n][locale][datastore][placeholders]") {
    RestoreEnglish restore;
    LocaleManager manager;
    manager.setSystemUiLanguages({QStringLiteral("en-US")});
    manager.setLanguage(QStringLiteral("ja"));
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());

    const auto pageId = store.createPage(QString(), QString(), QString(), 0, 0);
    REQUIRE_FALSE(pageId.isEmpty());
    CHECK(store.getPage(pageId).value(QStringLiteral("title")).toString() == QStringLiteral("Untitled"));

    const auto notebookId = store.createNotebook(QString());
    REQUIRE_FALSE(notebookId.isEmpty());
    QString notebookName;
    for (const auto& value : store.getAllNotebooks()) {
        const auto notebook = value.toMap();
        if (notebook.value(QStringLiteral("notebookId")).toString() == notebookId)
            notebookName = notebook.value(QStringLiteral("name")).toString();
    }
    CHECK(notebookName == QStringLiteral("Untitled Notebook"));

    // An empty Kanban block serializes with the English default board.
    zinc::ui::MarkdownBlocks blocks;
    const auto markdown = blocks.serialize({QVariantMap{{QStringLiteral("blockType"), QStringLiteral("kanban")},
                                                        {QStringLiteral("content"), QString()}}});
    CHECK(markdown.contains(QStringLiteral("\"To Do\"")));
    CHECK_FALSE(markdown.contains(QStringLiteral("未着手")));
    manager.setLanguage(QStringLiteral("en"));
}

TEST_CASE("QML: an untitled page shows the translated placeholder and keeps its stored title", "[qml][i18n][locale][placeholders]") {
    RestoreEnglish restore;
    zinc::ui::registerQmlTypes();
    auto& manager = LocaleManager::instance();
    manager.setLanguage(QStringLiteral("ja"));
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import zinc
        Item {
            width: 600; height: 400
            property alias editor: editor
            property int titleEdits: 0
            BlockEditor {
                id: editor
                anchors.fill: parent
                pageTitle: "Untitled"
                onTitleEdited: function(t) { titleEdits++ }
            }
        }
    )", QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/UntitledTitleHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    auto* editor = qvariant_cast<QObject*>(host->property("editor"));
    REQUIRE(editor);
    auto* title = editor->findChild<QObject*>(QStringLiteral("titleInput"));
    REQUIRE(title);
    CHECK(title->property("text").toString().isEmpty());
    QStringList placeholders;
    for (auto* child : title->children())
        if (child->property("text").isValid()) placeholders << child->property("text").toString();
    CHECK(placeholders.contains(QStringLiteral("無題")));
    CHECK(host->property("titleEdits").toInt() == 0);
    CHECK(editor->property("pageTitle").toString() == QStringLiteral("Untitled"));
    manager.setLanguage(QStringLiteral("en"));
    engine.retranslate();
}

TEST_CASE("startupLanguagePreference: ZINC_UI_LANGUAGE overrides the stored setting", "[i18n][locale]") {
    CHECK(startupLanguagePreference(QString(), QStringLiteral("ja")) == QStringLiteral("ja"));
    CHECK(startupLanguagePreference(QStringLiteral(" "), QStringLiteral("system")) == QStringLiteral("system"));
    CHECK(startupLanguagePreference(QStringLiteral("en"), QStringLiteral("ja")) == QStringLiteral("en"));
    CHECK(startupLanguagePreference(QStringLiteral(" en \n"), QStringLiteral("ja")) == QStringLiteral("en"));
}
