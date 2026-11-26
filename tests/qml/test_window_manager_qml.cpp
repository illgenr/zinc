#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QUrl>
#include <QUuid>

#include <functional>
#include <thread>
#include <memory>

#include "ui/DataStore.hpp"
#include "ui/SingleInstance.hpp"
#include "ui/WindowManager.hpp"
#include "ui/controllers/SyncController.hpp"
#include "ui/qml_types.hpp"

// Several main windows share one process: one sync session, one workspace, one window hosting
// app-wide services (sync start, peer prompts, update checks, saved UI state).

namespace {

struct Environment {
    QString appName = QCoreApplication::applicationName();
    QByteArray database = qgetenv("ZINC_DB_PATH");
    bool databaseSet = qEnvironmentVariableIsSet("ZINC_DB_PATH");
    Environment() {
        QCoreApplication::setApplicationName("zinc_qml_tests-windows-" + QUuid::createUuid().toString(QUuid::WithoutBraces));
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

QObject* appSyncController(QObject* window) {
    return window ? window->property("appSyncController").value<QObject*>() : nullptr;
}

QString readAllText(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly | QIODevice::Text) ? QString::fromUtf8(file.readAll()) : QString();
}

struct Fixture {
    Environment environment;
    QTemporaryDir workspace;
    QQmlEngine engine;
    zinc::ui::DataStore* store = nullptr;
    zinc::ui::WindowManager* manager = nullptr;

    Fixture() {
        zinc::ui::registerQmlTypes();
        engine.rootContext()->setContextProperty("gammaRaySafeMode", true);
        store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
        REQUIRE(store->openWorkspaceDirectory(QUrl::fromLocalFile(workspace.path())));
        manager = engine.singletonInstance<zinc::ui::WindowManager*>("zinc", "WindowManager");
        REQUIRE(manager);
    }
    ~Fixture() { manager->destroyWindows(); }
};

} // namespace

TEST_CASE("WindowManager opens main windows that share one sync session", "[qml][windows]") {
    Fixture f;
    auto* first = qobject_cast<QQuickWindow*>(f.manager->openWindow());
    REQUIRE(first);
    auto* second = qobject_cast<QQuickWindow*>(f.manager->openWindow(first));
    REQUIRE(second);
    CHECK(f.manager->windowCount() == 2);

    auto* shared = f.manager->syncController();
    REQUIRE(shared);
    CHECK(appSyncController(first) == shared);
    CHECK(appSyncController(second) == shared);

    // Exactly one window hosts app-wide services.
    CHECK(first->property("hostsAppServices").toBool());
    CHECK_FALSE(second->property("hostsAppServices").toBool());

    // The new window opens beside the one it came from.
    CHECK(second->x() == first->x() + 32);
    CHECK(second->y() == first->y() + 32);
}

TEST_CASE("WindowManager hands app-wide services to the next window when the host closes", "[qml][windows]") {
    Fixture f;
    auto* first = qobject_cast<QQuickWindow*>(f.manager->openWindow());
    auto* second = qobject_cast<QQuickWindow*>(f.manager->openWindow(first));
    REQUIRE(first);
    REQUIRE(second);
    QPointer<QQuickWindow> closed(first);
    first->close();
    REQUIRE(waitUntil([&] { return closed.isNull(); }));
    CHECK(f.manager->windowCount() == 1);
    CHECK(second->property("hostsAppServices").toBool());
    CHECK(appSyncController(second) == f.manager->syncController());
}

TEST_CASE("WindowManager closes every other window", "[qml][windows]") {
    Fixture f;
    auto* first = qobject_cast<QQuickWindow*>(f.manager->openWindow());
    REQUIRE(first);
    auto* second = qobject_cast<QQuickWindow*>(f.manager->openWindow(first));
    REQUIRE(f.manager->openWindow(first));
    REQUIRE(second);
    CHECK(f.manager->windowCount() == 3);
    REQUIRE(f.manager->closeOtherWindows(second));
    CHECK(f.manager->windowCount() == 1);
    CHECK(second->property("hostsAppServices").toBool());
}

TEST_CASE("Pairing in any window pauses the shared sync session", "[qml][windows]") {
    Fixture f;
    auto* first = qobject_cast<QQuickWindow*>(f.manager->openWindow());
    auto* second = qobject_cast<QQuickWindow*>(f.manager->openWindow(first));
    REQUIRE(first);
    REQUIRE(second);
    auto* sync = qobject_cast<zinc::ui::SyncController*>(f.manager->syncController());
    REQUIRE(sync);
    CHECK(sync->applyIncomingEnabled());
    CHECK_FALSE(sync->pairingFlowActive());
    // Pairing in any window pauses incoming changes for the shared session.
    auto* pairing = second->findChild<QObject*>("pairingDialog");
    REQUIRE(pairing);
    REQUIRE(QMetaObject::invokeMethod(pairing, "open"));
    REQUIRE(waitUntil([&] { return second->property("pairingFlowActive").toBool(); }));
    CHECK(sync->pairingFlowActive());
    CHECK_FALSE(sync->applyIncomingEnabled());
    REQUIRE(QMetaObject::invokeMethod(pairing, "close"));
    REQUIRE(waitUntil([&] { return !sync->pairingFlowActive(); }));
    CHECK(sync->applyIncomingEnabled());
}

TEST_CASE("A standalone Main keeps its own sync controller", "[qml][windows]") {
    Fixture f;
    QQmlComponent component(&f.engine);
    component.setData("import QtQuick\nimport zinc\nMain {}", QUrl());
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> window(component.create());
    REQUIRE(window);
    auto* own = window->findChild<zinc::ui::SyncController*>("ownSyncController");
    REQUIRE(own);
    CHECK(appSyncController(window.get()) == own);
    CHECK(window->property("hostsAppServices").toBool());
    CHECK(f.manager->windowCount() == 0);
}

TEST_CASE("QML: Main offers New Window and gates app-wide work to the hosting window", "[qml][windows]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());
    CHECK(main.contains(QStringLiteral("objectName: \"zincNewWindowMenuItem\"")));
    CHECK(main.contains(QStringLiteral("sequence: ShortcutPreferences.newWindowShortcut")));
    CHECK(main.contains(QStringLiteral("WindowManager.openWindow(root)")));
    // Changing workspace closes the other windows first: they show the old workspace.
    CHECK(main.contains(QStringLiteral("WindowManager.closeOtherWindows(root)")));
    // Reconnects and update checks run once per process, not once per window.
    const auto timer = main.mid(main.indexOf(QStringLiteral("id: syncReconnectTimer")), 200);
    CHECK(timer.contains(QStringLiteral("running: !root.syncDisabled && root.hostsAppServices")));
    const auto prefs = readAllText(QStringLiteral(":/qt/qml/zinc/qml/preferences/ShortcutPreferences.qml"));
    CHECK(prefs.contains(QStringLiteral("property string newWindowShortcut: \"Ctrl+Shift+N\"")));
}

TEST_CASE("Single instance: a second launch reaches the running instance", "[windows][single-instance]") {
    const auto name = zinc::ui::single_instance::serverName(
        QStringLiteral("test-") + QUuid::createUuid().toString(QUuid::WithoutBraces));
    CHECK(name.startsWith(QStringLiteral("zinc-")));
    CHECK_FALSE(name.contains(QStringLiteral("test-"))); // hashed: no paths or user names in the socket name
    CHECK(zinc::ui::single_instance::serverName(QStringLiteral("a"))
          == zinc::ui::single_instance::serverName(QStringLiteral("a")));
    CHECK(zinc::ui::single_instance::serverName(QStringLiteral("a"))
          != zinc::ui::single_instance::serverName(QStringLiteral("b")));

    // Nobody is listening yet: the launch carries on as the first instance.
    CHECK_FALSE(zinc::ui::single_instance::forwardMessage(name, "new-window", 500));

    zinc::ui::single_instance::Server server;
    REQUIRE(server.listen(name));
    QSignalSpy received(&server, &zinc::ui::single_instance::Server::messageReceived);
    // forwardMessage blocks on the reply, so the server answers from a helper thread's event loop.
    bool forwarded = false;
    std::thread client([&] { forwarded = zinc::ui::single_instance::forwardMessage(name, "new-window", 3000); });
    REQUIRE(waitUntil([&] { return received.count() == 1; }));
    client.join();
    CHECK(forwarded);
    CHECK(received.first().first().toByteArray() == QByteArray("new-window"));
}
