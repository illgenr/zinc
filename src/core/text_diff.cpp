#include "core/text_diff.hpp"

#include <algorithm>
#include <cstddef>
#include <vector>

namespace zinc {
namespace {

std::vector<std::string> split_lines(std::string_view text) {
    std::vector<std::string> out;
    std::string current;

    for (const char c : text) {
        if (c == '\r') continue;
        if (c == '\n') {
            out.push_back(std::move(current));
            current.clear();
            continue;
        }
        current.push_back(c);
    }
    out.push_back(std::move(current));
    return out;
}

std::string join_lines(const std::vector<std::string>& lines) {
    if (lines.empty()) return {};
    std::string out;
    for (size_t i = 0; i < lines.size(); ++i) {
        out += lines[i];
        if (i + 1 < lines.size()) out.push_back('\n');
    }
    return out;
}

LinePatch::Replacement replacement_between_lines(size_t line_index,
                                                 const std::string& base,
                                                 const std::string& target) {
    size_t prefix = 0;
    const size_t min_size = std::min(base.size(), target.size());
    while (prefix < min_size && base[prefix] == target[prefix]) {
        ++prefix;
    }

    size_t base_suffix = base.size();
    size_t target_suffix = target.size();
    while (base_suffix > prefix &&
           target_suffix > prefix &&
           base[base_suffix - 1] == target[target_suffix - 1]) {
        --base_suffix;
        --target_suffix;
    }

    return LinePatch::Replacement{
        .line_index = line_index,
        .start = prefix,
        .delete_count = base_suffix - prefix,
        .insert_text = target.substr(prefix, target_suffix - prefix),
    };
}

struct DiffEdits {
    std::vector<std::vector<std::string>> inserts_before;
    std::vector<bool> deletes;
};

DiffEdits diff_edits_from_base(const std::vector<std::string>& base,
                               const std::vector<std::string>& other,
                               size_t cell_limit) {
    const auto n = base.size();
    const auto m = other.size();

    DiffEdits edits{
        .inserts_before = std::vector<std::vector<std::string>>(n + 1),
        .deletes = std::vector<bool>(n, false),
    };

    if (n == 0) {
        edits.inserts_before[0] = other;
        return edits;
    }

    if ((n + 1) * (m + 1) > cell_limit) {
        edits.deletes.assign(n, true);
        edits.inserts_before[0] = other;
        return edits;
    }

    std::vector<int> dp((n + 1) * (m + 1), 0);
    const auto at = [&](size_t i, size_t j) -> int& {
        return dp[i * (m + 1) + j];
    };

    for (size_t i = 0; i < n; ++i) {
        for (size_t j = 0; j < m; ++j) {
            if (base[i] == other[j]) {
                at(i + 1, j + 1) = at(i, j) + 1;
            } else {
                at(i + 1, j + 1) = std::max(at(i, j + 1), at(i + 1, j));
            }
        }
    }

    size_t i = n;
    size_t j = m;
    while (i > 0 || j > 0) {
        if (i > 0 && j > 0 && base[i - 1] == other[j - 1]) {
            --i;
            --j;
            continue;
        }
        if (j > 0 && (i == 0 || at(i, j - 1) >= at(i - 1, j))) {
            edits.inserts_before[i].push_back(other[j - 1]);
            --j;
            continue;
        }
        if (i > 0) {
            edits.deletes[i - 1] = true;
            --i;
            continue;
        }
    }

    for (auto& bucket : edits.inserts_before) {
        std::reverse(bucket.begin(), bucket.end());
    }
    return edits;
}

} // namespace

std::optional<LinePatch> compute_line_patch(std::string_view base,
                                            std::string_view target,
                                            size_t cell_limit) {
    if (base == target) {
        return LinePatch{};
    }

    const auto base_lines = split_lines(base);
    const auto target_lines = split_lines(target);

    if (base_lines.size() == target_lines.size()) {
        LinePatch replacement_patch;
        for (size_t i = 0; i < base_lines.size(); ++i) {
            if (base_lines[i] == target_lines[i]) continue;
            replacement_patch.replacements.push_back(
                replacement_between_lines(i, base_lines[i], target_lines[i]));
        }
        if (!replacement_patch.replacements.empty()) {
            return replacement_patch;
        }
    }

    const auto edits = diff_edits_from_base(base_lines, target_lines, cell_limit);

    LinePatch patch;
    for (size_t i = 0; i < edits.inserts_before.size(); ++i) {
        if (!edits.inserts_before[i].empty()) {
            patch.inserts.emplace_back(i, std::move(edits.inserts_before[i]));
        }
    }
    for (size_t i = 0; i < edits.deletes.size(); ++i) {
        if (edits.deletes[i]) {
            patch.deletes.push_back(i);
        }
    }

    return patch;
}

std::optional<std::string> apply_line_patch(std::string_view base,
                                            const LinePatch& patch) {
    auto lines = split_lines(base);
    const size_t n = lines.size();

    for (const auto& replacement : patch.replacements) {
        if (replacement.line_index >= lines.size()) {
            return std::nullopt;
        }
        auto& line = lines[replacement.line_index];
        if (replacement.start > line.size() ||
            replacement.delete_count > line.size() - replacement.start) {
            return std::nullopt;
        }
        line.replace(replacement.start, replacement.delete_count, replacement.insert_text);
    }

    // Build delete set
    std::vector<bool> to_delete(n, false);
    for (const size_t i : patch.deletes) {
        if (i < n) to_delete[i] = true;
    }

    // Build insert map
    std::vector<std::vector<std::string>> inserts_before(n + 1);
    for (const auto& [idx, ins] : patch.inserts) {
        if (idx <= n) {
            inserts_before[idx] = ins;
        }
    }

    std::vector<std::string> result;
    for (size_t i = 0; i < n; ++i) {
        for (const auto& line : inserts_before[i]) {
            result.push_back(line);
        }
        if (!to_delete[i]) {
            result.push_back(lines[i]);
        }
    }
    for (const auto& line : inserts_before[n]) {
        result.push_back(line);
    }

    return join_lines(result);
}

} // namespace zinc
