#include "ui/ClipboardTable.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <unordered_map>

namespace zinc::ui::clipboard_table {

namespace {

constexpr int kMaxSpan = 256;

bool is_html_whitespace(QChar ch) {
    return ch == QLatin1Char(' ') || ch == QLatin1Char('\t') ||
           ch == QLatin1Char('\r') || ch == QLatin1Char('\n') ||
           ch == QLatin1Char('\f');
}

bool is_ascii_alpha(QChar ch) {
    const ushort u = ch.unicode();
    return (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z');
}

bool is_ascii_alnum(QChar ch) {
    const ushort u = ch.unicode();
    return is_ascii_alpha(ch) || (u >= '0' && u <= '9');
}

QString decode_entity(const QString& entity) {
    if (entity.isEmpty()) return {};
    if (entity.startsWith(QLatin1Char('#'))) {
        bool ok = false;
        uint codePoint = 0;
        if (entity.size() > 2 &&
            (entity[1] == QLatin1Char('x') || entity[1] == QLatin1Char('X'))) {
            codePoint = entity.mid(2).toUInt(&ok, 16);
        } else {
            codePoint = entity.mid(1).toUInt(&ok, 10);
        }
        if (ok && codePoint > 0 && codePoint <= 0x10FFFF) {
            return QString::fromUcs4(reinterpret_cast<const char32_t*>(&codePoint), 1);
        }
        return QStringLiteral("&") + entity + QLatin1Char(';');
    }

    static const std::unordered_map<QString, QString> kNamed = {
        {QStringLiteral("amp"), QStringLiteral("&")},
        {QStringLiteral("lt"), QStringLiteral("<")},
        {QStringLiteral("gt"), QStringLiteral(">")},
        {QStringLiteral("quot"), QStringLiteral("\"")},
        {QStringLiteral("apos"), QStringLiteral("'")},
        {QStringLiteral("nbsp"), QString(QChar(0x00A0))},
        {QStringLiteral("ndash"), QString(QChar(0x2013))},
        {QStringLiteral("mdash"), QString(QChar(0x2014))},
        {QStringLiteral("hellip"), QString(QChar(0x2026))},
        {QStringLiteral("copy"), QString(QChar(0x00A9))},
        {QStringLiteral("reg"), QString(QChar(0x00AE))},
        {QStringLiteral("trade"), QString(QChar(0x2122))},
        {QStringLiteral("lsquo"), QString(QChar(0x2018))},
        {QStringLiteral("rsquo"), QString(QChar(0x2019))},
        {QStringLiteral("ldquo"), QString(QChar(0x201C))},
        {QStringLiteral("rdquo"), QString(QChar(0x201D))},
        {QStringLiteral("times"), QString(QChar(0x00D7))},
        {QStringLiteral("divide"), QString(QChar(0x00F7))},
        {QStringLiteral("plusmn"), QString(QChar(0x00B1))},
        {QStringLiteral("deg"), QString(QChar(0x00B0))},
        {QStringLiteral("euro"), QString(QChar(0x20AC))},
        {QStringLiteral("pound"), QString(QChar(0x00A3))},
        {QStringLiteral("yen"), QString(QChar(0x00A5))},
        {QStringLiteral("cent"), QString(QChar(0x00A2))},
    };

    const auto it = kNamed.find(entity.toLower());
    if (it != kNamed.end()) return it->second;
    return QStringLiteral("&") + entity + QLatin1Char(';');
}

QString decode_entities_and_normalize_ws(const QString& input) {
    QString out;
    out.reserve(input.size());
    bool pendingSpace = false;

    auto append_char = [&](QChar ch) {
        if (ch == QChar(0x00A0) || is_html_whitespace(ch)) {
            pendingSpace = true;
            return;
        }
        if (pendingSpace) {
            out.append(QLatin1Char(' '));
            pendingSpace = false;
        }
        out.append(ch);
    };

    const qsizetype n = input.size();
    for (qsizetype i = 0; i < n; ++i) {
        if (input[i] == QLatin1Char('&')) {
            const qsizetype semi = input.indexOf(QLatin1Char(';'), i + 1);
            if (semi > i + 1 && semi - i <= 16) {
                const QString entity = input.mid(i + 1, semi - i - 1);
                const QString decoded = decode_entity(entity);
                for (const QChar ch : decoded) {
                    append_char(ch);
                }
                i = semi;
                continue;
            }
        }
        append_char(input[i]);
    }

    if (pendingSpace) {
        out.append(QLatin1Char(' '));
    }
    return out;
}

bool is_skipped_container_tag(const QString& tagName) {
    return tagName == QStringLiteral("head") ||
           tagName == QStringLiteral("style") ||
           tagName == QStringLiteral("script") ||
           tagName == QStringLiteral("title") ||
           tagName == QStringLiteral("colgroup");
}

struct ParsedTag {
    QString name;
    bool closing = false;
    bool selfClosing = false;
    QString attrs;
    qsizetype endPos = 0; // index just past '>'
};

// Scans a tag starting at '<' (html[start] == '<'). Quote-aware so '>' inside
// attribute values does not terminate the tag.
ParsedTag scan_tag(const QString& html, qsizetype start) {
    ParsedTag tag;
    const qsizetype n = html.size();
    qsizetype i = start + 1;
    while (i < n && is_html_whitespace(html[i])) ++i;
    if (i < n && html[i] == QLatin1Char('/')) {
        tag.closing = true;
        ++i;
        while (i < n && is_html_whitespace(html[i])) ++i;
    }

    const qsizetype nameStart = i;
    while (i < n && (is_ascii_alnum(html[i]) || html[i] == QLatin1Char(':') ||
                     html[i] == QLatin1Char('-') || html[i] == QLatin1Char('_'))) {
        ++i;
    }
    tag.name = html.mid(nameStart, i - nameStart).toLower();

    const qsizetype attrsStart = i;
    QChar quote;
    while (i < n) {
        const QChar ch = html[i];
        if (!quote.isNull()) {
            if (ch == quote) quote = QChar();
        } else {
            if (ch == QLatin1Char('"') || ch == QLatin1Char('\'')) {
                quote = ch;
            } else if (ch == QLatin1Char('>')) {
                break;
            }
        }
        ++i;
    }

    QString rawAttrs = html.mid(attrsStart, i - attrsStart);
    const QString trimmedAttrs = rawAttrs.trimmed();
    if (!tag.closing && trimmedAttrs.endsWith(QLatin1Char('/'))) {
        tag.selfClosing = true;
        rawAttrs = trimmedAttrs.left(trimmedAttrs.size() - 1);
    }
    tag.attrs = rawAttrs;
    tag.endPos = (i < n) ? i + 1 : n;
    return tag;
}

int parse_span_attr(const QString& attrs, const QString& attrName) {
    const qsizetype n = attrs.size();
    qsizetype i = 0;
    while (i < n) {
        while (i < n && is_html_whitespace(attrs[i])) ++i;
        if (i >= n) break;

        const qsizetype nameStart = i;
        while (i < n && !is_html_whitespace(attrs[i]) && attrs[i] != QLatin1Char('=') &&
               attrs[i] != QLatin1Char('/')) {
            ++i;
        }
        const QString name = attrs.mid(nameStart, i - nameStart).toLower();
        while (i < n && is_html_whitespace(attrs[i])) ++i;

        QString value;
        if (i < n && attrs[i] == QLatin1Char('=')) {
            ++i;
            while (i < n && is_html_whitespace(attrs[i])) ++i;
            if (i < n && (attrs[i] == QLatin1Char('"') || attrs[i] == QLatin1Char('\''))) {
                const QChar q = attrs[i++];
                const qsizetype valStart = i;
                while (i < n && attrs[i] != q) ++i;
                value = attrs.mid(valStart, i - valStart);
                if (i < n) ++i;
            } else {
                const qsizetype valStart = i;
                while (i < n && !is_html_whitespace(attrs[i])) ++i;
                value = attrs.mid(valStart, i - valStart);
            }
        }

        if (name == attrName) {
            bool ok = false;
            const int parsed = value.trimmed().toInt(&ok);
            if (!ok || parsed < 1) return 1;
            return std::min(parsed, kMaxSpan);
        }
    }
    return 1;
}

QString finalize_cell_lines(const QStringList& rawLines) {
    QStringList lines;
    lines.reserve(rawLines.size());
    bool anyNonEmpty = false;
    for (const QString& raw : rawLines) {
        const QString trimmed = raw.trimmed();
        if (!trimmed.isEmpty()) anyNonEmpty = true;
        lines.append(trimmed);
    }
    if (!anyNonEmpty) return {};

    // LibreOffice Calc appends a trailing <br> at the end of cells (e.g. <td>hello<br></td>).
    if (!lines.isEmpty() && lines.last().isEmpty()) {
        lines.removeLast();
    }
    return lines.join(QLatin1Char('\n'));
}

void ensure_grid_size(QList<QStringList>& grid,
                      QList<QList<bool>>& occupied,
                      int rows,
                      int cols) {
    while (grid.size() < rows) {
        grid.append(QStringList());
        occupied.append(QList<bool>());
    }
    for (int r = 0; r < grid.size(); ++r) {
        while (grid[r].size() < cols) {
            grid[r].append(QString());
            occupied[r].append(false);
        }
    }
}

bool row_has_occupied(const QList<QList<bool>>& occupied, int row) {
    if (row < 0 || row >= occupied.size()) return false;
    for (const bool cell : occupied[row]) {
        if (cell) return true;
    }
    return false;
}

bool is_rfc_field_empty(const QString& s) {
    return s.trimmed().isEmpty();
}

} // namespace

HtmlTableResult parse_html_table(const QString& html) {
    const qsizetype firstLt = html.indexOf(QLatin1Char('<'));
    if (firstLt < 0) return {};

    // Skip raw CF_HTML header prefix (e.g. Version:0.9\r\n...) before the first '<'.
    const qsizetype n = html.size();
    qsizetype i = firstLt;

    int tableDepth = 0;
    int topLevelTableCount = 0;
    bool hasImgTag = false;
    QString skipUntilTag;

    bool inRow = false;
    bool rowHadCell = false;
    int currentRow = -1;
    int currentCol = 0;

    bool inCell = false;
    int cellRowSpan = 1;
    int cellColSpan = 1;
    QStringList cellLines;
    QString currentLineRaw;
    bool nestedCellHasContent = false;

    QList<QStringList> grid;
    QList<QList<bool>> occupied;

    auto flush_line_raw = [&](bool forceBreak) {
        const QString normalized = decode_entities_and_normalize_ws(currentLineRaw);
        currentLineRaw.clear();
        if (forceBreak) {
            cellLines.append(normalized);
        } else {
            if (!cellLines.isEmpty() || !normalized.trimmed().isEmpty()) {
                cellLines.append(normalized);
            }
        }
    };

    auto push_text_into_cell = [&](const QString& rawText) {
        if (!inCell) return;
        currentLineRaw.append(rawText);
        if (tableDepth > 1 && !decode_entities_and_normalize_ws(rawText).trimmed().isEmpty()) {
            nestedCellHasContent = true;
        }
    };

    auto close_cell = [&]() {
        if (!inCell) return;
        const QString lastNormalized = decode_entities_and_normalize_ws(currentLineRaw);
        currentLineRaw.clear();
        cellLines.append(lastNormalized);
        const QString text = finalize_cell_lines(cellLines);
        cellLines.clear();

        while (currentCol < occupied[currentRow].size() && occupied[currentRow][currentCol]) {
            ++currentCol;
        }
        const int targetRows = currentRow + cellRowSpan;
        const int targetCols = currentCol + cellColSpan;
        ensure_grid_size(grid, occupied, targetRows, targetCols);

        grid[currentRow][currentCol] = text;
        for (int r = currentRow; r < currentRow + cellRowSpan; ++r) {
            for (int c = currentCol; c < currentCol + cellColSpan; ++c) {
                occupied[r][c] = true;
            }
        }
        currentCol += cellColSpan;
        inCell = false;
        cellRowSpan = 1;
        cellColSpan = 1;
        nestedCellHasContent = false;
    };

    auto close_row = [&]() {
        if (!inRow) return;
        close_cell();
        if (!rowHadCell && !row_has_occupied(occupied, currentRow)) {
            if (currentRow == grid.size() - 1) {
                grid.removeLast();
                occupied.removeLast();
            }
            --currentRow;
        }
        inRow = false;
        rowHadCell = false;
    };

    auto open_row = [&]() {
        if (inRow) close_row();
        ++currentRow;
        ensure_grid_size(grid, occupied, currentRow + 1,
                         grid.isEmpty() ? 0 : static_cast<int>(grid.first().size()));
        inRow = true;
        rowHadCell = false;
        currentCol = 0;
    };

    auto open_cell = [&](const ParsedTag& tag) {
        if (!inRow) open_row();
        if (inCell) close_cell();
        inCell = true;
        rowHadCell = true;
        cellRowSpan = parse_span_attr(tag.attrs, QStringLiteral("rowspan"));
        cellColSpan = parse_span_attr(tag.attrs, QStringLiteral("colspan"));
        cellLines.clear();
        currentLineRaw.clear();
        nestedCellHasContent = false;
    };

    while (i < n) {
        if (html[i] == QLatin1Char('<')) {
            if (html.mid(i, 4) == QStringLiteral("<!--")) {
                const qsizetype closeComment = html.indexOf(QStringLiteral("-->"), i + 4);
                i = (closeComment >= 0) ? closeComment + 3 : n;
                continue;
            }
            if (i + 1 < n && html[i + 1] == QLatin1Char('!')) {
                const qsizetype closeDecl = html.indexOf(QLatin1Char('>'), i + 2);
                i = (closeDecl >= 0) ? closeDecl + 1 : n;
                continue;
            }
            if (i + 1 < n && html[i + 1] == QLatin1Char('?')) {
                const qsizetype closePi = html.indexOf(QLatin1Char('>'), i + 2);
                i = (closePi >= 0) ? closePi + 1 : n;
                continue;
            }

            const ParsedTag tag = scan_tag(html, i);
            i = tag.endPos;

            if (!skipUntilTag.isEmpty()) {
                if (tag.closing && tag.name == skipUntilTag) {
                    skipUntilTag.clear();
                }
                continue;
            }

            if (!tag.closing && !tag.selfClosing && is_skipped_container_tag(tag.name)) {
                skipUntilTag = tag.name;
                continue;
            }

            if (tag.name == QStringLiteral("table")) {
                if (!tag.closing) {
                    ++tableDepth;
                    if (tableDepth == 1) {
                        ++topLevelTableCount;
                        if (topLevelTableCount > 1) return {};
                    } else if (inCell) {
                        nestedCellHasContent = false;
                    }
                } else if (tableDepth > 0) {
                    if (tableDepth == 1) {
                        close_row();
                    } else if (inCell && nestedCellHasContent) {
                        flush_line_raw(true);
                        nestedCellHasContent = false;
                    }
                    --tableDepth;
                }
                continue;
            }

            if (tableDepth == 0) {
                continue;
            }

            if (!tag.closing && tag.name == QStringLiteral("img")) {
                hasImgTag = true;
                continue;
            }

            if (tableDepth == 1) {
                if (tag.name == QStringLiteral("tr")) {
                    if (tag.closing) {
                        close_row();
                    } else {
                        open_row();
                    }
                } else if (tag.name == QStringLiteral("td") || tag.name == QStringLiteral("th")) {
                    if (tag.closing) {
                        close_cell();
                    } else {
                        open_cell(tag);
                    }
                } else if (inCell) {
                    if (tag.name == QStringLiteral("br")) {
                        flush_line_raw(true);
                    } else if (tag.name == QStringLiteral("p") ||
                               tag.name == QStringLiteral("div") ||
                               tag.name == QStringLiteral("li")) {
                        if (tag.closing) {
                            flush_line_raw(false);
                        } else if (!currentLineRaw.trimmed().isEmpty()) {
                            flush_line_raw(false);
                        }
                    }
                }
            } else if (tableDepth > 1 && inCell) {
                if (tag.name == QStringLiteral("br")) {
                    flush_line_raw(true);
                } else if (tag.name == QStringLiteral("tr") && tag.closing) {
                    if (nestedCellHasContent || !currentLineRaw.trimmed().isEmpty()) {
                        flush_line_raw(true);
                        nestedCellHasContent = false;
                    }
                } else if ((tag.name == QStringLiteral("td") || tag.name == QStringLiteral("th")) &&
                           !tag.closing) {
                    if (!currentLineRaw.isEmpty() && !currentLineRaw.endsWith(QLatin1Char(' '))) {
                        currentLineRaw.append(QLatin1Char(' '));
                    }
                }
            }
        } else {
            const qsizetype nextLt = html.indexOf(QLatin1Char('<'), i);
            const qsizetype end = (nextLt >= 0) ? nextLt : n;
            const QString rawText = html.mid(i, end - i);
            i = end;

            if (!skipUntilTag.isEmpty()) continue;

            if (tableDepth == 0) {
                if (!decode_entities_and_normalize_ws(rawText).trimmed().isEmpty()) {
                    return {};
                }
            } else {
                push_text_into_cell(rawText);
            }
        }
    }

    if (tableDepth >= 1) {
        close_row();
    }

    // Drop any trailing completely empty rows left over from unclosed/empty <tr>.
    while (!grid.isEmpty() && !row_has_occupied(occupied, static_cast<int>(grid.size()) - 1)) {
        grid.removeLast();
        occupied.removeLast();
    }

    int maxCols = 0;
    for (const QStringList& row : grid) {
        maxCols = std::max(maxCols, static_cast<int>(row.size()));
    }
    if (grid.isEmpty() || maxCols == 0) return {};

    for (QStringList& row : grid) {
        while (row.size() < maxCols) row.append(QString());
    }

    if (grid.size() == 1 && maxCols == 1) {
        if (hasImgTag && grid[0][0].isEmpty()) {
            return {};
        }
        return {HtmlTableKind::SingleCell, grid};
    }

    return {HtmlTableKind::MultiCell, grid};
}

std::optional<QList<QStringList>> parse_tsv_table(const QString& text, bool allowSmallSingleRow) {
    QString s = text;
    s.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    s.replace(QLatin1Char('\r'), QLatin1Char('\n'));

    while (s.endsWith(QLatin1Char('\n'))) {
        s.chop(1);
    }
    if (s.isEmpty()) return std::nullopt;

    QList<QStringList> rows;
    QStringList currentRow;
    const qsizetype n = s.size();
    qsizetype i = 0;

    auto read_quoted_field = [&](qsizetype startPos, QString& outField, qsizetype& nextPos) -> bool {
        QString field;
        qsizetype p = startPos + 1;
        while (p < n) {
            if (s[p] == QLatin1Char('"')) {
                if (p + 1 < n && s[p + 1] == QLatin1Char('"')) {
                    field.append(QLatin1Char('"'));
                    p += 2;
                    continue;
                }
                const qsizetype afterQuote = p + 1;
                if (afterQuote == n || s[afterQuote] == QLatin1Char('\t') ||
                    s[afterQuote] == QLatin1Char('\n')) {
                    outField = field;
                    nextPos = afterQuote;
                    return true;
                }
                return false;
            }
            field.append(s[p]);
            ++p;
        }
        return false;
    };

    while (i <= n) {
        QString field;
        if (i < n && s[i] == QLatin1Char('"')) {
            qsizetype nextPos = i;
            if (read_quoted_field(i, field, nextPos)) {
                i = nextPos;
            } else {
                const qsizetype start = i;
                while (i < n && s[i] != QLatin1Char('\t') && s[i] != QLatin1Char('\n')) {
                    ++i;
                }
                field = s.mid(start, i - start);
            }
        } else {
            const qsizetype start = i;
            while (i < n && s[i] != QLatin1Char('\t') && s[i] != QLatin1Char('\n')) {
                ++i;
            }
            field = s.mid(start, i - start);
        }

        currentRow.append(field);

        if (i >= n) {
            rows.append(currentRow);
            break;
        }
        if (s[i] == QLatin1Char('\t')) {
            ++i;
            continue;
        }
        // s[i] == '\n'
        rows.append(currentRow);
        currentRow.clear();
        ++i;
    }

    if (rows.isEmpty()) return std::nullopt;

    int minCols = static_cast<int>(rows.first().size());
    int maxCols = minCols;
    bool anyNonEmptyFirstCol = false;
    for (const QStringList& row : rows) {
        minCols = std::min(minCols, static_cast<int>(row.size()));
        maxCols = std::max(maxCols, static_cast<int>(row.size()));
        if (!row.isEmpty() && !is_rfc_field_empty(row.first())) {
            anyNonEmptyFirstCol = true;
        }
    }

    if (!allowSmallSingleRow) {
        if (rows.size() >= 2) {
            if (minCols < 2 || !anyNonEmptyFirstCol) return std::nullopt;
        } else {
            if (maxCols < 3 || !anyNonEmptyFirstCol) return std::nullopt;
        }
    }

    for (QStringList& row : rows) {
        while (row.size() < maxCols) row.append(QString());
    }
    return rows;
}

QString table_rows_to_json(const QList<QStringList>& rows) {
    if (rows.isEmpty()) return {};
    QJsonArray jsonRows;
    for (const QStringList& row : rows) {
        if (row.isEmpty()) return {};
        QJsonArray jsonRow;
        for (const QString& cell : row) {
            jsonRow.append(cell);
        }
        jsonRows.append(jsonRow);
    }
    const QJsonObject obj{{QStringLiteral("rows"), jsonRows}};
    return QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact));
}

QString format_tsv_table(const QList<QStringList>& rows) {
    QStringList lines;
    lines.reserve(rows.size());
    for (const QStringList& row : rows) {
        QStringList cells;
        cells.reserve(row.size());
        for (const QString& cell : row) {
            if (cell.contains(QLatin1Char('\t')) || cell.contains(QLatin1Char('\n')) ||
                cell.contains(QLatin1Char('\r')) || cell.contains(QLatin1Char('"'))) {
                QString escaped = cell;
                escaped.replace(QLatin1Char('"'), QStringLiteral("\"\""));
                cells.append(QLatin1Char('"') + escaped + QLatin1Char('"'));
            } else {
                cells.append(cell);
            }
        }
        lines.append(cells.join(QLatin1Char('\t')));
    }
    return lines.join(QLatin1Char('\n'));
}

QString format_html_table(const QList<QStringList>& rows) {
    QString html = QStringLiteral("<table>");
    for (const QStringList& row : rows) {
        html += QStringLiteral("<tr>");
        for (const QString& cell : row) {
            QString escaped = cell;
            escaped.replace(QLatin1Char('&'), QStringLiteral("&amp;"));
            escaped.replace(QLatin1Char('<'), QStringLiteral("&lt;"));
            escaped.replace(QLatin1Char('>'), QStringLiteral("&gt;"));
            escaped.replace(QLatin1Char('"'), QStringLiteral("&quot;"));
            escaped.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
            escaped.replace(QLatin1Char('\r'), QLatin1Char('\n'));
            escaped.replace(QLatin1Char('\n'), QStringLiteral("<br>"));
            html += QStringLiteral("<td>") + escaped + QStringLiteral("</td>");
        }
        html += QStringLiteral("</tr>");
    }
    html += QStringLiteral("</table>");
    return html;
}

} // namespace zinc::ui::clipboard_table
