// Language services through the app (docs/language-service-protocol.md): install and trust a
// package that contributes a service, ask for completions and hover in a Gambit cell through the
// controller (what Ctrl+Space and hovering call), and check the lifecycle gates. Needs python3 and
// the Gambit helper; skipped without them.

#include <catch2/catch_test_macros.hpp>

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QVariantMap>

#include "ui/Clipboard.hpp"
#include "ui/ExtensionRegistry.hpp"
#include "ui/SchemeReplController.hpp"
#include "ui/qml_types.hpp"

#if !defined(Q_OS_WIN)
#include <csignal>
#include <sys/types.h>
#endif

using zinc::ui::ExtensionRegistry;
using zinc::ui::SchemeReplController;

#if defined(ZINC_EXTENSION_HOST_PATH) && defined(ZINC_EXTENSION_GAMBIT_HOST_PATH)

namespace {

const QString kPackage = QStringLiteral("org.example.fake-service");

QStringList labelsOf(const QVariantList& items) {
    QStringList out;
    for (const QVariant& i : items) out << i.toMap().value("label").toString();
    return out;
}

bool processGone(qint64 pid) {
#if defined(Q_OS_WIN)
    Q_UNUSED(pid);
    return true;
#else
    return ::kill(static_cast<pid_t>(pid), 0) != 0;
#endif
}

struct EnvVar {
    EnvVar(const char* name, const QByteArray& value) : name_(name) { qputenv(name, value); }
    ~EnvVar() { qunsetenv(name_); }
    const char* name_;
};

// The fake service package copied to a folder the registry installs from.
QString makeSource(const QString& root) {
    const QString source = root + "/fake-service-src";
    REQUIRE(QDir().mkpath(source));
    for (const char* name : {"manifest.json", "service.py"}) {
        REQUIRE(QFile::copy(QStringLiteral(ZINC_EXTENSION_FIXTURES_DIR "/packages/fake-service/") + name,
                            source + "/" + name));
    }
    QFile(source + "/service.py").setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    return source;
}

struct Rig {
    QTemporaryDir root;
    QTemporaryDir state;
    EnvVar stateEnv;
    bool previousSwitch;
    std::unique_ptr<ExtensionRegistry> registry;
    SchemeReplController controller;

    Rig() : stateEnv("ZINC_EXTENSION_STATE_DIR", state.path().toUtf8()) {
        previousSwitch = ExtensionRegistry(QString()).languageServicesEnabled();
        registry = std::make_unique<ExtensionRegistry>(root.filePath("extensions"));
        registry->setLanguageServicesEnabled(true);
        controller.setRegistry(registry.get());
        controller.setHelperProgram(QStringLiteral(ZINC_EXTENSION_HOST_PATH));
        controller.setGambitHelperProgram(QStringLiteral(ZINC_EXTENSION_GAMBIT_HOST_PATH));
        registry->setGambitHelperProgram(QStringLiteral(ZINC_EXTENSION_GAMBIT_HOST_PATH));
    }
    ~Rig() {
        registry->setLanguageServicesEnabled(previousSwitch);
        controller.releaseAll();
    }

    void install(bool trust = true) {
        const QVariantMap prepared = registry->prepareInstall(makeSource(root.path()));
        REQUIRE(prepared.value("ok").toBool());
        const QVariantMap preview = prepared.value("preview").toMap();
        REQUIRE(preview.value("services").toList().size() == 1);
        const QVariantMap confirmed = registry->confirmInstall();
        REQUIRE(confirmed.value("ok").toBool());
        CHECK(confirmed.value("trusted").toBool());
        Q_UNUSED(trust);
    }

    QString stateDir() const { return state.path() + "/" + kPackage + "/fake"; }
    qint64 servicePid() const {
        QFile f(stateDir() + "/env.json");
        return f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object()["pid"].toInteger() : 0;
    }
    int starts() const {
        QFile f(stateDir() + "/starts.txt");
        return f.open(QIODevice::ReadOnly) ? f.readAll().count("start") : 0;
    }

    struct Answer {
        QVariantList first;
        QVariantList items;
        bool arrived = false;
    };
    // Static items come back from the call; the service's arrive as a later signal.
    Answer complete(const QString& cell, const QString& text, int cursor, qint64 revision = 1,
                    const QString& fence = QStringLiteral("zinc-repl-gambit")) {
        Answer answer;
        QSignalSpy spy(&controller, &SchemeReplController::assistCompletions);
        controller.noteDocumentState(cell, revision, cursor);
        const QVariantMap first = controller.requestCompletions(cell, fence, text, cursor, revision, true);
        REQUIRE_FALSE(first.isEmpty());
        answer.first = first.value("items").toList();
        answer.items = answer.first;
        if (first.value("pending").toBool()) {
            const qint64 ticket = first.value("ticket").toLongLong();
            QTest::qWaitFor([&] {
                for (const auto& args : spy) {
                    if (args.at(1).toLongLong() == ticket && !args.at(3).toBool()) return true;
                }
                return false;
            }, 15000);
            for (const auto& args : spy) {
                if (args.at(1).toLongLong() == ticket) {
                    answer.items = args.at(2).toList();
                    answer.arrived = true;
                }
            }
        }
        return answer;
    }
};

QList<QQuickItem*> findItems(QQuickItem* item, const QString& name) {
    QList<QQuickItem*> found;
    if (item->objectName() == name) found.append(item);
    for (auto* child : item->childItems()) found.append(findItems(child, name));
    return found;
}

}  // namespace

TEST_CASE("language service: completions merge with the static ones before any Run", "[language-service]") {
    if (QStandardPaths::findExecutable("python3").isEmpty()) SKIP("python3 is not on PATH");
    Rig rig;
    rig.install();

    // The listing shows the service and that it is trusted; nothing is started by installing.
    QVariantMap entry;
    for (const QVariant& e : rig.registry->extensions()) {
        if (e.toMap().value("id") == kPackage) entry = e.toMap();
    }
    const QVariantList services = entry.value("contributes").toMap().value("languageServices").toList();
    REQUIRE(services.size() == 1);
    CHECK(services.first().toMap().value("launch").toMap().value("trust") == "trusted");
    CHECK(services.first().toMap().value("fences").toStringList() == QStringList({"zinc-repl-gambit", "zinc-repl"}));
    CHECK(rig.registry->runningLanguageServiceCount() == 0);
    CHECK(rig.registry->languageServiceStatus(kPackage, "fake").value("state") == "stopped");

    const auto answer = rig.complete("g1", "(de", 3);
    CHECK(labelsOf(answer.first).contains("define"));        // static, immediately
    CHECK_FALSE(labelsOf(answer.first).contains("svc-de"));  // the service answers later
    REQUIRE(answer.arrived);
    CHECK(labelsOf(answer.items).contains("svc-de"));        // service
    CHECK(labelsOf(answer.items).contains("define"));        // merged with static
    CHECK(labelsOf(answer.items).indexOf("svc-echo") >= 0);

    // The REPL itself never started: only the service did.
    CHECK(SchemeReplController::liveSessionCount() == 0);
    CHECK_FALSE(rig.controller.hasSession("g1"));
    CHECK(rig.registry->runningLanguageServiceCount() == 1);
    CHECK(rig.registry->languageServiceStatus(kPackage, "fake").value("state") == "running");
    CHECK(rig.starts() == 1);

    // A Biwa cell is served too (the fixture lists both fences); the service saw the right fence.
    const auto biwa = rig.complete("b1", "(ma", 3, 1, "zinc-repl");
    REQUIRE(biwa.arrived);
    CHECK(labelsOf(biwa.items).contains("svc-ma"));
    CHECK(rig.starts() == 1);  // one process serves every cell
}

TEST_CASE("language service: hover text comes from the service", "[language-service]") {
    if (QStandardPaths::findExecutable("python3").isEmpty()) SKIP("python3 is not on PATH");
    Rig rig;
    rig.install();
    QSignalSpy spy(&rig.controller, &SchemeReplController::assistHover);
    rig.controller.noteDocumentState("g1", 1, 0);
    const QVariantMap first = rig.controller.requestHover("g1", "zinc-repl-gambit", "(car x)", 2, 1);
    REQUIRE_FALSE(first.isEmpty());
    const qint64 ticket = first.value("ticket").toLongLong();
    REQUIRE(QTest::qWaitFor([&] {
        for (const auto& args : spy) {
            if (args.at(1).toLongLong() == ticket && !args.at(3).toBool()) return true;
        }
        return false;
    }, 15000));
    QVariantMap hover;
    for (const auto& args : spy) {
        if (args.at(1).toLongLong() == ticket) hover = args.at(2).toMap();
    }
    CHECK(hover.value("contents").toString() == "fake hover: car");
    CHECK(SchemeReplController::liveSessionCount() == 0);
}

TEST_CASE("language service: disabling the package ends the process and the items disappear", "[language-service]") {
    if (QStandardPaths::findExecutable("python3").isEmpty()) SKIP("python3 is not on PATH");
    Rig rig;
    rig.install();
    REQUIRE(rig.complete("g1", "(de", 3).arrived);
    const qint64 pid = rig.servicePid();
    REQUIRE(pid > 0);
    REQUIRE(rig.registry->runningLanguageServiceCount() == 1);

    REQUIRE(rig.registry->setExtensionEnabled(kPackage, false));
    CHECK(rig.registry->runningLanguageServiceCount() == 0);
    REQUIRE(QTest::qWaitFor([&] { return processGone(pid); }, 8000));
    const auto after = rig.complete("g1", "(de", 3, 2);
    CHECK_FALSE(after.arrived);
    CHECK_FALSE(labelsOf(after.items).contains("svc-de"));
    CHECK(labelsOf(after.items).contains("define"));  // static answers stay
    CHECK(rig.starts() == 1);

    // Re-enabled: the next query starts a fresh process.
    REQUIRE(rig.registry->setExtensionEnabled(kPackage, true));
    REQUIRE(rig.complete("g1", "(de", 3, 3).arrived);
    CHECK(rig.starts() == 2);
}

TEST_CASE("language service: the Settings switch gates every start", "[language-service]") {
    if (QStandardPaths::findExecutable("python3").isEmpty()) SKIP("python3 is not on PATH");
    Rig rig;
    rig.install();
    rig.registry->setLanguageServicesEnabled(false);
    const auto off = rig.complete("g1", "(de", 3);
    CHECK_FALSE(off.arrived);
    CHECK(labelsOf(off.items).contains("define"));
    CHECK(rig.registry->runningLanguageServiceCount() == 0);
    CHECK(rig.starts() == 0);

    rig.registry->setLanguageServicesEnabled(true);
    REQUIRE(rig.complete("g1", "(de", 3, 2).arrived);
    const qint64 pid = rig.servicePid();
    rig.registry->setLanguageServicesEnabled(false);  // switching off ends a running service
    CHECK(rig.registry->runningLanguageServiceCount() == 0);
    REQUIRE(QTest::qWaitFor([&] { return processGone(pid); }, 8000));
}

TEST_CASE("language service: an untrusted or changed package never starts", "[language-service]") {
    if (QStandardPaths::findExecutable("python3").isEmpty()) SKIP("python3 is not on PATH");
    Rig rig;
    rig.install();
    REQUIRE(rig.complete("g1", "(de", 3).arrived);
    const qint64 pid = rig.servicePid();

    // The package changes after it was trusted: the running service is retired and nothing restarts.
    QFile service(rig.root.filePath("extensions/" + kPackage + "/service.py"));
    REQUIRE(service.open(QIODevice::Append));
    service.write("\n# edited after trust\n");
    service.close();
    rig.registry->reload();
    CHECK(rig.registry->runningLanguageServiceCount() == 0);
    REQUIRE(QTest::qWaitFor([&] { return processGone(pid); }, 8000));
    const auto changed = rig.complete("g1", "(de", 3, 2);
    CHECK_FALSE(changed.arrived);
    CHECK(rig.starts() == 1);
    CHECK(rig.registry->extensions().first().toMap().value("contributes").toMap()
              .value("languageServices").toList().first().toMap().value("launch").toMap().value("trust") == "changed");

    // Trusting it again (the user's explicit yes) brings the service back.
    REQUIRE(rig.registry->trustExtension(kPackage));
    REQUIRE(rig.complete("g1", "(de", 3, 3).arrived);
    CHECK(rig.starts() == 2);
}

TEST_CASE("language service: removing the package deletes its state folder", "[language-service]") {
    if (QStandardPaths::findExecutable("python3").isEmpty()) SKIP("python3 is not on PATH");
    Rig rig;
    rig.install();
    REQUIRE(rig.complete("g1", "(de", 3).arrived);
    REQUIRE(QFileInfo(rig.stateDir()).isDir());
    REQUIRE(rig.registry->removeExtension(kPackage));
    CHECK_FALSE(QFileInfo::exists(rig.state.path() + "/" + kPackage));
    CHECK(rig.registry->runningLanguageServiceCount() == 0);
}

TEST_CASE("language service: releasing a cell closes its document", "[language-service]") {
    if (QStandardPaths::findExecutable("python3").isEmpty()) SKIP("python3 is not on PATH");
    Rig rig;
    rig.install();
    REQUIRE(rig.complete("g1", "(de", 3).arrived);
    rig.controller.release("g1");
    const auto closed = [&] {
        QFile log(rig.stateDir() + "/log.jsonl");
        return log.open(QIODevice::ReadOnly) && log.readAll().contains("\"op\": \"close\"");
    };
    REQUIRE(QTest::qWaitFor(closed, 5000));
}

TEST_CASE("language service: interpreter choice applies to services", "[language-service]") {
    if (QStandardPaths::findExecutable("python3").isEmpty()) SKIP("python3 is not on PATH");
    Rig rig;
    rig.install();
    const QString python = QStandardPaths::findExecutable("python3");
    CHECK(rig.registry->setInterpreter(kPackage, "service:fake", python));
    // Choosing an interpreter changes the launch, so trust is invalidated until confirmed again.
    const QVariantMap launch = rig.registry->extensions().first().toMap().value("contributes").toMap()
                                   .value("languageServices").toList().first().toMap().value("launch").toMap();
    CHECK(launch.value("interpreterChosen") == python);
    CHECK_FALSE(rig.registry->setInterpreter(kPackage, "service:nope", python));
    CHECK(rig.registry->interpreter(kPackage, "service:fake") == python);
}

TEST_CASE("language service: Settings lists the service, its trust and state, and the switch",
          "[language-service][extensions-settings]") {
    if (QStandardPaths::findExecutable("python3").isEmpty()) SKIP("python3 is not on PATH");
    zinc::ui::registerQmlTypes();
    Rig rig;
    QQmlEngine engine;
    engine.rootContext()->setContextProperty("testRegistry", rig.registry.get());
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import zinc\n"
        "Window {\n"
        "  width: 700; height: 1100; visible: true\n"
        "  ExtensionsSettingsPage { objectName: \"page\"; anchors.fill: parent; registry: testRegistry }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/LanguageServiceSettingsHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(component.errorString().toStdString());
    std::unique_ptr<QObject> rootObject(component.create());
    auto* window = qobject_cast<QQuickWindow*>(rootObject.get());
    REQUIRE(window);
    REQUIRE(QTest::qWaitForWindowExposed(window));
    auto* page = window->findChild<QObject*>("page");
    REQUIRE(page);
    const auto textOf = [&](const char* name) {
        const auto found = findItems(window->contentItem(), name);
        return found.isEmpty() ? QString() : found.front()->property("text").toString();
    };

    // The review lists the service (fences, launch) beside the privilege warning.
    QVariant started;
    QMetaObject::invokeMethod(page, "beginInstall", Q_RETURN_ARG(QVariant, started),
                              Q_ARG(QVariant, makeSource(rig.root.path())));
    REQUIRE(started.toBool());
    auto* dialog = page->property("reviewDialogItem").value<QObject*>();
    REQUIRE(dialog);
    REQUIRE(QTest::qWaitFor([&] { return dialog->property("opened").toBool(); }, 5000));
    const auto inDialog = [&](const char* name) {
        const auto found = findItems(dialog->property("contentItem").value<QQuickItem*>(), name);
        return found.isEmpty() ? QString() : found.front()->property("text").toString();
    };
    CHECK(inDialog("reviewServiceLaunch") == "Runs: python3 -u service.py");
    CHECK(inDialog("reviewServiceFences") == "Helps in: Scheme REPL (Gambit), Scheme REPL");
    CHECK(inDialog("reviewWarning").contains("your privileges"));
    QMetaObject::invokeMethod(dialog->findChild<QObject*>("reviewConfirmButton"), "clicked");
    REQUIRE(QTest::qWaitFor([&] { return rig.registry->extensions().size() == 1; }, 5000));
    QCoreApplication::processEvents();

    CHECK(textOf("extensionServiceTitle") == "• Language service: Fake service");
    CHECK(textOf("extensionServiceTrust") == "Trusted");
    CHECK(textOf("extensionServiceState") == "Stopped");
    CHECK(textOf("extensionServiceLaunch") == "Runs: python3 -u service.py");
    CHECK(findItems(window->contentItem(), "extensionServiceInterpreter").front()->isVisible());
    CHECK_FALSE(findItems(window->contentItem(), "extensionServiceRetryButton").front()->isVisible());
    auto* sw = findItems(window->contentItem(), "languageServicesSwitch").value(0);
    REQUIRE(sw);
    CHECK(sw->property("checked").toBool());

    // The state follows the process: a query starts it, the switch ends it.
    REQUIRE(rig.complete("g1", "(de", 3).arrived);
    REQUIRE(QTest::qWaitFor([&] { return textOf("extensionServiceState") == "Running"; }, 5000));
    rig.registry->setLanguageServicesEnabled(false);
    REQUIRE(QTest::qWaitFor([&] { return textOf("extensionServiceState") == "Stopped"; }, 5000));
    CHECK_FALSE(sw->property("checked").toBool());
    rig.registry->setLanguageServicesEnabled(true);
}

TEST_CASE("language service: a failed service shows its stderr and a retry", "[language-service][extensions-settings]") {
    if (QStandardPaths::findExecutable("python3").isEmpty()) SKIP("python3 is not on PATH");
    zinc::ui::registerQmlTypes();
    EnvVar mode("ZINC_FAKE_SERVICE_MODE", "crash-on-query");
    Rig rig;
    rig.install();
    QQmlEngine engine;
    engine.rootContext()->setContextProperty("testRegistry", rig.registry.get());
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\nimport zinc\n"
        "Window { width: 700; height: 1100; visible: true\n"
        "  ExtensionsSettingsPage { anchors.fill: parent; registry: testRegistry } }\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/LanguageServiceFailedHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(component.errorString().toStdString());
    std::unique_ptr<QObject> rootObject(component.create());
    auto* window = qobject_cast<QQuickWindow*>(rootObject.get());
    REQUIRE(window);
    REQUIRE(QTest::qWaitForWindowExposed(window));
    for (int i = 0; i < 3; ++i) {
        rig.complete("g1", "(de", 3, i + 1);
        QTest::qWait(100);
    }
    const auto textOf = [&](const char* name) {
        const auto found = findItems(window->contentItem(), name);
        return found.isEmpty() ? QString() : found.front()->property("text").toString();
    };
    REQUIRE(QTest::qWaitFor([&] { return textOf("extensionServiceState") == "Failed"; }, 8000));
    CHECK(textOf("extensionServiceStderr").contains("boom: service crashed"));
    CHECK(textOf("extensionServiceError").contains("exited"));
    auto* retry = findItems(window->contentItem(), "extensionServiceRetryButton").value(0);
    REQUIRE(retry);
    CHECK(retry->isVisible());
    QMetaObject::invokeMethod(retry, "clicked");
    REQUIRE(QTest::qWaitFor([&] { return textOf("extensionServiceState") == "Stopped"; }, 5000));
}

TEST_CASE("language service: problems are selectable and Copy Details copies them all",
          "[language-service][extensions-settings]") {
    zinc::ui::registerQmlTypes();
    Rig rig;
    const QString folder = rig.root.filePath("extensions/broken");
    REQUIRE(QDir().mkpath(folder));
    QFile manifest(folder + "/manifest.json");
    REQUIRE(manifest.open(QIODevice::WriteOnly));
    manifest.write(R"({"id":"org.example.broken","name":"Broken","version":"0.1.0","apiVersion":1,
        "entry":"main.scm","commands":[{"id":"c","title":"C","capabilities":[]}],
        "contributes":{"languageServices":[]}})");
    manifest.close();
    QFile entry(folder + "/main.scm");
    REQUIRE(entry.open(QIODevice::WriteOnly));
    entry.write("(define-command 'c (lambda () 1))");
    entry.close();
    rig.registry->reload();

    QQmlEngine engine;
    engine.rootContext()->setContextProperty("testRegistry", rig.registry.get());
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\nimport zinc\n"
        "Window { width: 700; height: 900; visible: true\n"
        "  ExtensionsSettingsPage { anchors.fill: parent; registry: testRegistry } }\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/LanguageServiceIssuesHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(component.errorString().toStdString());
    std::unique_ptr<QObject> rootObject(component.create());
    auto* window = qobject_cast<QQuickWindow*>(rootObject.get());
    REQUIRE(window);
    REQUIRE(QTest::qWaitForWindowExposed(window));
    QCoreApplication::processEvents();

    const auto issues = findItems(window->contentItem(), "extensionIssue");
    REQUIRE_FALSE(issues.isEmpty());
    CHECK(issues.front()->property("readOnly").toBool());
    CHECK(issues.front()->property("selectByMouse").toBool());
    CHECK(issues.front()->property("text").toString().contains("$.contributes.languageServices"));

    auto* button = findItems(window->contentItem(), "extensionCopyDetailsButton").value(0);
    REQUIRE(button);
    zinc::ui::Clipboard::create(nullptr, nullptr)->setText("before");
    QMetaObject::invokeMethod(button, "clicked");
    const QString copied = zinc::ui::Clipboard::create(nullptr, nullptr)->text();
    CHECK(copied.contains("Extension: broken"));  // an invalid manifest has no id: the folder name stands in
    CHECK(copied.contains(QFileInfo(folder).absoluteFilePath()));
    CHECK(copied.contains("unknown-field $.contributes.languageServices"));
    CHECK(copied.split('\n').size() >= 3);
}

#else

TEST_CASE("language service: needs the helpers", "[language-service]") {
    SKIP("the extension helpers are not built");
}

#endif
