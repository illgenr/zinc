#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>
#include <QVariantMap>

#include "application/Endpoint.hpp"
#include "daemon/AutoExportManager.hpp"
#include "daemon/AutoExportRule.hpp"
#include "daemon/DaemonConfig.hpp"
#include "ui/DataStore.hpp"

namespace {

using namespace zinc::daemon;
using namespace zinc::ui;
namespace ep = zinc::application::endpoint;

QString readTextFile(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QString::fromUtf8(f.readAll());
}

void writeTextFile(const QString& path, const QByteArray& bytes) {
    const QFileInfo info(path);
    REQUIRE(QDir().mkpath(info.absolutePath()));
    QFile f(path);
    REQUIRE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    REQUIRE(f.write(bytes) == bytes.size());
    f.close();
}

QVariantMap makePage(const QString& pageId,
                     const QString& notebookId,
                     const QString& title,
                     const QString& contentMarkdown) {
    return QVariantMap{
        {QStringLiteral("pageId"), pageId},
        {QStringLiteral("notebookId"), notebookId},
        {QStringLiteral("title"), title},
        {QStringLiteral("parentId"), QString()},
        {QStringLiteral("depth"), 0},
        {QStringLiteral("sortOrder"), 0},
        {QStringLiteral("contentMarkdown"), contentMarkdown},
    };
}

void pumpUntil(int timeoutMs, const std::function<bool()>& pred) {
    QElapsedTimer timer;
    timer.start();
    while (!pred() && timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QTest::qWait(15);
    }
    REQUIRE(pred());
}

QProcessEnvironment headlessEnv(const QTemporaryDir& root) {
    auto env = QProcessEnvironment::systemEnvironment();
    env.remove(QStringLiteral("DISPLAY"));
    env.remove(QStringLiteral("WAYLAND_DISPLAY"));
    env.remove(QStringLiteral("QT_QPA_PLATFORM"));
    env.remove(QStringLiteral("ZINC_DB_PATH"));
    env.remove(QStringLiteral("ZINC_ATTACHMENTS_DIR"));
    env.remove(QStringLiteral("ZINC_WORKSPACE_PATH"));
    env.remove(QStringLiteral("ZINC_API_DISABLE"));
    env.remove(QStringLiteral("STATE_DIRECTORY"));
    env.insert(QStringLiteral("HOME"), root.filePath(QStringLiteral("home")));
    env.insert(QStringLiteral("XDG_CONFIG_HOME"), root.filePath(QStringLiteral("xdg-config")));
    env.insert(QStringLiteral("XDG_DATA_HOME"), root.filePath(QStringLiteral("xdg-data")));
    env.insert(QStringLiteral("ZINC_API_RUNTIME_DIR"), root.filePath(QStringLiteral("runtime")));
    env.insert(QStringLiteral("ZINC_SYNC_PORT"), QStringLiteral("0"));
    env.insert(QStringLiteral("ZINC_SYNC_DISABLE_DISCOVERY"), QStringLiteral("1"));
    return env;
}

struct ProcResult {
    int exitCode = -1;
    QByteArray stdoutBytes;
    QByteArray stderrBytes;
};

ProcResult runProc(const QString& binary,
                   const QStringList& args,
                   const QProcessEnvironment& env,
                   const QByteArray& stdinData = {},
                   int timeoutMs = 20000) {
    QProcess proc;
    proc.setProcessEnvironment(env);
    proc.start(binary, args);
    REQUIRE(proc.waitForStarted(10000));
    if (!stdinData.isEmpty()) {
        proc.write(stdinData);
    }
    proc.closeWriteChannel();
    REQUIRE(proc.waitForFinished(timeoutMs));
    return ProcResult{proc.exitCode(), proc.readAllStandardOutput(), proc.readAllStandardError()};
}

QJsonObject parseJsonObj(const QByteArray& bytes) {
    QJsonParseError err{};
    const auto doc = QJsonDocument::fromJson(bytes, &err);
    INFO("JSON parse error: " << err.errorString().toStdString() << " payload=" << bytes.toStdString());
    REQUIRE(err.error == QJsonParseError::NoError);
    REQUIRE(doc.isObject());
    return doc.object();
}

QJsonObject callApi(const QString& workspace,
                    const QString& runtimeBase,
                    const QProcessEnvironment& env,
                    const QString& id,
                    const QString& method,
                    const QJsonObject& params = {},
                    int* exitCodeOut = nullptr) {
    const QJsonObject req{
        {QStringLiteral("apiVersion"), 1},
        {QStringLiteral("id"), id},
        {QStringLiteral("method"), method},
        {QStringLiteral("params"), params},
    };
    const auto res = runProc(
        QStringLiteral(ZINCCTL_BINARY_PATH),
        {QStringLiteral("--workspace"), workspace, QStringLiteral("--runtime-dir"), runtimeBase, QStringLiteral("api")},
        env,
        QJsonDocument(req).toJson(QJsonDocument::Compact));
    if (exitCodeOut) *exitCodeOut = res.exitCode;
    return parseJsonObj(res.stdoutBytes);
}

QJsonObject waitDaemonReady(QProcess* proc,
                            const QString& workspace,
                            const QString& runtimeBase,
                            const QProcessEnvironment& env) {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 15000) {
        REQUIRE(proc->state() != QProcess::NotRunning);
        const auto res = runProc(
            QStringLiteral(ZINCCTL_BINARY_PATH),
            {QStringLiteral("--workspace"), workspace, QStringLiteral("--runtime-dir"), runtimeBase, QStringLiteral("status")},
            env,
            {},
            5000);
        if (res.exitCode == 0) {
            const QJsonObject obj = parseJsonObj(res.stdoutBytes);
            if (obj.value(QStringLiteral("ready")).toBool()) {
                return obj;
            }
        }
        QTest::qWait(50);
    }
    FAIL("Timed out waiting for zincd ready status");
    return {};
}

// 1x1 transparent PNG
const QString kTinyPngDataUrl = QStringLiteral(
    "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNkYAAAAAYAAjCB0C8AAAAASUVORK5CYII=");

} // namespace

TEST_CASE("AutoExportRule: pure validation and path safety", "[daemon][auto-export][unit]") {
    CHECK(isValidExportRuleId(QStringLiteral("site")));
    CHECK(isValidExportRuleId(QStringLiteral("my-site_v1.2")));
    CHECK_FALSE(isValidExportRuleId(QString()));
    CHECK_FALSE(isValidExportRuleId(QStringLiteral("-leading")));
    CHECK_FALSE(isValidExportRuleId(QStringLiteral("bad id")));
    CHECK_FALSE(isValidExportRuleId(QStringLiteral("a/b")));
    CHECK_FALSE(isValidExportRuleId(QString(65, QLatin1Char('a'))));

    CHECK(normalizeExportFormat(QStringLiteral("html")) == QStringLiteral("html"));
    CHECK(normalizeExportFormat(QStringLiteral("HTM")) == QStringLiteral("html"));
    CHECK(normalizeExportFormat(QStringLiteral("markdown")) == QStringLiteral("markdown"));
    CHECK(normalizeExportFormat(QStringLiteral(" md ")) == QStringLiteral("markdown"));
    CHECK(normalizeExportFormat(QStringLiteral("rst")).isEmpty());

    CHECK(isSafeRelativeManagedPath(QStringLiteral("Page.html")));
    CHECK(isSafeRelativeManagedPath(QStringLiteral("Meeting Notes (2).md")));
    CHECK(isSafeRelativeManagedPath(QStringLiteral("attachments/1234.png")));
    CHECK_FALSE(isSafeRelativeManagedPath(QString()));
    CHECK_FALSE(isSafeRelativeManagedPath(QStringLiteral(".")));
    CHECK_FALSE(isSafeRelativeManagedPath(QStringLiteral("..")));
    CHECK_FALSE(isSafeRelativeManagedPath(QStringLiteral("../escape.html")));
    CHECK_FALSE(isSafeRelativeManagedPath(QStringLiteral("/etc/passwd")));
    CHECK_FALSE(isSafeRelativeManagedPath(QStringLiteral("sub/file.html")));
    CHECK_FALSE(isSafeRelativeManagedPath(QStringLiteral("attachments/../escape.png")));
    CHECK_FALSE(isSafeRelativeManagedPath(QStringLiteral("attachments/a/b.png")));
    CHECK_FALSE(isSafeRelativeManagedPath(QStringLiteral("attachments/")));
    CHECK_FALSE(isSafeRelativeManagedPath(QStringLiteral("bad\\name.html")));

    const QStringList stale = computeStaleManagedFiles(
        {QStringLiteral("Old.html"), QStringLiteral("Keep.html"), QStringLiteral("../unsafe.html"),
         QStringLiteral("attachments/old.png"), QStringLiteral("attachments/keep.png")},
        {QStringLiteral("Keep.html"), QStringLiteral("New.html"), QStringLiteral("attachments/keep.png")});
    CHECK(stale == QStringList{QStringLiteral("Old.html"), QStringLiteral("attachments/old.png")});

    QString err;
    CHECK_FALSE(validateAutoExportDirectorySafety(
        QStringLiteral("/srv/ws"), QStringLiteral("/srv/ws"), QStringLiteral("/var/lib/z"), QStringLiteral("/run/z"), &err));
    CHECK_FALSE(validateAutoExportDirectorySafety(
        QStringLiteral("/srv/ws/.zinc/sub"), QStringLiteral("/srv/ws"), QStringLiteral("/var/lib/z"), QStringLiteral("/run/z"), &err));
    CHECK_FALSE(validateAutoExportDirectorySafety(
        QStringLiteral("/var/lib/z/out"), QStringLiteral("/srv/ws"), QStringLiteral("/var/lib/z"), QStringLiteral("/run/z"), &err));
    CHECK_FALSE(validateAutoExportDirectorySafety(
        QStringLiteral("/run/z/out"), QStringLiteral("/srv/ws"), QStringLiteral("/var/lib/z"), QStringLiteral("/run/z"), &err));
    CHECK(validateAutoExportDirectorySafety(
        QStringLiteral("/srv/www/notes"), QStringLiteral("/srv/ws"), QStringLiteral("/var/lib/z"), QStringLiteral("/run/z"), &err));
}

TEST_CASE("AutoExportManager: direct HTML export, links, unchanged skip, rename/delete pruning", "[daemon][auto-export]") {
    QTemporaryDir root;
    REQUIRE(root.isValid());
    const QString wsDir = root.filePath(QStringLiteral("ws"));
    const QString stateDir = root.filePath(QStringLiteral("state"));
    const QString runtimeDir = root.filePath(QStringLiteral("runtime"));
    const QString outDir = root.filePath(QStringLiteral("www"));
    REQUIRE(QDir().mkpath(wsDir));
    REQUIRE(QDir().mkpath(outDir));

    // Unrelated files must never be removed by pruning.
    writeTextFile(QDir(outDir).filePath(QStringLiteral("robots.txt")), QByteArrayLiteral("User-agent: *\n"));
    writeTextFile(QDir(outDir).filePath(QStringLiteral(".well-known/check")), QByteArrayLiteral("ok"));

    DataStore store;
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(wsDir)));
    REQUIRE(store.isReady());

    const QString nbA = store.createNotebook(QStringLiteral("Public"));
    const QString nbB = store.createNotebook(QStringLiteral("Private"));
    REQUIRE_FALSE(nbA.isEmpty());
    REQUIRE_FALSE(nbB.isEmpty());

    store.savePage(makePage(QStringLiteral("p1"), nbA, QStringLiteral("Home"),
                            QStringLiteral("# Welcome\n\nSee [About](zinc://page/p2)\n\n- [x] Ready\n")));
    store.savePage(makePage(QStringLiteral("p2"), nbA, QStringLiteral("About"),
                            QStringLiteral("# About\n\nHello world\n")));
    store.savePage(makePage(QStringLiteral("p-priv"), nbB, QStringLiteral("Secret"),
                            QStringLiteral("Top secret\n")));

    AutoExportRule rule;
    rule.id = QStringLiteral("site");
    rule.notebook = nbA;
    rule.directory = normalizeExportDirectory(outDir);
    rule.format = QStringLiteral("html");
    rule.debounceMs = 20;
    rule.exportOnStart = true;

    AutoExportManager mgr(&store, ep::canonicalWorkspacePath(wsDir), stateDir, runtimeDir, {rule});
    mgr.start();

    // Direct export: no notebook wrapper dir, no zinc-export.json manifest.
    CHECK_FALSE(QFileInfo::exists(QDir(outDir).filePath(QStringLiteral("Public"))));
    CHECK_FALSE(QFileInfo::exists(QDir(outDir).filePath(QStringLiteral("zinc-export.json"))));
    const QString homeHtml = readTextFile(QDir(outDir).filePath(QStringLiteral("Home.html")));
    REQUIRE_FALSE(homeHtml.isEmpty());
    CHECK(homeHtml.contains(QStringLiteral("<h1>Welcome</h1>")));
    CHECK(homeHtml.contains(QStringLiteral("href=\"About.html\"")));
    CHECK(homeHtml.contains(QStringLiteral("type=\"checkbox\"")));
    CHECK(homeHtml.contains(QStringLiteral("checked")));
    CHECK(homeHtml.contains(QStringLiteral("disabled")));
    CHECK(QFileInfo::exists(QDir(outDir).filePath(QStringLiteral("About.html"))));
    CHECK_FALSE(QFileInfo::exists(QDir(outDir).filePath(QStringLiteral("Secret.html"))));

    // Editing Private notebook must not trigger Public re-export.
    const int countBefore = mgr.listRulesJson().at(0).toObject().value(QStringLiteral("exportCount")).toInt();
    store.savePageContentMarkdown(QStringLiteral("p-priv"), QStringLiteral("Still secret\n"));
    QTest::qWait(80);
    CHECK(mgr.listRulesJson().at(0).toObject().value(QStringLiteral("exportCount")).toInt() == countBefore);

    // Editing 1 of 2 pages skips writing the unchanged file.
    store.savePageContentMarkdown(QStringLiteral("p2"), QStringLiteral("# About\n\nUpdated text\n"));
    pumpUntil(2000, [&]() {
        return mgr.listRulesJson().at(0).toObject().value(QStringLiteral("exportCount")).toInt() == countBefore + 1;
    });
    const QJsonObject afterEdit = mgr.listRulesJson().at(0).toObject();
    CHECK(afterEdit.value(QStringLiteral("lastFilesWritten")).toInt() == 1);
    CHECK(afterEdit.value(QStringLiteral("lastFilesUnchanged")).toInt() == 1);
    CHECK(readTextFile(QDir(outDir).filePath(QStringLiteral("About.html"))).contains(QStringLiteral("Updated text")));

    // Renaming a page prunes the old filename and writes the new one.
    REQUIRE(store.renamePage(QStringLiteral("p2"), QStringLiteral("Info")));
    pumpUntil(2000, [&]() {
        return QFileInfo::exists(QDir(outDir).filePath(QStringLiteral("Info.html")))
            && !QFileInfo::exists(QDir(outDir).filePath(QStringLiteral("About.html")));
    });
    CHECK(readTextFile(QDir(outDir).filePath(QStringLiteral("Home.html"))).contains(QStringLiteral("href=\"Info.html\"")));

    // Deleting a page prunes its file.
    store.deletePage(QStringLiteral("p2"));
    pumpUntil(2000, [&]() {
        return !QFileInfo::exists(QDir(outDir).filePath(QStringLiteral("Info.html")));
    });

    // Unrelated files remain intact.
    CHECK(readTextFile(QDir(outDir).filePath(QStringLiteral("robots.txt"))) == QStringLiteral("User-agent: *\n"));
    CHECK(readTextFile(QDir(outDir).filePath(QStringLiteral(".well-known/check"))) == QStringLiteral("ok"));

    // Deleting the last page prunes Home.html too.
    store.deletePage(QStringLiteral("p1"));
    pumpUntil(2000, [&]() {
        return !QFileInfo::exists(QDir(outDir).filePath(QStringLiteral("Home.html")));
    });
    CHECK(QFileInfo::exists(QDir(outDir).filePath(QStringLiteral("robots.txt"))));
}

TEST_CASE("AutoExportManager: attachments, pruning empty dir, debounce, waiting notebook, persistence", "[daemon][auto-export]") {
    QTemporaryDir root;
    REQUIRE(root.isValid());
    const QString wsDir = root.filePath(QStringLiteral("ws"));
    const QString stateDir = root.filePath(QStringLiteral("state"));
    const QString runtimeDir = root.filePath(QStringLiteral("runtime"));
    const QString outDir = root.filePath(QStringLiteral("md-out"));
    const QString waitDir = root.filePath(QStringLiteral("wait-out"));
    REQUIRE(QDir().mkpath(wsDir));

    DataStore store;
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(wsDir)));
    REQUIRE(store.isReady());

    const QString nb = store.createNotebook(QStringLiteral("Docs"));
    const QString attId = store.saveAttachmentFromDataUrl(kTinyPngDataUrl);
    REQUIRE_FALSE(attId.isEmpty());
    store.savePage(makePage(QStringLiteral("d1"), nb, QStringLiteral("Guide"),
                            QStringLiteral("# Guide\n\n![img](image://attachments/%1)\n").arg(attId)));

    AutoExportRule mdRule;
    mdRule.id = QStringLiteral("docs");
    mdRule.notebook = QStringLiteral("Docs");
    mdRule.directory = normalizeExportDirectory(outDir);
    mdRule.format = QStringLiteral("markdown");
    mdRule.includeAttachments = true;
    mdRule.debounceMs = 60;
    mdRule.exportOnStart = true;

    AutoExportRule waitRule;
    waitRule.id = QStringLiteral("future");
    waitRule.notebook = QStringLiteral("Future Notebook");
    waitRule.directory = normalizeExportDirectory(waitDir);
    waitRule.format = QStringLiteral("markdown");
    waitRule.debounceMs = 20;
    waitRule.exportOnStart = true;

    {
        AutoExportManager mgr(&store, ep::canonicalWorkspacePath(wsDir), stateDir, runtimeDir, {mdRule});
        mgr.start();

        // Attachment copied and rewritten.
        const QString attFile = QDir(outDir).filePath(QStringLiteral("attachments/%1.png").arg(attId));
        CHECK(QFileInfo::exists(attFile));
        const QString guideMd = readTextFile(QDir(outDir).filePath(QStringLiteral("Guide.md")));
        CHECK(guideMd.contains(QStringLiteral("attachments/%1.png").arg(attId)));

        // Config rule cannot be removed dynamically; duplicates rejected.
        CHECK(mgr.removeDynamicRule(QStringLiteral("docs")).errorCode == QStringLiteral("config-rule"));
        CHECK(mgr.addDynamicRule(mdRule).errorCode == QStringLiteral("rule-exists"));

        // Rapid edits coalesce into a single export.
        const int beforeCoalesce = mgr.listRulesJson().at(0).toObject().value(QStringLiteral("exportCount")).toInt();
        store.savePageContentMarkdown(QStringLiteral("d1"), QStringLiteral("v1\n"));
        store.savePageContentMarkdown(QStringLiteral("d1"), QStringLiteral("v2\n"));
        store.savePageContentMarkdown(QStringLiteral("d1"), QStringLiteral("v3\n"));
        pumpUntil(2000, [&]() {
            return mgr.listRulesJson().at(0).toObject().value(QStringLiteral("exportCount")).toInt() > beforeCoalesce;
        });
        CHECK(mgr.listRulesJson().at(0).toObject().value(QStringLiteral("exportCount")).toInt() == beforeCoalesce + 1);
        CHECK(readTextFile(QDir(outDir).filePath(QStringLiteral("Guide.md"))) == QStringLiteral("v3\n"));
        // Orphaned attachment and empty attachments/ directory are pruned.
        CHECK_FALSE(QFileInfo::exists(attFile));
        CHECK_FALSE(QFileInfo::exists(QDir(outDir).filePath(QStringLiteral("attachments"))));

        // Dynamic waiting rule starts in "waiting", transitions to "ok" once notebook exists.
        const auto addRes = mgr.addDynamicRule(waitRule);
        REQUIRE(addRes.ok);
        CHECK(addRes.ruleJson.value(QStringLiteral("state")).toString() == QStringLiteral("waiting"));

        const QString futureNb = store.createNotebook(QStringLiteral("Future Notebook"));
        store.savePage(makePage(QStringLiteral("f1"), futureNb, QStringLiteral("Launch"), QStringLiteral("Go!\n")));
        pumpUntil(2000, [&]() {
            return QFileInfo::exists(QDir(waitDir).filePath(QStringLiteral("Launch.md")));
        });

        // Add another page, then delete it while the manager is stopped.
        store.savePage(makePage(QStringLiteral("f2"), futureNb, QStringLiteral("Temp"), QStringLiteral("Bye\n")));
        pumpUntil(2000, [&]() {
            return QFileInfo::exists(QDir(waitDir).filePath(QStringLiteral("Temp.md")));
        });
        mgr.shutdown(true);
    }

    store.deletePage(QStringLiteral("f2"));

    // Recreate manager: dynamic rule and managed state survive restart and prune Temp.md.
    AutoExportManager mgr2(&store, ep::canonicalWorkspacePath(wsDir), stateDir, runtimeDir, {mdRule});
    mgr2.start();
    CHECK(mgr2.listRulesJson().size() == 2);
    CHECK(QFileInfo::exists(QDir(waitDir).filePath(QStringLiteral("Launch.md"))));
    CHECK_FALSE(QFileInfo::exists(QDir(waitDir).filePath(QStringLiteral("Temp.md"))));
}

TEST_CASE("zincd process: INI + dynamic auto-export end-to-end", "[daemon][process][auto-export]") {
    QTemporaryDir root;
    REQUIRE(root.isValid());
    const auto env = headlessEnv(root);
    const QString ws = root.filePath(QStringLiteral("ws"));
    const QString rtBase = root.filePath(QStringLiteral("runtime"));
    const QString stateDir = root.filePath(QStringLiteral("state"));
    const QString htmlOut = root.filePath(QStringLiteral("site-html"));
    const QString mdOut = root.filePath(QStringLiteral("site-md"));
    const QString iniPath = root.filePath(QStringLiteral("zincd.ini"));

    // Initialize workspace first.
    const auto initRes = runProc(
        QStringLiteral(ZINCD_BINARY_PATH),
        {QStringLiteral("--init-workspace"), ws},
        env);
    REQUIRE(initRes.exitCode == 0);
    const QString realWs = ep::canonicalWorkspacePath(ws);

    REQUIRE(QDir().mkpath(htmlOut));
    writeTextFile(QDir(htmlOut).filePath(QStringLiteral("robots.txt")), QByteArrayLiteral("keep me\n"));

    writeTextFile(iniPath, QStringLiteral(
        "[daemon]\n"
        "workspace=%1\n"
        "stateDir=%2\n"
        "runtimeDir=%3\n"
        "\n"
        "[export.site]\n"
        "notebook=Public\n"
        "directory=%4\n"
        "format=html\n"
        "debounceMs=50\n")
        .arg(realWs, stateDir, rtBase, htmlOut).toUtf8());

    auto startDaemon = [&]() {
        auto proc = std::make_unique<QProcess>();
        proc->setProcessEnvironment(env);
        proc->start(QStringLiteral(ZINCD_BINARY_PATH), {QStringLiteral("--config"), iniPath});
        REQUIRE(proc->waitForStarted(10000));
        return proc;
    };

    auto daemon = startDaemon();
    const QJsonObject status = waitDaemonReady(daemon.get(), realWs, rtBase, env);
    CHECK(status.value(QStringLiteral("exports")).toObject().value(QStringLiteral("ruleCount")).toInt() == 1);

    int apiExit = -1;
    const QJsonObject nbResp = callApi(
        realWs, rtBase, env, QStringLiteral("nb-1"), QStringLiteral("notebooks.create"),
        QJsonObject{{QStringLiteral("name"), QStringLiteral("Public")}}, &apiExit);
    REQUIRE(apiExit == 0);
    const QString nbId = nbResp.value(QStringLiteral("result")).toObject().value(QStringLiteral("notebookId")).toString();
    REQUIRE_FALSE(nbId.isEmpty());

    const QJsonObject pgResp = callApi(
        realWs, rtBase, env, QStringLiteral("pg-1"), QStringLiteral("pages.create"),
        QJsonObject{{QStringLiteral("notebookId"), nbId}, {QStringLiteral("title"), QStringLiteral("Index")}}, &apiExit);
    REQUIRE(apiExit == 0);
    const QString pageId = pgResp.value(QStringLiteral("result")).toObject().value(QStringLiteral("pageId")).toString();

    const QJsonObject getResp = callApi(
        realWs, rtBase, env, QStringLiteral("pg-2"), QStringLiteral("pages.get"),
        QJsonObject{{QStringLiteral("pageId"), pageId}}, &apiExit);
    REQUIRE(apiExit == 0);
    const QString rev = getResp.value(QStringLiteral("result")).toObject()
                            .value(QStringLiteral("page")).toObject()
                            .value(QStringLiteral("revision")).toString();

    const QJsonObject setResp = callApi(
        realWs, rtBase, env, QStringLiteral("pg-3"), QStringLiteral("pages.setMarkdown"),
        QJsonObject{
            {QStringLiteral("pageId"), pageId},
            {QStringLiteral("expectedRevision"), rev},
            {QStringLiteral("markdown"), QStringLiteral("# Hello Nginx\n")},
        }, &apiExit);
    REQUIRE(apiExit == 0);

    pumpUntil(5000, [&]() {
        return readTextFile(QDir(htmlOut).filePath(QStringLiteral("Index.html"))).contains(QStringLiteral("<h1>Hello Nginx</h1>"));
    });
    CHECK(readTextFile(QDir(htmlOut).filePath(QStringLiteral("robots.txt"))) == QStringLiteral("keep me\n"));

    // Rename page -> old HTML pruned, new HTML written.
    const QJsonObject renResp = callApi(
        realWs, rtBase, env, QStringLiteral("pg-4"), QStringLiteral("pages.rename"),
        QJsonObject{{QStringLiteral("pageId"), pageId}, {QStringLiteral("title"), QStringLiteral("Home")}}, &apiExit);
    REQUIRE(apiExit == 0);
    pumpUntil(5000, [&]() {
        return QFileInfo::exists(QDir(htmlOut).filePath(QStringLiteral("Home.html")))
            && !QFileInfo::exists(QDir(htmlOut).filePath(QStringLiteral("Index.html")));
    });

    // Add dynamic markdown rule via zincctl export add.
    const auto addRes = runProc(
        QStringLiteral(ZINCCTL_BINARY_PATH),
        {QStringLiteral("--workspace"), realWs, QStringLiteral("--runtime-dir"), rtBase,
         QStringLiteral("export"), QStringLiteral("add"),
         QStringLiteral("--id"), QStringLiteral("md-docs"),
         QStringLiteral("--notebook"), QStringLiteral("Public"),
         QStringLiteral("--dir"), mdOut,
         QStringLiteral("--format"), QStringLiteral("markdown"),
         QStringLiteral("--debounce-ms"), QStringLiteral("50")},
        env);
    REQUIRE(addRes.exitCode == 0);
    CHECK(readTextFile(QDir(mdOut).filePath(QStringLiteral("Home.md"))).contains(QStringLiteral("# Hello Nginx")));

    // Manual run works.
    const auto runRes = runProc(
        QStringLiteral(ZINCCTL_BINARY_PATH),
        {QStringLiteral("--workspace"), realWs, QStringLiteral("--runtime-dir"), rtBase,
         QStringLiteral("export"), QStringLiteral("run"),
         QStringLiteral("--id"), QStringLiteral("md-docs")},
        env);
    REQUIRE(runRes.exitCode == 0);

    // Config rule cannot be removed.
    const auto rmCfgRes = runProc(
        QStringLiteral(ZINCCTL_BINARY_PATH),
        {QStringLiteral("--workspace"), realWs, QStringLiteral("--runtime-dir"), rtBase,
         QStringLiteral("export"), QStringLiteral("remove"),
         QStringLiteral("--id"), QStringLiteral("site")},
        env);
    CHECK(rmCfgRes.exitCode == 1);

    // Stop and restart: dynamic rule persists.
    const auto stopRes = runProc(
        QStringLiteral(ZINCCTL_BINARY_PATH),
        {QStringLiteral("--workspace"), realWs, QStringLiteral("--runtime-dir"), rtBase,
         QStringLiteral("stop"), QStringLiteral("--wait")},
        env);
    REQUIRE(stopRes.exitCode == 0);
    REQUIRE(daemon->waitForFinished(10000));

    daemon = startDaemon();
    waitDaemonReady(daemon.get(), realWs, rtBase, env);

    const auto listRes = runProc(
        QStringLiteral(ZINCCTL_BINARY_PATH),
        {QStringLiteral("--workspace"), realWs, QStringLiteral("--runtime-dir"), rtBase,
         QStringLiteral("export"), QStringLiteral("list")},
        env);
    REQUIRE(listRes.exitCode == 0);
    const QJsonArray rules = parseJsonObj(listRes.stdoutBytes).value(QStringLiteral("rules")).toArray();
    REQUIRE(rules.size() == 2);

    // Delete page -> both HTML and Markdown outputs pruned.
    callApi(realWs, rtBase, env, QStringLiteral("pg-5"), QStringLiteral("pages.delete"),
            QJsonObject{{QStringLiteral("pageId"), pageId}}, &apiExit);
    REQUIRE(apiExit == 0);
    pumpUntil(5000, [&]() {
        return !QFileInfo::exists(QDir(htmlOut).filePath(QStringLiteral("Home.html")))
            && !QFileInfo::exists(QDir(mdOut).filePath(QStringLiteral("Home.md")));
    });
    CHECK(QFileInfo::exists(QDir(htmlOut).filePath(QStringLiteral("robots.txt"))));

    // Remove dynamic rule succeeds.
    const auto rmDynRes = runProc(
        QStringLiteral(ZINCCTL_BINARY_PATH),
        {QStringLiteral("--workspace"), realWs, QStringLiteral("--runtime-dir"), rtBase,
         QStringLiteral("export"), QStringLiteral("remove"),
         QStringLiteral("--id"), QStringLiteral("md-docs")},
        env);
    REQUIRE(rmDynRes.exitCode == 0);

    runProc(QStringLiteral(ZINCCTL_BINARY_PATH),
            {QStringLiteral("--workspace"), realWs, QStringLiteral("--runtime-dir"), rtBase,
             QStringLiteral("stop"), QStringLiteral("--wait")},
            env);
    daemon->waitForFinished(10000);
}
