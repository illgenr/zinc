// The Gambit helper's application API bridge (plan/application-api.md, milestone 3): the Scheme
// wrappers zinc-call and zinc-context, their JSON encoding in both directions, the errors they
// raise, and where they are unavailable. The helper is the real Gambit helper; the application's
// end is an in-process stand-in (a SchemeReplSession handler), so these tests need no GUI.

#include "extensions/ExtensionHostClient.hpp"
#include "extensions/SchemeReplSession.hpp"
#include "fixtures.hpp"
#include "catch_qt.hpp"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QTemporaryDir>
#include <QTimer>

#include <catch2/catch_test_macros.hpp>

#include <optional>
#include <vector>

using namespace zinc::extensions;

namespace {

struct Fake {
    std::vector<ApiCall> calls;
    // method -> answer
    std::function<ApiAnswer(const ApiCall&)> answer = [](const ApiCall& call) {
        ApiAnswer a;
        a.ok = true;
        a.result = QJsonObject{{QStringLiteral("params"), call.params}};
        return a;
    };
};

struct Gambit {
    SchemeReplSession session;
    Fake fake;
    explicit Gambit(const QString& initPath = {}) {
        session.setHelperProgram(QStringLiteral(ZINC_EXTENSION_GAMBIT_HOST_PATH));
        session.setKillGraceMs(1000);
        session.setTerminateGraceMs(200);
        if (!initPath.isEmpty()) session.setInitPath(initPath);
    }
    void grant() {
        session.setApiHandler([this](const ApiCall& call, ApiCompletion done) {
            fake.calls.push_back(call);
            done(fake.answer(call));
        });
    }
    ReplReply eval(const QString& source, int timeoutMs = 10000) {
        std::optional<ReplReply> reply;
        QEventLoop loop;
        session.evaluate(source, timeoutMs, [&](const ReplReply& r) {
            reply = r;
            loop.quit();
        });
        QTimer::singleShot(40000, &loop, &QEventLoop::quit);
        if (!reply) loop.exec();
        REQUIRE(reply.has_value());
        return *reply;
    }
};

QString codeOf(const ReplReply& reply) {
    return reply.error ? reply.error->code : QString();
}

QString valueOf(const ReplReply& reply) {
    INFO(qPrintable((reply.error ? reply.error->message : QString()) + " | " + reply.output));
    REQUIRE_FALSE(reply.error.has_value());
    return reply.value.value_or(QString());
}

}  // namespace

TEST_CASE("both the Gambit and Biwa helpers advertise the application API",
          "[gambit][repl-api][negotiation]") {
    Gambit gambit;
    gambit.grant();
    REQUIRE(valueOf(gambit.eval("(+ 1 2)")) == "3");
    CHECK(gambit.session.helperHasApi());

    SchemeReplSession biwa;
    biwa.setHelperProgram(QStringLiteral(ZINC_EXTENSION_HOST_PATH));
    std::optional<ReplReply> reply;
    QEventLoop loop;
    biwa.evaluate("(+ 1 2)", 10000, [&](const ReplReply& r) { reply = r; loop.quit(); });
    QTimer::singleShot(30000, &loop, &QEventLoop::quit);
    if (!reply) loop.exec();
    REQUIRE(reply.has_value());
    CHECK_FALSE(reply->error.has_value());
    CHECK(reply->value == QString("3"));
    CHECK(biwa.helperHasApi());
}

TEST_CASE("zinc-call encodes Scheme data as JSON", "[gambit][repl-api][encoding]") {
    Gambit gambit;
    gambit.grant();
    const QString source = QStringLiteral(
        "(zinc-call \"test.echo\"\n"
        "  (list (cons \"i\" 42) (cons 'sym #t) (cons \"f\" #f) (cons \"n\" 'null)\n"
        "        (cons \"x\" 2.5) (cons \"neg\" -7) (cons \"fl\" 100.) (cons \"half\" .5)\n"
        "        (cons \"v\" (vector 1 \"two\" #(3) '()))\n"
        "        (cons \"empty-obj\" '()) (cons \"empty-arr\" (vector))\n"
        "        (cons \"u\" \"h\u00e9llo\\n\u00ab\\\"q\\\"\\\\ \U0001F600 \\x1f;\")\n"
        "        (cons \"nested\" (list (cons \"k\" (vector (list (cons \"z\" 1))))))))");
    const ReplReply reply = gambit.eval(source);
    REQUIRE_FALSE(reply.error.has_value());
    REQUIRE(gambit.fake.calls.size() == 1);
    const ApiCall& call = gambit.fake.calls[0];
    CHECK(call.method == QStringLiteral("test.echo"));
    const QJsonObject p = call.params;
    CHECK(p.value("i").toInt() == 42);
    CHECK(p.value("sym").toBool() == true);
    CHECK(p.value("f").isBool());
    CHECK(p.value("f").toBool() == false);
    CHECK(p.value("n").isNull());
    CHECK(p.value("x").toDouble() == 2.5);
    CHECK(p.value("neg").toInt() == -7);
    CHECK(p.value("fl").toDouble() == 100.0);
    CHECK(p.value("half").toDouble() == 0.5);
    const QJsonArray v = p.value("v").toArray();
    REQUIRE(v.size() == 4);
    CHECK(v[1].toString() == "two");
    CHECK(v[2].toArray().size() == 1);
    CHECK(v[3].isObject());
    CHECK(v[3].toObject().isEmpty());
    CHECK(p.value("empty-obj").isObject());
    CHECK(p.value("empty-arr").isArray());
    CHECK(p.value("u").toString() == QString::fromUtf8("h\u00e9llo\n\u00ab\"q\"\\ \U0001F600 \x1f"));
    CHECK(p.value("nested").toObject().value("k").toArray()[0].toObject().value("z").toInt() == 1);
}

TEST_CASE("zinc-call decodes JSON results into alists, vectors and the null symbol",
          "[gambit][repl-api][encoding]") {
    Gambit gambit;
    gambit.fake.answer = [](const ApiCall&) {
        ApiAnswer a;
        a.ok = true;
        a.result = QJsonObject{
            {"a", QJsonArray{1, true, false, QJsonValue(QJsonValue::Null), "x", 1.5}},
            {"e", QJsonArray{}},
            {"o", QJsonObject{}},
            {"s", QString::fromUtf8("\u00e9\n\U0001F600\"")},
            {"big", 1e20},
            {"inner", QJsonObject{{"k", QJsonArray{QJsonObject{{"z", 3}}}}}},
        };
        return a;
    };
    gambit.grant();
    const QString written = valueOf(gambit.eval("(zinc-call \"test.any\" '())"));
    CHECK(written == QString::fromUtf8(
        "((\"a\" . #(1 #t #f null \"x\" 1.5)) (\"big\" . 1e20) (\"e\" . #()) "
        "(\"inner\" (\"k\" . #(((\"z\" . 3))))) (\"o\") (\"s\" . \"\u00e9\\n\U0001F600\\\"\"))"));
}

TEST_CASE("an error response is raised as a zinc-api-error with accessible fields",
          "[gambit][repl-api][errors]") {
    Gambit gambit;
    gambit.fake.answer = [](const ApiCall&) {
        ApiAnswer a;
        a.ok = false;
        a.error = QJsonObject{{"code", "stale-target"},
                              {"message", "The block is gone"},
                              {"details", QJsonObject{{"reason", "block-deleted"}}}};
        return a;
    };
    gambit.grant();
    const QString caught = valueOf(gambit.eval(
        "(with-exception-catcher\n"
        "  (lambda (e) (if (zinc-api-error? e)\n"
        "                  (list (zinc-api-error-code e) (zinc-api-error-message e) (zinc-api-error-details e))\n"
        "                  'other))\n"
        "  (lambda () (zinc-call \"blocks.insert\" '()) 'returned))"));
    CHECK(caught == QString("(\"stale-target\" \"The block is gone\" ((\"reason\" . \"block-deleted\")))"));

    // Uncaught, the cell shows `code: message` and the session survives.
    const ReplReply uncaught = gambit.eval("(zinc-call \"blocks.insert\" '())");
    REQUIRE(uncaught.error.has_value());
    CHECK(uncaught.error->code == QString("scheme-error"));
    CHECK(uncaught.error->message == QString("stale-target: The block is gone"));
    CHECK(valueOf(gambit.eval("(+ 40 2)")) == "42");
}

TEST_CASE("data that cannot be sent is rejected before anything is sent",
          "[gambit][repl-api][encoding]") {
    Gambit gambit;
    gambit.grant();
    const QStringList bad = {
        "(lambda (x) x)",                                  // a procedure
        "(cons \"a\" 1)",                                  // an improper list is not an object
        "'((\"a\" . 1) (\"a\" . 2))",                      // duplicate keys
        "'(1 2 3)",                                        // a plain list is not an array
        "(list (cons \"a\" +nan.0))",                      // not finite
        "(list (cons \"a\" +inf.0))",
        "(list (cons \"a\" 1/2))",                         // a rational
        "(list (cons \"a\" 9007199254740993))",            // beyond 2^53
        "(list (cons \"a\" #\\x))",                        // a character
        "(list (cons 1 2))",                               // a key that is not a string or symbol
    };
    for (const QString& datum : bad) {
        INFO(datum.toStdString());
        const QString code = valueOf(gambit.eval(
            "(with-exception-catcher (lambda (e) (if (zinc-api-error? e) (zinc-api-error-code e) 'other))\n"
            "  (lambda () (zinc-call \"test.echo\" " + datum + ") 'sent))"));
        CHECK(code == QString("\"invalid-arguments\""));
    }
    CHECK(gambit.fake.calls.empty());
    // A circular structure stops at the depth limit instead of looping.
    const QString circular = valueOf(gambit.eval(
        "(define c (list (cons \"a\" 1))) (set-cdr! (car c) c)\n"
        "(with-exception-catcher (lambda (e) (zinc-api-error-code e)) (lambda () (zinc-call \"test.echo\" c)))"));
    CHECK(circular == QString("\"invalid-arguments\""));
    // The method must be a string or symbol; a symbol is accepted.
    CHECK(valueOf(gambit.eval("(with-exception-catcher (lambda (e) (zinc-api-error-code e)) (lambda () (zinc-call 42 '())))"))
          == QString("\"invalid-arguments\""));
    REQUIRE_FALSE(gambit.eval("(zinc-call 'test.echo '())").error.has_value());
    REQUIRE(gambit.fake.calls.size() == 1);
    CHECK(gambit.fake.calls[0].method == QString("test.echo"));
}

TEST_CASE("zinc-context is the context.get call", "[gambit][repl-api]") {
    Gambit gambit;
    gambit.fake.answer = [](const ApiCall& call) {
        ApiAnswer a;
        a.ok = call.method == QStringLiteral("context.get");
        a.result = QJsonObject{{"pageId", "p1"}, {"generation", 3}};
        return a;
    };
    gambit.grant();
    CHECK(valueOf(gambit.eval("(zinc-context)")) == QString("((\"generation\" . 3) (\"pageId\" . \"p1\"))"));
    REQUIRE(gambit.fake.calls.size() == 1);
    CHECK(gambit.fake.calls[0].params.isEmpty());
}

TEST_CASE("without a grant the API answers permission-denied and the cell keeps running",
          "[gambit][repl-api][negotiation]") {
    Gambit gambit;  // no handler installed
    const QString code = valueOf(gambit.eval(
        "(with-exception-catcher (lambda (e) (zinc-api-error-code e)) (lambda () (zinc-call \"api.describe\" '())))"));
    CHECK(code == QString("\"permission-denied\""));
    CHECK(valueOf(gambit.eval("(+ 1 1)")) == "2");
}

TEST_CASE("the application API is not available while the init file loads",
          "[gambit][repl-api][init]") {
    QTemporaryDir dir;
    QFile init(dir.filePath("init.scm"));
    REQUIRE(init.open(QIODevice::WriteOnly));
    init.write("(define init-saw (with-exception-catcher\n"
               "  (lambda (e) (zinc-api-error-code e))\n"
               "  (lambda () (zinc-call \"api.describe\" '()))))\n");
    init.close();
    Gambit gambit(init.fileName());
    gambit.grant();
    // The init file ran (it defined init-saw without failing) and the call never left the helper.
    CHECK(valueOf(gambit.eval("init-saw")) == QString("\"permission-denied\""));
    CHECK(gambit.fake.calls.empty());
    // Cells afterwards can call.
    REQUIRE_FALSE(gambit.eval("(zinc-call \"test.echo\" '())").error.has_value());
    CHECK(gambit.fake.calls.size() == 1);
}

TEST_CASE("two Scheme threads calling at once are serialized, one outstanding at a time",
          "[gambit][repl-api][nested]") {
    Gambit gambit;
    int outstanding = 0;
    int maxOutstanding = 0;
    std::vector<ApiCompletion> held;
    gambit.session.setApiHandler([&](const ApiCall& call, ApiCompletion done) {
        gambit.fake.calls.push_back(call);
        ++outstanding;
        maxOutstanding = std::max(maxOutstanding, outstanding);
        // Answer a little later so the second thread has certainly asked in the meantime.
        QTimer::singleShot(80, [&outstanding, done] {
            --outstanding;
            ApiAnswer a;
            a.ok = true;
            done(a);
        });
    });
    const QString source =
        "(define t1 (make-thread (lambda () (zinc-call \"test.one\" '()) 'a)))\n"
        "(define t2 (make-thread (lambda () (zinc-call \"test.two\" '()) 'b)))\n"
        "(thread-start! t1) (thread-start! t2)\n"
        "(list (thread-join! t1) (thread-join! t2))";
    CHECK(valueOf(gambit.eval(source)) == QString("(a b)"));
    CHECK(gambit.fake.calls.size() == 2);
    CHECK(maxOutstanding == 1);
}

TEST_CASE("a call that committed stays committed when the cell then raises",
          "[gambit][repl-api][committed]") {
    Gambit gambit;
    int effects = 0;
    gambit.session.setApiHandler([&](const ApiCall&, ApiCompletion done) {
        ++effects;
        ApiAnswer a;
        a.ok = true;
        done(a);
    });
    const ReplReply reply = gambit.eval("(zinc-call \"blocks.insert\" '()) (car 5)");
    REQUIRE(reply.error.has_value());
    CHECK(effects == 1);
    CHECK(valueOf(gambit.eval("(+ 1 2)")) == "3");
}

TEST_CASE("stop while a Gambit cell waits for the application tears the session down",
          "[gambit][repl-api][stop]") {
    Gambit gambit;
    ApiCompletion held;
    std::optional<ApiCall> call;
    gambit.session.setApiHandler([&](const ApiCall& c, ApiCompletion done) {
        call = c;
        held = std::move(done);
    });
    std::optional<ReplReply> reply;
    gambit.session.evaluate("(zinc-call \"test.slow\" '())", 0, [&](const ReplReply& r) { reply = r; });
    QElapsedTimer timer;
    timer.start();
    while (!call && timer.elapsed() < 20000) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    REQUIRE(call.has_value());
    gambit.session.stop();
    while (!reply && timer.elapsed() < 25000) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    REQUIRE(reply.has_value());
    CHECK(codeOf(*reply) == QString("cancelled"));
    CHECK(call->cancelled());
    held(ApiAnswer{});  // late: dropped
    CHECK_FALSE(gambit.session.isStarted());
}

TEST_CASE("the cell's own deadline still applies while it waits for the application",
          "[gambit][repl-api][watchdog]") {
    Gambit gambit;
    std::vector<ApiCompletion> held;
    gambit.session.setApiHandler([&](const ApiCall&, ApiCompletion done) { held.push_back(std::move(done)); });
    const ReplReply reply = gambit.eval("(zinc-call \"test.slow\" '())", 600);
    CHECK(codeOf(reply) == QString("timeout"));
    CHECK_FALSE(gambit.session.isStarted());
}

TEST_CASE("Gambit extension commands can call the application API while init.scm still refuses it",
          "[gambit][repl-api][negotiation][command]") {
    ExtensionHostClient client;
    client.setHelperProgram(QStringLiteral(ZINC_EXTENSION_GAMBIT_HOST_PATH));

    SECTION("without an ApiHandler, zinc-call raises permission-denied") {
        RunRequest request = test::sourceRequest(
            "(define-command \"c\" (lambda ()\n"
            "  (message (with-exception-catcher (lambda (e) (zinc-api-error-code e))\n"
            "    (lambda () (zinc-call \"api.describe\" '()))))))",
            "c", {});
        std::optional<RunOutcome> outcome;
        QEventLoop loop;
        client.run(request, [&](const RunOutcome& o) { outcome = o; loop.quit(); });
        QTimer::singleShot(30000, &loop, &QEventLoop::quit);
        if (!outcome) loop.exec();
        REQUIRE(outcome.has_value());
        REQUIRE_FALSE(outcome->error.has_value());
        CHECK(outcome->result->text == QString("permission-denied"));
    }

    SECTION("with an ApiHandler, a command calls zinc-context and multiple zinc-call methods, while init.scm is still denied") {
        QTemporaryDir dir;
        QFile init(dir.filePath("init.scm"));
        REQUIRE(init.open(QIODevice::WriteOnly));
        init.write("(define init-saw (with-exception-catcher\n"
                   "  (lambda (e) (zinc-api-error-code e))\n"
                   "  (lambda () (zinc-call \"api.describe\" '()))))\n");
        init.close();

        std::vector<ApiCall> calls;
        RunRequest request = test::sourceRequest(
            "(define-command \"c\" (lambda ()\n"
            "  (let* ((ctx (zinc-context))\n"
            "         (p (cdr (assoc \"pageId\" ctx)))\n"
            "         (r (zinc-call \"test.echo\" (list (cons \"page\" p)))))\n"
            "    (message (string-append init-saw \":\" p \":\" (cdr (assoc \"echo\" r)))))))",
            "c", {});
        request.initPath = init.fileName();
        std::optional<RunOutcome> outcome;
        QEventLoop loop;
        client.run(
            request,
            [&](const RunOutcome& o) { outcome = o; loop.quit(); },
            [&](const ApiCall& call, ApiCompletion done) {
                calls.push_back(call);
                ApiAnswer a;
                a.ok = true;
                if (call.method == QStringLiteral("context.get")) {
                    a.result = QJsonObject{{QStringLiteral("pageId"), QStringLiteral("p9")}};
                } else {
                    a.result = QJsonObject{{QStringLiteral("echo"), call.params.value(QStringLiteral("page")).toString()}};
                }
                done(a);
            });
        QTimer::singleShot(30000, &loop, &QEventLoop::quit);
        if (!outcome) loop.exec();
        REQUIRE(outcome.has_value());
        REQUIRE_FALSE(outcome->error.has_value());
        CHECK(outcome->result->text == QString("permission-denied:p9:p9"));
        REQUIRE(calls.size() == 2);
        CHECK(calls[0].method == QStringLiteral("context.get"));
        CHECK(calls[1].method == QStringLiteral("test.echo"));
    }

    SECTION("command timeout aborts an in-flight API call promptly") {
        std::vector<ApiCompletion> held;
        std::optional<ApiCall> captured;
        RunRequest request = test::sourceRequest(
            "(define-command \"c\" (lambda ()\n"
            "  (zinc-call \"test.slow\" '())\n"
            "  (message \"done\")))",
            "c", {});
        request.timeoutMs = 600;
        std::optional<RunOutcome> outcome;
        QEventLoop loop;
        QElapsedTimer timer;
        timer.start();
        client.run(
            request,
            [&](const RunOutcome& o) { outcome = o; loop.quit(); },
            [&](const ApiCall& call, ApiCompletion done) {
                captured = call;
                held.push_back(std::move(done));
            });
        QTimer::singleShot(30000, &loop, &QEventLoop::quit);
        if (!outcome) loop.exec();
        REQUIRE(outcome.has_value());
        REQUIRE(outcome->error.has_value());
        CHECK(outcome->error->code == QStringLiteral("timeout"));
        CHECK(timer.elapsed() < 5000);
        REQUIRE(captured.has_value());
        CHECK(captured->cancelled());
    }
}
