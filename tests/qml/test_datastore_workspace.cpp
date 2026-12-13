#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QCoreApplication>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickItemGrabResult>
#include <QQuickWindow>
#include <QPointer>
#include <QJSEngine>
#include <QTest>
#include "ui/qml_types.hpp"
#include <QSignalSpy>
#include <QScopeGuard>
#include <QJsonDocument>
#include <QCryptographicHash>
#include <QJsonObject>
#include <QJsonArray>
#include "crypto/keys.hpp"
#include <QSettings>
#include <QStandardPaths>
#include <QUuid>
#include "ui/controllers/SyncController.hpp"
#include "network/loopback_sync_transport.hpp"
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QProcess>
#include <QProcessEnvironment>
#include <QElapsedTimer>
#include <QBuffer>
#include <QImage>
#include <QSaveFile>
#include <QTimer>
#include <QSemaphore>
#include <QThreadPool>
#include <QUdpSocket>
#include "network/discovery_datagram.hpp"
#include "ui/AttachmentAsyncImageProvider.hpp"
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <csignal>

#include "network/network_ports.hpp"
#include "ui/DataStore.hpp"
#include "ui/MarkdownBlocks.hpp"
#include "ui/WorkspaceDirectory.hpp"
#include "ui/models/PageTreeModel.hpp"

class WorkspaceFileHandler : public QObject {
    Q_OBJECT
public:
    QUrl opened;
public slots:
    void open(const QUrl& url) { opened = url; }
};

namespace {

// Workspace file/link/trash rows of Main's active page tree, in display order.
QObject* activePageTree(QObject* window) {
    return window->findChild<QObject*>(window->property("isMobile").toBool() ? "mobilePageTree" : "pageTree");
}

QVariantList workspaceTreeRows(QObject* window) {
    QVariantList rows;
    auto* tree = activePageTree(window);
    auto* model = tree ? tree->findChild<zinc::ui::PageTreeModel*>() : nullptr;
    if (!model) return rows;
    static const QStringList kinds{"files-root", "file-folder", "file", "trash-root", "trash-item"};
    for (int i = 0; i < model->count(); ++i) {
        const auto row = model->get(i);
        if (kinds.contains(row.value("kind").toString())) rows.append(row);
    }
    return rows;
}

QVariantMap workspaceTreeRow(QObject* window, const QString& kind, const QString& key, const QString& value) {
    for (const auto& item : workspaceTreeRows(window)) {
        const auto row = item.toMap();
        if (row.value("kind").toString() == kind && row.value("entry").toMap().value(key).toString() == value) return row;
    }
    return {};
}
struct LocalStateEnvironment {
    QString previousName = QCoreApplication::applicationName();
    LocalStateEnvironment() {
        QCoreApplication::setApplicationName("zinc_qml_tests-state-" + QUuid::createUuid().toString(QUuid::WithoutBraces));
    }
    ~LocalStateEnvironment() { QCoreApplication::setApplicationName(previousName); }
    QString statePath() const {
        return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/ui-state.ini";
    }
};
struct WorkspaceEnvironment {
    QByteArray database = qgetenv("ZINC_DB_PATH");
    QByteArray attachments = qgetenv("ZINC_ATTACHMENTS_DIR");
    bool databaseSet = qEnvironmentVariableIsSet("ZINC_DB_PATH");
    bool attachmentsSet = qEnvironmentVariableIsSet("ZINC_ATTACHMENTS_DIR");
    WorkspaceEnvironment() { qunsetenv("ZINC_DB_PATH"); qunsetenv("ZINC_ATTACHMENTS_DIR"); }
    ~WorkspaceEnvironment() {
        if (databaseSet) qputenv("ZINC_DB_PATH", database); else qunsetenv("ZINC_DB_PATH");
        if (attachmentsSet) qputenv("ZINC_ATTACHMENTS_DIR", attachments); else qunsetenv("ZINC_ATTACHMENTS_DIR");
    }
};
// Main creates SettingsDialog on first open; build it so tests can reach its pages.
void createSettingsDialog(QObject* window) {
    auto* settings = window->findChild<QObject*>("settingsDialogLoader");
    REQUIRE(settings);
    REQUIRE(QMetaObject::invokeMethod(settings, "ensure"));
}
void execute(const QString& sql) {
    QSqlQuery query(QSqlDatabase::database("zinc_datastore"));
    REQUIRE(query.exec(sql));
}
// Pages other than the built-in template variable reference every workspace ships with.
QVariantList ownPages(zinc::ui::DataStore& store) {
    QVariantList out;
    for (const auto& page : store.getAllPages()) {
        if (!store.isBuiltInPage(page.toMap().value("pageId").toString())) out.append(page);
    }
    return out;
}
QVariantMap ownPageTitles(zinc::ui::DataStore& store) {
    auto titles = store.pageTitles();
    titles.remove("default-template-variables");
    return titles;
}

TEST_CASE("Legacy database transitions flush editors before replacing storage", "[workspace][workspace-legacy]") {
    zinc::ui::registerQmlTypes();
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir destination;
    QQmlEngine engine;
    engine.rootContext()->setContextProperty("gammaRaySafeMode", true);
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store->initialize());
    const auto originalPath = store->databasePath();
    const auto page = store->createPage("Legacy draft", "", "", 0, 0);
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport zinc\nMain {}", QUrl());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> window(component.create());
    REQUIRE(window);
    window->setProperty("width", GENERATE(480, 1100));
    REQUIRE(QMetaObject::invokeMethod(window.get(), "loadCurrentPageInActiveEditor", Q_ARG(QVariant, page)));
    auto rootObject = engine.newQObject(window.get());
    auto* editor = rootObject.property("blockEditor").toQObject();
    REQUIRE(editor);
    REQUIRE(QMetaObject::invokeMethod(editor, "loadFromMarkdown", Q_ARG(QVariant, "Legacy unsaved content")));
    REQUIRE(editor->setProperty("dirty", true));
    const auto action = GENERATE(QString("create"), QString("move"), QString("open"), QString("close"));
    QVariant result;
    QUrl location = QUrl::fromLocalFile(destination.path());
    const auto generation = window->property("workspaceUiGeneration").toInt();
    createSettingsDialog(window.get());
    int settingsPages = 0;
    for (auto* child : window->findChildren<QObject*>()) {
        if (!QString::fromLatin1(child->metaObject()->className()).startsWith("DataSettingsPage")) continue;
        REQUIRE(child->property("changeDatabase").value<QJSValue>().isCallable());
        ++settingsPages;
    }
    REQUIRE(settingsPages == 2);
    auto transition = [&] {
        REQUIRE(QMetaObject::invokeMethod(window.get(), "changeLegacyDatabase", Q_RETURN_ARG(QVariant, result),
            Q_ARG(QVariant, action), Q_ARG(QVariant, location),
            Q_ARG(QVariant, QString("replacement.db"))));
        return result.toBool();
    };
    execute("CREATE TRIGGER fail_legacy_save BEFORE UPDATE ON pages BEGIN SELECT RAISE(FAIL, 'legacy save failure'); END");
    REQUIRE_FALSE(transition());
    REQUIRE(editor->property("dirty").toBool());
    REQUIRE(store->databasePath() == originalPath);
    execute("DROP TRIGGER fail_legacy_save");
    if (action == "open") {
        // An invalid candidate must retain the current editor after saving its draft.
        REQUIRE_FALSE(transition());
        REQUIRE(rootObject.property("blockEditor").toQObject() == editor);
        REQUIRE(store->getPageContentMarkdown(page).contains("Legacy unsaved content"));
        const auto candidate = destination.filePath("replacement.db");
        execute("VACUUM INTO '" + candidate + "'");
        location = QUrl::fromLocalFile(candidate);
        REQUIRE(transition());
        REQUIRE(store->getPageContentMarkdown(page).contains("Legacy unsaved content"));
    } else {
        REQUIRE(transition());
        if (action == "move") REQUIRE(store->getPageContentMarkdown(page).contains("Legacy unsaved content"));
        if (action == "close") {
            REQUIRE_FALSE(store->isReady());
            REQUIRE(window->property("currentPage").isNull());
        }
    }
    REQUIRE(window->property("workspaceUiGeneration").toInt() == generation + 1);
}

TEST_CASE("Settings reset retains failed edits and clears the workspace session only after success", "[workspace][workspace-reset][settings]") {
    zinc::ui::registerQmlTypes();
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir directory, replacement;
    QQmlEngine engine;
    engine.rootContext()->setContextProperty("gammaRaySafeMode", true);
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(directory.path())));
    const auto storageId = store->workspaceStorageId();
    const auto page = store->createPage("Before reset", "", "", 0, 0);
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport zinc\nMain {}", QUrl());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> window(component.create());
    REQUIRE(window);
    window->setProperty("width", GENERATE(480, 1100));
    REQUIRE(QMetaObject::invokeMethod(window.get(), "loadCurrentPageInActiveEditor", Q_ARG(QVariant, page)));
    auto rootObject = engine.newQObject(window.get());
    QPointer<QObject> editor = rootObject.property("blockEditor").toQObject();
    REQUIRE(editor);
    REQUIRE(QMetaObject::invokeMethod(editor, "loadFromMarkdown", Q_ARG(QVariant, "Reset draft")));
    REQUIRE(editor->setProperty("dirty", true));
    createSettingsDialog(window.get());
    QObject* settings = nullptr;
    for (auto* child : window->findChildren<QObject*>()) {
        if (child->metaObject()->indexOfSignal("pairDeviceRequested()") >= 0) settings = child;
    }
    REQUIRE(settings);
    QObject* confirmation = nullptr;
    for (auto* child : settings->findChildren<QObject*>()) {
        if (child->inherits("QQuickPopup") && child->property("title").toString() == "Reset Database?") confirmation = child;
    }
    REQUIRE(confirmation);
    REQUIRE(QMetaObject::invokeMethod(settings, "open"));
    REQUIRE(QMetaObject::invokeMethod(confirmation, "open"));
    QObject* reset = nullptr;
    for (auto* child : settings->findChildren<QObject*>()) {
        if (child->inherits("QQuickAbstractButton") && child->property("text").toString() == "Reset") reset = child;
    }
    REQUIRE(reset);
    const auto generation = window->property("workspaceUiGeneration").toInt();
    execute("CREATE TRIGGER fail_reset_save BEFORE UPDATE ON pages BEGIN SELECT RAISE(FAIL, 'reset save failure'); END");
    REQUIRE(QMetaObject::invokeMethod(reset, "clicked"));
    REQUIRE_FALSE(store->getPage(page).isEmpty());
    REQUIRE(editor);
    REQUIRE(editor->property("dirty").toBool());
    REQUIRE(confirmation->property("visible").toBool());
    REQUIRE(settings->property("visible").toBool());
    REQUIRE(window->property("workspaceUiGeneration").toInt() == generation);
    execute("DROP TRIGGER fail_reset_save");
    REQUIRE(QMetaObject::invokeMethod(reset, "clicked"));
    REQUIRE(ownPages(*store).isEmpty());
    REQUIRE(store->workspaceStorageId() == storageId);
    REQUIRE(window->property("workspaceUiGeneration").toInt() == generation + 1);
    REQUIRE(window->property("currentPage").isNull());
    REQUIRE(window->property("editorTabs").value<QJSValue>().property("length").toInt() == 0);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    REQUIRE_FALSE(editor);
    REQUIRE_FALSE(confirmation->property("visible").toBool());
    REQUIRE_FALSE(settings->property("visible").toBool());

    REQUIRE(QMetaObject::invokeMethod(settings, "open"));
    REQUIRE(QMetaObject::invokeMethod(confirmation, "open"));
    QVariant result;
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, QUrl::fromLocalFile(replacement.path()))));
    REQUIRE(result.toBool());
    const auto replacementPage = store->createPage("Keep replacement data", "", "", 0, 0);
    REQUIRE(QMetaObject::invokeMethod(reset, "clicked"));
    REQUIRE_FALSE(store->getPage(replacementPage).isEmpty());
}

TEST_CASE("Main shell switches and closes workspaces without retaining old tabs", "[workspace][workspace-shell]") {
    zinc::ui::registerQmlTypes();
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir a, b;
    QQmlEngine engine;
    engine.rootContext()->setContextProperty("gammaRaySafeMode", true);
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(a.path())));
    const auto page = store->createPage("Workspace A", "", "", 0, 0);
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport zinc\nMain {}", QUrl());
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> window(component.create());
    REQUIRE(window);
    window->setProperty("width", GENERATE(480, 1100));
    REQUIRE_FALSE(window->findChild<QObject*>("workspaceOpenButton"));
    REQUIRE_FALSE(window->findChild<QObject*>("workspaceCloseButton"));
    auto* header = qobject_cast<QQuickItem*>(window->property("header").value<QObject*>());
    REQUIRE(header);
    REQUIRE(header->height() == 0);
    QStringList workspaceMenuActions;
    for (auto* child : window->findChildren<QObject*>()) {
        if (child->inherits("QQuickMenuItem")) workspaceMenuActions.append(child->property("text").toString());
    }
    REQUIRE(workspaceMenuActions.contains("Open Workspace…"));
    REQUIRE(workspaceMenuActions.contains("Close Workspace"));
    auto* logo = window->findChild<QObject*>(window->property("isMobile").toBool()
        ? "mobileZincMenuButton" : "desktopZincLogo");
    REQUIRE(logo);
    REQUIRE(QMetaObject::invokeMethod(logo, "clicked"));
    auto* menu = window->findChild<QObject*>("zincMenu");
    REQUIRE(menu);
    REQUIRE(menu->property("visible").toBool());
    REQUIRE(menu->property("parent").value<QObject*>() == logo);
    REQUIRE(QMetaObject::invokeMethod(menu, "close"));
    REQUIRE(QMetaObject::invokeMethod(window.get(), "applyStartupPageDesktop"));
    REQUIRE(QMetaObject::invokeMethod(window.get(), "applyStartupPageMobile"));
    QVariant result;
    auto open = [&](const QString& path) {
        REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
            Q_ARG(QVariant, QUrl::fromLocalFile(path))));
        return result.toBool();
    };
    REQUIRE(QMetaObject::invokeMethod(window.get(), "loadCurrentPageInActiveEditor", Q_ARG(QVariant, page)));
    auto rootObject = engine.newQObject(window.get());
    auto* editor = rootObject.property("blockEditor").toQObject();
    REQUIRE(editor);
    REQUIRE(QMetaObject::invokeMethod(editor, "loadFromMarkdown", Q_ARG(QVariant, "Pending shell content")));
    REQUIRE(editor->setProperty("dirty", true));
    execute("CREATE TRIGGER fail_shell_content BEFORE UPDATE ON pages BEGIN SELECT RAISE(FAIL, 'shell save failure'); END");
    REQUIRE_FALSE(open(b.path()));
    REQUIRE(editor->property("dirty").toBool());
    REQUIRE(store->databasePath() == a.filePath(".zinc/zinc.db"));
    execute("DROP TRIGGER fail_shell_content");
    REQUIRE(QMetaObject::invokeMethod(window.get(), "previewPageTitleInTrees",
        Q_ARG(QVariant, page), Q_ARG(QVariant, "Pending shell title")));
    execute("CREATE TRIGGER fail_shell_title BEFORE UPDATE OF title ON pages BEGIN SELECT RAISE(FAIL, 'shell title failure'); END");
    REQUIRE_FALSE(open(b.path()));
    REQUIRE(store->databasePath() == a.filePath(".zinc/zinc.db"));
    execute("DROP TRIGGER fail_shell_title");
    QTemporaryDir backup;
    REQUIRE(QFile::rename(stateEnvironment.statePath(), backup.filePath("state.ini")));
    REQUIRE(QDir().mkdir(stateEnvironment.statePath()));
    REQUIRE_FALSE(open(b.path()));
    REQUIRE(store->databasePath() == a.filePath(".zinc/zinc.db"));
    REQUIRE(rootObject.property("blockEditor").toQObject() == editor);
    REQUIRE(editor->property("pageId").toString() == page);
    REQUIRE(QDir().rmdir(stateEnvironment.statePath()));
    REQUIRE(QFile::rename(backup.filePath("state.ini"), stateEnvironment.statePath()));
    REQUIRE_FALSE(open(a.filePath("missing/child")));
    REQUIRE(store->databasePath() == a.filePath(".zinc/zinc.db"));
    REQUIRE(open(b.path()));
    REQUIRE(ownPages(*store).isEmpty());
    REQUIRE(window->property("currentPage").isNull());
    REQUIRE(window->property("editorTabs").value<QJSValue>().property("length").toInt() == 0);
    REQUIRE(open(a.path()));
    REQUIRE(store->getPage(page).value("title").toString() == "Pending shell title");
    REQUIRE(store->getPageContentMarkdown(page).contains("Pending shell content"));
    REQUIRE(QMetaObject::invokeMethod(window.get(), "closeWorkspace", Q_RETURN_ARG(QVariant, result)));
    REQUIRE(result.toBool());
    REQUIRE_FALSE(store->isReady());
    REQUIRE_FALSE(window->property("databaseActive").toBool());
    auto* recovery = window->findChild<QQuickItem*>("closedWorkspaceOpenButton");
    REQUIRE(recovery);
    REQUIRE(recovery->isVisible());
}

TEST_CASE("Mobile Zinc menu keeps Settings enabled without desktop shortcut hints", "[workspace][workspace-shell][mobile-zinc-menu]") {
    zinc::ui::registerQmlTypes();
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir workspace;
    QQmlEngine engine;
    engine.rootContext()->setContextProperty("gammaRaySafeMode", true);
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(workspace.path())));
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport zinc\nMain { width: 480; height: 800 }", QUrl());
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> window(component.create());
    REQUIRE(window);
    REQUIRE(window->property("isMobile").toBool());
    auto* logo = window->findChild<QObject*>("mobileZincMenuButton");
    REQUIRE(logo);
    REQUIRE(QMetaObject::invokeMethod(logo, "clicked"));
    auto* menu = window->findChild<QObject*>("zincMenu");
    REQUIRE(menu);
    REQUIRE(menu->property("visible").toBool());
    auto* settings = qobject_cast<QQuickItem*>(window->findChild<QObject*>("zincSettingsMenuItem"));
    REQUIRE(settings);
    CHECK(settings->isEnabled());
    auto* label = settings->property("contentItem").value<QObject*>();
    REQUIRE(label);
    auto* theme = engine.singletonInstance<QObject*>("zinc", "ThemeManager");
    INFO(label->property("text").toString().toStdString());
    if (theme) CHECK(label->property("color").value<QColor>() == theme->property("text").value<QColor>());
    CHECK_FALSE(label->property("text").toString().contains(QStringLiteral("Ctrl")));
    // View only holds editor/page-tree toggles that mobile exposes elsewhere.
    auto* viewMenu = window->findChild<QObject*>("zincViewMenu");
    REQUIRE(viewMenu);
    bool viewEntryHidden = false;
    for (int i = 0; i < menu->property("count").toInt(); ++i) {
        QQuickItem* entry = nullptr;
        REQUIRE(QMetaObject::invokeMethod(menu, "itemAt", Q_RETURN_ARG(QQuickItem*, entry), Q_ARG(int, i)));
        if (entry && entry->property("subMenu").value<QObject*>() == viewMenu)
            viewEntryHidden = !entry->isVisible() && entry->height() == 0;
    }
    CHECK(viewEntryHidden);
    // The page tree is hidden behind the mobile editor, so its toggle is desktop-only.
    auto* pageTree = qobject_cast<QQuickItem*>(window->findChild<QObject*>("zincPageTreeMenuItem"));
    REQUIRE(pageTree);
    CHECK(pageTree->height() == 0);
    // Link entries are hidden on mobile when the platform cannot create links.
    auto* filesPane = window->property("activeFilesPane").value<QObject*>();
    REQUIRE(filesPane);
    for (const auto* name : {"zincAddFileLinkMenuItem", "zincAddFolderLinkMenuItem"}) {
        auto* linkItem = qobject_cast<QQuickItem*>(window->findChild<QObject*>(name));
        REQUIRE(linkItem);
        REQUIRE(filesPane->setProperty("linkCapabilityError", QStringLiteral("unsupported")));
        CHECK(linkItem->height() == 0);
        REQUIRE(filesPane->setProperty("linkCapabilityError", QString()));
        CHECK(linkItem->height() > 0);
    }
    REQUIRE(QMetaObject::invokeMethod(menu, "close"));
}

TEST_CASE("Main applies full-width view per page", "[workspace][workspace-shell][full-width]") {
    zinc::ui::registerQmlTypes();
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir workspace;
    QQmlEngine engine;
    engine.rootContext()->setContextProperty("gammaRaySafeMode", true);
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(workspace.path())));
    const auto wide = store->createPage("Wide", "", "", 0, 0);
    const auto narrow = store->createPage("Narrow", "", "", 0, 1);
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport zinc\nMain { width: 1100; height: 800 }", QUrl());
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> window(component.create());
    REQUIRE(window);
    auto rootObject = engine.newQObject(window.get());
    const auto navigate = [&](const QString& pageId) {
        QVariant result;
        REQUIRE(QMetaObject::invokeMethod(window.get(), "navigateToPage", Q_RETURN_ARG(QVariant, result),
            Q_ARG(QVariant, pageId), Q_ARG(QVariant, QVariantMap{})));
        REQUIRE(result.toBool());
        QCoreApplication::processEvents();
    };
    const auto editorFullWidth = [&] {
        auto* editor = rootObject.property("blockEditor").toQObject();
        REQUIRE(editor);
        return editor->property("fullWidth").toBool();
    };
    auto* item = window->findChild<QObject*>("desktopEditorFullWidthMenuItem");
    REQUIRE(item);

    navigate(wide);
    REQUIRE(item->property("enabled").toBool());
    REQUIRE_FALSE(item->property("checked").toBool());
    REQUIRE_FALSE(editorFullWidth());
    REQUIRE(QMetaObject::invokeMethod(item, "triggered"));
    CHECK(store->getPage(wide).value("fullWidth").toBool());
    CHECK(item->property("checked").toBool());
    CHECK(editorFullWidth());

    navigate(narrow);
    CHECK_FALSE(item->property("checked").toBool());
    CHECK_FALSE(editorFullWidth());

    // A change arriving from another device updates the open editor.
    store->setPageFullWidth(narrow, true);
    CHECK(item->property("checked").toBool());
    CHECK(editorFullWidth());

    navigate(wide);
    CHECK(editorFullWidth());
    REQUIRE(QMetaObject::invokeMethod(item, "triggered"));
    CHECK_FALSE(store->getPage(wide).value("fullWidth").toBool());
    CHECK_FALSE(editorFullWidth());
}

TEST_CASE("Main asynchronously imports files and retains its workspace until cancellation completes", "[workspace][workspace-documents-ui]") {
    zinc::ui::registerQmlTypes();
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir a, b, source;
    REQUIRE(QDir().mkpath(source.filePath("Project/empty")));
    QFile file(source.filePath("Project/note.txt"));
    REQUIRE(file.open(QIODevice::WriteOnly));
    REQUIRE(file.write("copied bytes") == 12);
    file.close();
    QQmlEngine engine;
    engine.rootContext()->setContextProperty("gammaRaySafeMode", true);
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(a.path())));
    QQmlComponent component(&engine);
    component.setData("import zinc\nMain {}", QUrl());
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> window(component.create());
    REQUIRE(window);
    REQUIRE(window->setProperty("width", GENERATE(480, 1100)));
    const auto waitUntil = [](const auto& condition) {
        QElapsedTimer timer;
        timer.start();
        while (!condition() && timer.elapsed() < 10000) QTest::qWait(10);
        return condition();
    };
    QCoreApplication::processEvents();
    auto* pane = window->findChild<QObject*>(window->property("isMobile").toBool()
        ? "mobileWorkspaceFiles" : "desktopWorkspaceFiles");
    REQUIRE(pane);
    QVariant result;
    const auto session = store->attachmentSessionId();
    QSignalSpy completed(store, &zinc::ui::DataStore::documentImportFinished);
    REQUIRE(QMetaObject::invokeMethod(pane, "importSource", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, QUrl::fromLocalFile(source.filePath("Project")))));
    REQUIRE(result.toBool());
    REQUIRE(store->documentImportBusy());
    REQUIRE_FALSE(store->startDocumentImport(QUrl::fromLocalFile(file.fileName())));
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, QUrl::fromLocalFile(b.path()))));
    REQUIRE_FALSE(result.toBool());
    REQUIRE(store->attachmentSessionId() == session);
    const bool cancel = GENERATE(false, true);
    if (cancel) store->cancelDocumentImport();
    REQUIRE(waitUntil([&] { return !store->documentImportBusy(); }));
    REQUIRE(completed.size() == 1);
    REQUIRE(completed[0][0].toString().isEmpty() == cancel);
    if (cancel) {
        REQUIRE(store->workspaceDocuments().isEmpty());
        REQUIRE(store->startDocumentImport(QUrl::fromLocalFile(source.filePath("Project"))));
        REQUIRE(waitUntil([&] { return !store->documentImportBusy(); }));
    }
    REQUIRE(store->workspaceDocuments().size() == 1);
    const auto document = store->workspaceDocuments()[0].toMap();
    const auto relative = document.value("relativePath").toString();
    // Copied folders appear in the page tree under Files, nested folders included.
    REQUIRE(waitUntil([&] { return workspaceTreeRows(window.get()).size() == 4; }));
    const auto treeRows = workspaceTreeRows(window.get());
    REQUIRE(treeRows[0].toMap().value("kind").toString() == "files-root");
    REQUIRE(treeRows[1].toMap().value("kind").toString() == "file-folder");
    REQUIRE(treeRows[1].toMap().value("title").toString() == "Project");
    const auto noteRow = workspaceTreeRow(window.get(), "file", "relativePath", relative + "/note.txt");
    REQUIRE(noteRow.value("depth").toInt() == 2);
    REQUIRE(workspaceTreeRow(window.get(), "file-folder", "relativePath", relative + "/empty").value("depth").toInt() == 2);
    WorkspaceFileHandler handler;
    QDesktopServices::setUrlHandler("file", &handler, "open");
    const auto resetHandler = qScopeGuard([] { QDesktopServices::unsetUrlHandler("file"); });
    REQUIRE(QMetaObject::invokeMethod(activePageTree(window.get()), "handleRowTap", Q_ARG(QVariant, "file"),
        Q_ARG(QVariant, ""), Q_ARG(QVariant, noteRow.value("notebookId")), Q_ARG(QVariant, noteRow.value("title"))));
    REQUIRE(handler.opened.toLocalFile() == a.filePath("files/" + relative + "/note.txt"));
#ifdef Q_OS_UNIX
    const auto copiedRoot = a.filePath("files/" + relative);
    const auto heldRoot = copiedRoot + ".held";
    REQUIRE(QDir().rename(copiedRoot, heldRoot));
    const auto restoreRoot = qScopeGuard([&] {
        if (QFileInfo(copiedRoot).isSymLink()) QFile::remove(copiedRoot);
        QDir().rename(heldRoot, copiedRoot);
    });
    REQUIRE_FALSE(store->workspaceFileEntries()[0].toMap().value("available").toBool());
    REQUIRE(QFile::link(source.filePath("Project"), copiedRoot));
    REQUIRE_FALSE(store->workspaceFileEntries()[0].toMap().value("available").toBool());
    REQUIRE_FALSE(store->openWorkspaceFile(relative + "/note.txt"));
    REQUIRE(QFile::remove(copiedRoot));
    REQUIRE(QDir().rename(heldRoot, copiedRoot));
#endif
    REQUIRE(store->workspaceFileEntries(relative).size() == 2);
    REQUIRE(store->workspaceFileEntries(relative + "/empty").isEmpty());
    REQUIRE_FALSE(store->openWorkspaceFile("../.zinc/zinc.db"));
    REQUIRE_FALSE(store->openWorkspaceFile(relative + "/../note.txt"));
    REQUIRE(pane->setProperty("pickerSession", session));
    auto* picker = pane->findChild<QObject*>("workspaceCopyFilePicker");
    REQUIRE(picker);
    REQUIRE(picker->setProperty("selectedFile", QUrl::fromLocalFile(file.fileName())));
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, QUrl::fromLocalFile(b.path()))));
    REQUIRE(result.toBool());
    REQUIRE(store->workspaceFileEntries().isEmpty());
    REQUIRE(waitUntil([&] { return workspaceTreeRows(window.get()).isEmpty(); }));
    REQUIRE_FALSE(store->openWorkspaceFile(relative + "/note.txt"));
    REQUIRE(QMetaObject::invokeMethod(picker, "accepted"));
    REQUIRE_FALSE(store->documentImportBusy());
    REQUIRE(store->workspaceDocuments().isEmpty());
}

TEST_CASE("Main edits Markdown files from the page tree, places them and links files from slash commands", "[workspace][workspace-file-pages-ui]") {
    zinc::ui::registerQmlTypes();
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir a, source;
    const auto write = [](const QString& path, const QByteArray& bytes) {
        QFile file(path);
        REQUIRE(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        REQUIRE(file.write(bytes) == bytes.size());
    };
    const auto read = [](const QString& path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("<missing>");
    };
    write(source.filePath("notes.md"), "---\ntitle: Notes\n---\n\nFirst\n");
    write(source.filePath("photo.png"), "png bytes");
    QQmlEngine engine;
    engine.rootContext()->setContextProperty("gammaRaySafeMode", true);
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(a.path())));
    const auto home = store->createPage("Home", "", "", 0, 0);
    const auto id = store->copyDocumentToWorkspace(QUrl::fromLocalFile(source.filePath("notes.md")));
    REQUIRE_FALSE(id.isEmpty());
    const auto pageId = "doc:" + id;
    const auto path = a.filePath("files/" + id + "/notes.md");
    QQmlComponent component(&engine);
    component.setData("import zinc\nMain {}", QUrl());
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> window(component.create());
    REQUIRE(window);
    REQUIRE(window->setProperty("width", 1100));
    const auto waitUntil = [](const auto& condition) {
        QElapsedTimer timer;
        timer.start();
        while (!condition() && timer.elapsed() < 10000) QTest::qWait(10);
        return condition();
    };
    auto rootObject = engine.newQObject(window.get());
    const auto currentPageId = [&] { return rootObject.property("currentPage").property("id").toString(); };
    QVariant result;

    // Tapping a Markdown row under Files opens it as a page in the editor, with its file name as a fixed title.
    REQUIRE(waitUntil([&] { return !workspaceTreeRow(window.get(), "file", "documentId", id).isEmpty(); }));
    const auto row = workspaceTreeRow(window.get(), "file", "documentId", id);
    REQUIRE(row.value("icon").toString() == "📝");
    REQUIRE(QMetaObject::invokeMethod(activePageTree(window.get()), "handleRowTap", Q_ARG(QVariant, "file"),
        Q_ARG(QVariant, ""), Q_ARG(QVariant, row.value("notebookId")), Q_ARG(QVariant, row.value("title"))));
    REQUIRE(waitUntil([&] { return currentPageId() == pageId; }));
    auto* editor = rootObject.property("blockEditor").toQObject();
    REQUIRE(editor);
    REQUIRE(waitUntil([&] { return editor->property("pageId").toString() == pageId; }));
    auto* title = editor->findChild<QObject*>("titleInput");
    REQUIRE(title);
    REQUIRE(title->property("text").toString() == "notes");
    REQUIRE(title->property("readOnly").toBool());

    // Editing and flushing writes the file; front matter keeps its exact bytes.
    REQUIRE(QMetaObject::invokeMethod(editor, "loadFromMarkdown", Q_ARG(QVariant, "---\n\ntitle: Notes\n\n---\n\nEdited in Zinc\n")));
    REQUIRE(editor->setProperty("dirty", true));
    REQUIRE(QMetaObject::invokeMethod(window.get(), "flushAllEditors", Q_RETURN_ARG(QVariant, result)));
    REQUIRE(result.toBool());
    REQUIRE(read(path) == "---\ntitle: Notes\n---\n\nEdited in Zinc\n");

    // Placing the file moves it from Files into the notebook as a page row.
    REQUIRE(store->setFilePagePlacement(pageId, store->defaultNotebookId(), "", 0));
    REQUIRE(waitUntil([&] { return workspaceTreeRow(window.get(), "file", "documentId", id).isEmpty(); }));
    QVariant index;
    REQUIRE(QMetaObject::invokeMethod(activePageTree(window.get()), "indexOfPageId", Q_RETURN_ARG(QVariant, index), Q_ARG(QVariant, pageId)));
    REQUIRE(index.toInt() >= 0);
    REQUIRE(QMetaObject::invokeMethod(activePageTree(window.get()), "canTransferTreeNode", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, "page"), Q_ARG(QVariant, pageId)));
    REQUIRE(result.toBool());
    // Dropping a note onto the file page is refused: file pages are leaves.
    REQUIRE(QMetaObject::invokeMethod(activePageTree(window.get()), "movePageTo", Q_ARG(QVariant, "page"),
        Q_ARG(QVariant, pageId), Q_ARG(QVariant, ""), Q_ARG(QVariant, home)));
    REQUIRE(store->getPage(home).value("parentId").toString().isEmpty());

    // /File copies the picked file into the workspace and links it in place of the slash token.
    REQUIRE(QMetaObject::invokeMethod(window.get(), "navigateToPage", Q_RETURN_ARG(QVariant, result), Q_ARG(QVariant, home), Q_ARG(QVariant, QVariantMap{})));
    REQUIRE(waitUntil([&] { return editor->property("pageId").toString() == home; }));
    REQUIRE(QMetaObject::invokeMethod(editor, "loadFromMarkdown", Q_ARG(QVariant, "/file")));
    auto* slashMenu = editor->findChild<QObject*>("slashMenu");
    REQUIRE(slashMenu);
    REQUIRE(slashMenu->setProperty("currentBlockIndex", 0));
    REQUIRE(editor->setProperty("pendingSlashBlockIndex", 0));
    REQUIRE(editor->setProperty("pendingSlashReplaceStart", 0));
    REQUIRE(editor->setProperty("pendingSlashReplaceEnd", 5));
    const QVariantMap fileCommand{{"type", "workspaceFile"}, {"folder", false}, {"link", false}, {"label", "File"}};
    REQUIRE(QMetaObject::invokeMethod(slashMenu, "commandSelected", Q_ARG(QVariant, fileCommand)));
    auto* pane = window->findChild<QObject*>("desktopWorkspaceFiles");
    auto* picker = pane->findChild<QObject*>("workspaceCopyFilePicker");
    REQUIRE(picker);
    REQUIRE(picker->setProperty("selectedFile", QUrl::fromLocalFile(source.filePath("photo.png"))));
    REQUIRE(QMetaObject::invokeMethod(picker, "accepted"));
    REQUIRE(waitUntil([&] { return store->workspaceDocuments().size() == 2 && !store->documentImportBusy(); }));
    QString photoId;
    for (const auto& value : store->workspaceDocuments())
        if (value.toMap().value("name") == "photo.png") photoId = value.toMap().value("documentId").toString();
    REQUIRE(QMetaObject::invokeMethod(window.get(), "flushAllEditors", Q_RETURN_ARG(QVariant, result)));
    REQUIRE(waitUntil([&] { return store->getPageContentMarkdown(home).contains("zinc://page/doc:" + photoId); }));
    REQUIRE_FALSE(store->getPageContentMarkdown(home).contains("/file"));

    // Following a link to a non-Markdown file opens it in its default application.
    WorkspaceFileHandler handler;
    QDesktopServices::setUrlHandler("file", &handler, "open");
    const auto resetHandler = qScopeGuard([] { QDesktopServices::unsetUrlHandler("file"); });
    REQUIRE(QMetaObject::invokeMethod(window.get(), "navigateToPage", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, "doc:" + photoId), Q_ARG(QVariant, QVariantMap{})));
    REQUIRE(handler.opened.toLocalFile() == a.filePath("files/" + photoId + "/photo.png"));
    REQUIRE(currentPageId() == home);
}

TEST_CASE("Main refreshes edited managed files asynchronously without changing their identity", "[workspace][workspace-document-refresh]") {
    zinc::ui::registerQmlTypes();
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir workspace, replacement, source;
    REQUIRE(QDir().mkpath(source.filePath("Project/empty")));
    QFile input(source.filePath("Project/.binary"));
    REQUIRE(input.open(QIODevice::WriteOnly));
    REQUIRE(input.write(QByteArray::fromHex("0001ff")) == 3);
    input.close();
    QQmlEngine engine;
    engine.rootContext()->setContextProperty("gammaRaySafeMode", true);
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(workspace.path())));
    const auto id = store->copyDocumentToWorkspace(QUrl::fromLocalFile(source.filePath("Project")));
    REQUIRE_FALSE(id.isEmpty());
    const auto baseline = store->workspaceDocuments().first().toMap().value("contentHash").toString();
    const auto relative = store->workspaceDocuments().first().toMap().value("relativePath").toString();
    QFile copied(workspace.filePath("files/" + relative + "/.binary"));
    REQUIRE(copied.open(QIODevice::WriteOnly));
    REQUIRE(copied.write(QByteArray::fromHex("00ff00010203")) == 6);
    copied.close();
    QQmlComponent component(&engine);
    component.setData("import zinc\nMain {}", QUrl());
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> window(component.create());
    REQUIRE(window);
    window->setProperty("width", GENERATE(480, 1100));
    QCoreApplication::processEvents();
    auto* pane = window->findChild<QObject*>(window->property("isMobile").toBool()
        ? "mobileWorkspaceFiles" : "desktopWorkspaceFiles");
    REQUIRE(pane);
    // Refresh lives in the Zinc menu's File submenu, not as a pane button.
    REQUIRE_FALSE(pane->findChild<QObject*>("workspaceFilesRefresh"));
    auto* refresh = window->findChild<QObject*>("zincRefreshFilesMenuItem");
    REQUIRE(refresh);
    REQUIRE(refresh->property("enabled").toBool());
    const auto wait = [&] {
        QElapsedTimer timer;
        timer.start();
        while (store->documentImportBusy() && timer.elapsed() < 10000) QTest::qWait(10);
        REQUIRE_FALSE(store->documentImportBusy());
    };
    const auto currentHash = [&] { return store->workspaceDocuments().first().toMap().value("contentHash").toString(); };
    QSignalSpy completed(store, SIGNAL(documentRefreshFinished(bool,int)));
    REQUIRE(completed.isValid());
    REQUIRE(QMetaObject::invokeMethod(refresh, "triggered"));
    REQUIRE(store->documentImportBusy());
    REQUIRE_FALSE(store->startDocumentImport(QUrl::fromLocalFile(input.fileName())));
    QVariant result;
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, QUrl::fromLocalFile(replacement.path()))));
    REQUIRE_FALSE(result.toBool());
    wait();
    REQUIRE(completed.size() == 1);
    REQUIRE(completed.last()[0].toBool());
    REQUIRE(completed.last()[1].toInt() == 1);
    REQUIRE(currentHash() != baseline);
    REQUIRE(store->workspaceDocuments().first().toMap().value("documentId").toString() == id);
    REQUIRE(pane->property("refreshSummary").toString().contains("1 updated"));
    REQUIRE(copied.open(QIODevice::ReadOnly));
    REQUIRE(copied.readAll() == QByteArray::fromHex("00ff00010203"));
    copied.close();
    REQUIRE(QMetaObject::invokeMethod(refresh, "triggered"));
    wait();
    REQUIRE(completed.last()[1].toInt() == 0);
    const auto editedHash = currentHash();
    REQUIRE(QDir().mkdir(workspace.filePath("files/" + relative + "/new-empty")));
    REQUIRE(QMetaObject::invokeMethod(refresh, "triggered"));
    store->cancelDocumentImport();
    wait();
    REQUIRE_FALSE(completed.last()[0].toBool());
    REQUIRE(currentHash() == editedHash);
    REQUIRE(QMetaObject::invokeMethod(refresh, "triggered"));
    wait();
    REQUIRE(completed.last()[0].toBool());
    REQUIRE(completed.last()[1].toInt() == 1);
    auto folderHash = currentHash();
    QFile otherSource(source.filePath("ZZ.txt"));
    REQUIRE(otherSource.open(QIODevice::WriteOnly));
    REQUIRE(otherSource.write("before") == 6);
    otherSource.close();
    REQUIRE_FALSE(store->copyDocumentToWorkspace(QUrl::fromLocalFile(otherSource.fileName())).isEmpty());
    const auto other = store->workspaceDocuments().last().toMap();
    const auto otherHash = other.value("contentHash").toString();
    QFile otherCopy(workspace.filePath("files/" + other.value("relativePath").toString()));
    REQUIRE(otherCopy.open(QIODevice::WriteOnly));
    otherCopy.write("after");
    otherCopy.close();
    REQUIRE(copied.open(QIODevice::WriteOnly));
    copied.write("another edit");
    copied.close();
    execute("CREATE TRIGGER fail_document_hash BEFORE UPDATE OF content_hash ON workspace_documents WHEN NEW.name = 'ZZ.txt' BEGIN SELECT RAISE(FAIL, 'hash failure'); END");
    REQUIRE(QMetaObject::invokeMethod(refresh, "triggered"));
    wait();
    REQUIRE_FALSE(completed.last()[0].toBool());
    REQUIRE(currentHash() == folderHash);
    REQUIRE(store->workspaceDocuments().last().toMap().value("contentHash").toString() == otherHash);
    execute("DROP TRIGGER fail_document_hash");
    REQUIRE(QMetaObject::invokeMethod(refresh, "triggered"));
    wait();
    REQUIRE(completed.last()[0].toBool());
    REQUIRE(completed.last()[1].toInt() == 2);
    folderHash = currentHash();
#ifdef Q_OS_UNIX
    REQUIRE(QFile::rename(copied.fileName(), copied.fileName() + ".held"));
    REQUIRE(QFile::link(input.fileName(), copied.fileName()));
    REQUIRE(QMetaObject::invokeMethod(refresh, "triggered"));
    wait();
    REQUIRE_FALSE(completed.last()[0].toBool());
    REQUIRE(currentHash() == folderHash);
    REQUIRE(QFile::remove(copied.fileName()));
    REQUIRE(QFile::rename(copied.fileName() + ".held", copied.fileName()));
    const auto parent = workspace.filePath("files/" + id);
    REQUIRE(QDir().rename(parent, parent + ".held"));
    const auto restore = qScopeGuard([&] {
        QFile::remove(parent);
        QDir().rename(parent + ".held", parent);
    });
    REQUIRE(QFile::link(source.path(), parent));
    REQUIRE(QMetaObject::invokeMethod(refresh, "triggered"));
    wait();
    REQUIRE_FALSE(completed.last()[0].toBool());
    REQUIRE(currentHash() == folderHash);
    REQUIRE(QFile::remove(parent));
    REQUIRE(QDir().rename(parent + ".held", parent));
#endif
    const auto previousCompletions = completed.size();
    bool switched = false;
    const auto switchOnCompletion = QObject::connect(store, &zinc::ui::DataStore::documentImportBusyChanged, window.get(), [&] {
        if (store->documentImportBusy()) return;
        switched = QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
            Q_ARG(QVariant, QUrl::fromLocalFile(replacement.path()))) && result.toBool();
    });
    REQUIRE(QMetaObject::invokeMethod(refresh, "triggered"));
    wait();
    QObject::disconnect(switchOnCompletion);
    REQUIRE(switched);
    REQUIRE(completed.size() == previousCompletions);
    REQUIRE(pane->property("refreshSummary").toString().isEmpty());
    REQUIRE(store->workspaceDocuments().isEmpty());
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, QUrl::fromLocalFile(workspace.path()))));
    REQUIRE(result.toBool());
    REQUIRE(currentHash() == folderHash);
}

TEST_CASE("Main confirms local links without copying targets or leaking stale selections", "[workspace][workspace-links-ui]") {
    zinc::ui::registerQmlTypes();
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir a, b, source;
    const auto target = source.filePath("original.txt");
    QFile file(target);
    REQUIRE(file.open(QIODevice::WriteOnly));
    REQUIRE(file.write("keep original bytes") == 19);
    file.close();
    REQUIRE(QDir().mkdir(source.filePath("folder")));
    QQmlEngine engine;
    engine.rootContext()->setContextProperty("gammaRaySafeMode", true);
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(a.path())));
    QQmlComponent component(&engine);
    component.setData("import zinc\nMain {}", QUrl());
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> window(component.create());
    REQUIRE(window);
    auto* theme = engine.singletonInstance<QObject*>("zinc", "ThemeManager");
    REQUIRE(theme);
    REQUIRE(theme->setProperty("currentMode", 0));
    REQUIRE(window->setProperty("width", GENERATE(480, 1100)));
    QCoreApplication::processEvents();
    auto* pane = window->findChild<QObject*>(window->property("isMobile").toBool()
        ? "mobileWorkspaceFiles" : "desktopWorkspaceFiles");
    REQUIRE(pane);
    auto request = [&](const QString& path) {
        REQUIRE(QMetaObject::invokeMethod(pane, "requestLocalLink", Q_ARG(QVariant, QUrl::fromLocalFile(path))));
    };
    QStringList menuActions;
    for (auto* child : window->findChildren<QObject*>()) {
        if (child->inherits("QQuickMenuItem")) menuActions.append(child->property("text").toString());
    }
    REQUIRE(menuActions.contains("Add File Symbolic Link to Workspace…"));
    REQUIRE(menuActions.contains("Add Folder Symbolic Link to Workspace…"));
    auto* filePicker = pane->findChild<QObject*>("workspaceCopyFilePicker");
    auto* folderPicker = pane->findChild<QObject*>("workspaceCopyFolderPicker");
    REQUIRE(filePicker);
    REQUIRE(folderPicker);
    REQUIRE(pane->setProperty("pickerSession", store->attachmentSessionId()));
    REQUIRE(pane->setProperty("pickerAddsLink", true));
    REQUIRE(filePicker->setProperty("selectedFile", QUrl::fromLocalFile(target)));
    REQUIRE(QMetaObject::invokeMethod(filePicker, "accepted"));
    auto* confirmation = pane->findChild<QObject*>("workspaceLinkConfirmation");
    REQUIRE(confirmation);
#if defined(Q_OS_WIN) || defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    REQUIRE_FALSE(pane->property("linkCapabilityError").toString().isEmpty());
    REQUIRE_FALSE(confirmation->property("visible").toBool());
    REQUIRE(store->localLinks().isEmpty());
#else
    REQUIRE(confirmation->property("visible").toBool());
    auto* warning = confirmation->findChild<QObject*>("workspaceLinkWarning");
    REQUIRE(warning);
    REQUIRE(warning->property("color").value<QColor>() == theme->property("text").value<QColor>());
    auto* background = confirmation->property("background").value<QObject*>();
    REQUIRE(background);
    REQUIRE(background->property("color").value<QColor>() == theme->property("surface").value<QColor>());
    REQUIRE(warning->property("text").toString() == "This link stays on this device and is not synced. Opening or editing linked files accesses the original files outside this workspace.");
    REQUIRE(confirmation->property("width").toReal() <= window->property("width").toReal());
    REQUIRE(store->localLinks().isEmpty());
    REQUIRE(QMetaObject::invokeMethod(confirmation, "reject"));
    REQUIRE(store->localLinks().isEmpty());
    REQUIRE(QDir(a.filePath("links")).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty());
    request(target);
    REQUIRE(QMetaObject::invokeMethod(confirmation, "accept"));
    REQUIRE(store->localLinks().size() == 1);
    const auto id = store->localLinks().first().toMap().value("linkId").toString();
    REQUIRE(QFileInfo(a.filePath("links/" + id)).isSymLink());
    REQUIRE(QFileInfo::exists(target));
    const auto waitFor = [](const auto& condition) {
        QElapsedTimer timer;
        timer.start();
        while (!condition() && timer.elapsed() < 10000) QTest::qWait(10);
        return condition();
    };
    REQUIRE(waitFor([&] { return !workspaceTreeRow(window.get(), "file", "linkId", id).isEmpty(); }));
    auto linkRow = workspaceTreeRow(window.get(), "file", "linkId", id);
    REQUIRE(linkRow.value("icon").toString() == "↗");
    REQUIRE(linkRow.value("title").toString().contains(target));
    REQUIRE(linkRow.value("entry").toMap().value("target").toString() == target);
    WorkspaceFileHandler handler;
    QDesktopServices::setUrlHandler("file", &handler, "open");
    const auto resetHandler = qScopeGuard([] { QDesktopServices::unsetUrlHandler("file"); });
    QVariant result;
    REQUIRE(QMetaObject::invokeMethod(activePageTree(window.get()), "handleRowTap", Q_ARG(QVariant, "file"),
        Q_ARG(QVariant, ""), Q_ARG(QVariant, linkRow.value("notebookId")), Q_ARG(QVariant, linkRow.value("title"))));
    REQUIRE(handler.opened == QUrl::fromLocalFile(target));
    REQUIRE(QMetaObject::invokeMethod(pane, "showPicker", Q_ARG(QVariant, true), Q_ARG(QVariant, true)));
    REQUIRE(folderPicker->setProperty("selectedFolder", QUrl::fromLocalFile(source.filePath("folder"))));
    REQUIRE(QMetaObject::invokeMethod(folderPicker, "accepted"));
    REQUIRE(confirmation->property("visible").toBool());
    INFO("Selected folder: " << folderPicker->property("selectedFolder").toUrl().toString().toStdString());
    INFO("Pending link: " << pane->property("pendingLinkSource").toUrl().toString().toStdString());
    REQUIRE(pane->property("pendingLinkSource").toUrl() == QUrl::fromLocalFile(source.filePath("folder")));
    REQUIRE(pane->property("linkSession").toString() == store->attachmentSessionId());
    REQUIRE(store->localLinks().size() == 1);
    QSignalSpy linkErrors(store, &zinc::ui::DataStore::error);
    REQUIRE(QMetaObject::invokeMethod(confirmation, "accept"));
    if (!linkErrors.isEmpty()) INFO(linkErrors.first().first().toString().toStdString());
    REQUIRE(store->localLinks().size() == 2);
    REQUIRE(store->workspaceDocuments().isEmpty());
    REQUIRE(store->getPagesForSync().isEmpty());
    REQUIRE(store->getPageManifest().isEmpty());
    REQUIRE(store->getAttachmentManifest().isEmpty());
    QTemporaryDir exported;
    REQUIRE(store->exportNotebooks({}, QUrl::fromLocalFile(exported.path()), "markdown", true));
    REQUIRE_FALSE(QDir(exported.path()).exists("links"));
    REQUIRE_FALSE(QDir(exported.path()).exists("original.txt"));
    request(target);
    const auto retiredSession = store->attachmentSessionId();
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, QUrl::fromLocalFile(b.path()))));
    REQUIRE(result.toBool());
    REQUIRE_FALSE(confirmation->property("visible").toBool());
    REQUIRE(QMetaObject::invokeMethod(confirmation, "accepted"));
    REQUIRE(store->localLinks().isEmpty());
    REQUIRE(pane->setProperty("pickerSession", retiredSession));
    REQUIRE(pane->setProperty("pickerAddsLink", true));
    auto* picker = pane->findChild<QObject*>("workspaceCopyFilePicker");
    REQUIRE(picker);
    REQUIRE(picker->setProperty("selectedFile", QUrl::fromLocalFile(target)));
    REQUIRE(QMetaObject::invokeMethod(picker, "accepted"));
    REQUIRE_FALSE(confirmation->property("visible").toBool());
    REQUIRE(store->localLinks().isEmpty());
    REQUIRE(QFile::remove(target));
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, QUrl::fromLocalFile(a.path()))));
    REQUIRE(result.toBool());
    REQUIRE(store->localLinks().size() == 2);
    REQUIRE(waitFor([&] {
        const auto row = workspaceTreeRow(window.get(), "file", "linkId", id);
        return !row.isEmpty() && !row.value("entry").toMap().value("available").toBool();
    }));
    linkRow = workspaceTreeRow(window.get(), "file", "linkId", id);
    REQUIRE(linkRow.value("title").toString().contains("(unavailable)"));
    // The row's context menu offers Remove link for the broken reference.
    REQUIRE(QMetaObject::invokeMethod(activePageTree(window.get()), "openContextMenu", Q_ARG(QVariant, "file"),
        Q_ARG(QVariant, ""), Q_ARG(QVariant, linkRow.value("notebookId")), Q_ARG(QVariant, linkRow.value("title"))));
    auto* removeItem = activePageTree(window.get())->findChild<QObject*>("pageTreeFileRemoveLinkMenuItem");
    REQUIRE(removeItem);
    REQUIRE(removeItem->property("visible").toBool());
    REQUIRE_FALSE(activePageTree(window.get())->findChild<QObject*>("pageTreeFileDeleteMenuItem")->property("visible").toBool());
    REQUIRE(QMetaObject::invokeMethod(removeItem, "triggered"));
    REQUIRE(store->localLinks().size() == 1);
    REQUIRE_FALSE(QFileInfo(a.filePath("links/" + id)).isSymLink());
    const auto folderLinkId = store->localLinks().first().toMap().value("linkId").toString();
    REQUIRE(QMetaObject::invokeMethod(pane, "removeLink", Q_ARG(QVariant, folderLinkId)));
    REQUIRE(store->localLinks().isEmpty());
    REQUIRE(QFileInfo(source.filePath("folder")).isDir());
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, QUrl::fromLocalFile(b.path()))));
    REQUIRE(result.toBool());
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, QUrl::fromLocalFile(a.path()))));
    REQUIRE(result.toBool());
    REQUIRE(store->localLinks().isEmpty());
    request(source.filePath("folder"));
    REQUIRE(QMetaObject::invokeMethod(window.get(), "closeWorkspace", Q_RETURN_ARG(QVariant, result)));
    REQUIRE(result.toBool());
    REQUIRE_FALSE(confirmation->property("visible").toBool());
    REQUIRE(QMetaObject::invokeMethod(confirmation, "accepted"));
    REQUIRE(store->localLinks().isEmpty());
#endif
}

TEST_CASE("Destroying a datastore cancels its document worker before releasing the workspace", "[workspace][workspace-documents-ui]") {
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir workspace, source;
    const bool refreshing = GENERATE(false, true);
    QFile file(source.filePath("large.bin"));
    REQUIRE(file.open(QIODevice::WriteOnly));
    REQUIRE(file.resize(8 * 1024 * 1024));
    file.close();
    {
        zinc::ui::DataStore store;
        REQUIRE(store.openAndRememberWorkspace(QUrl::fromLocalFile(workspace.path())));
        if (refreshing) {
            REQUIRE_FALSE(store.copyDocumentToWorkspace(QUrl::fromLocalFile(file.fileName())).isEmpty());
            REQUIRE(store.startDocumentRefresh());
        } else {
            REQUIRE(store.startDocumentImport(QUrl::fromLocalFile(file.fileName())));
        }
        REQUIRE_FALSE(store.closeAndRememberWorkspace());
    }
    zinc::ui::DataStore restarted;
    REQUIRE(restarted.openAndRememberWorkspace(QUrl::fromLocalFile(workspace.path())));
    REQUIRE(restarted.workspaceDocuments().size() == (refreshing ? 1 : 0));
    REQUIRE(QDir(workspace.filePath(".zinc/local/document-staging")).entryList(QDir::NoDotAndDotDot | QDir::AllEntries).isEmpty());
    REQUIRE(QDir(workspace.filePath("files")).entryList(QDir::NoDotAndDotDot | QDir::AllEntries).size() == (refreshing ? 1 : 0));
}

TEST_CASE("Managed document copies preserve bytes structure and workspace identity", "[workspace][workspace-documents]") {
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir a, b, source;
    REQUIRE(QDir().mkpath(source.filePath("Project/nested/empty")));
    const QByteArray bytes("\0binary\xff", 8);
    QFile input(source.filePath("Project/nested/.hidden"));
    REQUIRE(input.open(QIODevice::WriteOnly));
    REQUIRE(input.write(bytes) == bytes.size());
    input.close();
    zinc::ui::DataStore store;
    REQUIRE(store.openAndRememberWorkspace(QUrl::fromLocalFile(a.path())));
    const auto note = store.createPage("A note", "", "", 0, 0);
    REQUIRE_FALSE(note.isEmpty());
    const auto documentId = store.copyDocumentToWorkspace(QUrl::fromLocalFile(source.filePath("Project")));
    REQUIRE_FALSE(documentId.isEmpty());
    const auto documents = store.workspaceDocuments();
    REQUIRE(documents.size() == 1);
    const auto document = documents[0].toMap();
    REQUIRE(document.value("documentId").toString() == documentId);
    REQUIRE(document.value("name").toString() == "Project");
    REQUIRE(document.value("isDirectory").toBool());
    REQUIRE_FALSE(store.resetDatabase());
    REQUIRE(store.isReady());
    REQUIRE(store.workspaceDocuments().size() == 1);
    REQUIRE(store.getPagesForSync().size() == 1);
    REQUIRE(store.getPageManifest().size() == 1);
    REQUIRE(store.getAttachmentManifest().isEmpty());
    QTemporaryDir exported;
    REQUIRE(store.exportNotebooks({}, QUrl::fromLocalFile(exported.path()), "markdown", true));
    REQUIRE_FALSE(QDir(exported.path()).exists("files"));
    REQUIRE_FALSE(QDir(exported.path()).exists("Project"));
    const auto copiedPath = a.filePath("files/" + document.value("relativePath").toString());
    REQUIRE(QDir(copiedPath + "/nested/empty").exists());
    QFile copied(copiedPath + "/nested/.hidden");
    REQUIRE(copied.open(QIODevice::ReadOnly));
    REQUIRE(copied.readAll() == bytes);
    REQUIRE(store.copyDocumentToWorkspace(QUrl::fromLocalFile(source.filePath("Project"))).isEmpty());
    REQUIRE(store.workspaceDocuments().size() == 1);
    REQUIRE(store.copyDocumentToWorkspace(QUrl::fromLocalFile(a.path())).isEmpty());
    REQUIRE(store.copyDocumentToWorkspace(QUrl::fromLocalFile(QFileInfo(a.path()).absolutePath())).isEmpty());
    REQUIRE(store.openAndRememberWorkspace(QUrl::fromLocalFile(b.path())));
    REQUIRE(store.workspaceDocuments().isEmpty());
    REQUIRE(store.openAndRememberWorkspace(QUrl::fromLocalFile(a.path())));
    REQUIRE(store.workspaceDocuments()[0].toMap().value("documentId").toString() == documentId);
    REQUIRE(store.closeAndRememberWorkspace());
    REQUIRE(store.workspaceDocuments().isEmpty());
    REQUIRE(store.copyDocumentToWorkspace(QUrl::fromLocalFile(source.filePath("Project"))).isEmpty());
    REQUIRE(QFile::exists(source.filePath("Project/nested/.hidden")));
}

TEST_CASE("Managed documents converge through updates conflicts deletion and restore", "[workspace][workspace-document-convergence]") {
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir a, b, source;
    const auto write = [](const QString& path, const QByteArray& bytes) {
        QFile file(path);
        REQUIRE(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        REQUIRE(file.write(bytes) == bytes.size());
    };
    const auto read = [](const QString& path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("<missing>");
    };
    write(source.filePath("doc.txt"), "v1");
    zinc::ui::DataStore store;
    const auto open = [&](const QTemporaryDir& dir) { REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(dir.path()))); };
    // Send exactly what SyncController sends for Send/Send changes: actual bytes with keep-both semantics.
    const auto exchange = [&](const QTemporaryDir& from, const QTemporaryDir& to, const QString& id) {
        open(from);
        auto payload = QJsonDocument::fromJson(store.documentPayload(id, true)).object();
        REQUIRE_FALSE(payload.isEmpty());
        payload["keepBoth"] = true;
        open(to);
        return store.applyIncomingDocument(QJsonDocument(payload).toJson(QJsonDocument::Compact), store.attachmentSessionId(), true);
    };
    const auto original = [&](const QTemporaryDir& dir, const QString& id) { return dir.filePath("files/" + id + "/doc.txt"); };
    const auto ids = [&] {
        QStringList result;
        for (const auto& value : store.workspaceDocuments()) result.append(value.toMap().value("documentId").toString());
        result.sort();
        return result;
    };
    const auto trashFiles = [](const QTemporaryDir& dir) {
        QStringList files;
        QDirIterator it(dir.filePath(".zinc/trash"), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
        while (it.hasNext()) files.append(it.next());
        return files;
    };

    open(a);
    const auto id = store.copyDocumentToWorkspace(QUrl::fromLocalFile(source.filePath("doc.txt")));
    REQUIRE_FALSE(id.isEmpty());
    REQUIRE(exchange(a, b, id) == "created");
    REQUIRE(read(original(b, id)) == "v1");

    // An unconflicted sender edit (no Refresh) updates the receiver's original instead of adding a version.
    write(original(a, id), "v2");
    REQUIRE(exchange(a, b, id) == "updated");
    REQUIRE(read(original(b, id)) == "v2");
    REQUIRE(ids() == QStringList{id});
    REQUIRE(trashFiles(b).size() == 1);
    REQUIRE(read(trashFiles(b)[0]) == "v1");
    REQUIRE(exchange(a, b, id) == "current");
    REQUIRE(exchange(b, a, id) == "current");

    // Updates flow both ways; a stale resend never creates a version.
    open(a);
    const auto stale = store.documentPayload(id, true);
    write(original(b, id), "v3");
    REQUIRE(exchange(b, a, id) == "updated");
    REQUIRE(read(original(a, id)) == "v3");
    REQUIRE(store.applyIncomingDocument(stale, store.attachmentSessionId(), true) == "current");
    REQUIRE(read(original(a, id)) == "v3");
    REQUIRE(ids() == QStringList{id});

    // Concurrent edits preserve both, then converge on the same documents once one side resolves.
    write(original(a, id), "a4");
    write(original(b, id), "b4");
    REQUIRE(exchange(a, b, id) == "version");
    REQUIRE(read(original(b, id)) == "b4");
    REQUIRE(ids().size() == 2);
    const auto versionA = QUuid::createUuidV5(QUuid(id), [&] {
        open(a);
        return QJsonDocument::fromJson(store.documentPayload(id, true)).object().value("contentHash").toString().toUtf8();
    }()).toString(QUuid::WithoutBraces);
    open(b);
    REQUIRE(ids().contains(versionA));
    REQUIRE(exchange(a, b, id) == "current");
    open(b);
    REQUIRE(ids().size() == 2);
    // B resolved to its own content; A's edit stays available as the same preserved version on both sides.
    REQUIRE(exchange(b, a, id) == "updated");
    REQUIRE(read(original(a, id)) == "b4");
    REQUIRE(ids().contains(versionA));
    REQUIRE(ids().size() == 2);
    REQUIRE(exchange(b, a, versionA) == "current");
    REQUIRE(exchange(a, b, versionA) == "current");
    REQUIRE(exchange(a, b, id) == "current");
    open(a);
    const auto idsA = ids();
    open(b);
    REQUIRE(ids() == idsA);

    // Round-tripped versions are not duplicated when their content is the receiver's original.
    write(original(a, id), "a5");
    write(original(b, id), "b5");
    REQUIRE(exchange(a, b, id) == "version");
    const auto versionA5 = QUuid::createUuidV5(QUuid(id), [&] {
        open(a);
        return QJsonDocument::fromJson(store.documentPayload(id, true)).object().value("contentHash").toString().toUtf8();
    }()).toString(QUuid::WithoutBraces);
    REQUIRE(exchange(b, a, versionA5) == "current");
    open(a);
    REQUIRE_FALSE(ids().contains(versionA5));
    REQUIRE(exchange(b, a, id) == "updated");
    REQUIRE(read(original(a, id)) == "b5");
    REQUIRE(ids().contains(versionA5));
    REQUIRE(read(a.filePath("files/" + versionA5 + "/doc (version " + QString(QJsonDocument::fromJson([&] {
        open(b); return store.documentPayload(versionA5, true); }()).object().value("versionHash").toString().left(12)) + ").txt")) == "a5");

    // Deletion propagates as a recoverable tombstone and restore propagates back.
    open(a);
    REQUIRE(store.deleteWorkspaceDocument(id));
    REQUIRE_FALSE(ids().contains(id));
    REQUIRE_FALSE(QFileInfo::exists(a.filePath("files/" + id)));
    REQUIRE(store.trashedDocuments().size() == 1);
    REQUIRE(exchange(a, b, id) == "deleted");
    REQUIRE_FALSE(ids().contains(id));
    REQUIRE(store.trashedDocuments().size() == 1);
    REQUIRE(exchange(a, b, id) == "current");
    REQUIRE(store.restoreWorkspaceDocument(id));
    REQUIRE(read(original(b, id)) == "b5");
    REQUIRE(store.trashedDocuments().isEmpty());
    REQUIRE(exchange(b, a, id) == "updated");
    REQUIRE(read(original(a, id)) == "b5");

    // An edit beats a delete, and the edited copy later resurrects the deleted document.
    open(a);
    REQUIRE(store.deleteWorkspaceDocument(id));
    write(original(b, id), "b6");
    REQUIRE(exchange(a, b, id) == "kept");
    REQUIRE(read(original(b, id)) == "b6");
    REQUIRE(exchange(b, a, id) == "updated");
    REQUIRE(read(original(a, id)) == "b6");

    // Seen states persist across reopen.
    open(b);
    open(a);
    REQUIRE(exchange(a, b, id) == "current");

    // Independently imported equal names are distinct documents.
    write(source.filePath("same.txt"), "from a");
    open(a);
    const auto sameA = store.copyDocumentToWorkspace(QUrl::fromLocalFile(source.filePath("same.txt")));
    REQUIRE_FALSE(sameA.isEmpty());
    write(source.filePath("same.txt"), "from b");
    open(b);
    const auto sameB = store.copyDocumentToWorkspace(QUrl::fromLocalFile(source.filePath("same.txt")));
    REQUIRE_FALSE(sameB.isEmpty());
    REQUIRE(exchange(a, b, sameA) == "created");
    REQUIRE(read(b.filePath("files/" + sameA + "/same.txt")) == "from a");
    REQUIRE(read(b.filePath("files/" + sameB + "/same.txt")) == "from b");

    // Comparing with an oversized existing copy reports receiver wording, not sender limits.
    open(b);
    QFile large(original(b, id));
    REQUIRE(large.open(QIODevice::WriteOnly | QIODevice::Truncate));
    REQUIRE(large.resize(9 * 1024 * 1024));
    large.close();
    QSignalSpy errors(&store, &zinc::ui::DataStore::error);
    REQUIRE(exchange(a, b, id) == "version");
    for (const auto& error : errors) REQUIRE_FALSE(error[0].toString().contains("Cannot send"));
}

TEST_CASE("Copied and linked Markdown files edit as pages and their tree placement syncs", "[workspace][workspace-file-pages]") {
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir a, b, source;
    const auto write = [](const QString& path, const QByteArray& bytes) {
        QFile file(path);
        REQUIRE(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        REQUIRE(file.write(bytes) == bytes.size());
    };
    const auto read = [](const QString& path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("<missing>");
    };
    // Windows line endings, front matter and a lazily continued quote: none may be rewritten by an edit elsewhere.
    const QByteArray original = "---\r\ntitle: Notes\r\n---\r\n\r\n> quoted\r\nlazily\r\n\r\nHello\r\n";
    write(source.filePath("notes.md"), original);
    write(source.filePath("photo.png"), "png");
    zinc::ui::DataStore store;
    zinc::ui::MarkdownBlocks codec;
    const auto open = [&](const QTemporaryDir& dir) { REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(dir.path()))); };
    const auto exchange = [&](const QTemporaryDir& from, const QTemporaryDir& to, const QString& id) {
        open(from);
        const auto payload = store.documentPayload(id, true);
        REQUIRE_FALSE(payload.isEmpty());
        open(to);
        return store.applyIncomingDocument(payload, store.attachmentSessionId(), true);
    };
    const auto placedIds = [&] {
        QStringList ids;
        for (const auto& value : store.filePages()) ids.append(value.toMap().value("pageId").toString());
        return ids;
    };

    open(b);
    REQUIRE_FALSE(store.createPage("Note on B", "", "", 0, 0).isEmpty());
    open(a);
    REQUIRE_FALSE(store.createPage("Note on A", "", "", 0, 0).isEmpty());
    const auto id = store.copyDocumentToWorkspace(QUrl::fromLocalFile(source.filePath("notes.md")));
    const auto imageId = store.copyDocumentToWorkspace(QUrl::fromLocalFile(source.filePath("photo.png")));
    REQUIRE_FALSE(id.isEmpty());
    const auto pageId = "doc:" + id;
    const auto path = a.filePath("files/" + id + "/notes.md");
    QString entryPageId, imagePageId;
    for (const auto& value : store.workspaceFileEntries()) {
        const auto entry = value.toMap();
        (entry.value("documentId") == id ? entryPageId : imagePageId) = store.filePageIdForEntry(entry);
    }
    REQUIRE(entryPageId == pageId);
    REQUIRE(imagePageId.isEmpty());  // only Markdown opens in Zinc; other files use their default application
    REQUIRE(store.getPage(pageId).value("title").toString() == "notes");
    REQUIRE(store.getPage(pageId).value("isFilePage").toBool());

    // The block editor sees LF text, and an edit to one block leaves every other byte alone.
    const auto loaded = store.getPageContentMarkdown(pageId);
    REQUIRE(loaded == "---\ntitle: Notes\n---\n\n> quoted\nlazily\n\nHello\n");
    auto edited = codec.serializeContent(codec.parse(loaded));
    edited.replace("Hello", "Hello from Zinc");
    REQUIRE(store.savePageContentMarkdown(pageId, edited));
    REQUIRE(read(path) == QByteArray(original).replace("Hello", "Hello from Zinc"));
    REQUIRE(store.getPageContentMarkdown(pageId) == edited);  // the editor's own text, so saves are recognized
    REQUIRE(store.savePageContentMarkdown(pageId, edited));   // unchanged text writes nothing

    // Edits are new document heads: the receiver creates, then fast-forwards.
    REQUIRE(exchange(a, b, id) == "created");
    open(a);
    // After reopening, the editor loads the file's text again.
    REQUIRE(store.getPageContentMarkdown(pageId) == QString::fromUtf8(read(path)).replace("\r\n", "\n"));
    edited.replace("Hello from Zinc", "Second edit");
    REQUIRE(store.savePageContentMarkdown(pageId, edited));
    REQUIRE(exchange(a, b, id) == "updated");
    REQUIRE(read(b.filePath("files/" + id + "/notes.md")).contains("Second edit\r\n"));

    // A change made outside Zinc after loading is kept in trash before Zinc's save replaces it.
    open(a);
    REQUIRE_FALSE(store.getPageContentMarkdown(pageId).isEmpty());
    write(path, "external\n");
    REQUIRE(store.savePageContentMarkdown(pageId, edited + "\nMore\n"));
    QStringList backups;
    QDirIterator it(a.filePath(".zinc/trash/external-edits"), QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) backups.append(it.next());
    REQUIRE(backups.size() == 1);
    REQUIRE(read(backups[0]) == "external\n");
    REQUIRE(read(path).contains("More"));
    REQUIRE(exchange(a, b, id) == "updated");
    open(a);

    // File pages never become note rows, cannot be renamed and cannot hold notes.
    REQUIRE_FALSE(store.renamePage(pageId, "Renamed"));
    QSqlQuery rows(QSqlDatabase::database("zinc_datastore"));
    REQUIRE(rows.exec("SELECT COUNT(*) FROM pages WHERE id LIKE 'doc:%' OR id LIKE 'link:%'"));
    REQUIRE(rows.next());
    REQUIRE(rows.value(0).toInt() == 0);
    rows.finish();
    REQUIRE(store.createPage("Child", pageId, "", 1, 0).isEmpty());

    // Placement: a copied Markdown file moves into a notebook, and the move syncs without resending content.
    const auto notebook = store.defaultNotebookId();
    REQUIRE_FALSE(store.getNotebook(notebook).isEmpty());
    REQUIRE(placedIds().isEmpty());
    REQUIRE(store.setFilePagePlacement(pageId, notebook, "", 5));
    REQUIRE(placedIds() == QStringList{pageId});
    REQUIRE(store.getPage(pageId).value("notebookId").toString() == notebook);
    REQUIRE_FALSE(store.setFilePagePlacement("doc:" + imageId, notebook, "", 0));
    REQUIRE(exchange(a, b, id) == "current");
    REQUIRE(placedIds() == QStringList{pageId});
    REQUIRE(store.getPage(pageId).value("sortOrder").toInt() == 5);
    // A notebook that does not exist on this device leaves the file under Files until it arrives.
    open(a);
    const auto onlyOnA = store.createNotebook("Only on A");
    REQUIRE(store.setFilePagePlacement(pageId, onlyOnA, "", 0));
    REQUIRE(exchange(a, b, id) == "current");
    REQUIRE(placedIds().isEmpty());
    // The newer move wins; an older placement arriving later is ignored.
    open(a);
    const auto older = store.documentPayload(id, true);
    REQUIRE(store.setFilePagePlacement(pageId, "", "", 0));
    REQUIRE(exchange(a, b, id) == "current");
    REQUIRE(store.applyIncomingDocument(older, store.attachmentSessionId(), true) == "current");
    REQUIRE(placedIds().isEmpty());
    // Tree saves route file pages to placement and keep notes out from under them.
    QVariantMap treeRow{{"pageId", pageId}, {"notebookId", notebook}, {"parentId", QString()}, {"sortOrder", 2}};
    store.updatePageTreePlacements({treeRow});
    REQUIRE(placedIds() == QStringList{pageId});
    const auto noteId = ownPages(store).first().toMap().value("pageId").toString();
    store.updatePageTreePlacements({QVariantMap{{"pageId", noteId}, {"notebookId", notebook}, {"parentId", pageId}, {"sortOrder", 0}}});
    REQUIRE(store.getPage(noteId).value("parentId").toString().isEmpty());
    REQUIRE(store.transferTreeNode("page", pageId, "notebook", notebook, false) == pageId);
    REQUIRE(store.transferTreeNode("page", pageId, "notebook", notebook, true).isEmpty());

    // A linked Markdown file edits its original target; the link stays a link.
    write(source.filePath("linked.md"), "Linked\n");
    open(a);
    const auto linkId = store.createLocalLink(QUrl::fromLocalFile(source.filePath("linked.md")));
    REQUIRE_FALSE(linkId.isEmpty());
    const auto linkPage = "link:" + linkId;
    REQUIRE(store.getPageContentMarkdown(linkPage) == "Linked\n");
    REQUIRE(store.savePageContentMarkdown(linkPage, "Linked and edited\n"));
    REQUIRE(read(source.filePath("linked.md")) == "Linked and edited\n");
    REQUIRE(QFileInfo(a.filePath("links/" + linkId)).isSymLink());
    REQUIRE_FALSE(store.setFilePagePlacement(linkPage, notebook, "", 0));
}

TEST_CASE("Managed document replacement and deletion recover after interruption", "[workspace][workspace-document-convergence]") {
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir a, b, source;
    const auto write = [](const QString& path, const QByteArray& bytes) {
        QFile file(path);
        REQUIRE(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        REQUIRE(file.write(bytes) == bytes.size());
    };
    const auto read = [](const QString& path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("<missing>");
    };
    write(source.filePath("doc.txt"), "v1");
    zinc::ui::DataStore store;
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(a.path())));
    const auto id = store.copyDocumentToWorkspace(QUrl::fromLocalFile(source.filePath("doc.txt")));
    const auto v1 = store.documentPayload(id, true);
    write(a.filePath("files/" + id + "/doc.txt"), "v2");
    const auto v2 = store.documentPayload(id, true);
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(b.path())));
    REQUIRE(store.applyIncomingDocument(v1, store.attachmentSessionId(), true) == "created");

    // Final registration failure leaves published bytes; reopen rolls the update forward.
    execute("CREATE TRIGGER fail_replace BEFORE UPDATE OF state ON workspace_documents WHEN OLD.state = 'replacing' AND NEW.state = 'ready' BEGIN SELECT RAISE(ABORT, 'injected'); END");
    REQUIRE(store.applyIncomingDocument(v2, store.attachmentSessionId(), true).isEmpty());
    execute("DROP TRIGGER fail_replace");
    REQUIRE(read(b.filePath("files/" + id + "/doc.txt")) == "v2");
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(a.path())));
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(b.path())));
    REQUIRE(store.workspaceDocuments().size() == 1);
    REQUIRE(store.applyIncomingDocument(v2, store.attachmentSessionId(), true) == "current");

    // A replacement interrupted before the original moved rolls back to the original bytes.
    execute("UPDATE workspace_documents SET state = 'replacing', pending_hash = '" + QString(64, 'a') + "', trash_entry = '' WHERE id = '" + id + "'");
    REQUIRE(QDir().mkpath(b.filePath(".zinc/local/document-staging/" + id)));
    write(b.filePath(".zinc/local/document-staging/" + id + "/doc.txt"), "unverified");
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(a.path())));
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(b.path())));
    REQUIRE(read(b.filePath("files/" + id + "/doc.txt")) == "v2");
    REQUIRE_FALSE(QFileInfo::exists(b.filePath(".zinc/local/document-staging/" + id)));
    REQUIRE(store.applyIncomingDocument(v2, store.attachmentSessionId(), true) == "current");

    // Deletion interrupted after its database intent rolls back when the bytes did not move,
    // and forward when they did.
    execute("CREATE TRIGGER fail_delete BEFORE UPDATE OF state ON workspace_documents WHEN OLD.state = 'deleting' AND NEW.state = 'deleted' BEGIN SELECT RAISE(ABORT, 'injected'); END");
    REQUIRE_FALSE(store.deleteWorkspaceDocument(id));
    execute("DROP TRIGGER fail_delete");
    REQUIRE_FALSE(QFileInfo::exists(b.filePath("files/" + id)));
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(a.path())));
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(b.path())));
    REQUIRE(store.workspaceDocuments().isEmpty());
    REQUIRE(store.trashedDocuments().size() == 1);
    REQUIRE(store.restoreWorkspaceDocument(id));
    REQUIRE(read(b.filePath("files/" + id + "/doc.txt")) == "v2");
    execute("UPDATE workspace_documents SET state = 'deleting', pending_hash = 'deleted:" + QString(64, 'b') + "', trash_entry = '" + QUuid::createUuid().toString(QUuid::WithoutBraces) + "' WHERE id = '" + id + "'");
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(a.path())));
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(b.path())));
    REQUIRE(store.workspaceDocuments().size() == 1);
    REQUIRE(read(b.filePath("files/" + id + "/doc.txt")) == "v2");
}

TEST_CASE("Opening a workspace purges trash older than the retention period", "[workspace][workspace-trash-retention]") {
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir a, b, source;
    const auto write = [](const QString& path, const QByteArray& bytes) {
        REQUIRE(QDir().mkpath(QFileInfo(path).absolutePath()));
        QFile file(path);
        REQUIRE(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        REQUIRE(file.write(bytes) == bytes.size());
    };
    const auto age = [](const QString& path, int days) {
        std::filesystem::last_write_time(path.toStdString(),
            std::filesystem::file_time_type::clock::now() - std::chrono::hours(24 * days));
    };
    const auto entries = [](const QString& folder) {
        return QDir(folder).entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden);
    };
    write(source.filePath("old.txt"), "old");
    write(source.filePath("new.txt"), "new");
    zinc::ui::DataStore store;
    const auto open = [&](const QTemporaryDir& dir) { REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(dir.path()))); };
    open(a);
    REQUIRE(store.trashRetentionDays() == 7);
    const auto oldId = store.copyDocumentToWorkspace(QUrl::fromLocalFile(source.filePath("old.txt")));
    const auto newId = store.copyDocumentToWorkspace(QUrl::fromLocalFile(source.filePath("new.txt")));
    REQUIRE(store.deleteWorkspaceDocument(oldId));
    REQUIRE(store.deleteWorkspaceDocument(newId));
    REQUIRE(store.trashedDocuments().size() == 2);
    const auto trash = a.filePath(".zinc/trash");
    const auto oldEntry = trash + '/' + oldId + '/' + entries(trash + '/' + oldId).value(0);
    const auto newEntry = trash + '/' + newId + '/' + entries(trash + '/' + newId).value(0);
    const auto oldEdit = trash + "/external-edits/" + QUuid::createUuid().toString(QUuid::WithoutBraces);
    const auto newEdit = trash + "/external-edits/" + QUuid::createUuid().toString(QUuid::WithoutBraces);
    write(oldEdit + "/note.md", "old edit");
    write(newEdit + "/note.md", "new edit");
    age(oldEntry, 8);
    age(oldEdit, 8);
    age(newEntry, 6);

    // Expired entries are purged on open; recent ones stay restorable; the deletion tombstone remains for sync.
    open(b);
    open(a);
    REQUIRE_FALSE(QFileInfo::exists(oldEntry));
    REQUIRE_FALSE(QFileInfo::exists(trash + '/' + oldId));
    REQUIRE_FALSE(QFileInfo::exists(oldEdit));
    REQUIRE(QFileInfo::exists(newEntry));
    REQUIRE(QFileInfo::exists(newEdit + "/note.md"));
    REQUIRE(store.trashedDocuments().size() == 1);
    REQUIRE(store.trashedDocuments().value(0).toMap().value("documentId").toString() == newId);
    REQUIRE(store.workspaceTombstoneIds().contains(oldId));
    REQUIRE_FALSE(store.restoreWorkspaceDocument(oldId));

    // The period is per workspace and persists; 0 keeps trash indefinitely.
    age(newEntry, 2);
    store.setTrashRetentionDays(3);
    REQUIRE(store.trashRetentionDays() == 3);
    open(b);
    REQUIRE(store.trashRetentionDays() == 7);
    open(a);
    REQUIRE(store.trashRetentionDays() == 3);
    store.setTrashRetentionDays(0);
    age(newEntry, 400);
    open(b);
    open(a);
    REQUIRE(QFileInfo::exists(newEntry));
    store.setTrashRetentionDays(5);
    open(b);
    open(a);
    REQUIRE_FALSE(QFileInfo::exists(newEntry));
    REQUIRE(store.trashedDocuments().isEmpty());
}

TEST_CASE("Data settings edit the workspace trash retention period", "[workspace][workspace-trash-retention][settings]") {
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir temporary;
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    REQUIRE(store->openWorkspaceDirectory(QUrl::fromLocalFile(temporary.path())));
    const auto isMobile = GENERATE(false, true);
    // Rows must lay out in one pass: a control width derived from the row's own width loops.
    static int recursiveRearranges = 0;
    recursiveRearranges = 0;
    const auto previousHandler = qInstallMessageHandler([](QtMsgType, const QMessageLogContext&, const QString& message) {
        if (message.contains("Detected recursive rearrange")) ++recursiveRearranges;
    });
    const auto restoreHandler = qScopeGuard([&] { qInstallMessageHandler(previousHandler); });
    QQmlComponent component(&engine);
    component.setData(QString("import QtQuick\nimport zinc\nDataSettingsPage { width: %1; height: 800; isMobile: %2 }")
                          .arg(isMobile ? 360 : 600).arg(isMobile ? "true" : "false").toUtf8(),
                      QUrl("qrc:/qt/qml/zinc/tests/TrashRetentionSettings.qml"));
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> settings(component.create());
    REQUIRE(settings);
    auto* section = settings->findChild<QObject*>("trashRetentionSection");
    auto* mode = settings->findChild<QObject*>("trashRetentionMode");
    auto* days = settings->findChild<QObject*>("trashRetentionDays");
    REQUIRE(section);
    REQUIRE(mode);
    REQUIRE(days);
    REQUIRE(section->property("visible").toBool());
    REQUIRE(mode->property("currentIndex").toInt() == 0);
    REQUIRE(days->property("visible").toBool());
    REQUIRE(days->property("text").toString() == "7");
    auto* explanation = settings->findChild<QQuickItem*>("trashRetentionExplanation");
    REQUIRE(explanation);
    QQuickWindow layoutWindow;
    layoutWindow.resize(isMobile ? 360 : 600, 800);
    qobject_cast<QQuickItem*>(settings.get())->setParentItem(layoutWindow.contentItem());
    layoutWindow.show();
    REQUIRE(QTest::qWaitForWindowExposed(&layoutWindow));
    QTest::qWait(50);
    for (auto* control : {qobject_cast<QQuickItem*>(mode), qobject_cast<QQuickItem*>(days)}) {
        const auto controlBottom = control->mapToItem(nullptr, QPointF(0, control->height())).y();
        CHECK(explanation->mapToItem(nullptr, QPointF(0, 0)).y() >= controlBottom);
    }
    CHECK(recursiveRearranges == 0);

    days->setProperty("text", "14");
    REQUIRE(QMetaObject::invokeMethod(days, "editingFinished"));
    REQUIRE(store->trashRetentionDays() == 14);

    mode->setProperty("currentIndex", 1);
    REQUIRE(QMetaObject::invokeMethod(mode, "activated", Q_ARG(int, 1)));
    REQUIRE(store->trashRetentionDays() == 0);
    REQUIRE_FALSE(days->property("visible").toBool());

    mode->setProperty("currentIndex", 0);
    REQUIRE(QMetaObject::invokeMethod(mode, "activated", Q_ARG(int, 0)));
    REQUIRE(store->trashRetentionDays() == 14);
    REQUIRE(days->property("text").toString() == "14");

    days->setProperty("text", "0");
    REQUIRE(QMetaObject::invokeMethod(days, "editingFinished"));
    REQUIRE(store->trashRetentionDays() == 14);
    REQUIRE(days->property("text").toString() == "14");
    store->setTrashRetentionDays(7);
}

TEST_CASE("Managed imports reject names that cannot be transferred", "[workspace][workspace-document-convergence]") {
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir a, source;
    REQUIRE(QDir().mkpath(source.filePath("Folder")));
    QFile bad(source.filePath("Folder/bad:name.txt"));
    REQUIRE(bad.open(QIODevice::WriteOnly));
    bad.close();
    zinc::ui::DataStore store;
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(a.path())));
    QSignalSpy errors(&store, &zinc::ui::DataStore::error);
    REQUIRE(store.copyDocumentToWorkspace(QUrl::fromLocalFile(source.filePath("Folder"))).isEmpty());
    REQUIRE(errors.size() == 1);
    REQUIRE(errors[0][0].toString().contains("bad:name.txt"));
    REQUIRE(store.workspaceDocuments().isEmpty());
    REQUIRE(QDir(a.filePath("files")).entryList(QDir::NoDotAndDotDot | QDir::AllEntries).isEmpty());
}

TEST_CASE("Main receives new managed copies over encrypted TCP and preserves existing documents", "[workspace][workspace-document-transfer][sync]") {
    zinc::ui::registerQmlTypes();
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    const auto oldDiscovery = qgetenv("ZINC_SYNC_DISABLE_DISCOVERY");
    const bool hadDiscovery = qEnvironmentVariableIsSet("ZINC_SYNC_DISABLE_DISCOVERY");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");
    const auto restoreDiscovery = qScopeGuard([&] {
        if (hadDiscovery) qputenv("ZINC_SYNC_DISABLE_DISCOVERY", oldDiscovery);
        else qunsetenv("ZINC_SYNC_DISABLE_DISCOVERY");
    });
    QTemporaryDir source, sender, receiver, replacement;
    REQUIRE(QDir().mkpath(source.filePath("Project/nested/empty")));
    const QByteArray bytes("binary\0bytes\xff", 13);
    for (const auto& path : {source.filePath("Project/nested/.hidden"), source.filePath("note.bin")}) {
        QFile file(path);
        REQUIRE(file.open(QIODevice::WriteOnly));
        REQUIRE(file.write(bytes) == bytes.size());
    }
    QList<QByteArray> payloads;
    QByteArray differingPayload;
    QVariantList originals;
    {
        zinc::ui::DataStore store;
        REQUIRE(store.openAndRememberWorkspace(QUrl::fromLocalFile(sender.path())));
        for (const auto& name : {QString("Project"), QString("note.bin")}) {
            const auto id = store.copyDocumentToWorkspace(QUrl::fromLocalFile(source.filePath(name)));
            REQUIRE_FALSE(id.isEmpty());
            payloads.append(store.documentPayload(id));
            REQUIRE_FALSE(payloads.last().isEmpty());
        }
        originals = store.workspaceDocuments();
        const auto file = originals[0].toMap();
        QFile edited(sender.filePath("files/" + file.value("relativePath").toString()));
        REQUIRE(edited.open(QIODevice::WriteOnly));
        REQUIRE(edited.write("changed bytes") == 13);
        edited.close();
        // A concurrent edit by a device that never saw this content: no shared ancestor, so it cannot update.
        auto concurrent = QJsonDocument::fromJson(store.documentPayload(file.value("documentId").toString())).object();
        REQUIRE_FALSE(concurrent.isEmpty());
        concurrent.remove("ancestors");
        differingPayload = QJsonDocument(concurrent).toJson(QJsonDocument::Compact);
        QFile large(source.filePath("too-large"));
        REQUIRE(large.open(QIODevice::WriteOnly));
        REQUIRE(large.resize(256 * 1024 + 1)); large.close();
        const auto largeId = store.copyDocumentToWorkspace(QUrl::fromLocalFile(large.fileName()));
        REQUIRE_FALSE(largeId.isEmpty());
        REQUIRE(store.documentPayload(largeId).isEmpty());
    }
    QQmlEngine engine;
    engine.rootContext()->setContextProperty("gammaRaySafeMode", true);
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(receiver.path())));
    const auto peerId = zinc::Uuid::generate();
    const auto peerText = QString::fromStdString(peerId.to_string());
    store->savePairedDevice(peerText, "Sender", "Documents");
    QQmlComponent component(&engine);
    component.setData("import zinc\nMain {}", QUrl());
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> window(component.create());
    REQUIRE(window);
    REQUIRE(window->setProperty("width", GENERATE(480, 1100)));
    auto* controller = window->findChild<zinc::ui::SyncController*>();
    REQUIRE(controller);
    // These flows drive individual sends; automatic document sync has its own journey.
    controller->setLocalAutoSyncEnabled(false);
    auto* manager = controller->findChild<zinc::network::SyncManager*>();
    REQUIRE(manager);
    REQUIRE(controller->configure("Documents", "Receiver"));
    REQUIRE(controller->startSync());
    const auto waitUntil = [](const auto& condition, int timeout = 5000) {
        QElapsedTimer timer; timer.start();
        while (!condition() && timer.elapsed() < timeout) QTest::qWait(10);
        return condition();
    };
    const auto localId = zinc::Uuid::parse(QSettings().value("sync/workspace_devices/"
        + store->workspaceStorageId() + "/device_id").toString().toStdString());
    REQUIRE(localId);
    zinc::network::SyncManager peer;
    peer.initialize(zinc::crypto::generate_keypair(), "Documents", "Sender", peerId);
    peer.setCompatibilityInfo("workspace-test", store->schemaVersion());
    REQUIRE(peer.setDocumentTransferEnabled(true));
    REQUIRE(peer.setDocumentReceiptsEnabled(true));
    REQUIRE(peer.setDocumentChunksEnabled(true));
    REQUIRE(peer.setDocumentOffersEnabled(true));
    peer.setTrustedPeerIds({*localId});
    QObject::connect(&peer, &zinc::network::SyncManager::peerApprovalRequired, &peer,
        [&](const zinc::Uuid& id) { peer.approvePeer(id, true); });
    REQUIRE(peer.start());
    QSignalSpy remoteHello(&peer, &zinc::network::SyncManager::peerHelloReceived);
    controller->connectToPeer(peerText, "127.0.0.1", peer.listeningPort());
    REQUIRE(waitUntil([&] { return !remoteHello.isEmpty() && peer.peerSupportsDocuments(*localId)
        && manager->peerSupportsDocuments(peerId); }));
    QSignalSpy receipts(&peer, &zinc::network::SyncManager::documentReceiptReceived);
    const auto deliver = [&](const QByteArray& bytes, bool accepted) {
        auto copy = QJsonDocument::fromJson(bytes).object();
        const auto token = QUuid::createUuid().toString(QUuid::WithoutBraces);
        copy["transferId"] = token;
        receipts.clear();
        REQUIRE(peer.sendDocumentPayload(*localId, QJsonDocument(copy).toJson(QJsonDocument::Compact)));
        REQUIRE(waitUntil([&] { return receipts.size() == 1; }));
        const auto receipt = QJsonDocument::fromJson(receipts.first()[1].toByteArray()).object();
        REQUIRE(receipt.value("transferId").toString() == token);
        REQUIRE(receipt.value("documentId") == copy.value("documentId"));
        REQUIRE(receipt.value("contentHash") == copy.value("contentHash"));
        REQUIRE(receipt.value("accepted").toBool() == accepted);
    };
    QSignalSpy receiveErrors(store, &zinc::ui::DataStore::error);
    auto badHash = QJsonDocument::fromJson(payloads[0]).object();
    badHash["contentHash"] = QString(64, '0');
    deliver(QJsonDocument(badHash).toJson(QJsonDocument::Compact), false);
    REQUIRE(waitUntil([&] { return !receiveErrors.isEmpty(); }));
    REQUIRE(store->workspaceDocuments().isEmpty());
    REQUIRE(QDir(receiver.filePath(".zinc/local/document-staging")).entryList(QDir::NoDotAndDotDot | QDir::AllEntries).isEmpty());
    execute("CREATE TRIGGER reject_received_document BEFORE UPDATE OF state ON workspace_documents WHEN NEW.state = 'prepared' BEGIN SELECT RAISE(ABORT, 'injected receive failure'); END");
    receiveErrors.clear();
    deliver(payloads[0], false);
    REQUIRE(waitUntil([&] { return !receiveErrors.isEmpty(); }));
    REQUIRE(store->workspaceDocuments().isEmpty());
    REQUIRE(QDir(receiver.filePath("files")).entryList(QDir::NoDotAndDotDot | QDir::AllEntries).isEmpty());
    execute("DROP TRIGGER reject_received_document");
    for (const auto& payload : payloads) deliver(payload, true);
    deliver(payloads[0], true);
    deliver(differingPayload, false);
    REQUIRE(waitUntil([&] { return store->workspaceDocuments().size() == 2; }));
    REQUIRE(store->workspaceDocuments() == originals);
    const auto project = originals[1].toMap().value("relativePath").toString();
    REQUIRE(QDir(receiver.filePath("files/" + project + "/nested/empty")).exists());
    QFile hidden(receiver.filePath("files/" + project + "/nested/.hidden"));
    REQUIRE(hidden.open(QIODevice::ReadOnly));
    REQUIRE(hidden.readAll() == bytes);
    QCoreApplication::processEvents();
    auto* pane = window->findChild<QObject*>(window->property("isMobile").toBool()
        ? "mobileWorkspaceFiles" : "desktopWorkspaceFiles");
    REQUIRE(pane);
    REQUIRE(waitUntil([&] { return workspaceTreeRows(window.get()).size() >= 3; }));
    REQUIRE(!workspaceTreeRow(window.get(), "file", "documentId", originals[0].toMap().value("documentId").toString()).isEmpty());
    REQUIRE(!workspaceTreeRow(window.get(), "file-folder", "documentId", originals[1].toMap().value("documentId").toString()).isEmpty());
    for (const auto& payload : payloads) REQUIRE(store->applyDocumentPayload(payload, store->attachmentSessionId()));
    REQUIRE(store->workspaceDocuments() == originals);
    REQUIRE_FALSE(store->applyDocumentPayload(differingPayload, store->attachmentSessionId()));
    REQUIRE(store->workspaceDocuments() == originals);
    QFile retained(receiver.filePath("files/" + originals[0].toMap().value("relativePath").toString()));
    REQUIRE(retained.open(QIODevice::ReadOnly));
    REQUIRE(retained.readAll() == bytes);
    // Exercise chunk validation against the real Main receiver before exposing ready records.
    QSignalSpy chunkReplies(&peer, &zinc::network::SyncManager::documentChunkReceived);
    const auto sendChunk = [&](const QJsonObject& packet) {
        REQUIRE(peer.sendDocumentChunk(*localId, QJsonDocument(packet).toJson(QJsonDocument::Compact)));
    };
    for (const auto& mode : {"hash", "offset", "cancel", "success"}) {
        CAPTURE(mode);
        const auto copy = QJsonDocument::fromJson(payloads[0]).object();
        const auto token = QUuid::createUuid().toString(QUuid::WithoutBraces);
        receipts.clear(); chunkReplies.clear();
        sendChunk({{"kind", "begin"}, {"transferId", token}, {"documentId", copy.value("documentId")},
            {"contentHash", copy.value("contentHash")}, {"total", int(payloads[0].size())},
            {"payloadHash", mode == QString("hash") ? QString(64, '0')
                : QString::fromLatin1(QCryptographicHash::hash(payloads[0], QCryptographicHash::Sha256).toHex())}});
        REQUIRE(waitUntil([&] { return chunkReplies.size() == 1; }));
        REQUIRE(controller->documentTransferBusy());
        if (mode == QString("cancel")) sendChunk({{"kind", "cancel"}, {"transferId", token}});
        else sendChunk({{"kind", "data"}, {"transferId", token}, {"offset", mode == QString("offset") ? 1 : 0},
            {"bytes", QString::fromLatin1(payloads[0].toBase64())}});
        REQUIRE(waitUntil([&] { return receipts.size() == 1; }));
        REQUIRE(QJsonDocument::fromJson(receipts[0][1].toByteArray()).object().value("accepted").toBool()
            == (mode == QString("success")));
        REQUIRE_FALSE(controller->documentTransferBusy());
        REQUIRE(store->workspaceDocuments() == originals);
        REQUIRE(QDir(receiver.filePath(".zinc/local/document-staging")).entryList(QDir::NoDotAndDotDot | QDir::AllEntries).isEmpty());
    }
    QSignalSpy outbound(&peer, &zinc::network::SyncManager::documentPayloadReceived);
    const auto sendProject = [&] {
        QVariant count;
        REQUIRE(QMetaObject::invokeMethod(pane, "sendDocument", Q_RETURN_ARG(QVariant, count),
            Q_ARG(QVariant, originals[1].toMap().value("documentId"))));
        return count.toInt();
    };
    REQUIRE(sendProject() == 1);
    REQUIRE(waitUntil([&] { return outbound.size() == 1; }));
    const auto sentCopy = QJsonDocument::fromJson(outbound[0][1].toByteArray()).object();
    auto originalCopy = QJsonDocument::fromJson(payloads[0]).object();
    originalCopy["transferId"] = sentCopy.value("transferId");
    originalCopy["keepBoth"] = true;
    REQUIRE(sentCopy == originalCopy);
    REQUIRE_FALSE(sentCopy.value("transferId").toString().isEmpty());
    REQUIRE(pane->property("refreshSummary").toString().contains("Copy queued"));
    auto receipt = QJsonObject{{"transferId", sentCopy.value("transferId")},
        {"documentId", sentCopy.value("documentId")}, {"contentHash", sentCopy.value("contentHash")}, {"accepted", true}};
    for (const auto& field : {"contentHash", "documentId", "transferId", "accepted"}) {
        auto mismatched = receipt;
        mismatched[field] = "unmatched";
        REQUIRE(peer.sendDocumentReceipt(*localId, QJsonDocument(mismatched).toJson(QJsonDocument::Compact)));
        QTest::qWait(50);
        REQUIRE(pane->property("refreshSummary").toString().contains("Copy queued"));
    }
    REQUIRE(peer.sendDocumentReceipt(*localId, QJsonDocument(receipt).toJson(QJsonDocument::Compact)));
    REQUIRE(waitUntil([&] { return pane->property("refreshSummary").toString().contains("Copy received"); }));
    receipt["accepted"] = false;
    REQUIRE(peer.sendDocumentReceipt(*localId, QJsonDocument(receipt).toJson(QJsonDocument::Compact)));
    QTest::qWait(50);
    REQUIRE(pane->property("refreshSummary").toString().contains("Copy received"));
    REQUIRE(sendProject() == 1);
    REQUIRE(waitUntil([&] { return outbound.size() == 2; }));
    const auto rejectedCopy = QJsonDocument::fromJson(outbound[1][1].toByteArray()).object();
    receipt["transferId"] = rejectedCopy.value("transferId");
    REQUIRE(peer.sendDocumentReceipt(*localId, QJsonDocument(receipt).toJson(QJsonDocument::Compact)));
    REQUIRE(waitUntil([&] { return pane->property("refreshSummary").toString().contains("Copy rejected"); }));
    REQUIRE(sendProject() == 1);
    REQUIRE(waitUntil([&] { return outbound.size() == 3; }));
    peer.disconnectFromPeer(*localId);
    REQUIRE(waitUntil([&] { return pane->property("refreshSummary").toString().contains("Copy unconfirmed"); }));
    controller->connectToPeer(peerText, "127.0.0.1", peer.listeningPort());
    REQUIRE(waitUntil([&] { return manager->peerSupportsDocumentReceipts(peerId); }));
    // A receipt from the retired connection cannot change the disconnect outcome.
    REQUIRE(peer.sendDocumentReceipt(*localId, QJsonDocument(receipt).toJson(QJsonDocument::Compact)));
    QTest::qWait(50);
    REQUIRE(pane->property("refreshSummary").toString().contains("Copy unconfirmed"));
    REQUIRE(sendProject() == 1);
    REQUIRE(waitUntil([&] { return outbound.size() == 4; }));
    const auto unconfirmedCopy = QJsonDocument::fromJson(outbound[3][1].toByteArray()).object();
    REQUIRE(waitUntil([&] { return pane->property("refreshSummary").toString().contains("no receipt"); }, 17000));
    receipt["transferId"] = unconfirmedCopy.value("transferId");
    receipt["accepted"] = true;
    REQUIRE(peer.sendDocumentReceipt(*localId, QJsonDocument(receipt).toJson(QJsonDocument::Compact)));
    QTest::qWait(50);
    REQUIRE(pane->property("refreshSummary").toString().contains("Copy unconfirmed"));
    auto malformed = QJsonDocument::fromJson(payloads[0]).object();
    auto entries = malformed.value("entries").toArray();
    auto entry = entries[0].toObject();
    for (const auto& path : {"../escape", "/absolute", "C:/escape", "Project/../escape", "Project/.zinc", "Project/CON"}) {
        entry["path"] = path; entries[0] = entry; malformed["entries"] = entries;
        malformed["documentId"] = QUuid::createUuid().toString(QUuid::WithoutBraces);
        REQUIRE_FALSE(store->applyDocumentPayload(QJsonDocument(malformed).toJson(), store->attachmentSessionId()));
    }
    REQUIRE_FALSE(store->applyDocumentPayload(payloads[0].left(payloads[0].size() / 2), store->attachmentSessionId()));
    REQUIRE_FALSE(QFileInfo::exists(receiver.filePath("escape")));
    auto corrupted = QJsonDocument::fromJson(payloads[0]).object();
    corrupted["documentId"] = QUuid::createUuid().toString(QUuid::WithoutBraces);
    corrupted["name"] = "Corrupted";
    corrupted["contentHash"] = QString(64, '0');
    REQUIRE_FALSE(store->applyDocumentPayload(QJsonDocument(corrupted).toJson(), store->attachmentSessionId()));
    REQUIRE(store->workspaceDocuments() == originals);
    REQUIRE(store->startDocumentRefresh());
    REQUIRE(store->documentImportBusy());
    REQUIRE_FALSE(store->applyDocumentPayload(payloads[0], store->attachmentSessionId()));
    REQUIRE(waitUntil([&] { return !store->documentImportBusy(); }));
#if defined(Q_OS_UNIX)
    QTemporaryDir outside;
    REQUIRE(QDir().rename(receiver.filePath("files"), receiver.filePath("files-owned")));
    REQUIRE(QFile::link(outside.path(), receiver.filePath("files")));
    REQUIRE_FALSE(store->applyDocumentPayload(payloads[0], store->attachmentSessionId()));
    REQUIRE(QDir(outside.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty());
    REQUIRE(QFile::remove(receiver.filePath("files")));
    REQUIRE(QDir().rename(receiver.filePath("files-owned"), receiver.filePath("files")));
#endif
    REQUIRE(store->workspaceDocuments() == originals);
    // Hash replies must match the active request; cancelled replies cannot restart a batch.
    QSignalSpy offered(&peer, &zinc::network::SyncManager::documentOfferReceived);
    REQUIRE(controller->sendAllWorkspaceVersions());
    REQUIRE(waitUntil([&] { return offered.size() == 1; }));
    auto offerResult = QJsonDocument::fromJson(offered[0][1].toByteArray()).object();
    offerResult["kind"] = "result";
    offerResult["have"] = true;
    for (const auto& field : {"contentHash", "documentId", "transferId", "have"}) {
        auto mismatched = offerResult;
        mismatched[field] = "unmatched";
        REQUIRE(peer.sendDocumentOffer(*localId, QJsonDocument(mismatched).toJson(QJsonDocument::Compact)));
        QTest::qWait(50);
        REQUIRE(offered.size() == 1);
        REQUIRE(outbound.size() == 4);
        REQUIRE(controller->documentTransferBusy());
    }
    REQUIRE(peer.sendDocumentOffer(*localId, QJsonDocument(offerResult).toJson(QJsonDocument::Compact)));
    REQUIRE(waitUntil([&] { return offered.size() == 2; }));
    controller->cancelDocumentTransfers();
    REQUIRE_FALSE(controller->documentTransferBusy());
    offerResult = QJsonDocument::fromJson(offered[1][1].toByteArray()).object();
    offerResult["kind"] = "result"; offerResult["have"] = true;
    REQUIRE(peer.sendDocumentOffer(*localId, QJsonDocument(offerResult).toJson(QJsonDocument::Compact)));
    QTest::qWait(50);
    REQUIRE_FALSE(controller->documentTransferBusy());
    REQUIRE(outbound.size() == 4);
    REQUIRE(pane->property("refreshSummary").toString().contains("Changes cancelled"));
    // Main replacement during transport notification must retire its queued storage delivery.
    REQUIRE(sendProject() == 1);
    REQUIRE(waitUntil([&] { return outbound.size() == 5; }));
    const auto partial = QJsonDocument::fromJson(payloads[0]).object();
    const auto partialToken = QUuid::createUuid().toString(QUuid::WithoutBraces);
    chunkReplies.clear();
    sendChunk({{"kind", "begin"}, {"transferId", partialToken}, {"documentId", partial.value("documentId")},
        {"contentHash", partial.value("contentHash")}, {"total", int(payloads[0].size())},
        {"payloadHash", QString::fromLatin1(QCryptographicHash::hash(payloads[0], QCryptographicHash::Sha256).toHex())}});
    REQUIRE(waitUntil([&] { return chunkReplies.size() == 1; }));
    sendChunk({{"kind", "data"}, {"transferId", partialToken}, {"offset", 0},
        {"bytes", QString::fromLatin1(payloads[0].left(payloads[0].size() / 2).toBase64())}});
    REQUIRE(waitUntil([&] { return chunkReplies.size() == 2; }));
    REQUIRE(controller->documentTransferBusy());
    const auto oldSession = store->attachmentSessionId();
    bool replaced = false;
    const auto replaceOnDelivery = QObject::connect(manager, &zinc::network::SyncManager::documentPayloadReceived,
        window.get(), [&](const zinc::Uuid&, const QByteArray&) {
            QVariant result;
            REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
                Q_ARG(QVariant, QUrl::fromLocalFile(replacement.path()))));
            replaced = result.toBool();
        });
    REQUIRE(peer.sendDocumentPayload(*localId, payloads[0]));
    REQUIRE(waitUntil([&] { return replaced; }));
    QCoreApplication::processEvents();
    REQUIRE(store->workspaceDocuments().isEmpty());
    REQUIRE(pane->property("refreshSummary").toString().isEmpty());
    REQUIRE_FALSE(controller->documentTransferBusy());
    // The remote socket can still queue bytes before it observes local shutdown.
    const QJsonObject lateChunk{{"kind", "data"}, {"transferId", partialToken},
        {"offset", int(payloads[0].size() / 2)},
        {"bytes", QString::fromLatin1(payloads[0].mid(payloads[0].size() / 2).toBase64())}};
    (void)peer.sendDocumentChunk(*localId, QJsonDocument(lateChunk).toJson(QJsonDocument::Compact));
    REQUIRE(waitUntil([&] { return !peer.peerSupportsDocumentChunks(*localId); }));
    REQUIRE(store->workspaceDocuments().isEmpty());
    REQUIRE_FALSE(controller->documentTransferBusy());
    QObject::disconnect(replaceOnDelivery);
    controller->shutdownWorkspaceSession();
    REQUIRE(store->closeAndRememberWorkspace());
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(receiver.path())));
    REQUIRE(store->workspaceDocuments() == originals);
    REQUIRE_FALSE(store->applyDocumentPayload(payloads[0], oldSession));
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(replacement.path())));
    REQUIRE_FALSE(store->applyDocumentPayload(payloads[0], oldSession));
    REQUIRE(store->workspaceDocuments().isEmpty());
    // Closed/legacy storage must not advertise a document receiver it cannot provide.
    REQUIRE(store->closeAndRememberWorkspace());
    REQUIRE(controller->configure("Documents", "No workspace"));
    REQUIRE(controller->startSync());
    zinc::network::Connection probe;
    QJsonObject advertised;
    QObject::connect(&probe, &zinc::network::Connection::messageReceived, &probe,
        [&](zinc::network::MessageType type, const std::vector<uint8_t>& bytes) {
            if (type == zinc::network::MessageType::Hello)
                advertised = QJsonDocument::fromJson(QByteArray(reinterpret_cast<const char*>(bytes.data()), int(bytes.size()))).object();
        });
    probe.connectToPeer(QHostAddress::LocalHost, manager->listeningPort(), zinc::crypto::generate_keypair());
    REQUIRE(waitUntil([&] { return !advertised.isEmpty(); }));
    REQUIRE_FALSE(advertised.contains("documentProtocol"));
    controller->shutdownWorkspaceSession();
}

TEST_CASE("Separate document receipt receiver", "[.workspace-document-receiver]") {
    const auto root = qEnvironmentVariable("ZINC_DOCUMENT_RECEIVER");
    if (root.isEmpty()) SKIP("Invoked only by the document receipt journey");
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");
    zinc::ui::DataStore store;
    REQUIRE(store.openAndRememberWorkspace(QUrl::fromLocalFile(root)));
    store.savePairedDevice(qEnvironmentVariable("ZINC_DOCUMENT_SENDER_ID"), "Sender", "Documents");
    zinc::ui::SyncController controller;
    controller.setDataStore(&store);
    // Receive-only: its refreshes ("busy" mode) must not start automatic sends back.
    controller.setLocalAutoSyncEnabled(false);
    REQUIRE(controller.configure("Documents", "Receipt receiver"));
    auto* manager = controller.findChild<zinc::network::SyncManager*>();
    REQUIRE(manager);
    int offers = 0, copies = 0;
    const auto recordWire = [&] {
        QSaveFile counts(root + "/wire-counts");
        REQUIRE(counts.open(QIODevice::WriteOnly));
        counts.write(QJsonDocument(QJsonObject{{"offers", offers}, {"copies", copies}}).toJson());
        REQUIRE(counts.commit());
    };
    QObject::connect(manager, &zinc::network::SyncManager::documentOfferReceived, manager,
        [&](const zinc::Uuid&, const QByteArray&) { ++offers; recordWire(); });
    const auto prepareReception = [&] {
        ++copies; recordWire();
        QFile mode(root + "/mode");
        REQUIRE(mode.open(QIODevice::ReadOnly));
        const auto value = mode.readAll();
        execute("DROP TRIGGER IF EXISTS reject_document_receipt");
        if (value == "busy") REQUIRE(store.startDocumentRefresh());
        if (value == "save-failure")
            execute("CREATE TRIGGER reject_document_receipt BEFORE UPDATE OF state ON workspace_documents WHEN NEW.state = 'prepared' BEGIN SELECT RAISE(ABORT, 'receipt save failure'); END");
    };
    QObject::connect(manager, &zinc::network::SyncManager::documentPayloadReceived, manager,
        [&](const zinc::Uuid&, const QByteArray&) { prepareReception(); });
    QObject::connect(manager, &zinc::network::SyncManager::documentChunkReceived, manager,
        [&](const zinc::Uuid&, const QByteArray& payload) {
            if (QJsonDocument::fromJson(payload).object().value("kind").toString() == "begin") prepareReception();
        });
    QObject::connect(&controller, &zinc::ui::SyncController::peerApprovalRequired, &controller,
        [&](const QString& id) { controller.approvePeer(id, true); });
    REQUIRE(controller.startSync());
    const auto id = QSettings().value("sync/workspace_devices/" + store.workspaceStorageId() + "/device_id").toString();
    std::printf("document-receiver %s %d\n", id.toUtf8().constData(), controller.listeningPort());
    std::fflush(stdout);
    QElapsedTimer deadline; deadline.start();
    while (!QFileInfo::exists(root + "/finish") && deadline.elapsed() < 90000) QTest::qWait(10);
    REQUIRE(QFileInfo::exists(root + "/finish"));
    controller.shutdownWorkspaceSession();
}

TEST_CASE("Main syncs workspace files automatically and lists deletions under Trash", "[workspace][workspace-document-auto-sync][sync]") {
    zinc::ui::registerQmlTypes();
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    const auto oldDiscovery = qgetenv("ZINC_SYNC_DISABLE_DISCOVERY");
    const auto restoreDiscovery = qScopeGuard([&] {
        if (oldDiscovery.isNull()) qunsetenv("ZINC_SYNC_DISABLE_DISCOVERY");
        else qputenv("ZINC_SYNC_DISABLE_DISCOVERY", oldDiscovery);
    });
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");
    QTemporaryDir local, remote, source;
    QQmlEngine engine;
    engine.rootContext()->setContextProperty("gammaRaySafeMode", true);
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(local.path())));
    const auto write = [&](const QString& path, const QByteArray& data) {
        QSaveFile file(path);
        REQUIRE(file.open(QIODevice::WriteOnly));
        REQUIRE(file.write(data) == data.size());
        REQUIRE(file.commit());
    };
    const auto readFile = [](const QString& path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("<missing>");
    };
    const QByteArray existingBytes("existing\0bytes", 14);
    write(source.filePath("existing.bin"), existingBytes);
    const auto existingId = store->copyDocumentToWorkspace(QUrl::fromLocalFile(source.filePath("existing.bin")));
    REQUIRE_FALSE(existingId.isEmpty());
    QQmlComponent component(&engine);
    component.setData("import zinc\nMain {}", QUrl());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> window(component.create());
    REQUIRE(window);
    REQUIRE(window->setProperty("width", GENERATE(480, 1100)));
    auto* controller = window->findChild<zinc::ui::SyncController*>();
    REQUIRE(controller);
    REQUIRE(controller->localAutoSyncEnabled());
    REQUIRE(controller->configure("Documents", "Sender"));
    REQUIRE(controller->startSync());
    const auto senderId = QSettings().value("sync/workspace_devices/" + store->workspaceStorageId() + "/device_id").toString();
    QProcess child;
    const auto stopChild = qScopeGuard([&] {
        if (child.state() != QProcess::NotRunning) { child.kill(); child.waitForFinished(5000); }
    });
    auto childEnvironment = QProcessEnvironment::systemEnvironment();
    childEnvironment.insert("ZINC_DOCUMENT_RECEIVER", remote.path());
    childEnvironment.insert("ZINC_DOCUMENT_SENDER_ID", senderId);
    child.setProcessEnvironment(childEnvironment);
    write(remote.filePath("mode"), "ready");
    child.start(QCoreApplication::applicationFilePath(), {"[.workspace-document-receiver]"});
    REQUIRE(child.waitForStarted(5000));
    const auto waitUntil = [](const auto& done, int timeout = 15000) {
        QElapsedTimer deadline; deadline.start();
        while (!done() && deadline.elapsed() < timeout) QTest::qWait(10);
        return done();
    };
    QByteArray output;
    REQUIRE(waitUntil([&] { output += child.readAllStandardOutput(); return output.contains("document-receiver "); }));
    QString remoteId; int port = 0;
    for (const auto& line : output.split('\n')) {
        if (!line.startsWith("document-receiver ")) continue;
        const auto fields = line.split(' ');
        REQUIRE(fields.size() == 3);
        remoteId = QString::fromUtf8(fields[1]); port = fields[2].toInt();
    }
    REQUIRE(port > 0);
    store->savePairedDevice(remoteId, "Receipt receiver", "Documents");
    auto* pane = window->findChild<QObject*>(window->property("isMobile").toBool()
        ? "mobileWorkspaceFiles" : "desktopWorkspaceFiles");
    REQUIRE(pane);
    // Quiet automatic sync (e.g. while editing a file page) must not flash a Cancel transfer button.
    auto* cancelTransfer = pane->findChild<QQuickItem*>("workspaceCancelTransfer");
    REQUIRE(cancelTransfer);
    bool cancelTransferShown = false;
    QObject::connect(cancelTransfer, &QQuickItem::visibleChanged, cancelTransfer, [&] {
        cancelTransferShown = cancelTransferShown || cancelTransfer->isVisible();
    });
    // A newly connected device receives existing files without any Send action.
    controller->connectToPeer(remoteId, "127.0.0.1", port);
    REQUIRE(waitUntil([&] {
        return readFile(remote.filePath("files/" + existingId + "/existing.bin")) == existingBytes;
    }));
    REQUIRE(waitUntil([&] { return !controller->documentTransferBusy(); }));
    // Files copied through the File menu flow are sent automatically once the copy finishes.
    const QByteArray addedBytes("added later", 11);
    write(source.filePath("added.txt"), addedBytes);
    QVariant started;
    REQUIRE(QMetaObject::invokeMethod(pane, "importSource", Q_RETURN_ARG(QVariant, started),
        Q_ARG(QVariant, QUrl::fromLocalFile(source.filePath("added.txt")))));
    REQUIRE(started.toBool());
    REQUIRE(waitUntil([&] { return store->workspaceDocuments().size() == 2; }));
    QString addedId;
    for (const auto& value : store->workspaceDocuments())
        if (value.toMap().value("name").toString() == "added.txt") addedId = value.toMap().value("documentId").toString();
    REQUIRE_FALSE(addedId.isEmpty());
    REQUIRE(waitUntil([&] { return !workspaceTreeRow(window.get(), "file", "documentId", addedId).isEmpty(); }));
    REQUIRE(waitUntil([&] { return readFile(remote.filePath("files/" + addedId + "/added.txt")) == addedBytes; }));
    REQUIRE(waitUntil([&] { return !controller->documentTransferBusy(); }));
    // Moving a file to trash from its tree row propagates; the local Trash group lists it.
    auto* tree = activePageTree(window.get());
    const auto row = workspaceTreeRow(window.get(), "file", "documentId", addedId);
    REQUIRE(QMetaObject::invokeMethod(tree, "openContextMenu", Q_ARG(QVariant, "file"), Q_ARG(QVariant, ""),
        Q_ARG(QVariant, row.value("notebookId")), Q_ARG(QVariant, row.value("title"))));
    auto* deleteItem = tree->findChild<QObject*>("pageTreeFileDeleteMenuItem");
    REQUIRE(deleteItem);
    REQUIRE(deleteItem->property("visible").toBool());
    REQUIRE(QMetaObject::invokeMethod(deleteItem, "triggered"));
    auto* deleteConfirmation = pane->findChild<QObject*>("workspaceDeleteConfirmation");
    REQUIRE(waitUntil([&] { return deleteConfirmation->property("opened").toBool(); }));
    REQUIRE(QMetaObject::invokeMethod(deleteConfirmation, "accept"));
    REQUIRE(waitUntil([&] { return !workspaceTreeRow(window.get(), "trash-item", "documentId", addedId).isEmpty(); }));
    REQUIRE(workspaceTreeRow(window.get(), "file", "documentId", addedId).isEmpty());
    REQUIRE(waitUntil([&] { return !QFileInfo::exists(remote.filePath("files/" + addedId)); }));
    bool remoteTrashed = false;
    for (QDirIterator it(remote.filePath(".zinc/trash/" + addedId), QDir::Files, QDirIterator::Subdirectories); it.hasNext();)
        remoteTrashed = remoteTrashed || readFile(it.next()) == addedBytes;
    REQUIRE(remoteTrashed);
    REQUIRE(waitUntil([&] { return !controller->documentTransferBusy(); }));
    // Restore from the Trash row propagates back as well.
    const auto trashRow = workspaceTreeRow(window.get(), "trash-item", "documentId", addedId);
    REQUIRE(QMetaObject::invokeMethod(tree, "openContextMenu", Q_ARG(QVariant, "trash-item"), Q_ARG(QVariant, ""),
        Q_ARG(QVariant, trashRow.value("notebookId")), Q_ARG(QVariant, trashRow.value("title"))));
    auto* restoreItem = tree->findChild<QObject*>("pageTreeFileRestoreMenuItem");
    REQUIRE(restoreItem->property("visible").toBool());
    REQUIRE(QMetaObject::invokeMethod(restoreItem, "triggered"));
    REQUIRE(waitUntil([&] { return workspaceTreeRow(window.get(), "trash-root", "documentId", "").isEmpty(); }));
    REQUIRE(waitUntil([&] { return readFile(remote.filePath("files/" + addedId + "/added.txt")) == addedBytes; }));
    CHECK_FALSE(cancelTransferShown);
    write(remote.filePath("finish"), "done");
    REQUIRE(waitUntil([&] { return child.state() == QProcess::NotRunning; }));
    INFO(child.readAllStandardError().toStdString());
    REQUIRE(child.exitCode() == 0);
    controller->shutdownWorkspaceSession();
}

TEST_CASE("Main Files reports verified receipts from a separate workspace process", "[workspace][workspace-document-transfer][sync]") {
    zinc::ui::registerQmlTypes();
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    const auto oldDiscovery = qgetenv("ZINC_SYNC_DISABLE_DISCOVERY");
    const auto restoreDiscovery = qScopeGuard([&] {
        if (oldDiscovery.isNull()) qunsetenv("ZINC_SYNC_DISABLE_DISCOVERY");
        else qputenv("ZINC_SYNC_DISABLE_DISCOVERY", oldDiscovery);
    });
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");
    QTemporaryDir local, remote, source, replacement;
    QQmlEngine engine;
    engine.rootContext()->setContextProperty("gammaRaySafeMode", true);
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(local.path())));
    const bool chunked = GENERATE(false, true);
    CAPTURE(chunked);
    QByteArray bytes("receipt\0binary", 14);
    if (chunked) {
        bytes.resize(2 * 1024 * 1024);
        for (int i = 14; i < bytes.size(); ++i) bytes[i] = char(i % 251);
    }
    const auto write = [&](const QString& path, const QByteArray& data) {
        QSaveFile file(path);
        REQUIRE(file.open(QIODevice::WriteOnly));
        REQUIRE(file.write(data) == data.size());
        REQUIRE(file.commit());
    };
    write(source.filePath("example.bin"), bytes);
    const auto id = store->copyDocumentToWorkspace(QUrl::fromLocalFile(source.filePath("example.bin")));
    REQUIRE_FALSE(id.isEmpty());
    const auto document = store->workspaceDocuments().first().toMap();
    QQmlComponent component(&engine);
    component.setData("import zinc\nMain {}", QUrl());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> window(component.create());
    REQUIRE(window);
    REQUIRE(window->setProperty("width", GENERATE(480, 1100)));
    auto* controller = window->findChild<zinc::ui::SyncController*>();
    REQUIRE(controller);
    // These flows drive individual sends; automatic document sync has its own journey.
    controller->setLocalAutoSyncEnabled(false);
    REQUIRE(controller->configure("Documents", "Sender"));
    REQUIRE(controller->startSync());
    const auto senderId = QSettings().value("sync/workspace_devices/" + store->workspaceStorageId() + "/device_id").toString();
    QProcess child;
    const auto stopChild = qScopeGuard([&] {
        if (child.state() != QProcess::NotRunning) { child.kill(); child.waitForFinished(5000); }
    });
    auto childEnvironment = QProcessEnvironment::systemEnvironment();
    childEnvironment.insert("ZINC_DOCUMENT_RECEIVER", remote.path());
    childEnvironment.insert("ZINC_DOCUMENT_SENDER_ID", senderId);
    child.setProcessEnvironment(childEnvironment);
    write(remote.filePath("mode"), "ready");
    child.start(QCoreApplication::applicationFilePath(), {"[.workspace-document-receiver]"});
    REQUIRE(child.waitForStarted(5000));
    QByteArray output;
    const auto waitUntil = [](const auto& done) {
        QElapsedTimer deadline; deadline.start();
        while (!done() && deadline.elapsed() < 5000) QTest::qWait(10);
        return done();
    };
    REQUIRE(waitUntil([&] { output += child.readAllStandardOutput(); return output.contains("document-receiver "); }));
    QString remoteId; int port = 0;
    for (const auto& line : output.split('\n')) {
        if (!line.startsWith("document-receiver ")) continue;
        const auto fields = line.split(' ');
        REQUIRE(fields.size() == 3);
        remoteId = QString::fromUtf8(fields[1]); port = fields[2].toInt();
    }
    REQUIRE(port > 0);
    store->savePairedDevice(remoteId, "Receipt receiver", "Documents");
    controller->connectToPeer(remoteId, "127.0.0.1", port);
    auto* manager = controller->findChild<zinc::network::SyncManager*>();
    const auto remoteDevice = zinc::Uuid::parse(remoteId.toStdString());
    REQUIRE(remoteDevice);
    REQUIRE(waitUntil([&] { return manager->peerSupportsDocumentReceipts(*remoteDevice); }));
    REQUIRE(manager->peerSupportsDocumentChunks(*remoteDevice));
    auto* pane = window->findChild<QObject*>(window->property("isMobile").toBool()
        ? "mobileWorkspaceFiles" : "desktopWorkspaceFiles");
    REQUIRE(pane);
    const auto send = [&](const QString& documentId, const QString& outcome) {
        QVariant count;
        REQUIRE(QMetaObject::invokeMethod(pane, "sendDocument", Q_RETURN_ARG(QVariant, count), Q_ARG(QVariant, documentId)));
        REQUIRE(count.toInt() == 1);
        REQUIRE(pane->property("refreshSummary").toString().contains("Copy queued"));
        const bool completed = waitUntil([&] { return pane->property("refreshSummary").toString().contains(outcome); });
        INFO(outcome.toStdString());
        INFO(pane->property("refreshSummary").toString().toStdString());
        INFO(child.readAllStandardOutput().toStdString());
        INFO(child.readAllStandardError().toStdString());
        REQUIRE(completed);
    };
    send(id, "Copy received · created");
    const auto receivedPath = remote.filePath("files/" + document.value("relativePath").toString());
    const auto localPath = local.filePath("files/" + document.value("relativePath").toString());
    const auto readFile = [](const QString& path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("<missing>");
    };
    REQUIRE(readFile(receivedPath) == bytes);
    send(id, "Copy received · current");
    write(remote.filePath("mode"), "busy");
    send(id, "Copy rejected");
    write(remote.filePath("mode"), "ready");
    send(id, "Copy received · current");
    // A sender edit (without Refresh) updates the receiver's unchanged copy; replaced bytes stay in its trash.
    auto senderEdit = bytes;
    senderEdit[0] = 'S';
    write(localPath, senderEdit);
    send(id, "Copy received · updated");
    REQUIRE(readFile(receivedPath) == senderEdit);
    QStringList remoteTrash;
    for (QDirIterator it(remote.filePath(".zinc/trash"), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories); it.hasNext();)
        remoteTrash.append(it.next());
    REQUIRE(remoteTrash.size() == 1);
    REQUIRE(readFile(remoteTrash[0]) == bytes);
    // A newer receiver edit is retained when the sender resends content the receiver already moved past.
    write(receivedPath, "retained differing bytes");
    send(id, "Copy received · current");
    REQUIRE(readFile(receivedPath) == "retained differing bytes");
    // Concurrent edits keep both: a send preserves the sender's edit as a version.
    auto concurrentEdit = bytes;
    concurrentEdit[0] = 'C';
    write(localPath, concurrentEdit);
    const auto versionId = QUuid::createUuidV5(QUuid(id),
        QJsonDocument::fromJson(store->documentPayload(id, true)).object().value("contentHash").toString().toUtf8())
        .toString(QUuid::WithoutBraces);
    const auto clickSend = [&](const QString& outcome) { send(id, outcome); };
    write(remote.filePath("mode"), "save-failure");
    send(id, "Copy rejected");
    REQUIRE_FALSE(QFileInfo::exists(remote.filePath("files/" + versionId)));
    write(remote.filePath("mode"), "ready");
    clickSend("Copy received · version");
    clickSend("Copy received · current");
    const auto versions = QDir(remote.filePath("files/" + versionId)).entryList(QDir::Files);
    REQUIRE(versions.size() == 1);
    REQUIRE(versions[0].contains("(version "));
    REQUIRE(versions[0].endsWith(".bin"));
    const auto versionPath = remote.filePath("files/" + versionId + "/" + versions[0]);
    REQUIRE(readFile(versionPath) == concurrentEdit);
    // An edited preserved version is never overwritten by a repeated conflicting send.
    write(versionPath, "edited preserved version");
    send(id, "Copy received · current");
    REQUIRE(readFile(versionPath) == "edited preserved version");
    REQUIRE(readFile(receivedPath) == "retained differing bytes");
    REQUIRE(QDir().mkpath(source.filePath("VersionFolder/empty")));
    write(source.filePath("VersionFolder/.hidden"), "folder original");
    const auto folderId = store->copyDocumentToWorkspace(QUrl::fromLocalFile(source.filePath("VersionFolder")));
    REQUIRE_FALSE(folderId.isEmpty());
    send(folderId, "Copy received · created");
    write(remote.filePath("files/" + folderId + "/VersionFolder/.hidden"), "folder external edit");
    write(local.filePath("files/" + folderId + "/VersionFolder/.hidden"), "folder sender edit");
    send(folderId, "Copy received · version");
    const auto folderPayload = QJsonDocument::fromJson(store->documentPayload(folderId)).object();
    const auto folderVersionId = QUuid::createUuidV5(QUuid(folderId), folderPayload.value("contentHash").toString().toUtf8())
        .toString(QUuid::WithoutBraces);
    const auto folders = QDir(remote.filePath("files/" + folderVersionId)).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    REQUIRE(folders.size() == 1);
    const auto folderVersionPath = remote.filePath("files/" + folderVersionId + "/" + folders[0]);
    REQUIRE(QFileInfo(folderVersionPath + "/empty").isDir());
    REQUIRE(readFile(folderVersionPath + "/.hidden") == "folder sender edit");
    REQUIRE(readFile(remote.filePath("files/" + folderId + "/VersionFolder/.hidden")) == "folder external edit");
    write(source.filePath("second.bin"), bytes);
    const auto secondId = store->copyDocumentToWorkspace(QUrl::fromLocalFile(source.filePath("second.bin")));
    REQUIRE_FALSE(secondId.isEmpty());
    write(remote.filePath("mode"), "save-failure");
    send(secondId, "Copy rejected");
    REQUIRE_FALSE(QFileInfo::exists(remote.filePath("files/" + secondId)));
    write(remote.filePath("mode"), "ready");
    send(secondId, "Copy received");
    if (chunked) {
        write(source.filePath("cancelled.bin"), bytes);
        const auto cancelledId = store->copyDocumentToWorkspace(QUrl::fromLocalFile(source.filePath("cancelled.bin")));
        REQUIRE_FALSE(cancelledId.isEmpty());
        bool cancelled = false;
        const auto cancelOnProgress = QObject::connect(controller, &zinc::ui::SyncController::documentCopyStatus,
            window.get(), [&](const QString& documentId, const QString& status) {
                if (documentId != cancelledId || !status.contains("Sending copy") || cancelled) return;
                cancelled = true;
                auto* cancel = pane->findChild<QObject*>("workspaceCancelTransfer");
                REQUIRE(cancel);
                REQUIRE(cancel->property("visible").toBool());
                auto* label = cancel->property("contentItem").value<QObject*>();
                auto* theme = engine.singletonInstance<QObject*>("zinc", "ThemeManager");
                REQUIRE(label);
                REQUIRE(label->property("color").value<QColor>() == theme->property("text").value<QColor>());
                REQUIRE(QMetaObject::invokeMethod(cancel, "clicked"));
            });
        send(cancelledId, "Copy cancelled");
        REQUIRE(cancelled);
        REQUIRE_FALSE(QFileInfo::exists(remote.filePath("files/" + cancelledId)));
        REQUIRE_FALSE(controller->documentTransferBusy());
        QObject::disconnect(cancelOnProgress);
        send(cancelledId, "Copy received");
        REQUIRE(QFileInfo::exists(remote.filePath("files/" + cancelledId + "/cancelled.bin")));
        REQUIRE(QDir().mkpath(source.filePath("Limit/nested/empty")));
        const QByteArray limitBytes(zinc::ui::DataStore::kChunkedDocumentByteLimit, '\x7f');
        write(source.filePath("Limit/nested/.binary"), limitBytes);
        const auto limitId = store->copyDocumentToWorkspace(QUrl::fromLocalFile(source.filePath("Limit")));
        REQUIRE_FALSE(limitId.isEmpty());
        send(limitId, "Copy received");
        QFile limitFile(remote.filePath("files/" + limitId + "/Limit/nested/.binary"));
        REQUIRE(limitFile.open(QIODevice::ReadOnly));
        REQUIRE(limitFile.readAll() == limitBytes);
        REQUIRE(QDir(remote.filePath("files/" + limitId + "/Limit/nested/empty")).exists());
        write(source.filePath("too-large.bin"), limitBytes + 'x');
        const auto tooLargeId = store->copyDocumentToWorkspace(QUrl::fromLocalFile(source.filePath("too-large.bin")));
        REQUIRE_FALSE(tooLargeId.isEmpty());
        QVariant count;
        REQUIRE(QMetaObject::invokeMethod(pane, "sendDocument", Q_RETURN_ARG(QVariant, count), Q_ARG(QVariant, tooLargeId)));
        REQUIRE(count.toInt() == 0);
        REQUIRE(pane->property("refreshSummary").toString().contains("Copy not sent"));
        REQUIRE_FALSE(QFileInfo::exists(remote.filePath("files/" + tooLargeId)));

    }
    // One action sends a workspace's current copies, retaining differing receiver bytes.
    write(source.filePath("batch-only.bin"), bytes);
    const auto batchId = store->copyDocumentToWorkspace(QUrl::fromLocalFile(source.filePath("batch-only.bin")));
    REQUIRE_FALSE(batchId.isEmpty());
    const auto wireCounts = [&] {
        QFile counts(remote.filePath("wire-counts"));
        REQUIRE(counts.open(QIODevice::ReadOnly));
        return QJsonDocument::fromJson(counts.readAll()).object();
    };
    const auto beforeBatch = wireCounts();
    REQUIRE(manager->peerSupportsDocumentOffers(*remoteDevice));
    REQUIRE_FALSE(pane->findChild<QObject*>("workspaceSendAllVersions"));
    auto* batchButton = window->findChild<QObject*>("zincSendChangesMenuItem");
    REQUIRE(batchButton);
    REQUIRE(batchButton->property("enabled").toBool());
    REQUIRE(QMetaObject::invokeMethod(batchButton, "triggered"));
    REQUIRE(controller->documentTransferBusy());
    REQUIRE(controller->sendWorkspaceDocument(id) == 0);
    QElapsedTimer batchDeadline; batchDeadline.start();
    while (controller->documentTransferBusy() && batchDeadline.elapsed() < 30000) QTest::qWait(10);
    INFO(pane->property("refreshSummary").toString().toStdString());
    REQUIRE_FALSE(controller->documentTransferBusy());
    REQUIRE(pane->property("refreshSummary").toString().contains("Changes finished"));
    // Only the oversized copy needs attention; preserved conflicts and the receiver's newer edit are current.
    REQUIRE(pane->property("refreshSummary").toString().contains(chunked ? "1 need attention" : "0 need attention"));
    REQUIRE(pane->property("refreshSummary").toString().contains(chunked ? "5 already current" : "3 already current"));
    const auto afterBatch = wireCounts();
    REQUIRE(afterBatch.value("copies").toInt() - beforeBatch.value("copies").toInt() == 1);
    REQUIRE(afterBatch.value("offers").toInt() - beforeBatch.value("offers").toInt() == (chunked ? 6 : 4));
    QFile batchFile(remote.filePath("files/" + batchId + "/batch-only.bin"));
    REQUIRE(batchFile.open(QIODevice::ReadOnly));
    REQUIRE(batchFile.readAll() == bytes);
    REQUIRE(readFile(receivedPath) == "retained differing bytes");
    // A source edit without Refresh must be discovered from actual bytes, not stored hashes.
    auto changedBytes = bytes;
    changedBytes[0] = 'X';
    write(local.filePath("files/" + batchId + "/batch-only.bin"), changedBytes);
    REQUIRE(QMetaObject::invokeMethod(batchButton, "triggered"));
    batchDeadline.restart();
    while (controller->documentTransferBusy() && batchDeadline.elapsed() < 30000) QTest::qWait(10);
    REQUIRE_FALSE(controller->documentTransferBusy());
    REQUIRE(pane->property("refreshSummary").toString().contains("Changes finished"));
    REQUIRE(pane->property("refreshSummary").toString().contains(chunked ? "1 need attention" : "0 need attention"));
    REQUIRE(readFile(remote.filePath("files/" + batchId + "/batch-only.bin")) == changedBytes);
    REQUIRE(QDir(remote.filePath("files")).entryList(QDir::NoDotAndDotDot | QDir::AllEntries).size()
        == (chunked ? 8 : 6));
    // Deletion travels through Send changes as a recoverable tombstone; an edited receiver copy wins.
    // File actions come from the page tree row's context menu.
    const auto triggerRowMenu = [&](const QString& kind, const QString& documentId, const QString& itemName) {
        REQUIRE(waitUntil([&] { return !workspaceTreeRow(window.get(), kind, "documentId", documentId).isEmpty(); }));
        const auto row = workspaceTreeRow(window.get(), kind, "documentId", documentId);
        auto* tree = activePageTree(window.get());
        REQUIRE(QMetaObject::invokeMethod(tree, "openContextMenu", Q_ARG(QVariant, kind), Q_ARG(QVariant, ""),
            Q_ARG(QVariant, row.value("notebookId")), Q_ARG(QVariant, row.value("title"))));
        auto* item = tree->findChild<QObject*>(itemName);
        REQUIRE(item);
        REQUIRE(item->property("visible").toBool());
        REQUIRE(item->property("enabled").toBool());
        REQUIRE(QMetaObject::invokeMethod(item, "triggered"));
    };
    auto* deleteConfirmation = pane->findChild<QObject*>("workspaceDeleteConfirmation");
    REQUIRE(deleteConfirmation);
    const auto confirmDelete = [&](const QString& documentId) {
        triggerRowMenu("file", documentId, "pageTreeFileDeleteMenuItem");
        REQUIRE(waitUntil([&] { return deleteConfirmation->property("opened").toBool(); }));
        REQUIRE(QMetaObject::invokeMethod(deleteConfirmation, "accept"));
        REQUIRE(pane->property("refreshSummary").toString().contains("Moved to trash"));
        REQUIRE_FALSE(QFileInfo::exists(local.filePath("files/" + documentId)));
    };
    const auto sendChanges = [&] {
        REQUIRE(QMetaObject::invokeMethod(batchButton, "triggered"));
        QElapsedTimer deadline; deadline.start();
        while (controller->documentTransferBusy() && deadline.elapsed() < 30000) QTest::qWait(10);
        REQUIRE_FALSE(controller->documentTransferBusy());
        INFO(pane->property("refreshSummary").toString().toStdString());
        REQUIRE(pane->property("refreshSummary").toString().contains("Changes finished"));
    };
    confirmDelete(secondId);
    confirmDelete(id);
    sendChanges();
    REQUIRE_FALSE(QFileInfo::exists(remote.filePath("files/" + secondId)));
    bool secondInTrash = false;
    for (QDirIterator it(remote.filePath(".zinc/trash/" + secondId), QDir::Files, QDirIterator::Subdirectories); it.hasNext();)
        secondInTrash = secondInTrash || readFile(it.next()) == bytes;
    REQUIRE(secondInTrash);
    REQUIRE(readFile(receivedPath) == "retained differing bytes");
    // Deleted documents are listed under Trash in the page tree; Restore propagates back.
    REQUIRE(waitUntil([&] { return !workspaceTreeRow(window.get(), "trash-root", "documentId", "").isEmpty(); }));
    triggerRowMenu("trash-item", secondId, "pageTreeFileRestoreMenuItem");
    REQUIRE(readFile(local.filePath("files/" + secondId + "/second.bin")) == bytes);
    sendChanges();
    REQUIRE(readFile(remote.filePath("files/" + secondId + "/second.bin")) == bytes);
    REQUIRE(QMetaObject::invokeMethod(batchButton, "triggered"));
    REQUIRE(controller->documentTransferBusy());
    controller->cancelDocumentTransfers();
    REQUIRE_FALSE(controller->documentTransferBusy());
    REQUIRE(pane->property("refreshSummary").toString().contains("Changes cancelled"));
    QTest::qWait(50);
    REQUIRE_FALSE(controller->documentTransferBusy());
    REQUIRE(QMetaObject::invokeMethod(batchButton, "triggered"));
    REQUIRE(controller->documentTransferBusy());
    QVariant batchReplacement;
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, batchReplacement),
        Q_ARG(QVariant, QUrl::fromLocalFile(replacement.path()))));
    REQUIRE(batchReplacement.toBool());
    REQUIRE_FALSE(controller->documentTransferBusy());
    REQUIRE(pane->property("refreshSummary").toString().isEmpty());
    QTest::qWait(50);
    REQUIRE(store->workspaceDocuments().isEmpty());
    REQUIRE(pane->property("refreshSummary").toString().isEmpty());
    write(remote.filePath("finish"), "done");
    REQUIRE(waitUntil([&] { return child.state() == QProcess::NotRunning; }));
    INFO(child.readAllStandardError().toStdString());
    REQUIRE(child.exitCode() == 0);
    QVariant result;
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, QUrl::fromLocalFile(replacement.path()))));
    REQUIRE(result.toBool());
    REQUIRE(pane->property("refreshSummary").toString().isEmpty());
    controller->shutdownWorkspaceSession();
    REQUIRE(store->closeAndRememberWorkspace());
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(remote.path())));
    REQUIRE(store->workspaceDocuments().size() == (chunked ? 8 : 6));
    const auto reopened = store->workspaceDocuments();
    REQUIRE(std::any_of(reopened.cbegin(), reopened.cend(), [&](const auto& value) {
        return value.toMap().value("documentId").toString() == id;
    }));
}

TEST_CASE("Managed copy failure and publication recovery preserve existing files", "[workspace][workspace-documents]") {
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir workspace, source;
    QFile input(source.filePath("report.bin"));
    REQUIRE(input.open(QIODevice::WriteOnly));
    REQUIRE(input.write("original bytes") == 14);
    input.close();
    zinc::ui::DataStore store;
    REQUIRE(store.openAndRememberWorkspace(QUrl::fromLocalFile(workspace.path())));
    QSignalSpy errors(&store, &zinc::ui::DataStore::error);
    QFile collision(workspace.filePath("files/report.bin"));
    REQUIRE(collision.open(QIODevice::WriteOnly));
    REQUIRE(collision.write("keep") == 4);
    collision.close();
    REQUIRE(store.copyDocumentToWorkspace(QUrl::fromLocalFile(input.fileName())).isEmpty());
    REQUIRE(collision.open(QIODevice::ReadOnly));
    REQUIRE(collision.readAll() == "keep");
    collision.close();
    REQUIRE(collision.remove());
    for (const auto& owned : {"files", "links", ".zinc"}) {
        REQUIRE(store.copyDocumentToWorkspace(QUrl::fromLocalFile(workspace.filePath(owned))).isEmpty());
    }
    REQUIRE(store.copyDocumentToWorkspace(QUrl("content://provider/report.bin")).isEmpty());
    execute("CREATE TRIGGER reject_document_ready BEFORE UPDATE OF state ON workspace_documents "
            "WHEN NEW.state = 'ready' BEGIN SELECT RAISE(FAIL, 'registration failure'); END");
    REQUIRE(store.copyDocumentToWorkspace(QUrl::fromLocalFile(input.fileName())).isEmpty());
    REQUIRE(store.workspaceDocuments().isEmpty());
    REQUIRE_FALSE(errors.isEmpty());
    QSqlQuery query(QSqlDatabase::database("zinc_datastore"));
    REQUIRE(query.exec("SELECT id FROM workspace_documents WHERE state = 'prepared'"));
    REQUIRE(query.next());
    const auto id = query.value(0).toString();
    query.finish();
    REQUIRE(QFile::exists(workspace.filePath("files/" + id + "/report.bin")));
    execute("DROP TRIGGER reject_document_ready");
    REQUIRE(store.closeAndRememberWorkspace());
    REQUIRE(store.openAndRememberWorkspace(QUrl::fromLocalFile(workspace.path())));
    REQUIRE(store.workspaceDocuments().size() == 1);
    REQUIRE(store.workspaceDocuments()[0].toMap().value("documentId").toString() == id);
    REQUIRE(store.workspaceDocuments()[0].toMap().value("contentHash").toString().size() == 64);
    REQUIRE(store.copyDocumentToWorkspace(QUrl::fromLocalFile(input.fileName())).isEmpty());

    const auto interruptedId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const auto staged = workspace.filePath(".zinc/local/document-staging/" + interruptedId);
    REQUIRE(QDir().mkdir(staged));
    REQUIRE(QFile::copy(input.fileName(), staged + "/unfinished.bin"));
    query = QSqlQuery(QSqlDatabase::database("zinc_datastore"));
    query.prepare("INSERT INTO workspace_documents(id, name, is_directory, state) VALUES(?, 'unfinished.bin', 0, ?)");
    query.addBindValue(interruptedId);
    query.addBindValue(GENERATE(QString("staging"), QString("prepared")));
    REQUIRE(query.exec());
    query.finish();
    REQUIRE(store.closeAndRememberWorkspace());
    REQUIRE(store.openAndRememberWorkspace(QUrl::fromLocalFile(workspace.path())));
    REQUIRE_FALSE(QFile::exists(staged));
    REQUIRE(store.workspaceDocuments().size() == 1);
    REQUIRE(QFile::exists(input.fileName()));
    REQUIRE(QFile::exists(workspace.filePath("files/" + id + "/report.bin")));
}

TEST_CASE("Managed folder copies reject links and roll back partial bytes", "[workspace][workspace-documents]") {
#ifndef Q_OS_UNIX
    SKIP("Native symbolic-link fixture requires POSIX; Windows link capability remains pending");
#endif
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir workspace, source;
    REQUIRE(QDir().mkdir(source.filePath("folder")));
    QFile original(source.filePath("folder/a.txt"));
    REQUIRE(original.open(QIODevice::WriteOnly));
    REQUIRE(original.write("keep") == 4);
    original.close();
    REQUIRE(QFile::link(original.fileName(), source.filePath("folder/z-link")));
    zinc::ui::DataStore store;
    REQUIRE(store.openAndRememberWorkspace(QUrl::fromLocalFile(workspace.path())));
    REQUIRE(store.copyDocumentToWorkspace(QUrl::fromLocalFile(source.filePath("folder"))).isEmpty());
    REQUIRE(store.workspaceDocuments().isEmpty());
    REQUIRE(QDir(workspace.filePath("files")).entryList(QDir::NoDotAndDotDot | QDir::AllEntries).isEmpty());
    REQUIRE(QDir(workspace.filePath(".zinc/local/document-staging")).entryList(QDir::NoDotAndDotDot | QDir::AllEntries).isEmpty());
    REQUIRE(QFile::exists(original.fileName()));
    REQUIRE(QFile::remove(source.filePath("folder/z-link")));
    REQUIRE_FALSE(store.copyDocumentToWorkspace(QUrl::fromLocalFile(source.filePath("folder"))).isEmpty());
}

TEST_CASE("Reopening the active workspace detects lost directory permissions or database", "[workspace][workspace-shell][workspace-preview][workspace-permissions]") {
#ifndef Q_OS_UNIX
    SKIP("Requires POSIX directory permissions; Windows ACL acceptance remains pending");
#endif
    zinc::ui::registerQmlTypes();
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir directory;
    QQmlEngine engine;
    engine.rootContext()->setContextProperty("gammaRaySafeMode", true);
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(directory.path())));
    const auto page = store->createPage("Retained note", "", "", 0, 0);
    const auto storageId = store->workspaceStorageId();
    const auto session = store->attachmentSessionId();
    const bool preview = GENERATE(false, true);
    QQmlComponent component(&engine);
    component.setData(preview ? "import zinc\nWorkspacePreview {}" : "import zinc\nMain {}", QUrl());
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> window(component.create());
    REQUIRE(window);
    REQUIRE(window->setProperty("width", GENERATE(480, 1100)));
    const bool missingDatabase = GENERATE(false, true);
    CAPTURE(preview, missingDatabase);
    const auto attachments = store->attachmentsPath();
    const auto database = directory.filePath(".zinc/zinc.db");
    const auto displacedDatabase = directory.filePath(".zinc/displaced.db");
    const auto permissions = QFileInfo(attachments).permissions();
    const auto restoreStorage = qScopeGuard([&] {
        QFile::setPermissions(attachments, permissions);
        if (QFile::exists(displacedDatabase)) QFile::rename(displacedDatabase, database);
    });
    if (missingDatabase) {
        REQUIRE(QFile::rename(database, displacedDatabase));
        REQUIRE_FALSE(QFile::exists(database));
    } else {
        REQUIRE(QFile::setPermissions(attachments, QFileDevice::ReadOwner | QFileDevice::ExeOwner));
        REQUIRE_FALSE(QFileInfo(attachments).isWritable());
    }
    QVariant result;
    const auto reopen = [&] {
        REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
            Q_ARG(QVariant, QUrl::fromLocalFile(directory.path()))));
        return result.toBool();
    };
    REQUIRE_FALSE(reopen());
    REQUIRE(store->isReady());
    REQUIRE(store->workspaceStorageId() == storageId);
    REQUIRE(store->attachmentSessionId() == session);
    REQUIRE(store->getPage(page).value("title").toString() == "Retained note");
    REQUIRE_FALSE(window->property(preview ? "lastError" : "workspaceError").toString().isEmpty());
    QString error;
    REQUIRE_FALSE(zinc::ui::WorkspaceDirectory::open(directory.path(), error));
    if (missingDatabase) REQUIRE(QFile::rename(displacedDatabase, database));
    else REQUIRE(QFile::setPermissions(attachments, permissions));
    REQUIRE(reopen());
    REQUIRE(store->workspaceStorageId() == storageId);
    REQUIRE(store->attachmentSessionId() == session);
    REQUIRE(store->getPage(page).value("title").toString() == "Retained note");
    REQUIRE_FALSE(zinc::ui::WorkspaceDirectory::open(directory.path(), error));
    REQUIRE(error.contains("lock"));
    REQUIRE(QMetaObject::invokeMethod(window.get(), "closeWorkspace", Q_RETURN_ARG(QVariant, result)));
    REQUIRE(result.toBool());
    REQUIRE(reopen());
    REQUIRE(store->workspaceStorageId() == storageId);
    REQUIRE(store->getPage(page).value("title").toString() == "Retained note");
}

TEST_CASE("Inline tree edits survive failed workspace transitions and retry", "[workspace][workspace-shell][workspace-preview][workspace-inline-save]") {
    zinc::ui::registerQmlTypes();
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir a, b;
    QQmlEngine engine;
    engine.rootContext()->setContextProperty("gammaRaySafeMode", true);
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(a.path())));
    const auto notebook = store->createNotebook("Original notebook");
    const auto notebookCount = store->getAllNotebooks().size();
    const auto page = store->createPage("Original page", "", notebook, 0, 0);
    const bool preview = GENERATE(false, true);
    QQmlComponent component(&engine);
    component.setData(preview ? "import zinc\nWorkspacePreview {}" : "import zinc\nMain {}", QUrl());
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> window(component.create());
    REQUIRE(window);
    REQUIRE(window->setProperty("width", GENERATE(480, 1100)));
    QCoreApplication::processEvents();
    QObject* tree = nullptr;
    for (auto* child : window->findChildren<QObject*>()) {
        if (!child->property("_inlineMode").isValid()) continue;
        if (preview || child->objectName() == (window->property("isMobile").toBool() ? "mobilePageTree" : "pageTree")) {
            tree = child;
            break;
        }
    }
    REQUIRE(tree);
    const int edit = GENERATE(0, 1, 2);
    CAPTURE(preview, edit);
    if (edit == 0) {
        REQUIRE(QMetaObject::invokeMethod(tree, "beginRenamePage", Q_ARG(QVariant, page), Q_ARG(QVariant, "Original page")));
    } else if (edit == 1) {
        REQUIRE(QMetaObject::invokeMethod(tree, "beginNewNotebook"));
    } else {
        REQUIRE(QMetaObject::invokeMethod(tree, "beginRenameNotebook", Q_ARG(QVariant, notebook), Q_ARG(QVariant, "Original notebook")));
    }
    REQUIRE(tree->setProperty("_inlineText", "Retained inline draft"));
    execute(edit == 0
        ? "CREATE TRIGGER fail_inline BEFORE UPDATE OF title ON pages BEGIN SELECT RAISE(FAIL, 'inline save failure'); END"
        : edit == 1
            ? "CREATE TRIGGER fail_inline BEFORE INSERT ON notebooks BEGIN SELECT RAISE(FAIL, 'inline save failure'); END"
            : "CREATE TRIGGER fail_inline BEFORE UPDATE OF name ON notebooks BEGIN SELECT RAISE(FAIL, 'inline save failure'); END");
    QVariant result;
    const bool closing = GENERATE(false, true);
    const auto transition = [&] {
        if (closing) REQUIRE(QMetaObject::invokeMethod(window.get(), "closeWorkspace", Q_RETURN_ARG(QVariant, result)));
        else REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
            Q_ARG(QVariant, QUrl::fromLocalFile(b.path()))));
        return result.toBool();
    };
    REQUIRE_FALSE(transition());
    REQUIRE(store->databasePath() == a.filePath(".zinc/zinc.db"));
    REQUIRE(tree->property("_inlineText").toString() == "Retained inline draft");
    REQUIRE_FALSE(tree->property("_inlineMode").toString().isEmpty());
    REQUIRE_FALSE(window->property(preview ? "lastError" : "workspaceError").toString().isEmpty());
    REQUIRE(store->getPage(page).value("title").toString() == "Original page");
    REQUIRE(store->getNotebook(notebook).value("name").toString() == "Original notebook");
    REQUIRE(store->getAllNotebooks().size() == notebookCount);
    execute("DROP TRIGGER fail_inline");
    REQUIRE(transition());
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, QUrl::fromLocalFile(a.path()))));
    REQUIRE(result.toBool());
    if (edit == 0) REQUIRE(store->getPage(page).value("title").toString() == "Retained inline draft");
    else if (edit == 2) REQUIRE(store->getNotebook(notebook).value("name").toString() == "Retained inline draft");
    else {
        REQUIRE(store->getAllNotebooks().size() == notebookCount + 1);
        bool saved = false;
        for (const auto& entry : store->getAllNotebooks()) {
            const auto row = entry.toMap();
            if (row.value("name").toString() == "Retained inline draft") saved = true;
        }
        REQUIRE(saved);
    }
}

TEST_CASE("Detached editors retain failed saves and release across workspace transitions", "[workspace][workspace-shell][workspace-detached]") {
    zinc::ui::registerQmlTypes();
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir a, b;
    QQmlEngine engine;
    QSignalSpy warnings(&engine, &QQmlEngine::warnings);
    engine.rootContext()->setContextProperty("gammaRaySafeMode", true);
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(a.path())));
    const auto first = store->createPage("Hidden detached", "", "", 0, 0);
    const auto second = store->createPage("Active detached", "", "", 0, 0);
    auto* preferences = engine.singletonInstance<QObject*>("zinc", "GeneralPreferences");
    REQUIRE(preferences);
    REQUIRE(preferences->setProperty("saveEditorTabLayoutOnClose", true));
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport zinc\nMain {}", QUrl());
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> window(component.create());
    REQUIRE(window);
    window->setProperty("width", 1100);
    QCoreApplication::processEvents();
    QVariant result;
    const int mode = GENERATE(0, 1);
    INFO("Initial editor mode: " << mode);
    REQUIRE(window->setProperty("editorMode", mode));
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openPoppedPageInNewTab", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, first), Q_ARG(QVariant, "")));
    REQUIRE(result.toBool());
    const auto root = engine.newQObject(window.get());
    const auto model = root.property("poppedEditorTabs").property(0);
    const auto windowId = model.property("windowId").toString();
    const auto firstTabId = model.property("activeTabId").toString();
    REQUIRE_FALSE(windowId.isEmpty());
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openPoppedPageInNewTab", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, second), Q_ARG(QVariant, windowId)));
    REQUIRE(result.toBool());
    REQUIRE(QMetaObject::invokeMethod(window.get(), "activatePoppedEditorTab", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, windowId), Q_ARG(QVariant, firstTabId)));
    REQUIRE(result.toBool());
    QCoreApplication::processEvents();
    QPointer<QQuickWindow> detached = qobject_cast<QQuickWindow*>(root.property("poppedEditorWindowObjects").property(windowId).toQObject());
    REQUIRE(detached);
    auto detachedObject = engine.newQObject(detached);
    QPointer<QObject> hidden = detachedObject.property(mode == 0 ? "poppedBlockEditor" : "poppedMarkdownEditor").toQObject();
    REQUIRE(hidden);
    REQUIRE(hidden->property("pageId").toString().toStdString() == first.toStdString());
    REQUIRE(engine.newQObject(hidden).property("tabPage").property("id").toString().toStdString() == first.toStdString());
    const auto secondTabId = root.property("poppedEditorTabs").property(0).property("tabs").property(1).property("tabId").toString();
    REQUIRE(QMetaObject::invokeMethod(window.get(), "activatePoppedEditorTab", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, windowId), Q_ARG(QVariant, secondTabId)));
    REQUIRE(result.toBool());
    QCoreApplication::processEvents();
    REQUIRE(QMetaObject::invokeMethod(detached, "switchPoppedEditorMode"));
    QPointer<QObject> active = detachedObject.property(mode == 0 ? "poppedMarkdownEditor" : "poppedBlockEditor").toQObject();
    REQUIRE(active);
    REQUIRE(hidden->property("pageId").toString().toStdString() == first.toStdString());
    REQUIRE(active->property("pageId").toString().toStdString() == second.toStdString());
    REQUIRE(engine.newQObject(hidden).property("tabPage").property("id").toString().toStdString() == first.toStdString());
    auto edit = [](QObject* editor, int editorMode, const QString& text) {
        if (editorMode == 0) {
            REQUIRE(QMetaObject::invokeMethod(editor, "loadFromMarkdown", Q_ARG(QVariant, text)));
        } else {
            REQUIRE(QMetaObject::invokeMethod(editor, "replaceRange", Q_ARG(QVariant, 0), Q_ARG(QVariant, 0),
                Q_ARG(QVariant, text), Q_ARG(QVariant, 0)));
        }
        REQUIRE(editor->setProperty("dirty", true));
    };
    edit(hidden, mode, "Hidden content");
    edit(active, 1 - mode, "Active content");
    REQUIRE_FALSE(hidden->property("visible").toBool());
    execute("CREATE TRIGGER fail_detached_content BEFORE UPDATE OF content_markdown ON pages BEGIN SELECT RAISE(FAIL, 'detached save failure'); END");
    REQUIRE_FALSE(detached->close());
    REQUIRE(detached);
    REQUIRE(detached->isVisible());
    REQUIRE(hidden);
    REQUIRE(hidden->property("dirty").toBool());
    REQUIRE(root.property("poppedEditorWindowObjects").property(windowId).toQObject() == detached);
    REQUIRE(QMetaObject::invokeMethod(window.get(), "closePoppedEditorWindow", Q_RETURN_ARG(QVariant, result), Q_ARG(QVariant, windowId)));
    REQUIRE_FALSE(result.toBool());
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result), Q_ARG(QVariant, QUrl::fromLocalFile(b.path()))));
    REQUIRE_FALSE(result.toBool());
    execute("DROP TRIGGER fail_detached_content");
    REQUIRE(QMetaObject::invokeMethod(hidden, "titleEdited", Q_ARG(QString, "Pending detached title")));
    execute("CREATE TRIGGER fail_detached_title BEFORE UPDATE OF title ON pages BEGIN SELECT RAISE(FAIL, 'detached title failure'); END");
    REQUIRE_FALSE(detached->close());
    REQUIRE(detached->isVisible());
    execute("DROP TRIGGER fail_detached_title");
    QTemporaryDir backup;
    REQUIRE(QFile::rename(stateEnvironment.statePath(), backup.filePath("state.ini")));
    REQUIRE(QDir().mkdir(stateEnvironment.statePath()));
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result), Q_ARG(QVariant, QUrl::fromLocalFile(b.path()))));
    REQUIRE_FALSE(result.toBool());
    REQUIRE(store->databasePath() == a.filePath(".zinc/zinc.db"));
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCoreApplication::processEvents();
    REQUIRE(detached);
    REQUIRE(detached->isVisible());
    REQUIRE(hidden);
    REQUIRE(hidden->property("pageId").toString() == first);
    INFO(store->getPageContentMarkdown(second).toStdString());
    REQUIRE(store->getPageContentMarkdown(second).contains("Active content"));
    REQUIRE(QDir().rmdir(stateEnvironment.statePath()));
    REQUIRE(QFile::rename(backup.filePath("state.ini"), stateEnvironment.statePath()));
    edit(hidden, mode, "After rollback ");
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result), Q_ARG(QVariant, QUrl::fromLocalFile(b.path()))));
    REQUIRE(result.toBool());
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QTest::qWait(400);
    REQUIRE_FALSE(detached);
    REQUIRE_FALSE(hidden);
    REQUIRE_FALSE(active);
    REQUIRE(root.property("poppedEditorTabs").property("length").toInt() == 0);
    REQUIRE(ownPages(*store).isEmpty());
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result), Q_ARG(QVariant, QUrl::fromLocalFile(a.path()))));
    REQUIRE(result.toBool());
    REQUIRE(store->getPage(first).value("title").toString() == "Pending detached title");
    REQUIRE(store->getPageContentMarkdown(first).contains("After rollback"));
    INFO("Final active content: " << store->getPageContentMarkdown(second).toStdString());
    REQUIRE(store->getPageContentMarkdown(second).contains("Active content"));
    REQUIRE(root.property("poppedEditorTabs").property("length").toInt() == 1);
    const auto restoredId = root.property("poppedEditorTabs").property(0).property("windowId").toString();
    QPointer<QQuickWindow> restored = qobject_cast<QQuickWindow*>(root.property("poppedEditorWindowObjects").property(restoredId).toQObject());
    REQUIRE(restored);
    REQUIRE(restored->close());
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCoreApplication::processEvents();
    REQUIRE_FALSE(restored);
    REQUIRE(root.property("poppedEditorTabs").property("length").toInt() == 0);
    REQUIRE(store->isReady());
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openPoppedPageInNewTab", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, first), Q_ARG(QVariant, "")));
    REQUIRE(result.toBool());
    REQUIRE(QMetaObject::invokeMethod(window.get(), "closeWorkspace", Q_RETURN_ARG(QVariant, result)));
    REQUIRE(result.toBool());
    REQUIRE_FALSE(store->isReady());
    REQUIRE(root.property("poppedEditorTabs").property("length").toInt() == 0);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCoreApplication::processEvents();
    for (const auto& emission : warnings) {
        for (const auto& warning : emission.at(0).value<QList<QQmlError>>()) {
            INFO(warning.toString().toStdString());
            REQUIRE_FALSE(warning.description().contains("TypeError"));
            REQUIRE_FALSE(warning.description().contains("ReferenceError"));
        }
    }
}

TEST_CASE("Tab removal and mode changes reject failed saves and support retry", "[workspace][workspace-shell][workspace-tab-actions]") {
    zinc::ui::registerQmlTypes();
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir workspace;
    QQmlEngine engine;
    engine.rootContext()->setContextProperty("gammaRaySafeMode", true);
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(workspace.path())));
    const auto page = store->createPage("Source", "", "", 0, 0);
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport zinc\nMain {}", QUrl());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> window(component.create());
    REQUIRE(window);
    window->setProperty("width", 1100);
    const int mode = GENERATE(0, 1);
    const bool mainSource = GENERATE(false, true);
    QString action = GENERATE(QString("closePoppedEditorTab"), QString("popInEditorTab"),
        QString("moveEditorTabToPoppedWindowById"), QString("moveEditorTabToPoppedWindow"), QString("switchEditorMode"));
    if (mainSource && action == "closePoppedEditorTab") action = "closeEditorTab";
    if (mainSource && action == "popInEditorTab") action = "popOutEditorTab";
    if (!mainSource && action == "switchEditorMode") action = "switchPoppedEditorMode";
    INFO("Main source " << mainSource);
    INFO("Mode " << mode << ", action " << action.toStdString());
    REQUIRE(window->setProperty("editorMode", mode));
    QVariant result;
    if (mainSource) {
        REQUIRE(QMetaObject::invokeMethod(window.get(), "openPageInNewTab", Q_RETURN_ARG(QVariant, result), Q_ARG(QVariant, page)));
    } else {
        REQUIRE(QMetaObject::invokeMethod(window.get(), "openPoppedPageInNewTab", Q_RETURN_ARG(QVariant, result),
            Q_ARG(QVariant, page), Q_ARG(QVariant, "")));
    }
    REQUIRE(result.toBool());
    const auto root = engine.newQObject(window.get());
    const auto sourceId = mainSource ? QString() : root.property("poppedEditorTabs").property(0).property("windowId").toString();
    const auto tabId = mainSource ? root.property("activeEditorTabId").toString()
        : root.property("poppedEditorTabs").property(0).property("activeTabId").toString();
    QCoreApplication::processEvents();
    QPointer<QObject> source = mainSource ? window.get() : root.property("poppedEditorWindowObjects").property(sourceId).toQObject();
    REQUIRE(source);
    QPointer<QObject> editor = engine.newQObject(source).property(mainSource
        ? (mode == 0 ? "blockEditor" : "markdownEditor")
        : (mode == 0 ? "poppedBlockEditor" : "poppedMarkdownEditor")).toQObject();
    REQUIRE(editor);
    const auto sibling = store->createPage("Source sibling", "", "", 0, 0);
    if (mainSource) {
        REQUIRE(QMetaObject::invokeMethod(window.get(), "openPageInNewTab", Q_RETURN_ARG(QVariant, result), Q_ARG(QVariant, sibling)));
    } else {
        REQUIRE(QMetaObject::invokeMethod(window.get(), "openPoppedPageInNewTab", Q_RETURN_ARG(QVariant, result),
            Q_ARG(QVariant, sibling), Q_ARG(QVariant, sourceId)));
    }
    REQUIRE(result.toBool());
    QCoreApplication::processEvents();
    REQUIRE_FALSE(editor->property("visible").toBool());
    const int mainTabCount = root.property("editorTabs").property("length").toInt();
    const auto otherPage = store->createPage("Other window", "", "", 0, 0);
    REQUIRE(window->setProperty("activeSecondaryEditorWindowId", ""));
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openPoppedPageInNewTab", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, otherPage), Q_ARG(QVariant, "")));
    REQUIRE(result.toBool());
    const auto target = root.property("poppedEditorTabs").property(mainSource ? 0 : 1);
    const auto targetId = target.property("windowId").toString();
    const auto targetTab = target.property("activeTabId").toString();
    QCoreApplication::processEvents();
    QPointer<QObject> other = root.property("poppedEditorWindowObjects").property(targetId).toQObject();
    REQUIRE(other);
    if (mode == 0) {
        REQUIRE(QMetaObject::invokeMethod(editor, "loadFromMarkdown", Q_ARG(QVariant, "Retained edit")));
    } else {
        REQUIRE(QMetaObject::invokeMethod(editor, "replaceRange", Q_ARG(QVariant, 0), Q_ARG(QVariant, 0),
            Q_ARG(QVariant, "Retained edit"), Q_ARG(QVariant, 0)));
    }
    REQUIRE(editor->setProperty("dirty", true));
    auto apply = [&] {
        if (action.startsWith("switch")) {
            REQUIRE(QMetaObject::invokeMethod(source, action.toUtf8().constData(), Q_RETURN_ARG(QVariant, result)));
        } else if (action.startsWith("move")) {
            REQUIRE(QMetaObject::invokeMethod(window.get(), action.toUtf8().constData(), Q_RETURN_ARG(QVariant, result),
                Q_ARG(QVariant, tabId), Q_ARG(QVariant, action.endsWith("ById") ? targetId : targetTab)));
        } else {
            REQUIRE(QMetaObject::invokeMethod(window.get(), action.toUtf8().constData(), Q_RETURN_ARG(QVariant, result), Q_ARG(QVariant, tabId)));
        }
        return result.toBool();
    };
    execute("CREATE TRIGGER fail_tab_content BEFORE UPDATE OF content_markdown ON pages BEGIN SELECT RAISE(FAIL, 'tab save failure'); END");
    REQUIRE_FALSE(apply());
    REQUIRE(window->property("editorMode").toInt() == mode);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCoreApplication::processEvents();
    REQUIRE(source);
    REQUIRE(editor);
    REQUIRE(editor->property("dirty").toBool());
    REQUIRE(root.property("poppedEditorTabs").property("length").toInt() == (mainSource ? 1 : 2));
    REQUIRE(root.property("editorTabs").property("length").toInt() == mainTabCount);
    REQUIRE(root.property("poppedEditorWindowObjects").property(targetId).toQObject() == other);
    execute("DROP TRIGGER fail_tab_content");
    REQUIRE(QMetaObject::invokeMethod(editor, "titleEdited", Q_ARG(QString, "Retained title")));
    execute("CREATE TRIGGER fail_tab_title BEFORE UPDATE OF title ON pages BEGIN SELECT RAISE(FAIL, 'tab title failure'); END");
    REQUIRE_FALSE(apply());
    REQUIRE(window->property("editorMode").toInt() == mode);
    REQUIRE(source);
    REQUIRE(editor);
    REQUIRE(root.property("editorTabs").property("length").toInt() == mainTabCount);
    execute("DROP TRIGGER fail_tab_title");
    auto* otherEditor = engine.newQObject(other).property(mode == 0 ? "poppedBlockEditor" : "poppedMarkdownEditor").toQObject();
    REQUIRE(otherEditor);
    REQUIRE(QMetaObject::invokeMethod(otherEditor, "titleEdited", Q_ARG(QString, "Updated destination")));
    REQUIRE(apply());
    if (action.startsWith("switch")) REQUIRE(window->property("editorMode").toInt() == 1 - mode);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCoreApplication::processEvents();
    REQUIRE(store->getPageContentMarkdown(page).contains("Retained edit"));
    REQUIRE(store->getPage(page).value("title").toString() == "Retained title");
    if (action.startsWith("move") || action == "popOutEditorTab") {
        bool found = false;
        const auto windows = root.property("poppedEditorTabs");
        for (int i = 0; i < windows.property("length").toInt(); ++i) {
            const auto tabs = windows.property(i).property("tabs");
            for (int j = 0; j < tabs.property("length").toInt(); ++j) {
                const auto tab = tabs.property(j);
                if (tab.property("pageId").toString() == otherPage)
                    REQUIRE(tab.property("title").toString() == "Updated destination");
                if (tab.property("tabId").toString() != tabId) continue;
                REQUIRE(tab.property("title").toString() == "Retained title");
                found = true;
            }
        }
        REQUIRE(found);
    }

    REQUIRE(root.property("poppedEditorWindowObjects").property(targetId).toQObject() == other);
    REQUIRE(QMetaObject::invokeMethod(window.get(), "closeWorkspace", Q_RETURN_ARG(QVariant, result)));
    REQUIRE(result.toBool());
}

TEST_CASE("Detached drops retain tabs and both windows across workspace transitions", "[workspace][workspace-shell][workspace-tab-drop]") {
    zinc::ui::registerQmlTypes();
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir workspace, replacement;
    QQmlEngine engine;
    QSignalSpy warnings(&engine, &QQmlEngine::warnings);
    engine.rootContext()->setContextProperty("gammaRaySafeMode", true);
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(workspace.path())));
    const auto page = store->createPage("Dropped page", "", "", 0, 0);
    auto* preferences = engine.singletonInstance<QObject*>("zinc", "GeneralPreferences");
    REQUIRE(preferences);
    REQUIRE(preferences->setProperty("saveEditorTabLayoutOnClose", true));
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport zinc\nMain {}", QUrl());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> window(component.create());
    REQUIRE(window);
    window->setProperty("width", 1100);
    const int mode = GENERATE(0, 1);
    const bool hasSibling = GENERATE(false, true);
    INFO("Mode " << mode << ", sibling " << hasSibling);
    REQUIRE(window->setProperty("editorMode", mode));
    QVariant result;
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openPoppedPageInNewTab", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, page), Q_ARG(QVariant, "")));
    REQUIRE(result.toBool());
    const auto root = engine.newQObject(window.get());
    const auto model = root.property("poppedEditorTabs").property(0);
    const auto windowId = model.property("windowId").toString();
    const auto tabId = model.property("activeTabId").toString();
    QCoreApplication::processEvents();
    QPointer<QObject> detached = root.property("poppedEditorWindowObjects").property(windowId).toQObject();
    REQUIRE(detached);
    QPointer<QObject> editor = engine.newQObject(detached).property(mode == 0 ? "poppedBlockEditor" : "poppedMarkdownEditor").toQObject();
    REQUIRE(editor);
    if (hasSibling) {
        const auto sibling = store->createPage("Sibling", "", "", 0, 0);
        REQUIRE(QMetaObject::invokeMethod(window.get(), "openPoppedPageInNewTab", Q_RETURN_ARG(QVariant, result),
            Q_ARG(QVariant, sibling), Q_ARG(QVariant, windowId)));
        REQUIRE(result.toBool());
        QCoreApplication::processEvents();
    }
    const auto otherPage = store->createPage("Second window", "", "", 0, 0);
    REQUIRE(window->setProperty("activeSecondaryEditorWindowId", ""));
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openPoppedPageInNewTab", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, otherPage), Q_ARG(QVariant, "")));
    REQUIRE(result.toBool());
    const auto otherId = root.property("poppedEditorTabs").property(1).property("windowId").toString();
    QCoreApplication::processEvents();
    QPointer<QObject> other = root.property("poppedEditorWindowObjects").property(otherId).toQObject();
    REQUIRE(other);
    QPointer<QObject> otherEditor = engine.newQObject(other).property(mode == 0 ? "poppedBlockEditor" : "poppedMarkdownEditor").toQObject();
    REQUIRE(otherEditor);
    auto edit = [&](QObject* target, const QString& text) {
        if (mode == 0) {
            REQUIRE(QMetaObject::invokeMethod(target, "loadFromMarkdown", Q_ARG(QVariant, text)));
        } else {
            REQUIRE(QMetaObject::invokeMethod(target, "replaceRange", Q_ARG(QVariant, 0), Q_ARG(QVariant, 0),
                Q_ARG(QVariant, text), Q_ARG(QVariant, 0)));
        }
        REQUIRE(target->setProperty("dirty", true));
    };
    edit(editor, "Dropped content");
    edit(otherEditor, "Second content");
    auto drop = [&] {
        REQUIRE(QMetaObject::invokeMethod(window.get(), "moveEditorTabToPoppedWindowById", Q_RETURN_ARG(QVariant, result),
            Q_ARG(QVariant, tabId), Q_ARG(QVariant, windowId)));
        return result.toBool();
    };
    execute("CREATE TRIGGER fail_drop_content BEFORE UPDATE OF content_markdown ON pages BEGIN SELECT RAISE(FAIL, 'drop failure'); END");
    REQUIRE_FALSE(drop());
    REQUIRE(editor->property("dirty").toBool());
    REQUIRE(root.property("poppedEditorTabs").property(0).property("tabs").property("length").toInt() == (hasSibling ? 2 : 1));
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, QUrl::fromLocalFile(replacement.path()))));
    REQUIRE_FALSE(result.toBool());
    REQUIRE(root.property("poppedEditorWindowObjects").property(windowId).toQObject() == detached);
    REQUIRE(root.property("poppedEditorWindowObjects").property(otherId).toQObject() == other);
    execute("DROP TRIGGER fail_drop_content");
    REQUIRE(QMetaObject::invokeMethod(editor, "titleEdited", Q_ARG(QString, "Dropped title")));
    REQUIRE(drop());
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCoreApplication::processEvents();
    REQUIRE(detached);
    REQUIRE(editor);
    REQUIRE(root.property("poppedEditorWindowObjects").property(windowId).toQObject() == detached);
    REQUIRE(root.property("poppedEditorTabs").property("length").toInt() == 2);
    const auto after = root.property("poppedEditorTabs").property(0);
    REQUIRE(after.property("activeTabId").toString() == tabId);
    const auto tabs = after.property("tabs");
    REQUIRE(tabs.property("length").toInt() == (hasSibling ? 2 : 1));
    REQUIRE(tabs.property(hasSibling ? 1 : 0).property("tabId").toString() == tabId);
    REQUIRE(tabs.property(hasSibling ? 1 : 0).property("title").toString() == "Dropped title");
    REQUIRE(store->getPageContentMarkdown(page).contains("Dropped content"));
    REQUIRE(drop());
    REQUIRE(root.property("poppedEditorTabs").property(0).property("tabs").property("length").toInt() == (hasSibling ? 2 : 1));
    REQUIRE(root.property("poppedEditorWindowObjects").property(otherId).toQObject() == other);
    REQUIRE(store->getPageContentMarkdown(otherPage).contains("Second content"));
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, QUrl::fromLocalFile(replacement.path()))));
    REQUIRE(result.toBool());
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QTest::qWait(400);
    REQUIRE_FALSE(detached);
    REQUIRE_FALSE(editor);
    REQUIRE_FALSE(other);
    REQUIRE_FALSE(otherEditor);
    REQUIRE(root.property("poppedEditorTabs").property("length").toInt() == 0);
    REQUIRE(ownPages(*store).isEmpty());
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, QUrl::fromLocalFile(workspace.path()))));
    REQUIRE(result.toBool());
    REQUIRE(root.property("poppedEditorTabs").property("length").toInt() == 2);
    const auto restored = root.property("poppedEditorTabs");
    for (int i = 0; i < 2; ++i) {
        const auto restoredId = restored.property(i).property("windowId").toString();
        REQUIRE(root.property("poppedEditorWindowObjects").property(restoredId).toQObject());
    }
    const auto restoredTabs = restored.property(0).property("tabs");
    REQUIRE(restoredTabs.property("length").toInt() == (hasSibling ? 2 : 1));
    REQUIRE(restoredTabs.property(hasSibling ? 1 : 0).property("pageId").toString() == page);
    REQUIRE(restored.property(1).property("tabs").property(0).property("pageId").toString() == otherPage);
    REQUIRE(store->getPageContentMarkdown(page).contains("Dropped content"));
    REQUIRE(store->getPageContentMarkdown(otherPage).contains("Second content"));
    REQUIRE(store->getPage(page).value("title").toString() == "Dropped title");
    REQUIRE(QMetaObject::invokeMethod(window.get(), "closeWorkspace", Q_RETURN_ARG(QVariant, result)));
    REQUIRE(result.toBool());
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCoreApplication::processEvents();
    for (const auto& emission : warnings) {
        for (const auto& warning : emission.at(0).value<QList<QQmlError>>()) {
            INFO(warning.toString().toStdString());
            REQUIRE_FALSE(warning.description().contains("TypeError"));
            REQUIRE_FALSE(warning.description().contains("ReferenceError"));
        }
    }
}

TEST_CASE("Deferred Main callbacks follow successful rejected and closed workspace sessions", "[workspace][workspace-shell][workspace-deferred]") {
    zinc::ui::registerQmlTypes();
    const auto previousOrganization = QCoreApplication::organizationName();
    const auto restoreOrganization = qScopeGuard([&] { QCoreApplication::setOrganizationName(previousOrganization); });
    LocalStateEnvironment stateEnvironment;
    QCoreApplication::setOrganizationName("zinc-deferred-" + QUuid::createUuid().toString(QUuid::WithoutBraces));
    QCoreApplication::setApplicationName("zinc_qml_tests");
    WorkspaceEnvironment environment;
    QTemporaryDir a, b;
    QQmlEngine engine;
    QSignalSpy warnings(&engine, &QQmlEngine::warnings);
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    const QString page = "identical-page-id";
    auto seed = [&](const QString& folder, const QString& title) {
        REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(folder)));
        store->applyPageUpdates({QVariantMap{{"pageId", page}, {"title", title}, {"contentMarkdown", title + " content"},
            {"updatedAt", "2026-01-01 00:00:00"}}});
        REQUIRE(store->getPage(page).value("title").toString() == title);
    };
    seed(b.path(), "B");
    seed(a.path(), "A");
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import zinc
        Main {
            property int callbacksRun: 0
            function queueTitle(page, title) {
                scheduleLater(function() {
                    callbacksRun += 1
                    DataStore.renamePage(page, title)
                })
            }
        }
    )", QUrl());
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> window(component.create());
    REQUIRE(window);
    REQUIRE(window->property("syncDisabled").toBool());
    REQUIRE_FALSE(window->property("gammaRaySafeModeEnabled").toBool());
    QTest::qWait(300);
    auto requireSyncStopped = [&] {
        const auto controllers = window->findChildren<zinc::ui::SyncController*>();
        REQUIRE_FALSE(controllers.isEmpty());
        for (const auto* controller : controllers) REQUIRE_FALSE(controller->isSyncing());
    };
    requireSyncStopped();
    const int width = GENERATE(480, 1100);
    REQUIRE(window->setProperty("width", width));
    REQUIRE(QMetaObject::invokeMethod(window.get(), "navigateToPage", Q_ARG(QVariant, page), Q_ARG(QVariant, QVariantMap{})));
    QCoreApplication::processEvents();
    auto queue = [&](const QString& title) {
        REQUIRE(QMetaObject::invokeMethod(window.get(), "queueTitle", Q_ARG(QVariant, page), Q_ARG(QVariant, title)));
    };
    QVariant result;
    auto open = [&](const QString& folder) {
        REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
            Q_ARG(QVariant, QUrl::fromLocalFile(folder))));
        requireSyncStopped();
        return result.toBool();
    };
    queue("Queued A");
    QCoreApplication::processEvents();
    REQUIRE(window->property("callbacksRun").toInt() == 1);
    REQUIRE(store->getPage(page).value("title").toString() == "Queued A");
    queue("Stale A");
    REQUIRE(QMetaObject::invokeMethod(window.get(), "switchEditorMode", Q_RETURN_ARG(QVariant, result)));
    REQUIRE(result.toBool());
    REQUIRE(open(b.path()));
    QTest::qWait(350);
    REQUIRE(window->property("callbacksRun").toInt() == 1);
    REQUIRE(store->getPage(page).value("title").toString() == "B");
    REQUIRE(store->getPageContentMarkdown(page).contains("B content"));
    QTemporaryDir backup;
    REQUIRE(QFile::rename(stateEnvironment.statePath(), backup.filePath("state.ini")));
    REQUIRE(QDir().mkdir(stateEnvironment.statePath()));
    queue("Retained B");
    REQUIRE_FALSE(open(a.path()));
    QCoreApplication::processEvents();
    REQUIRE(window->property("callbacksRun").toInt() == 2);
    REQUIRE(store->databasePath() == b.filePath(".zinc/zinc.db"));
    REQUIRE(store->getPage(page).value("title").toString() == "Retained B");
    REQUIRE(QDir().rmdir(stateEnvironment.statePath()));
    REQUIRE(QFile::rename(backup.filePath("state.ini"), stateEnvironment.statePath()));
    queue("Stale closed B");
    REQUIRE(QMetaObject::invokeMethod(window.get(), "closeWorkspace", Q_RETURN_ARG(QVariant, result)));
    REQUIRE(result.toBool());
    QTest::qWait(350);
    REQUIRE(window->property("callbacksRun").toInt() == 2);
    REQUIRE_FALSE(store->isReady());
    requireSyncStopped();
    REQUIRE(open(a.path()));
    QCoreApplication::processEvents();
    REQUIRE(store->getPage(page).value("title").toString() == "Queued A");
    const auto second = store->createPage("Second deferred tab", "", "", 0, 0);
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openPoppedPageInNewTab", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, page), Q_ARG(QVariant, "")));
    REQUIRE(result.toBool());
    const auto root = engine.newQObject(window.get());
    const auto detachedId = root.property("poppedEditorTabs").property(0).property("windowId").toString();
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openPoppedPageInNewTab", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, second), Q_ARG(QVariant, detachedId)));
    REQUIRE(result.toBool());
    QCoreApplication::processEvents();
    QPointer<QObject> detached = root.property("poppedEditorWindowObjects").property(detachedId).toQObject();
    REQUIRE(detached);
    auto* shortcuts = engine.singletonInstance<QObject*>("zinc", "ShortcutPreferences");
    REQUIRE(shortcuts);
    const auto shortcutProperty = GENERATE("previousEditorTabShortcut", "nextEditorTabShortcut");
    INFO("Width " << width << ", shortcut " << shortcutProperty);
    const auto tabSequence = shortcuts->property(shortcutProperty).toString();
    QObject* tabShortcut = nullptr;
    for (auto* object : detached->findChildren<QObject*>()) {
        if (object->metaObject()->indexOfSignal("activated()") >= 0
                && object->property("sequence").toString() == tabSequence) tabShortcut = object;
    }
    REQUIRE(tabShortcut);
    REQUIRE(QMetaObject::invokeMethod(tabShortcut, "activated"));
    REQUIRE(QMetaObject::invokeMethod(window.get(), "closePoppedEditorWindow", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, detachedId)));
    REQUIRE(result.toBool());
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCoreApplication::processEvents();
    REQUIRE_FALSE(detached);
    REQUIRE(store->getPage(page).value("title").toString() == "Queued A");
    queue("Destroyed shell");
    window.reset();
    QTest::qWait(350);
    REQUIRE(store->getPage(page).value("title").toString() == "Queued A");
    for (const auto& emission : warnings) {
        for (const auto& warning : emission.at(0).value<QList<QQmlError>>()) {
            INFO(warning.toString().toStdString());
            REQUIRE_FALSE(warning.description().contains("TypeError"));
            REQUIRE_FALSE(warning.description().contains("ReferenceError"));
        }
    }
}

TEST_CASE("Loopback sync callbacks cannot continue into a replacement Main workspace", "[workspace][workspace-shell][workspace-loopback][sync]") {
    zinc::ui::registerQmlTypes();
    const auto previousOrganization = QCoreApplication::organizationName();
    const auto restoreOrganization = qScopeGuard([&] { QCoreApplication::setOrganizationName(previousOrganization); });
    LocalStateEnvironment stateEnvironment;
    QCoreApplication::setOrganizationName("zinc-loopback-" + QUuid::createUuid().toString(QUuid::WithoutBraces));
    QCoreApplication::setApplicationName("zinc_qml_tests");
    WorkspaceEnvironment environment;
    QTemporaryDir a, b, backup;
    zinc::network::LoopbackSyncTransport transport;
    QQmlEngine engine;
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(a.path())));
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport zinc\nMain {}", QUrl());
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> window(component.create());
    REQUIRE(window);
    REQUIRE(window->setProperty("width", GENERATE(480, 1100)));
    REQUIRE_FALSE(window->property("gammaRaySafeModeEnabled").toBool());
    auto* controller = window->findChild<zinc::ui::SyncController*>();
    REQUIRE(controller);
    REQUIRE(controller->dataStore() == store);
    auto* manager = controller->findChild<zinc::network::SyncManager*>();
    REQUIRE(manager);
    manager->attachLoopbackTransport(&transport);
    REQUIRE(controller->configure("Channel A", "Main"));
    const auto deviceKey = "sync/workspace_devices/" + store->workspaceStorageId() + "/device_id";
    const auto device = zinc::Uuid::parse(QSettings().value(deviceKey).toString().toStdString());
    REQUIRE(device);
    const auto peerId = zinc::Uuid::generate();
    zinc::network::SyncManager peer;
    peer.attachLoopbackTransport(&transport);
    peer.initialize(zinc::crypto::generate_keypair(), "Channel A", "Peer", peerId);
    REQUIRE(controller->startSync());
    REQUIRE(peer.start());
    REQUIRE(controller->listeningPort() == 0);
    REQUIRE(transport.connectPeers(*device, peerId));
    QTest::qWait(50);
    REQUIRE(controller->peerCount() == 1);
    const int scenario = GENERATE(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11);
    INFO("Scenario " << scenario);
    const bool closing = scenario == 7 || scenario == 10;
    const bool rejected = scenario == 8 || scenario == 11;
    const bool discovery = scenario >= 9;
    if (rejected) {
        REQUIRE(QFile::rename(stateEnvironment.statePath(), backup.filePath("state.ini")));
        REQUIRE(QDir().mkdir(stateEnvironment.statePath()));
    }
    bool attempted = false;
    bool changed = false;
    auto transition = [&](const auto&) {
        if (attempted) return;
        attempted = true;
        QVariant result;
        if (closing) {
            REQUIRE(QMetaObject::invokeMethod(window.get(), "closeWorkspace", Q_RETURN_ARG(QVariant, result)));
        } else {
            REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
                Q_ARG(QVariant, QUrl::fromLocalFile(b.path()))));
        }
        changed = result.toBool();
    };
    using Controller = zinc::ui::SyncController;
    QMetaObject::Connection hook;
    if (discovery) {
        hook = QObject::connect(controller, &Controller::peerDiscovered, window.get(),
            [&](const QString&, const QString&, const QString&, int) { transition(QVariant{}); });
    } else switch (scenario) {
        case 1: hook = QObject::connect(controller, &Controller::attachmentSnapshotReceivedAttachments, window.get(), transition); break;
        case 2: hook = QObject::connect(controller, &Controller::pageSnapshotReceivedPages, window.get(), transition); break;
        case 3: hook = QObject::connect(controller, &Controller::blockSnapshotReceivedBlocks, window.get(), transition); break;
        case 4: hook = QObject::connect(controller, &Controller::deletedPageSnapshotReceivedPages, window.get(), transition); break;
        case 5: hook = QObject::connect(controller, &Controller::notebookSnapshotReceivedNotebooks, window.get(), transition); break;
        case 6: hook = QObject::connect(controller, &Controller::deletedNotebookSnapshotReceivedNotebooks, window.get(), transition); break;
        default: hook = QObject::connect(controller, &Controller::pageSnapshotReceived, window.get(), transition); break;
    }
    const auto payload = QJsonDocument(QJsonObject{
        {"pages", QJsonArray{QJsonObject{{"pageId", "old-page"}, {"title", "Old session"},
            {"contentMarkdown", "old content"}, {"updatedAt", "2026-01-01 00:00:00"}}}},
        {"attachments", QJsonArray{QJsonObject{{"attachmentId", "old-attachment"}}}},
        {"blocks", QJsonArray{QJsonObject{{"pageId", "old-page"}, {"blockId", "old-block"}}}},
        {"deletedPages", QJsonArray{QJsonObject{{"pageId", "old-deletion"}}}},
        {"notebooks", QJsonArray{QJsonObject{{"notebookId", "old-notebook"}, {"name", "Old notebook"}}}},
        {"deletedNotebooks", QJsonArray{QJsonObject{{"notebookId", "old-notebook-deletion"}}}}
    }).toJson(QJsonDocument::Compact);
    const zinc::network::PeerInfo discoveredPeer{
        .device_id = peerId, .device_name = "Old peer", .host = QHostAddress::LocalHost,
        .port = 47888, .workspace_name = "Channel A",
        .protocol_version = zinc::network::DiscoveryService::PROTOCOL_VERSION};
    if (discovery) manager->peerDiscovered(discoveredPeer);
    else peer.sendPageSnapshot(std::vector<uint8_t>(payload.begin(), payload.end()));
    const QByteArray presence = R"({"pageId":"old-page","blockIndex":0,"cursorPos":3,"autoSyncEnabled":true})";
    transport.send(peerId, zinc::network::MessageType::PresenceUpdate, std::vector<uint8_t>(presence.begin(), presence.end()));
    QTest::qWait(400);
    REQUIRE(attempted);
    REQUIRE(changed == !rejected);
    QObject::disconnect(hook);
    REQUIRE_FALSE(controller->isSyncing());
    REQUIRE(controller->peerCount() == 0);
    REQUIRE(controller->remoteCursors().isEmpty());
    REQUIRE(controller->discoveredPeers().isEmpty());
    REQUIRE_FALSE(transport.isConnected(*device, peerId));
    if (rejected) {
        REQUIRE(store->databasePath() == a.filePath(".zinc/zinc.db"));
        REQUIRE(store->getPage("old-page").isEmpty());
        REQUIRE(QDir().rmdir(stateEnvironment.statePath()));
        REQUIRE(QFile::rename(backup.filePath("state.ini"), stateEnvironment.statePath()));
        REQUIRE(controller->tryAutoStart("Main"));
        REQUIRE(controller->legacyWorkspaceName() == "Channel A");
        REQUIRE(controller->startSync());
        REQUIRE(transport.connectPeers(*device, peerId));
        if (discovery) {
            manager->peerDiscovered(discoveredPeer);
            REQUIRE(controller->discoveredPeers().size() == 1);
            REQUIRE(controller->discoveredPeers().first().toMap().value("port").toInt() == 47888);
        }
        peer.sendPageSnapshot(std::vector<uint8_t>(payload.begin(), payload.end()));
        QTest::qWait(400);
        REQUIRE(store->getPage("old-page").value("title").toString() == "Old session");
    } else if (closing) {
        REQUIRE_FALSE(store->isReady());
        REQUIRE(controller->dataStore() == nullptr);
    } else {
        REQUIRE(store->databasePath() == b.filePath(".zinc/zinc.db"));
        REQUIRE(ownPages(*store).isEmpty());
        REQUIRE(controller->dataStore() == store);
    }
    controller->shutdownWorkspaceSession();
}

TEST_CASE("Workspace selection restarts only the active isolated sync session", "[workspace][workspace-shell][workspace-auto-restart][workspace-network][sync]") {
    zinc::ui::registerQmlTypes();
    const auto previousOrganization = QCoreApplication::organizationName();
    const auto restoreOrganization = qScopeGuard([&] { QCoreApplication::setOrganizationName(previousOrganization); });
    LocalStateEnvironment stateEnvironment;
    QCoreApplication::setOrganizationName("zinc-auto-restart-" + QUuid::createUuid().toString(QUuid::WithoutBraces));
    WorkspaceEnvironment environment;
    const auto previousDiscovery = qgetenv("ZINC_SYNC_DISABLE_DISCOVERY");
    const bool discoveryWasSet = qEnvironmentVariableIsSet("ZINC_SYNC_DISABLE_DISCOVERY");
    const auto restoreDiscovery = qScopeGuard([&] {
        if (discoveryWasSet) qputenv("ZINC_SYNC_DISABLE_DISCOVERY", previousDiscovery);
        else qunsetenv("ZINC_SYNC_DISABLE_DISCOVERY");
    });
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");
    const bool realTcp = GENERATE(false, true);
    const bool rejected = GENERATE(true, false);
    const bool legacyRollback = realTcp && rejected ? GENERATE(false, true) : false;
    CAPTURE(realTcp, rejected, legacyRollback);
    QTemporaryDir a, b, backup;
    zinc::network::LoopbackSyncTransport transport;
    QQmlEngine engine;
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    const auto peerBId = zinc::Uuid::generate();
    QString deviceBKey;
    if (!rejected) {
        REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(b.path())));
        store->savePairedDevice(QString::fromStdString(peerBId.to_string()), "B peer", "Channel B");
        zinc::ui::SyncController configuration;
        configuration.setDataStore(store);
        REQUIRE(configuration.configure("Channel B", "Main B"));
        deviceBKey = "sync/workspace_devices/" + store->workspaceStorageId() + "/device_id";
        configuration.shutdownWorkspaceSession();
    }
    if (legacyRollback) REQUIRE(store->initialize());
    else REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(a.path())));
    const auto originalPath = store->databasePath();
    QQmlComponent component(&engine);
    // Enable automatic startup only after configuring the isolated session.
    QFile mainSource(":/qt/qml/zinc/qml/Main.qml");
    REQUIRE(mainSource.open(QIODevice::ReadOnly));
    auto source = mainSource.readAll();
    const QByteArray disabledExpression = "Qt.application.arguments.indexOf(\"--no-sync\") !== -1 || gammaRaySafeModeEnabled";
    REQUIRE(source.count(disabledExpression) == 1);
    source.replace(disabledExpression, "!testSyncEnabled");
    engine.rootContext()->setContextProperty("testSyncEnabled", false);
    component.setData(source, QUrl("qrc:/qt/qml/zinc/qml/Main.qml"));
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> window(component.create());
    REQUIRE(window);
    REQUIRE(window->setProperty("width", GENERATE(480, 1100)));
    auto* controller = window->findChild<zinc::ui::SyncController*>();
    REQUIRE(controller);
    auto* manager = controller->findChild<zinc::network::SyncManager*>();
    REQUIRE(manager);
    if (!realTcp) manager->attachLoopbackTransport(&transport);
    REQUIRE(controller->configure("Channel A", "Main"));
    const auto deviceKey = legacyRollback ? QString("sync/device_id") : "sync/workspace_devices/" + store->workspaceStorageId() + "/device_id";
    const auto device = zinc::Uuid::parse(QSettings().value(deviceKey).toString().toStdString());
    REQUIRE(device);
    const auto peerId = zinc::Uuid::generate();
    zinc::network::SyncManager peer;
    if (!realTcp) peer.attachLoopbackTransport(&transport);
    peer.initialize(zinc::crypto::generate_keypair(), "Channel A", "Peer", peerId);
    peer.setCompatibilityInfo("workspace-test", store->schemaVersion());
    if (realTcp) {
        store->savePairedDevice(QString::fromStdString(peerId.to_string()), "Peer", "Channel A");
        peer.setTrustedPeerIds({*device});
    }
    REQUIRE(controller->startSync());
    REQUIRE(peer.start(0));
    auto reconnect = [&](zinc::network::SyncManager& remote, const zinc::Uuid& remoteId, const zinc::Uuid& localId) {
        QSignalSpy hello(&remote, &zinc::network::SyncManager::peerHelloReceived);
        if (realTcp) {
            manager->connectToEndpoint(remoteId, "127.0.0.1", remote.listeningPort());
        } else {
            REQUIRE(transport.connectPeers(localId, remoteId));
        }
        for (int elapsed = 0; elapsed < 5000 && controller->peerCount() != 1; elapsed += 10)
            QTest::qWait(10);
        REQUIRE(controller->peerCount() == 1);
        if (realTcp) {
            for (int elapsed = 0; elapsed < 5000 && hello.isEmpty(); elapsed += 10) QTest::qWait(10);
            REQUIRE_FALSE(hello.isEmpty());
        }
    };
    reconnect(peer, peerId, *device);
    engine.rootContext()->setContextProperty("testSyncEnabled", true);
    REQUIRE_FALSE(window->property("syncDisabled").toBool());
    const bool pairingOpen = GENERATE(false, true);
    if (pairingOpen) {
        createSettingsDialog(window.get());
        QObject* settings = nullptr;
        for (auto* child : window->findChildren<QObject*>()) {
            if (child->metaObject()->indexOfSignal("pairDeviceRequested()") >= 0) settings = child;
        }
        REQUIRE(settings);
        REQUIRE(QMetaObject::invokeMethod(settings, "pairDeviceRequested"));
        REQUIRE(window->property("pairingFlowActive").toBool());
    }
    if (rejected && !legacyRollback) {
        REQUIRE(QFile::rename(stateEnvironment.statePath(), backup.filePath("state.ini")));
        REQUIRE(QDir().mkdir(stateEnvironment.statePath()));
    }
    const QByteArray stalePayload = R"({"pages":[{"pageId":"stale-page","title":"Before shutdown","contentMarkdown":"stale content","updatedAt":"2026-01-01 00:00:00"}]})";
    peer.sendPageSnapshot(std::vector<uint8_t>(stalePayload.begin(), stalePayload.end()));
    QVariant result;
    const bool closing = legacyRollback ? false : GENERATE(false, true);
    if (legacyRollback) {
        const auto page = store->createPage("Legacy draft", "", "", 0, 0);
        REQUIRE(QMetaObject::invokeMethod(window.get(), "loadCurrentPageInActiveEditor", Q_ARG(QVariant, page)));
        auto* editor = engine.newQObject(window.get()).property("blockEditor").toQObject();
        REQUIRE(editor);
        REQUIRE(QMetaObject::invokeMethod(editor, "loadFromMarkdown", Q_ARG(QVariant, "Draft retained after rejected storage action")));
        REQUIRE(editor->setProperty("dirty", true));
        const auto invalidPath = backup.filePath("not-a-directory");
        QFile invalid(invalidPath);
        REQUIRE(invalid.open(QIODevice::WriteOnly));
        REQUIRE(invalid.write("invalid destination") > 0);
        invalid.close();
        const auto action = GENERATE(QString("open"), QString("create"), QString("move"));
        CAPTURE(action);
        REQUIRE(QMetaObject::invokeMethod(window.get(), "changeLegacyDatabase", Q_RETURN_ARG(QVariant, result),
            Q_ARG(QVariant, action), Q_ARG(QVariant, QUrl::fromLocalFile(invalidPath)),
            Q_ARG(QVariant, QString("replacement.db"))));
        REQUIRE(store->getPageContentMarkdown(page).contains("Draft retained after rejected storage action"));
        REQUIRE(engine.newQObject(window.get()).property("blockEditor").toQObject() == editor);
    } else if (closing) {
        REQUIRE(QMetaObject::invokeMethod(window.get(), "closeWorkspace", Q_RETURN_ARG(QVariant, result)));
    } else {
        REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
            Q_ARG(QVariant, QUrl::fromLocalFile(b.path()))));
    }
    REQUIRE(result.toBool() == !rejected);
    REQUIRE_FALSE(window->property("pairingFlowActive").toBool());
    if (!rejected) {
        QTest::qWait(200);
        REQUIRE(controller->peerCount() == 0);
        REQUIRE(controller->remoteCursors().isEmpty());
        REQUIRE(controller->discoveredPeers().isEmpty());
        REQUIRE(peer.connectedPeerCount() == 0);
        if (closing) {
            REQUIRE_FALSE(store->isReady());
            REQUIRE_FALSE(controller->isSyncing());
            REQUIRE(controller->dataStore() == nullptr);
            REQUIRE(controller->legacyWorkspaceName().isEmpty());
        } else {
            REQUIRE(store->databasePath() == b.filePath(".zinc/zinc.db"));
            REQUIRE(controller->dataStore() == store);
            REQUIRE(controller->isSyncing());
            REQUIRE(controller->legacyWorkspaceName() == "Channel B");
            const auto deviceB = zinc::Uuid::parse(QSettings().value(deviceBKey).toString().toStdString());
            REQUIRE(deviceB);
            REQUIRE(*deviceB != *device);
            const auto devices = store->getPairedDevices();
            REQUIRE(devices.size() == 1);
            REQUIRE(devices.first().toMap().value("deviceId").toString() == QString::fromStdString(peerBId.to_string()));
            zinc::network::SyncManager peerB;
            if (!realTcp) peerB.attachLoopbackTransport(&transport);
            peerB.initialize(zinc::crypto::generate_keypair(), "Channel B", "B peer", peerBId);
            peerB.setCompatibilityInfo("workspace-test", store->schemaVersion());
            peerB.setTrustedPeerIds({*deviceB});
            REQUIRE(peerB.start(0));
            reconnect(peerB, peerBId, *deviceB);
            const QByteArray payloadB = R"({"pages":[{"pageId":"b-page","title":"Fresh B session","contentMarkdown":"B content","updatedAt":"2026-01-01 00:00:00"}]})";
            peerB.sendPageSnapshot(std::vector<uint8_t>(payloadB.begin(), payloadB.end()));
            peer.sendPageSnapshot(std::vector<uint8_t>(stalePayload.begin(), stalePayload.end()));
            QTest::qWait(400);
            REQUIRE(store->getPage("stale-page").isEmpty());
            REQUIRE(store->getPage("b-page").value("title").toString() == "Fresh B session");
        }
        REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
            Q_ARG(QVariant, QUrl::fromLocalFile(a.path()))));
        REQUIRE(result.toBool());
    }
    REQUIRE(store->databasePath() == originalPath);
    REQUIRE(controller->dataStore() == store);
    REQUIRE(controller->isSyncing());
    REQUIRE_FALSE(window->property("pairingFlowActive").toBool());
    REQUIRE(controller->legacyWorkspaceName() == "Channel A");
    REQUIRE((controller->listeningPort() > 0) == realTcp);
    REQUIRE(QSettings().value(deviceKey).toString() == QString::fromStdString(device->to_string()));
    REQUIRE(controller->peerCount() == 0);
    if (!realTcp) REQUIRE_FALSE(transport.isConnected(*device, peerId));
    reconnect(peer, peerId, *device);
    const QByteArray payload = R"({"pages":[{"pageId":"fresh-page","title":"After automatic restart","contentMarkdown":"fresh content","updatedAt":"2026-01-01 00:00:00"}]})";
    peer.sendPageSnapshot(std::vector<uint8_t>(payload.begin(), payload.end()));
    for (int elapsed = 0; elapsed < 5000 && store->getPage("fresh-page").isEmpty(); elapsed += 10) QTest::qWait(10);
    REQUIRE(store->getPage("stale-page").isEmpty());
    REQUIRE(store->getPage("fresh-page").value("title").toString() == "After automatic restart");
    REQUIRE(store->getPage("b-page").isEmpty());
    if (rejected && !legacyRollback) {
        REQUIRE(QDir().rmdir(stateEnvironment.statePath()));
        REQUIRE(QFile::rename(backup.filePath("state.ini"), stateEnvironment.statePath()));
    } else if (!rejected && !closing) {
        REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
            Q_ARG(QVariant, QUrl::fromLocalFile(b.path()))));
        REQUIRE(result.toBool());
        REQUIRE(controller->legacyWorkspaceName() == "Channel B");
        REQUIRE(store->getPage("b-page").value("title").toString() == "Fresh B session");
        REQUIRE(store->getPage("fresh-page").isEmpty());
    }
    controller->shutdownWorkspaceSession();
}

TEST_CASE("Separate image peer process", "[.workspace-image-peer]") {
    const auto commandPath = qEnvironmentVariable("ZINC_IMAGE_PEER_COMMAND");
    if (commandPath.isEmpty()) SKIP("Invoked only by the workspace image delivery regression");
    QCoreApplication::setApplicationName("zinc-image-peer-" + QUuid::createUuid().toString(QUuid::WithoutBraces));
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");
    const auto peerId = zinc::Uuid::parse(qEnvironmentVariable("ZINC_IMAGE_PEER_ID").toStdString());
    REQUIRE(peerId);
    zinc::network::SyncManager peer;
    peer.initialize(zinc::crypto::generate_keypair(), "Images", "Peer", *peerId);
    peer.setCompatibilityInfo("workspace-test", qEnvironmentVariableIntValue("ZINC_IMAGE_PEER_SCHEMA"));
    QObject::connect(&peer, &zinc::network::SyncManager::peerHelloReceived, &peer,
        [](const zinc::Uuid& id, const QString&, const QString&, int) {
            std::printf("image-peer hello %s\n", id.to_string().c_str());
            std::fflush(stdout);
        });
    REQUIRE(peer.start(0));
    std::printf("image-peer port %u\n", peer.listeningPort());
    std::fflush(stdout);
    int lastCommand = 0;
    bool finished = false;
    QTimer commands;
    QObject::connect(&commands, &QTimer::timeout, &peer, [&] {
        QFile file(commandPath);
        if (!file.open(QIODevice::ReadOnly)) return;
        const auto command = QJsonDocument::fromJson(file.readAll()).object();
        const auto sequence = command.value("sequence").toInt();
        if (sequence <= lastCommand) return;
        lastCommand = sequence;
        if (command.contains("trust")) {
            const auto device = zinc::Uuid::parse(command.value("trust").toString().toStdString());
            REQUIRE(device);
            peer.setTrustedPeerIds({*device});
        } else if (command.contains("snapshot")) {
            const auto payload = QJsonDocument(command.value("snapshot").toObject()).toJson();
            peer.sendPageSnapshot(std::vector<uint8_t>(payload.begin(), payload.end()));
        } else if (command.value("finish").toBool()) {
            finished = true;
        }
        std::printf("image-peer ack %d\n", sequence);
        std::fflush(stdout);
    });
    commands.start(10);
    QElapsedTimer deadline;
    deadline.start();
    while (!finished && deadline.elapsed() < 60000) QTest::qWait(10);
    REQUIRE(finished);
    peer.stop();
}

TEST_CASE("Synced images appear after late delivery and stay isolated across workspace replacement", "[workspace][workspace-shell][workspace-attachment-flow][sync]") {
    zinc::ui::registerQmlTypes();
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    const auto previousDiscovery = qgetenv("ZINC_SYNC_DISABLE_DISCOVERY");
    const bool discoveryWasSet = qEnvironmentVariableIsSet("ZINC_SYNC_DISABLE_DISCOVERY");
    const auto restoreDiscovery = qScopeGuard([&] {
        if (discoveryWasSet) qputenv("ZINC_SYNC_DISABLE_DISCOVERY", previousDiscovery);
        else qunsetenv("ZINC_SYNC_DISABLE_DISCOVERY");
    });
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");
    QTemporaryDir a, b;
    QQmlEngine engine;
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(a.path())));
    auto* provider = new zinc::ui::AttachmentAsyncImageProvider(store->attachmentsPath(), store->attachmentSessionId());
    engine.addImageProvider("attachments", provider);
    QObject::connect(store, &zinc::ui::DataStore::attachmentContextChanged, &engine, [=] {
        provider->setAttachmentsPath(store->isReady() ? store->attachmentsPath() : QString(), store->attachmentSessionId());
    });
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport zinc\nMain {}", QUrl());
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> window(component.create());
    REQUIRE(window);
    REQUIRE(window->setProperty("width", GENERATE(480, 1100)));
    REQUIRE(window->setProperty("editorMode", 0));
    auto* controller = window->findChild<zinc::ui::SyncController*>();
    REQUIRE(controller);
    auto* manager = controller->findChild<zinc::network::SyncManager*>();
    REQUIRE(manager);
    const auto peerId = zinc::Uuid::generate();
    const bool separateProcess = GENERATE(false, true);
    CAPTURE(separateProcess);
    zinc::network::SyncManager peer;
    const auto waitFor = [&](const std::function<bool()>& done) {
        for (int elapsed = 0; elapsed < 5000 && !done(); elapsed += 10) QTest::qWait(10);
        REQUIRE(done());
    };
    QTemporaryDir peerControl;
    QProcess child;
    const auto stopChild = qScopeGuard([&] {
        if (child.state() != QProcess::NotRunning) {
            child.kill();
            child.waitForFinished(5000);
        }
    });
    QByteArray childOutput;
    const auto received = [&](const QByteArray& marker) {
        childOutput += child.readAllStandardOutput();
        return childOutput.contains(marker);
    };
    int commandSequence = 0;
    const auto command = [&](QJsonObject message) {
        message.insert("sequence", ++commandSequence);
        QSaveFile file(peerControl.filePath("command.json"));
        REQUIRE(file.open(QIODevice::WriteOnly));
        const auto bytes = QJsonDocument(message).toJson();
        REQUIRE(file.write(bytes) == bytes.size());
        REQUIRE(file.commit());
        const auto acknowledgement = "image-peer ack " + QByteArray::number(commandSequence) + '\n';
        QElapsedTimer deadline;
        deadline.start();
        // Leave Main's event queue untouched so a sent packet can remain pending during replacement.
        while (!received(acknowledgement) && deadline.elapsed() < 5000) child.waitForReadyRead(10);
        INFO(childOutput.toStdString());
        REQUIRE(received(acknowledgement));
    };
    quint16 port = 0;
    if (separateProcess) {
        auto childEnvironment = QProcessEnvironment::systemEnvironment();
        childEnvironment.insert("ZINC_IMAGE_PEER_COMMAND", peerControl.filePath("command.json"));
        childEnvironment.insert("ZINC_IMAGE_PEER_ID", QString::fromStdString(peerId.to_string()));
        childEnvironment.insert("ZINC_IMAGE_PEER_SCHEMA", QString::number(store->schemaVersion()));
        childEnvironment.insert("QT_QPA_PLATFORM", "offscreen");
        child.setProcessEnvironment(childEnvironment);
        child.start(QCoreApplication::applicationFilePath(), {"[.workspace-image-peer]"});
        REQUIRE(child.waitForStarted(5000));
        waitFor([&] { return received("image-peer port ") && childOutput.endsWith('\n'); });
        for (const auto& line : childOutput.split('\n')) {
            if (line.startsWith("image-peer port ")) port = line.mid(16).toUShort();
        }
        REQUIRE(port != 0);
    } else {
        peer.initialize(zinc::crypto::generate_keypair(), "Images", "Peer", peerId);
        peer.setCompatibilityInfo("workspace-test", store->schemaVersion());
        REQUIRE(peer.start(0));
        port = peer.listeningPort();
    }
    const auto connectCurrent = [&] {
        store->savePairedDevice(QString::fromStdString(peerId.to_string()), "Peer", "Images");
        REQUIRE(controller->configure("Images", "Main"));
        const auto key = "sync/workspace_devices/" + store->workspaceStorageId() + "/device_id";
        const auto device = zinc::Uuid::parse(QSettings().value(key).toString().toStdString());
        REQUIRE(device);
        if (separateProcess) command(QJsonObject{{"trust", QString::fromStdString(device->to_string())}});
        else peer.setTrustedPeerIds({*device});
        REQUIRE(controller->startSync());
        QSignalSpy hello(&peer, &zinc::network::SyncManager::peerHelloReceived);
        childOutput.clear();
        manager->connectToEndpoint(peerId, "127.0.0.1", port);
        waitFor([&] { return controller->peerCount() == 1; });
        waitFor([&] {
            return separateProcess ? received("image-peer hello " + QByteArray::fromStdString(device->to_string()) + '\n')
                                   : !hello.isEmpty();
        });
    };
    const auto send = [&](const QJsonArray& pages, const QString& id = {}, const QByteArray& bytes = {}) {
        QJsonArray attachments;
        if (!id.isEmpty()) attachments.append(QJsonObject{{"attachmentId", id}, {"mimeType", "image/png"},
            {"dataBase64", QString::fromLatin1(bytes.toBase64())}, {"updatedAt", "2026-01-01 00:00:00"}});
        const QJsonObject snapshot{{"pages", pages}, {"attachments", attachments}};
        if (separateProcess) command(QJsonObject{{"snapshot", snapshot}});
        else {
            const auto payload = QJsonDocument(snapshot).toJson();
            peer.sendPageSnapshot(std::vector<uint8_t>(payload.begin(), payload.end()));
        }
    };
    const auto page = [](const QString& id, const QString& attachment) {
        return QJsonObject{{"pageId", id}, {"title", id}, {"contentMarkdown", "![Synced image](image://attachments/" + attachment + ")"},
            {"updatedAt", "2026-01-01 00:00:00"}};
    };
    const auto openImage = [&](const QString& pageId, const QString& attachment) {
        QVariant result;
        REQUIRE(QMetaObject::invokeMethod(window.get(), "navigateToPage", Q_RETURN_ARG(QVariant, result),
            Q_ARG(QVariant, pageId), Q_ARG(QVariant, QVariantMap{})));
        REQUIRE(result.toBool());
        QQuickItem* image = nullptr;
        waitFor([&] {
            QList<QQuickItem*> items{qobject_cast<QQuickWindow*>(window.get())->contentItem()};
            while (!items.isEmpty()) {
                auto* child = items.takeLast();
                items.append(child->childItems());
                if (child->isVisible() && child->inherits("QQuickImage") &&
                    child->property("source").toUrl().toString().startsWith("image://attachments/" + attachment)) {
                    image = child;
                    return true;
                }
            }
            return false;
        });
        return image;
    };
    const auto png = [](const QColor& color) {
        QImage image(32, 24, QImage::Format_ARGB32);
        image.fill(color);
        QByteArray bytes;
        QBuffer buffer(&bytes);
        REQUIRE(buffer.open(QIODevice::WriteOnly));
        REQUIRE(image.save(&buffer, "PNG"));
        return bytes;
    };
    const auto red = png(Qt::red);
    const auto blue = png(Qt::blue);
    const auto checkRendered = [&](QQuickItem* image, const QColor& color) {
        auto grab = image->grabToImage();
        REQUIRE(grab);
        waitFor([&] { return !grab->image().isNull(); });
        const auto rendered = grab->image();
        REQUIRE(rendered.pixelColor(rendered.width() / 2, rendered.height() / 2) == color);
    };
    connectCurrent();
    send(QJsonArray{page("image-a", "shared-image")});
    waitFor([&] { return !store->getPage("image-a").isEmpty(); });
    auto* imageA = openImage("image-a", "shared-image");
    waitFor([&] { return imageA->property("status").toInt() != 2; });
    REQUIRE(imageA->property("status").toInt() == 3); // Image.Error before bytes arrive.
    send({}, "shared-image", red);
    waitFor([&] { return QFile::exists(a.filePath(".zinc/attachments/shared-image")); });
    waitFor([&] { return imageA->property("status").toInt() == 1; }); // Image.Ready without reopening the page.
    checkRendered(imageA, Qt::red);
    REQUIRE(store->getPageContentMarkdown("image-a").contains("image://attachments/shared-image"));

    // Hold image decoding while real sync continues, then replace the workspace.
    auto* pool = QThreadPool::globalInstance();
    pool->waitForDone();
    const auto oldLimit = pool->maxThreadCount();
    pool->setMaxThreadCount(1);
    QSemaphore started, release;
    pool->start([&] { started.release(); release.acquire(); });
    started.acquire();
    const auto releaseWorker = qScopeGuard([&] {
        release.release();
        pool->waitForDone();
        pool->setMaxThreadCount(oldLimit);
    });
    send(QJsonArray{page("pending-a", "pending-image")}, "pending-image", red);
    waitFor([&] { return !store->getPage("pending-a").isEmpty(); });
    QPointer<QQuickItem> pending = openImage("pending-a", "pending-image");
    waitFor([&] { return pending->property("status").toInt() == 2; }); // Image.Loading.
    send(QJsonArray{page("stale-a", "stale-image")}, "stale-image", red);
    QVariant result;
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, QUrl::fromLocalFile(b.path()))));
    REQUIRE(result.toBool());
    release.release();
    connectCurrent();
    send(QJsonArray{page("image-b", "shared-image")}, "shared-image", blue);
    waitFor([&] { return !store->getPage("image-b").isEmpty(); });
    auto* imageB = openImage("image-b", "shared-image");
    waitFor([&] { return imageB->property("status").toInt() == 1; });
    checkRendered(imageB, Qt::blue);
    REQUIRE(QImage(b.filePath(".zinc/attachments/shared-image")).pixelColor(0, 0) == QColor(Qt::blue));
    REQUIRE_FALSE(QFile::exists(b.filePath(".zinc/attachments/pending-image")));
    REQUIRE_FALSE(QFile::exists(b.filePath(".zinc/attachments/stale-image")));
    REQUIRE(store->getPage("pending-a").isEmpty());
    REQUIRE(store->getPage("stale-a").isEmpty());
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, QUrl::fromLocalFile(a.path()))));
    REQUIRE(result.toBool());
    imageA = openImage("image-a", "shared-image");
    waitFor([&] { return imageA->property("status").toInt() == 1; });
    checkRendered(imageA, Qt::red);
    REQUIRE(QImage(a.filePath(".zinc/attachments/shared-image")).pixelColor(0, 0) == QColor(Qt::red));
    REQUIRE(store->getPage("image-b").isEmpty());
    controller->shutdownWorkspaceSession();
    if (separateProcess) {
        command(QJsonObject{{"finish", true}});
        REQUIRE((child.state() == QProcess::NotRunning || child.waitForFinished(5000)));
        INFO(child.readAllStandardError().toStdString());
        REQUIRE(child.exitStatus() == QProcess::NormalExit);
        REQUIRE(child.exitCode() == 0);
    }
}

TEST_CASE("Unpairing rolls back both trust changes when either database write fails", "[workspace][workspace-trust][sync]") {
    zinc::ui::registerQmlTypes();
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir directory;
    QQmlEngine engine;
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(directory.path())));
    const auto peer = QString::fromStdString(zinc::Uuid::generate().to_string());
    store->savePairedDevice(peer, "Peer", "Shared");
    const bool blockWrite = GENERATE(false, true);
    execute(blockWrite
        ? "CREATE TRIGGER reject_unpair BEFORE INSERT ON unpaired_devices BEGIN SELECT RAISE(FAIL, 'blocked write'); END"
        : "CREATE TRIGGER reject_unpair BEFORE DELETE ON paired_devices BEGIN SELECT RAISE(FAIL, 'pairing write'); END");
    QSignalSpy paired(store, &zinc::ui::DataStore::pairedDevicesChanged);
    QSignalSpy blocked(store, &zinc::ui::DataStore::unpairedDevicesChanged);
    zinc::ui::SyncController controller;
    controller.setDataStore(store);
    controller.unpairDevice(peer);
    REQUIRE(store->getPairedDevices().size() == 1);
    REQUIRE_FALSE(store->isDeviceUnpaired(peer));
    REQUIRE(paired.isEmpty());
    REQUIRE(blocked.isEmpty());
    execute("DROP TRIGGER reject_unpair");
    controller.unpairDevice(peer);
    REQUIRE(store->getPairedDevices().isEmpty());
    REQUIRE(store->isDeviceUnpaired(peer));
    REQUIRE(paired.count() == 1);
    REQUIRE(blocked.count() == 1);
}

TEST_CASE("Live unpairing commits to its workspace before notifications can replace it", "[workspace][workspace-shell][workspace-trust][sync]") {
    zinc::ui::registerQmlTypes();
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    const auto previousDiscovery = qgetenv("ZINC_SYNC_DISABLE_DISCOVERY");
    const bool discoveryWasSet = qEnvironmentVariableIsSet("ZINC_SYNC_DISABLE_DISCOVERY");
    const auto restoreDiscovery = qScopeGuard([&] {
        if (discoveryWasSet) qputenv("ZINC_SYNC_DISABLE_DISCOVERY", previousDiscovery);
        else qunsetenv("ZINC_SYNC_DISABLE_DISCOVERY");
    });
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");
    QTemporaryDir a, b;
    QQmlEngine engine;
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    const auto peerId = zinc::Uuid::generate();
    const auto peerText = QString::fromStdString(peerId.to_string());
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(b.path())));
    store->savePairedDevice(peerText, "B peer", "Shared");
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(a.path())));
    store->savePairedDevice(peerText, "A peer", "Shared");
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport zinc\nMain {}", QUrl());
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> window(component.create());
    REQUIRE(window);
    REQUIRE(window->setProperty("width", GENERATE(480, 1100)));
    auto* controller = window->findChild<zinc::ui::SyncController*>();
    REQUIRE(controller);
    auto* manager = controller->findChild<zinc::network::SyncManager*>();
    REQUIRE(manager);
    zinc::network::SyncManager peer;
    peer.initialize(zinc::crypto::generate_keypair(), "Shared", "Peer", peerId);
    peer.setCompatibilityInfo("workspace-test", store->schemaVersion());
    REQUIRE(peer.start(0));
    const auto connectCurrent = [&](bool configure = true) {
        if (configure) {
            REQUIRE(controller->configure("Shared", "Main"));
            REQUIRE(controller->startSync());
        }
        const auto deviceKey = "sync/workspace_devices/" + store->workspaceStorageId() + "/device_id";
        const auto device = zinc::Uuid::parse(QSettings().value(deviceKey).toString().toStdString());
        REQUIRE(device);
        peer.setTrustedPeerIds({*device});
        manager->connectToEndpoint(peerId, "127.0.0.1", peer.listeningPort());
        for (int elapsed = 0; elapsed < 5000 && controller->peerCount() != 1; elapsed += 10) QTest::qWait(10);
        REQUIRE(controller->peerCount() == 1);
    };
    connectCurrent();
    bool switched = false;
    const auto replace = [&] {
        if (switched) return;
        switched = true;
        QVariant result;
        REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
            Q_ARG(QVariant, QUrl::fromLocalFile(b.path()))));
        REQUIRE(result.toBool());
    };
    const bool disconnectNotification = GENERATE(false, true);
    const auto hook = disconnectNotification
        ? QObject::connect(manager, &zinc::network::SyncManager::peerDisconnected, window.get(), replace)
        : QObject::connect(store, &zinc::ui::DataStore::unpairedDevicesChanged, window.get(), replace);
    controller->unpairDevice(peerText);
    QObject::disconnect(hook);
    REQUIRE(switched);
    REQUIRE(store->databasePath() == b.filePath(".zinc/zinc.db"));
    REQUIRE_FALSE(store->isDeviceUnpaired(peerText));
    const auto devices = store->getPairedDevices();
    REQUIRE(devices.size() == 1);
    REQUIRE(devices.first().toMap().value("deviceName").toString() == "B peer");
    connectCurrent();
    const QByteArray payload = R"({"pages":[{"pageId":"trust-b","title":"B trust retained","updatedAt":"2026-01-01 00:00:00"}]})";
    peer.sendPageSnapshot(std::vector<uint8_t>(payload.begin(), payload.end()));
    for (int elapsed = 0; elapsed < 2000 && store->getPage("trust-b").isEmpty(); elapsed += 10) QTest::qWait(10);
    REQUIRE(store->getPage("trust-b").value("title").toString() == "B trust retained");
    QVariant result;
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, QUrl::fromLocalFile(a.path()))));
    REQUIRE(result.toBool());
    REQUIRE(store->getPairedDevices().isEmpty());
    REQUIRE(store->isDeviceUnpaired(peerText));
    REQUIRE(controller->configure("Shared", "Main"));
    REQUIRE(controller->startSync());
    const auto deviceKey = "sync/workspace_devices/" + store->workspaceStorageId() + "/device_id";
    const auto device = zinc::Uuid::parse(QSettings().value(deviceKey).toString().toStdString());
    REQUIRE(device);
    peer.setTrustedPeerIds({*device});
    QSignalSpy disconnected(manager, &zinc::network::SyncManager::peerDisconnected);
    QSignalSpy approvals(controller, &zinc::ui::SyncController::peerApprovalRequired);
    manager->connectToEndpoint(peerId, "127.0.0.1", peer.listeningPort());
    for (int elapsed = 0; elapsed < 5000 && disconnected.isEmpty(); elapsed += 10) QTest::qWait(10);
    REQUIRE_FALSE(disconnected.isEmpty());
    REQUIRE(approvals.isEmpty());
    REQUIRE(controller->peerCount() == 0);
    store->removeUnpairedDevice(peerText);
    store->savePairedDevice(peerText, "Re-granted peer", "Shared");
    connectCurrent(false);
    const QByteArray fresh = R"({"pages":[{"pageId":"trust-a","title":"A trust restored","updatedAt":"2026-01-01 00:00:00"}]})";
    peer.sendPageSnapshot(std::vector<uint8_t>(fresh.begin(), fresh.end()));
    for (int elapsed = 0; elapsed < 2000 && store->getPage("trust-a").isEmpty(); elapsed += 10) QTest::qWait(10);
    REQUIRE(store->getPage("trust-a").value("title").toString() == "A trust restored");
    REQUIRE(store->getPage("trust-b").isEmpty());
    controller->shutdownWorkspaceSession();
}

TEST_CASE("Remote unpairing retains workspace ownership during queued and delivered notifications", "[workspace][workspace-shell][workspace-trust][workspace-remote-unpair][sync]") {
    zinc::ui::registerQmlTypes();
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    const auto previousDiscovery = qgetenv("ZINC_SYNC_DISABLE_DISCOVERY");
    const bool discoveryWasSet = qEnvironmentVariableIsSet("ZINC_SYNC_DISABLE_DISCOVERY");
    const auto restoreDiscovery = qScopeGuard([&] {
        if (discoveryWasSet) qputenv("ZINC_SYNC_DISABLE_DISCOVERY", previousDiscovery);
        else qunsetenv("ZINC_SYNC_DISABLE_DISCOVERY");
    });
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");
    QTemporaryDir a, b;
    QQmlEngine engine;
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    const auto peerId = zinc::Uuid::generate();
    const auto peerText = QString::fromStdString(peerId.to_string());
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(b.path())));
    store->savePairedDevice(peerText, "B peer", "Shared");
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(a.path())));
    store->savePairedDevice(peerText, "A peer", "Shared");
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport zinc\nMain {}", QUrl());
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> window(component.create());
    REQUIRE(window);
    REQUIRE(window->setProperty("width", GENERATE(480, 1100)));
    auto* controller = window->findChild<zinc::ui::SyncController*>();
    REQUIRE(controller);
    auto* manager = controller->findChild<zinc::network::SyncManager*>();
    REQUIRE(manager);
    zinc::network::SyncManager peer;
    peer.initialize(zinc::crypto::generate_keypair(), "Shared", "Peer", peerId);
    peer.setCompatibilityInfo("workspace-test", store->schemaVersion());
    REQUIRE(peer.start(0));
    zinc::Uuid currentDevice;
    const auto connectCurrent = [&] {
        REQUIRE(controller->configure("Shared", "Main"));
        REQUIRE(controller->startSync());
        const auto deviceKey = "sync/workspace_devices/" + store->workspaceStorageId() + "/device_id";
        const auto device = zinc::Uuid::parse(QSettings().value(deviceKey).toString().toStdString());
        REQUIRE(device);
        currentDevice = *device;
        peer.setTrustedPeerIds({*device});
        manager->connectToEndpoint(peerId, "127.0.0.1", peer.listeningPort());
        for (int elapsed = 0; elapsed < 5000 && controller->peerCount() != 1; elapsed += 10) QTest::qWait(10);
        REQUIRE(controller->peerCount() == 1);
    };
    connectCurrent();
    bool switched = false;
    const auto replace = [&] {
        if (switched) return;
        switched = true;
        QVariant result;
        REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
            Q_ARG(QVariant, QUrl::fromLocalFile(b.path()))));
        REQUIRE(result.toBool());
    };
    const bool pendingNotification = GENERATE(false, true);
    const auto hook = pendingNotification
        ? QObject::connect(manager, &zinc::network::SyncManager::peerDisconnected, window.get(), replace)
        : QObject::connect(store, &zinc::ui::DataStore::pairedDevicesChanged, window.get(), replace);
    peer.sendUnpair(currentDevice);
    const QByteArray stale = R"({"pages":[{"pageId":"retired-unpair","title":"Retired session","updatedAt":"2026-01-01 00:00:00"}]})";
    peer.sendPageSnapshot(std::vector<uint8_t>(stale.begin(), stale.end()));
    for (int elapsed = 0; elapsed < 5000 && !switched; elapsed += 10) QTest::qWait(10);
    QObject::disconnect(hook);
    REQUIRE(switched);
    REQUIRE(store->databasePath() == b.filePath(".zinc/zinc.db"));
    REQUIRE_FALSE(store->isDeviceUnpaired(peerText));
    REQUIRE(store->getPage("retired-unpair").isEmpty());
    const auto devices = store->getPairedDevices();
    REQUIRE(devices.size() == 1);
    REQUIRE(devices.first().toMap().value("deviceName").toString() == "B peer");
    connectCurrent();
    const QByteArray payload = R"({"pages":[{"pageId":"trust-b","title":"B trust retained","updatedAt":"2026-01-01 00:00:00"}]})";
    peer.sendPageSnapshot(std::vector<uint8_t>(payload.begin(), payload.end()));
    for (int elapsed = 0; elapsed < 2000 && store->getPage("trust-b").isEmpty(); elapsed += 10) QTest::qWait(10);
    REQUIRE(store->getPage("trust-b").value("title").toString() == "B trust retained");
    QVariant result;
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, QUrl::fromLocalFile(a.path()))));
    REQUIRE(result.toBool());
    // A notification retired before delivery must not remove B's pairing.
    REQUIRE(store->getPairedDevices().size() == (pendingNotification ? 1 : 0));
    REQUIRE_FALSE(store->isDeviceUnpaired(peerText));
    store->savePairedDevice(peerText, "Re-granted peer", "Shared");
    connectCurrent();
    const QByteArray fresh = R"({"pages":[{"pageId":"trust-a","title":"A trust restored","updatedAt":"2026-01-01 00:00:00"}]})";
    peer.sendPageSnapshot(std::vector<uint8_t>(fresh.begin(), fresh.end()));
    for (int elapsed = 0; elapsed < 2000 && store->getPage("trust-a").isEmpty(); elapsed += 10) QTest::qWait(10);
    REQUIRE(store->getPage("trust-a").value("title").toString() == "A trust restored");
    REQUIRE(store->getPage("trust-b").isEmpty());
    const auto pairedBeforeClose = store->getPairedDevices();
    REQUIRE(QMetaObject::invokeMethod(window.get(), "closeWorkspace", Q_RETURN_ARG(QVariant, result)));
    REQUIRE(result.toBool());
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, QUrl::fromLocalFile(a.path()))));
    REQUIRE(result.toBool());
    REQUIRE(store->getPairedDevices().size() == 1);
    REQUIRE(store->getPairedDevices() == pairedBeforeClose);
    REQUIRE_FALSE(store->isDeviceUnpaired(peerText));
    controller->shutdownWorkspaceSession();
}

TEST_CASE("Approving a new device cannot update a replacement workspace", "[workspace][workspace-shell][workspace-trust][workspace-device-approval][sync]") {
    zinc::ui::registerQmlTypes();
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    const auto previousDiscovery = qgetenv("ZINC_SYNC_DISABLE_DISCOVERY");
    const bool discoveryWasSet = qEnvironmentVariableIsSet("ZINC_SYNC_DISABLE_DISCOVERY");
    const auto restoreDiscovery = qScopeGuard([&] {
        if (discoveryWasSet) qputenv("ZINC_SYNC_DISABLE_DISCOVERY", previousDiscovery);
        else qunsetenv("ZINC_SYNC_DISABLE_DISCOVERY");
    });
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");
    QTemporaryDir a, b;
    QQmlEngine engine;
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    const auto peerId = zinc::Uuid::generate();
    const auto peerText = QString::fromStdString(peerId.to_string());
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(b.path())));
    store->savePairedDevice(peerText, "B peer", "Shared");
    store->updatePairedDeviceEndpoint(peerText, "127.0.0.2", 42002);
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(a.path())));

    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport zinc\nMain {}", QUrl());
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> window(component.create());
    REQUIRE(window);
    REQUIRE(window->setProperty("width", GENERATE(480, 1100)));
    auto* controller = window->findChild<zinc::ui::SyncController*>();
    REQUIRE(controller);
    auto* manager = controller->findChild<zinc::network::SyncManager*>();
    REQUIRE(manager);
    zinc::network::SyncManager peer;
    peer.initialize(zinc::crypto::generate_keypair(), "Shared", "Peer", peerId);
    peer.setCompatibilityInfo("workspace-test", store->schemaVersion());
    REQUIRE(peer.start(0));
    const auto connectCurrent = [&](bool needsApproval = false) {
        REQUIRE(controller->configure("Shared", "Main"));
        REQUIRE(controller->startSync());
        const auto deviceKey = "sync/workspace_devices/" + store->workspaceStorageId() + "/device_id";
        const auto device = zinc::Uuid::parse(QSettings().value(deviceKey).toString().toStdString());
        REQUIRE(device);
        peer.setTrustedPeerIds({*device});
        manager->connectToEndpoint(peerId, "127.0.0.1", peer.listeningPort());
        if (!needsApproval) {
            for (int elapsed = 0; elapsed < 5000 && controller->peerCount() != 1; elapsed += 10) QTest::qWait(10);
            REQUIRE(controller->peerCount() == 1);
        }
    };
    const auto allowButton = [&] {
        QObject* button = nullptr;
        for (int elapsed = 0; elapsed < 5000 && !button; elapsed += 10) {
            QTest::qWait(10);
            for (auto* child : window->findChildren<QObject*>()) {
                if (child->property("text").toString() == "Allow" && child->property("visible").toBool()) {
                    button = child;
                    break;
                }
            }
        }
        REQUIRE(button);
        return button;
    };
    connectCurrent(true);
    bool switched = false;
    const auto replace = [&] {
        if (switched) return;
        switched = true;
        QVariant result;
        REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
            Q_ARG(QVariant, QUrl::fromLocalFile(b.path()))));
        REQUIRE(result.toBool());
    };
    const bool pendingRequest = GENERATE(false, true);
    auto* button = allowButton();
    if (pendingRequest) {
        replace();
        REQUIRE_FALSE(button->property("visible").toBool());
    } else {
        const auto hook = QObject::connect(store, &zinc::ui::DataStore::pairedDevicesChanged, window.get(), replace);
        REQUIRE(QMetaObject::invokeMethod(button, "clicked"));
        QObject::disconnect(hook);
    }
    REQUIRE(switched);
    REQUIRE(store->databasePath() == b.filePath(".zinc/zinc.db"));
    REQUIRE_FALSE(store->isDeviceUnpaired(peerText));
    const auto devices = store->getPairedDevices();
    REQUIRE(devices.size() == 1);
    REQUIRE(devices.first().toMap().value("deviceName").toString() == "B peer");
    REQUIRE(devices.first().toMap().value("lastSeenHost").toString() == "127.0.0.2");
    REQUIRE(devices.first().toMap().value("lastSeenPort").toInt() == 42002);
    connectCurrent();
    const QByteArray payload = R"({"pages":[{"pageId":"trust-b","title":"B trust retained","updatedAt":"2026-01-01 00:00:00"}]})";
    peer.sendPageSnapshot(std::vector<uint8_t>(payload.begin(), payload.end()));
    for (int elapsed = 0; elapsed < 2000 && store->getPage("trust-b").isEmpty(); elapsed += 10) QTest::qWait(10);
    REQUIRE(store->getPage("trust-b").value("title").toString() == "B trust retained");
    QVariant result;
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, QUrl::fromLocalFile(a.path()))));
    REQUIRE(result.toBool());
    REQUIRE(store->getPairedDevices().size() == (pendingRequest ? 0 : 1));
    REQUIRE_FALSE(store->isDeviceUnpaired(peerText));
    // Revoke the persisted approval to exercise a fresh real request in A.
    store->removePairedDevice(peerText);
    connectCurrent(true);
    REQUIRE(QMetaObject::invokeMethod(allowButton(), "clicked"));
    for (int elapsed = 0; elapsed < 5000 && controller->peerCount() != 1; elapsed += 10) QTest::qWait(10);
    REQUIRE(controller->peerCount() == 1);
    const QByteArray fresh = R"({"pages":[{"pageId":"trust-a","title":"A trust restored","updatedAt":"2026-01-01 00:00:00"}]})";
    peer.sendPageSnapshot(std::vector<uint8_t>(fresh.begin(), fresh.end()));
    for (int elapsed = 0; elapsed < 2000 && store->getPage("trust-a").isEmpty(); elapsed += 10) QTest::qWait(10);
    REQUIRE(store->getPage("trust-a").value("title").toString() == "A trust restored");
    REQUIRE(store->getPage("trust-b").isEmpty());
    const auto pairedBeforeClose = store->getPairedDevices();
    REQUIRE(QMetaObject::invokeMethod(window.get(), "closeWorkspace", Q_RETURN_ARG(QVariant, result)));
    REQUIRE(result.toBool());
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, QUrl::fromLocalFile(a.path()))));
    REQUIRE(result.toBool());
    REQUIRE(store->getPairedDevices().size() == 1);
    REQUIRE(store->getPairedDevices() == pairedBeforeClose);
    REQUIRE_FALSE(store->isDeviceUnpaired(peerText));
    controller->shutdownWorkspaceSession();
}

TEST_CASE("Trust revocation and user renaming cannot disconnect replacement workspace connections", "[workspace][workspace-shell][workspace-trust][workspace-multi-peer][sync]") {
    zinc::ui::registerQmlTypes();
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    const auto previousDiscovery = qgetenv("ZINC_SYNC_DISABLE_DISCOVERY");
    const bool discoveryWasSet = qEnvironmentVariableIsSet("ZINC_SYNC_DISABLE_DISCOVERY");
    const auto restoreDiscovery = qScopeGuard([&] {
        if (discoveryWasSet) qputenv("ZINC_SYNC_DISABLE_DISCOVERY", previousDiscovery);
        else qunsetenv("ZINC_SYNC_DISABLE_DISCOVERY");
    });
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");
    QTemporaryDir a, b;
    QQmlEngine engine;
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    const QList<zinc::Uuid> ids{zinc::Uuid::generate(), zinc::Uuid::generate()};
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(b.path())));
    for (const auto& id : ids) store->savePairedDevice(QString::fromStdString(id.to_string()), "B peer", "Shared");
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(a.path())));
    for (const auto& id : ids) store->savePairedDevice(QString::fromStdString(id.to_string()), "A peer", "Shared");
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport zinc\nMain {}", QUrl());
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> window(component.create());
    REQUIRE(window);
    REQUIRE(window->setProperty("width", GENERATE(480, 1100)));
    auto* controller = window->findChild<zinc::ui::SyncController*>();
    REQUIRE(controller);
    auto* manager = controller->findChild<zinc::network::SyncManager*>();
    REQUIRE(manager);
    zinc::network::SyncManager first, second;
    const QList<zinc::network::SyncManager*> peers{&first, &second};
    for (int i = 0; i < peers.size(); ++i) {
        peers[i]->initialize(zinc::crypto::generate_keypair(), "Shared", "Peer", ids[i]);
        peers[i]->setCompatibilityInfo("workspace-test", store->schemaVersion());
        REQUIRE(peers[i]->start(0));
    }
    const auto connectCurrent = [&] {
        REQUIRE(controller->configure("Shared", "Main"));
        const auto key = "sync/workspace_devices/" + store->workspaceStorageId() + "/device_id";
        const auto device = zinc::Uuid::parse(QSettings().value(key).toString().toStdString());
        REQUIRE(device);
        REQUIRE(controller->startSync());
        for (int i = 0; i < peers.size(); ++i) {
            peers[i]->setTrustedPeerIds({*device});
            QSignalSpy hello(peers[i], &zinc::network::SyncManager::peerHelloReceived);
            manager->connectToEndpoint(ids[i], "127.0.0.1", peers[i]->listeningPort());
            for (int elapsed = 0; elapsed < 5000 && hello.isEmpty(); elapsed += 10) QTest::qWait(10);
            REQUIRE_FALSE(hello.isEmpty());
        }
        for (int elapsed = 0; elapsed < 5000 && controller->peerCount() != 2; elapsed += 10) QTest::qWait(10);
        REQUIRE(controller->peerCount() == 2);
    };
    connectCurrent();
    const bool renameUser = GENERATE(false, true);
    bool switched = false;
    const auto replace = [&] {
        if (switched) return;
        switched = true;
        QVariant result;
        REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
            Q_ARG(QVariant, QUrl::fromLocalFile(b.path()))));
        REQUIRE(result.toBool());
        connectCurrent();
    };
    const auto hook = renameUser
        ? QObject::connect(controller, &zinc::ui::SyncController::syncingChanged, window.get(), [&] {
            if (!controller->isSyncing()) replace();
        })
        : QObject::connect(manager, &zinc::network::SyncManager::peerDisconnected, window.get(), replace);
    if (renameUser) store->setCurrentUserName("Renamed during sync");
    else store->clearPairedDevices();
    QObject::disconnect(hook);
    REQUIRE(switched);
    REQUIRE(store->databasePath() == b.filePath(".zinc/zinc.db"));
    REQUIRE(store->getPairedDevices().size() == 2);
    QTest::qWait(100);
    REQUIRE(controller->peerCount() == 2);
    for (int i = 0; i < peers.size(); ++i) {
        REQUIRE(controller->isPeerConnected(QString::fromStdString(ids[i].to_string())));
        const auto pageId = QString("multi-peer-%1").arg(i);
        const auto payload = QJsonDocument(QJsonObject{{"pages", QJsonArray{QJsonObject{
            {"pageId", pageId}, {"title", "Fresh B content"}, {"updatedAt", "2026-01-01 00:00:00"}}}}}).toJson();
        peers[i]->sendPageSnapshot(std::vector<uint8_t>(payload.begin(), payload.end()));
        for (int elapsed = 0; elapsed < 5000 && store->getPage(pageId).isEmpty(); elapsed += 10) QTest::qWait(10);
        REQUIRE(store->getPage(pageId).value("title").toString() == "Fresh B content");
    }
    QVariant result;
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, QUrl::fromLocalFile(a.path()))));
    REQUIRE(result.toBool());
    REQUIRE(store->getPairedDevices().size() == (renameUser ? 2 : 0));
    REQUIRE(store->getPage("multi-peer-0").isEmpty());
    REQUIRE(store->getPage("multi-peer-1").isEmpty());
    controller->shutdownWorkspaceSession();
}

TEST_CASE("Hostname pairing acceptance cannot persist trust in a replacement workspace", "[workspace][workspace-shell][workspace-trust][workspace-hostname-pairing][sync]") {
    zinc::ui::registerQmlTypes();
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    const auto previousDiscovery = qgetenv("ZINC_SYNC_DISABLE_DISCOVERY");
    const bool discoveryWasSet = qEnvironmentVariableIsSet("ZINC_SYNC_DISABLE_DISCOVERY");
    const auto restoreDiscovery = qScopeGuard([&] {
        if (discoveryWasSet) qputenv("ZINC_SYNC_DISABLE_DISCOVERY", previousDiscovery);
        else qunsetenv("ZINC_SYNC_DISABLE_DISCOVERY");
    });
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");
    QTemporaryDir a, b;
    QQmlEngine engine;
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    const auto peerId = zinc::Uuid::generate();
    const auto peerText = QString::fromStdString(peerId.to_string());
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(b.path())));
    store->savePairedDevice(peerText, "B peer", "Shared");
    store->updatePairedDeviceEndpoint(peerText, "127.0.0.2", 42002);
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(a.path())));

    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport zinc\nMain {}", QUrl());
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> window(component.create());
    REQUIRE(window);
    REQUIRE(window->setProperty("width", GENERATE(480, 1100)));
    auto* controller = window->findChild<zinc::ui::SyncController*>();
    REQUIRE(controller);
    auto* manager = controller->findChild<zinc::network::SyncManager*>();
    REQUIRE(manager);
    zinc::network::SyncManager peer;
    peer.initialize(zinc::crypto::generate_keypair(), "Shared", "Peer", peerId);
    peer.setCompatibilityInfo("workspace-test", store->schemaVersion());
    REQUIRE(peer.start(0));
    const auto connectCurrent = [&](bool needsApproval = false) {
        REQUIRE(controller->configure("Shared", "Main"));
        REQUIRE(controller->startSync());
        const auto deviceKey = "sync/workspace_devices/" + store->workspaceStorageId() + "/device_id";
        const auto device = zinc::Uuid::parse(QSettings().value(deviceKey).toString().toStdString());
        REQUIRE(device);
        peer.setTrustedPeerIds({*device});
        QSignalSpy hello(&peer, &zinc::network::SyncManager::peerHelloReceived);
        manager->connectToEndpoint(peerId, "127.0.0.1", peer.listeningPort());
        if (needsApproval) {
            for (int elapsed = 0; elapsed < 5000 && hello.isEmpty(); elapsed += 10) QTest::qWait(10);
            REQUIRE_FALSE(hello.isEmpty());
            peer.sendPairingRequest(*device);
        }
        if (!needsApproval) {
            for (int elapsed = 0; elapsed < 5000 && controller->peerCount() != 1; elapsed += 10) QTest::qWait(10);
            REQUIRE(controller->peerCount() == 1);
        }
    };
    const auto allowButton = [&] {
        QObject* button = nullptr;
        for (int elapsed = 0; elapsed < 5000 && !button; elapsed += 10) {
            QTest::qWait(10);
            for (auto* child : window->findChildren<QObject*>()) {
                if (child->property("text").toString() == "Accept" && child->property("visible").toBool()) {
                    button = child;
                    break;
                }
            }
        }
        REQUIRE(button);
        return button;
    };
    connectCurrent(true);
    bool switched = false;
    const auto replace = [&] {
        if (switched) return;
        switched = true;
        QVariant result;
        REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
            Q_ARG(QVariant, QUrl::fromLocalFile(b.path()))));
        REQUIRE(result.toBool());
    };
    // Accepting no longer restarts sync, so there is no deferred restart to interrupt.
    const int scenario = GENERATE(0, 1, 2);
    const bool pendingRequest = scenario == 1;
    auto* button = allowButton();
    if (pendingRequest) {
        replace();
        REQUIRE_FALSE(button->property("visible").toBool());
    } else if (scenario == 2) {
        REQUIRE(QMetaObject::invokeMethod(button, "clicked"));
        // Accepting saves the pairing and keeps this device's legacy name.
        for (int elapsed = 0; elapsed < 5000 && !store->isDevicePaired(peerText); elapsed += 10) QTest::qWait(10);
        REQUIRE(store->isDevicePaired(peerText));
        REQUIRE(controller->legacyWorkspaceName() == "Shared");
        replace();
    } else {
        const auto hook = QObject::connect(store, &zinc::ui::DataStore::pairedDevicesChanged, window.get(), replace);
        REQUIRE(QMetaObject::invokeMethod(button, "clicked"));
        QObject::disconnect(hook);
    }
    REQUIRE(switched);
    QTest::qWait(100);
    REQUIRE(controller->legacyWorkspaceName().isEmpty());
    REQUIRE(store->databasePath() == b.filePath(".zinc/zinc.db"));
    REQUIRE_FALSE(store->isDeviceUnpaired(peerText));
    const auto devices = store->getPairedDevices();
    REQUIRE(devices.size() == 1);
    REQUIRE(devices.first().toMap().value("deviceName").toString() == "B peer");
    REQUIRE(devices.first().toMap().value("lastSeenHost").toString() == "127.0.0.2");
    REQUIRE(devices.first().toMap().value("lastSeenPort").toInt() == 42002);
    connectCurrent();
    const QByteArray payload = R"({"pages":[{"pageId":"trust-b","title":"B trust retained","updatedAt":"2026-01-01 00:00:00"}]})";
    peer.sendPageSnapshot(std::vector<uint8_t>(payload.begin(), payload.end()));
    for (int elapsed = 0; elapsed < 2000 && store->getPage("trust-b").isEmpty(); elapsed += 10) QTest::qWait(10);
    REQUIRE(store->getPage("trust-b").value("title").toString() == "B trust retained");
    QVariant result;
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, QUrl::fromLocalFile(a.path()))));
    REQUIRE(result.toBool());
    REQUIRE(store->getPairedDevices().size() == (pendingRequest ? 0 : 1));
    REQUIRE_FALSE(store->isDeviceUnpaired(peerText));
    store->savePairedDevice(peerText, "A peer", "Shared");
    connectCurrent();
    const QByteArray fresh = R"({"pages":[{"pageId":"trust-a","title":"A trust restored","updatedAt":"2026-01-01 00:00:00"}]})";
    peer.sendPageSnapshot(std::vector<uint8_t>(fresh.begin(), fresh.end()));
    for (int elapsed = 0; elapsed < 2000 && store->getPage("trust-a").isEmpty(); elapsed += 10) QTest::qWait(10);
    REQUIRE(store->getPage("trust-a").value("title").toString() == "A trust restored");
    REQUIRE(store->getPage("trust-b").isEmpty());
    const auto pairedBeforeClose = store->getPairedDevices();
    REQUIRE(QMetaObject::invokeMethod(window.get(), "closeWorkspace", Q_RETURN_ARG(QVariant, result)));
    REQUIRE(result.toBool());
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, QUrl::fromLocalFile(a.path()))));
    REQUIRE(result.toBool());
    REQUIRE(store->getPairedDevices().size() == 1);
    REQUIRE(store->getPairedDevices() == pairedBeforeClose);
    REQUIRE_FALSE(store->isDeviceUnpaired(peerText));
    controller->shutdownWorkspaceSession();
}

TEST_CASE("Local UDP discovery through Main retires pending announcements on workspace replacement", "[workspace][workspace-shell][workspace-discovery-flow][sync]") {
    zinc::ui::registerQmlTypes();
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    const auto previousDiscovery = qgetenv("ZINC_SYNC_DISABLE_DISCOVERY");
    const auto previousBackend = qgetenv("ZINC_DISCOVERY_BACKEND");
    const bool discoveryWasSet = qEnvironmentVariableIsSet("ZINC_SYNC_DISABLE_DISCOVERY");
    const bool backendWasSet = qEnvironmentVariableIsSet("ZINC_DISCOVERY_BACKEND");
    const auto restoreDiscovery = qScopeGuard([&] {
        if (discoveryWasSet) qputenv("ZINC_SYNC_DISABLE_DISCOVERY", previousDiscovery);
        else qunsetenv("ZINC_SYNC_DISABLE_DISCOVERY");
        if (backendWasSet) qputenv("ZINC_DISCOVERY_BACKEND", previousBackend);
        else qunsetenv("ZINC_DISCOVERY_BACKEND");
    });
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");
    qputenv("ZINC_DISCOVERY_BACKEND", "udp");
    QUdpSocket sender;
    // test_main.cpp gives this run its own discovery port; refuse to share it with another app.
    const auto discoveryPort = zinc::network::discovery_port();
    REQUIRE(sender.bind(QHostAddress::AnyIPv4, discoveryPort, QUdpSocket::DontShareAddress));
    sender.close();
    REQUIRE(sender.bind(QHostAddress::LocalHost, quint16(0)));
    QTemporaryDir a, b;
    QQmlEngine engine;
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    const auto peerId = zinc::Uuid::generate();
    const auto peerText = QString::fromStdString(peerId.to_string());
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(b.path())));
    store->savePairedDevice(peerText, "B peer", "Shared");
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(a.path())));
    store->savePairedDevice(peerText, "A peer", "Shared");
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport zinc\nMain {}", QUrl());
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> window(component.create());
    REQUIRE(window);
    REQUIRE(window->setProperty("width", GENERATE(480, 1100)));
    auto* controller = window->findChild<zinc::ui::SyncController*>();
    REQUIRE(controller);
    auto* manager = controller->findChild<zinc::network::SyncManager*>();
    REQUIRE(manager);
    zinc::network::SyncManager peer;
    peer.initialize(zinc::crypto::generate_keypair(), "Shared", "Peer", peerId);
    peer.setCompatibilityInfo("workspace-test", store->schemaVersion());
    REQUIRE(peer.start(0));
    const auto startCurrent = [&] {
        REQUIRE(controller->configure("Shared", "Main"));
        const auto key = "sync/workspace_devices/" + store->workspaceStorageId() + "/device_id";
        const auto device = zinc::Uuid::parse(QSettings().value(key).toString().toStdString());
        REQUIRE(device);
        peer.setTrustedPeerIds({*device});
        REQUIRE(controller->startSync());
        // Browse only: never advertise or broadcast the test workspace.
        REQUIRE(manager->discovery()->startBrowsing());
    };
    const auto announce = [&](const zinc::Uuid& id, const QString& name) {
        zinc::network::ServiceInfo info{};
        info.device_id = id;
        info.device_name = name;
        info.workspace_name = "Shared";
        info.port = peer.listeningPort();
        info.protocol_version = zinc::network::DiscoveryService::PROTOCOL_VERSION;
        const auto bytes = zinc::network::encode_discovery_datagram(info);
        REQUIRE(sender.writeDatagram(bytes, QHostAddress::LocalHost, discoveryPort) == bytes.size());
    };
    startCurrent();
    bool switched = false;
    const auto hook = QObject::connect(controller, &zinc::ui::SyncController::discoveredPeersChanged, window.get(), [&] {
        if (switched || controller->discoveredPeers().isEmpty()) return;
        switched = true;
        QVariant result;
        REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
            Q_ARG(QVariant, QUrl::fromLocalFile(b.path()))));
        REQUIRE(result.toBool());
        startCurrent();
    });
    announce(peerId, "Retired A peer");
    const auto staleId = zinc::Uuid::generate();
    announce(staleId, "Pending A announcement");
    for (int elapsed = 0; elapsed < 5000 && !switched; elapsed += 10) QTest::qWait(10);
    QObject::disconnect(hook);
    REQUIRE(switched);
    REQUIRE(store->databasePath() == b.filePath(".zinc/zinc.db"));
    REQUIRE(controller->discoveredPeers().isEmpty());
    REQUIRE(manager->discovery()->peerCount() == 0);
    REQUIRE(store->getPairedDevices().first().toMap().value("deviceName").toString() == "B peer");
    QSignalSpy helloB(&peer, &zinc::network::SyncManager::peerHelloReceived);
    announce(peerId, "Fresh B peer");
    for (int elapsed = 0; elapsed < 5000 && controller->peerCount() != 1; elapsed += 10) QTest::qWait(10);
    REQUIRE(controller->peerCount() == 1);
    REQUIRE_FALSE(manager->discovery()->peer(staleId).has_value());
    REQUIRE(manager->discovery()->peer(peerId)->device_name == "Fresh B peer");
    for (int elapsed = 0; elapsed < 5000 && helloB.isEmpty(); elapsed += 10) QTest::qWait(10);
    REQUIRE_FALSE(helloB.isEmpty());
    const QByteArray payload = R"({"pages":[{"pageId":"discovery-b","title":"Fresh discovered connection","updatedAt":"2026-01-01 00:00:00"}]})";
    peer.sendPageSnapshot(std::vector<uint8_t>(payload.begin(), payload.end()));
    for (int elapsed = 0; elapsed < 2000 && store->getPage("discovery-b").isEmpty(); elapsed += 10) QTest::qWait(10);
    REQUIRE_FALSE(store->getPage("discovery-b").isEmpty());
    QVariant result;
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, QUrl::fromLocalFile(a.path()))));
    REQUIRE(result.toBool());
    REQUIRE(store->getPage("discovery-b").isEmpty());
    REQUIRE(controller->discoveredPeers().isEmpty());
    startCurrent();
    QSignalSpy helloA(&peer, &zinc::network::SyncManager::peerHelloReceived);
    announce(peerId, "Fresh A peer");
    for (int elapsed = 0; elapsed < 5000 && controller->peerCount() != 1; elapsed += 10) QTest::qWait(10);
    REQUIRE(controller->peerCount() == 1);
    REQUIRE_FALSE(manager->discovery()->peer(staleId).has_value());
    for (int elapsed = 0; elapsed < 5000 && helloA.isEmpty(); elapsed += 10) QTest::qWait(10);
    REQUIRE_FALSE(helloA.isEmpty());
    const QByteArray fresh = R"({"pages":[{"pageId":"discovery-a","title":"Rediscovered A connection","updatedAt":"2026-01-01 00:00:00"}]})";
    peer.sendPageSnapshot(std::vector<uint8_t>(fresh.begin(), fresh.end()));
    for (int elapsed = 0; elapsed < 2000 && store->getPage("discovery-a").isEmpty(); elapsed += 10) QTest::qWait(10);
    REQUIRE_FALSE(store->getPage("discovery-a").isEmpty());
    REQUIRE(store->getPage("discovery-b").isEmpty());
    controller->shutdownWorkspaceSession();
}

TEST_CASE("Handshake and approval notifications retain workspace ownership across discovery callbacks", "[workspace][workspace-shell][workspace-handshake][sync]") {
    zinc::ui::registerQmlTypes();
    const auto previousOrganization = QCoreApplication::organizationName();
    const auto restoreOrganization = qScopeGuard([&] { QCoreApplication::setOrganizationName(previousOrganization); });
    LocalStateEnvironment stateEnvironment;
    QCoreApplication::setOrganizationName("zinc-handshake-" + QUuid::createUuid().toString(QUuid::WithoutBraces));
    QCoreApplication::setApplicationName("zinc_qml_tests");
    WorkspaceEnvironment environment;
    QTemporaryDir a, b, backup;
    zinc::network::LoopbackSyncTransport transport;
    QQmlEngine engine;
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    const auto peerId = zinc::Uuid::generate();
    const auto peerText = QString::fromStdString(peerId.to_string());
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(b.path())));
    store->savePairedDevice(peerText, "B peer", "Channel B");
    store->updatePairedDeviceEndpoint(peerText, "192.0.2.2", 42002);
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(a.path())));
    store->savePairedDevice(peerText, "A peer", "Channel A");
    store->updatePairedDeviceEndpoint(peerText, "192.0.2.1", 42001);
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport zinc\nMain {}", QUrl());
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> window(component.create());
    REQUIRE(window);
    REQUIRE(window->setProperty("width", GENERATE(480, 1100)));
    auto* controller = window->findChild<zinc::ui::SyncController*>();
    REQUIRE(controller);
    auto* manager = controller->findChild<zinc::network::SyncManager*>();
    REQUIRE(manager);
    manager->attachLoopbackTransport(&transport);
    REQUIRE(controller->configure("Channel A", "Main"));
    REQUIRE(controller->startSync());
    const int scenario = GENERATE(0, 1, 2);
    const bool approval = GENERATE(false, true);
    INFO("Scenario " << scenario << ", approval " << approval);
    if (scenario == 2) {
        REQUIRE(QFile::rename(stateEnvironment.statePath(), backup.filePath("state.ini")));
        REQUIRE(QDir().mkdir(stateEnvironment.statePath()));
    }
    QSignalSpy hello(controller, &zinc::ui::SyncController::peerHelloReceived);
    QSignalSpy approvals(controller, &zinc::ui::SyncController::peerApprovalRequired);
    bool attempted = false;
    bool changed = false;
    const auto hook = QObject::connect(controller, &zinc::ui::SyncController::discoveredPeersChanged, window.get(), [&] {
        if (attempted) return;
        attempted = true;
        QVariant result;
        if (scenario == 1) {
            REQUIRE(QMetaObject::invokeMethod(window.get(), "closeWorkspace", Q_RETURN_ARG(QVariant, result)));
        } else {
            REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
                Q_ARG(QVariant, QUrl::fromLocalFile(b.path()))));
        }
        changed = result.toBool();
    });
    if (approval) manager->peerApprovalRequired(peerId, "Stale peer", "192.0.2.99", 42999);
    else manager->peerHelloReceived(peerId, "Stale peer", "192.0.2.99", 42999);
    QObject::disconnect(hook);
    REQUIRE(attempted);
    REQUIRE(changed == (scenario != 2));
    CHECK(hello.isEmpty());
    CHECK(approvals.isEmpty());
    REQUIRE(controller->discoveredPeers().isEmpty());
    REQUIRE_FALSE(controller->isSyncing());
    if (scenario == 1) {
        REQUIRE_FALSE(store->isReady());
        REQUIRE(controller->dataStore() == nullptr);
    } else {
        REQUIRE(store->databasePath() == (scenario == 2 ? a : b).filePath(".zinc/zinc.db"));
        const auto devices = store->getPairedDevices();
        REQUIRE(devices.size() == 1);
        const auto device = devices.first().toMap();
        CHECK(device.value("deviceName").toString() == (scenario == 2 ? "A peer" : "B peer"));
        CHECK(device.value("lastSeenHost").toString() == (scenario == 2 ? "192.0.2.1" : "192.0.2.2"));
        CHECK(device.value("lastSeenPort").toInt() == (scenario == 2 ? 42001 : 42002));
    }
    if (scenario == 2) {
        REQUIRE(QDir().rmdir(stateEnvironment.statePath()));
        REQUIRE(QFile::rename(backup.filePath("state.ini"), stateEnvironment.statePath()));
        REQUIRE(controller->tryAutoStart("Main"));
        hello.clear();
        approvals.clear();
        if (approval) manager->peerApprovalRequired(peerId, "Fresh peer", "192.0.2.3", 42003);
        else manager->peerHelloReceived(peerId, "Fresh peer", "192.0.2.3", 42003);
        REQUIRE((approval ? approvals.size() : hello.size()) == 1);
        const auto device = store->getPairedDevices().first().toMap();
        REQUIRE(device.value("deviceName").toString() == (approval ? "A peer" : "Fresh peer"));
        REQUIRE(device.value("lastSeenHost").toString() == "192.0.2.3");
        REQUIRE(device.value("lastSeenPort").toInt() == 42003);
    }
    controller->shutdownWorkspaceSession();
}

TEST_CASE("Markdown no-op notifications preserve clean state and real deletions still save", "[workspace][qml][editor][workspace-detached]") {
    zinc::ui::registerQmlTypes();
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir directory;
    QQmlEngine engine;
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    REQUIRE(store->openWorkspaceDirectory(QUrl::fromLocalFile(directory.path())));
    const auto page = store->createPage("Markdown deletion", "", "", 0, 0);
    REQUIRE(store->savePageContentMarkdown(page, "<!-- zinc-blocks v1 -->\n\nDelete this"));
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport zinc\nMarkdownEditor { width: 600; height: 800 }", QUrl());
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> editor(component.create());
    REQUIRE(editor);
    REQUIRE(QMetaObject::invokeMethod(editor.get(), "loadPage", Q_ARG(QVariant, page)));
    REQUIRE(QMetaObject::invokeMethod(editor.get(), "scheduleAutosave"));
    REQUIRE_FALSE(editor->property("dirty").toBool());
    auto* text = editor->findChild<QObject*>("markdownEditorTextArea");
    REQUIRE(text);
    REQUIRE(text->property("text").toString() == "Delete this");
    REQUIRE(text->setProperty("text", ""));
    REQUIRE(editor->property("dirty").toBool());
    QVariant result;
    REQUIRE(QMetaObject::invokeMethod(editor.get(), "flushIfDirty", Q_RETURN_ARG(QVariant, result)));
    REQUIRE(result.toBool());
    REQUIRE(store->getPageContentMarkdown(page).isEmpty());
    REQUIRE(QMetaObject::invokeMethod(editor.get(), "scheduleAutosave"));
    REQUIRE_FALSE(editor->property("dirty").toBool());
}

TEST_CASE("Main exit retains failed edits and history for retry", "[workspace][workspace-shell][workspace-exit]") {
    zinc::ui::registerQmlTypes();
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir directory;
    QQmlEngine engine;
    engine.rootContext()->setContextProperty("gammaRaySafeMode", true);
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(directory.path())));
    const auto page = store->createPage("Before exit", "", "", 0, 0);
    REQUIRE(store->savePageContentMarkdown(page, "before"));
    store->setPageHistoryDays(page, 7);
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport zinc\nMain {}", QUrl());
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> object(component.create());
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    REQUIRE(window);
    const int width = GENERATE(480, 1100);
    window->setWidth(width);
    window->show();
    QCoreApplication::processEvents();
    REQUIRE(QMetaObject::invokeMethod(window, "navigateToPage", Q_ARG(QVariant, page), Q_ARG(QVariant, QVariantMap{})));
    if (width < 600) QTest::qWait(300);
    const auto root = engine.newQObject(window);
    INFO("width=" << window->width() << " mobile=" << window->property("isMobile").toBool()
         << " open=" << window->property("mobileEditorIsOpen").toBool()
         << " mobilePage=" << root.property("mobileEditorPageItem").toString().toStdString());
    auto* editor = (width < 600 ? root.property("mobileEditorPageItem").property("mobileBlockEditor")
                               : root.property("blockEditor")).toQObject();
    REQUIRE(editor);
    REQUIRE(QMetaObject::invokeMethod(editor, "loadFromMarkdown", Q_ARG(QVariant, "Pending exit content")));
    REQUIRE(editor->setProperty("dirty", true));
    execute("CREATE TRIGGER fail_exit_content BEFORE UPDATE ON pages BEGIN SELECT RAISE(FAIL, 'exit save failure'); END");
    REQUIRE_FALSE(window->close());
    REQUIRE(window->isVisible());
    REQUIRE(editor->property("dirty").toBool());
    if (width < 600) {
        QVariant result;
        REQUIRE(QMetaObject::invokeMethod(window, "returnToMobilePages", Q_RETURN_ARG(QVariant, result)));
        REQUIRE_FALSE(result.toBool());
        REQUIRE(window->property("mobileEditorIsOpen").toBool());
    }
    REQUIRE_FALSE(window->property("workspaceError").toString().isEmpty());
    execute("DROP TRIGGER fail_exit_content");
    REQUIRE(QMetaObject::invokeMethod(window, "previewPageTitleInTrees",
        Q_ARG(QVariant, page), Q_ARG(QVariant, "Pending exit title")));
    execute("CREATE TRIGGER fail_exit_title BEFORE UPDATE OF title ON pages BEGIN SELECT RAISE(FAIL, 'exit title failure'); END");
    REQUIRE_FALSE(window->close());
    REQUIRE(window->isVisible());
    execute("DROP TRIGGER fail_exit_title");
    execute("CREATE TRIGGER fail_exit_history BEFORE INSERT ON page_history_entries BEGIN SELECT RAISE(FAIL, 'exit history failure'); END");
    REQUIRE_FALSE(window->close());
    REQUIRE(window->isVisible());
    REQUIRE(store->getPage(page).value("title").toString() == "Pending exit title");
    REQUIRE(store->getPageContentMarkdown(page).contains("Pending exit content"));
    execute("DROP TRIGGER fail_exit_history");
    if (width < 600) {
        REQUIRE_FALSE(window->close());
        REQUIRE_FALSE(window->property("mobileEditorIsOpen").toBool());
        REQUIRE(window->isVisible());
    }
    REQUIRE(window->close());
    REQUIRE_FALSE(window->isVisible());
    REQUIRE(store->getPageHistory(page).size() == 2);
}

TEST_CASE("Workspace preview opens switches and closes at desktop and mobile widths", "[workspace][workspace-preview]") {
    zinc::ui::registerQmlTypes();
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir a, b;
    QQmlEngine engine;
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    REQUIRE(store->closeAndRememberWorkspace());
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport zinc\nWorkspacePreview {}", QUrl());
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> window(component.create());
    REQUIRE(window);
    window->setProperty("width", GENERATE(480, 1100));
    window->setProperty("height", 720);
    auto* theme = engine.singletonInstance<QObject*>("zinc", "ThemeManager");
    REQUIRE(theme);
    REQUIRE(theme->setProperty("currentMode", GENERATE(0, 1)));
    REQUIRE(window->property("color") == theme->property("background"));
    QVariant result;
    auto open = [&](const QString& path) {
        REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
            Q_ARG(QVariant, QUrl::fromLocalFile(path))));
        return result.toBool();
    };
    REQUIRE(open(a.path()));
    store->setStartupPageMode(0);
    REQUIRE(store->workspaceFolder() == QUrl::fromLocalFile(a.path()));
    REQUIRE(QMetaObject::invokeMethod(window.get(), "createNote"));
    const auto page = window->property("currentPageId").toString();
    REQUIRE_FALSE(page.isEmpty());
    auto* editor = window->findChild<QObject*>("workspacePreviewEditor");
    REQUIRE(editor);
    QCoreApplication::processEvents();
    auto* editorItem = qobject_cast<QQuickItem*>(editor);
    REQUIRE(editorItem);
    REQUIRE(editorItem->isVisible());
    REQUIRE(editorItem->width() > 0);
    REQUIRE(editorItem->height() > 0);
    REQUIRE(editor->setProperty("pageTitle", "Pending title"));
    execute("CREATE TRIGGER fail_preview_title BEFORE UPDATE OF title ON pages BEGIN SELECT RAISE(FAIL, 'title failure'); END");
    REQUIRE(QMetaObject::invokeMethod(editor, "titleEdited", Q_ARG(QString, "Pending title")));
    REQUIRE_FALSE(open(b.path()));
    REQUIRE(store->databasePath() == a.filePath(".zinc/zinc.db"));
    REQUIRE(editor->property("pageTitle").toString() == "Pending title");
    execute("DROP TRIGGER fail_preview_title");
    REQUIRE(QMetaObject::invokeMethod(editor, "loadFromMarkdown", Q_ARG(QVariant, "A content")));
    REQUIRE(editor->setProperty("dirty", true));
    execute("CREATE TRIGGER fail_preview_save BEFORE UPDATE ON pages BEGIN SELECT RAISE(FAIL, 'test failure'); END");
    REQUIRE_FALSE(open(b.path()));
    REQUIRE(store->databasePath() == a.filePath(".zinc/zinc.db"));
    REQUIRE(editor->property("dirty").toBool());
    REQUIRE_FALSE(window->property("lastError").toString().isEmpty());
    execute("DROP TRIGGER fail_preview_save");
    REQUIRE_FALSE(open(a.filePath("missing/child")));
    REQUIRE(window->property("currentPageId").toString() == page);
    REQUIRE(store->getPage(page).value("title").toString() == "Pending title");
    REQUIRE(QMetaObject::invokeMethod(editor, "cursorMoved", Q_ARG(int, 0), Q_ARG(int, 4)));
    REQUIRE(store->lastViewedCursor().value("cursorPos").toInt() == 4);
    REQUIRE(open(b.path()));
    REQUIRE(ownPages(*store).isEmpty());
    REQUIRE(window->property("currentPageId").toString().isEmpty());
    REQUIRE(open(a.path()));
    REQUIRE(store->getPageContentMarkdown(page).contains("A content"));
    const auto states = engine.newQObject(editor).property("cursorStates");
    INFO(states.toString().toStdString());
    REQUIRE(states.property(editor->property("loadedCursorKey").toString()).property("pos").toInt() == 4);
    REQUIRE(QMetaObject::invokeMethod(window.get(), "closeWorkspace", Q_RETURN_ARG(QVariant, result)));
    REQUIRE(result.toBool());
    REQUIRE_FALSE(store->isReady());
    REQUIRE(store->workspaceFolder().isEmpty());
    REQUIRE(window->property("currentPageId").toString().isEmpty());
}

TEST_CASE("Workspace preview restores cursor after restart and respects startup preference", "[workspace][workspace-preview]") {
    zinc::ui::registerQmlTypes();
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir directory;
    QString page;
    const int mode = GENERATE(0, 1);
    for (int launch = 0; launch < 2; ++launch) {
        QQmlEngine engine;
        auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
        REQUIRE(store);
        if (launch == 0) {
            REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(directory.path())));
            page = store->createPage("Restored note", "", "", 0, 0);
            REQUIRE(store->savePageContentMarkdown(page, "Cursor contents"));
            store->setStartupPageMode(mode);
        } else {
            REQUIRE(store->restoreWorkspaceSelection());
        }
        QQmlComponent component(&engine);
        component.setData("import QtQuick\nimport zinc\nWorkspacePreview {}", QUrl());
        INFO(component.errorString().toStdString());
        REQUIRE(component.isReady());
        std::unique_ptr<QObject> window(component.create());
        REQUIRE(window);
        REQUIRE(window->property("currentPageId").toString() == page);
        auto* editor = window->findChild<QObject*>("workspacePreviewEditor");
        REQUIRE(editor);
        if (launch == 0) {
            REQUIRE(QMetaObject::invokeMethod(editor, "cursorMoved", Q_ARG(int, 0), Q_ARG(int, 6)));
            REQUIRE(store->lastViewedCursor().value("cursorPos").toInt() == 6);
        } else {
            const auto states = engine.newQObject(editor).property("cursorStates");
            REQUIRE(states.property(editor->property("loadedCursorKey").toString()).property("pos").toInt()
                    == (mode == 0 ? 6 : 0));
        }
    }
}
void attachment(zinc::ui::DataStore& store, const QByteArray& bytes) {
    store.applyAttachmentUpdates({QVariantMap{{"attachmentId", "same-id"}, {"mimeType", "image/png"},
        {"dataBase64", QString::fromLatin1(bytes.toBase64())}, {"updatedAt", "2026-10-08 00:00:00.000"}}});
}
}

TEST_CASE("Workspace datastore isolates notes history attachments and pairing across A B A", "[workspace][datastore]") {
    WorkspaceEnvironment environment;
    QTemporaryDir a, b;
    zinc::ui::DataStore store;
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(a.path())));
    REQUIRE(ownPages(store).isEmpty());
    REQUIRE(store.databasePath() == a.filePath(".zinc/zinc.db"));
    REQUIRE(store.attachmentsPath() == a.filePath(".zinc/attachments"));
    const auto id = store.workspaceStorageId();
    const auto page = store.createPage("A", "", "", 0, 0);
    store.savePageContentMarkdown(page, "before");
    store.setPageHistoryDays(page, 7);
    store.savePageContentMarkdown(page, "after");
    store.savePairedDevice("peer-a", "A peer", "channel-a");
    attachment(store, "bytes-a");
    REQUIRE(store.pageTitles().value(page).toString() == "A");

    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(b.path())));
    REQUIRE(store.workspaceStorageId() != id);
    REQUIRE(ownPages(store).isEmpty());
    REQUIRE(ownPageTitles(store).isEmpty());
    REQUIRE(store.getPairedDevices().isEmpty());
    REQUIRE(store.getAttachmentsForSync().isEmpty());
    const auto other = store.createPage("B", "", "", 0, 0);
    attachment(store, "bytes-b");

    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(a.path())));
    REQUIRE(store.workspaceStorageId() == id);
    REQUIRE(store.getPageContentMarkdown(page) == "after");
    REQUIRE(store.getPage(other).isEmpty());
    REQUIRE(store.getPageHistory(page).size() == 2);
    REQUIRE(store.getPairedDevices().size() == 1);
    REQUIRE(store.getAttachmentsForSync()[0].toMap().value("dataBase64").toString() == "Ynl0ZXMtYQ==");
    REQUIRE(store.closeDatabase());
    REQUIRE(store.workspaceStorageId().isEmpty());
    REQUIRE(store.attachmentsPath().isEmpty());
    REQUIRE(store.databasePath().isEmpty());
    REQUIRE_FALSE(store.initialize());
    QString error;
    REQUIRE(zinc::ui::WorkspaceDirectory::open(a.path(), error));
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(a.path())));
    REQUIRE(store.getPageContentMarkdown(page) == "after");
}

TEST_CASE("Failed workspace switch preserves the active datastore and its lock", "[workspace][datastore]") {
    WorkspaceEnvironment environment;
    QTemporaryDir a, invalid;
    zinc::ui::DataStore store;
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(a.path())));
    const auto page = store.createPage("Keep", "", "", 0, 0);
    const auto id = store.workspaceStorageId();
    QSignalSpy changed(&store, &zinc::ui::DataStore::databasePathChanged);
    REQUIRE_FALSE(store.openWorkspaceDirectory(QUrl::fromLocalFile(invalid.filePath("missing"))));
    {
        QString error;
        auto directory = zinc::ui::WorkspaceDirectory::open(invalid.path(), error);
        REQUIRE(directory);
        QFile file(directory->databasePath());
        REQUIRE(file.open(QIODevice::WriteOnly));
        REQUIRE(file.write("not sqlite") == 10);
    }
    REQUIRE_FALSE(store.openWorkspaceDirectory(QUrl::fromLocalFile(invalid.path())));
    REQUIRE(store.workspaceStorageId() == id);
    REQUIRE(store.isReady());
    REQUIRE_FALSE(store.getPage(page).isEmpty());
    REQUIRE(changed.isEmpty());
    QString error;
    REQUIRE_FALSE(zinc::ui::WorkspaceDirectory::open(a.path(), error));
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(a.path())));
}

TEST_CASE("History write failure prevents workspace close or replacement", "[workspace][datastore][page-history]") {
    WorkspaceEnvironment environment;
    QTemporaryDir a, b;
    zinc::ui::DataStore store;
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(a.path())));
    const auto page = store.createPage("History", "", "", 0, 0);
    store.savePageContentMarkdown(page, "before");
    store.setPageHistoryDays(page, 7);
    store.savePageContentMarkdown(page, "pending revision");
    execute("CREATE TRIGGER fail_history BEFORE INSERT ON page_history_entries BEGIN SELECT RAISE(FAIL, 'test failure'); END");
    const auto id = store.workspaceStorageId();
    REQUIRE_FALSE(store.capturePageHistory());
    REQUIRE_FALSE(store.closeDatabase());
    REQUIRE(store.isReady());
    REQUIRE_FALSE(store.openWorkspaceDirectory(QUrl::fromLocalFile(b.path())));
    REQUIRE(store.workspaceStorageId() == id);
    REQUIRE(store.getPageContentMarkdown(page) == "pending revision");
    execute("DROP TRIGGER fail_history");
    REQUIRE(store.closeDatabase());
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(a.path())));
    REQUIRE(store.getPageHistory(page).size() == 2);
}

TEST_CASE("Environment compatibility mode rejects interactive workspace paths", "[workspace][datastore]") {
    WorkspaceEnvironment environment;
    QTemporaryDir temporary;
    zinc::ui::DataStore store;
    for (const auto& key : {"ZINC_DB_PATH", "ZINC_ATTACHMENTS_DIR"}) {
        qputenv(key, temporary.filePath("override").toUtf8());
        REQUIRE_FALSE(store.openWorkspaceDirectory(QUrl::fromLocalFile(temporary.path())));
        REQUIRE_FALSE(QFile::exists(temporary.filePath(".zinc/workspace.json")));
        qunsetenv(key);
    }
}

TEST_CASE("Legacy database management cannot bypass an active workspace", "[workspace][datastore]") {
    WorkspaceEnvironment environment;
    QTemporaryDir a, b;
    zinc::ui::DataStore store;
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(a.path())));
    const auto path = store.databasePath();
    REQUIRE_FALSE(store.moveDatabaseToFolder(QUrl::fromLocalFile(b.path())));
    REQUIRE_FALSE(store.openDatabaseFile(QUrl::fromLocalFile(path)));
    REQUIRE_FALSE(store.createNewDatabase(QUrl::fromLocalFile(b.path()), "b.db"));
    REQUIRE(store.databasePath() == path);
    REQUIRE(store.isReady());
}

TEST_CASE("Workspace migration failure restores the previous usable database", "[workspace][datastore]") {
    WorkspaceEnvironment environment;
    QTemporaryDir a, broken;
    QString failure;
    auto directory = zinc::ui::WorkspaceDirectory::open(broken.path(), failure);
    REQUIRE(directory);
    const auto connectionName = QStringLiteral("workspace_failed_migration_seed");
    {
        auto database = QSqlDatabase::addDatabase("QSQLITE", connectionName);
        database.setDatabaseName(directory->databasePath());
        REQUIRE(database.open());
        QSqlQuery query(database);
        REQUIRE(query.exec("PRAGMA user_version = 23"));
        REQUIRE(query.exec("CREATE TABLE page_history_settings (conflict TEXT)"));
    }
    QSqlDatabase::removeDatabase(connectionName);
    directory.reset();
    zinc::ui::DataStore store;
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(a.path())));
    const auto id = store.workspaceStorageId();
    const auto page = store.createPage("Retained", "", "", 0, 0);
    store.savePageContentMarkdown(page, "saved in A");
    REQUIRE_FALSE(store.openWorkspaceDirectory(QUrl::fromLocalFile(broken.path())));
    REQUIRE(store.isReady());
    REQUIRE(store.workspaceStorageId() == id);
    REQUIRE(store.getPageContentMarkdown(page) == "saved in A");
    REQUIRE(store.pageTitles().value(page).toString() == "Retained");
    REQUIRE(zinc::ui::WorkspaceDirectory::open(broken.path(), failure));
}

TEST_CASE("History transaction failure prevents closing a usable workspace", "[workspace][datastore][page-history]") {
    WorkspaceEnvironment environment;
    QTemporaryDir temporary;
    zinc::ui::DataStore store;
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(temporary.path())));
    auto database = QSqlDatabase::database("zinc_datastore");
    REQUIRE(database.transaction());
    const bool closed = store.closeDatabase();
    database.rollback();
    database = {};
    REQUIRE_FALSE(closed);
    REQUIRE(store.isReady());
    REQUIRE(store.closeDatabase());
}

TEST_CASE("Future SQLite schemas are rejected without modifying their contents", "[workspace][datastore]") {
    WorkspaceEnvironment environment;
    QTemporaryDir temporary;
    QString error;
    auto directory = zinc::ui::WorkspaceDirectory::open(temporary.path(), error);
    REQUIRE(directory);
    const auto path = directory->databasePath();
    const auto connectionName = QStringLiteral("workspace_future_schema_seed");
    {
        auto database = QSqlDatabase::addDatabase("QSQLITE", connectionName);
        database.setDatabaseName(path);
        REQUIRE(database.open());
        QSqlQuery query(database);
        REQUIRE(query.exec("PRAGMA user_version = 999"));
    }
    QSqlDatabase::removeDatabase(connectionName);
    directory.reset();
    QFile file(path);
    REQUIRE(file.open(QIODevice::ReadOnly));
    const auto original = file.readAll();
    file.close();
    zinc::ui::DataStore store;
    REQUIRE_FALSE(store.openWorkspaceDirectory(QUrl::fromLocalFile(temporary.path())));
    REQUIRE_FALSE(store.isReady());
    REQUIRE(file.open(QIODevice::ReadOnly));
    REQUIRE(file.readAll() == original);
}

TEST_CASE("ImageBlock uses a session-specific cache key without changing stored content", "[workspace][qml][image]") {
    WorkspaceEnvironment environment;
    QTemporaryDir a, b;
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    REQUIRE(store->openWorkspaceDirectory(QUrl::fromLocalFile(a.path())));
    QQmlComponent component(&engine);
    component.setData(R"QML(
        import QtQuick
        import zinc
        ImageBlock { width: 200; content: "image://attachments/same-id" }
    )QML", QUrl("qrc:/qt/qml/zinc/tests/WorkspaceImage.qml"));
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> block(component.create());
    REQUIRE(block);
    QCoreApplication::processEvents();
    QQuickItem* image = nullptr;
    for (auto* child : block->findChildren<QQuickItem*>()) {
        if (child->inherits("QQuickImage") &&
            child->property("source").toUrl().scheme() == "image") image = child;
    }
    REQUIRE(image);
    const auto originalSource = image->property("source").toUrl();
    INFO(originalSource.toString().toStdString());
    INFO(block->property("imageSource").toString().toStdString());
    INFO(store->attachmentSessionId().toStdString());
    REQUIRE_FALSE(originalSource.query().isEmpty());
    REQUIRE(store->openWorkspaceDirectory(QUrl::fromLocalFile(b.path())));
    QCoreApplication::processEvents();
    REQUIRE(image->property("source").toUrl() != originalSource);
    REQUIRE(block->property("content").toString() == "image://attachments/same-id");
}

TEST_CASE("Settings workspace actions follow close and reopen while user preferences stay available", "[workspace][settings][workspace-settings]") {
    zinc::ui::registerQmlTypes();
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir directory;
    QQmlEngine engine;
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(directory.path())));
    const auto type = QString::fromLatin1(GENERATE("DataSettingsPage", "DevicesSettingsPage", "UserSettingsPage"));
    QQmlComponent component(&engine);
    component.setData(("import QtQuick\nimport zinc\n" + type + " { width: 480; height: 800 }").toUtf8(),
                      QUrl("qrc:/qt/qml/zinc/tests/WorkspaceSettings.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> settings(component.create());
    REQUIRE(settings);
    REQUIRE(settings->setProperty("width", GENERATE(480, 1100)));
    QStringList actions;
    if (type == "DataSettingsPage") {
        actions = {"Run Migrations", "Export Notebooks…", "Import Notebooks…", "Reset All Data", "Export", "Import"};
        settings->setProperty("exportDestinationFolder", QUrl::fromLocalFile(directory.path()));
        settings->setProperty("importSourceFolder", QUrl::fromLocalFile(directory.path()));
    } else if (type == "DevicesSettingsPage") {
        actions = {"Pair from Available Devices", "Save Name", "Add Share Contact…"};
        settings->setProperty("pendingDeviceName", "Device");
    } else {
        actions = {};
        auto* username = settings->findChild<QObject*>("userNameField");
        REQUIRE(username);
        REQUIRE(username->setProperty("text", "Local user"));
    }
    auto verify = [&](bool active) {
        QStringList found;
        for (auto* child : settings->findChildren<QObject*>()) {
            if (!child->inherits("QQuickAbstractButton")) continue;
            const auto text = child->property("text").toString();
            if (actions.contains(text)) {
                INFO(type.toStdString() << ": " << text.toStdString());
                REQUIRE(child->property("enabled").toBool() == active);
                found.append(text);
            }
            if (text == "Save Username") REQUIRE(child->property("enabled").toBool());
        }
        found.removeDuplicates();
        REQUIRE(found.size() == actions.size());
        if (type == "UserSettingsPage") REQUIRE(settings->findChild<QObject*>("userNameField")->property("enabled").toBool());
    };
    verify(true);
    REQUIRE(store->closeAndRememberWorkspace());
    verify(false);
    if (type == "UserSettingsPage") {
        REQUIRE(QMetaObject::invokeMethod(settings.get(), "saveUsername"));
        REQUIRE(store->currentUserName() == "Local user");
    }
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(directory.path())));
    verify(true);
}

TEST_CASE("Pending settings confirmations cannot modify a closed workspace", "[workspace][settings][workspace-settings]") {
    zinc::ui::registerQmlTypes();
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir directory;
    QQmlEngine engine;
    engine.rootContext()->setContextProperty("gammaRaySafeMode", true);
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(directory.path())));
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport zinc\nSettingsDialog {}",
                      QUrl("qrc:/qt/qml/zinc/tests/WorkspaceSettingsConfirmations.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> settings(component.create());
    REQUIRE(settings);
    auto* nameDialog = settings->findChild<QObject*>("deviceNameEditDialog");
    auto* endpointDialog = settings->findChild<QObject*>("endpointEditDialog");
    REQUIRE(nameDialog);
    REQUIRE(endpointDialog);
    nameDialog->setProperty("nameText", "Paired device");
    endpointDialog->setProperty("hostText", "127.0.0.1");
    auto* nameSave = settings->findChild<QObject*>("deviceNameEditSaveButton");
    auto* endpointSave = settings->findChild<QObject*>("endpointEditSaveButton");
    REQUIRE(nameSave);
    REQUIRE(endpointSave);
    QObject* reset = nullptr;
    for (auto* child : settings->findChildren<QObject*>()) {
        if (child->inherits("QQuickAbstractButton") && child->property("text").toString() == "Reset") reset = child;
    }
    REQUIRE(reset);
    for (const bool active : {true, false, true}) {
        if (!active) REQUIRE(store->closeAndRememberWorkspace());
        else if (!store->isReady()) REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(directory.path())));
        for (auto* button : {reset, nameSave, endpointSave}) REQUIRE(button->property("enabled").toBool() == active);
    }
}

TEST_CASE("Data settings report failure when database history cannot be flushed", "[workspace][qml][page-history]") {
    WorkspaceEnvironment environment;
    QTemporaryDir temporary;
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    REQUIRE(store->openWorkspaceDirectory(QUrl::fromLocalFile(temporary.path())));
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport zinc\nDataSettingsPage { width: 600; height: 800 }",
                      QUrl("qrc:/qt/qml/zinc/tests/WorkspaceDataSettings.qml"));
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> settings(component.create());
    REQUIRE(settings);
    QObject* closeButton = nullptr;
    for (auto* child : settings->findChildren<QObject*>()) {
        if (child->inherits("QQuickAbstractButton") &&
            QStringList{"Move Database…", "Create New Database…", "Open Database…", "Close Database"}
                .contains(child->property("text").toString()))
            REQUIRE_FALSE(child->property("enabled").toBool());
        if (child->property("text").toString() == "Close Database" && child->inherits("QQuickAbstractButton"))
            closeButton = child;
    }
    REQUIRE(closeButton);
    auto database = QSqlDatabase::database("zinc_datastore");
    REQUIRE(database.transaction());
    const bool clicked = QMetaObject::invokeMethod(closeButton, "clicked");
    database.rollback();
    database = {};
    REQUIRE(clicked);
    REQUIRE(store->isReady());
    REQUIRE_FALSE(settings->property("databaseSucceeded").toBool());
    REQUIRE(settings->property("databaseStatus").toString() != "Database closed.");
}

TEST_CASE("A closed workspace cannot reset storage or remove unrelated files", "[workspace][datastore]") {
    WorkspaceEnvironment environment;
    QTemporaryDir workspace, working;
    zinc::ui::DataStore store;
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(workspace.path())));
    REQUIRE(store.closeDatabase());
    QFile marker(working.filePath("keep.txt"));
    REQUIRE(marker.open(QIODevice::WriteOnly));
    REQUIRE(marker.write("keep") == 4);
    marker.close();
    struct RestoreCurrentDirectory {
        QString previous = QDir::currentPath();
        ~RestoreCurrentDirectory() { QDir::setCurrent(previous); }
    } restore;
    REQUIRE(QDir::setCurrent(working.path()));
    REQUIRE_FALSE(store.resetDatabase());
    REQUIRE(QFile::exists(working.filePath("keep.txt")));
}

TEST_CASE("Legacy reset retains its initialization behavior in environment compatibility mode", "[workspace][datastore]") {
    WorkspaceEnvironment environment;
    QTemporaryDir temporary;
    qputenv("ZINC_DB_PATH", temporary.filePath("legacy.db").toUtf8());
    zinc::ui::DataStore store;
    REQUIRE_FALSE(store.isReady());
    REQUIRE(store.resetDatabase());
    REQUIRE(store.isReady());
    REQUIRE_FALSE(store.getAllPages().isEmpty());
}


TEST_CASE("Workspace editor flush retains failed edits and allows retry", "[workspace][qml][editor-flush]") {
    WorkspaceEnvironment environment;
    QTemporaryDir temporary;
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    REQUIRE(store->openWorkspaceDirectory(QUrl::fromLocalFile(temporary.path())));
    const auto page = store->createPage("Edit", "", "", 0, 0);
    const auto other = store->createPage("Other", "", "", 0, 0);
    for (const auto& type : {"BlockEditor", "MarkdownEditor"}) {
        INFO(type);
        store->savePageContentMarkdown(page, "original");
        QQmlComponent component(&engine);
        component.setData(QString("import QtQuick\nimport zinc\n%1 { width: 600; height: 800 }")
                              .arg(type).toUtf8(), QUrl("qrc:/qt/qml/zinc/tests/WorkspaceEditor.qml"));
        INFO(component.errorString().toStdString());
        REQUIRE(component.isReady());
        std::unique_ptr<QObject> editor(component.create());
        REQUIRE(editor);
        REQUIRE(QMetaObject::invokeMethod(editor.get(), "loadPage", Q_ARG(QVariant, page)));
        if (QString(type) == "BlockEditor") {
            REQUIRE(QMetaObject::invokeMethod(editor.get(), "loadFromMarkdown", Q_ARG(QVariant, "unsaved")));
        } else {
            QQuickItem* input = nullptr;
            for (auto* child : editor->findChildren<QQuickItem*>()) {
                if (child->inherits("QQuickTextEdit") && child->property("text").toString() == "original") input = child;
            }
            REQUIRE(input);
            REQUIRE(input->setProperty("text", "unsaved"));
        }
        REQUIRE(editor->setProperty("dirty", true));
        const auto saved = editor->property("lastSavedMarkdown");
        execute("CREATE TRIGGER fail_content BEFORE UPDATE ON pages BEGIN SELECT RAISE(FAIL, 'test failure'); END");
        QVariant result;
        REQUIRE(QMetaObject::invokeMethod(editor.get(), "flushIfDirty", Q_RETURN_ARG(QVariant, result)));
        REQUIRE_FALSE(result.toBool());
        REQUIRE(editor->property("dirty").toBool());
        REQUIRE(editor->property("lastSavedMarkdown") == saved);
        REQUIRE(store->getPageContentMarkdown(page) == "original");
        REQUIRE(QMetaObject::invokeMethod(editor.get(), "loadPage", Q_ARG(QVariant, other)));
        REQUIRE(editor->property("pageId").toString() == page);
        execute("DROP TRIGGER fail_content");
        REQUIRE(QMetaObject::invokeMethod(editor.get(), "flushIfDirty", Q_RETURN_ARG(QVariant, result)));
        REQUIRE(result.toBool());
        REQUIRE_FALSE(editor->property("dirty").toBool());
        REQUIRE(store->getPageContentMarkdown(page).contains("unsaved"));
        REQUIRE(QMetaObject::invokeMethod(editor.get(), "flushIfDirty", Q_RETURN_ARG(QVariant, result)));
        REQUIRE(result.toBool());
    }
}


TEST_CASE("Workspace sync configuration reopens independently without portable device identities", "[workspace][qml][sync][workspace-settings]") {
    WorkspaceEnvironment environment;
    QTemporaryDir a, b, moved;
    QSettings global;
    global.setValue("sync/workspace_name", "Legacy channel");
    global.setValue("sync/device_name", "Legacy device");
    zinc::ui::DataStore store;
    zinc::network::LoopbackSyncTransport transport;
    zinc::ui::SyncController controller;
    auto* manager = controller.findChild<zinc::network::SyncManager*>();
    REQUIRE(manager);
    manager->attachLoopbackTransport(&transport);
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(a.path())));
    const auto aId = store.workspaceStorageId();
    controller.setDataStore(&store);
    // A workspace without sync settings gets its own generated legacy name, never the global one.
    REQUIRE(controller.tryAutoStart("Default"));
    REQUIRE(controller.legacyWorkspaceName().startsWith("zinc-"));
    REQUIRE(controller.configure("Channel A", "Device A"));
    QSettings localA(a.filePath(".zinc/local/sync.ini"), QSettings::IniFormat);
    REQUIRE(localA.value("sync/workspace_name").toString() == "Channel A");
    REQUIRE(localA.value("sync/device_name").toString() == "Device A");
    REQUIRE_FALSE(localA.contains("sync/device_id"));
    const auto deviceKey = [](const QString& id) { return "sync/workspace_devices/" + id + "/device_id"; };
    const auto aDevice = global.value(deviceKey(aId)).toString();
    REQUIRE(zinc::Uuid::parse(aDevice.toStdString()));
    controller.shutdownWorkspaceSession();
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(b.path())));
    const auto bId = store.workspaceStorageId();
    controller.setDataStore(&store);
    REQUIRE(controller.tryAutoStart("Default"));
    REQUIRE(controller.legacyWorkspaceName().startsWith("zinc-"));
    REQUIRE(controller.configure("Channel B", "Device B"));
    const auto bDevice = global.value(deviceKey(bId)).toString();
    REQUIRE(zinc::Uuid::parse(bDevice.toStdString()));
    REQUIRE(aDevice != bDevice);
    controller.setDeviceName("Renamed device B");
    controller.shutdownWorkspaceSession();
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(a.path())));
    controller.setDataStore(&store);
    REQUIRE(controller.tryAutoStart("Default"));
    REQUIRE(controller.legacyWorkspaceName() == "Channel A");
    REQUIRE(controller.deviceName() == "Device A");
    REQUIRE(global.value(deviceKey(aId)).toString() == aDevice);
    controller.shutdownWorkspaceSession();
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(b.path())));
    controller.setDataStore(&store);
    REQUIRE(controller.tryAutoStart("Default"));
    REQUIRE(controller.legacyWorkspaceName() == "Channel B");
    REQUIRE(controller.deviceName() == "Renamed device B");
    REQUIRE(global.value(deviceKey(bId)).toString() == bDevice);
    REQUIRE(global.value("sync/workspace_name").toString() == "Legacy channel");
    REQUIRE(global.value("sync/device_name").toString() == "Legacy device");
    controller.shutdownWorkspaceSession();
    REQUIRE(store.closeDatabase());
    const auto movedPath = moved.filePath("relocated");
    REQUIRE(QDir().rename(a.path(), movedPath));
    zinc::ui::SyncController reopened;
    reopened.findChild<zinc::network::SyncManager*>()->attachLoopbackTransport(&transport);
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(movedPath)));
    REQUIRE(store.workspaceStorageId() == aId);
    reopened.setDataStore(&store);
    REQUIRE(reopened.tryAutoStart("Default"));
    REQUIRE(reopened.legacyWorkspaceName() == "Channel A");
    REQUIRE(global.value(deviceKey(aId)).toString() == aDevice);
    reopened.shutdownWorkspaceSession();
}


TEST_CASE("Workspace sync settings write failures preserve runtime configuration", "[workspace][qml][sync][workspace-settings]") {
    WorkspaceEnvironment environment;
    QTemporaryDir temporary;
    zinc::ui::DataStore store;
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(temporary.path())));
    REQUIRE(QDir().mkdir(temporary.filePath(".zinc/local/sync.ini")));
    zinc::ui::SyncController controller;
    controller.setDataStore(&store);
    REQUIRE(controller.configureTransientEphemeral("Before", "Before device"));
    QSignalSpy errors(&controller, &zinc::ui::SyncController::error);
    REQUIRE_FALSE(controller.configure("After", "After device"));
    REQUIRE(controller.legacyWorkspaceName() == "Before");
    REQUIRE(controller.deviceName() == "Before device");
    controller.setDeviceName("After device");
    REQUIRE(controller.legacyWorkspaceName() == "Before");
    REQUIRE(controller.deviceName() == "Before device");
    REQUIRE(errors.count() == 2);
    controller.shutdownWorkspaceSession();
}


TEST_CASE("Workspace auto-sync preference follows the active datastore in QML", "[workspace][qml][sync][workspace-preferences]") {
    WorkspaceEnvironment environment;
    QTemporaryDir a, b;
    QSettings global;
    global.setValue("Sync/autoSyncEnabled", false);
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    REQUIRE(store->openWorkspaceDirectory(QUrl::fromLocalFile(a.path())));
    auto* preferences = engine.singletonInstance<QObject*>("zinc", "SyncPreferences");
    REQUIRE(preferences);
    REQUIRE(preferences->property("autoSyncEnabled").toBool());
    REQUIRE(preferences->setProperty("autoSyncEnabled", false));
    QSettings localA(a.filePath(".zinc/local/sync.ini"), QSettings::IniFormat);
    REQUIRE(localA.contains("Sync/autoSyncEnabled"));
    REQUIRE_FALSE(localA.value("Sync/autoSyncEnabled").toBool());
    REQUIRE(store->openWorkspaceDirectory(QUrl::fromLocalFile(b.path())));
    REQUIRE(preferences->property("autoSyncEnabled").toBool());
    REQUIRE(store->openWorkspaceDirectory(QUrl::fromLocalFile(a.path())));
    REQUIRE_FALSE(preferences->property("autoSyncEnabled").toBool());
    REQUIRE(global.value("Sync/autoSyncEnabled").toBool() == false);
    REQUIRE(store->closeDatabase());
    REQUIRE_FALSE(store->setSyncAutoSyncEnabled(true));
    REQUIRE(preferences->setProperty("autoSyncEnabled", true));
    REQUIRE_FALSE(global.value("Sync/autoSyncEnabled").toBool());
    REQUIRE(store->openWorkspaceDirectory(QUrl::fromLocalFile(a.path())));
    REQUIRE_FALSE(preferences->property("autoSyncEnabled").toBool());
}

TEST_CASE("Dismissed client version mismatches follow the active datastore in QML", "[workspace][qml][sync][workspace-preferences]") {
    WorkspaceEnvironment environment;
    QTemporaryDir a, b;
    QSettings global;
    global.remove(QStringLiteral("Sync/dismissedClientVersionMismatches"));
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    REQUIRE(store->openWorkspaceDirectory(QUrl::fromLocalFile(a.path())));
    auto* preferences = engine.singletonInstance<QObject*>("zinc", "SyncPreferences");
    REQUIRE(preferences);

    auto invokeBool = [&](const char* method, const QString& deviceId, const QString& localVer, const QString& remoteVer) {
        QVariant result;
        const bool ok = QMetaObject::invokeMethod(
            preferences,
            method,
            Q_RETURN_ARG(QVariant, result),
            Q_ARG(QVariant, deviceId),
            Q_ARG(QVariant, localVer),
            Q_ARG(QVariant, remoteVer));
        REQUIRE(ok);
        return result.toBool();
    };

    // Dismiss two distinct peers so the JSON object contains a comma inside sync.ini.
    REQUIRE(invokeBool("dismissClientVersionMismatch", QStringLiteral("peer-a"), QStringLiteral("2.6.0"), QStringLiteral("2.5.2")));
    REQUIRE(invokeBool("dismissClientVersionMismatch", QStringLiteral("peer-b"), QStringLiteral("2.6.0"), QStringLiteral("2.4.0")));
    REQUIRE(invokeBool("isClientVersionMismatchDismissed", QStringLiteral("peer-a"), QStringLiteral("2.6.0"), QStringLiteral("2.5.2")));
    REQUIRE(invokeBool("isClientVersionMismatchDismissed", QStringLiteral("peer-b"), QStringLiteral("2.6.0"), QStringLiteral("2.4.0")));
    REQUIRE_FALSE(invokeBool("isClientVersionMismatchDismissed", QStringLiteral("peer-a"), QStringLiteral("2.6.0"), QStringLiteral("2.5.3")));
    REQUIRE_FALSE(invokeBool("isClientVersionMismatchDismissed", QStringLiteral("peer-a"), QStringLiteral("2.6.1"), QStringLiteral("2.5.2")));

    QSettings localA(a.filePath(".zinc/local/sync.ini"), QSettings::IniFormat);
    REQUIRE(localA.contains(QStringLiteral("Sync/dismissedClientVersionMismatches")));
    REQUIRE_FALSE(global.contains(QStringLiteral("Sync/dismissedClientVersionMismatches")));

    // Workspace B has its own independent dismissal state.
    REQUIRE(store->openWorkspaceDirectory(QUrl::fromLocalFile(b.path())));
    REQUIRE_FALSE(invokeBool("isClientVersionMismatchDismissed", QStringLiteral("peer-a"), QStringLiteral("2.6.0"), QStringLiteral("2.5.2")));
    REQUIRE_FALSE(invokeBool("isClientVersionMismatchDismissed", QStringLiteral("peer-b"), QStringLiteral("2.6.0"), QStringLiteral("2.4.0")));

    // Switching back to workspace A reloads both peers cleanly from sync.ini.
    REQUIRE(store->openWorkspaceDirectory(QUrl::fromLocalFile(a.path())));
    REQUIRE(invokeBool("isClientVersionMismatchDismissed", QStringLiteral("peer-a"), QStringLiteral("2.6.0"), QStringLiteral("2.5.2")));
    REQUIRE(invokeBool("isClientVersionMismatchDismissed", QStringLiteral("peer-b"), QStringLiteral("2.6.0"), QStringLiteral("2.4.0")));

    // With no active workspace database, dismissal fails and does not leak to global QSettings.
    REQUIRE(store->closeDatabase());
    REQUIRE_FALSE(store->dismissClientVersionMismatch(QStringLiteral("peer-c"), QStringLiteral("2.6.0"), QStringLiteral("2.3.0")));
    REQUIRE_FALSE(global.contains(QStringLiteral("Sync/dismissedClientVersionMismatches")));
}

TEST_CASE("Failed workspace preference writes do not prune deletion history", "[workspace][datastore][workspace-preferences]") {
    WorkspaceEnvironment environment;
    QTemporaryDir temporary;
    zinc::ui::DataStore store;
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(temporary.path())));
    REQUIRE(store.setSyncAutoSyncEnabled(true)); // creates the workspace's sync.ini
    for (int i = 0; i < 3; ++i) store.deletePage(store.createPage("Keep deletion", "", "", 0, 0));
    REQUIRE(store.getDeletedPagesForSync().size() == 3);
    const auto path = temporary.filePath(".zinc/local/sync.ini");
    const auto backup = temporary.filePath(".zinc/local/saved.ini");
    REQUIRE(QFile::rename(path, backup));
    REQUIRE(QDir().mkdir(path));
    QSignalSpy errors(&store, &zinc::ui::DataStore::error);
    REQUIRE_FALSE(store.setSyncAutoSyncEnabled(false));
    REQUIRE(errors.count() == 1);
    REQUIRE(store.getDeletedPagesForSync().size() == 3);
    REQUIRE(QDir().rmdir(path));
    REQUIRE(QFile::rename(backup, path));
    REQUIRE(store.syncAutoSyncEnabled());
    REQUIRE(store.getDeletedPagesForSync().size() == 3);
}


TEST_CASE("Workspace view state follows its identity across switches and moves", "[workspace][view-state]") {
    WorkspaceEnvironment environment;
    QTemporaryDir a, b, moved;
    QSettings global;
    global.setValue("ui/last_viewed_page_id", "legacy");
    zinc::ui::DataStore store;
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(a.path())));
    REQUIRE(store.lastViewedPageId().isEmpty());
    store.setLastViewedPageId("page-a");
    store.setStartupFixedPageId("fixed-a");
    store.setLastViewedCursor("page-a", 2, 17);
    store.setPageTreeExpansionState(a.path(), {{"parent", true}});
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(b.path())));
    REQUIRE(store.lastViewedPageId().isEmpty());
    REQUIRE(store.startupFixedPageId().isEmpty());
    REQUIRE(store.lastViewedCursor().value("blockIndex").toInt() == -1);
    REQUIRE(store.pageTreeExpansionState(b.path()).isEmpty());
    store.setLastViewedPageId("page-b");
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(a.path())));
    REQUIRE(store.lastViewedPageId() == "page-a");
    REQUIRE(store.startupFixedPageId() == "fixed-a");
    REQUIRE(store.lastViewedCursor().value("cursorPos").toInt() == 17);
    REQUIRE(store.closeDatabase());
    store.setLastViewedPageId("closed");
    REQUIRE(global.value("ui/last_viewed_page_id").toString() == "legacy");
    const auto destination = moved.filePath("workspace");
    REQUIRE(QDir().rename(a.path(), destination));
    zinc::ui::DataStore reopened;
    REQUIRE(reopened.openWorkspaceDirectory(QUrl::fromLocalFile(destination)));
    REQUIRE(reopened.lastViewedPageId() == "page-a");
    REQUIRE(reopened.pageTreeExpansionState(destination).value("parent").toBool());
}

TEST_CASE("Page tree restores workspace expansion even when page IDs are identical", "[workspace][qml][view-state]") {
    WorkspaceEnvironment environment;
    QTemporaryDir a, b;
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    const QVariantList pages{QVariantMap{{"pageId", "parent"}, {"title", "Parent"}, {"updatedAt", "2026-01-01 00:00:00"}},
        QVariantMap{{"pageId", "child"}, {"parentId", "parent"}, {"title", "Child"}, {"updatedAt", "2026-01-01 00:00:00"}}};
    REQUIRE(store->openWorkspaceDirectory(QUrl::fromLocalFile(b.path())));
    store->applyPageUpdates(pages);
    store->setPageTreeExpansionState(b.path(), {{"page:parent", true}});
    REQUIRE(store->openWorkspaceDirectory(QUrl::fromLocalFile(a.path())));
    store->applyPageUpdates(pages);
    store->setPageTreeExpansionState(a.path(), {{"page:parent", false}});
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport zinc\nPageTree { width: 480; height: 640 }",
                      QUrl("qrc:/qt/qml/zinc/tests/WorkspaceTree.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> tree(component.create());
    REQUIRE(tree);
    const auto expanded = [&] {
        QVariant index, result;
        REQUIRE(QMetaObject::invokeMethod(tree.get(), "indexOfPageId", Q_RETURN_ARG(QVariant, index), Q_ARG(QVariant, "parent")));
        REQUIRE(index.toInt() >= 0);
        REQUIRE(QMetaObject::invokeMethod(tree.get(), "expandedAtIndex", Q_RETURN_ARG(QVariant, result), Q_ARG(QVariant, index)));
        return result.toBool();
    };
    REQUIRE_FALSE(expanded());
    REQUIRE(store->openWorkspaceDirectory(QUrl::fromLocalFile(b.path())));
    QTest::qWait(50);
    REQUIRE(expanded());
    REQUIRE(store->pageTreeExpansionState(b.path()).value("page:parent").toBool());
    REQUIRE(store->openWorkspaceDirectory(QUrl::fromLocalFile(a.path())));
    QTest::qWait(50);
    REQUIRE_FALSE(expanded());
    REQUIRE(store->closeDatabase());
    QTest::qWait(50);
    REQUIRE(tree->property("selectedPageId").toString().isEmpty());
    QVariant index;
    REQUIRE(QMetaObject::invokeMethod(tree.get(), "indexOfPageId", Q_RETURN_ARG(QVariant, index), Q_ARG(QVariant, "parent")));
    REQUIRE(index.toInt() == -1);
}

TEST_CASE("Delayed cursor persistence cannot cross workspace sessions", "[workspace][qml][view-state]") {
    QFile file(":/qt/qml/zinc/qml/Main.qml");
    REQUIRE(file.open(QIODevice::ReadOnly));
    const auto main = QString::fromUtf8(file.readAll());
    const auto block = [&](int start) {
        REQUIRE(start >= 0);
        const auto begin = main.indexOf('{', start);
        int end = begin + 1, depth = 1;
        while (end < main.size() && depth) {
            if (main[end] == '{') ++depth;
            if (main[end] == '}') --depth;
            ++end;
        }
        return main.mid(begin, end - begin);
    };
    QJSEngine engine;
    auto result = engine.evaluate(R"(
        var writes = [];
        var DataStore = {attachmentSessionId: 'a-1', setLastViewedCursor: function(page, block, pos) { writes.push([page, block, pos]); }};
        var root = {pendingCursorPersist: null};
        var cursorPersistTimer = {restart: function() {}};
    )");
    REQUIRE_FALSE(result.isError());
    result = engine.evaluate("root.scheduleCursorPersist = function(pageId, blockIndex, cursorPos) "
        + block(main.indexOf("function scheduleCursorPersist(")));
    REQUIRE_FALSE(result.isError());
    result = engine.evaluate("root.persistCursor = function() "
        + block(main.indexOf("onTriggered:", main.indexOf("id: cursorPersistTimer"))));
    REQUIRE_FALSE(result.isError());
    engine.evaluate("root.scheduleCursorPersist('page-a', 2, 17); DataStore.attachmentSessionId = 'b-1'; root.persistCursor();");
    REQUIRE(engine.evaluate("writes.length").toInt() == 0);
    engine.evaluate("DataStore.attachmentSessionId = 'a-1'; root.scheduleCursorPersist('page-a', 2, 17); DataStore.attachmentSessionId = 'a-2'; root.persistCursor();");
    REQUIRE(engine.evaluate("writes.length").toInt() == 0);
    engine.evaluate("root.scheduleCursorPersist('page-a', 3, 21); root.persistCursor();");
    REQUIRE(engine.evaluate("JSON.stringify(writes)").toString() == "[[\"page-a\",3,21]]");
    REQUIRE(engine.evaluate("root.pendingCursorPersist === null").toBool());
}

TEST_CASE("Main tab layout and sidebar persistence follow the workspace", "[workspace][qml][view-state]") {
    WorkspaceEnvironment environment;
    QTemporaryDir a, b, moved;
    QSettings global;
    global.setValue("EditorTabs/layout", "legacy-tabs");
    global.setValue("UILayout/pageTreeWidth", 333);
    zinc::ui::DataStore store;
    QQmlEngine::setObjectOwnership(&store, QQmlEngine::CppOwnership);
    QJSEngine engine;
    engine.globalObject().setProperty("DataStore", engine.newQObject(&store));
    QFile file(":/qt/qml/zinc/qml/Main.qml");
    REQUIRE(file.open(QIODevice::ReadOnly));
    const auto main = QString::fromUtf8(file.readAll());
    auto result = engine.evaluate(R"(
        var uiLayoutSettings = {value: function(key, fallback) { return key === 'pageTreeWidth' ? 333 : fallback; }};
        var editorTabLayoutSettings = {value: function(key, fallback) { return key === 'layout' ? 'legacy-tabs' : fallback; }};
        var GeneralPreferences = {saveEditorTabLayoutOnClose: true};
        var ThemeManager = {sidebarWidth: 240, sidebarCollapsedWidth: 100};
        var root = {uiLayoutPersistenceEnabled: true, isMobilePlatform: false,
            pageTreeSidebarWidth: 250, editorTabs: [{pageId: 'a', active: true}],
            poppedEditorTabs: [{tabs: [{pageId: 'detached-a'}], windowWidth: 900, windowHeight: 640}],
            serializableEditorTabs: function(tabs) { return tabs; },
            serializablePoppedEditorWindows: function(windows) { return windows; },
            capturePageTreeSidebarWidth: function() {}};
    )");
    REQUIRE_FALSE(result.isError());
    for (const auto* name : {"normalizedPageTreeSidebarWidth", "restorePageTreeSidebarWidth", "persistPageTreeSidebarWidth", "persistEditorTabLayout"}) {
        const auto start = main.indexOf(QStringLiteral("function ") + name + "(");
        REQUIRE(start >= 0);
        int end = main.indexOf('{', start) + 1, depth = 1;
        while (end < main.size() && depth) {
            if (main[end] == '{') ++depth;
            if (main[end] == '}') --depth;
            ++end;
        }
        result = engine.evaluate(QStringLiteral("root.") + name + " = " + main.mid(start, end - start));
        INFO(result.toString().toStdString());
        REQUIRE_FALSE(result.isError());
    }
    const auto run = [&](const QString& code) {
        const auto value = engine.evaluate(code);
        INFO(value.toString().toStdString());
        REQUIRE_FALSE(value.isError());
        return value;
    };
    const auto layout = [&] { return run("DataStore.editorTabLayout()").toString(); };
    REQUIRE(layout() == "legacy-tabs");
    run("root.restorePageTreeSidebarWidth()");
    REQUIRE(engine.evaluate("root.pageTreeSidebarWidth").toInt() == 333);
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(a.path())));
    run("root.restorePageTreeSidebarWidth()");
    REQUIRE(engine.evaluate("root.pageTreeSidebarWidth").toInt() == 240);
    REQUIRE(layout().isEmpty());
    run("root.pageTreeSidebarWidth = 250; root.persistPageTreeSidebarWidth(); root.persistEditorTabLayout()");
    const auto savedA = layout();
    REQUIRE(savedA.contains("detached-a"));
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(b.path())));
    REQUIRE(layout().isEmpty());
    run("root.restorePageTreeSidebarWidth()");
    REQUIRE(engine.evaluate("root.pageTreeSidebarWidth").toInt() == 240);
    run("root.pageTreeSidebarWidth = 300; root.persistPageTreeSidebarWidth(); root.editorTabs = [{pageId: 'b'}]; root.persistEditorTabLayout()");
    REQUIRE(layout() != savedA);
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(a.path())));
    REQUIRE(layout() == savedA);
    run("root.restorePageTreeSidebarWidth()");
    REQUIRE(engine.evaluate("root.pageTreeSidebarWidth").toInt() == 250);
    run("GeneralPreferences.saveEditorTabLayoutOnClose = false; root.persistEditorTabLayout()");
    REQUIRE(layout().isEmpty());
    REQUIRE(store.closeDatabase());
    run("GeneralPreferences.saveEditorTabLayoutOnClose = true; root.persistEditorTabLayout(); root.persistPageTreeSidebarWidth()");
    REQUIRE(global.value("EditorTabs/layout").toString() == "legacy-tabs");
    REQUIRE(global.value("UILayout/pageTreeWidth").toInt() == 333);
    const auto destination = moved.filePath("workspace");
    REQUIRE(QDir().rename(b.path(), destination));
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(destination)));
    REQUIRE(layout().contains("\"pageId\":\"b\""));
    run("root.restorePageTreeSidebarWidth()");
    REQUIRE(engine.evaluate("root.pageTreeSidebarWidth").toInt() == 300);
    REQUIRE(store.closeDatabase());
    zinc::ui::DataStore reopened;
    REQUIRE(reopened.openWorkspaceDirectory(QUrl::fromLocalFile(destination)));
    REQUIRE(reopened.editorTabLayout().contains("\"pageId\":\"b\""));
    REQUIRE(reopened.pageTreeSidebarWidth(240) == 300);
}

TEST_CASE("Window geometry migrates durably and stays global across workspace sessions", "[workspace][view-state][window]") {
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QSettings legacy;
    legacy.setValue("WindowGeometry/x", 20);
    legacy.setValue("WindowGeometry/y", 30);
    legacy.setValue("WindowGeometry/width", 800);
    legacy.setValue("WindowGeometry/height", 600);
    legacy.setValue("General/rememberWindowPositionOnStartup", true);
    QTemporaryDir a, b;
    zinc::ui::DataStore store;
    QQmlEngine::setObjectOwnership(&store, QQmlEngine::CppOwnership);
    QJSEngine engine;
    engine.globalObject().setProperty("DataStore", engine.newQObject(&store));
    const auto run = [&](const QString& code) {
        const auto value = engine.evaluate(code);
        INFO(value.toString().toStdString());
        REQUIRE_FALSE(value.isError());
        return value;
    };
    REQUIRE(run("DataStore.windowGeometry().width").toInt() == 800);
    QSettings state(stateEnvironment.statePath(), QSettings::IniFormat);
    REQUIRE(state.value("WindowGeometry/width").toInt() == 800);
    REQUIRE_FALSE(legacy.contains("WindowGeometry/width"));
    REQUIRE(legacy.value("General/rememberWindowPositionOnStartup").toBool());
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(a.path())));
    REQUIRE(run("DataStore.setWindowGeometry({width: 900, height: 700})").toBool());
    REQUIRE(run("DataStore.windowGeometry().x").toInt() == 20);
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(b.path())));
    REQUIRE(run("DataStore.windowGeometry().width").toInt() == 900);
    REQUIRE(store.closeDatabase());
    REQUIRE(run("DataStore.setWindowGeometry({x: 40, y: 50})").toBool());
    legacy.setValue("WindowGeometry/width", 100);
    REQUIRE(run("DataStore.windowGeometry().width").toInt() == 900);
    zinc::ui::DataStore reopened;
    engine.globalObject().setProperty("DataStore", engine.newQObject(&reopened));
    QQmlEngine::setObjectOwnership(&reopened, QQmlEngine::CppOwnership);
    REQUIRE(run("DataStore.windowGeometry().x").toInt() == 40);
    REQUIRE(run("DataStore.windowGeometry().height").toInt() == 700);
}

TEST_CASE("Failed window-state migration preserves legacy geometry and can retry", "[workspace][view-state][window]") {
    LocalStateEnvironment environment;
    QSettings legacy;
    legacy.setValue("WindowGeometry/width", 800);
    REQUIRE(QDir().mkpath(environment.statePath()));
    zinc::ui::DataStore store;
    QQmlEngine::setObjectOwnership(&store, QQmlEngine::CppOwnership);
    QJSEngine engine;
    engine.globalObject().setProperty("DataStore", engine.newQObject(&store));
    auto value = engine.evaluate("DataStore.windowGeometry().width");
    INFO(value.toString().toStdString());
    REQUIRE_FALSE(value.isError());
    REQUIRE(value.toInt() == 800);
    REQUIRE_FALSE(engine.evaluate("DataStore.setWindowGeometry({width: 900})").toBool());
    REQUIRE(legacy.value("WindowGeometry/width").toInt() == 800);
    REQUIRE(QDir().rmdir(environment.statePath()));
    REQUIRE(engine.evaluate("DataStore.windowGeometry().width").toInt() == 800);
    REQUIRE_FALSE(legacy.contains("WindowGeometry/width"));
    QSettings state(environment.statePath(), QSettings::IniFormat);
    REQUIRE(state.value("WindowGeometry/width").toInt() == 800);
}

TEST_CASE("Main window geometry retains preference mobile and Wayland behavior", "[workspace][qml][view-state][window]") {
    const bool remember = GENERATE(false, true);
    const bool mobile = GENERATE(false, true);
    const bool wayland = GENERATE(false, true);
    LocalStateEnvironment environment;
    QSettings legacy;
    legacy.setValue("WindowGeometry/x", 20);
    legacy.setValue("WindowGeometry/y", 30);
    legacy.setValue("WindowGeometry/width", 800);
    legacy.setValue("WindowGeometry/height", 600);
    zinc::ui::DataStore store;
    QQmlEngine::setObjectOwnership(&store, QQmlEngine::CppOwnership);
    QJSEngine engine;
    engine.globalObject().setProperty("DataStore", engine.newQObject(&store));
    auto result = engine.evaluate(R"(
        var GeneralPreferences = {rememberWindowPositionOnStartup: true};
        var root = {isMobilePlatform: false, isMobile: false, windowPositionPersistenceEnabled: true,
            debugWindowGeometry: false, windowPlatformPlugin: 'xcb',
            windowGeometryPersistenceStarted: false, windowGeometryRestoreInProgress: false,
            visible: true, x: 5, y: 6, width: 500, height: 400, minimumWidth: 300, minimumHeight: 240};
        var windowGeometryRestoreTimer = {restart: function() {}};
        function scheduleLater(callback) { callback(); }
    )");
    REQUIRE_FALSE(result.isError());
    engine.globalObject().property("GeneralPreferences").setProperty("rememberWindowPositionOnStartup", remember);
    engine.globalObject().property("root").setProperty("isMobilePlatform", mobile);
    engine.globalObject().property("root").setProperty("windowPlatformPlugin", wayland ? "wayland" : "xcb");
    QFile file(":/qt/qml/zinc/qml/Main.qml");
    REQUIRE(file.open(QIODevice::ReadOnly));
    const auto main = QString::fromUtf8(file.readAll());
    for (const auto* name : {"canPersistWindowGeometry", "canPersistWindowPosition", "restoreWindowGeometry", "persistWindowGeometry"}) {
        const auto start = main.indexOf(QStringLiteral("function ") + name + "(");
        REQUIRE(start >= 0);
        int end = main.indexOf('{', start) + 1, depth = 1;
        while (end < main.size() && depth) {
            if (main[end] == '{') ++depth;
            if (main[end] == '}') --depth;
            ++end;
        }
        result = engine.evaluate(QStringLiteral("root.") + name + " = " + main.mid(start, end - start));
        REQUIRE_FALSE(result.isError());
    }
    result = engine.evaluate("root.restoreWindowGeometry()");
    INFO(result.toString().toStdString());
    REQUIRE_FALSE(result.isError());
    const bool enabled = remember && !mobile;
    REQUIRE(engine.evaluate("root.width").toInt() == (enabled ? 800 : 500));
    REQUIRE(engine.evaluate("root.x").toInt() == (enabled && !wayland ? 20 : 5));
    result = engine.evaluate("root.windowGeometryRestoreInProgress = false; root.width = 900; root.height = 700; root.x = 40; root.y = 50; root.persistWindowGeometry()");
    INFO(result.toString().toStdString());
    REQUIRE_FALSE(result.isError());
    result = engine.evaluate("DataStore.windowGeometry()");
    REQUIRE_FALSE(result.isError());
    REQUIRE(result.property("width").toInt() == (enabled ? 900 : 800));
    REQUIRE(result.property("x").toInt() == (enabled && !wayland ? 40 : 20));
}

TEST_CASE("Startup workspace errors remain visible until the user recovers", "[workspace][startup][workspace-recovery]") {
    zinc::ui::registerQmlTypes();
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir directory, recovery;
    const auto unavailable = directory.filePath("unavailable");
    if (GENERATE(false, true)) {
        REQUIRE(QDir().mkpath(unavailable + "/.zinc"));
        QFile metadata(unavailable + "/.zinc/workspace.json");
        REQUIRE(metadata.open(QIODevice::WriteOnly));
        REQUIRE(metadata.write("invalid metadata") > 0);
    }
    QSettings selection(stateEnvironment.statePath(), QSettings::IniFormat);
    selection.setValue("Application/workspaceSelection", QVariantMap{{"closed", false}, {"path", unavailable}});
    selection.sync();
    REQUIRE(selection.status() == QSettings::NoError);
    QQmlEngine engine;
    engine.rootContext()->setContextProperty("gammaRaySafeMode", true);
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    QSignalSpy errors(store, &zinc::ui::DataStore::error);
    REQUIRE_FALSE(store->restoreWorkspaceSelection());
    REQUIRE_FALSE(store->isReady());
    REQUIRE_FALSE(errors.isEmpty());
    const auto startupError = errors.last().first().toString();
    engine.rootContext()->setContextProperty("workspaceStartupError", startupError);
    const bool preview = GENERATE(false, true);
    QQmlComponent component(&engine);
    component.setData(preview ? "import QtQuick\nimport zinc\nWorkspacePreview {}"
                              : "import QtQuick\nimport zinc\nMain {}", QUrl());
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> window(component.create());
    REQUIRE(window);
    REQUIRE(window->setProperty("width", GENERATE(480, 1100)));
    auto* theme = engine.singletonInstance<QObject*>("zinc", "ThemeManager");
    REQUIRE(theme);
    REQUIRE(theme->setProperty("currentMode", GENERATE(0, 1)));
    QTest::qWait(50);
    REQUIRE(window->property(preview ? "lastError" : "workspaceError").toString() == startupError);
    auto* label = window->findChild<QQuickItem*>("workspaceErrorLabel");
    REQUIRE(label);
    REQUIRE(label->isVisible());
    REQUIRE(label->property("color") == theme->property("danger"));
    REQUIRE(label->width() <= window->property("width").toReal());
    QVariant result;
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, QUrl::fromLocalFile(directory.filePath("still-missing/.zinc")))));
    REQUIRE_FALSE(result.toBool());
    REQUIRE_FALSE(window->property(preview ? "lastError" : "workspaceError").toString().isEmpty());
    selection.sync();
    REQUIRE(selection.value("Application/workspaceSelection").toMap().value("path").toString() == unavailable);
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openWorkspace", Q_RETURN_ARG(QVariant, result),
        Q_ARG(QVariant, QUrl::fromLocalFile(recovery.path()))));
    REQUIRE(result.toBool());
    REQUIRE(store->isReady());
    REQUIRE(window->property(preview ? "lastError" : "workspaceError").toString().isEmpty());
    REQUIRE_FALSE(label->isVisible());
    selection.sync();
    REQUIRE(selection.value("Application/workspaceSelection").toMap().value("path").toString() == recovery.path());
}

// iOS gives the app a new container (and HOME) when it is reinstalled or updated and moves its data there.
TEST_CASE("Saved workspace inside a previous iOS app container reopens from the current one", "[workspace][startup][ios-container]") {
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir home;
    const QByteArray previousHome = qgetenv("HOME");
    qputenv("HOME", home.path().toUtf8());
    const auto restoreHome = qScopeGuard([&] { qputenv("HOME", previousHome); });
    const auto workspace = home.filePath("Library/Application Support/Zinc/Zinc/Legacy Workspace");
    REQUIRE(QDir().mkpath(workspace));
    QString page;
    {
        zinc::ui::DataStore store;
        REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(workspace)));
        page = store.createPage("Moved with the container", "", "", 0, 0);
    }
    const auto oldContainer = QStringLiteral("/private/var/mobile/Containers/Data/Application/2E650B11-72F2-4D3B-94E0-A23A9BA5B718");
    QSettings selection(stateEnvironment.statePath(), QSettings::IniFormat);
    selection.setValue("Application/workspaceSelection", QVariantMap{
        {"closed", false}, {"path", oldContainer + "/Library/Application Support/Zinc/Zinc/Legacy Workspace"}});
    selection.sync();
    REQUIRE(selection.status() == QSettings::NoError);

    zinc::ui::DataStore store;
    REQUIRE(store.restoreWorkspaceSelection());
    REQUIRE(store.isReady());
    const auto current = QFileInfo(workspace).canonicalFilePath();
    REQUIRE(store.workspaceFolder().toLocalFile() == current);
    REQUIRE(store.getPage(page).value("title").toString() == "Moved with the container");
    selection.sync();
    REQUIRE(selection.value("Application/workspaceSelection").toMap().value("path").toString() == current);
}

TEST_CASE("Saved workspace selection and explicit close survive datastore restart", "[workspace][startup]") {
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir directory;
    QString page, storageId;
    {
        zinc::ui::DataStore store;
        REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(directory.path())));
        storageId = store.workspaceStorageId();
        page = store.createPage("Remember me", "", "", 0, 0);
        REQUIRE(store.rememberWorkspaceSelection());
    }
    {
        zinc::ui::DataStore store;
        REQUIRE(store.restoreWorkspaceSelection());
        REQUIRE(store.workspaceStorageId() == storageId);
        REQUIRE(store.getPage(page).value("title").toString() == "Remember me");
        REQUIRE_FALSE(store.restoreWorkspaceSelection());
        REQUIRE(store.getPage(page).value("title").toString() == "Remember me");
        REQUIRE(store.closeDatabase());
        REQUIRE(store.rememberWorkspaceSelection());
    }
    zinc::ui::DataStore closed;
    REQUIRE(closed.restoreWorkspaceSelection());
    REQUIRE_FALSE(closed.isReady());
    REQUIRE(closed.databasePath().isEmpty());
    REQUIRE_FALSE(closed.initialize());
    REQUIRE_FALSE(QFileInfo::exists(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/zinc.db"));
}

TEST_CASE("Missing saved workspace stays closed without creating a replacement", "[workspace][startup]") {
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir directory, moved;
    {
        zinc::ui::DataStore store;
        REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(directory.path())));
        REQUIRE(store.rememberWorkspaceSelection());
    }
    REQUIRE(QDir().rename(directory.path(), moved.filePath("workspace")));
    for (const bool recreateDirectory : {false, true}) {
        if (recreateDirectory) REQUIRE(QDir().mkpath(directory.path()));
        zinc::ui::DataStore store;
        QSignalSpy errors(&store, &zinc::ui::DataStore::error);
        REQUIRE_FALSE(store.restoreWorkspaceSelection());
        REQUIRE_FALSE(store.initialize());
        REQUIRE(store.databasePath().isEmpty());
        REQUIRE_FALSE(QFileInfo::exists(directory.filePath(".zinc")));
        REQUIRE(errors.count() > 0);
    }
    REQUIRE(QDir().rmdir(directory.path()));
    REQUIRE(QDir().rename(moved.filePath("workspace"), directory.path()));
    zinc::ui::DataStore recovered;
    REQUIRE(recovered.restoreWorkspaceSelection());
    REQUIRE(recovered.databasePath() == directory.filePath(".zinc/zinc.db"));
}

TEST_CASE("Environment storage paths override saved closed workspace selection", "[workspace][startup]") {
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir workspace, compatibility;
    {
        zinc::ui::DataStore store;
        REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(workspace.path())));
        REQUIRE(store.closeDatabase());
        REQUIRE(store.rememberWorkspaceSelection());
    }
    qputenv("ZINC_DB_PATH", compatibility.filePath("development.db").toUtf8());
    zinc::ui::DataStore store;
    REQUIRE(store.restoreWorkspaceSelection());
    REQUIRE(store.isReady());
    REQUIRE(store.databasePath() == compatibility.filePath("development.db"));
    REQUIRE(store.workspaceStorageId().isEmpty());
    REQUIRE_FALSE(store.rememberWorkspaceSelection());
    REQUIRE(store.closeDatabase());
    qunsetenv("ZINC_DB_PATH");
    zinc::ui::DataStore closed;
    REQUIRE(closed.restoreWorkspaceSelection());
    REQUIRE_FALSE(closed.isReady());
}

TEST_CASE("Failed selection persistence preserves the previous saved workspace", "[workspace][startup]") {
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir a, b, backup;
    {
        zinc::ui::DataStore store;
        REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(a.path())));
        REQUIRE(store.rememberWorkspaceSelection());
        REQUIRE(QFile::rename(stateEnvironment.statePath(), backup.filePath("state.ini")));
        REQUIRE(QDir().mkdir(stateEnvironment.statePath()));
        REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(b.path())));
        QSignalSpy errors(&store, &zinc::ui::DataStore::error);
        REQUIRE_FALSE(store.rememberWorkspaceSelection());
        REQUIRE(errors.count() > 0);
        REQUIRE(QDir().rmdir(stateEnvironment.statePath()));
        REQUIRE(QFile::rename(backup.filePath("state.ini"), stateEnvironment.statePath()));
    }
    zinc::ui::DataStore restored;
    REQUIRE(restored.restoreWorkspaceSelection());
    REQUIRE(restored.databasePath() == a.filePath(".zinc/zinc.db"));
}

TEST_CASE("Closed workspace startup does not auto-start sync", "[workspace][qml][startup]") {
    QFile file(":/qt/qml/zinc/qml/Main.qml");
    REQUIRE(file.open(QIODevice::ReadOnly));
    const auto main = QString::fromUtf8(file.readAll());
    const auto start = main.indexOf("function tryStartSync(");
    REQUIRE(start >= 0);
    int end = main.indexOf('{', start) + 1, depth = 1;
    while (end < main.size() && depth) {
        if (main[end] == '{') ++depth;
        if (main[end] == '}') --depth;
        ++end;
    }
    QJSEngine engine;
    engine.evaluate(R"(
        var console = {log: function() {}};
        var attempts = 0;
        var root = {hostsAppServices: true, databaseActive: false, syncDisabled: false, pairingFlowActive: false};
        var appSyncController = {syncing: false, tryAutoStart: function() { attempts++; return true; }};
    )");
    auto result = engine.evaluate("root.tryStartSync = " + main.mid(start, end - start));
    REQUIRE_FALSE(result.isError());
    result = engine.evaluate("root.tryStartSync()");
    REQUIRE_FALSE(result.isError());
    REQUIRE(engine.evaluate("attempts").toInt() == 0);
    result = engine.evaluate("root.databaseActive = true; root.tryStartSync()");
    REQUIRE_FALSE(result.isError());
    REQUIRE(engine.evaluate("attempts").toInt() == 1);
}

TEST_CASE("Legacy startup migration preserves WAL notes history trust identity and scoped state", "[workspace][legacy-migration][startup]") {
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir custom;
    const bool customPath = GENERATE(false, true);
    if (customPath) QSettings().setValue("storage/database_path", custom.filePath("notes.db"));
    const auto deviceId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QSettings().setValue("sync/device_id", deviceId);
    QSettings().setValue("sync/workspace_name", "Legacy channel");
    QSettings().setValue("Sync/autoSyncEnabled", false);
    QSettings().setValue("appearance/theme", "dark");
    QString source, sourceAttachments, page, walPage, notebook;
    int pageCount = 0;
    {
        zinc::ui::DataStore store;
        REQUIRE(store.initialize());
        source = store.databasePath();
        sourceAttachments = store.attachmentsPath();
        notebook = store.createNotebook("Legacy notebook");
        page = store.createPage("Legacy title", "", notebook, 0, 0);
        REQUIRE(store.savePageContentMarkdown(page, "before"));
        store.setPageHistoryDays(page, 7);
        REQUIRE(store.savePageContentMarkdown(page, "after"));
        REQUIRE(store.capturePageHistory());
        store.savePairedDevice("legacy-peer", "Peer", "Legacy channel");
        store.updatePairedDeviceEndpoint("legacy-peer", "127.0.0.1", 48123);
        store.addUnpairedDevice("blocked-peer", "Blocked", "localhost");
        attachment(store, "legacy bytes");
        REQUIRE(QDir().mkpath(sourceAttachments + "/.extras/empty"));
        QFile binary(sourceAttachments + "/.extras/payload");
        REQUIRE(binary.open(QIODevice::WriteOnly));
        REQUIRE(binary.write(QByteArray::fromHex("000102ff000a")) == 6);
        binary.close();
        store.setLastViewedPageId(page);
        store.setStartupFixedPageId(page);
        store.setLastViewedCursor(page, 2, 8);
        store.setPageTreeExpansionState(source, {{notebook, true}});
        store.setEditorTabLayout("legacy tabs");
        store.setPageTreeSidebarWidth(287);
        walPage = store.createPage("Before WAL", "", notebook, 0, 0);
        pageCount = store.getAllPages().size();
    }
    // Keep an independent WAL writer open: copying only the main file loses this title.
    const auto writerName = QStringLiteral("legacy-migration-writer");
    auto writer = QSqlDatabase::addDatabase("QSQLITE", writerName);
    const auto cleanupWriter = qScopeGuard([&] {
        writer.close();
        writer = {};
        QSqlDatabase::removeDatabase(writerName);
    });
    writer.setDatabaseName(source);
    REQUIRE(writer.open());
    {
        QSqlQuery query(writer);
        REQUIRE(query.exec("PRAGMA journal_mode=WAL"));
        REQUIRE(query.exec("PRAGMA wal_autocheckpoint=0"));
        query.prepare("UPDATE pages SET title = 'From WAL' WHERE id = ?");
        query.addBindValue(walPage);
        REQUIRE(query.exec());
    }
    REQUIRE(QFileInfo::exists(source + "-wal"));
    QString storageId;
    {
        zinc::ui::DataStore migrated;
        REQUIRE(migrated.restoreWorkspaceSelection());
        REQUIRE_FALSE(migrated.workspaceStorageId().isEmpty());
        storageId = migrated.workspaceStorageId();
        REQUIRE(migrated.databasePath() != source);
        REQUIRE(migrated.getPage(walPage).value("title").toString() == "From WAL");
        REQUIRE(migrated.getPageContentMarkdown(page) == "after");
        REQUIRE(migrated.getAllPages().size() == pageCount);
        REQUIRE(migrated.getNotebook(notebook).value("name").toString() == "Legacy notebook");
        REQUIRE(migrated.getPageHistory(page).size() == 2);
        REQUIRE(migrated.getPairedDevices().size() == 1);
        REQUIRE(migrated.getPairedDevices()[0].toMap().value("lastSeenPort").toInt() == 48123);
        REQUIRE(migrated.getUnpairedDevices().size() == 1);
        REQUIRE(migrated.getAttachmentsForSync()[0].toMap().value("dataBase64").toString() == "bGVnYWN5IGJ5dGVz");
        REQUIRE(QFileInfo(migrated.attachmentsPath() + "/.extras/empty").isDir());
        QFile binary(migrated.attachmentsPath() + "/.extras/payload");
        REQUIRE(binary.open(QIODevice::ReadOnly));
        REQUIRE(binary.readAll() == QByteArray::fromHex("000102ff000a"));
        REQUIRE(migrated.lastViewedPageId() == page);
        REQUIRE(migrated.startupFixedPageId() == page);
        REQUIRE(migrated.lastViewedCursor().value("cursorPos").toInt() == 8);
        REQUIRE(migrated.pageTreeExpansionState("ignored").value(notebook).toBool());
        REQUIRE(migrated.editorTabLayout() == "legacy tabs");
        REQUIRE(migrated.pageTreeSidebarWidth(100) == 287);
        REQUIRE(QSettings().value("sync/workspace_devices/" + storageId + "/device_id").toString() == deviceId);
        QSettings sync(migrated.syncSettingsPath(), QSettings::IniFormat);
        REQUIRE(sync.value("sync/workspace_name").toString() == "Legacy channel");
        REQUIRE_FALSE(sync.contains("sync/device_id"));
        REQUIRE_FALSE(migrated.syncAutoSyncEnabled());
        REQUIRE(QSettings().value("appearance/theme").toString() == "dark");
        REQUIRE_FALSE(QSettings().contains("ui/last_viewed_page_id"));
        REQUIRE_FALSE(QSettings().contains("EditorTabs/layout"));
    }
    REQUIRE(QFileInfo::exists(source));
    REQUIRE(QFileInfo(sourceAttachments).isDir());
    zinc::ui::DataStore restarted;
    REQUIRE(restarted.restoreWorkspaceSelection());
    REQUIRE(restarted.workspaceStorageId() == storageId);
    REQUIRE(restarted.getAllPages().size() == pageCount);
    REQUIRE(QSettings().value("sync/workspace_devices/" + storageId + "/device_id").toString() == deviceId);
}

TEST_CASE("Older legacy schema upgrades the adopted copy and retains the original", "[workspace][legacy-migration][startup]") {
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir external;
    const bool interruptCopy = GENERATE(false, true);
    QString source, attachments, notebook, page, id;
    const auto deviceId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QSettings().setValue("sync/device_id", deviceId);
    {
        zinc::ui::DataStore legacy;
        REQUIRE(legacy.initialize());
        source = legacy.databasePath();
        attachments = legacy.attachmentsPath();
        notebook = legacy.createNotebook("Schema 23 notebook");
        page = legacy.createPage("Schema 23 note", "", notebook, 0, 0);
        REQUIRE(legacy.savePageContentMarkdown(page, "Original older note 🌸"));
        legacy.savePairedDevice("older-peer", "Older peer", "Older channel");
        legacy.updatePairedDeviceEndpoint("older-peer", "127.0.0.1", 48124);
        attachment(legacy, "older attachment");
    }
    const auto fixtureConnection = QStringLiteral("older-legacy-fixture");
    {
        auto database = QSqlDatabase::addDatabase("QSQLITE", fixtureConnection);
        database.setDatabaseName(source);
        REQUIRE(database.open());
        QSqlQuery query(database);
        // Version 23 predates page history and managed-document metadata.
        REQUIRE(query.exec("DROP TABLE trashed_pages"));
        REQUIRE(query.exec("DROP TABLE page_history_entries"));
        REQUIRE(query.exec("DROP TABLE page_history_state"));
        REQUIRE(query.exec("DROP TABLE page_history_settings"));
        REQUIRE(query.exec("DROP TABLE workspace_documents"));
        REQUIRE(query.exec("DROP TABLE workspace_document_states"));
        REQUIRE(query.exec("PRAGMA user_version = 23"));
    }
    QSqlDatabase::removeDatabase(fixtureConnection);
    const auto verifyOriginal = [&] {
        const auto connection = QStringLiteral("older-legacy-source-check");
        const auto cleanup = qScopeGuard([&] { QSqlDatabase::removeDatabase(connection); });
        {
            auto database = QSqlDatabase::addDatabase("QSQLITE", connection);
            database.setDatabaseName(source);
            database.setConnectOptions("QSQLITE_OPEN_READONLY");
            REQUIRE(database.open());
            QSqlQuery query(database);
            REQUIRE(query.exec("PRAGMA user_version"));
            REQUIRE(query.next());
            REQUIRE(query.value(0).toInt() == 23);
            REQUIRE(query.exec("SELECT content_markdown FROM pages WHERE id = '" + page + "'"));
            REQUIRE(query.next());
            REQUIRE(query.value(0).toString() == "Original older note 🌸");
            REQUIRE(query.exec("SELECT device_id FROM paired_devices"));
            REQUIRE(query.next());
            REQUIRE(query.value(0).toString() == "older-peer");
        }
    };
    const auto link = QDir(attachments).filePath("reject-link");
    if (interruptCopy) {
        QFile file(external.filePath("payload"));
        REQUIRE(file.open(QIODevice::WriteOnly));
        REQUIRE(file.write("outside") == 7);
        file.close();
        REQUIRE(QFile::link(file.fileName(), link));
        {
            zinc::ui::DataStore interrupted;
            REQUIRE_FALSE(interrupted.restoreWorkspaceSelection());
            REQUIRE_FALSE(interrupted.isReady());
        }
        verifyOriginal();
        REQUIRE(QFile::remove(link));
    }
    {
        zinc::ui::DataStore adopted;
        REQUIRE(adopted.restoreWorkspaceSelection());
        REQUIRE(adopted.schemaVersion() == zinc::ui::DataStore::kCurrentSchemaVersion);
        id = adopted.workspaceStorageId();
        REQUIRE_FALSE(id.isEmpty());
        REQUIRE(adopted.getPageContentMarkdown(page) == "Original older note 🌸");
        REQUIRE(adopted.getNotebook(notebook).value("name").toString() == "Schema 23 notebook");
        REQUIRE(adopted.getPairedDevices().size() == 1);
        REQUIRE(adopted.getPairedDevices()[0].toMap().value("lastSeenPort").toInt() == 48124);
        REQUIRE(adopted.getAttachmentsForSync()[0].toMap().value("dataBase64").toString() == "b2xkZXIgYXR0YWNobWVudA==");
        adopted.setPageHistoryDays(page, 7);
        REQUIRE(adopted.savePageContentMarkdown(page, "Adopted edit"));
        REQUIRE(adopted.capturePageHistory());
        REQUIRE(adopted.getPageHistory(page).size() == 2);
    }
    verifyOriginal();
    for (int startup = 0; startup < 2; ++startup) {
        zinc::ui::DataStore restarted;
        REQUIRE(restarted.restoreWorkspaceSelection());
        REQUIRE(restarted.workspaceStorageId() == id);
        REQUIRE(restarted.getPageContentMarkdown(page) == "Adopted edit");
        REQUIRE(restarted.getPageHistory(page).size() == 2);
        REQUIRE(restarted.getPairedDevices().size() == 1);
        REQUIRE(QSettings().value("sync/workspace_devices/" + id + "/device_id").toString() == deviceId);
    }
    verifyOriginal();
}

TEST_CASE("Legacy migration child process", "[.migration-child]") {
#ifdef Q_OS_UNIX
    const auto application = qEnvironmentVariable("ZINC_MIGRATION_TEST_APP");
    if (application.isEmpty()) SKIP("Invoked only by the migration termination regression");
    QCoreApplication::setApplicationName(application);
    const auto previousHandler = qInstallMessageHandler([](QtMsgType, const QMessageLogContext&, const QString& message) {
        if (message != "DataStore: Legacy migration " + qEnvironmentVariable("ZINC_MIGRATION_TEST_PHASE")) return;
        std::fputs("migration checkpoint reached\n", stdout);
        std::fflush(stdout);
        std::raise(SIGSTOP);
    });
    const auto restoreHandler = qScopeGuard([&] { qInstallMessageHandler(previousHandler); });
    zinc::ui::DataStore store;
    REQUIRE(store.restoreWorkspaceSelection());
#else
    SKIP("Requires POSIX process termination");
#endif
}

TEST_CASE("Killed legacy migration resumes from durable phase boundaries", "[workspace][legacy-migration][startup][migration-process]") {
#ifndef Q_OS_UNIX
    SKIP("Requires POSIX process termination");
#endif
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    const auto phase = GENERATE(QString("journal saved"), QString("staging created"), QString("snapshot copied"),
        QString("ready recorded"), QString("published"), QString("selection committed"));
    CAPTURE(phase);
    const auto deviceId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QSettings().setValue("sync/device_id", deviceId);
    QString page, source;
    int pageCount = 0;
    {
        zinc::ui::DataStore legacy;
        REQUIRE(legacy.initialize());
        source = legacy.databasePath();
        page = legacy.createPage("Survive process termination", "", "", 0, 0);
        REQUIRE(legacy.savePageContentMarkdown(page, "before"));
        legacy.setPageHistoryDays(page, 7);
        REQUIRE(legacy.savePageContentMarkdown(page, "after"));
        REQUIRE(legacy.capturePageHistory());
        legacy.savePairedDevice("killed-peer", "Peer", "Channel");
        legacy.setLastViewedPageId(page);
        attachment(legacy, "killed migration attachment");
        pageCount = legacy.getAllPages().size();
    }
    QFile original(source);
    REQUIRE(original.open(QIODevice::ReadOnly));
    const auto originalBytes = original.readAll();
    original.close();
    QProcess child;
    auto processEnvironment = QProcessEnvironment::systemEnvironment();
    processEnvironment.insert("ZINC_MIGRATION_TEST_APP", QCoreApplication::applicationName());
    processEnvironment.insert("ZINC_MIGRATION_TEST_PHASE", phase);
    processEnvironment.insert("QT_QPA_PLATFORM", "offscreen");
    child.setProcessEnvironment(processEnvironment);
    child.setProcessChannelMode(QProcess::MergedChannels);
    const auto stopChild = qScopeGuard([&] {
        if (child.state() != QProcess::NotRunning) {
            child.kill();
            child.waitForFinished(5000);
        }
    });
    child.start(QCoreApplication::applicationFilePath(), {"[.migration-child]"});
    REQUIRE(child.waitForStarted(5000));
    QByteArray output;
    QElapsedTimer deadline;
    deadline.start();
    while (!output.contains("migration checkpoint reached") && deadline.elapsed() < 10000
           && child.state() != QProcess::NotRunning) {
        child.waitForReadyRead(100);
        output += child.readAll();
    }
    INFO(output.toStdString());
    REQUIRE(output.contains("migration checkpoint reached"));
    child.kill();
    REQUIRE(child.waitForFinished(5000));
    REQUIRE(child.exitStatus() == QProcess::CrashExit);
    const auto destination = QFileInfo(stateEnvironment.statePath()).dir().filePath("Legacy Workspace");
    QString preparedId;
    for (const auto& path : {destination, destination + ".migrating"}) {
        QFile metadata(path + "/.zinc/workspace.json");
        if (metadata.open(QIODevice::ReadOnly))
            preparedId = QJsonDocument::fromJson(metadata.readAll()).object().value("storageId").toString();
    }
    QString id;
    {
        zinc::ui::DataStore resumed;
        REQUIRE(resumed.restoreWorkspaceSelection());
        id = resumed.workspaceStorageId();
        REQUIRE_FALSE(id.isEmpty());
        if (!preparedId.isEmpty()) REQUIRE(id == preparedId);
        REQUIRE(resumed.getAllPages().size() == pageCount);
        REQUIRE(resumed.getPageContentMarkdown(page) == "after");
        REQUIRE(resumed.getPageHistory(page).size() == 2);
        REQUIRE(resumed.getPairedDevices().size() == 1);
        REQUIRE(resumed.lastViewedPageId() == page);
        REQUIRE(resumed.getAttachmentsForSync()[0].toMap().value("dataBase64").toString() == "a2lsbGVkIG1pZ3JhdGlvbiBhdHRhY2htZW50");
        REQUIRE(QSettings().value("sync/workspace_devices/" + id + "/device_id").toString() == deviceId);
        REQUIRE(resumed.savePageContentMarkdown(page, "Resumed edit"));
    }
    REQUIRE(original.open(QIODevice::ReadOnly));
    REQUIRE(original.readAll() == originalBytes);
    zinc::ui::DataStore restarted;
    REQUIRE(restarted.restoreWorkspaceSelection());
    REQUIRE(restarted.workspaceStorageId() == id);
    REQUIRE(restarted.getAllPages().size() == pageCount);
    REQUIRE(restarted.getPageContentMarkdown(page) == "Resumed edit");
    REQUIRE_FALSE(QFileInfo::exists(destination + ".migrating"));
}

TEST_CASE("Interrupted legacy attachment migration retries without adopting partial data", "[workspace][legacy-migration][startup]") {
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir external;
    QString page, source, attachments;
    {
        zinc::ui::DataStore legacy;
        REQUIRE(legacy.initialize());
        page = legacy.createPage("Retain original", "", "", 0, 0);
        attachment(legacy, "partial copy");
        source = legacy.databasePath();
        attachments = legacy.attachmentsPath();
    }
    QFile payload(external.filePath("original"));
    REQUIRE(payload.open(QIODevice::WriteOnly));
    REQUIRE(payload.write("external data") == 13);
    payload.close();
    REQUIRE(QFile::link(payload.fileName(), QDir(attachments).filePath("unsafe-link")));
    const auto destination = QFileInfo(stateEnvironment.statePath()).dir().filePath("Legacy Workspace");
    {
        zinc::ui::DataStore interrupted;
        REQUIRE_FALSE(interrupted.restoreWorkspaceSelection());
        REQUIRE_FALSE(interrupted.isReady());
        REQUIRE_FALSE(QFileInfo::exists(destination));
    }
    const auto stage = destination + ".migrating";
    QFile metadata(stage + "/.zinc/workspace.json");
    REQUIRE(metadata.open(QIODevice::ReadOnly));
    const auto id = QJsonDocument::fromJson(metadata.readAll()).object().value("storageId").toString();
    metadata.close();
    QString failure;
    REQUIRE_FALSE(zinc::ui::WorkspaceDirectory::open(stage, failure));
    REQUIRE(QFile::remove(QDir(attachments).filePath("unsafe-link")));
    zinc::ui::DataStore retried;
    REQUIRE(retried.restoreWorkspaceSelection());
    REQUIRE(retried.workspaceStorageId() == id);
    REQUIRE(retried.getAttachmentsForSync()[0].toMap().value("dataBase64").toString() == "cGFydGlhbCBjb3B5");
    REQUIRE(retried.getPage(page).value("title").toString() == "Retain original");
    REQUIRE(QFileInfo::exists(source));
    REQUIRE(QFileInfo::exists(payload.fileName()));
    REQUIRE_FALSE(QFileInfo::exists(stage));
}

TEST_CASE("Published legacy migration survives failure to remember its selection", "[workspace][legacy-migration][startup]") {
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir backup;
    QString page, id;
    {
        zinc::ui::DataStore legacy;
        REQUIRE(legacy.initialize());
        page = legacy.createPage("Survive commit failure", "", "", 0, 0);
        legacy.setLastViewedPageId(page);
    }
    bool blocked = false;
    {
        zinc::ui::DataStore migrating;
        QObject::connect(&migrating, &zinc::ui::DataStore::attachmentContextChanged, &migrating, [&] {
            if (blocked || migrating.workspaceStorageId().isEmpty()) return;
            blocked = true;
            id = migrating.workspaceStorageId();
            REQUIRE(QFile::rename(stateEnvironment.statePath(), backup.filePath("state.ini")));
            REQUIRE(QDir().mkdir(stateEnvironment.statePath()));
        });
        REQUIRE_FALSE(migrating.restoreWorkspaceSelection());
        REQUIRE(blocked);
        REQUIRE_FALSE(migrating.isReady());
        REQUIRE(QSettings().value("ui/last_viewed_page_id").toString() == page);
    }
    REQUIRE(QDir().rmdir(stateEnvironment.statePath()));
    REQUIRE(QFile::rename(backup.filePath("state.ini"), stateEnvironment.statePath()));
    zinc::ui::DataStore retried;
    REQUIRE(retried.restoreWorkspaceSelection());
    REQUIRE(retried.workspaceStorageId() == id);
    REQUIRE(retried.getPage(page).value("title").toString() == "Survive commit failure");
    REQUIRE(retried.lastViewedPageId() == page);
    REQUIRE_FALSE(QSettings().contains("ui/last_viewed_page_id"));
}

TEST_CASE("Legacy UI cleanup failure retains source keys and retries after selection commits", "[workspace][legacy-migration][startup]") {
#ifdef Q_OS_WIN
    SKIP("Requires POSIX directory write permissions");
#elif defined(Q_OS_APPLE)
    SKIP("Default QSettings are written by cfprefsd, so file permissions cannot block them");
#endif
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QString page, id, settingsPath;
    const auto deviceId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    {
        zinc::ui::DataStore legacy;
        REQUIRE(legacy.initialize());
        page = legacy.createPage("Cleanup retry", "", "", 0, 0);
        legacy.setLastViewedPageId(page);
        legacy.setEditorTabLayout("retained tabs");
        legacy.savePairedDevice("cleanup-peer", "Peer", "Legacy channel");
        QSettings settings;
        settings.setValue("sync/device_id", deviceId);
        settings.sync();
        settingsPath = settings.fileName();
    }
    const auto settingsDirectory = QFileInfo(settingsPath).absolutePath();
    const auto filePermissions = QFileInfo(settingsPath).permissions();
    const auto directoryPermissions = QFileInfo(settingsDirectory).permissions();
    bool blocked = false;
    const auto restoreSettings = qScopeGuard([&] {
        if (blocked) {
            QFile::setPermissions(settingsDirectory, directoryPermissions);
            QFile::setPermissions(settingsPath, filePermissions);
        }
    });
    QSettings legacySettings;
    {
        zinc::ui::DataStore migrated;
        QObject::connect(&migrated, &zinc::ui::DataStore::attachmentContextChanged, &migrated, [&] {
            if (blocked || migrated.workspaceStorageId().isEmpty()) return;
            id = migrated.workspaceStorageId();
            blocked = true;
            REQUIRE(QFile::setPermissions(settingsPath, QFileDevice::ReadOwner));
            REQUIRE(QFile::setPermissions(settingsDirectory, QFileDevice::ReadOwner | QFileDevice::ExeOwner));
            REQUIRE_FALSE(QSettings().isWritable());
        });
        QSignalSpy errors(&migrated, &zinc::ui::DataStore::error);
        REQUIRE(migrated.restoreWorkspaceSelection());
        REQUIRE(blocked);
        REQUIRE(migrated.isReady());
        REQUIRE(errors.count() > 0);
        QSettings state(stateEnvironment.statePath(), QSettings::IniFormat);
        REQUIRE(state.value("Application/workspaceSelection").toMap().value("path").toString()
            == migrated.workspaceFolder().toLocalFile());
        REQUIRE(migrated.lastViewedPageId() == page);
        REQUIRE(migrated.editorTabLayout() == "retained tabs");
        REQUIRE(migrated.getPairedDevices().size() == 1);
        REQUIRE(legacySettings.value("ui/last_viewed_page_id").toString() == page);
        REQUIRE(legacySettings.value("EditorTabs/layout").toString() == "retained tabs");
        REQUIRE(migrated.savePageContentMarkdown(page, "adopted edit"));
    }
    REQUIRE(QFile::setPermissions(settingsDirectory, directoryPermissions));
    REQUIRE(QFile::setPermissions(settingsPath, filePermissions));
    blocked = false;
    zinc::ui::DataStore restarted;
    REQUIRE(restarted.restoreWorkspaceSelection());
    REQUIRE(restarted.workspaceStorageId() == id);
    REQUIRE(restarted.getPageContentMarkdown(page) == "adopted edit");
    REQUIRE(restarted.lastViewedPageId() == page);
    REQUIRE(restarted.editorTabLayout() == "retained tabs");
    REQUIRE(restarted.getPairedDevices().size() == 1);
    REQUIRE(QSettings().value("sync/workspace_devices/" + id + "/device_id").toString() == deviceId);
    REQUIRE_FALSE(QSettings().contains("ui/last_viewed_page_id"));
    REQUIRE_FALSE(QSettings().contains("EditorTabs/layout"));
}

TEST_CASE("A prepared legacy snapshot resumes publication without importing it twice", "[workspace][legacy-migration][startup]") {
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QString page, id, destination;
    int count = 0;
    {
        zinc::ui::DataStore legacy;
        REQUIRE(legacy.initialize());
        page = legacy.createPage("Prepared once", "", "", 0, 0);
        count = legacy.getAllPages().size();
    }
    {
        zinc::ui::DataStore migrated;
        REQUIRE(migrated.restoreWorkspaceSelection());
        id = migrated.workspaceStorageId();
        destination = migrated.workspaceFolder().toLocalFile();
    }
    // Recreate interruption after the ready journal, before the atomic directory rename.
    REQUIRE(QDir().rename(destination, destination + ".migrating"));
    QSettings state(stateEnvironment.statePath(), QSettings::IniFormat);
    state.remove("Application/workspaceSelection");
    state.sync();
    zinc::ui::DataStore resumed;
    REQUIRE(resumed.restoreWorkspaceSelection());
    REQUIRE(resumed.workspaceStorageId() == id);
    REQUIRE(resumed.getAllPages().size() == count);
    REQUIRE(resumed.getPage(page).value("title").toString() == "Prepared once");
    REQUIRE_FALSE(QFileInfo::exists(destination + ".migrating"));
}

TEST_CASE("Legacy migration refuses destination collisions and invalid journals", "[workspace][legacy-migration][startup]") {
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QString source;
    {
        zinc::ui::DataStore legacy;
        REQUIRE(legacy.initialize());
        legacy.createPage("Preserve original", "", "", 0, 0);
        source = legacy.databasePath();
    }
    const auto root = QFileInfo(stateEnvironment.statePath()).dir();
    const auto scenario = GENERATE(0, 1, 2);
    QString protectedPath;
    if (scenario == 0) {
        protectedPath = root.filePath("Legacy Workspace");
        REQUIRE(QDir().mkpath(protectedPath));
        QFile unrelated(protectedPath + "/keep");
        REQUIRE(unrelated.open(QIODevice::WriteOnly));
        REQUIRE(unrelated.write("unrelated") == 9);
    } else if (scenario == 1) {
        protectedPath = root.filePath("legacy-workspace-migration.json");
        QFile journal(protectedPath);
        REQUIRE(journal.open(QIODevice::WriteOnly));
        REQUIRE(journal.write("invalid migration journal") == 25);
    } else {
        auto database = QSqlDatabase::addDatabase("QSQLITE", "legacy-future-schema");
        database.setDatabaseName(source);
        REQUIRE(database.open());
        {
            QSqlQuery query(database);
            REQUIRE(query.exec("PRAGMA user_version = 999"));
        }
        database.close();
        database = {};
        QSqlDatabase::removeDatabase("legacy-future-schema");
    }
    zinc::ui::DataStore refused;
    REQUIRE_FALSE(refused.restoreWorkspaceSelection());
    REQUIRE_FALSE(refused.isReady());
    REQUIRE(QFileInfo::exists(source));
    if (!protectedPath.isEmpty()) REQUIRE(QFileInfo::exists(protectedPath));
    QSettings state(stateEnvironment.statePath(), QSettings::IniFormat);
    REQUIRE_FALSE(state.contains("Application/workspaceSelection"));
}

TEST_CASE("Fresh compatibility startup migrates its legacy store on the next launch", "[workspace][startup]") {
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QString page;
    {
        zinc::ui::DataStore store;
        REQUIRE(store.restoreWorkspaceSelection());
        REQUIRE(store.workspaceStorageId().isEmpty());
        page = store.createPage("Legacy note", "", "", 0, 0);
        REQUIRE_FALSE(page.isEmpty());
        REQUIRE_FALSE(store.rememberWorkspaceSelection());
    }
    zinc::ui::DataStore reopened;
    REQUIRE(reopened.restoreWorkspaceSelection());
    REQUIRE(reopened.getPage(page).value("title").toString() == "Legacy note");
    REQUIRE_FALSE(reopened.workspaceStorageId().isEmpty());
}

TEST_CASE("Unavailable startup state does not silently open the legacy database", "[workspace][startup]") {
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    REQUIRE(QDir().mkpath(stateEnvironment.statePath()));
    zinc::ui::DataStore store;
    REQUIRE_FALSE(store.restoreWorkspaceSelection());
    REQUIRE_FALSE(store.initialize());
    REQUIRE(store.databasePath().isEmpty());
    REQUIRE_FALSE(QFileInfo::exists(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/zinc.db"));
}

TEST_CASE("Page tree startup preserves empty and explicitly closed workspaces", "[workspace][qml][startup]") {
    const bool closed = GENERATE(false, true);
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir directory;
    {
        zinc::ui::DataStore store;
        REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(directory.path())));
        if (closed) REQUIRE(store.closeDatabase());
        REQUIRE(store.rememberWorkspaceSelection());
    }
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    REQUIRE(store->restoreWorkspaceSelection());
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport zinc\nPageTree { width: 480; height: 640 }",
                      QUrl("qrc:/qt/qml/zinc/tests/WorkspaceStartupTree.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> tree(component.create());
    REQUIRE(tree);
    REQUIRE(ownPages(*store).isEmpty());
    REQUIRE(store->isReady() == !closed);
    if (closed) {
        REQUIRE_FALSE(store->initialize());
        REQUIRE(store->databasePath().isEmpty());
    } else {
        REQUIRE(store->databasePath() == directory.filePath(".zinc/zinc.db"));
    }
}

TEST_CASE("Workspace switch and close commit their restart selection", "[workspace][workspace-commit]") {
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir a, b;
    {
        zinc::ui::DataStore store;
        REQUIRE(store.openAndRememberWorkspace(QUrl::fromLocalFile(a.path())));
        REQUIRE(store.openAndRememberWorkspace(QUrl::fromLocalFile(b.path())));
    }
    {
        zinc::ui::DataStore store;
        REQUIRE(store.restoreWorkspaceSelection());
        REQUIRE(store.databasePath() == b.filePath(".zinc/zinc.db"));
        REQUIRE(store.closeAndRememberWorkspace());
    }
    zinc::ui::DataStore closed;
    REQUIRE(closed.restoreWorkspaceSelection());
    REQUIRE_FALSE(closed.initialize());
}

TEST_CASE("Failed selection commit retains a usable locked old workspace", "[workspace][workspace-commit]") {
    const bool closing = GENERATE(false, true);
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir a, b, backup;
    QString page;
    {
        zinc::ui::DataStore store;
        REQUIRE(store.openAndRememberWorkspace(QUrl::fromLocalFile(a.path())));
        page = store.createPage("Keep old session", "", "", 0, 0);
        REQUIRE(QFile::rename(stateEnvironment.statePath(), backup.filePath("state.ini")));
        REQUIRE(QDir().mkdir(stateEnvironment.statePath()));
        bool oldLockRetained = true;
        QObject::connect(&store, &zinc::ui::DataStore::databasePathChanged, &store, [&] {
            QString error;
            auto competing = zinc::ui::WorkspaceDirectory::open(a.path(), error);
            if (competing) oldLockRetained = false;
        });
        REQUIRE_FALSE((closing ? store.closeAndRememberWorkspace()
                               : store.openAndRememberWorkspace(QUrl::fromLocalFile(b.path()))));
        REQUIRE(oldLockRetained);
        REQUIRE(store.isReady());
        REQUIRE(store.databasePath() == a.filePath(".zinc/zinc.db"));
        REQUIRE(store.getPage(page).value("title").toString() == "Keep old session");
        REQUIRE(store.savePageContentMarkdown(page, "Still writable"));
        REQUIRE(QDir().rmdir(stateEnvironment.statePath()));
        REQUIRE(QFile::rename(backup.filePath("state.ini"), stateEnvironment.statePath()));
        if (!closing) {
            QString error;
            auto candidate = zinc::ui::WorkspaceDirectory::open(b.path(), error);
            REQUIRE(candidate);
        }
    }
    zinc::ui::DataStore restarted;
    REQUIRE(restarted.restoreWorkspaceSelection());
    REQUIRE(restarted.databasePath() == a.filePath(".zinc/zinc.db"));
    REQUIRE(restarted.getPageContentMarkdown(page) == "Still writable");
}

TEST_CASE("Remembered close preserves legacy compatibility data", "[workspace][workspace-commit]") {
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QString legacyPath;
    {
        zinc::ui::DataStore store;
        REQUIRE(store.initialize());
        legacyPath = store.databasePath();
        REQUIRE(store.closeAndRememberWorkspace());
        REQUIRE_FALSE(store.initialize());
    }
    REQUIRE(QFileInfo::exists(legacyPath));
    zinc::ui::DataStore restarted;
    REQUIRE(restarted.restoreWorkspaceSelection());
    REQUIRE_FALSE(restarted.initialize());
}

TEST_CASE("Remembered close cannot override environment-controlled storage", "[workspace][workspace-commit]") {
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir directory;
    qputenv("ZINC_DB_PATH", directory.filePath("compatibility.db").toUtf8());
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE_FALSE(store.closeAndRememberWorkspace());
    REQUIRE(store.isReady());
    REQUIRE(store.databasePath() == directory.filePath("compatibility.db"));
}

TEST_CASE("History failure does not commit workspace replacement or close", "[workspace][workspace-commit][page-history]") {
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir a, b;
    QString page;
    {
        zinc::ui::DataStore store;
        REQUIRE(store.openAndRememberWorkspace(QUrl::fromLocalFile(a.path())));
        page = store.createPage("Pending history", "", "", 0, 0);
        REQUIRE(store.savePageContentMarkdown(page, "before"));
        store.setPageHistoryDays(page, 7);
        REQUIRE(store.savePageContentMarkdown(page, "pending revision"));
        execute("CREATE TRIGGER fail_history BEFORE INSERT ON page_history_entries BEGIN SELECT RAISE(FAIL, 'test failure'); END");
        REQUIRE_FALSE(store.closeAndRememberWorkspace());
        REQUIRE_FALSE(store.openAndRememberWorkspace(QUrl::fromLocalFile(b.path())));
        REQUIRE(store.isReady());
        REQUIRE(store.databasePath() == a.filePath(".zinc/zinc.db"));
        execute("DROP TRIGGER fail_history");
    }
    zinc::ui::DataStore restarted;
    REQUIRE(restarted.restoreWorkspaceSelection());
    REQUIRE(restarted.databasePath() == a.filePath(".zinc/zinc.db"));
    REQUIRE(restarted.getPageContentMarkdown(page) == "pending revision");
    REQUIRE(restarted.getPageHistory(page).size() == 2);
}

TEST_CASE("Prepared local links recover without touching targets or unrelated paths", "[workspace][workspace-links][workspace-link-recovery]") {
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir workspace, source;
    const auto phase = GENERATE(QString("missing"), QString("linked"), QString("broken"),
        QString("replacement"), QString("redirected"));
    CAPTURE(phase);
    const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const auto target = source.filePath("original.txt");
    QFile original(target);
    REQUIRE(original.open(QIODevice::WriteOnly));
    REQUIRE(original.write("original") == 8);
    original.close();
    {
        zinc::ui::DataStore store;
        REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(workspace.path())));
    }
    const auto metadataPath = workspace.filePath(".zinc/local/link-" + id + ".json");
    QFile metadata(metadataPath);
    REQUIRE(metadata.open(QIODevice::WriteOnly));
    metadata.write(QJsonDocument(QJsonObject{{"state", "prepared"}, {"name", "original.txt"},
        {"target", target}, {"isDirectory", false}}).toJson());
    metadata.close();
    const auto link = workspace.filePath("links/" + id);
    if (phase == "linked" || phase == "broken") REQUIRE(QFile::link(target, link));
    if (phase == "broken") REQUIRE(QFile::remove(target));
    if (phase == "replacement") REQUIRE(QDir().mkdir(link));
    if (phase == "redirected") REQUIRE(QFile::link(source.path(), link));
    // A UUID filename alone does not prove ownership; retain unknown links and files.
    const auto unknown = workspace.filePath("links/" + QUuid::createUuid().toString(QUuid::WithoutBraces));
    REQUIRE(QFile::link(source.path(), unknown));
    const auto ordinary = workspace.filePath("links/user-file");
    QFile userFile(ordinary);
    REQUIRE(userFile.open(QIODevice::WriteOnly));
    userFile.write("keep");
    userFile.close();
    for (int attempt = 0; attempt < 2; ++attempt) {
        zinc::ui::DataStore reopened;
        REQUIRE(reopened.openWorkspaceDirectory(QUrl::fromLocalFile(workspace.path())));
        const auto links = reopened.localLinks();
        if (phase == "missing") {
            REQUIRE(links.isEmpty());
            REQUIRE_FALSE(QFileInfo::exists(metadataPath));
        } else {
            REQUIRE(links.size() == 1);
            REQUIRE(links.first().toMap().value("available").toBool() == (phase == "linked"));
            REQUIRE(metadata.open(QIODevice::ReadOnly));
            const auto record = QJsonDocument::fromJson(metadata.readAll()).object();
            metadata.close();
            REQUIRE(record.value("state").toString() == ((phase == "linked" || phase == "broken") ? "ready" : "prepared"));
            if (phase == "replacement") REQUIRE(QFileInfo(link).isDir());
            else REQUIRE(QFileInfo(link).isSymLink());
        }
        REQUIRE(QFileInfo(unknown).isSymLink());
        REQUIRE(QFileInfo(ordinary).isFile());
        REQUIRE(QFileInfo(target).exists() == (phase != "broken"));
        REQUIRE(reopened.workspaceDocuments().isEmpty());
    }
}

TEST_CASE("Local link creation child", "[.local-link-child]") {
#if defined(Q_OS_UNIX) && !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS)
    const auto workspace = qEnvironmentVariable("ZINC_LINK_TEST_WORKSPACE");
    if (workspace.isEmpty()) SKIP("Invoked only by the link termination regression");
    WorkspaceEnvironment environment;
    QCoreApplication::setApplicationName(qEnvironmentVariable("ZINC_LINK_TEST_APP"));
    const auto previous = qInstallMessageHandler([](QtMsgType, const QMessageLogContext&, const QString& message) {
        if (message != "DataStore: Local link " + qEnvironmentVariable("ZINC_LINK_TEST_PHASE")) return;
        std::fputs("link checkpoint reached\n", stdout);
        std::fflush(stdout);
        std::raise(SIGSTOP);
    });
    const auto restore = qScopeGuard([&] { qInstallMessageHandler(previous); });
    zinc::ui::DataStore store;
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(workspace)));
    REQUIRE_FALSE(store.createLocalLink(QUrl::fromLocalFile(qEnvironmentVariable("ZINC_LINK_TEST_TARGET"))).isEmpty());
#else
    SKIP("Requires supported POSIX symbolic links and process termination");
#endif
}

TEST_CASE("Killed local link creation recovers each durable boundary", "[workspace][workspace-links][workspace-link-recovery]") {
#if defined(Q_OS_UNIX) && !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS)
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir workspace, source;
    const auto phase = GENERATE(QString("metadata prepared"), QString("created"), QString("registration committed"));
    CAPTURE(phase);
    const auto target = source.filePath("original.txt");
    QFile original(target);
    REQUIRE(original.open(QIODevice::WriteOnly));
    REQUIRE(original.write("survive termination") == 19);
    original.close();
    QProcess child;
    auto processEnvironment = QProcessEnvironment::systemEnvironment();
    processEnvironment.insert("ZINC_LINK_TEST_APP", QCoreApplication::applicationName());
    processEnvironment.insert("ZINC_LINK_TEST_WORKSPACE", workspace.path());
    processEnvironment.insert("ZINC_LINK_TEST_TARGET", target);
    processEnvironment.insert("ZINC_LINK_TEST_PHASE", phase);
    processEnvironment.insert("QT_QPA_PLATFORM", "offscreen");
    child.setProcessEnvironment(processEnvironment);
    child.setProcessChannelMode(QProcess::MergedChannels);
    const auto stop = qScopeGuard([&] {
        if (child.state() != QProcess::NotRunning) { child.kill(); child.waitForFinished(5000); }
    });
    child.start(QCoreApplication::applicationFilePath(), {"[.local-link-child]"});
    REQUIRE(child.waitForStarted(5000));
    QByteArray output;
    QElapsedTimer deadline;
    deadline.start();
    while (!output.contains("link checkpoint reached") && deadline.elapsed() < 10000 && child.state() != QProcess::NotRunning) {
        child.waitForReadyRead(100);
        output += child.readAll();
    }
    INFO(output.toStdString());
    REQUIRE(output.contains("link checkpoint reached"));
    child.kill();
    REQUIRE(child.waitForFinished(5000));
    REQUIRE(child.exitStatus() == QProcess::CrashExit);
    QString id;
    for (int attempt = 0; attempt < 2; ++attempt) {
        zinc::ui::DataStore reopened;
        REQUIRE(reopened.openWorkspaceDirectory(QUrl::fromLocalFile(workspace.path())));
        const auto links = reopened.localLinks();
        if (phase == "metadata prepared") {
            REQUIRE(links.isEmpty());
            REQUIRE(QDir(workspace.filePath("links")).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty());
        } else {
            REQUIRE(links.size() == 1);
            const auto entry = links.first().toMap();
            REQUIRE(entry.value("available").toBool());
            if (id.isEmpty()) id = entry.value("linkId").toString();
            REQUIRE(entry.value("linkId").toString() == id);
            REQUIRE(QFileInfo(workspace.filePath("links/" + id)).isSymLink());
        }
        REQUIRE(original.open(QIODevice::ReadOnly));
        REQUIRE(original.readAll() == "survive termination");
        original.close();
    }
#else
    SKIP("Requires supported POSIX symbolic links and process termination");
#endif
}

TEST_CASE("Local links preserve targets and stay outside managed documents", "[workspace][workspace-links]") {
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir a, b, source;
    const auto target = source.filePath("original.txt");
    QFile file(target);
    REQUIRE(file.open(QIODevice::WriteOnly));
    REQUIRE(file.write("original bytes") == 14);
    file.close();
    zinc::ui::DataStore store;
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(a.path())));
#if defined(Q_OS_WIN) || defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    REQUIRE_FALSE(store.localLinkCapabilityError().isEmpty());
    REQUIRE(store.createLocalLink(QUrl::fromLocalFile(target)).isEmpty());
#else
    REQUIRE(store.localLinkCapabilityError().isEmpty());
    const auto id = store.createLocalLink(QUrl::fromLocalFile(target));
    REQUIRE_FALSE(id.isEmpty());
    REQUIRE(QFileInfo(a.filePath("links/" + id)).isSymLink());
    WorkspaceFileHandler handler;
    QDesktopServices::setUrlHandler("file", &handler, "open");
    const auto resetHandler = qScopeGuard([] { QDesktopServices::unsetUrlHandler("file"); });
    REQUIRE(store.openLocalLink(id));
    REQUIRE(handler.opened == QUrl::fromLocalFile(target));
    REQUIRE(store.workspaceDocuments().isEmpty());
    REQUIRE(store.localLinks().size() == 1);
    REQUIRE(store.localLinks().first().toMap().value("available").toBool());
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(b.path())));
    REQUIRE(store.localLinks().isEmpty());
    REQUIRE_FALSE(store.removeLocalLink(id));
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(a.path())));
    REQUIRE(store.localLinks().size() == 1);
    REQUIRE(QFile::remove(target));
    REQUIRE_FALSE(store.localLinks().first().toMap().value("available").toBool());
    REQUIRE_FALSE(store.openLocalLink(id));
    REQUIRE(store.removeLocalLink(id));
    REQUIRE(store.localLinks().isEmpty());
    REQUIRE_FALSE(QFileInfo(a.filePath("links/" + id)).isSymLink());
    REQUIRE(file.open(QIODevice::WriteOnly));
    file.write("keep");
    file.close();
    const auto replacement = store.createLocalLink(QUrl::fromLocalFile(target));
    REQUIRE_FALSE(replacement.isEmpty());
    REQUIRE(store.removeLocalLink(replacement));
    REQUIRE(QFileInfo::exists(target));
    REQUIRE(store.createLocalLink(QUrl::fromLocalFile(a.path())).isEmpty());
    REQUIRE_FALSE(store.removeLocalLink("../original.txt"));
    REQUIRE(QDir().mkdir(source.filePath("folder")));
    const auto folderId = store.createLocalLink(QUrl::fromLocalFile(source.filePath("folder")));
    REQUIRE_FALSE(folderId.isEmpty());
    REQUIRE(store.localLinks().first().toMap().value("isDirectory").toBool());
    REQUIRE(store.openLocalLink(folderId));
    REQUIRE(handler.opened == QUrl::fromLocalFile(source.filePath("folder")));
    // An unrelated replacement at the link location must never be deleted.
    REQUIRE(QFile::remove(a.filePath("links/" + folderId)));
    REQUIRE(QDir().mkdir(a.filePath("links/" + folderId)));
    REQUIRE_FALSE(store.removeLocalLink(folderId));
    REQUIRE(QFileInfo(source.filePath("folder")).isDir());
    REQUIRE(QFileInfo(a.filePath("links/" + folderId)).isDir());
    REQUIRE_FALSE(store.localLinks().first().toMap().value("available").toBool());
#endif
}

#include "test_datastore_workspace.moc"

TEST_CASE("Database size counts the database and its SQLite sidecar files", "[workspace][datastore][database-size]") {
    WorkspaceEnvironment environment;
    QTemporaryDir temporary;
    zinc::ui::DataStore store;
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(temporary.path())));
    store.createPage("Sized", "", "", 0, 0);
    const auto path = store.databasePath();
    const auto expected = [&] {
        qint64 total = 0;
        for (const auto* suffix : {"", "-wal", "-shm", "-journal"}) total += QFileInfo(path + suffix).size();
        return total;
    };
    REQUIRE(store.databaseSizeBytes() > 0);
    REQUIRE(store.databaseSizeBytes() == expected());
}

TEST_CASE("Data settings show the database size on disk", "[workspace][qml][database-size]") {
    WorkspaceEnvironment environment;
    QTemporaryDir temporary;
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    REQUIRE(store->openWorkspaceDirectory(QUrl::fromLocalFile(temporary.path())));
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport zinc\nDataSettingsPage { width: 600; height: 800 }",
                      QUrl("qrc:/qt/qml/zinc/tests/DatabaseSizeSettings.qml"));
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> settings(component.create());
    REQUIRE(settings);
    auto* label = settings->findChild<QObject*>("databaseSizeLabel");
    REQUIRE(label);
    REQUIRE(settings->property("databaseSizeBytes").toLongLong() == store->databaseSizeBytes());
    const auto formatted = QLocale().formattedDataSize(store->databaseSizeBytes());
    REQUIRE(label->property("text").toString().contains(formatted));

    store->createPage("Grow", "", "", 0, 0);
    REQUIRE(QMetaObject::invokeMethod(settings.get(), "refreshDatabaseSize"));
    REQUIRE(settings->property("databaseSizeBytes").toLongLong() == store->databaseSizeBytes());
}

TEST_CASE("Main shell: the Zinc menu carries an Extensions submenu that opens its settings",
          "[extension-commands][menu][workspace-shell]") {
    zinc::ui::registerQmlTypes();
    LocalStateEnvironment stateEnvironment;
    WorkspaceEnvironment environment;
    QTemporaryDir a;
    QQmlEngine engine;
    engine.rootContext()->setContextProperty("gammaRaySafeMode", true);
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    REQUIRE(store->openAndRememberWorkspace(QUrl::fromLocalFile(a.path())));
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport zinc\nMain {}", QUrl());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> window(component.create());
    REQUIRE(window);
    auto* menu = window->findChild<QObject*>("zincExtensionsMenu");
    REQUIRE(menu);
    CHECK(menu->property("title").toString() == "Extensions");
    CHECK(window->findChild<QObject*>("extensionsManageItem")->property("text").toString()
          == "Manage Extensions…");
    // Without an active editor target a menu run does nothing.
    QVariant ran;
    REQUIRE(QMetaObject::invokeMethod(window.get(), "runExtensionMenuCommand", Q_RETURN_ARG(QVariant, ran),
                                      Q_ARG(QVariant, "org.example.missing"), Q_ARG(QVariant, "x")));
    CHECK_FALSE(ran.toBool());
    REQUIRE(QMetaObject::invokeMethod(window.get(), "openExtensionsSettings"));
    auto* settings = window->findChild<QObject*>("settingsDialogLoader");
    REQUIRE(settings);
    CHECK(settings->property("item").value<QObject*>() != nullptr);
}
