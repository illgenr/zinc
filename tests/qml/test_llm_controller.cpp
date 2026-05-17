#include <catch2/catch_test_macros.hpp>

#include <QJsonArray>
#include <QJsonObject>

#include "ui/controllers/LlmController.hpp"

TEST_CASE("LlmController: builds OpenAI-compatible streamed chat request", "[qml][llm]") {
    const auto request = zinc::ui::LlmController::buildChatCompletionRequest(
        QStringLiteral("test-model"),
        QStringLiteral("# Page\nBody"),
        QStringLiteral("Summarize this"));

    REQUIRE(request.value(QStringLiteral("model")).toString() == QStringLiteral("test-model"));
    REQUIRE(request.value(QStringLiteral("stream")).toBool());

    const auto messages = request.value(QStringLiteral("messages")).toArray();
    REQUIRE(messages.size() == 2);
    REQUIRE(messages.at(0).toObject().value(QStringLiteral("role")).toString() == QStringLiteral("system"));
    REQUIRE(messages.at(0).toObject().value(QStringLiteral("content")).toString().contains(QStringLiteral("# Page\nBody")));
    REQUIRE(messages.at(1).toObject().value(QStringLiteral("role")).toString() == QStringLiteral("user"));
    REQUIRE(messages.at(1).toObject().value(QStringLiteral("content")).toString() == QStringLiteral("Summarize this"));
}

TEST_CASE("LlmController: extracts streamed OpenAI-compatible content chunks", "[qml][llm]") {
    const auto chunks = zinc::ui::LlmController::extractContentChunks(
        R"({"choices":[{"delta":{"content":"Hello"}}]})");

    REQUIRE(chunks.size() == 1);
    REQUIRE(chunks.first() == QStringLiteral("Hello"));
}

TEST_CASE("LlmController: HTTP errors include status and response body", "[qml][llm]") {
    const auto error = zinc::ui::LlmController::formatHttpError(
        400,
        QStringLiteral("Bad Request"),
        R"({"error":{"message":"model is required"}})",
        QStringLiteral("server replied: Bad Request"));

    REQUIRE(error.contains(QStringLiteral("HTTP 400 Bad Request")));
    REQUIRE(error.contains(QStringLiteral("model is required")));
}

TEST_CASE("LlmController: normalizes base URLs to chat completions endpoint", "[qml][llm]") {
    REQUIRE(zinc::ui::LlmController::normalizeChatCompletionsUrl(QStringLiteral("https://example.test/v1"))
            == QStringLiteral("https://example.test/v1/chat/completions"));
    REQUIRE(zinc::ui::LlmController::normalizeChatCompletionsUrl(QStringLiteral("https://example.test/v1/"))
            == QStringLiteral("https://example.test/v1/chat/completions"));
    REQUIRE(zinc::ui::LlmController::normalizeChatCompletionsUrl(QStringLiteral("https://example.test/v1/chat/completions"))
            == QStringLiteral("https://example.test/v1/chat/completions"));
}
