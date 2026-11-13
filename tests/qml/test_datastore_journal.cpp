#include <catch2/catch_test_macros.hpp>

#include <QSignalSpy>
#include <QVariantList>
#include <QVariantMap>

#include "ui/DataStore.hpp"
#include "ui/Journal.hpp"

using zinc::ui::DataStore;
namespace journal = zinc::ui::journal;

namespace {

void resetStore(DataStore& store) {
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());
    store.setJournalPathPattern(QString());
}

QString parentOf(DataStore& store, const QString& pageId) {
    return store.getPage(pageId).value("parentId").toString();
}

QString titleOf(DataStore& store, const QString& pageId) {
    return store.getPage(pageId).value("title").toString();
}

QStringList itemTexts(const QVariantMap& entries, const QString& kind = {}) {
    QStringList out;
    for (const auto& value : entries.value("items").toList()) {
        const auto item = value.toMap();
        if (kind.isEmpty() || item.value("kind").toString() == kind) {
            out << item.value("date").toString() + " " + item.value("text").toString();
        }
    }
    return out;
}

} // namespace

TEST_CASE("DataStore journal: the path pattern setting", "[datastore][journal]") {
    DataStore store;
    resetStore(store);
    CHECK(store.journalPathPattern() == journal::defaultPathPattern());
    CHECK(store.defaultJournalPathPattern() == journal::defaultPathPattern());

    QSignalSpy changed(&store, &DataStore::journalPathPatternChanged);
    store.setJournalPathPattern(QStringLiteral(" Diary/%yyyy/%date "));
    CHECK(store.journalPathPattern() == QStringLiteral("Diary/%yyyy/%date"));
    CHECK(changed.count() == 1);
    store.setJournalPathPattern(QStringLiteral("Diary/%yyyy/%date"));
    CHECK(changed.count() == 1);
    store.setJournalPathPattern(QStringLiteral("  "));
    CHECK(store.journalPathPattern() == journal::defaultPathPattern());
    CHECK(changed.count() == 2);
}

TEST_CASE("DataStore journal: ensureDailyPage creates the day and its parents once", "[datastore][journal]") {
    DataStore store;
    resetStore(store);
    QSignalSpy pagesChanged(&store, &DataStore::pagesChanged);

    CHECK(store.dailyPageId(QStringLiteral("2026-10-27")).isEmpty());
    const auto day = store.ensureDailyPage(QStringLiteral("2026-10-27"));
    REQUIRE_FALSE(day.isEmpty());
    CHECK(pagesChanged.count() == 1);
    CHECK(store.dailyPageId(QStringLiteral("2026-10-27")) == day);
    CHECK(store.ensureDailyPage(QStringLiteral("2026-10-27")) == day);
    CHECK(pagesChanged.count() == 1);

    const auto week = parentOf(store, day);
    const auto year = parentOf(store, week);
    const auto root = parentOf(store, year);
    CHECK(titleOf(store, day) == QStringLiteral("2026-10-27"));
    CHECK(titleOf(store, week) == QStringLiteral("2026 Week 44"));
    CHECK(titleOf(store, year) == QStringLiteral("2026"));
    CHECK(titleOf(store, root) == QStringLiteral("Journal"));
    CHECK(parentOf(store, root).isEmpty());
    CHECK(store.getPage(root).value("notebookId").toString() == store.defaultNotebookId());
    CHECK(store.getPage(year).value("notebookId").toString() == store.defaultNotebookId());
    CHECK(store.getPage(day).value("depth").toInt() == store.getPage(week).value("depth").toInt() + 1);

    // Every device derives the same ids, so offline creation does not duplicate pages.
    CHECK(root == journal::stablePageId(journal::rootParentKey(store.defaultNotebookId()), QStringLiteral("Journal")));
    CHECK(day == journal::stablePageId(week, QStringLiteral("2026-10-27")));

    CHECK(store.getPage(day).value("icon").toString() == QStringLiteral("📅"));
    CHECK(store.getPage(week).value("icon").toString() == QStringLiteral("🗓️"));
    CHECK(store.getPageContentMarkdown(day).isEmpty());
    CHECK(store.getPageContentMarkdown(week) == journal::periodPageMarkdown(journal::Period::Week, QDate(2026, 10, 27)));
    CHECK(store.getPageContentMarkdown(year) == journal::periodPageMarkdown(journal::Period::Year, QDate(2026, 10, 27)));
    CHECK(store.getPageContentMarkdown(root).isEmpty());

    const auto nextDay = store.ensureDailyPage(QStringLiteral("2026-10-28"));
    CHECK(parentOf(store, nextDay) == week);
}

TEST_CASE("DataStore journal: existing pages are found by title", "[datastore][journal]") {
    DataStore store;
    resetStore(store);
    const auto notebook = store.defaultNotebookId();
    const auto root = store.createPage(QStringLiteral("Journal"), QString(), notebook, 1, 100);
    const auto year = store.createPage(QStringLiteral("2026"), root, notebook, 2, 101);
    const auto week = store.createPage(QStringLiteral("2026 Week 44"), year, notebook, 3, 102);
    const auto day = store.createPage(QStringLiteral("2026-10-27"), week, notebook, 4, 103);

    CHECK(store.dailyPageId(QStringLiteral("2026-10-27")) == day);
    CHECK(store.ensureDailyPage(QStringLiteral("2026-10-27")) == day);
    const auto other = store.ensureDailyPage(QStringLiteral("2026-10-29"));
    CHECK(parentOf(store, other) == week);
    CHECK(store.getPage(other).value("sortOrder").toInt() > 103);
}

TEST_CASE("DataStore journal: a deleted day page comes back with its id", "[datastore][journal]") {
    DataStore store;
    resetStore(store);
    const auto day = store.ensureDailyPage(QStringLiteral("2026-10-27"));
    store.deletePage(day);
    CHECK(store.dailyPageId(QStringLiteral("2026-10-27")).isEmpty());
    CHECK(store.ensureDailyPage(QStringLiteral("2026-10-27")) == day);
    for (const auto& deleted : store.getDeletedPagesForSync()) {
        CHECK(deleted.toMap().value("pageId").toString() != day);
    }
}

TEST_CASE("DataStore journal: invalid dates create nothing", "[datastore][journal]") {
    DataStore store;
    resetStore(store);
    const auto before = store.getAllPages().size();
    CHECK(store.ensureDailyPage(QStringLiteral("2026-02-30")).isEmpty());
    CHECK(store.ensureDailyPage(QStringLiteral("today")).isEmpty());
    CHECK_FALSE(store.appendDailyItem(QStringLiteral(""), QStringLiteral("x")));
    CHECK(store.getAllPages().size() == before);
}

TEST_CASE("DataStore journal: appendDailyItem adds bullets to the day page", "[datastore][journal]") {
    DataStore store;
    resetStore(store);
    CHECK(store.appendDailyItem(QStringLiteral("2026-10-27"), QStringLiteral("Dentist")));
    CHECK(store.appendDailyItem(QStringLiteral("2026-10-27"), QStringLiteral("Gym")));
    CHECK_FALSE(store.appendDailyItem(QStringLiteral("2026-10-27"), QStringLiteral("  ")));
    const auto day = store.dailyPageId(QStringLiteral("2026-10-27"));
    CHECK(store.getPageContentMarkdown(day) == QStringLiteral("- Dentist\n- Gym\n"));
}

TEST_CASE("DataStore journal: journalEntries gathers day pages and dated lines", "[datastore][journal]") {
    DataStore store;
    resetStore(store);
    const auto day = store.ensureDailyPage(QStringLiteral("2026-10-27"));
    REQUIRE(store.savePageContentMarkdown(day, QStringLiteral(
        "Slept well. Prose is not an item.\n\n- Dentist\n- [ ] Pay rent\n- Plan trip 2026-10-30\n")));

    const auto notebook = store.defaultNotebookId();
    const auto health = store.createPage(QStringLiteral("Health"), QString(), notebook, 1, 200);
    const auto checkup = store.createPage(QStringLiteral("Checkup"), health, notebook, 2, 201);
    REQUIRE(store.savePageContentMarkdown(checkup, QStringLiteral(
        "- [x] Blood test 2026-10-28 09:30\n- Results 2026-11-20\n")));
    const auto lawyer = store.createPage(QStringLiteral("Brandon Hoffman"), QString(), notebook, 1, 300);
    REQUIRE(store.savePageContentMarkdown(lawyer, QStringLiteral("2026-10-29\n")));

    const auto all = store.journalEntries(QStringLiteral("2026-10-26"), QStringLiteral("2026-11-01"));
    CHECK(all.value("pages").toMap() == QVariantMap{{QStringLiteral("2026-10-27"), day}});
    CHECK(itemTexts(all, "daily") == QStringList{"2026-10-27 Dentist", "2026-10-27 Pay rent",
                                                 "2026-10-27 Plan trip 2026-10-30"});
    // Sorted by date; a day's own page comes first.
    CHECK(itemTexts(all, "reference") == QStringList{"2026-10-28 09:30 Blood test", "2026-10-29 Brandon Hoffman",
                                                     "2026-10-30 Plan trip"});

    const auto items = all.value("items").toList();
    const auto rent = items.at(1).toMap();
    CHECK(rent.value("todo").toBool());
    CHECK_FALSE(rent.value("checked").toBool());
    CHECK(rent.value("pageId").toString() == day);
    const auto blood = items.at(3).toMap();
    CHECK(blood.value("checked").toBool());
    CHECK(blood.value("pageId").toString() == checkup);
    CHECK(blood.value("pageTitle").toString() == QStringLiteral("Checkup"));
    CHECK(blood.value("blockIndex").toInt() == 0);

    const auto scoped = store.journalEntries(QStringLiteral("2026-10-26"), QStringLiteral("2026-11-01"), health);
    CHECK(itemTexts(scoped) == QStringList{"2026-10-28 09:30 Blood test"});
    CHECK(scoped.value("pages").toMap().value("2026-10-27").toString() == day);

    CHECK(store.journalEntries(QStringLiteral("2026-11-01"), QStringLiteral("2026-10-26")).value("items").toList().isEmpty());
    CHECK(store.journalEntries(QStringLiteral("bad"), QStringLiteral("2026-11-01")).value("items").toList().isEmpty());
}

TEST_CASE("DataStore journal: journalPathTitles previews a pattern", "[datastore][journal]") {
    DataStore store;
    resetStore(store);
    CHECK(store.journalPathTitles(QStringLiteral("Diary/%yyyy/%mmmm"), QStringLiteral("2026-10-27"))
          == QStringList{"Diary", "2026", "October", "2026-10-27"});
    CHECK(store.journalPathTitles(QString(), QStringLiteral("2026-10-27"))
          == QStringList{"Journal", "2026", "2026 Week 44", "2026-10-27"});
    CHECK(store.journalPathTitles(QStringLiteral("Diary"), QStringLiteral("nope")).isEmpty());
}

TEST_CASE("DataStore journal: the built-in template variable reference adds no calendar items", "[datastore][journal]") {
    DataStore store;
    resetStore(store);
    const auto reference = QStringLiteral("default-template-variables");
    // Its example column holds dates, e.g. `%date` | Today's date | 2026-11-03.
    REQUIRE(store.getPageContentMarkdown(reference).contains(QStringLiteral("2026-11-03")));

    const auto entries = store.journalEntries(QStringLiteral("2026-11-01"), QStringLiteral("2026-11-07"));
    for (const auto& value : entries.value("items").toList()) {
        CHECK(value.toMap().value("pageId").toString() != reference);
    }
}
