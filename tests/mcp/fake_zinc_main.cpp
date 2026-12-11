#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QThread>

#include <cstdio>

namespace {

void appendTrace(const QStringList& args, const QByteArray& stdinData) {
    const QString tracePath = qEnvironmentVariable("ZINC_FAKE_TRACE_FILE");
    if (tracePath.isEmpty()) {
        return;
    }
    QFile f(tracePath);
    if (f.open(QIODevice::WriteOnly | QIODevice::Append)) {
        const QJsonObject entry{
            {QStringLiteral("args"), QJsonArray::fromStringList(args)},
            {QStringLiteral("request"), QJsonDocument::fromJson(stdinData).object()},
        };
        f.write(QJsonDocument(entry).toJson(QJsonDocument::Compact));
        f.write("\n");
    }
}

int readCounter(const QString& statePath) {
    if (statePath.isEmpty()) {
        return 0;
    }
    QFile f(statePath);
    if (!f.open(QIODevice::ReadOnly)) {
        return 0;
    }
    return f.readAll().trimmed().toInt();
}

void writeCounter(const QString& statePath, int count) {
    if (statePath.isEmpty()) {
        return;
    }
    QFile f(statePath);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        f.write(QByteArray::number(count));
    }
}

int writeJsonResponse(const QJsonObject& obj, int exitCode) {
    const QByteArray bytes = QJsonDocument(obj).toJson(QJsonDocument::Compact) + "\n";
    std::fwrite(bytes.constData(), 1, static_cast<size_t>(bytes.size()), stdout);
    std::fflush(stdout);
    return exitCode;
}

QJsonObject makeDescribeResult(const QString& workspace, bool includeSearch = true, bool searchAvailable = true) {
    QJsonArray ops;
    if (includeSearch) {
        ops.append(QJsonObject{
            {QStringLiteral("name"), QStringLiteral("pages.search")},
            {QStringLiteral("available"), searchAvailable},
            {QStringLiteral("unavailableReason"), searchAvailable ? QJsonValue::Null : QJsonValue(QStringLiteral("missing-capability"))},
        });
    }
    ops.append(QJsonObject{
        {QStringLiteral("name"), QStringLiteral("pages.get")},
        {QStringLiteral("available"), true},
        {QStringLiteral("unavailableReason"), QJsonValue::Null},
    });
    ops.append(QJsonObject{
        {QStringLiteral("name"), QStringLiteral("notebooks.list")},
        {QStringLiteral("available"), true},
        {QStringLiteral("unavailableReason"), QJsonValue::Null},
    });
    for (const char* extraOp : {"pages.list", "pages.create", "pages.setMarkdown", "pages.rename",
                                "pages.move", "notebooks.create", "notebooks.rename"}) {
        ops.append(QJsonObject{
            {QStringLiteral("name"), QString::fromLatin1(extraOp)},
            {QStringLiteral("available"), true},
            {QStringLiteral("unavailableReason"), QJsonValue::Null},
        });
    }
    return QJsonObject{
        {QStringLiteral("apiVersion"), 1},
        {QStringLiteral("supportedVersions"), QJsonArray{1}},
        {QStringLiteral("application"), QJsonObject{{QStringLiteral("name"), QStringLiteral("Zinc")}, {QStringLiteral("version"), QStringLiteral("2.5.1")}}},
        {QStringLiteral("workspace"), workspace.isEmpty() ? QJsonValue::Null : QJsonValue(workspace)},
        {QStringLiteral("mode"), QStringLiteral("headless")},
        {QStringLiteral("capabilities"), QJsonArray{QStringLiteral("workspace.read"), QStringLiteral("document.read")}},
        {QStringLiteral("limits"), QJsonObject{{QStringLiteral("maxFrameBytes"), 8388608}}},
        {QStringLiteral("operations"), ops},
    };
}

} // namespace

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    QStringList args;
    for (int i = 1; i < argc; ++i) {
        args << QString::fromLocal8Bit(argv[i]);
    }

    QFile stdinFile;
    stdinFile.open(stdin, QIODevice::ReadOnly);
    const QByteArray stdinBytes = stdinFile.readAll();
    appendTrace(args, stdinBytes);

    if (qEnvironmentVariableIsSet("ZINC_FAKE_STDERR")) {
        const QByteArray errText = qEnvironmentVariable("ZINC_FAKE_STDERR").toUtf8();
        std::fwrite(errText.constData(), 1, static_cast<size_t>(errText.size()), stderr);
        std::fputc('\n', stderr);
        std::fflush(stderr);
    }

    const int sleepMs = qEnvironmentVariableIntValue("ZINC_FAKE_SLEEP_MS");
    if (sleepMs > 0) {
        QThread::msleep(static_cast<unsigned long>(sleepMs));
    }

    const QString mode = qEnvironmentVariable("ZINC_FAKE_MODE", QStringLiteral("ok"));

    if (mode == QLatin1String("hang")) {
        const QString childPidFile = qEnvironmentVariable("ZINC_FAKE_CHILD_PID_FILE");
        QProcess child;
        if (!childPidFile.isEmpty()) {
            child.start(QStringLiteral("/bin/sh"), {QStringLiteral("-c"), QStringLiteral("sleep 60")});
            if (child.waitForStarted(2000)) {
                QFile pf(childPidFile);
                if (pf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                    pf.write(QByteArray::number(child.processId()));
                }
            }
        }
        for (;;) {
            QThread::msleep(100);
        }
    }

    if (mode == QLatin1String("bad-json")) {
        std::puts("not-valid-json");
        std::fflush(stdout);
        return 1;
    }

    if (mode == QLatin1String("oversized-stdout")) {
        const QByteArray chunk(1024 * 1024, 'x');
        for (int i = 0; i < 10; ++i) {
            std::fwrite(chunk.constData(), 1, static_cast<size_t>(chunk.size()), stdout);
        }
        std::fflush(stdout);
        return 0;
    }

    if (qEnvironmentVariableIsSet("ZINC_FAKE_STDOUT")) {
        const QByteArray raw = qEnvironmentVariable("ZINC_FAKE_STDOUT").toUtf8();
        std::fwrite(raw.constData(), 1, static_cast<size_t>(raw.size()), stdout);
        std::fputc('\n', stdout);
        std::fflush(stdout);
        return qEnvironmentVariableIntValue("ZINC_FAKE_EXIT_CODE");
    }

    const QJsonObject req = QJsonDocument::fromJson(stdinBytes).object();
    const QJsonValue id = req.value(QStringLiteral("id"));
    const QString method = req.value(QStringLiteral("method")).toString();
    const QJsonObject params = req.value(QStringLiteral("params")).toObject();
    const QString reqWorkspace = req.value(QStringLiteral("workspace")).toString();

    const QString stateFile = qEnvironmentVariable("ZINC_FAKE_STATE_FILE");
    const int callNum = readCounter(stateFile) + 1;
    writeCounter(stateFile, callNum);

    if (mode == QLatin1String("nonzero-error")) {
        const QString code = qEnvironmentVariable("ZINC_FAKE_ERROR_CODE", QStringLiteral("not-found"));
        const QString msg = qEnvironmentVariable("ZINC_FAKE_ERROR_MSG", QStringLiteral("Page not found"));
        const int exitCode = qEnvironmentVariableIsSet("ZINC_FAKE_EXIT_CODE")
                                 ? qEnvironmentVariableIntValue("ZINC_FAKE_EXIT_CODE")
                                 : 1;
        return writeJsonResponse(
            QJsonObject{
                {QStringLiteral("apiVersion"), 1},
                {QStringLiteral("id"), id},
                {QStringLiteral("ok"), false},
                {QStringLiteral("workspace"), qEnvironmentVariable("ZINC_FAKE_WORKSPACE", QStringLiteral("ws-1"))},
                {QStringLiteral("error"),
                 QJsonObject{
                     {QStringLiteral("code"), code},
                     {QStringLiteral("message"), msg},
                     {QStringLiteral("details"), QJsonObject{{QStringLiteral("reason"), QStringLiteral("test")}}},
                 }},
            },
            exitCode);
    }

    QString activeWorkspace = qEnvironmentVariable("ZINC_FAKE_WORKSPACE", QStringLiteral("ws-1"));
    if (mode == QLatin1String("retry-workspace")) {
        activeWorkspace = (callNum == 1) ? QString() : QStringLiteral("ws-retry");
    } else if (mode == QLatin1String("switch-workspace")) {
        activeWorkspace = (callNum <= 2) ? QStringLiteral("ws-1") : QStringLiteral("ws-2");
    }

    if (!reqWorkspace.isEmpty() && !activeWorkspace.isEmpty() && reqWorkspace != activeWorkspace) {
        return writeJsonResponse(
            QJsonObject{
                {QStringLiteral("apiVersion"), 1},
                {QStringLiteral("id"), id},
                {QStringLiteral("ok"), false},
                {QStringLiteral("workspace"), activeWorkspace},
                {QStringLiteral("error"),
                 QJsonObject{
                     {QStringLiteral("code"), QStringLiteral("workspace-unavailable")},
                     {QStringLiteral("message"), QStringLiteral("The request names a different workspace than the one this instance has open")},
                     {QStringLiteral("details"), QJsonObject{{QStringLiteral("reason"), QStringLiteral("mismatch")}}},
                 }},
            },
            3);
    }

    if (method == QLatin1String("api.describe")) {
        const bool includeSearch = (mode != QLatin1String("missing-op"));
        const bool searchAvailable = (mode != QLatin1String("unavailable-op"));
        QJsonObject res = makeDescribeResult(activeWorkspace, includeSearch, searchAvailable);
        QJsonObject resp{
            {QStringLiteral("apiVersion"), 1},
            {QStringLiteral("id"), id},
            {QStringLiteral("ok"), true},
            {QStringLiteral("result"), res},
        };
        if (!activeWorkspace.isEmpty()) {
            resp.insert(QStringLiteral("workspace"), activeWorkspace);
        }
        return writeJsonResponse(resp, 0);
    }

    if (activeWorkspace.isEmpty()) {
        return writeJsonResponse(
            QJsonObject{
                {QStringLiteral("apiVersion"), 1},
                {QStringLiteral("id"), id},
                {QStringLiteral("ok"), false},
                {QStringLiteral("error"),
                 QJsonObject{
                     {QStringLiteral("code"), QStringLiteral("workspace-unavailable")},
                     {QStringLiteral("message"), QStringLiteral("No workspace is open")},
                     {QStringLiteral("details"), QJsonObject{{QStringLiteral("reason"), QStringLiteral("none-open")}}},
                 }},
            },
            3);
    }

    if (method == QLatin1String("pages.search")) {
        return writeJsonResponse(
            QJsonObject{
                {QStringLiteral("apiVersion"), 1},
                {QStringLiteral("id"), id},
                {QStringLiteral("ok"), true},
                {QStringLiteral("workspace"), activeWorkspace},
                {QStringLiteral("result"),
                 QJsonObject{
                     {QStringLiteral("query"), params.value(QStringLiteral("query")).toString()},
                     {QStringLiteral("scope"), QStringLiteral("saved")},
                     {QStringLiteral("results"),
                      QJsonArray{
                          QJsonObject{
                              {QStringLiteral("pageId"), QStringLiteral("page-1")},
                              {QStringLiteral("pageTitle"), QStringLiteral("Fake Note")},
                              {QStringLiteral("blockIndex"), 0},
                              {QStringLiteral("snippet"), QStringLiteral("Matching snippet text")},
                              {QStringLiteral("rank"), 1.0},
                          },
                      }},
                     {QStringLiteral("total"), 1},
                     {QStringLiteral("hasMore"), false},
                 }},
            },
            0);
    }

    if (method == QLatin1String("pages.list")) {
        return writeJsonResponse(
            QJsonObject{
                {QStringLiteral("apiVersion"), 1},
                {QStringLiteral("id"), id},
                {QStringLiteral("ok"), true},
                {QStringLiteral("workspace"), activeWorkspace},
                {QStringLiteral("result"),
                 QJsonObject{
                     {QStringLiteral("pages"), QJsonArray{}},
                     {QStringLiteral("total"), 0},
                     {QStringLiteral("limit"), params.value(QStringLiteral("limit")).toInt(50)},
                     {QStringLiteral("offset"), params.value(QStringLiteral("offset")).toInt(0)},
                     {QStringLiteral("hasMore"), false},
                 }},
            },
            0);
    }

    if (method == QLatin1String("pages.create")) {
        return writeJsonResponse(
            QJsonObject{
                {QStringLiteral("apiVersion"), 1},
                {QStringLiteral("id"), id},
                {QStringLiteral("ok"), true},
                {QStringLiteral("workspace"), activeWorkspace},
                {QStringLiteral("result"),
                 QJsonObject{{QStringLiteral("pageId"), QStringLiteral("page-new")},
                             {QStringLiteral("durability"), QStringLiteral("persisted")}}},
            },
            0);
    }

    if (method == QLatin1String("pages.setMarkdown")) {
        return writeJsonResponse(
            QJsonObject{
                {QStringLiteral("apiVersion"), 1},
                {QStringLiteral("id"), id},
                {QStringLiteral("ok"), true},
                {QStringLiteral("workspace"), activeWorkspace},
                {QStringLiteral("result"),
                 QJsonObject{{QStringLiteral("pageId"), params.value(QStringLiteral("pageId")).toString()},
                             {QStringLiteral("revision"), QStringLiteral("r1-updated")},
                             {QStringLiteral("durability"), QStringLiteral("persisted")}}},
            },
            0);
    }

    if (method == QLatin1String("pages.rename")) {
        return writeJsonResponse(
            QJsonObject{
                {QStringLiteral("apiVersion"), 1},
                {QStringLiteral("id"), id},
                {QStringLiteral("ok"), true},
                {QStringLiteral("workspace"), activeWorkspace},
                {QStringLiteral("result"),
                 QJsonObject{{QStringLiteral("pageId"), params.value(QStringLiteral("pageId")).toString()},
                             {QStringLiteral("title"), params.value(QStringLiteral("title")).toString()},
                             {QStringLiteral("durability"), QStringLiteral("persisted")}}},
            },
            0);
    }

    if (method == QLatin1String("pages.move")) {
        return writeJsonResponse(
            QJsonObject{
                {QStringLiteral("apiVersion"), 1},
                {QStringLiteral("id"), id},
                {QStringLiteral("ok"), true},
                {QStringLiteral("workspace"), activeWorkspace},
                {QStringLiteral("result"),
                 QJsonObject{{QStringLiteral("pageId"), params.value(QStringLiteral("pageId")).toString()},
                             {QStringLiteral("notebookId"), params.contains(QStringLiteral("notebookId")) ? QJsonValue(params.value(QStringLiteral("notebookId")).toString()) : QJsonValue::Null},
                             {QStringLiteral("parentId"), params.contains(QStringLiteral("parentPageId")) ? QJsonValue(params.value(QStringLiteral("parentPageId")).toString()) : QJsonValue::Null},
                             {QStringLiteral("depth"), 0},
                             {QStringLiteral("durability"), QStringLiteral("persisted")}}},
            },
            0);
    }

    if (method == QLatin1String("notebooks.create")) {
        return writeJsonResponse(
            QJsonObject{
                {QStringLiteral("apiVersion"), 1},
                {QStringLiteral("id"), id},
                {QStringLiteral("ok"), true},
                {QStringLiteral("workspace"), activeWorkspace},
                {QStringLiteral("result"),
                 QJsonObject{{QStringLiteral("notebookId"), QStringLiteral("nb-new")},
                             {QStringLiteral("durability"), QStringLiteral("persisted")}}},
            },
            0);
    }

    if (method == QLatin1String("notebooks.rename")) {
        return writeJsonResponse(
            QJsonObject{
                {QStringLiteral("apiVersion"), 1},
                {QStringLiteral("id"), id},
                {QStringLiteral("ok"), true},
                {QStringLiteral("workspace"), activeWorkspace},
                {QStringLiteral("result"),
                 QJsonObject{{QStringLiteral("notebookId"), params.value(QStringLiteral("notebookId")).toString()},
                             {QStringLiteral("name"), params.value(QStringLiteral("name")).toString()},
                             {QStringLiteral("durability"), QStringLiteral("persisted")}}},
            },
            0);
    }

    if (method == QLatin1String("pages.get")) {
        return writeJsonResponse(
            QJsonObject{
                {QStringLiteral("apiVersion"), 1},
                {QStringLiteral("id"), id},
                {QStringLiteral("ok"), true},
                {QStringLiteral("workspace"), activeWorkspace},
                {QStringLiteral("result"),
                 QJsonObject{
                     {QStringLiteral("page"),
                      QJsonObject{
                          {QStringLiteral("pageId"), params.value(QStringLiteral("pageId")).toString()},
                          {QStringLiteral("title"), QStringLiteral("Fake Note")},
                          {QStringLiteral("notebookId"), QStringLiteral("nb-1")},
                          {QStringLiteral("parentId"), QJsonValue::Null},
                          {QStringLiteral("depth"), 0},
                          {QStringLiteral("kind"), QStringLiteral("note")},
                          {QStringLiteral("readOnly"), false},
                          {QStringLiteral("revision"), QStringLiteral("r1-abc")},
                          {QStringLiteral("createdAt"), QStringLiteral("2026-01-01 00:00:00")},
                          {QStringLiteral("updatedAt"), QStringLiteral("2026-01-01 00:00:00")},
                      }},
                     {QStringLiteral("markdown"), QStringLiteral("# Fake Note\nHello from fake zinc\n")},
                 }},
            },
            0);
    }

    if (method == QLatin1String("notebooks.list")) {
        return writeJsonResponse(
            QJsonObject{
                {QStringLiteral("apiVersion"), 1},
                {QStringLiteral("id"), id},
                {QStringLiteral("ok"), true},
                {QStringLiteral("workspace"), activeWorkspace},
                {QStringLiteral("result"),
                 QJsonObject{
                     {QStringLiteral("notebooks"),
                      QJsonArray{
                          QJsonObject{
                              {QStringLiteral("notebookId"), QStringLiteral("nb-1")},
                              {QStringLiteral("name"), QStringLiteral("Fake Notebook")},
                              {QStringLiteral("pageCount"), 3},
                          },
                      }},
                     {QStringLiteral("total"), 1},
                     {QStringLiteral("limit"), params.value(QStringLiteral("limit")).toInt(50)},
                     {QStringLiteral("offset"), params.value(QStringLiteral("offset")).toInt(0)},
                     {QStringLiteral("hasMore"), false},
                 }},
            },
            0);
    }

    if (method == QLatin1String("pages.list")) {
        return writeJsonResponse(
            QJsonObject{
                {QStringLiteral("apiVersion"), 1},
                {QStringLiteral("id"), id},
                {QStringLiteral("ok"), true},
                {QStringLiteral("workspace"), activeWorkspace},
                {QStringLiteral("result"),
                 QJsonObject{
                     {QStringLiteral("pages"), QJsonArray{}},
                     {QStringLiteral("total"), 0},
                     {QStringLiteral("limit"), params.value(QStringLiteral("limit")).toInt(50)},
                     {QStringLiteral("offset"), params.value(QStringLiteral("offset")).toInt(0)},
                     {QStringLiteral("hasMore"), false},
                 }},
            },
            0);
    }

    if (method == QLatin1String("pages.create")) {
        return writeJsonResponse(
            QJsonObject{
                {QStringLiteral("apiVersion"), 1},
                {QStringLiteral("id"), id},
                {QStringLiteral("ok"), true},
                {QStringLiteral("workspace"), activeWorkspace},
                {QStringLiteral("result"),
                 QJsonObject{{QStringLiteral("pageId"), QStringLiteral("page-new")},
                             {QStringLiteral("durability"), QStringLiteral("persisted")}}},
            },
            0);
    }

    if (method == QLatin1String("pages.setMarkdown")) {
        return writeJsonResponse(
            QJsonObject{
                {QStringLiteral("apiVersion"), 1},
                {QStringLiteral("id"), id},
                {QStringLiteral("ok"), true},
                {QStringLiteral("workspace"), activeWorkspace},
                {QStringLiteral("result"),
                 QJsonObject{{QStringLiteral("pageId"), params.value(QStringLiteral("pageId")).toString()},
                             {QStringLiteral("revision"), QStringLiteral("r1-updated")},
                             {QStringLiteral("durability"), QStringLiteral("persisted")}}},
            },
            0);
    }

    if (method == QLatin1String("pages.rename")) {
        return writeJsonResponse(
            QJsonObject{
                {QStringLiteral("apiVersion"), 1},
                {QStringLiteral("id"), id},
                {QStringLiteral("ok"), true},
                {QStringLiteral("workspace"), activeWorkspace},
                {QStringLiteral("result"),
                 QJsonObject{{QStringLiteral("pageId"), params.value(QStringLiteral("pageId")).toString()},
                             {QStringLiteral("title"), params.value(QStringLiteral("title")).toString()},
                             {QStringLiteral("durability"), QStringLiteral("persisted")}}},
            },
            0);
    }

    if (method == QLatin1String("pages.move")) {
        return writeJsonResponse(
            QJsonObject{
                {QStringLiteral("apiVersion"), 1},
                {QStringLiteral("id"), id},
                {QStringLiteral("ok"), true},
                {QStringLiteral("workspace"), activeWorkspace},
                {QStringLiteral("result"),
                 QJsonObject{{QStringLiteral("pageId"), params.value(QStringLiteral("pageId")).toString()},
                             {QStringLiteral("notebookId"), params.contains(QStringLiteral("notebookId")) ? QJsonValue(params.value(QStringLiteral("notebookId")).toString()) : QJsonValue::Null},
                             {QStringLiteral("parentId"), params.contains(QStringLiteral("parentPageId")) ? QJsonValue(params.value(QStringLiteral("parentPageId")).toString()) : QJsonValue::Null},
                             {QStringLiteral("depth"), 0},
                             {QStringLiteral("durability"), QStringLiteral("persisted")}}},
            },
            0);
    }

    if (method == QLatin1String("notebooks.create")) {
        return writeJsonResponse(
            QJsonObject{
                {QStringLiteral("apiVersion"), 1},
                {QStringLiteral("id"), id},
                {QStringLiteral("ok"), true},
                {QStringLiteral("workspace"), activeWorkspace},
                {QStringLiteral("result"),
                 QJsonObject{{QStringLiteral("notebookId"), QStringLiteral("nb-new")},
                             {QStringLiteral("durability"), QStringLiteral("persisted")}}},
            },
            0);
    }

    if (method == QLatin1String("notebooks.rename")) {
        return writeJsonResponse(
            QJsonObject{
                {QStringLiteral("apiVersion"), 1},
                {QStringLiteral("id"), id},
                {QStringLiteral("ok"), true},
                {QStringLiteral("workspace"), activeWorkspace},
                {QStringLiteral("result"),
                 QJsonObject{{QStringLiteral("notebookId"), params.value(QStringLiteral("notebookId")).toString()},
                             {QStringLiteral("name"), params.value(QStringLiteral("name")).toString()},
                             {QStringLiteral("durability"), QStringLiteral("persisted")}}},
            },
            0);
    }

    return writeJsonResponse(
        QJsonObject{
            {QStringLiteral("apiVersion"), 1},
            {QStringLiteral("id"), id},
            {QStringLiteral("ok"), false},
            {QStringLiteral("workspace"), activeWorkspace},
            {QStringLiteral("error"),
             QJsonObject{
                 {QStringLiteral("code"), QStringLiteral("unsupported-operation")},
                 {QStringLiteral("message"), QStringLiteral("Unknown operation")},
                 {QStringLiteral("details"), QJsonObject{}},
             }},
        },
        2);
}
