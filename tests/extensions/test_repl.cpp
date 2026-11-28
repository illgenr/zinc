// Scheme REPL sessions (plan/scheme-repl.md): the wire contract, the in-process runtime the
// helper's --repl mode runs, and SchemeReplSession against the real helper and a misbehaving
// fake.

#include "extensions/ReplProtocol.hpp"
#include "extensions/SchemeReplSession.hpp"
#include "extensions/SchemeRuntime.hpp"

#include "catch_qt.hpp"

#include <QElapsedTimer>
#include <QEventLoop>
#include <QCoreApplication>
#include <QTimer>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <optional>

using namespace zinc::extensions;

namespace {

QString codeOf(const ReplReply& reply) {
    return reply.error ? reply.error->code : QString();
}

ReplReply eval(SchemeRepl& repl, const QString& source, int timeoutMs = 5000) {
    static quint64 id = 1;
    return repl.evaluate(ReplRequest{id++, source, timeoutMs});
}

ReplReply waitFor(SchemeReplSession& session, const QString& source, int timeoutMs = 5000) {
    std::optional<ReplReply> reply;
    QEventLoop loop;
    session.evaluate(source, timeoutMs, [&](const ReplReply& r) {
        reply = r;
        loop.quit();
    });
    QTimer::singleShot(30000, &loop, &QEventLoop::quit);
    if (!reply) loop.exec();
    REQUIRE(reply.has_value());
    return *reply;
}

// Runs the event loop until `done()` holds or `maxMs` pass.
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

// Records ended() codes.
struct EndedSpy {
    explicit EndedSpy(SchemeReplSession& session) {
        QObject::connect(&session, &SchemeReplSession::ended,
                         [this](const QString& code) { codes.append(code); });
    }
    QStringList codes;
};

struct FakeMode {
    explicit FakeMode(const char* mode) { qputenv("ZINC_FAKE_HOST_MODE", mode); }
    ~FakeMode() { qunsetenv("ZINC_FAKE_HOST_MODE"); }
};

}  // namespace

// ---- Protocol ---------------------------------------------------------------------------

TEST_CASE("REPL requests and replies round-trip", "[extensions][repl][protocol]") {
    const ReplRequest request{42, QStringLiteral("(display \"λ 😀\")"), 2500};
    const auto parsed = parseReplRequest(serializeReplRequest(request));
    REQUIRE(parsed.is_ok());
    CHECK(parsed.unwrap() == request);

    ReplReply ok;
    ok.id = 7;
    ok.output = QStringLiteral("hi\n");
    ok.value = QStringLiteral("9");
    const auto okParsed = parseReplReply(serializeReplReply(ok));
    REQUIRE(okParsed.is_ok());
    CHECK(okParsed.unwrap() == ok);

    ReplReply failed;
    failed.id = 8;
    failed.output = QStringLiteral("partial");
    failed.truncated = true;
    failed.error = ExtensionError{codes::kSyntaxError, QStringLiteral("bad"), {}, 3};
    const auto failedParsed = parseReplReply(serializeReplReply(failed));
    REQUIRE(failedParsed.is_ok());
    CHECK(failedParsed.unwrap() == failed);
}

TEST_CASE("malformed REPL replies are rejected", "[extensions][repl][protocol]") {
    const QByteArray json = GENERATE(as<QByteArray>{},
        "not json", "[]", R"({"protocol":2,"id":1,"ok":true,"output":""})",
        R"({"protocol":1,"ok":true,"output":""})",
        R"({"protocol":1,"id":-1,"ok":true,"output":""})",
        R"({"protocol":1,"id":1.5,"ok":true,"output":""})",
        R"({"protocol":1,"id":1,"ok":true})",
        R"({"protocol":1,"id":1,"ok":true,"output":"","extra":1})",
        R"({"protocol":1,"id":1,"ok":true,"output":"","error":{"code":"x","message":"m"}})",
        R"({"protocol":1,"id":1,"ok":false,"output":""})",
        R"({"protocol":1,"id":1,"ok":false,"output":"","value":"1","error":{"code":"x","message":"m"}})",
        R"({"protocol":1,"id":1,"ok":false,"output":"","error":{"code":"Bad Code","message":"m"}})",
        R"({"protocol":1,"id":1,"ok":true,"output":1})");
    INFO(json.toStdString());
    CHECK(parseReplReply(json).is_err());

    const QString big(limits::kMaxReplOutputBytes + 1, QLatin1Char('x'));
    ReplReply oversized;
    oversized.output = big;
    CHECK(parseReplReply(serializeReplReply(oversized)).is_err());
}

TEST_CASE("REPL requests outside the contract are refused", "[extensions][repl][protocol]") {
    const QByteArray json = GENERATE(as<QByteArray>{},
        "nope", R"({"protocol":1,"op":"run","id":1,"source":"","timeoutMs":1})",
        R"({"protocol":1,"op":"eval","source":"","timeoutMs":1})",
        R"({"protocol":1,"op":"eval","id":1,"source":1,"timeoutMs":1})");
    INFO(json.toStdString());
    CHECK(parseReplRequest(json).is_err());

    const ReplRequest big{1, QString(limits::kMaxReplSourceBytes + 1, QLatin1Char('x')), 100};
    CHECK(parseReplRequest(serializeReplRequest(big)).is_err());
}

// ---- In-process runtime -----------------------------------------------------------------

TEST_CASE("REPL definitions survive successive evaluations", "[extensions][repl][runtime]") {
    SchemeRepl repl;
    REQUIRE(repl.isReady());

    const ReplReply define = eval(repl, "(define radius 3)");
    REQUIRE(define.ok());
    CHECK_FALSE(define.value.has_value());
    CHECK(define.output.isEmpty());

    const ReplReply area = eval(repl, "(* radius radius)");
    REQUIRE(area.ok());
    CHECK(area.value == QStringLiteral("9"));

    REQUIRE(eval(repl, "(define (square x) (* x x))").ok());
    CHECK(eval(repl, "(square radius)").value == QStringLiteral("9"));
    REQUIRE(eval(repl, "(define-macro (twice e) `(begin ,e ,e))").ok());
    CHECK(eval(repl, "(twice (display 1))").output == QStringLiteral("11"));
}

TEST_CASE("REPL output comes before the final value", "[extensions][repl][runtime]") {
    SchemeRepl repl;
    const ReplReply reply =
        eval(repl, "(display \"a\") (newline) (write \"b\") (list 1 \"two\" #\\c 'd)");
    REQUIRE(reply.ok());
    CHECK(reply.output == QStringLiteral("a\n\"b\""));
    CHECK(reply.value == QStringLiteral("(1 \"two\" #\\c d)"));
    CHECK_FALSE(reply.truncated);

    // Output is per evaluation, not accumulated.
    const ReplReply next = eval(repl, "\"λ 😀\"");
    CHECK(next.output.isEmpty());
    CHECK(next.value == QStringLiteral("\"λ 😀\""));
    CHECK_FALSE(eval(repl, "").value.has_value());
}

TEST_CASE("REPL print displays its arguments and a newline", "[extensions][repl][runtime]") {
    SchemeRepl repl;
    const ReplReply reply = eval(repl, "(+ 2 2)\n(print 3)\n(print \"a\" 'b \"c\")\n(print)");
    REQUIRE(reply.ok());
    CHECK(reply.output == QStringLiteral("3\nabc\n\n"));
    CHECK_FALSE(reply.value.has_value());
}

TEST_CASE("REPL help lists the available names and describes one",
          "[extensions][repl][runtime][help]") {
    SchemeRepl repl;
    const ReplReply overview = eval(repl, "(help)");
    REQUIRE(overview.ok());
    CHECK_FALSE(overview.value.has_value());
    CHECK_FALSE(overview.truncated);
    CHECK(overview.output.contains(QStringLiteral("Zinc Scheme REPL")));
    for (const char* name : {"string-append", "hashtable-ref", "print", "define"}) {
        INFO(name);
        CHECK(overview.output.contains(QString::fromLatin1(name)));
    }
    CHECK_FALSE(overview.output.contains(QStringLiteral("js-eval")));
    CHECK_FALSE(overview.output.contains(QStringLiteral("_define-record-type")));

    CHECK(eval(repl, "(help 'car)").output.contains(QStringLiteral("car: built-in procedure")));
    CHECK(eval(repl, "(help \"car\")").output.contains(QStringLiteral("built-in procedure")));
    CHECK(eval(repl, "(help 'js-eval)").output.contains(QStringLiteral("not available")));
    REQUIRE(eval(repl, "(define (square x) (* x x)) (define n 3)").ok());
    CHECK(eval(repl, "(help 'square)").output.contains(QStringLiteral("procedure defined in this cell")));
    CHECK(eval(repl, "(help 'n)").output.contains(QStringLiteral("currently 3")));
    CHECK(codeOf(eval(repl, "(help 42)")) == codes::kSchemeError);
}

TEST_CASE("REPL errors keep the session usable", "[extensions][repl][runtime]") {
    SchemeRepl repl;
    REQUIRE(eval(repl, "(define x 1)").ok());

    const ReplReply syntax = eval(repl, "(+ x\n  (* 2");
    REQUIRE_FALSE(syntax.ok());
    CHECK(codeOf(syntax) == codes::kSyntaxError);
    CHECK(syntax.error->line == 1);

    const ReplReply runtime = eval(repl, "(display \"before\")\n(car x)\n(display \"after\")");
    REQUIRE_FALSE(runtime.ok());
    CHECK(codeOf(runtime) == codes::kSchemeError);
    CHECK(runtime.error->line == 2);
    CHECK(runtime.output == QStringLiteral("before"));

    const ReplReply raised = eval(repl, "(error \"boom\" 'x 42)");
    CHECK(codeOf(raised) == codes::kSchemeError);
    CHECK(raised.error->message.contains(QStringLiteral("boom x 42")));

    CHECK(eval(repl, "(+ x 1)").value == QStringLiteral("2"));
}

TEST_CASE("REPL output and values are capped", "[extensions][repl][runtime][limits]") {
    SchemeRepl repl;
    const ReplReply loud = eval(repl, "(dotimes (i 20000) (display \"xyz\")) 'done");
    REQUIRE(loud.ok());
    CHECK(loud.truncated);
    CHECK(loud.output.toUtf8().size() <= limits::kMaxReplOutputBytes);
    CHECK(loud.value == QStringLiteral("done"));

    const ReplReply big = eval(repl, "(make-string 100000 #\\a)");
    REQUIRE(big.ok());
    CHECK(big.truncated);
    CHECK(big.value->toUtf8().size() <= limits::kMaxReplValueBytes);

    CHECK_FALSE(eval(repl, "1").truncated);
}

TEST_CASE("REPL cells cannot reach JavaScript, the host or the command library",
          "[extensions][repl][runtime][sandbox]") {
    const QString expr = GENERATE(as<QString>{},
        "(js-eval \"1\")", "(load \"/etc/passwd\")", "(node-require \"fs\")", "(exit 1)",
        "(eval '(+ 1 2) #f)", "(read)", "(selection)", "(replace-selection \"x\")",
        "(define-command \"c\" (lambda () 1))", "(sleep 1)");
    INFO(expr.toStdString());
    SchemeRepl repl;
    const ReplReply reply = eval(repl, expr);
    REQUIRE_FALSE(reply.ok());
    CHECK(codeOf(reply) == codes::kSchemeError);
}

TEST_CASE("REPL sessions are isolated from each other", "[extensions][repl][runtime]") {
    // Each helper process hosts one session; two engines in one process must not share state
    // either, since the tests and any future in-process use rely on it.
    SchemeRepl a;
    SchemeRepl b;
    REQUIRE(eval(a, "(define only-in-a 1)").ok());
    CHECK(codeOf(eval(b, "only-in-a")) == codes::kSchemeError);
}

TEST_CASE("a REPL timeout ends the session", "[extensions][repl][runtime][timeout]") {
    SchemeRepl repl;
    REQUIRE(eval(repl, "(define x 1)").ok());
    QElapsedTimer timer;
    timer.start();
    const ReplReply looped = eval(repl, "(let loop () (loop))", 300);
    CHECK(timer.elapsed() < 3000);
    CHECK(codeOf(looped) == codes::kTimeout);
    CHECK(repl.isEnded());
    CHECK(codeOf(eval(repl, "x")) == codes::kTimeout);
}

// ---- Session against the helper ---------------------------------------------------------

TEST_CASE("a REPL session keeps definitions in its helper", "[extensions][repl][host]") {
    SchemeReplSession session;
    session.setHelperProgram(QStringLiteral(ZINC_EXTENSION_HOST_PATH));
    CHECK_FALSE(session.isStarted());

    REQUIRE(waitFor(session, "(define radius 3)").ok());
    CHECK(session.isStarted());
    const ReplReply area = waitFor(session, "(display \"r=\") (display radius) (* radius radius)");
    REQUIRE(area.ok());
    CHECK(area.output == QStringLiteral("r=3"));
    CHECK(area.value == QStringLiteral("9"));

    // A second session is a separate helper with its own definitions.
    SchemeReplSession other;
    other.setHelperProgram(QStringLiteral(ZINC_EXTENSION_HOST_PATH));
    CHECK(codeOf(waitFor(other, "radius")) == codes::kSchemeError);
    CHECK(waitFor(session, "radius").value == QStringLiteral("3"));
}

TEST_CASE("a REPL session allows one evaluation at a time", "[extensions][repl][host]") {
    SchemeReplSession session;
    session.setHelperProgram(QStringLiteral(ZINC_EXTENSION_HOST_PATH));
    std::optional<ReplReply> first;
    session.evaluate("(dotimes (i 3000) i) 'first", 5000, [&](const ReplReply& r) { first = r; });
    CHECK(session.isBusy());
    const ReplReply second = waitFor(session, "'second");
    CHECK(codeOf(second) == codes::kBusy);
    REQUIRE(waitUntil([&] { return first.has_value(); }, 10000));
    CHECK(first->value == QStringLiteral("first"));
    CHECK(waitFor(session, "'third").value == QStringLiteral("third"));
}

TEST_CASE("a REPL timeout ends the session and the next run starts fresh",
          "[extensions][repl][host][timeout]") {
    SchemeReplSession session;
    session.setHelperProgram(QStringLiteral(ZINC_EXTENSION_HOST_PATH));
    EndedSpy ended(session);
    REQUIRE(waitFor(session, "(define x 1)").ok());

    const ReplReply looped = waitFor(session, "(let loop () (loop))", 300);
    CHECK(codeOf(looped) == codes::kTimeout);
    REQUIRE(ended.codes.size() == 1);
    CHECK(ended.codes.at(0) == codes::kTimeout);
    CHECK_FALSE(session.isStarted());

    CHECK(codeOf(waitFor(session, "x")) == codes::kSchemeError);  // definitions are gone
    CHECK(waitFor(session, "(+ 1 1)").value == QStringLiteral("2"));
    CHECK(ended.codes.size() == 1);
}

TEST_CASE("stop ends a running evaluation", "[extensions][repl][host]") {
    SchemeReplSession session;
    session.setHelperProgram(QStringLiteral(ZINC_EXTENSION_HOST_PATH));
    EndedSpy ended(session);
    std::optional<ReplReply> reply;
    session.evaluate("(let loop () (loop))", 30000, [&](const ReplReply& r) { reply = r; });
    QTimer::singleShot(200, &session, [&] { session.stop(); });
    REQUIRE(waitUntil([&] { return reply.has_value(); }, 5000));
    CHECK(codeOf(*reply) == codes::kCancelled);
    REQUIRE(ended.codes.size() == 1);
    CHECK(ended.codes.at(0) == codes::kCancelled);
    CHECK(waitFor(session, "'again").value == QStringLiteral("again"));
}

TEST_CASE("misbehaving REPL helpers end the session with an error", "[extensions][repl][host]") {
    const auto [mode, code] = GENERATE(table<const char*, QString>({
        {"crash", codes::kHelperFailed},
        {"exit", codes::kHelperFailed},
        {"garbage", codes::kMalformedResult},
        {"wrong-id", codes::kProtocolError},
        {"oversize-header", codes::kResponseTooLarge},
        {"hang", codes::kTimeout},
    }));
    INFO(mode);
    FakeMode fake(mode);
    SchemeReplSession session;
    session.setHelperProgram(QStringLiteral(ZINC_EXTENSION_FAKE_HOST_PATH));
    session.setKillGraceMs(100);
    EndedSpy ended(session);
    const ReplReply reply = waitFor(session, "1", 200);
    CHECK(codeOf(reply) == code);
    CHECK(ended.codes.size() == 1);
    CHECK_FALSE(session.isStarted());
}

TEST_CASE("a missing helper fails without starting a session", "[extensions][repl][host]") {
    SchemeReplSession session;
    session.setHelperProgram(QStringLiteral("/nonexistent/zinc-extension-host"));
    CHECK(codeOf(waitFor(session, "1")) == codes::kHelperNotFound);
    CHECK_FALSE(session.isStarted());
}

TEST_CASE("destroying a REPL session terminates its helper without callbacks",
          "[extensions][repl][host]") {
    bool called = false;
    {
        SchemeReplSession session;
        session.setHelperProgram(QStringLiteral(ZINC_EXTENSION_HOST_PATH));
        session.evaluate("(let loop () (loop))", 30000, [&](const ReplReply&) { called = true; });
        waitMs(100);
    }
    waitMs(50);
    CHECK_FALSE(called);
}

TEST_CASE("REPL init requests and replies round-trip", "[extensions][repl][protocol][control]") {
    const ReplInitRequest request{7, QStringLiteral("/home/u/init.scm")};
    const auto message = parseReplMessage(serializeReplInitRequest(request));
    REQUIRE(message.is_ok());
    REQUIRE(std::holds_alternative<ReplInitRequest>(message.unwrap()));
    CHECK(std::get<ReplInitRequest>(message.unwrap()) == request);

    ReplInitReply ok;
    ok.id = 7;
    ok.output = QStringLiteral("hi\n");
    ok.truncated = true;
    const auto okParsed = parseReplInitReply(serializeReplInitReply(ok));
    REQUIRE(okParsed.is_ok());
    CHECK(okParsed.unwrap() == ok);

    ReplInitReply bad;
    bad.id = 8;
    bad.error = ExtensionError{codes::kInitError, QStringLiteral("init file /x, line 3: boom"), {}, 3};
    const auto badParsed = parseReplInitReply(serializeReplInitReply(bad));
    REQUIRE(badParsed.is_ok());
    CHECK(badParsed.unwrap() == bad);
    CHECK_FALSE(badParsed.unwrap().ok());

    // An init reply is not an eval reply, and the other way round.
    CHECK(parseReplReply(serializeReplInitReply(ok)).is_err());
    CHECK(parseReplInitReply(serializeReplReply(ReplReply{})).is_err());
    CHECK(parseReplInitReply(R"({"protocol":1,"op":"init","id":1,"ok":true,"output":"","error":{"code":"x","message":"y"}})")
              .is_err());
    CHECK(parseReplInitReply(R"({"protocol":1,"op":"init","id":1,"ok":false,"output":""})").is_err());
}

TEST_CASE("REPL messages accept eval and init and refuse the rest", "[extensions][repl][protocol][control]") {
    const auto eval = parseReplMessage(serializeReplRequest(ReplRequest{3, "(+ 1 2)", 500}));
    REQUIRE(eval.is_ok());
    CHECK(std::get<ReplRequest>(eval.unwrap()) == ReplRequest{3, "(+ 1 2)", 500});

    CHECK(parseReplMessage(R"({"protocol":1,"op":"init","id":1})").is_err());
    CHECK(parseReplMessage(R"({"protocol":1,"op":"init","id":1,"path":""})").is_err());
    CHECK(parseReplMessage(R"({"protocol":1,"op":"init","id":-1,"path":"/a"})").is_err());
    CHECK(parseReplMessage(R"({"protocol":1,"op":"init","id":1,"path":"/a","x":1})").is_err());
    CHECK(parseReplMessage(R"({"protocol":1,"op":"other","id":1})").is_err());
    CHECK(parseReplRequest(serializeReplInitRequest({1, "/a"})).is_err());
}

TEST_CASE("an eval timeout of 0 means unlimited and round-trips", "[extensions][repl][protocol][control]") {
    static_assert(limits::kUnlimitedTimeoutMs == 0);
    const ReplRequest unlimited{4, "(loop)", limits::kUnlimitedTimeoutMs};
    const auto parsed = parseReplRequest(serializeReplRequest(unlimited));
    REQUIRE(parsed.is_ok());
    CHECK(parsed.unwrap().timeoutMs == 0);
    // Positive values keep their clamping; negative ones become the minimum, not unlimited.
    CHECK(parseReplRequest(serializeReplRequest(ReplRequest{1, "x", -5})).unwrap().timeoutMs == 1);
    CHECK(parseReplRequest(serializeReplRequest(ReplRequest{1, "x", 10000000})).unwrap().timeoutMs
          == limits::kMaxTimeoutMs);
}
