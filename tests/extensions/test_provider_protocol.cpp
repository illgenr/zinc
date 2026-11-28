// Provider protocol v1 codec (docs/repl-provider-protocol.md): pure, no process.

#include "extensions/ProviderProtocol.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <catch2/catch_test_macros.hpp>

using namespace zinc::extensions;

namespace {

QByteArray json(const QJsonObject& o) {
    return QJsonDocument(o).toJson(QJsonDocument::Compact);
}

QJsonObject helloObject() {
    return QJsonObject{{"op", "hello"}, {"protocol", 1}, {"provider", "python"},
                       {"operations", QJsonArray{"eval"}}};
}

QJsonObject resultObject() {
    return QJsonObject{{"op", "result"}, {"id", 7}, {"output", "hi\n"}};
}

}  // namespace

TEST_CASE("a hello round-trips and is validated", "[provider-protocol]") {
    ProviderHello hello;
    hello.provider = "python";
    hello.operations = {"eval", "complete"};
    hello.maxCodeBytes = 4096;
    hello.adapter = "zinc-python 0.1";
    const auto parsed = parseProviderHello(serializeProviderHello(hello), "python");
    REQUIRE(parsed.is_ok());
    CHECK(parsed.unwrap() == hello);
    // Unknown operations are tolerated (later milestones add some); "eval" is required.
    CHECK(parseProviderHello(json(helloObject()), "python").is_ok());
    QJsonObject noEval = helloObject();
    noEval["operations"] = QJsonArray{"complete"};
    CHECK(parseProviderHello(json(noEval), "python").unwrap_err().code == codes::kProtocolError);
}

TEST_CASE("a hello of another protocol major is a clear, distinct error", "[provider-protocol]") {
    QJsonObject v2 = helloObject();
    v2["protocol"] = 2;
    const auto parsed = parseProviderHello(json(v2), "python");
    REQUIRE(parsed.is_err());
    CHECK(parsed.unwrap_err().code == codes::kUnsupportedProtocol);
    CHECK(parsed.unwrap_err().message.contains("protocol 2"));
    CHECK(parsed.unwrap_err().message.contains("supports 1"));
}

TEST_CASE("malformed hellos are protocol errors", "[provider-protocol]") {
    const auto code = [](const QByteArray& frame) {
        const auto r = parseProviderHello(frame, "python");
        return r.is_err() ? r.unwrap_err().code : QString();
    };
    CHECK(code("not json") == codes::kProtocolError);
    CHECK(code("[]") == codes::kProtocolError);
    CHECK(code(json(resultObject())) == codes::kProtocolError);  // first frame must be a hello
    for (const char* missing : {"protocol", "provider", "operations"}) {
        QJsonObject o = helloObject();
        o.remove(missing);
        CAPTURE(missing);
        CHECK(code(json(o)) == codes::kProtocolError);
    }
    QJsonObject extra = helloObject();
    extra["surprise"] = 1;
    CHECK(code(json(extra)) == codes::kProtocolError);
    QJsonObject wrongProvider = helloObject();
    wrongProvider["provider"] = "ruby";
    CHECK(code(json(wrongProvider)) == codes::kProtocolError);
    QJsonObject badLimits = helloObject();
    badLimits["limits"] = QJsonObject{{"maxCodeBytes", 0}};
    CHECK(code(json(badLimits)) == codes::kProtocolError);
    badLimits["limits"] = QJsonObject{{"other", 1}};
    CHECK(code(json(badLimits)) == codes::kProtocolError);
    QJsonObject stringProtocol = helloObject();
    stringProtocol["protocol"] = "1";
    CHECK(code(json(stringProtocol)) == codes::kProtocolError);
}

TEST_CASE("eval requests round-trip", "[provider-protocol]") {
    const ProviderEval request{42, "x = 'λ 😀'\nx"};
    const auto parsed = parseProviderEval(serializeProviderEval(request));
    REQUIRE(parsed.is_ok());
    CHECK(parsed.unwrap() == request);
    CHECK(parseProviderEval(R"({"op":"eval","id":1})").is_err());
    CHECK(parseProviderEval(R"({"op":"eval","id":-1,"code":""})").is_err());
    CHECK(parseProviderEval(R"({"op":"eval","id":1,"code":"","x":1})").is_err());
}

TEST_CASE("results carry output, value or error", "[provider-protocol]") {
    ReplReply ok;
    ok.id = 7;
    ok.output = "hi\n";
    ok.value = "42";
    const auto parsed = parseProviderResult(serializeProviderResult(ok));
    REQUIRE(parsed.is_ok());
    CHECK(parsed.unwrap() == ok);

    ReplReply failed;
    failed.id = 8;
    failed.output = "partial";
    failed.error = ExtensionError{codes::kEvalError, "NameError: x", {}, 3};
    const auto parsedFail = parseProviderResult(serializeProviderResult(failed));
    REQUIRE(parsedFail.is_ok());
    CHECK(parsedFail.unwrap() == failed);
    CHECK(parsedFail.unwrap().error->line == 3);

    // output is optional
    const auto bare = parseProviderResult(R"({"op":"result","id":1})");
    REQUIRE(bare.is_ok());
    CHECK(bare.unwrap().output.isEmpty());
    CHECK_FALSE(bare.unwrap().value.has_value());
}

TEST_CASE("oversized output and value are truncated and flagged", "[provider-protocol]") {
    QJsonObject big = resultObject();
    big["output"] = QString(limits::kMaxProviderOutputBytes + 100, 'x');
    big["value"] = QString(limits::kMaxProviderValueBytes + 100, 'y');
    const auto parsed = parseProviderResult(json(big));
    REQUIRE(parsed.is_ok());
    CHECK(parsed.unwrap().output.toUtf8().size() == limits::kMaxProviderOutputBytes);
    CHECK(parsed.unwrap().value->toUtf8().size() == limits::kMaxProviderValueBytes);
    CHECK(parsed.unwrap().truncated);

    // Never splits a character: 3-byte characters, limit not a multiple of 3.
    const QString text(limits::kMaxProviderOutputBytes, QChar(0x20AC));
    bool cut = false;
    const QString cutText = truncateUtf8(text, 10, &cut);
    CHECK(cut);
    CHECK(cutText == QString(3, QChar(0x20AC)));
    CHECK_FALSE(parseProviderResult(json(resultObject())).unwrap().truncated);
}

TEST_CASE("malformed results are rejected", "[provider-protocol]") {
    const auto code = [](const QJsonObject& o) {
        const auto r = parseProviderResult(json(o));
        return r.is_err() ? r.unwrap_err().code : QString();
    };
    CHECK(parseProviderResult("garbage").unwrap_err().code == codes::kMalformedResult);
    QJsonObject o = resultObject();
    o.remove("id");
    CHECK(code(o) == codes::kMalformedResult);
    o = resultObject();
    o["id"] = -3;
    CHECK(code(o) == codes::kMalformedResult);
    o = resultObject();
    o["id"] = 1.5;
    CHECK(code(o) == codes::kMalformedResult);
    o = resultObject();
    o["output"] = 5;
    CHECK(code(o) == codes::kMalformedResult);
    o = resultObject();
    o["value"] = 5;
    CHECK(code(o) == codes::kMalformedResult);
    o = resultObject();
    o["op"] = "hello";
    CHECK(code(o) == codes::kMalformedResult);
    o = resultObject();
    o["extra"] = true;
    CHECK(code(o) == codes::kMalformedResult);
    o = resultObject();
    o["error"] = "boom";
    CHECK(code(o) == codes::kMalformedResult);
    o = resultObject();
    o["error"] = QJsonObject{{"message", 1}};
    CHECK(code(o) == codes::kMalformedResult);
    o = resultObject();
    o["error"] = QJsonObject{{"message", "m"}, {"line", -1}};
    CHECK(code(o) == codes::kMalformedResult);
    o = resultObject();
    o["error"] = QJsonObject{{"message", "m"}};
    o["value"] = "1";  // error and value together
    CHECK(code(o) == codes::kMalformedResult);
    o = resultObject();
    o["truncated"] = "yes";
    CHECK(code(o) == codes::kMalformedResult);
}
