// The Biwa helper's application API bridge (docs/application-api.md section 13): the Scheme
// wrappers zinc-call and zinc-context, their JSON encoding in both directions, the errors they
// raise, watchdog/stop interruption, and Landlock sandbox compatibility. Uses the real Biwa
// helper with an in-process SchemeReplSession API handler, so these tests need no GUI.

#include "extensions/ExtensionHostClient.hpp"
#include "extensions/SchemeReplSession.hpp"
#include "fixtures.hpp"
#include "catch_qt.hpp"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QJsonArray>
#include <QTimer>

#include <catch2/catch_test_macros.hpp>

#include <optional>
#include <vector>

using namespace zinc::extensions;

namespace {

struct Fake {
    std::vector<ApiCall> calls;
    std::function<ApiAnswer(const ApiCall&)> answer = [](const ApiCall& call) {
        ApiAnswer a;
        a.ok = true;
        a.result = QJsonObject{{QStringLiteral("params"), call.params}};
        return a;
    };
};

struct Biwa {
    SchemeReplSession session;
    Fake fake;
    Biwa() {
        session.setHelperProgram(QStringLiteral(ZINC_EXTENSION_HOST_PATH));
        session.setKillGraceMs(1000);
        session.setTerminateGraceMs(200);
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

TEST_CASE("the Biwa helper advertises the application API and works under the sandbox",
          "[biwa][repl-api][negotiation]") {
    // Runs the default Biwa helper with Linux Landlock sandbox enabled (no ZINC_EXTENSION_NO_SANDBOX).
    Biwa biwa;
    biwa.grant();
    REQUIRE(valueOf(biwa.eval("(+ 1 2)")) == "3");
    CHECK(biwa.session.helperHasApi());
    const ReplReply reply = biwa.eval("(zinc-call \"test.ping\" '((\"k\" . \"v\")))");
    REQUIRE_FALSE(reply.error.has_value());
    REQUIRE(biwa.fake.calls.size() == 1);
    CHECK(biwa.fake.calls[0].method == QStringLiteral("test.ping"));
    CHECK(biwa.fake.calls[0].params.value(QStringLiteral("k")).toString() == QStringLiteral("v"));
}

TEST_CASE("Biwa zinc-call encodes Scheme data as JSON", "[biwa][repl-api][encoding]") {
    Biwa biwa;
    biwa.grant();
    const QString source = QStringLiteral(
        "(zinc-call \"test.echo\"\n"
        "  (list (cons \"i\" 42) (cons 'sym #t) (cons \"f\" #f) (cons \"n\" 'null)\n"
        "        (cons \"x\" 2.5) (cons \"neg\" -7) (cons \"fl\" 100.0) (cons \"half\" 0.5)\n"
        "        (cons \"v\" (vector 1 \"two\" #(3) '()))\n"
        "        (cons \"empty-obj\" '()) (cons \"empty-arr\" (vector))\n"
        "        (cons \"u\" \"h\u00e9llo\\n\u00ab\\\"q\\\"\\\\ \U0001F600\")\n"
        "        (cons \"nested\" (list (cons \"k\" (vector (list (cons \"z\" 1))))))))");
    const ReplReply reply = biwa.eval(source);
    REQUIRE_FALSE(reply.error.has_value());
    REQUIRE(biwa.fake.calls.size() == 1);
    const ApiCall& call = biwa.fake.calls[0];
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
    CHECK(p.value("u").toString() == QString::fromUtf8("h\u00e9llo\n\u00ab\"q\"\\ \U0001F600"));
    CHECK(p.value("nested").toObject().value("k").toArray()[0].toObject().value("z").toInt() == 1);
}

TEST_CASE("Biwa zinc-call decodes JSON results into alists, vectors and the null symbol",
          "[biwa][repl-api][encoding]") {
    Biwa biwa;
    biwa.fake.answer = [](const ApiCall&) {
        ApiAnswer a;
        a.ok = true;
        a.result = QJsonObject{
            {"a", QJsonArray{1, true, false, QJsonValue(QJsonValue::Null), "x", 1.5}},
            {"e", QJsonArray{}},
            {"o", QJsonObject{}},
            {"s", QString::fromUtf8("\u00e9\n\U0001F600\"")},
            {"inner", QJsonObject{{"k", QJsonArray{QJsonObject{{"z", 3}}}}}},
        };
        return a;
    };
    biwa.grant();
    const QString checked = valueOf(biwa.eval(
        "(define r (zinc-call \"test.any\" '()))\n"
        "(define a (cdr (assoc \"a\" r)))\n"
        "(list (vector? a) (vector-length a)\n"
        "      (vector-ref a 0) (vector-ref a 1) (vector-ref a 2)\n"
        "      (eq? (vector-ref a 3) 'null) (vector-ref a 4) (vector-ref a 5)\n"
        "      (equal? (cdr (assoc \"e\" r)) #())\n"
        "      (null? (cdr (assoc \"o\" r)))\n"
        "      (cdr (assoc \"s\" r))\n"
        "      (cdr (assoc \"z\" (vector-ref (cdr (assoc \"k\" (cdr (assoc \"inner\" r)))) 0))))"));
    CHECK(checked == QString::fromUtf8("(#t 6 1 #t #f #t \"x\" 1.5 #t #t \"\u00e9\\n\U0001F600\\\"\" 3)"));
}

TEST_CASE("Biwa error response is raised as a zinc-api-error with accessible fields",
          "[biwa][repl-api][errors]") {
    Biwa biwa;
    biwa.fake.answer = [](const ApiCall&) {
        ApiAnswer a;
        a.ok = false;
        a.error = QJsonObject{{"code", "stale-target"},
                              {"message", "The block is gone"},
                              {"details", QJsonObject{{"reason", "block-deleted"}}}};
        return a;
    };
    biwa.grant();

    // Catchable via with-exception-catcher.
    const QString caught = valueOf(biwa.eval(
        "(with-exception-catcher\n"
        "  (lambda (e) (if (zinc-api-error? e)\n"
        "                  (list (zinc-api-error-code e) (zinc-api-error-message e) (zinc-api-error-details e))\n"
        "                  'other))\n"
        "  (lambda () (zinc-call \"blocks.insert\" '()) 'returned))"));
    CHECK(caught == QString("(\"stale-target\" \"The block is gone\" ((\"reason\" . \"block-deleted\")))"));

    // Catchable via with-exception-handler.
    const QString handled = valueOf(biwa.eval(
        "(with-exception-handler\n"
        "  (lambda (e) (if (zinc-api-error? e) (zinc-api-error-code e) 'other))\n"
        "  (lambda () (zinc-call \"blocks.insert\" '())))"));
    CHECK(handled == QString("\"stale-target\""));

    // Uncaught, the cell shows exact `code: message` and the session survives.
    const ReplReply uncaught = biwa.eval("(zinc-call \"blocks.insert\" '())");
    REQUIRE(uncaught.error.has_value());
    CHECK(uncaught.error->code == QString("scheme-error"));
    CHECK(uncaught.error->message == QString("stale-target: The block is gone"));
    CHECK(valueOf(biwa.eval("(+ 40 2)")) == "42");
}

TEST_CASE("Biwa rejects unencodable data client-side before sending",
          "[biwa][repl-api][encoding]") {
    Biwa biwa;
    biwa.grant();
    const QStringList bad = {
        "(lambda (x) x)",                                  // a procedure
        "(cons \"a\" 1)",                                  // an improper list is not an object
        "'((\"a\" . 1) (\"a\" . 2))",                      // duplicate keys
        "'(1 2 3)",                                        // a plain list is not an array
        "(list (cons \"a\" (/ 0.0 0.0)))",                 // NaN
        "(list (cons \"a\" (/ 1.0 0.0)))",                 // +Infinity
        "(list (cons \"a\" (+ 9007199254740991 2)))",      // integer beyond 2^53
        "(list (cons \"a\" #\\x))",                        // a character
        "(list (cons 1 2))",                               // key not string or symbol
    };
    for (const QString& datum : bad) {
        INFO(datum.toStdString());
        const QString result = valueOf(biwa.eval(
            "(with-exception-catcher\n"
            "  (lambda (e) (if (zinc-api-error? e)\n"
            "                  (list (zinc-api-error-code e)\n"
            "                        (cdr (assoc \"reason\" (zinc-api-error-details e))))\n"
            "                  'other))\n"
            "  (lambda () (zinc-call \"test.echo\" " + datum + ") 'sent))"));
        CHECK(result == QString("(\"invalid-arguments\" \"unencodable-value\")"));
    }
    // Top-level non-object params (vector, number) are also rejected before sending.
    for (const QString& datum : {QStringLiteral("#(1 2)"), QStringLiteral("42")}) {
        INFO(datum.toStdString());
        const QString code = valueOf(biwa.eval(
            "(with-exception-catcher (lambda (e) (zinc-api-error-code e))\n"
            "  (lambda () (zinc-call \"test.echo\" " + datum + ") 'sent))"));
        CHECK(code == QString("\"invalid-arguments\""));
    }
    CHECK(biwa.fake.calls.empty());

    // A circular structure stops at the depth limit instead of looping.
    const QString circular = valueOf(biwa.eval(
        "(define c (list (cons \"a\" 1))) (set-cdr! (car c) c)\n"
        "(with-exception-catcher\n"
        "  (lambda (e) (list (zinc-api-error-code e)\n"
        "                    (cdr (assoc \"reason\" (zinc-api-error-details e)))))\n"
        "  (lambda () (zinc-call \"test.echo\" c)))"));
    CHECK(circular == QString("(\"invalid-arguments\" \"unencodable-value\")"));
    CHECK(biwa.fake.calls.empty());

    // The method must be a string or symbol; a symbol is accepted.
    CHECK(valueOf(biwa.eval(
              "(with-exception-catcher (lambda (e) (zinc-api-error-code e))\n"
              "  (lambda () (zinc-call 42 '())))"))
          == QString("\"invalid-arguments\""));
    REQUIRE_FALSE(biwa.eval("(zinc-call 'test.echo '())").error.has_value());
    REQUIRE(biwa.fake.calls.size() == 1);
    CHECK(biwa.fake.calls[0].method == QString("test.echo"));
}

TEST_CASE("Biwa zinc-context is the context.get call", "[biwa][repl-api]") {
    Biwa biwa;
    biwa.fake.answer = [](const ApiCall& call) {
        ApiAnswer a;
        a.ok = call.method == QStringLiteral("context.get");
        a.result = QJsonObject{{"pageId", "p1"}, {"generation", 3}};
        return a;
    };
    biwa.grant();
    CHECK(valueOf(biwa.eval("(zinc-context)")) == QString("((\"generation\" . 3) (\"pageId\" . \"p1\"))"));
    REQUIRE(biwa.fake.calls.size() == 1);
    CHECK(biwa.fake.calls[0].params.isEmpty());
}

TEST_CASE("Biwa without a grant answers permission-denied and keeps running",
          "[biwa][repl-api][negotiation]") {
    Biwa biwa;  // no handler installed
    const QString code = valueOf(biwa.eval(
        "(with-exception-catcher (lambda (e) (zinc-api-error-code e))\n"
        "  (lambda () (zinc-call \"api.describe\" '())))"));
    CHECK(code == QString("\"permission-denied\""));
    CHECK(valueOf(biwa.eval("(+ 1 1)")) == "2");
}

TEST_CASE("Biwa call that committed stays committed when the cell then raises",
          "[biwa][repl-api][committed]") {
    Biwa biwa;
    int effects = 0;
    biwa.session.setApiHandler([&](const ApiCall&, ApiCompletion done) {
        ++effects;
        ApiAnswer a;
        a.ok = true;
        done(a);
    });
    const ReplReply reply = biwa.eval("(zinc-call \"blocks.insert\" '()) (car 5)");
    REQUIRE(reply.error.has_value());
    CHECK(effects == 1);
    CHECK(valueOf(biwa.eval("(+ 1 2)")) == "3");
}

TEST_CASE("Biwa stop while waiting for the application tears the session down",
          "[biwa][repl-api][stop]") {
    Biwa biwa;
    ApiCompletion held;
    std::optional<ApiCall> call;
    biwa.session.setApiHandler([&](const ApiCall& c, ApiCompletion done) {
        call = c;
        held = std::move(done);
    });
    std::optional<ReplReply> reply;
    biwa.session.evaluate("(zinc-call \"test.slow\" '())", 10000, [&](const ReplReply& r) { reply = r; });
    QElapsedTimer timer;
    timer.start();
    while (!call && timer.elapsed() < 20000) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    REQUIRE(call.has_value());
    biwa.session.stop();
    while (!reply && timer.elapsed() < 25000) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    REQUIRE(reply.has_value());
    CHECK(codeOf(*reply) == QString("cancelled"));
    CHECK(call->cancelled());
    held(ApiAnswer{});  // late: dropped
    CHECK_FALSE(biwa.session.isStarted());
}

TEST_CASE("Biwa watchdog interrupts an in-flight API wait promptly",
          "[biwa][repl-api][watchdog]") {
    Biwa biwa;
    std::vector<ApiCompletion> held;
    biwa.session.setApiHandler([&](const ApiCall&, ApiCompletion done) { held.push_back(std::move(done)); });
    QElapsedTimer timer;
    timer.start();
    const ReplReply reply = biwa.eval("(zinc-call \"test.slow\" '())", 400);
    CHECK(codeOf(reply) == QString("timeout"));
    CHECK(timer.elapsed() < 5000);
    CHECK_FALSE(biwa.session.isStarted());
}

TEST_CASE("Biwa extension commands can call the application API with a handler and get permission-denied without one",
          "[biwa][repl-api][negotiation][command]") {
    ExtensionHostClient client;
    client.setHelperProgram(QStringLiteral(ZINC_EXTENSION_HOST_PATH));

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

    SECTION("with an ApiHandler, a command calls zinc-context and multiple zinc-call methods sequentially") {
        std::vector<ApiCall> calls;
        RunRequest request = test::sourceRequest(
            "(define-command \"c\" (lambda ()\n"
            "  (let* ((ctx (zinc-context))\n"
            "         (p (cdr (assoc \"pageId\" ctx)))\n"
            "         (r (zinc-call \"test.echo\" (list (cons \"page\" p)))))\n"
            "    (message (string-append p \":\" (cdr (assoc \"echo\" r)))))))",
            "c", {});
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
                    a.result = QJsonObject{{QStringLiteral("pageId"), QStringLiteral("p42")}};
                } else {
                    a.result = QJsonObject{{QStringLiteral("echo"), call.params.value(QStringLiteral("page")).toString()}};
                }
                done(a);
            });
        QTimer::singleShot(30000, &loop, &QEventLoop::quit);
        if (!outcome) loop.exec();
        REQUIRE(outcome.has_value());
        REQUIRE_FALSE(outcome->error.has_value());
        CHECK(outcome->result->text == QString("p42:p42"));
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
        request.timeoutMs = 400;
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
