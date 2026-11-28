// Completion and hover from an external adapter (docs/repl-provider-protocol.md, "Assist"):
// the provider codec, and the Python reference adapter through SchemeReplSession.
// Needs python3 on PATH; the adapter tests are skipped without it.

#include "extensions/ProviderProtocol.hpp"
#include "extensions/SchemeReplSession.hpp"
#include "fixtures.hpp"

#include "catch_qt.hpp"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonObject>
#include <QStandardPaths>

#include <catch2/catch_test_macros.hpp>

#include <optional>

using namespace zinc::extensions;
using namespace zinc::extensions::test;

namespace {

QString python() {
    return QStandardPaths::findExecutable(QStringLiteral("python3"));
}

#define REQUIRE_PYTHON() \
    do { if (python().isEmpty()) { SKIP("python3 is not on PATH"); } } while (false)

QString packageDir() {
    return fixturePath(QStringLiteral("packages/python-repl"));
}

AdapterLaunch referenceLaunch() {
    return AdapterLaunch{python(), {QStringLiteral("-u"), packageDir() + "/adapter.py"}, packageDir(),
                         QStringLiteral("python")};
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

ReplOutcome run(SchemeReplSession& session, const QString& code) {
    std::optional<ReplOutcome> outcome;
    session.evaluateDetailed(code, 10000, [&](const ReplOutcome& o) { outcome = o; });
    REQUIRE(waitUntil([&] { return outcome.has_value(); }, 30000));
    return *outcome;
}

std::optional<ReplAssistReply> ask(SchemeReplSession& session, AssistKind kind, const QString& code,
                                   int cursor) {
    std::optional<ReplAssistReply> reply;
    if (!session.assist(kind, code, cursor, [&](const ReplAssistReply& r) { reply = r; })) {
        return std::nullopt;
    }
    REQUIRE(waitUntil([&] { return reply.has_value(); }, 10000));
    return reply;
}

// The wire items after the app's own validation, as the controller would apply them.
QList<CompletionItem> itemsFor(const ReplAssistReply& reply, const QString& code, int cursor) {
    REQUIRE(reply.ok());
    const auto items = parseWireCompletions(reply.wire.items, code, cursor, TokenSyntax::Word);
    REQUIRE(items);
    return *items;
}

QStringList labels(const QList<CompletionItem>& items) {
    QStringList out;
    for (const auto& i : items) out << i.label;
    return out;
}

const QString kEmoji = QString::fromUtf8("\xF0\x9F\x98\x80");

}  // namespace

TEST_CASE("the provider assist frames round-trip and are strict", "[assist][provider-protocol]") {
    const ReplAssistRequest request{3, AssistKind::Complete, "pri", 3};
    const auto parsed = parseProviderAssist(serializeProviderAssist(request));
    REQUIRE(parsed.is_ok());
    CHECK(parsed.unwrap() == request);
    CHECK(parseProviderAssist(R"({"op":"hover","id":1,"code":"x","cursor":-1})").is_err());
    CHECK(parseProviderAssist(R"({"op":"eval","id":1,"code":"x","cursor":0})").is_err());

    ReplAssistReply reply;
    reply.kind = AssistKind::Complete;
    reply.wire.id = 3;
    reply.wire.items = QJsonArray{QJsonObject{{"label", "print"}}};
    CHECK(providerFrameOp(serializeProviderAssistReply(reply)) == "completions");
    const auto back = parseProviderAssistReply(serializeProviderAssistReply(reply));
    REQUIRE(back.is_ok());
    CHECK(back.unwrap().wire.items == reply.wire.items);

    ReplAssistReply hover;
    hover.kind = AssistKind::Hover;
    hover.wire.id = 4;
    hover.wire.contents = "doc";
    hover.wire.start = 0;
    hover.wire.end = 3;
    const auto hb = parseProviderAssistReply(serializeProviderAssistReply(hover));
    REQUIRE(hb.is_ok());
    CHECK(hb.unwrap().wire.contents == "doc");
    CHECK(hb.unwrap().wire.end == 3);

    CHECK(parseProviderAssistReply(R"({"op":"completions","id":1})").is_err());                  // no items
    CHECK(parseProviderAssistReply(R"({"op":"completions","id":1,"items":[],"x":1})").is_err());
    CHECK(parseProviderAssistReply(R"({"op":"hover","id":1,"items":[]})").is_err());
    CHECK(parseProviderAssistReply(R"({"op":"result","id":1})").is_err());
    CHECK(parseProviderAssistReply(R"({"op":"hover","id":1,"error":{"message":"no"}})").is_ok());
    CHECK(parseProviderAssistReply(R"({"op":"hover","id":1,"error":{"message":"no"},"contents":"x"})").is_err());
}

TEST_CASE("the python adapter completes names it defined, with UTF-16 offsets", "[external-repl][assist]") {
    REQUIRE_PYTHON();
    SchemeReplSession session;
    session.setAdapterLaunch(referenceLaunch());

    // Not before the adapter runs: no process starts for a query.
    CHECK_FALSE(ask(session, AssistKind::Complete, "pri", 3));
    CHECK_FALSE(session.isStarted());

    REQUIRE(run(session, "def greet_world(name):\n    \"\"\"Say hello.\"\"\"\n    return 'hi ' + name\n"
                         "counter_total = 3\nimport os\n").reply.ok());
    CHECK(session.assistOps() == QStringList{"complete", "hover"});

    const auto names = ask(session, AssistKind::Complete, "greet_w", 7);
    REQUIRE(names);
    const auto items = itemsFor(*names, "greet_w", 7);
    REQUIRE(labels(items) == QStringList{"greet_world"});
    CHECK(items[0].detail == "function");
    CHECK(items[0].replaceStart == 0);
    CHECK(items[0].replaceEnd == 7);

    // Keywords and builtins are the adapter's to offer.
    CHECK(labels(itemsFor(*ask(session, AssistKind::Complete, "pri", 3), "pri", 3)).contains("print"));
    CHECK(labels(itemsFor(*ask(session, AssistKind::Complete, "whi", 3), "whi", 3)) == QStringList{"while"});

    // Attributes of a module the cell imported, without evaluating anything.
    const auto attrs = itemsFor(*ask(session, AssistKind::Complete, "os.pat", 6), "os.pat", 6);
    CHECK(labels(attrs).contains("path"));
    CHECK(attrs[0].replaceStart == 3);
    CHECK(attrs[0].replaceEnd == 6);
    CHECK(itemsFor(*ask(session, AssistKind::Complete, "greet_world(1).x", 16), "greet_world(1).x", 16).isEmpty());

    // With an emoji before the identifier, offsets are UTF-16 units, not code points.
    const QString code = QString("s = '") + kEmoji + "'; counter_t";
    const auto at = ask(session, AssistKind::Complete, code, code.size());
    REQUIRE(at);
    const auto emoji = itemsFor(*at, code, code.size());
    REQUIRE(labels(emoji) == QStringList{"counter_total"});
    CHECK(emoji[0].replaceStart == code.size() - 9);
    CHECK(emoji[0].replaceEnd == code.size());
    // A cursor between the halves of the emoji is refused, not mangled.
    const auto split = ask(session, AssistKind::Complete, code, 6);
    REQUIRE(split);
    CHECK_FALSE(split->ok());
    CHECK(session.isStarted());
}

TEST_CASE("the python adapter hovers with a signature and the first doc line", "[external-repl][assist]") {
    REQUIRE_PYTHON();
    SchemeReplSession session;
    session.setAdapterLaunch(referenceLaunch());
    REQUIRE(run(session, "def greet_world(name, punct='!'):\n    \"\"\"Say hello.\\n\\nMore.\"\"\"\n    pass\n"
                         "counter_total = 3\n").reply.ok());

    const QString code = QString("x = '") + kEmoji + "' + greet_world('a') + counter_total";
    const int at = static_cast<int>(code.indexOf("greet_world")) + 3;
    const auto hover = ask(session, AssistKind::Hover, code, at);
    REQUIRE(hover);
    REQUIRE(hover->ok());
    const auto info = parseWireHover(hover->wire.contents, hover->wire.start, hover->wire.end, code, at,
                                     TokenSyntax::Word);
    REQUIRE(info);
    CHECK(info->contents == "greet_world(name, punct='!')\nSay hello.");
    CHECK(code.mid(info->rangeStart, info->rangeEnd - info->rangeStart) == "greet_world");

    // A plain variable shows its type, never its repr.
    const int v = static_cast<int>(code.indexOf("counter_total"));
    const auto var = ask(session, AssistKind::Hover, code, v);
    const auto varInfo = parseWireHover(var->wire.contents, var->wire.start, var->wire.end, code, v,
                                        TokenSyntax::Word);
    REQUIRE(varInfo);
    CHECK(varInfo->contents == "counter_total: int");

    // Nothing for an unknown name or a number.
    CHECK(ask(session, AssistKind::Hover, "unknown_name + 1", 3)->wire.contents.isUndefined());
    CHECK(ask(session, AssistKind::Hover, "x = 42", 5)->wire.contents.isUndefined());
}

TEST_CASE("python assist never runs the user's code", "[external-repl][assist]") {
    REQUIRE_PYTHON();
    SchemeReplSession session;
    session.setAdapterLaunch(referenceLaunch());
    REQUIRE(run(session,
                "touched = []\n"
                "class Trap:\n"
                "    @property\n"
                "    def boom(self):\n"
                "        touched.append('property'); return 1\n"
                "    def __getattr__(self, name):\n"
                "        touched.append('getattr'); return 1\n"
                "    def __dir__(self):\n"
                "        touched.append('dir'); return ['boom']\n"
                "    def __repr__(self):\n"
                "        touched.append('repr'); return 'T'\n"
                "trap = Trap()\n"
                "def f():\n"
                "    touched.append('f'); return 1\n").reply.ok());
    for (const char* code : {"trap.bo", "trap.", "f().x", "trap", "tra"}) {
        const QString text = QString::fromLatin1(code);
        ask(session, AssistKind::Complete, text, text.size());
        ask(session, AssistKind::Hover, text, std::min<int>(2, text.size()));
    }
    const auto after = run(session, "touched");
    REQUIRE(after.reply.ok());
    CHECK(after.reply.value.value_or("") == "[]");
}

TEST_CASE("an adapter that answers assist badly keeps its session", "[external-repl][assist]") {
    REQUIRE_PYTHON();
    SchemeReplSession session;
    session.setAdapterLaunch(referenceLaunch());
    REQUIRE(run(session, "value_one = 1").reply.ok());
    // A late reply after Run: the query is cancelled and its reply swallowed.
    std::optional<ReplAssistReply> cancelled;
    REQUIRE(session.assist(AssistKind::Complete, "value", 5, [&](const ReplAssistReply& r) { cancelled = r; }));
    const auto outcome = run(session, "value_one + 1");
    CHECK(outcome.reply.value.value_or("") == "2");
    REQUIRE(cancelled);
    CHECK(cancelled->error->code == "cancelled");
    CHECK(session.isStarted());
    CHECK(labels(itemsFor(*ask(session, AssistKind::Complete, "value", 5), "value", 5)) == QStringList{"value_one"});
}
