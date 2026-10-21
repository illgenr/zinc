#include <catch2/catch_test_macros.hpp>

#include <QDir>
#include <QFile>
#include <QLocale>
#include <QRegularExpression>
#include <QString>

#include "ui/DataStore.hpp"
#include "ui/LocaleManager.hpp"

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
    }
}
