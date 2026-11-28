// Editor-facing assist types (plan/language-providers.md, milestone 4): offsets, ranges,
// tickets, wire items and merging. Pure; no process.

#include "extensions/EditorAssist.hpp"

#include <QJsonArray>
#include <QJsonObject>

#include <catch2/catch_test_macros.hpp>

using namespace zinc::extensions;

namespace {

const QString kEmoji = QString::fromUtf8("\xF0\x9F\x98\x80");  // U+1F600: two UTF-16 units

CompletionItem item(const QString& label, int start, int end, const QString& insert = {}) {
    CompletionItem i;
    i.label = label;
    i.insertText = insert.isEmpty() ? label : insert;
    i.replaceStart = start;
    i.replaceEnd = end;
    return i;
}

}  // namespace

TEST_CASE("offsets never split a surrogate pair", "[assist]") {
    const QString text = QStringLiteral("a") + kEmoji + QStringLiteral("b");  // 4 units
    REQUIRE(text.size() == 4);
    CHECK(isValidOffset(text, 0));
    CHECK(isValidOffset(text, 1));
    CHECK_FALSE(isValidOffset(text, 2));  // between the halves
    CHECK(isValidOffset(text, 3));
    CHECK(isValidOffset(text, 4));
    CHECK_FALSE(isValidOffset(text, -1));
    CHECK_FALSE(isValidOffset(text, 5));
}

TEST_CASE("identifierAt finds the Scheme symbol around an offset", "[assist]") {
    const QString text = QStringLiteral("(string->list x)");
    const TokenRange r = identifierAt(text, 5, TokenSyntax::Scheme);
    CHECK(text.mid(r.start, r.end - r.start) == "string->list");
    // At its end and its start the symbol still touches the offset.
    CHECK(identifierAt(text, 13, TokenSyntax::Scheme) == r);
    CHECK(identifierAt(text, 1, TokenSyntax::Scheme) == r);
    // Between two delimiters: empty at the offset.
    CHECK(identifierAt(QStringLiteral("()"), 1, TokenSyntax::Scheme) == TokenRange{1, 1});
    CHECK(identifierAt(QStringLiteral("(set-car! p 1)"), 8, TokenSyntax::Scheme).end == 9);
    // Quote, quasiquote and strings delimit.
    const QString quoted = QStringLiteral("'foo `bar \"baz\"");
    CHECK(quoted.mid(identifierAt(quoted, 3, TokenSyntax::Scheme).start, 3) == "foo");
}

TEST_CASE("identifierAt treats emoji as one code point and clamps", "[assist]") {
    // A Scheme symbol may contain an emoji; Word syntax stops at it.
    const QString text = QStringLiteral("(f") + kEmoji + QStringLiteral("x y)");
    const TokenRange scheme = identifierAt(text, 2, TokenSyntax::Scheme);
    CHECK(scheme.start == 1);
    CHECK(scheme.end == 5);  // f, emoji (2 units), x
    const TokenRange word = identifierAt(text, 2, TokenSyntax::Word);
    CHECK(word == TokenRange{1, 2});
    // An offset inside the pair snaps back before it; out-of-range offsets clamp.
    CHECK(isValidOffset(text, identifierAt(text, 3, TokenSyntax::Scheme).start));
    CHECK(identifierAt(text, 999, TokenSyntax::Scheme).end == text.size());
    CHECK(identifierAt(text, -5, TokenSyntax::Scheme).start == 0);
    CHECK(identifierAt(QString(), 0, TokenSyntax::Word) == TokenRange{0, 0});
}

TEST_CASE("completion ranges are validated", "[assist]") {
    const QString text = QStringLiteral("(str");
    CHECK(validateCompletion(item("string", 1, 4), text, 4));
    CHECK(validateCompletion(item("string", 1, 4), text, 2));       // caret inside the token
    CHECK_FALSE(validateCompletion(item("string", 1, 4), text, 0));  // caret before start
    CHECK_FALSE(validateCompletion(item("string", 2, 4), text, 1));
    CHECK_FALSE(validateCompletion(item("string", 1, 3), text, 4));  // end before caret
    CHECK_FALSE(validateCompletion(item("string", 1, 5), text, 4));  // past the text
    CHECK_FALSE(validateCompletion(item("string", -1, 4), text, 4));
    CHECK_FALSE(validateCompletion(item("", 1, 4), text, 4));
    CHECK_FALSE(validateCompletion(item("a\nb", 1, 4), text, 4));
    CompletionItem noInsert = item("x", 1, 4);
    noInsert.insertText.clear();
    CHECK_FALSE(validateCompletion(noInsert, text, 4));
}

TEST_CASE("completion ranges do not split emoji", "[assist]") {
    const QString text = QStringLiteral("x") + kEmoji + QStringLiteral("y");  // 4 units
    CHECK(validateCompletion(item("xy", 0, 4), text, 4));
    CHECK_FALSE(validateCompletion(item("xy", 0, 2), text, 1));  // end inside the pair
    CHECK_FALSE(validateCompletion(item("xy", 2, 4), text, 4));  // start inside the pair
    CHECK_FALSE(validateCompletion(item("xy", 0, 4), text, 2));  // caret inside the pair
    CHECK(validateCompletion(item("xy", 0, 4), text, 3));
}

TEST_CASE("completion fields are bounded on character boundaries", "[assist]") {
    CompletionItem big = item("f", 0, 0);
    big.detail = QString(limits::kMaxAssistDetailChars - 1, 'd') + kEmoji;  // the pair straddles the cap
    big.documentation = QString(limits::kMaxAssistDocChars + 50, 'x');
    const auto ok = validateCompletion(big, QString(), 0);
    REQUIRE(ok);
    CHECK(ok->detail.size() == limits::kMaxAssistDetailChars - 1);
    CHECK(ok->documentation.size() == limits::kMaxAssistDocChars);
    CHECK_FALSE(validateCompletion(item(QString(limits::kMaxAssistLabelChars + 1, 'a'), 0, 0), QString(), 0));
    CHECK_FALSE(validateCompletion(
        item("a", 0, 0, QString(limits::kMaxAssistInsertChars + 1, 'a')), QString(), 0));
}

TEST_CASE("validatedCompletions drops invalid and duplicate items and caps the count", "[assist]") {
    QList<CompletionItem> in{item("a", 0, 0), item("a", 0, 0), item("b", 5, 5), item("c", 0, 0)};
    const auto out = validatedCompletions(in, QString(), 0);
    REQUIRE(out.size() == 2);
    CHECK(out[0].label == "a");
    CHECK(out[1].label == "c");

    QList<CompletionItem> many;
    for (int i = 0; i < limits::kMaxCompletionItems + 40; ++i) {
        many.append(item(QStringLiteral("n%1").arg(i), 0, 0));
    }
    CHECK(validatedCompletions(many, QString(), 0).size() == limits::kMaxCompletionItems);
}

TEST_CASE("hover ranges are validated", "[assist]") {
    const QString text = QStringLiteral("(car x)");
    CHECK(validateHover({"doc", 1, 4}, text, 2));
    CHECK(validateHover({"doc", 1, 4}, text, 4));   // the end touches
    CHECK_FALSE(validateHover({"doc", 1, 4}, text, 5));
    CHECK_FALSE(validateHover({"doc", 1, 1}, text, 1));  // empty range
    CHECK_FALSE(validateHover({"doc", 4, 1}, text, 2));
    CHECK_FALSE(validateHover({"doc", 1, 99}, text, 2));
    CHECK_FALSE(validateHover({"", 1, 4}, text, 2));
    const QString e = QStringLiteral("a") + kEmoji;
    CHECK_FALSE(validateHover({"doc", 0, 2}, e, 1));  // splits the pair
    CHECK(validateHover({"doc", 1, 3}, e, 1));
    const auto cut = validateHover({QString(limits::kMaxAssistDocChars + 9, 'x'), 1, 4}, text, 2);
    REQUIRE(cut);
    CHECK(cut->contents.size() == limits::kMaxAssistDocChars);
}

TEST_CASE("wire completions default their range and reject bad shapes", "[assist]") {
    const QString text = QStringLiteral("(str x)");
    const QJsonArray ok{QJsonObject{{"label", "string-append"}, {"detail", "(string-append s ...)"}},
                        QJsonObject{{"label", "string?"}, {"insertText", "string?"}, {"start", 1}, {"end", 4}},
                        QJsonObject{{"label", "bad"}, {"start", 5}, {"end", 6}}};  // caret outside: dropped
    const auto parsed = parseWireCompletions(ok, text, 3, TokenSyntax::Scheme);
    REQUIRE(parsed);
    REQUIRE(parsed->size() == 2);
    CHECK((*parsed)[0].replaceStart == 1);
    CHECK((*parsed)[0].replaceEnd == 4);
    CHECK((*parsed)[0].insertText == "string-append");
    CHECK((*parsed)[0].detail == "(string-append s ...)");

    CHECK_FALSE(parseWireCompletions(QJsonValue(), text, 3, TokenSyntax::Scheme));
    CHECK_FALSE(parseWireCompletions(QJsonArray{1}, text, 3, TokenSyntax::Scheme));
    CHECK_FALSE(parseWireCompletions(QJsonArray{QJsonObject{{"label", 5}}}, text, 3, TokenSyntax::Scheme));
    CHECK_FALSE(parseWireCompletions(QJsonArray{QJsonObject{{"label", "a"}, {"extra", 1}}}, text, 3,
                                     TokenSyntax::Scheme));
    CHECK_FALSE(parseWireCompletions(QJsonArray{QJsonObject{{"label", "a"}, {"start", "x"}}}, text, 3,
                                     TokenSyntax::Scheme));
    CHECK_FALSE(parseWireCompletions(QJsonArray{QJsonObject{{"label", "a"}, {"start", -1}}}, text, 3,
                                     TokenSyntax::Scheme));
    CHECK_FALSE(parseWireCompletions(QJsonArray{QJsonObject{{"label", "a"}, {"start", 1.5}}}, text, 3,
                                     TokenSyntax::Scheme));
}

TEST_CASE("wire completions use UTF-16 offsets with emoji", "[assist]") {
    // "(" emoji "x" -> the symbol after the paren is 3 units long.
    const QString text = QStringLiteral("(") + kEmoji + QStringLiteral("x");
    const auto parsed = parseWireCompletions(QJsonArray{QJsonObject{{"label", kEmoji + "xy"}}}, text,
                                             text.size(), TokenSyntax::Scheme);
    REQUIRE(parsed);
    REQUIRE(parsed->size() == 1);
    CHECK((*parsed)[0].replaceStart == 1);
    CHECK((*parsed)[0].replaceEnd == 4);
    // An adapter that counted code points (start 1, end 3) names a pair split: dropped.
    const auto split = parseWireCompletions(
        QJsonArray{QJsonObject{{"label", "a"}, {"start", 1}, {"end", 2}}}, text, 2, TokenSyntax::Scheme);
    REQUIRE(split);
    CHECK(split->isEmpty());
}

TEST_CASE("completions round-trip through JSON", "[assist]") {
    const QString text = QStringLiteral("(ca");
    CompletionItem i = item("car", 1, 3);
    i.detail = "(car pair)";
    i.documentation = "first element";
    const auto back = parseWireCompletions(completionsToJson({i}), text, 3, TokenSyntax::Scheme);
    REQUIRE(back);
    REQUIRE(back->size() == 1);
    CHECK((*back)[0] == i);
}

TEST_CASE("wire hover defaults its range to the identifier", "[assist]") {
    const QString text = QStringLiteral("(car x)");
    const auto h = parseWireHover("doc", QJsonValue(QJsonValue::Undefined), QJsonValue(QJsonValue::Undefined),
                                  text, 2, TokenSyntax::Scheme);
    REQUIRE(h);
    CHECK(h->rangeStart == 1);
    CHECK(h->rangeEnd == 4);
    CHECK_FALSE(parseWireHover(5, QJsonValue(QJsonValue::Undefined), QJsonValue(QJsonValue::Undefined),
                               text, 2, TokenSyntax::Scheme));
    CHECK_FALSE(parseWireHover("doc", 9, 12, text, 2, TokenSyntax::Scheme));
    // Nothing under the pointer: no identifier, so an empty default range is rejected.
    CHECK_FALSE(parseWireHover("doc", QJsonValue(QJsonValue::Undefined), QJsonValue(QJsonValue::Undefined),
                               QStringLiteral("()"), 1, TokenSyntax::Scheme));
}

TEST_CASE("a ticket matches only the state it was made for", "[assist]") {
    AssistTicket t;
    t.id = 1;
    t.ownerKey = "tab|page";
    t.blockId = "b1";
    t.documentRevision = 7;
    t.cursor = 4;
    t.sessionGeneration = 2;
    CHECK(ticketMatches(t, t));

    AssistTicket now = t;
    now.id = 99;  // the query's own ID is not part of the state
    CHECK(ticketMatches(t, now));
    now = t; now.ownerKey = "tab|other";   CHECK_FALSE(ticketMatches(t, now));
    now = t; now.blockId = "b2";           CHECK_FALSE(ticketMatches(t, now));
    now = t; now.documentRevision = 8;     CHECK_FALSE(ticketMatches(t, now));
    now = t; now.cursor = 5;               CHECK_FALSE(ticketMatches(t, now));
    now = t; now.sessionGeneration = 3;    CHECK_FALSE(ticketMatches(t, now));

    // A hover ignores the caret.
    t.kind = AssistKind::Hover;
    now = t;
    now.cursor = 40;
    CHECK(ticketMatches(t, now));
}

TEST_CASE("merging keeps the highest priority per label and orders live first", "[assist]") {
    CompletionItem staticCar = item("car", 0, 0);
    staticCar.detail = "(car pair)";
    staticCar.documentation = "first element";
    CompletionItem liveCar = item("car", 0, 0);
    liveCar.detail = "variable";
    CompletionItem liveZed = item("zed", 0, 0);
    CompletionItem staticAbs = item("abs", 0, 0);
    CompletionItem service = item("car", 0, 0);
    service.documentation = "from the service";

    AssistResult stat{"static", kAssistPriorityStatic, {staticAbs, staticCar}, std::nullopt, true};
    AssistResult live{"live", kAssistPriorityLive, {liveZed, liveCar}, std::nullopt, true};
    AssistResult svc{"service", kAssistPriorityService, {service}, std::nullopt, true};

    const auto merged = mergeCompletions({stat, svc, live});
    REQUIRE(merged.size() == 3);
    CHECK(merged[0].label == "car");   // live priority, then label order within a priority
    CHECK(merged[1].label == "zed");
    CHECK(merged[2].label == "abs");
    CHECK(merged[0].detail == "variable");                 // the live item wins
    CHECK(merged[0].documentation == "from the service");  // missing fields come from the next one
    // Order of the inputs does not matter.
    CHECK(mergeCompletions({live, svc, stat}) == merged);
}

TEST_CASE("merging caps the list and picks the best hover", "[assist]") {
    QList<CompletionItem> many;
    for (int i = 0; i < limits::kMaxCompletionItems + 20; ++i) {
        many.append(item(QStringLiteral("n%1").arg(i, 4, 10, QLatin1Char('0')), 0, 0));
    }
    CHECK(mergeCompletions({AssistResult{"s", 1, many, std::nullopt, true}}).size()
          == limits::kMaxCompletionItems);

    AssistResult low{"static", kAssistPriorityStatic, {}, HoverInfo{"static doc", 0, 3}, true};
    AssistResult high{"live", kAssistPriorityLive, {}, HoverInfo{"live doc", 0, 3}, true};
    AssistResult none{"service", kAssistPriorityService, {}, std::nullopt, true};
    CHECK(pickHover({low, none, high})->contents == "live doc");
    CHECK(pickHover({low, none})->contents == "static doc");
    CHECK_FALSE(pickHover({none}));
}
