#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QTemporaryDir>
#include <QUrl>
#include <QUuid>

#include <functional>
#include <memory>

#include "ui/DataStore.hpp"
#include "ui/models/PageTreeModel.hpp"
#include "ui/qml_types.hpp"

// The page tree's Trash group lists trashed pages next to trashed files, with Restore and Delete
// permanently, at desktop and mobile widths; Main announces pages trashed by a sync.

namespace {

struct Environment {
    QString appName = QCoreApplication::applicationName();
    QByteArray database = qgetenv("ZINC_DB_PATH");
    bool databaseSet = qEnvironmentVariableIsSet("ZINC_DB_PATH");
    Environment() {
        QCoreApplication::setApplicationName("zinc_qml_tests-trash-" + QUuid::createUuid().toString(QUuid::WithoutBraces));
        qunsetenv("ZINC_DB_PATH");
    }
    ~Environment() {
        QCoreApplication::setApplicationName(appName);
        if (databaseSet) qputenv("ZINC_DB_PATH", database);
        else qunsetenv("ZINC_DB_PATH");
    }
};

bool waitUntil(const std::function<bool()>& predicate, int timeoutMs = 5000) {
    QElapsedTimer timer;
    timer.start();
    while (!predicate()) {
        if (timer.elapsed() > timeoutMs) return false;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    return true;
}

QObject* activePageTree(QObject* window) {
    return window->findChild<QObject*>(window->property("isMobile").toBool() ? "mobilePageTree" : "pageTree");
}

QVariantMap treeRow(QObject* window, const QString& kind, const QString& key, const QString& value) {
    auto* tree = activePageTree(window);
    auto* model = tree ? tree->findChild<zinc::ui::PageTreeModel*>() : nullptr;
    if (!model) return {};
    for (int i = 0; i < model->count(); ++i) {
        const auto row = model->get(i);
        if (row.value("kind").toString() != kind) continue;
        const auto actual = key == "pageId" && kind == "page" ? row.value("pageId") : row.value("entry").toMap().value(key);
        if (actual.toString() == value) return row;
    }
    return {};
}

void openMenu(QObject* tree, const QVariantMap& row) {
    REQUIRE(QMetaObject::invokeMethod(tree, "openContextMenu", Q_ARG(QVariant, row.value("kind")), Q_ARG(QVariant, ""),
                                      Q_ARG(QVariant, row.value("notebookId")), Q_ARG(QVariant, row.value("title"))));
}

} // namespace

TEST_CASE("QML: the page tree Trash group restores and permanently deletes pages",
          "[qml][pagetree][page-trash]") {
    zinc::ui::registerQmlTypes();
    Environment environment;
    QTemporaryDir workspace;
    QQmlEngine engine;
    engine.rootContext()->setContextProperty("gammaRaySafeMode", true);
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store->openWorkspaceDirectory(QUrl::fromLocalFile(workspace.path())));
    const auto notebook = store->createNotebook("Journal");
    const auto daily = store->createPage("Daily page", "", notebook, 0, 0);
    const auto child = store->createPage("Morning notes", daily, notebook, 1, 0);
    store->savePageContentMarkdown(child, "coffee");

    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport zinc\nMain {}", QUrl());
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> window(component.create());
    REQUIRE(window);
    const int width = GENERATE(480, 1100);
    REQUIRE(window->setProperty("width", width));
    INFO("width " << width);
    // The mobile layout is built after the width changes; use the tree that is on screen.
    QObject* tree = nullptr;
    REQUIRE(waitUntil([&] {
        tree = activePageTree(window.get());
        return window->property("isMobile").toBool() == (width < 600) && tree && tree->property("visible").toBool()
            && tree->objectName() == QLatin1String(width < 600 ? "mobilePageTree" : "pageTree");
    }));
    REQUIRE(waitUntil([&] { return !treeRow(window.get(), "page", "pageId", daily).isEmpty(); }));

    // Deleting from the tree moves the page and its child page to Trash as one row.
    REQUIRE(QMetaObject::invokeMethod(tree, "deletePage", Q_ARG(QVariant, daily)));
    REQUIRE(waitUntil([&] { return !treeRow(window.get(), "trash-page", "pageId", daily).isEmpty(); }));
    CHECK(treeRow(window.get(), "page", "pageId", daily).isEmpty());
    CHECK(treeRow(window.get(), "page", "pageId", child).isEmpty());
    CHECK(treeRow(window.get(), "trash-page", "pageId", child).isEmpty());
    auto row = treeRow(window.get(), "trash-page", "pageId", daily);
    CHECK(row.value("title").toString() == QStringLiteral("Daily page (+1 page)"));
    QVariant hasMenu;
    REQUIRE(QMetaObject::invokeMethod(tree, "workspaceRowHasMenu", Q_RETURN_ARG(QVariant, hasMenu),
                                      Q_ARG(QVariant, "trash-page"), Q_ARG(QVariant, QVariantMap{})));
    CHECK(hasMenu.toBool()); // the row shows its ⋯ button, which is how mobile reaches the menu

    // Restore
    openMenu(tree, row);
    auto* menu = tree->findChild<QObject*>("pageTreeTrashPageContextMenu");
    REQUIRE(menu);
    REQUIRE(waitUntil([&] { return menu->property("opened").toBool(); }));
    auto* restore = tree->findChild<QObject*>("pageTreeTrashPageRestoreMenuItem");
    auto* purge = tree->findChild<QObject*>("pageTreeTrashPageDeleteMenuItem");
    REQUIRE(restore);
    REQUIRE(purge);
    CHECK(restore->property("visible").toBool());
    CHECK(purge->property("visible").toBool());
    REQUIRE(QMetaObject::invokeMethod(restore, "triggered"));
    REQUIRE(waitUntil([&] { return !treeRow(window.get(), "page", "pageId", daily).isEmpty(); }));
    REQUIRE(waitUntil([&] { return treeRow(window.get(), "trash-root", "pageId", "").isEmpty(); }));
    CHECK(store->getPageContentMarkdown(child) == QStringLiteral("coffee"));
    CHECK(store->trashedPages().isEmpty());

    // Delete permanently asks first; Cancel keeps the page in Trash.
    REQUIRE(QMetaObject::invokeMethod(tree, "deletePage", Q_ARG(QVariant, daily)));
    REQUIRE(waitUntil([&] { return !treeRow(window.get(), "trash-page", "pageId", daily).isEmpty(); }));
    auto* confirmation = tree->findChild<QObject*>("pageTrashDeleteConfirmation");
    REQUIRE(confirmation);
    for (const bool accept : {false, true}) {
        openMenu(tree, treeRow(window.get(), "trash-page", "pageId", daily));
        REQUIRE(QMetaObject::invokeMethod(purge, "triggered"));
        REQUIRE(waitUntil([&] { return confirmation->property("opened").toBool(); }));
        auto* message = confirmation->findChild<QObject*>("pageTrashDeleteMessage");
        REQUIRE(message);
        CHECK(message->property("text").toString().contains(QStringLiteral("Daily page")));
        CHECK(confirmation->property("width").toReal() <= window->property("width").toReal());
        REQUIRE(QMetaObject::invokeMethod(confirmation, accept ? "accept" : "reject"));
        REQUIRE(waitUntil([&] { return !confirmation->property("opened").toBool(); }));
        QCoreApplication::processEvents();
        CHECK(store->trashedPages().size() == (accept ? 0 : 1));
    }
    REQUIRE(waitUntil([&] { return treeRow(window.get(), "trash-root", "pageId", "").isEmpty(); }));
    CHECK(treeRow(window.get(), "page", "pageId", daily).isEmpty());
}

TEST_CASE("QML: Main announces pages a sync moved to Trash", "[qml][page-trash][sync]") {
    zinc::ui::registerQmlTypes();
    Environment environment;
    QTemporaryDir workspace;
    QQmlEngine engine;
    engine.rootContext()->setContextProperty("gammaRaySafeMode", true);
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store->openWorkspaceDirectory(QUrl::fromLocalFile(workspace.path())));
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport zinc\nMain {}", QUrl());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> window(component.create());
    REQUIRE(window);
    REQUIRE(window->setProperty("width", GENERATE(480, 1100)));
    auto* notice = window->findChild<QObject*>("pageLinkNotice");
    REQUIRE(notice);

    const auto older = QStringLiteral("2026-01-01 00:00:00.000");
    store->applyPageUpdates({QVariantMap{{"pageId", "remote-a"}, {"title", "A"}, {"parentId", ""}, {"updatedAt", older}},
                             QVariantMap{{"pageId", "remote-b"}, {"title", "B"}, {"parentId", "remote-a"}, {"depth", 1},
                                         {"updatedAt", older}}});
    store->applyDeletedPageUpdates({QVariantMap{{"pageId", "remote-a"}, {"deletedAt", "2026-02-01 00:00:00.000"},
                                                {"remoteDeviceName", "Laptop"}}});
    REQUIRE(waitUntil([&] { return notice->property("opened").toBool(); }));
    CHECK(notice->property("message").toString() == QStringLiteral("2 pages moved to Trash by Laptop"));

    store->applyPageUpdates({QVariantMap{{"pageId", "remote-c"}, {"title", "C"}, {"parentId", ""}, {"updatedAt", older}}});
    store->applyDeletedPageUpdates({QVariantMap{{"pageId", "remote-c"}, {"deletedAt", "2026-02-01 00:00:00.000"}}});
    REQUIRE(waitUntil([&] {
        return notice->property("message").toString() == QStringLiteral("1 page moved to Trash by a paired device");
    }));
}

TEST_CASE("QML: settings describe Trash for pages and files and no longer limit deletion records",
          "[qml][settings][page-trash]") {
    const auto read = [](const QString& path) {
        QFile file(path);
        REQUIRE(file.open(QIODevice::ReadOnly));
        return QString::fromUtf8(file.readAll());
    };
    const auto data = read(QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/DataSettingsPage.qml"));
    CHECK(data.contains(QStringLiteral("Deleted pages and files")));
    CHECK_FALSE(data.contains(QStringLiteral("Deleted files and replaced file versions")));
    const auto tree = read(QStringLiteral(":/qt/qml/zinc/qml/components/PageTree.qml"));
    CHECK_FALSE(tree.contains(QStringLiteral("Also delete pages in this notebook")));
}
