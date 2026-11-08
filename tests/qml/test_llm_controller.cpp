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

TEST_CASE("LlmController: separates reasoning from answer content in stream deltas", "[qml][llm]") {
    using zinc::ui::LlmController;

    // MLX / Ollama / OpenRouter send `reasoning`.
    const auto mlx = LlmController::parseStreamDelta(
        R"({"object":"chat.completion.chunk","choices":[{"index":0,"finish_reason":null,"delta":{"role":"assistant","reasoning":" something"}}]})");
    CHECK(mlx.reasoning == QStringLiteral(" something"));
    CHECK(mlx.content.isEmpty());
    CHECK(mlx.finishReason.isEmpty());

    // llama.cpp / vLLM / DeepSeek send `reasoning_content`.
    const auto llama = LlmController::parseStreamDelta(
        R"({"choices":[{"delta":{"reasoning_content":"hmm","content":""}}]})");
    CHECK(llama.reasoning == QStringLiteral("hmm"));

    const auto answer = LlmController::parseStreamDelta(R"({"choices":[{"delta":{"content":"Hi"}}]})");
    CHECK(answer.content == QStringLiteral("Hi"));
    CHECK(answer.reasoning.isEmpty());

    // Non-streamed replies carry the same fields on `message`.
    const auto whole = LlmController::parseStreamDelta(
        R"({"choices":[{"finish_reason":"stop","message":{"content":"A","reasoning_content":"R"}}]})");
    CHECK(whole.content == QStringLiteral("A"));
    CHECK(whole.reasoning == QStringLiteral("R"));
    CHECK(whole.finishReason == QStringLiteral("stop"));
}

TEST_CASE("LlmController: reports the finish reason of the final chunk", "[qml][llm]") {
    const auto last = zinc::ui::LlmController::parseStreamDelta(
        R"({"choices":[{"index":0,"finish_reason":"length","delta":{"role":"assistant"}}]})");
    CHECK(last.finishReason == QStringLiteral("length"));
    CHECK(last.content.isEmpty());
    CHECK(last.reasoning.isEmpty());

    CHECK(zinc::ui::LlmController::parseStreamDelta("[DONE]").finishReason.isEmpty());
    CHECK(zinc::ui::LlmController::parseStreamDelta("{broken").content.isEmpty());
}

TEST_CASE("LlmController: sends max_tokens only when a limit is set", "[qml][llm]") {
    using zinc::ui::LlmController;
    const auto unset = LlmController::buildChatCompletionRequest(
        QStringLiteral("m"), QString(), QStringLiteral("p"));
    CHECK_FALSE(unset.contains(QStringLiteral("max_tokens")));

    const auto limited = LlmController::buildChatCompletionRequest(
        QStringLiteral("m"), QString(), QStringLiteral("p"), 4096);
    CHECK(limited.value(QStringLiteral("max_tokens")).toInt() == 4096);

    CHECK_FALSE(LlmController::buildChatCompletionRequest(
        QStringLiteral("m"), QString(), QStringLiteral("p"), -5).contains(QStringLiteral("max_tokens")));
}
