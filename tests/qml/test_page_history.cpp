#include <catch2/catch_test_macros.hpp>
#include <QDateTime>
#include <QSettings>
#include <QSqlQuery>
#include <QSqlError>
#include "ui/DataStore.hpp"

namespace {
struct RestoreHistoryDefault {
    QSettings settings;
    QVariant previous = settings.value("history/default_days");
    ~RestoreHistoryDefault() {
        if (previous.isValid()) settings.setValue("history/default_days", previous);
        else settings.remove("history/default_days");
    }
};
void sql(const QString& text) {
    QSqlQuery query(QSqlDatabase::database("zinc_datastore"));
    INFO(query.lastError().text().toStdString());
    REQUIRE(query.exec(text));
}
int scalar(const QString& text) {
    QSqlQuery query(QSqlDatabase::database("zinc_datastore"));
    REQUIRE(query.exec(text));
    REQUIRE(query.next());
    return query.value(0).toInt();
}
void retention(zinc::ui::DataStore& store, const QString& page, int days) {
    REQUIRE(QMetaObject::invokeMethod(&store, "setPageHistoryDays", Q_ARG(QString, page), Q_ARG(int, days)));
}
int effective(zinc::ui::DataStore& store, const QString& page) {
    int result = -1;
    REQUIRE(QMetaObject::invokeMethod(&store, "pageHistoryDays", Q_RETURN_ARG(int, result), Q_ARG(QString, page)));
    return result;
}
void capture(zinc::ui::DataStore& store) {
    REQUIRE(QMetaObject::invokeMethod(&store, "capturePageHistory"));
}
QVariantList history(zinc::ui::DataStore& store, const QString& page) {
    QVariantList result;
    REQUIRE(QMetaObject::invokeMethod(&store, "getPageHistory", Q_RETURN_ARG(QVariantList, result), Q_ARG(QString, page)));
    return result;
}
}

TEST_CASE("Page history records periodic deltas, groups edits and survives reopening", "[qml][datastore][page-history]") {
    RestoreHistoryDefault restore;
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());
    REQUIRE(store.setProperty("pageHistoryDefaultDays", 0));
    const auto page = store.createPage("Original title", "", "", 0, 0);
    store.savePageContentMarkdown(page, "Original 🌸\nsecond line");
    capture(store);
    REQUIRE(history(store, page).isEmpty());
    retention(store, page, 7);
    REQUIRE(effective(store, page) == 7);
    store.savePageContentMarkdown(page, "draft 🌸\nsecond line");
    store.savePageContentMarkdown(page, "Latest 🌸\nsecond line");
    REQUIRE(scalar("SELECT COUNT(*) FROM page_history_entries") == 0);
    capture(store);
    auto versions = history(store, page);
    REQUIRE(versions.size() == 2);
    REQUIRE(versions[0].toMap().value("content").toString() == "Latest 🌸\nsecond line");
    REQUIRE(versions[1].toMap().value("content").toString() == "Original 🌸\nsecond line");
    store.renamePage(page, "New title");
    capture(store);
    versions = history(store, page);
    REQUIRE(versions.size() == 2);
    REQUIRE(versions[0].toMap().value("changeCount").toInt() == 2);
    REQUIRE(versions[0].toMap().value("title").toString() == "New title");
    REQUIRE(versions[0].toMap().value("previousTitle").toString() == "Original title");
    REQUIRE(scalar("SELECT COUNT(*) FROM page_history_entries WHERE reverse_patch <> ''") == 1);
    capture(store);
    REQUIRE(scalar("SELECT COUNT(*) FROM page_history_entries") == 2);
    store.savePageContentMarkdown(page, "Final edit before closing");
    store.closeDatabase();
    REQUIRE(store.initialize());
    versions = history(store, page);
    REQUIRE(versions[0].toMap().value("content").toString() == "Final edit before closing");
    REQUIRE(versions[1].toMap().value("content").toString() == "Original 🌸\nsecond line");
    REQUIRE(effective(store, page) == 7);
}

TEST_CASE("Page history retention inherits defaults, supports off and prunes expired deltas", "[qml][datastore][page-history]") {
    RestoreHistoryDefault restore;
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());
    REQUIRE(store.setProperty("pageHistoryDefaultDays", 7));
    const auto page = store.createPage("Retention", "", "", 0, 0);
    REQUIRE(effective(store, page) == 7);
    retention(store, page, 0);
    store.savePageContentMarkdown(page, "Not recorded");
    capture(store);
    REQUIRE(history(store, page).isEmpty());
    retention(store, page, -1);
    store.savePageContentMarkdown(page, "Recorded");
    capture(store);
    REQUIRE(history(store, page).size() == 2);
    retention(store, page, 0);
    store.savePageContentMarkdown(page, "Not recorded again");
    capture(store);
    REQUIRE(history(store, page)[0].toMap().value("content").toString() == "Recorded");
    sql("UPDATE page_history_entries SET expires_at = 1");
    sql("UPDATE page_history_state SET expires_at = 1");
    REQUIRE(history(store, page).isEmpty());
    REQUIRE(scalar("SELECT COUNT(*) FROM page_history_entries") == 0);
    retention(store, page, 7);
    store.savePageContentMarkdown(page, "Deleted with page");
    capture(store);
    // A deleted page keeps its history in Trash; deleting it permanently removes the history.
    store.deletePage(page);
    REQUIRE_FALSE(history(store, page).isEmpty());
    REQUIRE(store.purgeTrashedPage(page));
    REQUIRE(history(store, page).isEmpty());
    REQUIRE(scalar("SELECT COUNT(*) FROM page_history_entries") == 0);
}

TEST_CASE("Page history groups changes by time or nearby page lines with a bounded session", "[qml][datastore][page-history]") {
    RestoreHistoryDefault restore;
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());
    REQUIRE(store.setProperty("pageHistoryDefaultDays", 0));
    const auto page = store.createPage("Grouping", "", "", 0, 0);
    QStringList lines;
    for (int i = 0; i < 30; ++i) lines.append(QString::number(i));
    store.savePageContentMarkdown(page, lines.join('\n'));
    retention(store, page, 7);
    lines[0] = "first change";
    store.savePageContentMarkdown(page, lines.join('\n'));
    capture(store);
    const auto now = QDateTime::currentMSecsSinceEpoch();
    sql(QString("UPDATE page_history_entries SET recorded_at=%1, group_started_at=%2").arg(now - 180000).arg(now - 240000));
    lines[1] = "nearby change";
    store.savePageContentMarkdown(page, lines.join('\n'));
    capture(store);
    REQUIRE(history(store, page).size() == 2);
    sql(QString("UPDATE page_history_entries SET recorded_at=%1").arg(now - 180000));
    lines[29] = "distant change";
    store.savePageContentMarkdown(page, lines.join('\n'));
    capture(store);
    REQUIRE(history(store, page).size() == 3);
    lines[3] = "close in time";
    store.savePageContentMarkdown(page, lines.join('\n'));
    capture(store);
    REQUIRE(history(store, page).size() == 3);
    sql(QString("UPDATE page_history_entries SET group_started_at=%1").arg(now - 660000));
    lines[4] = "new session";
    store.savePageContentMarkdown(page, lines.join('\n'));
    capture(store);
    REQUIRE(history(store, page).size() == 4);
}

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QQuickItem>
#include <QTest>
#include <memory>
#include "ui/qml_types.hpp"

TEST_CASE("QML: Desktop page history previews revisions and edits page retention", "[qml][page-history][editor]") {
    RestoreHistoryDefault restore;
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"QML(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            width: 900; height: 650; visible: true
            property string historyPage: ""
            function seed() {
                DataStore.initialize()
                DataStore.resetDatabase()
                DataStore.pageHistoryDefaultDays = 0
                historyPage = DataStore.createPage("History title", "", "", 0, 0)
                DataStore.savePageContentMarkdown(historyPage, "Before revision")
                DataStore.setPageHistoryDays(historyPage, 7)
                DataStore.savePageContentMarkdown(historyPage, "After revision")
                DataStore.capturePageHistory()
            }
            PageHistoryView { id: view; objectName: "historyView"; pageId: historyPage }
            PageHistoryRetention { objectName: "retention"; pageId: historyPage; width: 350 }
            PageHistoryRetention { objectName: "defaultRetention"; globalDefault: true; width: 350; y: 60 }
            function editAgain() {
                DataStore.savePageContentMarkdown(historyPage, "Another revision")
                DataStore.capturePageHistory()
            }
            PageHistoryMenu {
                objectName: "historyMenu"; pageId: historyPage
                historyVisible: view.visible
                onToggleRequested: view.visible ? view.close() : view.open()
            }
        }
    )QML", QUrl("qrc:/qt/qml/zinc/tests/PageHistoryHost.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    REQUIRE(QMetaObject::invokeMethod(host.get(), "seed"));
    auto* menu = host->findChild<QObject*>("historyMenu");
    auto* view = host->findChild<QObject*>("historyView");
    auto* toggle = menu->findChild<QObject*>("viewPageHistoryAction");
    REQUIRE(toggle);
    REQUIRE(QMetaObject::invokeMethod(toggle, "triggered"));
    QTest::qWait(50);
    REQUIRE(view->property("visible").toBool());
    const auto versions = view->property("versions").toList();
    REQUIRE(versions.size() == 2);
    auto* preview = view->findChild<QObject*>("historyVersionText");
    REQUIRE(preview);
    REQUIRE(preview->property("text").toString() == "After revision");
    view->setProperty("selectedIndex", 1);
    REQUIRE(preview->property("text").toString() == "Before revision");
    sql(QString("UPDATE page_history_entries SET group_started_at=%1").arg(QDateTime::currentMSecsSinceEpoch() - 660000));
    REQUIRE(QMetaObject::invokeMethod(host.get(), "editAgain"));
    REQUIRE(preview->property("text").toString() == "Before revision");
    REQUIRE(view->property("selectedIndex").toInt() == 2);
    auto* off = menu->findChild<QObject*>("pageHistoryOffAction");
    REQUIRE(off);
    REQUIRE(QMetaObject::invokeMethod(off, "triggered"));
    auto* retention = host->findChild<QObject*>("retention");
    REQUIRE(retention);
    REQUIRE(retention->property("retentionDays").toInt() == 0);
    auto* inherit = menu->findChild<QObject*>("pageHistoryInheritAction");
    REQUIRE(QMetaObject::invokeMethod(inherit, "triggered"));
    REQUIRE(retention->property("retentionDays").toInt() == -1);
    auto* defaultRetention = host->findChild<QObject*>("defaultRetention");
    auto* mode = defaultRetention->findChild<QObject*>("historyRetentionMode");
    mode->setProperty("currentIndex", 1);
    REQUIRE(QMetaObject::invokeMethod(mode, "activated", Q_ARG(int, 1)));
    auto* days = defaultRetention->findChild<QObject*>("historyRetentionDays");
    days->setProperty("text", "42");
    REQUIRE(QMetaObject::invokeMethod(days, "editingFinished"));
    REQUIRE(defaultRetention->property("retentionDays").toInt() == 42);
    REQUIRE(QSettings().value("history/default_days").toInt() == 42);
    REQUIRE(QMetaObject::invokeMethod(toggle, "triggered"));
    QTest::qWait(50);
    REQUIRE_FALSE(view->property("visible").toBool());
}

TEST_CASE("QML: history changes identify old and new source lines", "[qml][page-history][line-numbers]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            PageHistoryView { id: view }
            function diff() { return view.changes({previousTitle: "Same", title: "Same",
                previousContent: "unchanged\nold\nremoved\ntail", content: "unchanged\nnew\ntail"}) }
        }
    )", QUrl("qrc:/qt/qml/zinc/tests/HistoryLines.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    QVariant result;
    REQUIRE(QMetaObject::invokeMethod(host.get(), "diff", Q_RETURN_ARG(QVariant, result)));
    const auto rows = result.toList();
    REQUIRE(rows.size() == 3);
    CHECK(rows[0].toMap().value("oldLine").toInt() == 2);
    CHECK(rows[0].toMap().value("newLine").toInt() == 0);
    CHECK(rows[1].toMap().value("oldLine").toInt() == 3);
    CHECK(rows[2].toMap().value("newLine").toInt() == 2);
    CHECK(rows[2].toMap().value("oldLine").toInt() == 0);
}
