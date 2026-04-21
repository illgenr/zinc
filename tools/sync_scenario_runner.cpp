#include "ui/DataStore.hpp"
#include "ui/controllers/SyncController.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSettings>
#include <QSocketNotifier>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTextStream>
#include <QTimer>

#include <cstdio>
#include <functional>
#include <memory>
#include <unistd.h>

namespace {

QJsonObject errorResponse(const QString& id, const QString& message) {
    return {
        {QStringLiteral("id"), id},
        {QStringLiteral("ok"), false},
        {QStringLiteral("error"), message},
    };
}

QJsonObject okResponse(const QString& id, QJsonObject extra = {}) {
    extra.insert(QStringLiteral("id"), id);
    extra.insert(QStringLiteral("ok"), true);
    return extra;
}

void writeJsonLine(const QJsonObject& object) {
    const auto line = QJsonDocument(object).toJson(QJsonDocument::Compact);
    std::fwrite(line.constData(), 1, static_cast<size_t>(line.size()), stdout);
    std::fwrite("\n", 1, 1, stdout);
    std::fflush(stdout);
}

bool spinUntil(const std::function<bool()>& predicate, int timeoutMs) {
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

QString localDeviceId() {
    return QSettings().value(QStringLiteral("sync/device_id")).toString();
}

class ScenarioClient final : public QObject {
    Q_OBJECT

public:
    explicit ScenarioClient(QObject* parent = nullptr)
        : QObject(parent) {
        notifier_ = std::make_unique<QSocketNotifier>(STDIN_FILENO, QSocketNotifier::Read, this);
        connect(notifier_.get(), &QSocketNotifier::activated, this, &ScenarioClient::readCommand);
    }

private slots:
    void readCommand() {
        notifier_->setEnabled(false);
        QTextStream in(stdin, QIODevice::ReadOnly);
        const auto line = in.readLine();
        if (line.isNull()) {
            QCoreApplication::quit();
            return;
        }

        QJsonParseError parseError{};
        const auto doc = QJsonDocument::fromJson(line.toUtf8(), &parseError);
        if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
            writeJsonLine(errorResponse({}, QStringLiteral("Invalid JSON command")));
            notifier_->setEnabled(true);
            return;
        }

        const auto command = doc.object();
        const auto id = command.value(QStringLiteral("id")).toString();
        const auto name = command.value(QStringLiteral("cmd")).toString();
        writeJsonLine(handle(id, name, command));
        notifier_->setEnabled(true);
    }

private:
    QJsonObject handle(const QString& id, const QString& name, const QJsonObject& command) {
        if (name == QStringLiteral("init")) {
            store_ = zinc::ui::DataStore::create(nullptr, nullptr);
            if (!store_ || !store_->initialize()) {
                return errorResponse(id, QStringLiteral("DataStore initialization failed"));
            }
            if (command.value(QStringLiteral("reset")).toBool(true) && !store_->resetDatabase()) {
                return errorResponse(id, QStringLiteral("DataStore reset failed"));
            }

            controller_ = std::make_unique<zinc::ui::SyncController>();
            controller_->setDataStore(store_);
            controller_->setLocalAutoSyncEnabled(true);

            connect(controller_.get(), &zinc::ui::SyncController::peerApprovalRequired,
                    this, [this](const QString& deviceId,
                                  const QString& deviceName,
                                  const QString&,
                                  int) {
                        if (store_) {
                            store_->savePairedDevice(deviceId, deviceName, workspace_);
                        }
                        QMetaObject::invokeMethod(controller_.get(), [controller = controller_.get(), deviceId]() {
                            controller->approvePeer(deviceId, true);
                        }, Qt::QueuedConnection);
                    });
            connect(controller_.get(), &zinc::ui::SyncController::peerHelloReceived,
                    this, [this](const QString& deviceId,
                                  const QString& deviceName,
                                  const QString&,
                                  const QString& host,
                                  int port) {
                        if (!store_) return;
                        store_->savePairedDevice(deviceId, deviceName, workspace_);
                        store_->setPairedDevicePreferredEndpoint(deviceId, host, port);
                    });

            workspace_ = command.value(QStringLiteral("workspace")).toString(QStringLiteral("Scenario Workspace"));
            const auto device = command.value(QStringLiteral("device")).toString(QStringLiteral("Scenario Client"));
            if (!controller_->configure(workspace_, device)) {
                return errorResponse(id, QStringLiteral("Sync configure failed"));
            }
            return okResponse(id, {{QStringLiteral("deviceId"), localDeviceId()}});
        }

        if (!store_ || !controller_) {
            return errorResponse(id, QStringLiteral("Client is not initialized"));
        }

        if (name == QStringLiteral("deviceId")) {
            return okResponse(id, {{QStringLiteral("deviceId"), localDeviceId()}});
        }
        if (name == QStringLiteral("trustPeer")) {
            store_->savePairedDevice(command.value(QStringLiteral("deviceId")).toString(),
                                     command.value(QStringLiteral("deviceName")).toString(),
                                     workspace_);
            return okResponse(id);
        }
        if (name == QStringLiteral("startSync")) {
            if (!controller_->startSync()) {
                return errorResponse(id, QStringLiteral("startSync failed"));
            }
            return okResponse(id, {{QStringLiteral("port"), controller_->listeningPort()}});
        }
        if (name == QStringLiteral("connect")) {
            controller_->connectToPeer(command.value(QStringLiteral("deviceId")).toString(),
                                       command.value(QStringLiteral("host")).toString(QStringLiteral("127.0.0.1")),
                                       command.value(QStringLiteral("port")).toInt());
            return okResponse(id);
        }
        if (name == QStringLiteral("awaitPeerCount")) {
            const auto count = command.value(QStringLiteral("count")).toInt(1);
            const auto timeoutMs = command.value(QStringLiteral("timeoutMs")).toInt(5000);
            const bool ok = spinUntil([&]() { return controller_->peerCount() >= count; }, timeoutMs);
            return ok ? okResponse(id, {{QStringLiteral("peerCount"), controller_->peerCount()}})
                      : errorResponse(id, QStringLiteral("Timed out waiting for peers"));
        }
        if (name == QStringLiteral("saveMarkdown")) {
            const auto pageId = command.value(QStringLiteral("pageId")).toString();
            const auto markdown = command.value(QStringLiteral("markdown")).toString();
            store_->savePageContentMarkdown(pageId, markdown);
            controller_->requestManualSync();
            controller_->flushPendingSend();
            return okResponse(id);
        }
        if (name == QStringLiteral("getMarkdown")) {
            const auto pageId = command.value(QStringLiteral("pageId")).toString();
            return okResponse(id, {{QStringLiteral("markdown"), store_->getPageContentMarkdown(pageId)}});
        }
        if (name == QStringLiteral("awaitMarkdown")) {
            const auto pageId = command.value(QStringLiteral("pageId")).toString();
            const auto markdown = command.value(QStringLiteral("markdown")).toString();
            const auto timeoutMs = command.value(QStringLiteral("timeoutMs")).toInt(3000);
            const bool ok = spinUntil([&]() {
                return store_->getPageContentMarkdown(pageId) == markdown;
            }, timeoutMs);
            return ok ? okResponse(id)
                      : errorResponse(id,
                                      QStringLiteral("Timed out waiting for markdown; actual=") +
                                          store_->getPageContentMarkdown(pageId) +
                                          QStringLiteral(" actualLen=") +
                                          QString::number(store_->getPageContentMarkdown(pageId).size()) +
                                          QStringLiteral(" expectedLen=") +
                                          QString::number(markdown.size()));
        }
        if (name == QStringLiteral("stop")) {
            controller_->stopSync();
            return okResponse(id);
        }
        if (name == QStringLiteral("quit")) {
            QTimer::singleShot(0, qApp, &QCoreApplication::quit);
            return okResponse(id);
        }

        return errorResponse(id, QStringLiteral("Unknown command: ") + name);
    }

    std::unique_ptr<QSocketNotifier> notifier_;
    zinc::ui::DataStore* store_ = nullptr;
    std::unique_ptr<zinc::ui::SyncController> controller_;
    QString workspace_;
};

class ChildProcess final {
public:
    ChildProcess(QString name, QString program, QString baseDir, QString tracePath)
        : name_(std::move(name)) {
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
        env.insert(QStringLiteral("ZINC_SYNC_DISABLE_DISCOVERY"), QStringLiteral("1"));
        env.insert(QStringLiteral("ZINC_DB_PATH"), baseDir + QStringLiteral("/") + name_ + QStringLiteral(".db"));
        env.insert(QStringLiteral("XDG_CONFIG_HOME"), baseDir + QStringLiteral("/") + name_ + QStringLiteral("-config"));
        env.insert(QStringLiteral("XDG_DATA_HOME"), baseDir + QStringLiteral("/") + name_ + QStringLiteral("-data"));
        env.insert(QStringLiteral("ZINC_SYNC_TRACE_DEVICE"), name_);
        if (!tracePath.isEmpty()) {
            env.insert(QStringLiteral("ZINC_SYNC_TRACE_PATH"), tracePath);
        }
        process_.setProcessEnvironment(env);
        process_.setProgram(program);
        process_.setArguments({QStringLiteral("--client")});
        process_.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        process_.start();
        if (!process_.waitForStarted(5000)) {
            qFatal("Failed to start scenario child");
        }
    }

    ~ChildProcess() {
        if (process_.state() != QProcess::NotRunning) {
            send({{QStringLiteral("cmd"), QStringLiteral("quit")}}, 1000);
            process_.waitForFinished(1000);
        }
        if (process_.state() != QProcess::NotRunning) {
            process_.kill();
            process_.waitForFinished(1000);
        }
    }

    QJsonObject send(QJsonObject command, int timeoutMs = 5000) {
        command.insert(QStringLiteral("id"), QString::number(++next_id_));
        const auto request = QJsonDocument(command).toJson(QJsonDocument::Compact);
        process_.write(request);
        process_.write("\n");
        process_.waitForBytesWritten(timeoutMs);

        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() <= timeoutMs) {
            if (process_.canReadLine() || process_.waitForReadyRead(25)) {
                while (process_.canReadLine()) {
                    const auto line = process_.readLine().trimmed();
                    QJsonParseError err{};
                    const auto doc = QJsonDocument::fromJson(line, &err);
                    if (err.error == QJsonParseError::NoError && doc.isObject()) {
                        const auto response = doc.object();
                        if (response.value(QStringLiteral("id")).toString() == command.value(QStringLiteral("id")).toString()) {
                            return response;
                        }
                    }
                }
            }
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        }
        return errorResponse(command.value(QStringLiteral("id")).toString(),
                             QStringLiteral("Timed out waiting for child response"));
    }

    QString name() const { return name_; }

private:
    QString name_;
    QProcess process_;
    int next_id_ = 0;
};

QJsonObject defaultScenario() {
    return {
        {QStringLiteral("workspace"), QStringLiteral("Scenario Workspace")},
        {QStringLiteral("clients"), QJsonArray{QStringLiteral("A"), QStringLiteral("B")}},
        {QStringLiteral("steps"), QJsonArray{
             QJsonObject{
                 {QStringLiteral("client"), QStringLiteral("A")},
                 {QStringLiteral("cmd"), QStringLiteral("saveMarkdown")},
                 {QStringLiteral("pageId"), QStringLiteral("p1")},
                 {QStringLiteral("markdown"), QStringLiteral("h")},
             },
             QJsonObject{
                 {QStringLiteral("client"), QStringLiteral("B")},
                 {QStringLiteral("cmd"), QStringLiteral("awaitMarkdown")},
                 {QStringLiteral("pageId"), QStringLiteral("p1")},
                 {QStringLiteral("markdown"), QStringLiteral("h")},
                 {QStringLiteral("timeoutMs"), 5000},
             },
             QJsonObject{
                 {QStringLiteral("client"), QStringLiteral("A")},
                 {QStringLiteral("cmd"), QStringLiteral("saveMarkdown")},
                 {QStringLiteral("pageId"), QStringLiteral("p1")},
                 {QStringLiteral("markdown"), QStringLiteral("he")},
             },
             QJsonObject{
                 {QStringLiteral("client"), QStringLiteral("B")},
                 {QStringLiteral("cmd"), QStringLiteral("awaitMarkdown")},
                 {QStringLiteral("pageId"), QStringLiteral("p1")},
                 {QStringLiteral("markdown"), QStringLiteral("he")},
                 {QStringLiteral("timeoutMs"), 5000},
             },
         }},
    };
}

QJsonObject readScenario(const QString& path) {
    if (path.isEmpty()) {
        return defaultScenario();
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        qFatal("Failed to open scenario file");
    }
    QJsonParseError err{};
    const auto doc = QJsonDocument::fromJson(file.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        qFatal("Invalid scenario JSON");
    }
    return doc.object();
}

bool requireOk(const QString& label, const QJsonObject& response) {
    if (response.value(QStringLiteral("ok")).toBool()) {
        return true;
    }
    QTextStream(stderr) << label << ": " << response.value(QStringLiteral("error")).toString() << Qt::endl;
    return false;
}

int runScenario(const QJsonObject& scenario, const QString& program) {
    QTemporaryDir dir;
    if (!dir.isValid()) {
        QTextStream(stderr) << "Failed to create temporary scenario dir" << Qt::endl;
        return 2;
    }
    dir.setAutoRemove(false);

    const auto tracePath = dir.path() + QStringLiteral("/sync-trace.jsonl");
    const auto workspace = scenario.value(QStringLiteral("workspace")).toString(QStringLiteral("Scenario Workspace"));
    const auto clientsValue = scenario.value(QStringLiteral("clients")).toArray();

    std::map<QString, std::unique_ptr<ChildProcess>> clients;
    for (const auto& value : clientsValue) {
        const auto name = value.toString();
        clients.emplace(name, std::make_unique<ChildProcess>(name, program, dir.path(), tracePath));
    }
    if (clients.size() < 2) {
        QTextStream(stderr) << "Scenario requires at least two clients" << Qt::endl;
        return 2;
    }

    QJsonObject deviceIds;
    QJsonObject ports;
    for (auto& [name, child] : clients) {
        const auto response = child->send({
            {QStringLiteral("cmd"), QStringLiteral("init")},
            {QStringLiteral("workspace"), workspace},
            {QStringLiteral("device"), name},
            {QStringLiteral("reset"), true},
        });
        if (!requireOk(name + QStringLiteral(" init"), response)) return 1;
        deviceIds.insert(name, response.value(QStringLiteral("deviceId")).toString());
    }

    for (auto& [name, child] : clients) {
        for (auto it = clients.begin(); it != clients.end(); ++it) {
            if (it->first == name) continue;
            const auto response = child->send({
                {QStringLiteral("cmd"), QStringLiteral("trustPeer")},
                {QStringLiteral("deviceId"), deviceIds.value(it->first).toString()},
                {QStringLiteral("deviceName"), it->first},
            });
            if (!requireOk(name + QStringLiteral(" trustPeer"), response)) return 1;
        }
    }

    for (auto& [name, child] : clients) {
        const auto response = child->send({{QStringLiteral("cmd"), QStringLiteral("startSync")}});
        if (!requireOk(name + QStringLiteral(" startSync"), response)) return 1;
        ports.insert(name, response.value(QStringLiteral("port")).toInt());
    }

    auto first = clients.begin();
    for (auto it = std::next(clients.begin()); it != clients.end(); ++it) {
        const auto response = first->second->send({
            {QStringLiteral("cmd"), QStringLiteral("connect")},
            {QStringLiteral("deviceId"), deviceIds.value(it->first).toString()},
            {QStringLiteral("host"), QStringLiteral("127.0.0.1")},
            {QStringLiteral("port"), ports.value(it->first).toInt()},
        });
        if (!requireOk(first->first + QStringLiteral(" connect"), response)) return 1;
    }

    for (auto& [name, child] : clients) {
        const auto response = child->send({
            {QStringLiteral("cmd"), QStringLiteral("awaitPeerCount")},
            {QStringLiteral("count"), 1},
            {QStringLiteral("timeoutMs"), 8000},
        }, 9000);
        if (!requireOk(name + QStringLiteral(" awaitPeerCount"), response)) return 1;
    }

    for (const auto& value : scenario.value(QStringLiteral("steps")).toArray()) {
        const auto step = value.toObject();
        const auto clientName = step.value(QStringLiteral("client")).toString();
        auto it = clients.find(clientName);
        if (it == clients.end()) {
            QTextStream(stderr) << "Unknown scenario client: " << clientName << Qt::endl;
            return 2;
        }
        const auto response = it->second->send(step, step.value(QStringLiteral("timeoutMs")).toInt(5000) + 1000);
        if (!requireOk(clientName + QStringLiteral(" ") + step.value(QStringLiteral("cmd")).toString(), response)) {
            QTextStream(stderr) << "Trace path: " << tracePath << Qt::endl;
            return 1;
        }
    }

    QTextStream(stdout) << "Scenario passed. Trace: " << tracePath << Qt::endl;
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("zinc"));
    QCoreApplication::setApplicationName(QStringLiteral("zinc_sync_scenario_runner"));

    const auto args = QCoreApplication::arguments();
    if (args.contains(QStringLiteral("--client"))) {
        ScenarioClient client;
        return QCoreApplication::exec();
    }

    QString scenarioPath;
    for (int i = 1; i < args.size(); ++i) {
        if (args.at(i) == QStringLiteral("--scenario") && i + 1 < args.size()) {
            scenarioPath = args.at(++i);
        }
    }

    return runScenario(readScenario(scenarioPath), args.constFirst());
}

#include "sync_scenario_runner.moc"
