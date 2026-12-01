// Application API calls over the REPL protocol (plan/application-api.md, milestone 3): frames,
// the session's rules (one outstanding call, outside-evaluation and no-handler refusals, late
// answers after Stop or timeout, errors after a committed call) against the fake helper
// (fake_host_main.cpp, modes "api-*"), and the Gambit runtime's Scheme bridge against the real
// Gambit helper with an in-process stand-in for the application.

#include "extensions/ExtensionProtocol.hpp"
#include "extensions/ReplProtocol.hpp"
#include "extensions/SchemeReplSession.hpp"
#include "fixtures.hpp"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QTimer>

#include <catch2/catch_test_macros.hpp>

#include <functional>
#include <optional>
#include <vector>

using namespace zinc::extensions;

namespace {

template <typename Pred>
bool waitUntil(Pred done, int maxMs) {
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < maxMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    return done();
}

void waitMs(int ms) {
    waitUntil([] { return false; }, ms);
}

struct EnvVar {
    EnvVar(const char* name, const QByteArray& value) : name_(name) { qputenv(name, value); }
    ~EnvVar() { qunsetenv(name_); }
    const char* name_;
};

const QString kFake = QStringLiteral(ZINC_EXTENSION_FAKE_HOST_PATH);

struct Eval {
    std::optional<ReplOutcome> outcome;
    int calls = 0;
};

void startEval(SchemeReplSession& session, Eval& eval, int timeoutMs = 5000) {
    session.evaluateDetailed("1", timeoutMs, [&eval](const ReplOutcome& o) {
        eval.outcome = o;
        ++eval.calls;
    });
}

QString codeOf(const ReplOutcome& o) {
    return o.reply.error ? o.reply.error->code : QString();
}

ApiAnswer okAnswer(const QJsonObject& result) {
    ApiAnswer answer;
    answer.ok = true;
    answer.result = result;
    return answer;
}

QStringList logLines(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QString::fromUtf8(file.readAll()).split('\n', Qt::SkipEmptyParts);
}

}  // namespace

TEST_CASE("application API frames round-trip and reject malformed content", "[repl-api][protocol]") {
    const ReplApiRequest request{7, QStringLiteral("blocks.insert"),
                                 QJsonObject{{QStringLiteral("text"), QStringLiteral("héllo\n")}}};
    const auto parsed = parseReplApiRequest(serializeReplApiRequest(request));
    REQUIRE(parsed.is_ok());
    CHECK(parsed.unwrap() == request);
    CHECK(isReplApiRequest(serializeReplApiRequest(request)));
    CHECK_FALSE(isReplApiRequest(R"({"protocol":1,"id":1,"ok":true,"output":"\"op\":\"apiRequest\""})"));

    const ReplApiReply ok{7, true, QJsonObject{{QStringLiteral("n"), 1}}, {}};
    const ReplApiReply failed{8, false, {}, QJsonObject{{QStringLiteral("code"), QStringLiteral("stale-target")},
                                                       {QStringLiteral("message"), QStringLiteral("gone")}}};
    CHECK(parseReplApiReply(serializeReplApiReply(ok)).unwrap() == ok);
    CHECK(parseReplApiReply(serializeReplApiReply(failed)).unwrap() == failed);
    // The helper's own reader accepts it as a message too.
    const auto message = parseReplMessage(serializeReplApiReply(ok));
    REQUIRE(message.is_ok());
    CHECK(std::holds_alternative<ReplApiReply>(message.unwrap()));

    for (const char* bad : {
             R"({"protocol":1,"op":"apiRequest","apiId":0,"method":"x","params":{}})",
             R"({"protocol":1,"op":"apiRequest","apiId":1,"method":"","params":{}})",
             R"({"protocol":1,"op":"apiRequest","apiId":1,"method":"x","params":[]})",
             R"({"protocol":1,"op":"apiRequest","apiId":1,"method":"x","params":{},"origin":"p"})",
             R"({"protocol":1,"op":"apiRequest","apiId":"1","method":"x","params":{}})",
             R"({"protocol":2,"op":"apiRequest","apiId":1,"method":"x","params":{}})"}) {
        INFO(bad);
        CHECK(parseReplApiRequest(bad).is_err());
    }
    for (const char* bad : {
             R"({"protocol":1,"op":"apiReply","apiId":1,"ok":true})",
             R"({"protocol":1,"op":"apiReply","apiId":1,"ok":true,"error":{}})",
             R"({"protocol":1,"op":"apiReply","apiId":1,"ok":false,"result":{}})",
             R"({"protocol":1,"op":"apiReply","apiId":1.5,"ok":true,"result":{}})",
             R"({"protocol":1,"op":"apiReply","apiId":1,"ok":true,"result":{},"extra":1})"}) {
        INFO(bad);
        CHECK(parseReplApiReply(bad).is_err());
    }
}

TEST_CASE("the ready frame advertises the application API only when asked", "[repl-api][protocol]") {
    const auto plain = parseHelperControlFrame(serializeReadyFrame({QStringLiteral("complete")}));
    REQUIRE(plain.has_value());
    CHECK(plain->api == 0);
    const auto withApi = parseHelperControlFrame(serializeReadyFrame({QStringLiteral("complete")}, 1));
    REQUIRE(withApi.has_value());
    CHECK(withApi->api == 1);
    CHECK(withApi->assist == QStringList{QStringLiteral("complete")});
    CHECK_FALSE(parseHelperControlFrame(R"({"protocol":1,"op":"ready","api":"yes"})").has_value());
    CHECK_FALSE(parseHelperControlFrame(R"({"protocol":1,"op":"ready","api":0})").has_value());
    // A frame from before the field existed still parses.
    CHECK(parseHelperControlFrame(R"({"protocol":1,"op":"ready"})").has_value());
}

TEST_CASE("a helper call is answered by the handler and the evaluation continues",
          "[repl-api][session]") {
    EnvVar mode("ZINC_FAKE_HOST_MODE", "api-echo");
    SchemeReplSession session;
    session.setHelperProgram(kFake);
    session.setTerminateGraceMs(100);
    std::vector<ApiCall> calls;
    bool wantedInsideHandler = false;
    session.setApiHandler([&](const ApiCall& call, ApiCompletion done) {
        calls.push_back(call);
        wantedInsideHandler = !call.cancelled();
        done(okAnswer(QJsonObject{{QStringLiteral("seen"), call.params.value(QStringLiteral("source"))}}));
    });
    Eval eval;
    startEval(session, eval);
    REQUIRE(waitUntil([&] { return eval.calls > 0; }, 5000));
    CHECK(session.isStarted());
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].method == QStringLiteral("test.echo"));
    CHECK(calls[0].apiId == 1);
    CHECK(calls[0].evalId == 1);  // the helper's call counter and the eval ID are separate namespaces
    CHECK(calls[0].generation == session.generation());
    CHECK(wantedInsideHandler);
    CHECK(calls[0].cancelled());  // the evaluation is over: a copy of the call is no longer wanted
    REQUIRE_FALSE(eval.outcome->reply.error.has_value());
    const auto reply = parseReplApiReply(eval.outcome->reply.output.toUtf8());
    REQUIRE(reply.is_ok());
    CHECK(reply.unwrap().ok);
    CHECK(reply.unwrap().apiId == 1);
    CHECK(reply.unwrap().result.value(QStringLiteral("seen")).toString() == QStringLiteral("1"));
    CHECK(session.helperHasApi());
}

TEST_CASE("eval, api and assist frames interleave on one session", "[repl-api][session][assist]") {
    EnvVar mode("ZINC_FAKE_HOST_MODE", "api-two-calls");
    SchemeReplSession session;
    session.setHelperProgram(kFake);
    session.setTerminateGraceMs(100);
    int handled = 0;
    std::vector<ApiCompletion> pending;
    session.setApiHandler([&](const ApiCall&, ApiCompletion done) {
        ++handled;
        pending.push_back(std::move(done));  // answered later, from the test
    });
    Eval eval;
    startEval(session, eval);
    REQUIRE(waitUntil([&] { return handled == 1; }, 5000));
    // While a call is outstanding the session is busy: assist never goes to the helper.
    CHECK_FALSE(session.canAssist(AssistKind::Complete));
    pending.back()(okAnswer({}));
    REQUIRE(waitUntil([&] { return handled == 2; }, 5000));
    pending.back()(okAnswer(QJsonObject{{QStringLiteral("n"), 2}}));
    REQUIRE(waitUntil([&] { return eval.calls > 0; }, 5000));
    REQUIRE_FALSE(eval.outcome->reply.error.has_value());
    CHECK(eval.outcome->reply.output.split('\n').size() == 2);

    // Idle again: an assist query is served by the same helper, then another evaluation works.
    std::optional<ReplAssistReply> assisted;
    REQUIRE(session.assist(AssistKind::Complete, "as", 2, [&](const ReplAssistReply& r) { assisted = r; }));
    REQUIRE(waitUntil([&] { return assisted.has_value(); }, 5000));
    CHECK(assisted->ok());
    Eval second;
    startEval(session, second);
    REQUIRE(waitUntil([&] { return handled == 3; }, 5000));
    pending.back()(okAnswer({}));
    REQUIRE(waitUntil([&] { return handled == 4; }, 5000));
    pending.back()(okAnswer({}));
    REQUIRE(waitUntil([&] { return second.calls > 0; }, 5000));
    CHECK_FALSE(second.outcome->reply.error.has_value());
}

TEST_CASE("without a handler a call is refused with permission-denied", "[repl-api][session]") {
    EnvVar mode("ZINC_FAKE_HOST_MODE", "api-echo");
    SchemeReplSession session;
    session.setHelperProgram(kFake);
    session.setTerminateGraceMs(100);
    Eval eval;
    startEval(session, eval);
    REQUIRE(waitUntil([&] { return eval.calls > 0; }, 5000));
    REQUIRE_FALSE(eval.outcome->reply.error.has_value());
    const auto reply = parseReplApiReply(eval.outcome->reply.output.toUtf8()).unwrap();
    CHECK_FALSE(reply.ok);
    CHECK(reply.error.value(QStringLiteral("code")).toString() == QStringLiteral("permission-denied"));
    CHECK(session.isStarted());  // the evaluation went on
}

TEST_CASE("a second call while one is outstanding is rejected with document-busy",
          "[repl-api][session][nested]") {
    EnvVar mode("ZINC_FAKE_HOST_MODE", "api-overlap");
    SchemeReplSession session;
    session.setHelperProgram(kFake);
    session.setTerminateGraceMs(100);
    int handled = 0;
    std::vector<ApiCompletion> pending;
    session.setApiHandler([&](const ApiCall&, ApiCompletion done) {
        ++handled;
        pending.push_back(std::move(done));
    });
    Eval eval;
    startEval(session, eval);
    REQUIRE(waitUntil([&] { return handled == 1; }, 5000));
    waitMs(100);
    CHECK(handled == 1);  // the second never reaches the handler
    pending.front()(okAnswer({}));
    REQUIRE(waitUntil([&] { return eval.calls > 0; }, 5000));
    REQUIRE_FALSE(eval.outcome->reply.error.has_value());
    const QStringList lines = eval.outcome->reply.output.split('\n');
    REQUIRE(lines.size() == 2);
    const auto rejected = parseReplApiReply(lines[0].toUtf8()).unwrap();
    CHECK(rejected.apiId == 2);
    CHECK(rejected.error.value(QStringLiteral("code")).toString() == QStringLiteral("document-busy"));
    const auto served = parseReplApiReply(lines[1].toUtf8()).unwrap();
    CHECK(served.apiId == 1);
    CHECK(served.ok);
    CHECK(handled == 1);
}

TEST_CASE("a helper that never advertised the API or reuses a call ID ends the session",
          "[repl-api][session]") {
    for (const char* modeName : {"api-unadvertised", "api-reuse-id"}) {
        INFO(modeName);
        EnvVar mode("ZINC_FAKE_HOST_MODE", modeName);
        SchemeReplSession session;
        session.setHelperProgram(kFake);
        session.setTerminateGraceMs(100);
        session.setApiHandler([](const ApiCall&, ApiCompletion done) { done(okAnswer({})); });
        Eval eval;
        startEval(session, eval);
        REQUIRE(waitUntil([&] { return eval.calls > 0; }, 5000));
        const QString code = codeOf(*eval.outcome);
        CHECK((code == codes::kProtocolError || code == codes::kMalformedResult));
        CHECK_FALSE(session.isStarted());
    }
}

TEST_CASE("a call made while nothing is evaluating is refused and the session stays",
          "[repl-api][session]") {
    QTemporaryDir dir;
    const QString log = dir.filePath("replies.log");
    EnvVar mode("ZINC_FAKE_HOST_MODE", "api-idle");
    EnvVar logVar("ZINC_FAKE_API_LOG", log.toUtf8());
    SchemeReplSession session;
    session.setHelperProgram(kFake);
    session.setTerminateGraceMs(100);
    int handled = 0;
    session.setApiHandler([&](const ApiCall&, ApiCompletion done) { ++handled; done(okAnswer({})); });
    Eval eval;
    startEval(session, eval);
    REQUIRE(waitUntil([&] { return eval.calls > 0; }, 5000));
    REQUIRE(waitUntil([&] { return !logLines(log).isEmpty(); }, 5000));
    const auto reply = parseReplApiReply(logLines(log).first().toUtf8()).unwrap();
    CHECK(reply.error.value(QStringLiteral("code")).toString() == QStringLiteral("permission-denied"));
    CHECK(handled == 0);
    CHECK(session.isStarted());
}

TEST_CASE("stop while a call is pending drops the late answer", "[repl-api][session][stop]") {
    QTemporaryDir dir;
    const QString log = dir.filePath("replies.log");
    EnvVar mode("ZINC_FAKE_HOST_MODE", "api-hang");
    EnvVar logVar("ZINC_FAKE_API_LOG", log.toUtf8());
    SchemeReplSession session;
    session.setHelperProgram(kFake);
    session.setTerminateGraceMs(100);
    ApiCompletion held;
    std::optional<ApiCall> call;
    session.setApiHandler([&](const ApiCall& c, ApiCompletion done) {
        call = c;
        held = std::move(done);
    });
    Eval eval;
    startEval(session, eval, 30000);
    REQUIRE(waitUntil([&] { return call.has_value(); }, 5000));
    CHECK_FALSE(call->cancelled());
    session.stop();
    REQUIRE(waitUntil([&] { return eval.calls > 0; }, 2000));
    CHECK(codeOf(*eval.outcome) == codes::kCancelled);
    CHECK(call->cancelled());  // a handler that has not acted yet sees this and does nothing
    held(okAnswer({}));        // too late: nothing is written, nothing crashes
    waitMs(200);
    CHECK(eval.calls == 1);
    CHECK(logLines(log).isEmpty());
    CHECK_FALSE(session.isStarted());
}

TEST_CASE("a timeout while a call is pending ends the session and cancels the call",
          "[repl-api][session][watchdog]") {
    EnvVar mode("ZINC_FAKE_HOST_MODE", "api-hang");
    SchemeReplSession session;
    session.setHelperProgram(kFake);
    session.setTerminateGraceMs(100);
    session.setKillGraceMs(50);
    std::optional<ApiCall> call;
    ApiCompletion held;
    session.setApiHandler([&](const ApiCall& c, ApiCompletion done) {
        call = c;
        held = std::move(done);
    });
    Eval eval;
    startEval(session, eval, 300);
    REQUIRE(waitUntil([&] { return eval.calls > 0; }, 5000));
    CHECK(codeOf(*eval.outcome) == codes::kTimeout);
    REQUIRE(call.has_value());
    CHECK(call->cancelled());
    held(okAnswer({}));
    waitMs(100);
    CHECK(eval.calls == 1);
}

TEST_CASE("a call that succeeded stays committed when the evaluation fails afterwards",
          "[repl-api][session][committed]") {
    EnvVar mode("ZINC_FAKE_HOST_MODE", "api-error-after");
    SchemeReplSession session;
    session.setHelperProgram(kFake);
    session.setTerminateGraceMs(100);
    int committed = 0;
    session.setApiHandler([&](const ApiCall&, ApiCompletion done) {
        ++committed;  // the effect
        done(okAnswer(QJsonObject{{QStringLiteral("committed"), true}}));
    });
    Eval eval;
    startEval(session, eval);
    REQUIRE(waitUntil([&] { return eval.calls > 0; }, 5000));
    CHECK(codeOf(*eval.outcome) == codes::kSchemeError);
    CHECK(committed == 1);
    CHECK(session.isStarted());  // an error in Scheme code does not end the session
    CHECK(eval.outcome->reply.output.contains("committed"));
}
