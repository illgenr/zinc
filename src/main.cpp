#include <QDesktopServices>
#include <QGuiApplication>
#include <QSysInfo>
#include <QCommandLineParser>
#include <QIcon>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QProcessEnvironment>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQmlError>
#include <QStyleHints>
#include <QQuickStyle>
#include <QTextStream>
#include <QWindow>

#include "ui/logging.hpp"
#include "ui/process_signals.hpp"
#include "ui/qml_types.hpp"
#include "ui/AttachmentAsyncImageProvider.hpp"
#include "ui/DataStore.hpp"
#include "ui/FontUtils.hpp"
#include "ui/LocaleManager.hpp"
#include "ui/SingleInstance.hpp"
#include "ui/WindowManager.hpp"
#include "ui/cli/list_tree.hpp"
#include "ui/cli/note.hpp"
#include "ui/cli/mutations.hpp"
#include "ui/application/ApiCommand.hpp"
#include "ui/application/ApplicationApiHost.hpp"
#include "ui/application/LegacyRemote.hpp"
#include <QCoreApplication>
#include "crypto/keys.hpp"

#ifndef ZINC_APP_VERSION
#define ZINC_APP_VERSION "0.0.0"
#endif

namespace {
bool isGammaRayEnvironmentPresent() {
    const auto env = QProcessEnvironment::systemEnvironment();
    const auto keys = env.keys();
    for (const auto& key : keys) {
        if (key.startsWith(QStringLiteral("GAMMARAY_"), Qt::CaseInsensitive)) {
            return true;
        }
    }
    return false;
}
} // namespace

int main(int argc, char *argv[])
{
    zinc::ui::install_process_signal_handlers();

    // `zinc api` needs no display: it runs on a core application, before any GUI platform plugin loads.
    QStringList rawArguments;
    for (int i = 1; i < argc; ++i) rawArguments << QString::fromLocal8Bit(argv[i]);
    if (zinc::ui::is_api_invocation(rawArguments)) {
        QCoreApplication coreApp(argc, argv);
        QCoreApplication::setApplicationName("Zinc");
        QCoreApplication::setApplicationVersion(QStringLiteral(ZINC_APP_VERSION));
        QCoreApplication::setOrganizationName("Zinc");
        QCoreApplication::setOrganizationDomain("zinc.local");
        return zinc::ui::run_api_command(coreApp.arguments().mid(1));
    }

    QGuiApplication app(argc, argv);
    zinc::ui::DataStore::setExternalUrlOpener([](const QUrl& url) { return QDesktopServices::openUrl(url); });
    app.styleHints()->setCursorFlashTime(500);

    // Set application metadata
    app.setApplicationName("Zinc");
    app.setApplicationVersion(QStringLiteral(ZINC_APP_VERSION));
    app.setOrganizationName("Zinc");
    app.setOrganizationDomain("zinc.local");
    app.setWindowIcon(QIcon(QStringLiteral(":/qt/qml/zinc/src/assets/icon.png")));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Zinc Notes"));
    parser.addHelpOption();
    parser.addVersionOption();

    const QCommandLineOption dbPathOption(
        QStringList{QStringLiteral("db")},
        QStringLiteral("Override database path (sets ZINC_DB_PATH for this run)."),
        QStringLiteral("path"));
    parser.addOption(dbPathOption);

    const QCommandLineOption includeIdsOption(
        QStringList{QStringLiteral("ids")},
        QStringLiteral("Include IDs in CLI output."));
    parser.addOption(includeIdsOption);

    const QCommandLineOption jsonOption(
        QStringList{QStringLiteral("json")},
        QStringLiteral("Output JSON (for commands that support it)."));
    parser.addOption(jsonOption);

    const QCommandLineOption noteIdOption(
        QStringList{QStringLiteral("id")},
        QStringLiteral("Page ID for 'note' command."),
        QStringLiteral("pageId"));
    parser.addOption(noteIdOption);

    const QCommandLineOption noteNameOption(
        QStringList{QStringLiteral("name")},
        QStringLiteral("Page title for 'note' command (exact match)."),
        QStringLiteral("title"));
    parser.addOption(noteNameOption);

    const QCommandLineOption noteHtmlOption(
        QStringList{QStringLiteral("html")},
        QStringLiteral("Render note output as HTML (default is markdown)."));
    parser.addOption(noteHtmlOption);

    const QCommandLineOption pageTitleOption(
        QStringList{QStringLiteral("title")},
        QStringLiteral("Page title for 'page-create' command."),
        QStringLiteral("title"));
    parser.addOption(pageTitleOption);

    const QCommandLineOption pageNotebookOption(
        QStringList{QStringLiteral("notebook")},
        QStringLiteral("Notebook id for 'page-create' command."),
        QStringLiteral("notebookId"));
    parser.addOption(pageNotebookOption);

    const QCommandLineOption pageParentOption(
        QStringList{QStringLiteral("parent")},
        QStringLiteral("Parent page id for 'page-create' command."),
        QStringLiteral("pageId"));
    parser.addOption(pageParentOption);

    const QCommandLineOption pageLooseOption(
        QStringList{QStringLiteral("loose")},
        QStringLiteral("Create page as a loose note (not in a notebook)."));
    parser.addOption(pageLooseOption);

    const QCommandLineOption deletePagesOption(
        QStringList{QStringLiteral("delete-pages")},
        QStringLiteral("For notebook deletion: also delete pages and tombstone them."));
    parser.addOption(deletePagesOption);

    const QCommandLineOption debugAttachmentsOption(
        QStringList{QStringLiteral("debug-attachments")},
        QStringLiteral("Enable attachment debug logging (also sets ZINC_DEBUG_ATTACHMENTS=1)."));
    parser.addOption(debugAttachmentsOption);

    const QCommandLineOption debugSyncOption(
        QStringList{QStringLiteral("debug-sync")},
        QStringLiteral("Enable sync debug logging (also sets ZINC_DEBUG_SYNC=1)."));
    parser.addOption(debugSyncOption);

    const QCommandLineOption debugUiOption(
        QStringList{QStringLiteral("debug-ui")},
        QStringLiteral("Enable UI debug logging (also sets ZINC_DEBUG_UI=1)."));
    parser.addOption(debugUiOption);

    const QCommandLineOption debugSearchUiOption(
        QStringList{QStringLiteral("debug-search-ui")},
        QStringLiteral("Enable search UI debug logging (also sets ZINC_DEBUG_SEARCH_UI=1)."));
    parser.addOption(debugSearchUiOption);

    const QCommandLineOption debugSyncUiOption(
        QStringList{QStringLiteral("debug-sync-ui")},
        QStringLiteral("Enable sync UI debug logging (also sets ZINC_DEBUG_SYNC_UI=1)."));
    parser.addOption(debugSyncUiOption);

    const QCommandLineOption debugWindowGeometryOption(
        QStringList{QStringLiteral("debug-window-geometry")},
        QStringLiteral("Enable window geometry debug logging (also sets ZINC_DEBUG_WINDOW_GEOMETRY=1)."));
    parser.addOption(debugWindowGeometryOption);

    const QCommandLineOption debugKanbanOption(
        QStringList{QStringLiteral("debug-kanban")},
        QStringLiteral("Enable kanban block debug logging."));
    parser.addOption(debugKanbanOption);

    const QCommandLineOption debugNetworkApiOption(
        QStringList{QStringLiteral("debug-network-api")},
        QStringLiteral("Enable network API call debug logging (also sets ZINC_DEBUG_NETWORK_API=1)."));
    parser.addOption(debugNetworkApiOption);

    parser.addPositionalArgument(QStringLiteral("command"),
                                 QStringLiteral("Command to run (e.g. 'list')."));
    const QCommandLineOption workspacePreviewOption(QStringLiteral("workspace-preview"),
        QStringLiteral("Open the isolated local workspace preview (no network sync)."));
    parser.addOption(workspacePreviewOption);
    parser.addOption(QCommandLineOption(QStringLiteral("no-sync"),
        QStringLiteral("Disable automatic network sync and pairing discovery.")));
    parser.process(app);
    const bool workspacePreview = parser.isSet(workspacePreviewOption);
    if (workspacePreview) app.setApplicationName("Zinc Workspace Preview");

    if (parser.isSet(dbPathOption)) {
        qputenv("ZINC_DB_PATH", parser.value(dbPathOption).toUtf8());
    }

    const bool debugAttachments =
        parser.isSet(debugAttachmentsOption) || qEnvironmentVariableIsSet("ZINC_DEBUG_ATTACHMENTS");
    const bool debugSync =
        parser.isSet(debugSyncOption) || qEnvironmentVariableIsSet("ZINC_DEBUG_SYNC");
    const bool debugUi =
        parser.isSet(debugUiOption) || qEnvironmentVariableIsSet("ZINC_DEBUG_UI");
    const bool debugSearchUi =
        parser.isSet(debugSearchUiOption) || qEnvironmentVariableIsSet("ZINC_DEBUG_SEARCH_UI");
    const bool debugSyncUi =
        parser.isSet(debugSyncUiOption) || qEnvironmentVariableIsSet("ZINC_DEBUG_SYNC_UI");
    const bool debugWindowGeometry =
        parser.isSet(debugWindowGeometryOption) || qEnvironmentVariableIsSet("ZINC_DEBUG_WINDOW_GEOMETRY");
    const bool debugKanban =
        parser.isSet(debugKanbanOption) || qEnvironmentVariableIsSet("ZINC_DEBUG_KANBAN");
    const bool debugNetworkApi =
        parser.isSet(debugNetworkApiOption) || qEnvironmentVariableIsSet("ZINC_DEBUG_NETWORK_API");

    if (debugAttachments) {
        qputenv("ZINC_DEBUG_ATTACHMENTS", "1");
        QLoggingCategory::setFilterRules(QStringLiteral("zinc.attachments.debug=true\n"));
    }
    if (debugSync) {
        qputenv("ZINC_DEBUG_SYNC", "1");
    }
    if (debugUi) {
        qputenv("ZINC_DEBUG_UI", "1");
    }
    if (debugSearchUi) {
        qputenv("ZINC_DEBUG_SEARCH_UI", "1");
    }
    if (debugSyncUi) {
        qputenv("ZINC_DEBUG_SYNC_UI", "1");
    }
    if (debugWindowGeometry) {
        qputenv("ZINC_DEBUG_WINDOW_GEOMETRY", "1");
    }
    if (debugKanban) {
        qputenv("ZINC_DEBUG_KANBAN", "1");
    }
    if (debugNetworkApi) {
        qputenv("ZINC_DEBUG_NETWORK_API", "1");
    }

    const bool gammaRayMode = isGammaRayEnvironmentPresent();
    if (gammaRayMode && !qEnvironmentVariableIsSet("ZINC_SYNC_DISABLE_DISCOVERY")) {
        // GammaRay becomes sluggish when discovery churn keeps mutating the object/model graph.
        qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");
    }

    const auto positional = parser.positionalArguments();
    const auto emit_json = [&](const QJsonObject& obj) {
        QTextStream(stdout) << QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact)) << QLatin1Char('\n');
    };

    const auto openCommandStore = [](zinc::ui::DataStore& store) {
        QObject::connect(&store, &zinc::ui::DataStore::error, &store, [](const QString& message) {
            QTextStream(stderr) << message << QLatin1Char('\n');
        });
        if (!store.restoreWorkspaceSelection()) return false;
        if (store.isReady()) return true;
        QTextStream(stderr) << "No workspace is open. Open a workspace in Zinc or use --db for compatibility storage.\n";
        return false;
    };

    // Legacy commands run in the GUI instance that owns the storage when there is one, else headlessly
    // under the ownership claim (docs/application-api.md section 8a). `finishRoute` prints a finished
    // remote or refused command; a `Local` route keeps its claim alive in the branch below.
    const auto finishRoute = [](const zinc::ui::LegacyRoute& route) {
        QTextStream(stdout) << route.out;
        QTextStream(stderr) << route.err;
        return route.exitCode;
    };

    if (!positional.isEmpty() && positional.first() == QStringLiteral("list")) {
        const auto opts = zinc::ui::ListTreeOptions{.includeIds = parser.isSet(includeIdsOption)};
        const auto route = zinc::ui::legacy_list(opts, parser.isSet(jsonOption));
        if (route.kind == zinc::ui::LegacyRoute::Kind::Done) return finishRoute(route);
        zinc::ui::DataStore store;
        if (!openCommandStore(store)) {
            return 1;
        }

        const auto listed = zinc::ui::list_workspace_tree(store, opts, parser.isSet(jsonOption));
        if (listed.is_err()) {
            QTextStream(stderr) << QString::fromStdString(listed.unwrap_err().message) << QLatin1Char('\n');
            return 1;
        }
        const auto output = listed.unwrap();
        QTextStream(stdout) << output;
        return 0;
    }

    if (!positional.isEmpty() && positional.first() == QStringLiteral("note")) {
        zinc::ui::NoteOptions routeNote;
        routeNote.pageId = parser.value(noteIdOption);
        routeNote.name = parser.value(noteNameOption);
        routeNote.html = parser.isSet(noteHtmlOption);
        const auto route = zinc::ui::legacy_note(routeNote);
        if (route.kind == zinc::ui::LegacyRoute::Kind::Done) return finishRoute(route);
        zinc::ui::DataStore store;
        if (!openCommandStore(store)) {
            return 1;
        }

        zinc::ui::NoteOptions options;
        options.pageId = parser.value(noteIdOption);
        options.name = parser.value(noteNameOption);
        options.html = parser.isSet(noteHtmlOption);

        const auto result = zinc::ui::render_note(store, options);
        if (result.is_err()) {
            QTextStream(stderr) << QString::fromStdString(result.unwrap_err().message) << QLatin1Char('\n');
            return 1;
        }

        QTextStream(stdout) << result.unwrap();
        return 0;
    }

    if (!positional.isEmpty() && positional.first() == QStringLiteral("notebook-create")) {
        const auto route = zinc::ui::legacy_notebook_create(
            zinc::ui::CreateNotebookOptions{.name = parser.value(noteNameOption)}, parser.isSet(jsonOption));
        if (route.kind == zinc::ui::LegacyRoute::Kind::Done) return finishRoute(route);
        zinc::ui::DataStore store;
        if (!openCommandStore(store)) {
            return 1;
        }

        const auto created = zinc::ui::create_notebook(
            store, zinc::ui::CreateNotebookOptions{.name = parser.value(noteNameOption)});
        if (created.is_err()) {
            QTextStream(stderr) << QString::fromStdString(created.unwrap_err().message) << QLatin1Char('\n');
            return 1;
        }

        const auto notebookId = created.unwrap();
        if (parser.isSet(jsonOption)) {
            emit_json(QJsonObject{{QStringLiteral("notebookId"), notebookId}});
        } else {
            QTextStream(stdout) << notebookId << QLatin1Char('\n');
        }
        return 0;
    }

    if (!positional.isEmpty() && positional.first() == QStringLiteral("notebook-delete")) {
        const auto route = zinc::ui::legacy_notebook_delete(
            zinc::ui::DeleteNotebookOptions{.notebookId = parser.value(noteIdOption), .deletePages = parser.isSet(deletePagesOption)},
            parser.isSet(jsonOption));
        if (route.kind == zinc::ui::LegacyRoute::Kind::Done) return finishRoute(route);
        zinc::ui::DataStore store;
        if (!openCommandStore(store)) {
            return 1;
        }

        const auto deleted = zinc::ui::delete_notebook(
            store,
            zinc::ui::DeleteNotebookOptions{.notebookId = parser.value(noteIdOption),
                                           .deletePages = parser.isSet(deletePagesOption)});
        if (deleted.is_err()) {
            QTextStream(stderr) << QString::fromStdString(deleted.unwrap_err().message) << QLatin1Char('\n');
            return 1;
        }

        const auto id = parser.value(noteIdOption).trimmed();
        if (parser.isSet(jsonOption)) {
            emit_json(QJsonObject{{QStringLiteral("notebookId"), id}, {QStringLiteral("deleted"), true}});
        } else if (!id.isEmpty()) {
            QTextStream(stdout) << id << QLatin1Char('\n');
        }
        return 0;
    }

    if (!positional.isEmpty() && positional.first() == QStringLiteral("page-create")) {
        const auto route = zinc::ui::legacy_page_create(
            zinc::ui::CreatePageOptions{
                .title = parser.value(pageTitleOption),
                .notebookId = parser.value(pageNotebookOption),
                .loose = parser.isSet(pageLooseOption),
                .parentPageId = parser.value(pageParentOption),
            },
            parser.isSet(jsonOption));
        if (route.kind == zinc::ui::LegacyRoute::Kind::Done) return finishRoute(route);
        zinc::ui::DataStore store;
        if (!openCommandStore(store)) {
            return 1;
        }

        const auto created = zinc::ui::create_page(
            store,
            zinc::ui::CreatePageOptions{
                .title = parser.value(pageTitleOption),
                .notebookId = parser.value(pageNotebookOption),
                .loose = parser.isSet(pageLooseOption),
                .parentPageId = parser.value(pageParentOption),
            });
        if (created.is_err()) {
            QTextStream(stderr) << QString::fromStdString(created.unwrap_err().message) << QLatin1Char('\n');
            return 1;
        }

        const auto pageId = created.unwrap();
        if (parser.isSet(jsonOption)) {
            emit_json(QJsonObject{{QStringLiteral("pageId"), pageId}});
        } else {
            QTextStream(stdout) << pageId << QLatin1Char('\n');
        }
        return 0;
    }

    if (!positional.isEmpty() && positional.first() == QStringLiteral("page-delete")) {
        const auto route = zinc::ui::legacy_page_delete(
            zinc::ui::DeletePageOptions{.pageId = parser.value(noteIdOption)}, parser.isSet(jsonOption));
        if (route.kind == zinc::ui::LegacyRoute::Kind::Done) return finishRoute(route);
        zinc::ui::DataStore store;
        if (!openCommandStore(store)) {
            return 1;
        }

        const auto deleted = zinc::ui::delete_page(store, zinc::ui::DeletePageOptions{.pageId = parser.value(noteIdOption)});
        if (deleted.is_err()) {
            QTextStream(stderr) << QString::fromStdString(deleted.unwrap_err().message) << QLatin1Char('\n');
            return 1;
        }

        const auto id = parser.value(noteIdOption).trimmed();
        if (parser.isSet(jsonOption)) {
            emit_json(QJsonObject{{QStringLiteral("pageId"), id}, {QStringLiteral("deleted"), true}});
        } else if (!id.isEmpty()) {
            QTextStream(stdout) << id << QLatin1Char('\n');
        }
        return 0;
    }

    // One process per profile: a second launch opens a new window in the running Zinc, which holds
    // the workspace lock. Separate storage (--db, environment overrides) and the preview run alone.
    const bool singleInstance = zinc::ui::WindowManager::supported() && !workspacePreview
        && !qEnvironmentVariableIsSet("ZINC_DB_PATH") && !qEnvironmentVariableIsSet("ZINC_ATTACHMENTS_DIR")
        && !qEnvironmentVariableIsSet("ZINC_ALLOW_MULTIPLE_INSTANCES");
    const auto instanceName = zinc::ui::single_instance::serverName(zinc::ui::single_instance::currentScope());
    if (singleInstance && zinc::ui::single_instance::forwardMessage(instanceName, "new-window")) {
        QTextStream(stdout) << "Zinc is already running; opened a new window there.\n";
        return 0;
    }

    // Application API (docs/application-api.md section 8a): take the storage ownership claim before the
    // workspace is opened and serve the local endpoint, so CLI commands reach this instance's live
    // documents and a headless command cannot become a second writer. Desktop only.
    zinc::ui::ApplicationApiHost apiHost;
#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS)
    const bool apiServed = !workspacePreview && apiHost.start();
    if (!workspacePreview && !apiServed) {
        qWarning().noquote() << "Zinc: application API not served:" << apiHost.lastError();
    }
#endif

    // Install file logging early so crashes (especially on Windows GUI builds) are actionable.
    const auto fileLoggingEnabled = zinc::ui::file_logging_enabled();
    zinc::ui::install_file_logging();
    if (fileLoggingEnabled) {
        qInfo() << "Zinc: logging to" << zinc::ui::default_log_file_path()
                << "(max bytes:" << zinc::ui::max_log_file_size_bytes() << ")";
    }
    qInfo().noquote() << "Zinc: version" << QCoreApplication::applicationVersion()
                      << "on" << QSysInfo::prettyProductName() << QSysInfo::currentCpuArchitecture();
    if (const auto appImage = qEnvironmentVariable("APPIMAGE"); !appImage.isEmpty()) {
        qInfo().noquote() << "Zinc: running from AppImage" << appImage;
    }
    if (debugAttachments) {
        qInfo() << "Zinc: attachment debug enabled";
    }
    if (debugSync) {
        qInfo() << "Zinc: sync debug enabled";
    }
    if (debugUi) {
        qInfo() << "Zinc: UI debug enabled";
    }
    if (debugSearchUi) {
        qInfo() << "Zinc: search UI debug enabled";
    }
    if (debugSyncUi) {
        qInfo() << "Zinc: sync UI debug enabled";
    }
    if (debugKanban) {
        qInfo() << "Zinc: kanban debug enabled";
    }

// Qt Quick Controls' native styles can reject customization of certain controls (background/contentItem).
// Prefer a non-native style by default where we heavily customize controls, while allowing explicit
// overrides via QT_QUICK_CONTROLS_STYLE.
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    if (qEnvironmentVariableIsEmpty("QT_QUICK_CONTROLS_STYLE")) {
        QQuickStyle::setStyle(QStringLiteral("Fusion"));
    }
#endif
    
    // Initialize crypto
    auto crypto_result = zinc::crypto::init();
    if (crypto_result.is_err()) {
        qCritical() << "Failed to initialize crypto:" 
                    << crypto_result.unwrap_err().message.c_str();
        return 1;
    }
    
    // UI language: translators must be installed before any user-facing text is built.
    // CLI output above stays English.
    auto& localeManager = zinc::ui::LocaleManager::instance();
    localeManager.setPersistent(true);
    localeManager.loadPreference();
    // Kanji and kana use Japanese fonts in every UI language (otherwise Windows may pick a Chinese font).
    zinc::ui::installJapaneseFallbackFonts(QLocale::system());

    // Register QML types
    zinc::ui::registerQmlTypes();
    
    // Set up QML engine
    QQmlApplicationEngine engine;
    QObject::connect(&localeManager, &zinc::ui::LocaleManager::languageChanged, &engine, &QQmlEngine::retranslate);
    engine.rootContext()->setContextProperty(QStringLiteral("gammaRaySafeMode"), gammaRayMode);
    engine.rootContext()->setContextProperty(QStringLiteral("debugSyncUiEnabled"), debugSyncUi);
    auto* dataStore = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    apiHost.attachStore(dataStore);
    QString workspaceStartupError;
    const auto startupErrorConnection = QObject::connect(
        dataStore, &zinc::ui::DataStore::error, &engine,
        [&workspaceStartupError](const QString& message) {
            workspaceStartupError = message;
            qWarning().noquote() << "Workspace startup:" << message;
        });
    if (!dataStore->restoreWorkspaceSelection()) {
        qWarning() << "Startup workspace restoration failed; no workspace is open.";
        workspaceStartupError = QObject::tr("Could not open the saved workspace. %1\nUse Open Workspace to choose an available folder.")
                                    .arg(workspaceStartupError);
    }
    QObject::disconnect(startupErrorConnection);
    engine.rootContext()->setContextProperty(QStringLiteral("workspaceStartupError"), workspaceStartupError);
    auto* attachmentProvider = new zinc::ui::AttachmentAsyncImageProvider(
        dataStore->isReady() ? dataStore->attachmentsPath() : QString(), dataStore->attachmentSessionId());
    engine.addImageProvider(QStringLiteral("attachments"), attachmentProvider);
    QObject::connect(dataStore, &zinc::ui::DataStore::attachmentContextChanged, &engine,
                     [dataStore, attachmentProvider] {
        attachmentProvider->setAttachmentsPath(dataStore->isReady() ? dataStore->attachmentsPath() : QString(),
                                               dataStore->attachmentSessionId());
    });

    if (!gammaRayMode) {
        QObject::connect(
            &engine,
            &QQmlApplicationEngine::warnings,
            &app,
            [](const QList<QQmlError>& warnings) {
                for (const auto& warning : warnings) {
                    qWarning().noquote() << "QML warning:" << warning.toString();
                }
            });
    }

    QObject::connect(
        &engine,
        &QQmlApplicationEngine::objectCreated,
        &app,
        [](QObject* object, const QUrl& url) {
            if (object) {
                qInfo() << "QML root object created:" << url;
            } else {
                qCritical() << "QML root object creation returned null for" << url;
            }
        });
    
    // Handle creation failures
    QObject::connect(
        &engine,
        &QQmlApplicationEngine::objectCreationFailed,
        &app,
        []() { QCoreApplication::exit(-1); },
        Qt::QueuedConnection);
    
    // Load main QML
    if (workspacePreview && dataStore->workspaceStorageId().isEmpty() && dataStore->isReady()
        && !qEnvironmentVariableIsSet("ZINC_DB_PATH") && !qEnvironmentVariableIsSet("ZINC_ATTACHMENTS_DIR")) {
        dataStore->closeAndRememberWorkspace();
    }
    if (workspacePreview) {
        engine.loadFromModule("zinc", "WorkspacePreview");
        if (engine.rootObjects().isEmpty()) {
            qCritical() << "No QML root objects loaded; exiting.";
            return -1;
        }
        return app.exec();
    }

    auto* windowManager = engine.singletonInstance<zinc::ui::WindowManager*>("zinc", "WindowManager");
    if (!windowManager->openWindow()) {
        qCritical() << "No main window loaded; exiting.";
        return -1;
    }
    // Later windows do not repeat the startup error.
    engine.rootContext()->setContextProperty(QStringLiteral("workspaceStartupError"), QString());

    zinc::ui::single_instance::Server instanceServer;
    if (singleInstance) {
        QObject::connect(&instanceServer, &zinc::ui::single_instance::Server::messageReceived, windowManager,
                         [windowManager](const QByteArray& message) {
            if (message != "new-window") return;
            if (auto* window = qobject_cast<QWindow*>(windowManager->openWindow())) window->requestActivate();
        });
        if (!instanceServer.listen(instanceName)) {
            qWarning() << "Zinc: cannot listen for later launches; they will start separately.";
        }
    }

    const int result = app.exec();
    apiHost.shutdown();
    // Windows use the engine, so they go before it does.
    windowManager->destroyWindows();
    return result;
}
