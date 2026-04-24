#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace zinc {

/**
 * Line-based diff for sync. Produces a compact patch that can be applied
 * on the receiver when base matches.
 */
struct LinePatch {
    struct Replacement {
        size_t line_index = 0;
        size_t start = 0;
        size_t delete_count = 0;
        std::string insert_text;
    };

    // In-place byte-range replacements within existing lines.
    std::vector<Replacement> replacements;
    // Non-empty inserts: (line_index, lines to insert before that line)
    std::vector<std::pair<size_t, std::vector<std::string>>> inserts;
    // Line indices to delete (0-based)
    std::vector<size_t> deletes;
};

/**
 * Compute line-based patch from base to target.
 * Returns empty optional if base == target or on error.
 */
[[nodiscard]] std::optional<LinePatch> compute_line_patch(std::string_view base,
                                                          std::string_view target,
                                                          size_t cell_limit = 2'000'000);

/**
 * Apply patch to base. Returns empty optional on error.
 */
[[nodiscard]] std::optional<std::string> apply_line_patch(std::string_view base,
                                                          const LinePatch& patch);

} // namespace zinc
