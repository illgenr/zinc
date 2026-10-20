#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QFile>
#include <QLocale>
#include <QSettings>
#include <QSignalSpy>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QTest>
#include <memory>

#include "ui/LocaleManager.hpp"
#include "ui/qml_types.hpp"

using zinc::ui::LocaleManager;
using zinc::ui::resolveLanguage;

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
            property string untranslated: Catalog.iconName("📄")
        }
    )", QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageIconLanguageHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    CHECK(root->property("byName").toStringList().contains(QStringLiteral("🚀")));
    CHECK(root->property("byKeyword").toStringList().contains(QStringLiteral("🚀")));
    CHECK(root->property("byEnglish").toStringList().contains(QStringLiteral("🚀")));
    CHECK(root->property("name").toString() == QStringLiteral("ロケット"));
    // Untranslated entries fall back to the English name.
    CHECK(root->property("untranslated").toString() == QStringLiteral("Page"));
    manager.setLanguage(QStringLiteral("en"));
}

TEST_CASE("English plural forms are embedded", "[i18n][locale]") {
    const auto queued = [](int count) {
        return QCoreApplication::translate(
            "WorkspaceFilesPane",
            "Copy queued for %n device(s) · awaiting receipt; older devices cannot confirm", nullptr, count);
    };
    CHECK(queued(1).startsWith(QStringLiteral("Copy queued for 1 device ·")));
    CHECK(queued(3).startsWith(QStringLiteral("Copy queued for 3 devices ·")));

    const auto history = [](const char* source, int count) {
        return QCoreApplication::translate("PageHistoryView", source, nullptr, count);
    };
    CHECK(history("%n grouped change(s)", 1) == QStringLiteral("1 grouped change"));
    CHECK(history("%n grouped change(s)", 4) == QStringLiteral("4 grouped changes"));
    CHECK(history("Recording every 30 seconds · Keeping %n day(s)", 1)
          == QStringLiteral("Recording every 30 seconds · Keeping 1 day"));
    CHECK(history("Recording every 30 seconds · Keeping %n day(s)", 30)
          == QStringLiteral("Recording every 30 seconds · Keeping 30 days"));

    // Editor statistics use %Ln, so counts get the locale's digit grouping.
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
