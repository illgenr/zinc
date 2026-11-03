#include <catch2/catch_test_macros.hpp>

#include <QDir>
#include <QFile>
#include <QLocale>
#include <QRegularExpression>
#include <QString>

#include "ui/DataStore.hpp"
#include "ui/LocaleManager.hpp"
#include "ui/TemplateMacros.hpp"

namespace {

constexpr auto kDefaultGettingStartedId = "default-getting-started";
constexpr auto kDefaultProjectsId = "default-projects";
constexpr auto kDefaultWorkProjectId = "default-work-project";
constexpr auto kDefaultPersonalId = "default-personal";

QString readResourceText(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    const auto bytes = file.readAll();
    return QString::fromUtf8(bytes);
}

} // namespace

TEST_CASE("DataStore: seedDefaultPages loads markdown from default_pages resources", "[qml][datastore]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    struct Expected {
        const char* id;
        const char* resourcePath;
    };

    static constexpr Expected expectedPages[] = {
        {kDefaultGettingStartedId, ":/zinc/default_pages/My_Notebook/Getting_Started.md"},
        {kDefaultProjectsId, ":/zinc/default_pages/My_Notebook/Projects.md"},
        {kDefaultWorkProjectId, ":/zinc/default_pages/My_Notebook/Work_Project.md"},
        {kDefaultPersonalId, ":/zinc/default_pages/My_Notebook/Personal.md"},
    };

    for (const auto& expected : expectedPages) {
        const auto expectedBody = readResourceText(QString::fromLatin1(expected.resourcePath));
        REQUIRE_FALSE(expectedBody.isNull());

        const auto page = store.getPage(QString::fromLatin1(expected.id));
        REQUIRE(page.value("pageId").toString() == QString::fromLatin1(expected.id));
        REQUIRE(page.value("contentMarkdown").toString() == expectedBody);
    }
}

namespace {

// Tests run in English; switch back whatever a test chose.
struct RestoreEnglishUi {
    ~RestoreEnglishUi() {
        zinc::ui::LocaleManager::instance().setLanguage(QStringLiteral("en"));
        QLocale::setDefault(QLocale(QLocale::English, QLocale::UnitedStates));
    }
};

QString notebookName(zinc::ui::DataStore& store, const QString& notebookId) {
    for (const auto& entry : store.getAllNotebooks()) {
        const auto notebook = entry.toMap();
        if (notebook.value(QStringLiteral("notebookId")).toString() == notebookId) {
            return notebook.value(QStringLiteral("name")).toString();
        }
    }
    return {};
}

} // namespace

TEST_CASE("DataStore: default pages are seeded in the UI language", "[qml][datastore][i18n]") {
    RestoreEnglishUi restore;
    auto& manager = zinc::ui::LocaleManager::instance();

    struct Expected {
        const char* id;
        const char* fileName;
        const char* englishTitle;
        const char* japaneseTitle;
    };
    static constexpr Expected expectedPages[] = {
        {kDefaultGettingStartedId, "Getting_Started.md", "Getting Started", "はじめに"},
        {kDefaultProjectsId, "Projects.md", "Projects", "プロジェクト"},
        {kDefaultWorkProjectId, "Work_Project.md", "Work Project", "仕事のプロジェクト"},
        {kDefaultPersonalId, "Personal.md", "Personal", "個人"},
    };

    manager.setLanguage(QStringLiteral("ja"));
    {
        zinc::ui::DataStore store;
        REQUIRE(store.initialize());
        REQUIRE(store.resetDatabase());
        for (const auto& expected : expectedPages) {
            const auto body = readResourceText(
                QStringLiteral(":/zinc/default_pages/ja/My_Notebook/") + QString::fromLatin1(expected.fileName));
            const auto page = store.getPage(QString::fromLatin1(expected.id));
            CHECK(page.value("title").toString() == QString::fromUtf8(expected.japaneseTitle));
            CHECK(page.value("contentMarkdown").toString() == body);
        }
        CHECK(readResourceText(QStringLiteral(":/zinc/default_pages/ja/My_Notebook/Getting_Started.md"))
                  .contains(QString::fromUtf8("ようこそ")));
        CHECK(notebookName(store, store.defaultNotebookId()) == QString::fromUtf8("マイノートブック"));
        const auto reference = store.getPage(QStringLiteral("default-template-variables"));
        CHECK(reference.value("title").toString() == QString::fromUtf8("テンプレート変数"));
        CHECK(reference.value("contentMarkdown").toString() ==
              readResourceText(QStringLiteral(":/zinc/default_pages/ja/Templates/Template_Variables.md")));
    }

    manager.setLanguage(QStringLiteral("en"));
    {
        zinc::ui::DataStore store;
        REQUIRE(store.initialize());
        REQUIRE(store.resetDatabase());
        for (const auto& expected : expectedPages) {
            const auto body = readResourceText(
                QStringLiteral(":/zinc/default_pages/My_Notebook/") + QString::fromLatin1(expected.fileName));
            const auto page = store.getPage(QString::fromLatin1(expected.id));
            CHECK(page.value("title").toString() == QString::fromLatin1(expected.englishTitle));
            CHECK(page.value("contentMarkdown").toString() == body);
        }
        CHECK(notebookName(store, store.defaultNotebookId()) == QStringLiteral("My Notebook"));
    }
}

TEST_CASE("DataStore: every default page set has the English page files", "[qml][datastore][i18n]") {
    const auto english = QDir(QStringLiteral(":/zinc/default_pages/My_Notebook")).entryList(QDir::Files, QDir::Name);
    REQUIRE(english.size() == 4);
    const auto languages = QDir(QStringLiteral(":/zinc/default_pages"))
                               .entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)
                               .filter(QRegularExpression(QStringLiteral("^[a-z]{2}(_[A-Z]{2})?$")));
    REQUIRE(languages.contains(QStringLiteral("ja")));
    for (const auto& language : languages) {
        INFO(language.toStdString());
        CHECK(QDir(QStringLiteral(":/zinc/default_pages/%1/My_Notebook").arg(language)).entryList(QDir::Files, QDir::Name)
              == english);
        CHECK(QDir(QStringLiteral(":/zinc/default_pages/%1/Templates").arg(language)).entryList(QDir::Files, QDir::Name)
              == QDir(QStringLiteral(":/zinc/default_pages/Templates")).entryList(QDir::Files, QDir::Name));
    }
}

namespace {

constexpr auto kTemplateVariablesId = "default-template-variables";

QString notebookIdNamed(zinc::ui::DataStore& store, const QString& name) {
    for (const auto& entry : store.getAllNotebooks()) {
        const auto notebook = entry.toMap();
        if (notebook.value(QStringLiteral("name")).toString() == name) {
            return notebook.value(QStringLiteral("notebookId")).toString();
        }
    }
    return {};
}

} // namespace

TEST_CASE("DataStore: a new workspace has a Templates notebook with the template variable reference",
          "[qml][datastore][template]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    // PageTree finds templates by this (untranslated) notebook name.
    const auto templatesId = notebookIdNamed(store, QStringLiteral("Templates"));
    REQUIRE_FALSE(templatesId.isEmpty());

    const auto page = store.getPage(QString::fromLatin1(kTemplateVariablesId));
    REQUIRE(page.value(QStringLiteral("notebookId")).toString() == templatesId);
    REQUIRE(page.value(QStringLiteral("parentId")).toString().isEmpty());
    CHECK(page.value(QStringLiteral("title")).toString() == QStringLiteral("Template Variables"));
    CHECK(page.value(QStringLiteral("isReadOnly")).toBool());
    CHECK(page.value(QStringLiteral("isBuiltIn")).toBool());
    CHECK(page.value(QStringLiteral("contentMarkdown")).toString() ==
          readResourceText(QStringLiteral(":/zinc/default_pages/Templates/Template_Variables.md")));

    bool listedAsBuiltIn = false;
    for (const auto& entry : store.getPagesForNotebook(templatesId)) {
        const auto row = entry.toMap();
        if (row.value(QStringLiteral("pageId")).toString() == QString::fromLatin1(kTemplateVariablesId)) {
            listedAsBuiltIn = row.value(QStringLiteral("isBuiltIn")).toBool();
        }
    }
    CHECK(listedAsBuiltIn);
}

TEST_CASE("DataStore: the template variable reference cannot be modified", "[qml][datastore][template]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());
    const auto id = QString::fromLatin1(kTemplateVariablesId);
    const auto before = store.getPage(id);
    REQUIRE_FALSE(before.isEmpty());

    CHECK_FALSE(store.savePageContentMarkdown(id, QStringLiteral("changed")));
    CHECK_FALSE(store.renamePage(id, QStringLiteral("Renamed")));
    store.setPageIcon(id, QStringLiteral("🧭"));
    store.saveBlocksForPage(id, QVariantList{QVariantMap{{"blockId", "b"}, {"blockType", "paragraph"}, {"content", "x"}}});
    store.deletePage(id);

    // A tree save that leaves the page out (or moves and renames it) must not touch it either.
    auto moved = before;
    moved.insert(QStringLiteral("title"), QStringLiteral("Moved"));
    moved.insert(QStringLiteral("parentId"), QStringLiteral("default-projects"));
    store.saveAllPages(QVariantList{moved});
    store.saveAllPages(QVariantList{});

    const auto after = store.getPage(id);
    CHECK(after.value(QStringLiteral("title")).toString() == before.value(QStringLiteral("title")).toString());
    CHECK(after.value(QStringLiteral("icon")).toString() == before.value(QStringLiteral("icon")).toString());
    CHECK(after.value(QStringLiteral("parentId")).toString().isEmpty());
    CHECK(after.value(QStringLiteral("contentMarkdown")).toString() ==
          before.value(QStringLiteral("contentMarkdown")).toString());
    CHECK(store.getBlocksForPage(id).isEmpty());
}

TEST_CASE("DataStore: the template variable reference documents every macro", "[qml][datastore][template][i18n]") {
    for (const auto& folder : {QStringLiteral(":/zinc/default_pages/Templates/"),
                               QStringLiteral(":/zinc/default_pages/ja/Templates/")}) {
        const auto body = readResourceText(folder + QStringLiteral("Template_Variables.md"));
        INFO(folder.toStdString());
        REQUIRE_FALSE(body.isEmpty());
        for (const auto& name : zinc::ui::templateMacroNames()) {
            INFO(name.toStdString());
            CHECK(body.contains(QStringLiteral("`%") + name + QLatin1Char('`')));
        }
    }
}
