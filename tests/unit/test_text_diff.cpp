#include "core/text_diff.hpp"

#include <catch2/catch_test_macros.hpp>

using zinc::apply_line_patch;
using zinc::compute_line_patch;

TEST_CASE("text_diff: empty base to target", "[unit][text_diff]") {
    const auto patch = compute_line_patch("", "a\nb\n");
    REQUIRE(patch.has_value());
    REQUIRE((!patch->inserts.empty() || !patch->deletes.empty()));

    const auto result = apply_line_patch("", *patch);
    REQUIRE(result.has_value());
    REQUIRE(*result == "a\nb\n");
}

TEST_CASE("text_diff: single line insert", "[unit][text_diff]") {
    const std::string base = "line1\nline2\n";
    const std::string target = "line1\nnew\nline2\n";

    const auto patch = compute_line_patch(base, target);
    REQUIRE(patch.has_value());

    const auto result = apply_line_patch(base, *patch);
    REQUIRE(result.has_value());
    REQUIRE(*result == target);
}

TEST_CASE("text_diff: single line delete", "[unit][text_diff]") {
    const std::string base = "a\nb\nc\n";
    const std::string target = "a\nc\n";

    const auto patch = compute_line_patch(base, target);
    REQUIRE(patch.has_value());

    const auto result = apply_line_patch(base, *patch);
    REQUIRE(result.has_value());
    REQUIRE(*result == target);
}

TEST_CASE("text_diff: identical returns empty patch", "[unit][text_diff]") {
    const std::string text = "a\nb\nc\n";
    const auto patch = compute_line_patch(text, text);
    REQUIRE(patch.has_value());
    REQUIRE(patch->inserts.empty());
    REQUIRE(patch->deletes.empty());
}

TEST_CASE("text_diff: patch smaller than full content for small edit", "[unit][text_diff]") {
    std::string base;
    for (int i = 0; i < 100; ++i) {
        base += "line " + std::to_string(i) + "\n";
    }
    std::string target = base;
    target.insert(50, "x");  // One character insert

    const auto patch = compute_line_patch(base, target);
    REQUIRE(patch.has_value());

    const auto result = apply_line_patch(base, *patch);
    REQUIRE(result.has_value());
    REQUIRE(*result == target);

    // Patch should be smaller than full content
    size_t patch_size = 0;
    for (const auto& [idx, lines] : patch->inserts) {
        patch_size += 8;  // approx for index
        for (const auto& line : lines) {
            patch_size += line.size() + 1;
        }
    }
    patch_size += patch->deletes.size() * 8;
    REQUIRE(patch_size < target.size());
}
