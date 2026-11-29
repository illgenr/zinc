#include <catch2/catch_test_macros.hpp>

#include "core/three_way_merge.hpp"

using zinc::ThreeWayMergeResult;
using zinc::three_way_merge_text;

TEST_CASE("three_way_merge_text: takes ours when theirs == base", "[unit][merge]") {
    const auto r = three_way_merge_text("a\nb\n", "a\nb\nc\n", "a\nb\n");
    REQUIRE(r.kind == ThreeWayMergeResult::Kind::Clean);
    REQUIRE(r.merged == "a\nb\nc\n");
}

TEST_CASE("three_way_merge_text: merges non-overlapping inserts cleanly", "[unit][merge]") {
    const std::string base = "a\nb\nc";
    const std::string ours = "a\nb\nc\nours";
    const std::string theirs = "theirs\na\nb\nc";

    const auto r = three_way_merge_text(base, ours, theirs);
    REQUIRE(r.kind == ThreeWayMergeResult::Kind::Clean);
    REQUIRE(r.merged == "theirs\na\nb\nc\nours");
}

TEST_CASE("three_way_merge_text: emits conflict markers for overlapping edits", "[unit][merge]") {
    const std::string base = "a\nb\nc";
    const std::string ours = "a\nb-ours\nc";
    const std::string theirs = "a\nb-theirs\nc";

    const auto r = three_way_merge_text(base, ours, theirs);
    REQUIRE(r.kind == ThreeWayMergeResult::Kind::Conflict);
    REQUIRE(r.merged.find("<<<<<<< ours") != std::string::npos);
    REQUIRE(r.merged.find("=======") != std::string::npos);
    REQUIRE(r.merged.find(">>>>>>> theirs") != std::string::npos);
}


TEST_CASE("three_way_merge_text: two different appends at the end both survive", "[unit][merge]") {
    const std::string base = "a\nb\n";
    const std::string ours = "a\nb\nours\n";
    const std::string theirs = "a\nb\ntheirs\n";

    const auto r = three_way_merge_text(base, ours, theirs);
    REQUIRE(r.kind == ThreeWayMergeResult::Kind::Clean);
    REQUIRE(r.merged == "a\nb\nours\ntheirs\n");
}

TEST_CASE("three_way_merge_text: same-position insertions merge in the same order from both sides", "[unit][merge]") {
    const std::string base = "a\nb\nc";
    const std::string x = "a\nzeta\nb\nc";
    const std::string y = "a\nalpha\nb\nc";

    const auto xy = three_way_merge_text(base, x, y);
    const auto yx = three_way_merge_text(base, y, x);
    REQUIRE(xy.kind == ThreeWayMergeResult::Kind::Clean);
    REQUIRE(yx.kind == ThreeWayMergeResult::Kind::Clean);
    REQUIRE(xy.merged == yx.merged);
    REQUIRE(xy.merged == "a\nalpha\nzeta\nb\nc");
}

TEST_CASE("three_way_merge_text: appended markdown blocks merge in a stable order", "[unit][merge]") {
    const std::string base = "first\n\nsecond";
    const std::string ours = "first\n\nsecond\n\nSouvenirs";
    const std::string theirs = "first\n\nsecond\n\nCheck passport";

    const auto a = three_way_merge_text(base, ours, theirs);
    const auto b = three_way_merge_text(base, theirs, ours);
    REQUIRE(a.kind == ThreeWayMergeResult::Kind::Clean);
    REQUIRE(a.merged == b.merged);
    REQUIRE(a.merged.find("Souvenirs") != std::string::npos);
    REQUIRE(a.merged.find("Check passport") != std::string::npos);
}

TEST_CASE("three_way_merge_text: insertion beside a line the other side edited stays a conflict", "[unit][merge]") {
    const std::string base = "a\nb\nc";
    const auto r = three_way_merge_text(base, "a\nb\nours\nc", "a\nb-edited\nc");
    REQUIRE(r.kind == ThreeWayMergeResult::Kind::Conflict);
}

TEST_CASE("three_way_merge_text: replacing the same line differently stays a conflict", "[unit][merge]") {
    const auto r = three_way_merge_text("a\nb", "a\nb1", "a\nb2");
    REQUIRE(r.kind == ThreeWayMergeResult::Kind::Conflict);
}
