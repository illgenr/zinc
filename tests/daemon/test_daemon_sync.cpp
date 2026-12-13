#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

#include <functional>
#include <memory>

#include "core/types.hpp"
#include "crypto/keys.hpp"
#include "daemon/DaemonConfig.hpp"
#include "network/sync_manager.hpp"
#include "ui/DataStore.hpp"
#include "ui/controllers/ShareContactService.hpp"
#include "ui/controllers/SyncController.hpp"
#include "ui/controllers/SyncServicePolicy.hpp"

namespace {

using namespace zinc::daemon;
using namespace zinc::ui;

QProcessEnvironment headlessSyncEnv(const QTemporaryDir& root) {
    auto env = QProcessEnvironment::systemEnvironment();
    env.remove(QStringLiteral("DISPLAY"));
    env.remove(QStringLiteral("WAYLAND_DISPLAY"));
    env.remove(QStringLiteral("QT_QPA_PLATFORM"));
    env.remove(QStringLiteral("ZINC_DB_PATH"));
    env.remove(QStringLiteral("ZINC_ATTACHMENTS_DIR"));
    env.remove(QStringLiteral("ZINC_WORKSPACE_PATH"));
    env.remove(QStringLiteral("ZINC_API_DISABLE"));
    env.insert(QStringLiteral("HOME"), root.filePath(QStringLiteral("home")));
    env.insert(QStringLiteral("XDG_CONFIG_HOME"), root.filePath(QStringLiteral("xdg-config")));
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

// Pumps the caller's Qt event loop while the child process runs so in-process SyncController
// sockets continue making progress concurrently.
ProcResult runProcessPumping(const QString& binary,
                             const QStringList& args,
                             const QProcessEnvironment& env,
                             const QByteArray& stdinData = {},
                             int timeoutMs = 30000) {
    QProcess proc;
    proc.setProcessEnvironment(env);
    proc.start(binary, args);
    REQUIRE(proc.waitForStarted(10000));
    if (!stdinData.isEmpty()) {
        proc.write(stdinData);
    }
    proc.closeWriteChannel();

    QElapsedTimer timer;
    timer.start();
    while (proc.state() != QProcess::NotRunning && timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        if (proc.state() != QProcess::NotRunning) {
            proc.waitForFinished(10);
        }
    }
    if (proc.state() != QProcess::NotRunning) {
        proc.kill();
        proc.waitForFinished(5000);
        FAIL("Process timed out: " << binary.toStdString() << " args=" << args.join(QLatin1Char(' ')).toStdString());
    }
    return ProcResult{proc.exitCode(), proc.readAllStandardOutput(), proc.readAllStandardError()};
}

bool spinUntil(const std::function<bool()>& predicate, int timeoutMs = 15000) {
    QElapsedTimer timer;
    timer.start();
    while (!predicate()) {
        if (timer.elapsed() > timeoutMs) {
            return false;
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 25);
    }
    return true;
}

QJsonObject parseJsonObject(const QByteArray& bytes) {
    QJsonParseError err{};
    const auto doc = QJsonDocument::fromJson(bytes, &err);
    INFO("JSON error: " << err.errorString().toStdString() << " payload=" << bytes.toStdString());
    REQUIRE(err.error == QJsonParseError::NoError);
    REQUIRE(doc.isObject());
    return doc.object();
}

QJsonObject runCtlJson(const QString& workspace,
                       const QString& runtimeBase,
                       const QProcessEnvironment& env,
                       const QStringList& ctlArgs,
                       int* exitCodeOut = nullptr) {
    QStringList args{
        QStringLiteral("--workspace"), workspace,
        QStringLiteral("--runtime-dir"), runtimeBase,
        QStringLiteral("--json"),
    };
    args.append(ctlArgs);
    const auto res = runProcessPumping(QStringLiteral(ZINCCTL_BINARY_PATH), args, env);
    if (exitCodeOut) {
        *exitCodeOut = res.exitCode;
    }
    return parseJsonObject(res.stdoutBytes);
}

QJsonObject callApi(const QString& workspace,
                    const QString& runtimeBase,
                    const QProcessEnvironment& env,
                    const QString& id,
                    const QString& method,
                    const QJsonObject& params = {},
                    int* exitCodeOut = nullptr) {
    const QByteArray payload = QJsonDocument(QJsonObject{
        {QStringLiteral("apiVersion"), 1},
        {QStringLiteral("id"), id},
        {QStringLiteral("method"), method},
        {QStringLiteral("params"), params},
    }).toJson(QJsonDocument::Compact);
    const auto res = runProcessPumping(
        QStringLiteral(ZINCCTL_BINARY_PATH),
        {QStringLiteral("--workspace"), workspace, QStringLiteral("--runtime-dir"), runtimeBase, QStringLiteral("api")},
        env,
        payload);
    if (exitCodeOut) {
        *exitCodeOut = res.exitCode;
    }
    return parseJsonObject(res.stdoutBytes);
}

class SyncDaemonGuard {
public:
    SyncDaemonGuard(const QString& workspace,
                    const QString& stateDir,
                    const QString& runtimeBase,
                    QProcessEnvironment env)
        : workspace_(workspace)
        , stateDir_(stateDir)
        , runtimeBase_(runtimeBase)
        , env_(std::move(env)) {}

    ~SyncDaemonGuard() {
        stopOrKill();
    }

    SyncDaemonGuard(const SyncDaemonGuard&) = delete;
    SyncDaemonGuard& operator=(const SyncDaemonGuard&) = delete;

    void start(const QString& deviceName, const QStringList& extraArgs = {}) {
        stopOrKill();
        proc_ = std::make_unique<QProcess>();
        proc_->setProcessEnvironment(env_);
        proc_->start(QStringLiteral(ZINCD_BINARY_PATH), extraArgs + QStringList{
            QStringLiteral("--workspace"), workspace_,
            QStringLiteral("--state-dir"), stateDir_,
            QStringLiteral("--runtime-dir"), runtimeBase_,
            QStringLiteral("--sync"),
            QStringLiteral("--sync-bind"), QStringLiteral("127.0.0.1"),
            QStringLiteral("--sync-port"), QStringLiteral("0"),
            QStringLiteral("--no-sync-discovery"),
            QStringLiteral("--device-name"), deviceName,
        });
        REQUIRE(proc_->waitForStarted(10000));
    }

    QJsonObject waitReadyAndSyncing(int timeoutMs = 15000) {
        QJsonObject statusObj;
        const bool ok = spinUntil([&]() {
            if (proc_ && proc_->state() == QProcess::NotRunning) {
                FAIL("zincd exited unexpectedly with code " << proc_->exitCode()
                     << " stderr=" << proc_->readAllStandardError().toStdString());
            }
            int code = -1;
            const auto res = runProcessPumping(
                QStringLiteral(ZINCCTL_BINARY_PATH),
                {QStringLiteral("--workspace"), workspace_, QStringLiteral("--runtime-dir"), runtimeBase_, QStringLiteral("status"), QStringLiteral("--json")},
                env_);
            code = res.exitCode;
            if (code != 0) {
                return false;
            }
            statusObj = parseJsonObject(res.stdoutBytes);
            const auto syncObj = statusObj.value(QStringLiteral("sync")).toObject();
            return statusObj.value(QStringLiteral("ready")).toBool()
                && syncObj.value(QStringLiteral("syncing")).toBool()
                && syncObj.value(QStringLiteral("listeningPort")).toInt() > 0;
        }, timeoutMs);
        REQUIRE(ok);
        return statusObj;
    }

    void stopWait() {
        if (!proc_ || proc_->state() == QProcess::NotRunning) {
            return;
        }
        const auto res = runProcessPumping(
            QStringLiteral(ZINCCTL_BINARY_PATH),
            {QStringLiteral("--workspace"), workspace_, QStringLiteral("--runtime-dir"), runtimeBase_, QStringLiteral("stop"), QStringLiteral("--wait")},
            env_);
        REQUIRE(res.exitCode == 0);
        REQUIRE(spinUntil([&]() { return proc_->state() == QProcess::NotRunning; }, 10000));
        CHECK(proc_->exitCode() == 0);
    }

    void stopOrKill() {
        if (!proc_) {
            return;
        }
        if (proc_->state() != QProcess::NotRunning) {
            proc_->terminate();
            if (!spinUntil([&]() { return proc_->state() == QProcess::NotRunning; }, 3000)) {
                proc_->kill();
                proc_->waitForFinished(5000);
            }
        }
        proc_.reset();
    }

private:
    QString workspace_;
    QString stateDir_;
    QString runtimeBase_;
    QProcessEnvironment env_;
    std::unique_ptr<QProcess> proc_;
};

void configureInProcessPeer(DataStore& store,
                            SyncController& controller,
                            const QString& wsPath,
                            const QString& identityIniPath,
                            const QString& workspaceName,
                            const QString& deviceName) {
    REQUIRE(QDir().mkpath(wsPath));
    REQUIRE(store.openWorkspaceDirectory(QUrl::fromLocalFile(wsPath)));
    REQUIRE(store.isReady());

    controller.setIdentitySettingsPath(identityIniPath);
    controller.setBindAddress(QHostAddress::LocalHost);
    controller.setPreferredPort(0);
    controller.setAllowPortFallback(false);
    controller.setDiscoveryEnabled(false);
    controller.setLocalAutoSyncEnabled(true);
    controller.setSyncEnabledInMemory(true);
    REQUIRE(controller.configure(workspaceName, deviceName));
}

} // namespace

TEST_CASE("Daemon sync: identity persistence, pairing trust, bidirectional sync, conflicts, and unpair/unblock", "[daemon][sync]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto env = headlessSyncEnv(dir);
    const QString rtBase = dir.filePath(QStringLiteral("rt"));
    const QString wsA = dir.filePath(QStringLiteral("wsA"));
    const QString stateA = dir.filePath(QStringLiteral("stateA"));
    const QString wsB = dir.filePath(QStringLiteral("wsB"));

    REQUIRE(runProcessPumping(QStringLiteral(ZINCD_BINARY_PATH), {QStringLiteral("--init-workspace"), wsA}, env).exitCode == kExitOk);

    SyncDaemonGuard daemon(wsA, stateA, rtBase, env);
    daemon.start(QStringLiteral("DaemonNode"));
    daemon.waitReadyAndSyncing();

    // 2. Read identity and verify persistence across restart.
    int ctlExit = -1;
    const QJsonObject id1 = runCtlJson(wsA, rtBase, env, {QStringLiteral("sync"), QStringLiteral("identity")}, &ctlExit);
    REQUIRE(ctlExit == 0);
    REQUIRE(id1.value(QStringLiteral("enabled")).toBool());
    const QString daemonId = id1.value(QStringLiteral("deviceId")).toString();
    const QString daemonFp = id1.value(QStringLiteral("publicKeyFingerprint")).toString();
    REQUIRE_FALSE(daemonId.isEmpty());
    REQUIRE_FALSE(daemonFp.isEmpty());
    CHECK(QFileInfo::exists(QDir(stateA).filePath(QStringLiteral("identity.ini"))));

    // 3. Restart daemon and confirm identical identity.
    daemon.stopWait();
    daemon.start(QStringLiteral("DaemonNode"));
    const QJsonObject status2 = daemon.waitReadyAndSyncing();
    const int daemonPort = status2.value(QStringLiteral("sync")).toObject().value(QStringLiteral("listeningPort")).toInt();
    REQUIRE(daemonPort > 0);

    const QJsonObject id2 = runCtlJson(wsA, rtBase, env, {QStringLiteral("sync"), QStringLiteral("identity")}, &ctlExit);
    REQUIRE(ctlExit == 0);
    CHECK(id2.value(QStringLiteral("deviceId")).toString() == daemonId);
    CHECK(id2.value(QStringLiteral("publicKeyFingerprint")).toString() == daemonFp);

    // 4. Start in-process Peer B and send pairing request to zincd.
    DataStore storeB;
    SyncController peerB(&storeB);
    configureInProcessPeer(storeB, peerB, wsB, dir.filePath(QStringLiteral("peerB-identity.ini")),
                           QStringLiteral("PeerB Workspace"), QStringLiteral("PeerB"));
    if (!peerB.startSync() || peerB.listeningPort() <= 0) {
        SKIP("TCP listen not permitted in this environment");
    }
    const QString peerBId = peerB.localDeviceId();
    const QString peerBFp = peerB.localPublicKeyFingerprint();
    REQUIRE_FALSE(peerBId.isEmpty());
    REQUIRE_FALSE(peerBFp.isEmpty());

    REQUIRE(peerB.requestDevicePairingByHost(QStringLiteral("127.0.0.1"), daemonPort));

    // 5. Verify zincctl sync pair list shows Peer B as pending (never auto-approved) with fingerprint.
    QJsonObject pendingItem;
    REQUIRE(spinUntil([&]() {
        int code = -1;
        const auto obj = runCtlJson(wsA, rtBase, env, {QStringLiteral("sync"), QStringLiteral("pair"), QStringLiteral("list")}, &code);
        if (code != 0) return false;
        const auto reqs = obj.value(QStringLiteral("requests")).toArray();
        for (const auto& entry : reqs) {
            const auto m = entry.toObject();
            if (m.value(QStringLiteral("deviceId")).toString() == peerBId) {
                pendingItem = m;
                return true;
            }
        }
        return false;
    }, 10000));
    CHECK(pendingItem.value(QStringLiteral("publicKeyFingerprint")).toString() == peerBFp);
    CHECK_FALSE(storeB.isDevicePaired(daemonId));

    const QJsonObject preApproveSync = runCtlJson(wsA, rtBase, env, {QStringLiteral("sync"), QStringLiteral("status")}, &ctlExit);
    REQUIRE(ctlExit == 0);
    CHECK(preApproveSync.value(QStringLiteral("pairedDeviceCount")).toInt() == 0);
    CHECK(preApproveSync.value(QStringLiteral("peerCount")).toInt() == 0);

    // 6. Approving with wrong --fingerprint fails; matching --fingerprint succeeds.
    const QJsonObject wrongFpRes = runCtlJson(
        wsA, rtBase, env,
        {QStringLiteral("sync"), QStringLiteral("pair"), QStringLiteral("approve"),
         QStringLiteral("--id"), peerBId, QStringLiteral("--fingerprint"), QStringLiteral("0000-0000-0000-0000")},
        &ctlExit);
    CHECK(ctlExit != 0);
    CHECK_FALSE(wrongFpRes.value(QStringLiteral("ok")).toBool());

    QSignalSpy peerBPairedSpy(&peerB, &SyncController::pairingResponseReceived);
    const QJsonObject approveRes = runCtlJson(
        wsA, rtBase, env,
        {QStringLiteral("sync"), QStringLiteral("pair"), QStringLiteral("approve"),
         QStringLiteral("--id"), peerBId, QStringLiteral("--fingerprint"), peerBFp},
        &ctlExit);
    REQUIRE(ctlExit == 0);
    CHECK(approveRes.value(QStringLiteral("approved")).toBool());

    REQUIRE(spinUntil([&]() { return storeB.isDevicePaired(daemonId) && peerBPairedSpy.count() >= 1; }, 10000));

    // 7. Connect Peer B and zincd and verify connectedPeers >= 1.
    peerB.connectToPeer(daemonId, QStringLiteral("127.0.0.1"), daemonPort);
    REQUIRE(spinUntil([&]() {
        if (!peerB.isPeerConnected(daemonId)) return false;
        int code = -1;
        const auto s = runCtlJson(wsA, rtBase, env, {QStringLiteral("sync"), QStringLiteral("status")}, &code);
        return code == 0 && s.value(QStringLiteral("connectedPeers")).toArray().size() >= 1;
    }, 10000));

    // 8. Create & edit page on zincd via zincctl api -> verify it syncs to Peer B.
    int apiExit = -1;
    const QJsonObject createdPage = callApi(
        wsA, rtBase, env, QStringLiteral("sync-1"), QStringLiteral("pages.create"),
        QJsonObject{{QStringLiteral("title"), QStringLiteral("Shared From Daemon")}}, &apiExit);
    REQUIRE(apiExit == 0);
    const QString page1Id = createdPage.value(QStringLiteral("result")).toObject().value(QStringLiteral("pageId")).toString();
    REQUIRE_FALSE(page1Id.isEmpty());

    const QString page1Rev = callApi(wsA, rtBase, env, QStringLiteral("sync-2"), QStringLiteral("pages.get"),
                                     QJsonObject{{QStringLiteral("pageId"), page1Id}})
                                 .value(QStringLiteral("result")).toObject()
                                 .value(QStringLiteral("page")).toObject()
                                 .value(QStringLiteral("revision")).toString();

    const QString baseMarkdown = QStringLiteral("# Shared Page\n\nOriginal synced line\n");
    const QJsonObject setBase = callApi(
        wsA, rtBase, env, QStringLiteral("sync-3"), QStringLiteral("pages.setMarkdown"),
        QJsonObject{
            {QStringLiteral("pageId"), page1Id},
            {QStringLiteral("expectedRevision"), page1Rev},
            {QStringLiteral("markdown"), baseMarkdown},
            {QStringLiteral("flush"), true},
        }, &apiExit);
    REQUIRE(apiExit == 0);

    // Let autoSync deliver the delta so zincd marks the base version as synced.
    REQUIRE(spinUntil([&]() {
        return storeB.getPageContentMarkdown(page1Id) == baseMarkdown;
    }, 15000));

    // 9. Create & edit a page on Peer B -> syncs to zincd; then delete on Peer B -> deletion syncs to zincd.
    const QString nbB = storeB.defaultNotebookId();
    const QString page2Id = storeB.createPage(QStringLiteral("Created On Peer B"), QString(), nbB, 0, 0);
    REQUIRE_FALSE(page2Id.isEmpty());
    REQUIRE(storeB.savePageContentMarkdown(page2Id, QStringLiteral("Body from Peer B")));
    peerB.notifyLocalContentChanged();
    peerB.requestManualSync();

    REQUIRE(spinUntil([&]() {
        int code = -1;
        const auto got = callApi(wsA, rtBase, env, QStringLiteral("sync-4"), QStringLiteral("pages.get"),
                                 QJsonObject{{QStringLiteral("pageId"), page2Id}}, &code);
        return code == 0
            && got.value(QStringLiteral("ok")).toBool()
            && got.value(QStringLiteral("result")).toObject().value(QStringLiteral("markdown")).toString() == QLatin1String("Body from Peer B");
    }, 15000));

    storeB.deletePage(page2Id);
    peerB.notifyLocalContentChanged();
    peerB.requestManualSync();

    REQUIRE(spinUntil([&]() {
        int code = -1;
        const auto got = callApi(wsA, rtBase, env, QStringLiteral("sync-5"), QStringLiteral("pages.get"),
                                 QJsonObject{{QStringLiteral("pageId"), page2Id}}, &code);
        return !got.value(QStringLiteral("ok")).toBool()
            && got.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toString() == QLatin1String("not-found");
    }, 15000));

    // 10. Create a conflicting edit while disconnected, reconnect, inspect via conflicts list/show, and resolve via conflicts resolve.
    // Let sync settle before disconnecting so both sides hold the synced base.
    QTest::qWait(100);
    peerB.stopSync();
    REQUIRE(spinUntil([&]() {
        int code = -1;
        const auto s = runCtlJson(wsA, rtBase, env, {QStringLiteral("sync"), QStringLiteral("status")}, &code);
        return code == 0 && s.value(QStringLiteral("peerCount")).toInt() == 0;
    }, 10000));

    const QString revBeforeConflict = callApi(wsA, rtBase, env, QStringLiteral("sync-6"), QStringLiteral("pages.get"),
                                              QJsonObject{{QStringLiteral("pageId"), page1Id}})
                                          .value(QStringLiteral("result")).toObject()
                                          .value(QStringLiteral("page")).toObject()
                                          .value(QStringLiteral("revision")).toString();

    const QString daemonEditMd = QStringLiteral("# Shared Page\n\nDaemon conflicting edit\n");
    const QJsonObject daemonConflictEdit = callApi(
        wsA, rtBase, env, QStringLiteral("sync-7"), QStringLiteral("pages.setMarkdown"),
        QJsonObject{
            {QStringLiteral("pageId"), page1Id},
            {QStringLiteral("expectedRevision"), revBeforeConflict},
            {QStringLiteral("markdown"), daemonEditMd},
            {QStringLiteral("flush"), true},
        }, &apiExit);
    REQUIRE(apiExit == 0);

    // Ensure a distinct timestamp for Peer B's concurrent edit.
    QTest::qWait(50);
    const QString peerBEditMd = QStringLiteral("# Shared Page\n\nPeer B conflicting edit\n");
    REQUIRE(storeB.savePageContentMarkdown(page1Id, peerBEditMd));

    REQUIRE(peerB.startSync());
    QSignalSpy reconnectedSpy(&peerB, &SyncController::peerConnected);
    peerB.connectToPeer(daemonId, QStringLiteral("127.0.0.1"), daemonPort);
    // Wait for SyncController::peerConnected so SyncOutboundCoordinator has peer_count_ > 0.
    REQUIRE(spinUntil([&]() {
        return peerB.isPeerConnected(daemonId) && reconnectedSpy.count() >= 1;
    }, 10000));
    peerB.requestManualSync();
    peerB.flushPendingSend();

    REQUIRE(spinUntil([&]() {
        int code = -1;
        const auto cl = runCtlJson(wsA, rtBase, env, {QStringLiteral("conflicts"), QStringLiteral("list")}, &code);
        if (code != 0) return false;
        for (const auto& item : cl.value(QStringLiteral("conflicts")).toArray()) {
            if (item.toObject().value(QStringLiteral("pageId")).toString() == page1Id) {
                return true;
            }
        }
        return false;
    }, 15000));

    const QJsonObject shown = runCtlJson(
        wsA, rtBase, env,
        {QStringLiteral("conflicts"), QStringLiteral("show"), QStringLiteral("--id"), page1Id},
        &ctlExit);
    REQUIRE(ctlExit == 0);
    CHECK(shown.value(QStringLiteral("pageId")).toString() == page1Id);
    CHECK(shown.value(QStringLiteral("mergePreview")).isObject());

    const QJsonObject resolved = runCtlJson(
        wsA, rtBase, env,
        {QStringLiteral("conflicts"), QStringLiteral("resolve"),
         QStringLiteral("--id"), page1Id, QStringLiteral("--resolution"), QStringLiteral("local")},
        &ctlExit);
    REQUIRE(ctlExit == 0);
    CHECK(resolved.value(QStringLiteral("resolved")).toBool());

    const QJsonObject afterList = runCtlJson(wsA, rtBase, env, {QStringLiteral("conflicts"), QStringLiteral("list")}, &ctlExit);
    REQUIRE(ctlExit == 0);
    CHECK(afterList.value(QStringLiteral("conflicts")).toArray().isEmpty());

    runCtlJson(wsA, rtBase, env, {QStringLiteral("sync"), QStringLiteral("now")});
    REQUIRE(spinUntil([&]() {
        return !storeB.hasPageConflict(page1Id) && storeB.getPageContentMarkdown(page1Id) == daemonEditMd;
    }, 15000));

    // 11. Unpair Peer B, verify blocked reconnect rejection, and unblock.
    QSignalSpy blockedSpy(&peerB, &SyncController::blockedByPeer);
    QSignalSpy removedSpy(&peerB, &SyncController::pairingRemovedByPeer);
    const QJsonObject unpairRes = runCtlJson(
        wsA, rtBase, env,
        {QStringLiteral("sync"), QStringLiteral("unpair"), QStringLiteral("--id"), peerBId},
        &ctlExit);
    REQUIRE(ctlExit == 0);
    CHECK(unpairRes.value(QStringLiteral("unpaired")).toBool());

    REQUIRE(spinUntil([&]() {
        int code = -1;
        const auto s = runCtlJson(wsA, rtBase, env, {QStringLiteral("sync"), QStringLiteral("status")}, &code);
        return code == 0
            && s.value(QStringLiteral("pairedDeviceCount")).toInt() == 0
            && s.value(QStringLiteral("peerCount")).toInt() == 0
            && removedSpy.count() >= 1;
    }, 10000));

    // Subsequent reconnect/pairing attempt from Peer B is rejected as blocked.
    peerB.requestDevicePairing(daemonId, QStringLiteral("127.0.0.1"), daemonPort);
    REQUIRE(spinUntil([&]() { return blockedSpy.count() >= 1; }, 10000));
    const QJsonObject blockedPairList = runCtlJson(wsA, rtBase, env, {QStringLiteral("sync"), QStringLiteral("pair"), QStringLiteral("list")}, &ctlExit);
    REQUIRE(ctlExit == 0);
    CHECK(blockedPairList.value(QStringLiteral("requests")).toArray().isEmpty());

    const QJsonObject unblockRes = runCtlJson(
        wsA, rtBase, env,
        {QStringLiteral("sync"), QStringLiteral("unblock"), QStringLiteral("--id"), peerBId},
        &ctlExit);
    REQUIRE(ctlExit == 0);
    CHECK(unblockRes.value(QStringLiteral("unblocked")).toBool());

    // After unblock, a fresh pairing request is queued again.
    REQUIRE(peerB.requestDevicePairingByHost(QStringLiteral("127.0.0.1"), daemonPort));
    REQUIRE(spinUntil([&]() {
        int code = -1;
        const auto obj = runCtlJson(wsA, rtBase, env, {QStringLiteral("sync"), QStringLiteral("pair"), QStringLiteral("list")}, &code);
        if (code != 0) return false;
        for (const auto& entry : obj.value(QStringLiteral("requests")).toArray()) {
            if (entry.toObject().value(QStringLiteral("deviceId")).toString() == peerBId) {
                return true;
            }
        }
        return false;
    }, 10000));

    peerB.shutdownWorkspaceSession();
    storeB.closeDatabase();
    daemon.stopWait();
}

TEST_CASE("SyncServicePolicy: TTL expiry, bounded pending queue, direct-share rejection, and clean shutdown", "[daemon][sync]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());

    auto makeHostConfig = [&](int ttlSec, int maxPending) {
        SyncPolicyConfig cfg;
        cfg.enabled = true;
        cfg.deviceName = QStringLiteral("HostNode");
        cfg.bindAddress = QStringLiteral("127.0.0.1");
        cfg.port = 0;
        cfg.allowPortFallback = false;
        cfg.discovery = false;
        cfg.autoSync = true;
        cfg.pairingRequestTtlSec = ttlSec;
        cfg.maxPendingPairings = maxPending;
        cfg.incomingDirectShares = QStringLiteral("reject");
        cfg.stateDir = dir.filePath(QStringLiteral("host-state"));
        return cfg;
    };

    SECTION("Pending pairing request expires after pairingRequestTtlSec") {
        DataStore hostStore;
        SyncController hostCtrl(&hostStore);
        configureInProcessPeer(hostStore, hostCtrl, dir.filePath(QStringLiteral("host1-ws")),
                               dir.filePath(QStringLiteral("host1-id.ini")),
                               QStringLiteral("Host Workspace"), QStringLiteral("HostNode"));

        SyncServicePolicy policy(&hostStore, &hostCtrl, makeHostConfig(1, 2));
        QString err;
        if (!policy.start(&err)) {
            SKIP("TCP listen not permitted in this environment");
        }
        const int hostPort = hostCtrl.listeningPort();
        REQUIRE(hostPort > 0);
        const QString hostId = hostCtrl.localDeviceId();

        DataStore peerStore;
        SyncController peerCtrl(&peerStore);
        configureInProcessPeer(peerStore, peerCtrl, dir.filePath(QStringLiteral("peer1-ws")),
                               dir.filePath(QStringLiteral("peer1-id.ini")),
                               QStringLiteral("Peer1"), QStringLiteral("Peer1"));
        REQUIRE(peerCtrl.startSync());

        QSignalSpy respSpy(&peerCtrl, &SyncController::pairingResponseReceived);
        QSignalSpy pendingSpy(&policy, &SyncServicePolicy::pendingRequestsChanged);

        REQUIRE(peerCtrl.requestDevicePairingByHost(QStringLiteral("127.0.0.1"), hostPort));
        REQUIRE(spinUntil([&]() { return policy.listPendingRequests().size() == 1; }, 5000));

        // Wait past the 1s TTL so the request expires and is rejected cleanly.
        QTest::qWait(1300);
        CHECK(policy.listPendingRequests().isEmpty());
        CHECK(pendingSpy.count() >= 2);
        REQUIRE(spinUntil([&]() { return respSpy.count() >= 1; }, 5000));
        CHECK(respSpy.at(0).at(0).toString() == hostId);
        CHECK(respSpy.at(0).at(1).toBool() == false);
        CHECK(respSpy.at(0).at(2).toString() == QStringLiteral("expired"));

        peerCtrl.shutdownWorkspaceSession();
        peerStore.closeDatabase();

        policy.shutdown(2000);
        CHECK_FALSE(hostCtrl.isSyncing());
        hostStore.closeDatabase();
    }

    SECTION("Bounded pending queue rejects overflow with busy and direct shares are rejected") {
        DataStore hostStore;
        SyncController hostCtrl(&hostStore);
        configureInProcessPeer(hostStore, hostCtrl, dir.filePath(QStringLiteral("host2-ws")),
                               dir.filePath(QStringLiteral("host2-id.ini")),
                               QStringLiteral("Host Workspace"), QStringLiteral("HostNode"));

        SyncServicePolicy boundedPolicy(&hostStore, &hostCtrl, makeHostConfig(60, 2));
        QString err;
        if (!boundedPolicy.start(&err)) {
            SKIP("TCP listen not permitted in this environment");
        }
        const int boundedPort = hostCtrl.listeningPort();
        REQUIRE(boundedPort > 0);
        const zinc::Uuid hostUuid = *zinc::Uuid::parse(hostCtrl.localDeviceId().toStdString());

        auto makePeerManager = [&](const QString& name) {
            const auto id = zinc::Uuid::generate();
            auto mgr = std::make_unique<zinc::network::SyncManager>();
            mgr->initialize(zinc::crypto::generate_keypair(), QStringLiteral("PeerWs"), name, id, QStringLiteral("User"));
            mgr->setCompatibilityInfo(QString(), DataStore::kCurrentSchemaVersion);
            REQUIRE(mgr->start(0));
            return std::make_pair(id, std::move(mgr));
        };

        auto [id1, mgr1] = makePeerManager(QStringLiteral("Peer1"));
        auto [id2, mgr2] = makePeerManager(QStringLiteral("Peer2"));
        auto [id3, mgr3] = makePeerManager(QStringLiteral("Peer3"));

        const auto sendPairFrom = [&](zinc::network::SyncManager& mgr) {
            mgr.connectToEndpoint(hostUuid, QStringLiteral("127.0.0.1"), static_cast<uint16_t>(boundedPort), false, true);
            REQUIRE(spinUntil([&]() { return mgr.isPeerReadyForPairing(hostUuid); }, 5000));
            mgr.sendPairingRequest(hostUuid);
        };

        sendPairFrom(*mgr1);
        sendPairFrom(*mgr2);
        REQUIRE(spinUntil([&]() { return boundedPolicy.listPendingRequests().size() == 2; }, 5000));

        QSignalSpy busySpy(mgr3.get(), &zinc::network::SyncManager::pairingResponseReceived);
        sendPairFrom(*mgr3);
        REQUIRE(spinUntil([&]() { return busySpy.count() >= 1; }, 5000));
        CHECK(busySpy.at(0).at(1).toBool() == false);
        CHECK(busySpy.at(0).at(2).toString() == QStringLiteral("busy"));
        CHECK(boundedPolicy.listPendingRequests().size() == 2);

        // Direct share rejection when incomingDirectShares == "reject".
        QSignalSpy shareRespSpy(mgr1.get(), &zinc::network::SyncManager::directShareResponseReceived);
        const QString channelId = QStringLiteral("chan-1");
        mgr1->sendDirectShareRequest(hostUuid, channelId, QStringLiteral("Sender"));
        REQUIRE(spinUntil([&]() { return shareRespSpy.count() >= 1; }, 5000));
        CHECK(shareRespSpy.at(0).at(3).toBool() == false); // accepted == false
        CHECK(shareRespSpy.at(0).at(5).toString() == QStringLiteral("rejected"));

        // Clean shutdown before closing store.
        boundedPolicy.shutdown(2000);
        CHECK_FALSE(hostCtrl.isSyncing());
        hostStore.closeDatabase();
    }
}

namespace {

// The local mirror of a page another user shares, or an empty string.
QString mirrorOf(DataStore& store, const QString& sourcePageId) {
    for (const auto& entry : store.getAllPages()) {
        const auto map = entry.toMap();
        if (map.value(QStringLiteral("sourcePageId")).toString() == sourcePageId) {
            return map.value(QStringLiteral("pageId")).toString();
        }
    }
    return {};
}

bool mirrorIsActive(DataStore& store, const QString& sourcePageId) {
    const auto mirror = mirrorOf(store, sourcePageId);
    if (mirror.isEmpty()) return false;
    const auto state = store.pageShareState(mirror);
    return state.value(QStringLiteral("isIncomingSharedPage")).toBool()
        && state.value(QStringLiteral("shareState")).toString() != QLatin1String("revoked");
}

} // namespace

TEST_CASE("Daemon contact sharing: zincctl shares one notebook with another user, not the workspace",
          "[daemon][share][sync]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto env = headlessSyncEnv(dir);
    const QString rtBase = dir.filePath(QStringLiteral("rt"));
    const QString wsA = dir.filePath(QStringLiteral("wsA"));
    const QString stateA = dir.filePath(QStringLiteral("stateA"));
    const QString configPath = dir.filePath(QStringLiteral("zincd.ini"));
    {
        QFile cfg(configPath);
        REQUIRE(cfg.open(QIODevice::WriteOnly));
        cfg.write("[sync]\nincomingDirectShares=queue\nreconnectMinMs=200\nreconnectMaxMs=1000\n");
    }

    REQUIRE(runProcessPumping(QStringLiteral(ZINCD_BINARY_PATH), {QStringLiteral("--init-workspace"), wsA}, env).exitCode == kExitOk);
    SyncDaemonGuard daemon(wsA, stateA, rtBase, env);
    daemon.start(QStringLiteral("DaemonNode"),
                 {QStringLiteral("--config"), configPath, QStringLiteral("--user-name"), QStringLiteral("Daemon User")});
    const auto status = daemon.waitReadyAndSyncing();
    const int daemonPort = status.value(QStringLiteral("sync")).toObject().value(QStringLiteral("listeningPort")).toInt();
    CHECK(status.value(QStringLiteral("sync")).toObject().value(QStringLiteral("userName")).toString()
          == QStringLiteral("Daemon User"));
    REQUIRE(daemonPort > 0);

    int code = -1;
    const QJsonObject idObj = runCtlJson(wsA, rtBase, env, {QStringLiteral("sync"), QStringLiteral("identity")}, &code);
    REQUIRE(code == 0);
    const QString daemonId = idObj.value(QStringLiteral("deviceId")).toString();
    CHECK(idObj.value(QStringLiteral("userName")).toString() == QStringLiteral("Daemon User"));

    // Workspace content on the daemon: one notebook to share, one that must stay private.
    const auto apiResult = [&](const QString& id, const QString& method, const QJsonObject& params) {
        int apiExit = -1;
        const auto resp = callApi(wsA, rtBase, env, id, method, params, &apiExit);
        INFO(QJsonDocument(resp).toJson().toStdString());
        REQUIRE(apiExit == 0);
        return resp.value(QStringLiteral("result")).toObject();
    };
    const auto sharedNb = apiResult(QStringLiteral("nb1"), QStringLiteral("notebooks.create"),
                                    {{QStringLiteral("name"), QStringLiteral("Shared")}})
                              .value(QStringLiteral("notebookId")).toString();
    const auto privateNb = apiResult(QStringLiteral("nb2"), QStringLiteral("notebooks.create"),
                                     {{QStringLiteral("name"), QStringLiteral("Private")}})
                               .value(QStringLiteral("notebookId")).toString();
    const auto makePage = [&](const QString& reqId, const QString& title, const QString& nb, const QString& md) {
        const auto pageId = apiResult(reqId, QStringLiteral("pages.create"),
                                      {{QStringLiteral("title"), title}, {QStringLiteral("notebookId"), nb}})
                                .value(QStringLiteral("pageId")).toString();
        const auto rev = apiResult(reqId + QStringLiteral("-get"), QStringLiteral("pages.get"),
                                   {{QStringLiteral("pageId"), pageId}})
                             .value(QStringLiteral("page")).toObject().value(QStringLiteral("revision")).toString();
        apiResult(reqId + QStringLiteral("-md"), QStringLiteral("pages.setMarkdown"),
                  {{QStringLiteral("pageId"), pageId}, {QStringLiteral("expectedRevision"), rev},
                   {QStringLiteral("markdown"), md}, {QStringLiteral("flush"), true}});
        return pageId;
    };
    const auto sharedPage = makePage(QStringLiteral("p1"), QStringLiteral("Trip plan"), sharedNb,
                                     QStringLiteral("# Trip plan\n\nPack boots.\n"));
    const auto privatePage = makePage(QStringLiteral("p2"), QStringLiteral("Diary"), privateNb,
                                      QStringLiteral("# Diary\n\nSecret.\n"));

    // Another user's desktop: its own workspace, with the C++ share service the desktop UI runs.
    DataStore storeB;
    SyncController peerB(&storeB);
    configureInProcessPeer(storeB, peerB, dir.filePath(QStringLiteral("wsB")),
                           dir.filePath(QStringLiteral("peerB-identity.ini")),
                           QStringLiteral("Desk Workspace"), QStringLiteral("DeskNode"));
    if (!peerB.startSync() || peerB.listeningPort() <= 0) {
        SKIP("TCP listen not permitted in this environment");
    }
    ShareContactService sharesB(&peerB);
    const QString userId = peerB.localDeviceId();

    // 1. The user asks the daemon to share; zincd queues it until approved with zincctl.
    QSignalSpy responsesB(&peerB, &SyncController::directShareResponseReceived);
    const auto channel = peerB.requestDirectShare(daemonId, QStringLiteral("127.0.0.1"), daemonPort,
                                                  QStringLiteral("Desk User"));
    REQUIRE_FALSE(channel.isEmpty());
    REQUIRE(spinUntil([&]() {
        const auto obj = runCtlJson(wsA, rtBase, env, {QStringLiteral("sync"), QStringLiteral("pair"), QStringLiteral("list")}, &code);
        for (const auto& r : obj.value(QStringLiteral("requests")).toArray()) {
            const auto o = r.toObject();
            if (o.value(QStringLiteral("kind")).toString() == QLatin1String("direct-share")
                && o.value(QStringLiteral("deviceId")).toString() == userId) {
                return true;
            }
        }
        return false;
    }));
    runCtlJson(wsA, rtBase, env, {QStringLiteral("sync"), QStringLiteral("pair"), QStringLiteral("approve"),
                                  QStringLiteral("--id"), userId}, &code);
    REQUIRE(code == 0);
    REQUIRE(spinUntil([&]() { return responsesB.count() >= 1; }));
    const auto response = responsesB.at(0);
    CHECK(response.at(2).toString() == QStringLiteral("Daemon User"));
    REQUIRE(response.at(3).toBool());
    // The user's side stores the contact as SharedUserPairingDialog does.
    storeB.saveSharedContact(daemonId, response.at(2).toString(), response.at(1).toString(), channel,
                             response.at(7).toString(), response.at(8).toInt());

    const auto contacts = runCtlJson(wsA, rtBase, env, {QStringLiteral("share"), QStringLiteral("contacts")}, &code);
    REQUIRE(code == 0);
    CHECK(contacts.value(QStringLiteral("userName")).toString() == QStringLiteral("Daemon User"));
    REQUIRE(contacts.value(QStringLiteral("contacts")).toArray().size() == 1);
    const auto contact = contacts.value(QStringLiteral("contacts")).toArray().first().toObject();
    CHECK(contact.value(QStringLiteral("contactId")).toString() == userId);
    CHECK(contact.value(QStringLiteral("displayName")).toString() == QStringLiteral("Desk User"));

    // Nothing is granted yet, so nothing arrives.
    QTest::qWait(500);
    CHECK(mirrorOf(storeB, sharedPage).isEmpty());

    // 2. Grant the notebook by name: its pages arrive, the private notebook does not, and
    //    neither side became a paired sync device.
    const auto grant = runCtlJson(wsA, rtBase, env, {QStringLiteral("share"), QStringLiteral("grant"),
                                                     QStringLiteral("--contact"), userId,
                                                     QStringLiteral("--notebook"), QStringLiteral("Shared"),
                                                     QStringLiteral("--mode"), QStringLiteral("edit")}, &code);
    REQUIRE(code == 0);
    CHECK(grant.value(QStringLiteral("id")).toString() == sharedNb);
    REQUIRE(spinUntil([&]() { return mirrorIsActive(storeB, sharedPage); }));
    CHECK(peerB.peerUserName(daemonId) == QStringLiteral("Daemon User"));
    const auto mirror = mirrorOf(storeB, sharedPage);
    CHECK(storeB.getPage(mirror).value(QStringLiteral("shareOwnerName")).toString() == QStringLiteral("Daemon User"));
    CHECK(storeB.getPageContentMarkdown(mirror).contains(QStringLiteral("Pack boots.")));
    CHECK(mirrorOf(storeB, privatePage).isEmpty());
    CHECK(storeB.getPairedDevices().isEmpty());
    CHECK(runCtlJson(wsA, rtBase, env, {QStringLiteral("sync"), QStringLiteral("status")}, &code)
              .value(QStringLiteral("pairedDevices")).toArray().isEmpty());

    const auto grants = runCtlJson(wsA, rtBase, env, {QStringLiteral("share"), QStringLiteral("grants"),
                                                      QStringLiteral("--contact"), userId}, &code);
    REQUIRE(code == 0);
    REQUIRE(grants.value(QStringLiteral("grants")).toArray().size() == 1);
    CHECK(grants.value(QStringLiteral("grants")).toArray().first().toObject().value(QStringLiteral("accessMode")).toString()
          == QStringLiteral("edit"));

    // 3. With edit access, the user's change comes back to the daemon's page.
    REQUIRE(storeB.savePageContentMarkdown(mirror, QStringLiteral("# Trip plan\n\nPack boots and a map.\n")));
    REQUIRE(spinUntil([&]() {
        int c = -1;
        const auto got = callApi(wsA, rtBase, env, QStringLiteral("get-shared"), QStringLiteral("pages.get"),
                                 QJsonObject{{QStringLiteral("pageId"), sharedPage}}, &c);
        return c == 0 && got.value(QStringLiteral("result")).toObject().value(QStringLiteral("markdown"))
                             .toString().contains(QStringLiteral("and a map"));
    }));

    // 4. Revoking the notebook revokes the user's mirror.
    runCtlJson(wsA, rtBase, env, {QStringLiteral("share"), QStringLiteral("revoke"), QStringLiteral("--contact"), userId,
                                  QStringLiteral("--notebook"), sharedNb}, &code);
    REQUIRE(code == 0);
    REQUIRE(spinUntil([&]() { return !mirrorIsActive(storeB, sharedPage); }));

    // 5. Remove the contact on both sides, then let the daemon ask by host instead.
    runCtlJson(wsA, rtBase, env, {QStringLiteral("share"), QStringLiteral("remove"), QStringLiteral("--contact"), userId}, &code);
    REQUIRE(code == 0);
    storeB.removeSharedContact(daemonId);
    CHECK(runCtlJson(wsA, rtBase, env, {QStringLiteral("share"), QStringLiteral("contacts")}, &code)
              .value(QStringLiteral("contacts")).toArray().isEmpty());

    QSignalSpy requestsB(&peerB, &SyncController::directShareRequestReceived);
    const auto requested = runCtlJson(wsA, rtBase, env, {QStringLiteral("share"), QStringLiteral("request"),
                                                         QStringLiteral("--host"), QStringLiteral("127.0.0.1"),
                                                         QStringLiteral("--port"), QString::number(peerB.listeningPort())}, &code);
    REQUIRE(code == 0);
    const auto channel2 = requested.value(QStringLiteral("shareChannelId")).toString();
    REQUIRE_FALSE(channel2.isEmpty());
    REQUIRE(spinUntil([&]() { return requestsB.count() >= 1; }));
    const auto req = requestsB.at(0);
    CHECK(req.at(0).toString() == daemonId); // learned from the Hello
    CHECK(req.at(2).toString() == QStringLiteral("Daemon User"));
    CHECK(req.at(5).toString() == channel2);
    // The user accepts as the desktop Share Request dialog does.
    REQUIRE(peerB.respondToDirectShare(daemonId, channel2, QStringLiteral("Desk User"), true, false, QString()));
    storeB.saveSharedContact(daemonId, req.at(2).toString(), req.at(1).toString(), channel2,
                             req.at(3).toString(), req.at(4).toInt());

    REQUIRE(spinUntil([&]() {
        const auto obj = runCtlJson(wsA, rtBase, env, {QStringLiteral("share"), QStringLiteral("contacts")}, &code);
        const auto out = obj.value(QStringLiteral("outgoingRequests")).toArray();
        return obj.value(QStringLiteral("contacts")).toArray().size() == 1 && !out.isEmpty()
            && out.last().toObject().value(QStringLiteral("state")).toString() == QLatin1String("accepted");
    }));
    runCtlJson(wsA, rtBase, env, {QStringLiteral("share"), QStringLiteral("grant"), QStringLiteral("--contact"), userId,
                                  QStringLiteral("--page"), sharedPage}, &code);
    REQUIRE(code == 0);
    REQUIRE(spinUntil([&]() { return mirrorIsActive(storeB, sharedPage); }));
    CHECK(mirrorOf(storeB, privatePage).isEmpty());

    // 5b. Peer B can also share a page back to the daemon after accepting 'share request'.
    const auto peerSharedPage = storeB.createPage(QStringLiteral("From Desk"), QString(), QString(), 0, 0);
    REQUIRE(storeB.savePageContentMarkdown(peerSharedPage, QStringLiteral("# From Desk\n\nHello daemon.\n")));
    storeB.setPageShareAccess(peerSharedPage, daemonId, QStringLiteral("view"));
    REQUIRE(spinUntil([&]() {
        int c = -1;
        const auto listed = callApi(wsA, rtBase, env, QStringLiteral("list-from-desk"), QStringLiteral("pages.list"),
                                    QJsonObject{}, &c);
        if (c != 0) return false;
        for (const auto& entry : listed.value(QStringLiteral("result")).toObject().value(QStringLiteral("pages")).toArray()) {
            if (entry.toObject().value(QStringLiteral("title")).toString() == QStringLiteral("From Desk")) {
                return true;
            }
        }
        return false;
    }));

    // 6. Argument errors are reported, not guessed at.
    const auto ctl = [&](const QStringList& args) {
        return runProcessPumping(QStringLiteral(ZINCCTL_BINARY_PATH),
                                 QStringList{QStringLiteral("--workspace"), wsA, QStringLiteral("--runtime-dir"), rtBase} + args,
                                 env).exitCode;
    };
    CHECK(ctl({QStringLiteral("share"), QStringLiteral("grant"), QStringLiteral("--notebook"), QStringLiteral("Shared")}) == kExitConfigError);
    CHECK(ctl({QStringLiteral("share"), QStringLiteral("grant"), QStringLiteral("--contact"), userId,
               QStringLiteral("--notebook"), QStringLiteral("Shared"), QStringLiteral("--page"), sharedPage}) == kExitConfigError);
    CHECK(ctl({QStringLiteral("share"), QStringLiteral("grant"), QStringLiteral("--contact"), userId,
               QStringLiteral("--notebook"), QStringLiteral("Shared"), QStringLiteral("--mode"), QStringLiteral("admin")}) == kExitConfigError);
    CHECK(ctl({QStringLiteral("sync"), QStringLiteral("status"), QStringLiteral("--contact"), userId}) == kExitConfigError);
    CHECK(ctl({QStringLiteral("share"), QStringLiteral("grant"), QStringLiteral("--contact"), QStringLiteral("nobody"),
               QStringLiteral("--notebook"), QStringLiteral("Shared")}) == 1);
    CHECK(ctl({QStringLiteral("share"), QStringLiteral("grant"), QStringLiteral("--contact"), userId,
               QStringLiteral("--notebook"), QStringLiteral("No such notebook")}) == 1);

    sharesB.setEnabled(false);
    peerB.shutdownWorkspaceSession();
    storeB.closeDatabase();
    daemon.stopWait();
}

TEST_CASE("zincctl help exits 0 and prints usage text", "[daemon][sync][cli]") {
    const auto res = runProcessPumping(QStringLiteral(ZINCCTL_BINARY_PATH),
                                       {QStringLiteral("help")},
                                       QProcessEnvironment::systemEnvironment());
    CHECK(res.exitCode == 0);
    CHECK(res.stdoutBytes.contains("Usage: zincctl"));
    CHECK(res.stdoutBytes.contains("help"));
    CHECK(res.stdoutBytes.contains("share request"));
}

TEST_CASE("zincd without --user-name advertises device name instead of 'This Device'", "[daemon][sync][share]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto env = headlessSyncEnv(dir);
    const QString ws = dir.filePath(QStringLiteral("ws"));
    const QString rt = dir.filePath(QStringLiteral("rt"));
    const QString state = dir.filePath(QStringLiteral("state"));
    REQUIRE(runProcessPumping(QStringLiteral(ZINCD_BINARY_PATH), {QStringLiteral("--init-workspace"), ws}, env).exitCode == kExitOk);
    SyncDaemonGuard daemon(ws, state, rt, env);
    daemon.start(QStringLiteral("server-box"));
    const auto status = daemon.waitReadyAndSyncing();
    CHECK(status.value(QStringLiteral("sync")).toObject().value(QStringLiteral("userName")).toString()
          == QStringLiteral("server-box"));

    int code = -1;
    const auto identity = runCtlJson(ws, rt, env, {QStringLiteral("sync"), QStringLiteral("identity")}, &code);
    REQUIRE(code == 0);
    CHECK(identity.value(QStringLiteral("userName")).toString() == QStringLiteral("server-box"));

    const auto contacts = runCtlJson(ws, rt, env, {QStringLiteral("share"), QStringLiteral("contacts")}, &code);
    REQUIRE(code == 0);
    CHECK(contacts.value(QStringLiteral("userName")).toString() == QStringLiteral("server-box"));
    daemon.stopWait();
}

TEST_CASE("zincd reads [user] display_name from Zinc.conf and updates existing share contact on reconnect",
          "[daemon][sync][share]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto env = headlessSyncEnv(dir);
    const QString rt = dir.filePath(QStringLiteral("rt"));
    const QString ws = dir.filePath(QStringLiteral("ws"));
    const QString state = dir.filePath(QStringLiteral("state"));
    const QString zincConfDir = dir.filePath(QStringLiteral("xdg-config/Zinc"));
    REQUIRE(QDir().mkpath(zincConfDir));

    REQUIRE(runProcessPumping(QStringLiteral(ZINCD_BINARY_PATH), {QStringLiteral("--init-workspace"), ws}, env).exitCode == kExitOk);

    // First start without any user name configured in Zinc.conf.
    SyncDaemonGuard daemon(ws, state, rt, env);
    daemon.start(QStringLiteral("server-box"));
    const auto status1 = daemon.waitReadyAndSyncing();
    const int daemonPort1 = status1.value(QStringLiteral("sync")).toObject().value(QStringLiteral("listeningPort")).toInt();
    REQUIRE(daemonPort1 > 0);
    CHECK(status1.value(QStringLiteral("sync")).toObject().value(QStringLiteral("userName")).toString()
          == QStringLiteral("server-box"));

    int code = -1;
    const QString daemonId = runCtlJson(ws, rt, env, {QStringLiteral("sync"), QStringLiteral("identity")}, &code)
                                 .value(QStringLiteral("deviceId")).toString();
    REQUIRE(code == 0);
    REQUIRE_FALSE(daemonId.isEmpty());
    daemon.stopWait();

    // Desktop peer already has the daemon stored as a share contact under its device name.
    DataStore storeB;
    SyncController peerB(&storeB);
    configureInProcessPeer(storeB, peerB, dir.filePath(QStringLiteral("wsB")),
                           dir.filePath(QStringLiteral("peerB-identity.ini")),
                           QStringLiteral("Desk Workspace"), QStringLiteral("DeskNode"));
    if (!peerB.startSync() || peerB.listeningPort() <= 0) {
        SKIP("TCP listen not permitted in this environment");
    }
    ShareContactService sharesB(&peerB);

    // Configure [user] display_name in Zinc.conf (Qt QSettings path) and restart zincd.
    {
        QFile conf(QDir(zincConfDir).filePath(QStringLiteral("Zinc.conf")));
        REQUIRE(conf.open(QIODevice::WriteOnly | QIODevice::Truncate));
        conf.write("[user]\ndisplay_name=Zinc Server\n");
    }
    daemon.start(QStringLiteral("server-box"));
    const auto status2 = daemon.waitReadyAndSyncing();
    const int daemonPort2 = status2.value(QStringLiteral("sync")).toObject().value(QStringLiteral("listeningPort")).toInt();
    REQUIRE(daemonPort2 > 0);
    CHECK(status2.value(QStringLiteral("sync")).toObject().value(QStringLiteral("userName")).toString()
          == QStringLiteral("Zinc Server"));

    const auto identity2 = runCtlJson(ws, rt, env, {QStringLiteral("sync"), QStringLiteral("identity")}, &code);
    REQUIRE(code == 0);
    CHECK(identity2.value(QStringLiteral("userName")).toString() == QStringLiteral("Zinc Server"));

    const auto contacts2 = runCtlJson(ws, rt, env, {QStringLiteral("share"), QStringLiteral("contacts")}, &code);
    REQUIRE(code == 0);
    CHECK(contacts2.value(QStringLiteral("userName")).toString() == QStringLiteral("Zinc Server"));

    storeB.saveSharedContact(daemonId, QStringLiteral("server-box"), QStringLiteral("server-box"),
                             QStringLiteral("ch-reconnect"), QStringLiteral("127.0.0.1"), daemonPort2);

    const auto daemonDisplayName = [&]() -> QString {
        for (const auto& entry : storeB.getSharedUsers()) {
            const auto map = entry.toMap();
            if (map.value(QStringLiteral("contactId")).toString() == daemonId) {
                return map.value(QStringLiteral("displayName")).toString();
            }
        }
        return {};
    };
    REQUIRE(spinUntil([&]() { return daemonDisplayName() == QStringLiteral("Zinc Server"); }));
    CHECK(peerB.peerUserName(daemonId) == QStringLiteral("Zinc Server"));

    sharesB.setEnabled(false);
    peerB.shutdownWorkspaceSession();
    storeB.closeDatabase();
    daemon.stopWait();
}
