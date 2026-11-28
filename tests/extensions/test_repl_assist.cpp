// Live assist (completion and hover) of the built-in Scheme helpers through SchemeReplSession
// (plan/language-providers.md, milestone 4): which bindings a session can list, that listing
// never runs user code, and the session rules around it (idle only, Run first, Stop clears).

#include "extensions/ReplProtocol.hpp"
#include "extensions/SchemeReplSession.hpp"

#include "catch_qt.hpp"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonObject>
#include <QTimer>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <memory>
#include <optional>
#include <vector>

using namespace zinc::extensions;

namespace {

struct Helper {
    QString name;
    QString path;
};

std::vector<Helper> allHelpers() {
    std::vector<Helper> helpers{{QStringLiteral("biwa"), QStringLiteral(ZINC_EXTENSION_HOST_PATH)}};
#ifdef ZINC_EXTENSION_GAMBIT_HOST_PATH
    helpers.push_back({QStringLiteral("gambit"), QStringLiteral(ZINC_EXTENSION_GAMBIT_HOST_PATH)});
#endif
    return helpers;
}

template <typename Pred>
bool waitUntil(Pred done, int maxMs) {
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < maxMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    return done();
}

ReplReply run(SchemeReplSession& session, const QString& source, int timeoutMs = 10000) {
    std::optional<ReplReply> reply;
    session.evaluate(source, timeoutMs, [&](const ReplReply& r) { reply = r; });
    REQUIRE(waitUntil([&] { return reply.has_value(); }, 30000));
    return *reply;
}

// A query answered synchronously enough for a test: nullopt when assist() refused it.
std::optional<ReplAssistReply> ask(SchemeReplSession& session, AssistKind kind, const QString& source,
                                   int cursor) {
    std::optional<ReplAssistReply> reply;
    if (!session.assist(kind, source, cursor, [&](const ReplAssistReply& r) { reply = r; })) {
        return std::nullopt;
    }
    REQUIRE(waitUntil([&] { return reply.has_value(); }, 10000));
    return reply;
}

QStringList labelsOf(const ReplAssistReply& reply) {
    QStringList out;
    for (const QJsonValue& v : reply.wire.items.toArray()) {
        out << v.toObject().value("label").toString();
    }
    out.sort();
    return out;
}

QString detailOf(const ReplAssistReply& reply, const QString& label) {
    for (const QJsonValue& v : reply.wire.items.toArray()) {
        if (v.toObject().value("label").toString() == label) return v.toObject().value("detail").toString();
    }
    return {};
}

std::unique_ptr<SchemeReplSession> sessionFor(const Helper& h) {
    auto session = std::make_unique<SchemeReplSession>();
    session->setHelperProgram(h.path);
    return session;
}

}  // namespace

TEST_CASE("the assist wire frames round-trip", "[assist][repl-protocol]") {
    const ReplAssistRequest request{7, AssistKind::Hover, "(car x)", 2};
    const auto parsed = parseReplMessage(serializeReplAssistRequest(request));
    REQUIRE(parsed.is_ok());
    CHECK(std::get<ReplAssistRequest>(parsed.unwrap()) == request);

    ReplAssistReply reply;
    reply.kind = AssistKind::Complete;
    reply.wire.id = 7;
    reply.wire.items = QJsonArray{QJsonObject{{"label", "foo"}, {"detail", "procedure"}}};
    const auto back = parseReplAssistReply(serializeReplAssistReply(reply));
    REQUIRE(back.is_ok());
    CHECK(back.unwrap().wire.items == reply.wire.items);

    reply.error = ExtensionError{"unavailable", "no", {}, 0};
    const auto failed = parseReplAssistReply(serializeReplAssistReply(reply));
    REQUIRE(failed.is_ok());
    CHECK(failed.unwrap().error->code == "unavailable");

    // Strict: unknown fields, wrong ids, negative cursors.
    CHECK(parseReplAssistReply(R"({"protocol":1,"op":"hover","id":1,"ok":true,"items":[]})").is_err());
    CHECK(parseReplAssistReply(R"({"protocol":1,"op":"complete","id":-1,"ok":true,"items":[]})").is_err());
    CHECK(parseReplAssistReply(R"({"protocol":2,"op":"complete","id":1,"ok":true,"items":[]})").is_err());
    CHECK(parseReplMessage(R"({"protocol":1,"op":"complete","id":1,"source":"x","cursor":-1})").is_err());
    CHECK(parseReplMessage(R"({"protocol":1,"op":"complete","id":1,"source":"x","cursor":1,"extra":1})").is_err());
}

TEST_CASE("the ready frame advertises the assist ops", "[assist][repl-protocol]") {
    const auto plain = parseHelperControlFrame(serializeReadyFrame());
    REQUIRE(plain);
    CHECK(plain->assist.isEmpty());
    const auto assist = parseHelperControlFrame(serializeReadyFrame({"complete", "hover"}));
    REQUIRE(assist);
    CHECK(assist->assist == QStringList{"complete", "hover"});
    CHECK_FALSE(parseHelperControlFrame(R"({"protocol":1,"op":"ready","assist":"x"})"));
    CHECK_FALSE(parseHelperControlFrame(R"({"protocol":1,"op":"ready","other":1})"));
}

TEST_CASE("a helper session lists the bindings it defined", "[repl][assist]") {
    const Helper helper = GENERATE_COPY(from_range(allHelpers()));
    INFO(helper.name.toStdString());
    auto session = sessionFor(helper);

    // Nothing before the first Run: no process, no query.
    CHECK_FALSE(session->canAssist(AssistKind::Complete));
    CHECK_FALSE(ask(*session, AssistKind::Complete, "(my", 3));
    CHECK_FALSE(session->isStarted());

    REQUIRE(run(*session, "(define my-radius 3) (define (my-area r) (* r r))").ok());
    CHECK(session->assistOps() == QStringList{"complete", "hover"});
    CHECK(session->generation() == 1);

    const auto reply = ask(*session, AssistKind::Complete, "(my-", 4);
    REQUIRE(reply);
    REQUIRE(reply->ok());
    CHECK(labelsOf(*reply) == QStringList{"my-area", "my-radius"});
    CHECK(detailOf(*reply, "my-area").startsWith("procedure"));
    CHECK(detailOf(*reply, "my-radius") == "variable");

    // The prefix is the part before the cursor; the built-ins are not the helper's business.
    CHECK(labelsOf(*ask(*session, AssistKind::Complete, "(my-r)", 5)) == QStringList{"my-radius"});
    CHECK(labelsOf(*ask(*session, AssistKind::Complete, "(car", 4)).isEmpty());
    CHECK(labelsOf(*ask(*session, AssistKind::Complete, "(zzz", 4)).isEmpty());

    // New bindings from a later run appear.
    REQUIRE(run(*session, "(define my-later 1)").ok());
    CHECK(labelsOf(*ask(*session, AssistKind::Complete, "(my-", 4))
          == QStringList{"my-area", "my-later", "my-radius"});

    // Hover on a defined name; nothing on a built-in or on blank space.
    const auto hover = ask(*session, AssistKind::Hover, "(my-area 2)", 3);
    REQUIRE(hover);
    CHECK(hover->wire.contents.toString().startsWith("my-area: defined in"));
    CHECK(hover->wire.contents.toString().contains("procedure"));
    CHECK(ask(*session, AssistKind::Hover, "(car x)", 2)->wire.contents.isUndefined());
    CHECK(ask(*session, AssistKind::Hover, "( )", 1)->wire.contents.isUndefined());
}

TEST_CASE("bindings made before an evaluation error stay listed", "[repl][assist]") {
    const Helper helper = GENERATE_COPY(from_range(allHelpers()));
    INFO(helper.name.toStdString());
    auto session = sessionFor(helper);
    const ReplReply failed = run(*session, "(define kept-one 1) (define kept-two 2) (car 5) (define lost 3)");
    REQUIRE_FALSE(failed.ok());
    CHECK(session->isStarted());
    CHECK(labelsOf(*ask(*session, AssistKind::Complete, "(", 1)).contains("kept-two"));
    CHECK(labelsOf(*ask(*session, AssistKind::Complete, "(kept", 5)) == QStringList{"kept-one", "kept-two"});
    CHECK(labelsOf(*ask(*session, AssistKind::Complete, "(lost", 5)).isEmpty());
}

TEST_CASE("listing bindings never calls user code", "[repl][assist]") {
    const Helper helper = GENERATE_COPY(from_range(allHelpers()));
    INFO(helper.name.toStdString());
    auto session = sessionFor(helper);
    // Each binding, if called, forced or printed, would set `touched`. `display` output would also
    // show in a later transcript.
    QString setup = R"((define touched #f)
             (define (touch!) (set! touched #t) 1)
             (define (side-effect) (touch!))
             (define thunk-list (list (lambda () (touch!))))
             (define named-value 7))";
    if (helper.name == "gambit") {
        // Gambit also has promises and parameters with converters, which run code when forced or
        // called; listing must treat them as plain values.
        setup += R"((define lazy-value (delay (touch!)))
             (define param (make-parameter 1 (lambda (v) (touch!) v))))";
    } else {
        setup += "(define lazy-value (lambda () (touch!)))";
    }
    setup += "(set! touched #f)";
    REQUIRE(run(*session, setup).ok());
    for (const char* source : {"(", "(side", "(lazy", "(named", "(thunk", "(touch"}) {
        const QString text = QString::fromLatin1(source);
        REQUIRE(ask(*session, AssistKind::Complete, text, text.size())->ok());
    }
    for (const char* name : {"side-effect", "lazy-value", "named-value", "thunk-list", "touch!"}) {
        const QString text = QString("(%1 )").arg(name);
        const auto hover = ask(*session, AssistKind::Hover, text, 2);
        REQUIRE(hover);
        CHECK(hover->wire.contents.toString().contains(name));
    }
    const ReplReply after = run(*session, "touched");
    REQUIRE(after.ok());
    CHECK(after.value.value_or("") == "#f");
    CHECK(after.output.isEmpty());
}

TEST_CASE("a busy session is not queried, and Run cancels a query in flight", "[repl][assist]") {
    const Helper helper = GENERATE_COPY(from_range(allHelpers()));
    INFO(helper.name.toStdString());
    auto session = sessionFor(helper);
    REQUIRE(run(*session, "(define busy-name 1)").ok());

    // While an evaluation runs: refused, so the caller serves cached and static results.
    std::optional<ReplReply> loop;
    session->evaluate("(let spin ((i 0)) (if (< i 300000) (spin (+ i 1)) i))", 20000,
                      [&](const ReplReply& r) { loop = r; });
    CHECK_FALSE(session->canAssist(AssistKind::Complete));
    CHECK_FALSE(session->assist(AssistKind::Complete, "(busy", 5, [](const ReplAssistReply&) {}));
    REQUIRE(waitUntil([&] { return loop.has_value(); }, 30000));

    // A query in flight completes with `cancelled` when a Run starts; the Run is unaffected and the
    // late reply is dropped quietly (the session is not broken by it).
    std::optional<ReplAssistReply> cancelled;
    REQUIRE(session->assist(AssistKind::Complete, "(busy", 5, [&](const ReplAssistReply& r) { cancelled = r; }));
    CHECK(session->hasAssistInFlight());
    const ReplReply value = run(*session, "(+ 40 2)");
    REQUIRE(value.ok());
    CHECK(value.value.value_or("") == "42");
    REQUIRE(cancelled);
    CHECK(cancelled->error->code == "cancelled");
    CHECK_FALSE(session->hasAssistInFlight());

    // Still healthy: another query answers normally.
    CHECK(labelsOf(*ask(*session, AssistKind::Complete, "(busy", 5)) == QStringList{"busy-name"});
}

TEST_CASE("a newer query replaces the one in flight", "[repl][assist]") {
    const Helper helper = GENERATE_COPY(from_range(allHelpers()));
    INFO(helper.name.toStdString());
    auto session = sessionFor(helper);
    REQUIRE(run(*session, "(define alpha 1) (define beta 2)").ok());
    std::optional<ReplAssistReply> first;
    std::optional<ReplAssistReply> second;
    REQUIRE(session->assist(AssistKind::Complete, "(al", 3, [&](const ReplAssistReply& r) { first = r; }));
    REQUIRE(session->assist(AssistKind::Complete, "(be", 3, [&](const ReplAssistReply& r) { second = r; }));
    REQUIRE(waitUntil([&] { return second.has_value(); }, 10000));
    REQUIRE(first);
    CHECK(first->error->code == "cancelled");
    CHECK(labelsOf(*second) == QStringList{"beta"});
}

TEST_CASE("stopping or restarting a session clears its live bindings", "[repl][assist]") {
    const Helper helper = GENERATE_COPY(from_range(allHelpers()));
    INFO(helper.name.toStdString());
    auto session = sessionFor(helper);
    REQUIRE(run(*session, "(define stale-name 1)").ok());
    REQUIRE(labelsOf(*ask(*session, AssistKind::Complete, "(stale", 6)) == QStringList{"stale-name"});

    // A query in flight is told when the session ends.
    std::optional<ReplAssistReply> inFlight;
    REQUIRE(session->assist(AssistKind::Complete, "(stale", 6, [&](const ReplAssistReply& r) { inFlight = r; }));
    session->stop();
    REQUIRE(inFlight);
    CHECK((inFlight->ok() || inFlight->error->code == "cancelled"));
    CHECK_FALSE(session->canAssist(AssistKind::Complete));
    CHECK(session->assistOps().isEmpty());
    CHECK_FALSE(session->assist(AssistKind::Complete, "(stale", 6, [](const ReplAssistReply&) {}));

    // The next Run starts a fresh helper: a new generation, without the old bindings.
    REQUIRE(run(*session, "(define fresh-name 2)").ok());
    CHECK(session->generation() == 2);
    CHECK(labelsOf(*ask(*session, AssistKind::Complete, "(", 1)).contains("fresh-name"));
    CHECK_FALSE(labelsOf(*ask(*session, AssistKind::Complete, "(", 1)).contains("stale-name"));
}

TEST_CASE("assist refuses bad cursors and oversized text without a session error", "[repl][assist]") {
    const Helper helper = GENERATE_COPY(from_range(allHelpers()));
    INFO(helper.name.toStdString());
    auto session = sessionFor(helper);
    REQUIRE(run(*session, "(define emoji-name 1)").ok());
    CHECK_FALSE(session->assist(AssistKind::Complete, "(a", 9, [](const ReplAssistReply&) {}));
    CHECK_FALSE(session->assist(AssistKind::Complete, "(a", -1, [](const ReplAssistReply&) {}));
    CHECK_FALSE(session->assist(AssistKind::Complete, QString(limits::kMaxReplSourceBytes + 1, 'a'), 1,
                                [](const ReplAssistReply&) {}));
    // A cursor inside a surrogate pair is the helper's to refuse; the session survives it.
    const QString emoji = QString("(emoji-") + QString::fromUtf8("\xF0\x9F\x98\x80");
    const auto bad = ask(*session, AssistKind::Complete, emoji, emoji.size() - 1);
    REQUIRE(bad);
    CHECK_FALSE(bad->ok());
    CHECK(session->isStarted());
    // Offsets are UTF-16 units: after the emoji is a valid cursor and the prefix excludes the emoji.
    const auto ok = ask(*session, AssistKind::Complete, QString("(emoji-name \"") + QString::fromUtf8("\xF0\x9F\x98\x80") + "\" (emoji-",
                        QString("(emoji-name \"").size() + 2 + 3 + 6);
    REQUIRE(ok);
    CHECK(labelsOf(*ok) == QStringList{"emoji-name"});
}
