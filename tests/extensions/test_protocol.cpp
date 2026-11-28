#include "extensions/ExtensionProtocol.hpp"
#include "fixtures.hpp"

#include <QJsonDocument>

#include <catch2/catch_test_macros.hpp>

using namespace zinc::extensions;
using namespace zinc::extensions::test;

namespace {

QByteArray json(const QJsonObject& object) {
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

QByteArray okResponse(const QJsonObject& result) {
    return json({{"protocol", 1}, {"ok", true}, {"result", result}});
}

const QStringList kReadWrite{kCapSelectionRead, kCapSelectionReplace};

}  // namespace

TEST_CASE("frames round-trip and report incomplete input", "[extensions][protocol]") {
    const QByteArray payload = "{\"a\":1}";
    const QByteArray frame = encodeFrame(payload);
    REQUIRE(frame.size() == payload.size() + 4);

    const FrameRead read = decodeFrame(frame + "trailing", 1024);
    REQUIRE(read.status == FrameStatus::Complete);
    REQUIRE(read.payload == payload);
    REQUIRE(read.consumed == frame.size());

    REQUIRE(decodeFrame(frame.left(3), 1024).status == FrameStatus::Incomplete);
    REQUIRE(decodeFrame(frame.left(frame.size() - 1), 1024).status == FrameStatus::Incomplete);
    REQUIRE(decodeFrame(encodeFrame(QByteArray()), 1024).status == FrameStatus::Complete);
}

TEST_CASE("frames over the limit are rejected from the header alone", "[extensions][protocol]") {
    const QByteArray frame = encodeFrame(QByteArray(100, 'x'));
    REQUIRE(decodeFrame(frame.left(4), 99).status == FrameStatus::TooLarge);
    REQUIRE(decodeFrame(frame, 100).status == FrameStatus::Complete);
}

TEST_CASE("command input carries only declared data", "[extensions][protocol]") {
    REQUIRE(buildCommandInput("sort", kReadWrite, "pear\napple")
            == readFixtureObject("protocol/sort-input.json"));
    const QJsonObject noRead = buildCommandInput("x", {kCapSelectionReplace}, "secret");
    REQUIRE_FALSE(noRead.contains("selection"));
    REQUIRE(noRead.value("command").toString() == "x");
}

TEST_CASE("requests round-trip through the wire format", "[extensions][protocol]") {
    RunRequest request = sourceRequest("(define-command \"a\" (lambda () (message \"é\")))", "a",
                                       {kCapSelectionRead}, QStringLiteral("naïve\r\n😀"));
    request.timeoutMs = 1234;
    const auto parsed = parseRequest(serializeRequest(request));
    REQUIRE(parsed.is_ok());
    REQUIRE(parsed.unwrap() == request);
}

TEST_CASE("malformed requests are refused", "[extensions][protocol]") {
    const RunRequest base = sourceRequest("", "a", {});
    const auto withField = [&](const QString& key, const QJsonValue& value) {
        QJsonObject object = requestToJson(base);
        object.insert(key, value);
        return json(object);
    };
    REQUIRE(parseRequest("[]").is_err());
    REQUIRE(parseRequest("not json").is_err());
    REQUIRE(parseRequest(withField("protocol", 2)).unwrap_err().code == codes::kBadRequest);
    REQUIRE(parseRequest(withField("apiVersion", 2)).unwrap_err().code == codes::kUnsupportedApi);
    REQUIRE(parseRequest(withField("type", "eval")).is_err());
    REQUIRE(parseRequest(withField("capabilities", "selection.read")).is_err());
    REQUIRE(parseRequest(withField("source", QString(limits::kMaxSourceBytes + 1, 'a'))).is_err());
    REQUIRE(parseRequest(withField("timeoutMs", 10'000'000)).unwrap().timeoutMs
            == limits::kMaxTimeoutMs);
}

TEST_CASE("valid responses yield exactly one result", "[extensions][protocol]") {
    const RunOutcome sort = parseResponse(okResponse(readFixtureObject("protocol/sort-result.json")),
                                          kReadWrite);
    REQUIRE(sort.ok());
    REQUIRE(sort.result == CommandResult{ResultKind::ReplaceSelection, "apple\npear"});

    const RunOutcome count = parseResponse(
        okResponse(readFixtureObject("protocol/count-result.json")), {kCapSelectionRead});
    REQUIRE(count.ok());
    REQUIRE(count.result == CommandResult{ResultKind::Message, "2 words"});

    const RunOutcome logged = parseResponse(
        json({{"protocol", 1}, {"ok", true}, {"log", "hi"},
              {"result", QJsonObject{{"kind", "message"}, {"text", ""}}}}),
        {});
    REQUIRE(logged.ok());
    REQUIRE(logged.log == "hi");
}

TEST_CASE("malformed, extra or oversized results have no effect", "[extensions][protocol]") {
    const auto rejected = [](const QByteArray& response, const QString& code) {
        const RunOutcome outcome = parseResponse(response, kReadWrite);
        CHECK_FALSE(outcome.ok());
        CHECK_FALSE(outcome.result.has_value());
        REQUIRE(outcome.error.has_value());
        CHECK(outcome.error->code == code);
    };
    const QJsonObject message{{"kind", "message"}, {"text", "x"}};

    rejected("garbage", codes::kMalformedResult);
    rejected(json({{"protocol", 1}, {"ok", true}}), codes::kMalformedResult);
    rejected(json({{"protocol", 2}, {"ok", true}, {"result", message}}), codes::kProtocolError);
    rejected(json({{"protocol", 1}, {"ok", true}, {"result", message}, {"extra", 1}}),
             codes::kMalformedResult);
    rejected(okResponse({{"kind", "message"}, {"text", "x"}, {"html", "<b>"}}),
             codes::kMalformedResult);
    rejected(okResponse({{"kind", "runScript"}, {"text", "x"}}), codes::kMalformedResult);
    rejected(okResponse({{"kind", "message"}, {"text", 3}}), codes::kMalformedResult);
    rejected(okResponse({{"kind", "message"}, {"text", QString(limits::kMaxMessageBytes + 1, 'a')}}),
             codes::kMalformedResult);
    // Byte limits count UTF-8: 2 bytes per "é".
    rejected(okResponse({{"kind", "message"},
                         {"text", QString(limits::kMaxMessageBytes / 2 + 1, QChar(0xE9))}}),
             codes::kMalformedResult);
    rejected(okResponse({{"kind", "replaceSelection"},
                         {"text", QString(limits::kMaxResultTextBytes + 1, 'a')}}),
             codes::kMalformedResult);
    rejected(json({{"protocol", 1}, {"ok", true}, {"result", message},
                   {"error", QJsonObject{{"code", "x"}, {"message", "y"}}}}),
             codes::kMalformedResult);
    rejected(json({{"protocol", 1}, {"ok", true}, {"result", message},
                   {"log", QString(limits::kMaxLogBytes + 1, 'l')}}),
             codes::kMalformedResult);
}

TEST_CASE("results need their capability granted", "[extensions][protocol]") {
    const QByteArray replace = okResponse({{"kind", "replaceSelection"}, {"text", "x"}});
    const RunOutcome denied = parseResponse(replace, {kCapSelectionRead});
    REQUIRE_FALSE(denied.ok());
    REQUIRE(denied.error->code == codes::kUnauthorizedResult);
    REQUIRE(parseResponse(replace, {kCapSelectionReplace}).ok());
}

TEST_CASE("error responses keep their code and location", "[extensions][protocol]") {
    const RunOutcome outcome = parseResponse(
        json({{"protocol", 1}, {"ok", false},
              {"error", QJsonObject{{"code", "syntax-error"}, {"message", "unbalanced"},
                                    {"file", "main.scm"}, {"line", 3}}}}),
        {});
    REQUIRE_FALSE(outcome.ok());
    REQUIRE(*outcome.error == ExtensionError{"syntax-error", "unbalanced", "main.scm", 3});

    const auto malformedError = [](const QJsonObject& error) {
        return parseResponse(json({{"protocol", 1}, {"ok", false}, {"error", error}}), {})
                   .error->code
               == codes::kMalformedResult;
    };
    CHECK(malformedError({{"code", "Bad Code"}, {"message", "m"}}));
    CHECK(malformedError({{"code", "x"}}));
    CHECK(malformedError({{"code", "x"}, {"message", "m"}, {"line", -1}}));
    CHECK(malformedError({{"code", "x"}, {"message", "m"}, {"line", 1.5}}));
    CHECK(malformedError({{"code", "x"}, {"message", "m"}, {"stack", "..."}}));
}

TEST_CASE("control frames round-trip and nothing else parses as one", "[extensions][protocol][control]") {
    const auto ready = parseHelperControlFrame(serializeReadyFrame());
    REQUIRE(ready.has_value());
    CHECK(ready->kind == HelperControlKind::Ready);
    CHECK(serializeReadyFrame() == QByteArray(R"({"op":"ready","protocol":1})"));

    for (const bool ok : {true, false}) {
        const auto done = parseHelperControlFrame(serializeInitDoneFrame(ok));
        REQUIRE(done.has_value());
        CHECK(done->kind == HelperControlKind::InitDone);
        CHECK(done->ok == ok);
    }

    CHECK_FALSE(parseHelperControlFrame(okResponse({{"kind", "message"}, {"text", "x"}})));
    CHECK_FALSE(parseHelperControlFrame("not json"));
    CHECK_FALSE(parseHelperControlFrame(json({{"protocol", 2}, {"op", "ready"}})));
    CHECK_FALSE(parseHelperControlFrame(json({{"protocol", 1}, {"op", "ready"}, {"x", 1}})));
    CHECK_FALSE(parseHelperControlFrame(json({{"protocol", 1}, {"op", "initDone"}})));
    CHECK_FALSE(parseHelperControlFrame(json({{"protocol", 1}, {"op", "initDone"}, {"ok", "yes"}})));
    CHECK_FALSE(parseHelperControlFrame(json({{"protocol", 1}, {"op", "other"}})));
}

TEST_CASE("an init path round-trips only when set", "[extensions][protocol][control]") {
    RunRequest request = sourceRequest("(define x 1)", "c", {});
    CHECK_FALSE(requestToJson(request).contains("init"));
    REQUIRE(parseRequest(serializeRequest(request)).unwrap().initPath.isEmpty());

    request.initPath = QStringLiteral("/home/u/.config/Zinc/init.scm");
    const QJsonObject object = requestToJson(request);
    CHECK(object.value("init").toObject().value("path").toString() == request.initPath);
    const auto parsed = parseRequest(serializeRequest(request));
    REQUIRE(parsed.is_ok());
    CHECK(parsed.unwrap() == request);

    QJsonObject bad = object;
    bad.insert("init", QJsonObject{});
    CHECK(parseRequest(json(bad)).is_err());
    bad.insert("init", QJsonObject{{"path", 5}});
    CHECK(parseRequest(json(bad)).is_err());
    bad.insert("init", "x");
    CHECK(parseRequest(json(bad)).is_err());
}
