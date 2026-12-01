#include "ui/MarkdownBlocks.hpp"

#include <QRegularExpression>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QJsonParseError>
#include <QStringList>
#include <QDate>
#include <algorithm>
#include <functional>
#include <optional>

namespace zinc::ui {

namespace {

QString trim_right_newlines(QString s) {
    while (s.endsWith('\n')) {
        s.chop(1);
    }
    return s;
}


// Code fences (CommonMark): a run of three or more backticks opens, a line of only backticks at least
// as long closes. The serializer picks a run longer than any all-backtick line of the body, so a body
// can never close its own fence and is stored byte for byte.
qsizetype leading_backtick_run(const QString& trimmed) {
    qsizetype n = 0;
    while (n < trimmed.size() && trimmed.at(n) == QLatin1Char('`')) ++n;
    return n;
}

bool closes_fence(const QString& trimmed, qsizetype openLength) {
    const auto run = leading_backtick_run(trimmed);
    return run >= openLength && run == trimmed.size();
}

QString fence_for_body(const QString& body) {
    qsizetype longest = 0;
    for (const auto& line : body.split(QLatin1Char('\n'))) {
        const auto t = line.trimmed();
        const auto run = leading_backtick_run(t);
        if (run >= 3 && run == t.size()) longest = std::max(longest, run);
    }
    return QString(std::max<qsizetype>(3, longest + 1), QLatin1Char('`'));
}

QString code_block_markdown(const QString& language, const QString& content) {
    const auto fence = fence_for_body(content);
    return fence + language + "\n" + content + "\n" + fence;
}

QVariantMap make_block(const QString& type,
                       const QString& content,
                       int depth = 0,
                       bool checked = false,
                       bool collapsed = false,
                       const QString& language = {},
                       int headingLevel = 0) {
    QVariantMap block;
    block["blockType"] = type;
    block["content"] = content;
    block["depth"] = depth;
    block["checked"] = checked;
    block["collapsed"] = collapsed;
    block["language"] = language;
    block["headingLevel"] = headingLevel;
    return block;
}

// A toggle's content is its one-line summary, optionally followed by "\n" and a body.
QString toggle_to_markdown(const QString& content, bool collapsed) {
    const auto openAttr = collapsed ? QString() : QStringLiteral(" open");
    const auto newline = content.indexOf('\n');
    const auto summary = newline < 0 ? content : content.left(newline);
    const auto body = newline < 0 ? QString() : trim_right_newlines(content.mid(newline + 1));
    if (body.trimmed().isEmpty()) {
        return QStringLiteral("<details%1><summary>%2</summary></details>").arg(openAttr, summary);
    }
    return QStringLiteral("<details%1><summary>%2</summary>\n\n%3\n\n</details>").arg(openAttr, summary, body);
}

// The opening line of a toggle with a body: `<details [open]><summary>S</summary>`.
const QRegularExpression& details_open_re() {
    static const QRegularExpression re(R"(^<details(\s+open)?>\s*<summary>(.*)</summary>\s*$)");
    return re;
}

// Index of the `</details>` line closing a body that starts at `from`, or -1.
template <typename Lines, typename Trimmed>
int details_close_index(const Lines& lines, int from, Trimmed trimmedAt) {
    for (int k = from; k < lines.size(); ++k) {
        if (trimmedAt(k) == QStringLiteral("</details>")) return k;
    }
    return -1;
}

// Joins body lines, dropping the blank lines that pad the body inside <details>.
QString details_body(QStringList bodyLines) {
    while (!bodyLines.isEmpty() && bodyLines.first().trimmed().isEmpty()) bodyLines.removeFirst();
    while (!bodyLines.isEmpty() && bodyLines.last().trimmed().isEmpty()) bodyLines.removeLast();
    return bodyLines.join('\n');
}

QString toggle_content(const QString& summary, const QString& body) {
    return body.isEmpty() ? summary : summary + QChar('\n') + body;
}

QString link_to_markdown(const QString& content) {
    const auto parts = content.split('|');
    const auto pageId = parts.value(0);
    const auto title = parts.value(1, QStringLiteral("Untitled"));
    return QStringLiteral("[%1](zinc://page/%2)").arg(title, pageId);
}

QString image_to_markdown(const QString& content) {
    QString src;
    int w = 0;
    int h = 0;

    const auto trimmed = content.trimmed();
    if (trimmed.startsWith('{')) {
        QJsonParseError err{};
        const auto doc = QJsonDocument::fromJson(trimmed.toUtf8(), &err);
        if (err.error == QJsonParseError::NoError && doc.isObject()) {
            const auto obj = doc.object();
            src = obj.value(QStringLiteral("src")).toString().trimmed();
            w = obj.value(QStringLiteral("w")).toInt(0);
            h = obj.value(QStringLiteral("h")).toInt(0);
        } else {
            src = trimmed;
        }
    } else {
        src = trimmed;
    }

    if (src.isEmpty()) {
        return QStringLiteral("![]()");
    }

    const bool needsAngle = src.contains(' ') || src.contains('(') || src.contains(')');
    QStringList meta;
    if (w > 0) meta << QStringLiteral("zinc-w=%1").arg(w);
    if (h > 0) meta << QStringLiteral("zinc-h=%1").arg(h);
    const QString title = meta.isEmpty() ? QString() : QStringLiteral(" \"%1\"").arg(meta.join(' '));
    if (needsAngle) {
        return QStringLiteral("![](<%1>%2)").arg(src, title);
    }
    return QStringLiteral("![](%1%2)").arg(src, title);
}

std::optional<QString> parse_image(const QString& line) {
    static const QRegularExpression re1(
        R"re(^!\[[^\]]*\]\(<([^>]+)>(?:\s+"([^"]*)")?\)\s*$)re");
    if (const auto m = re1.match(line); m.hasMatch()) {
        const auto src = m.captured(1).trimmed();
        const auto title = m.captured(2).trimmed();
        int w = 0;
        int h = 0;
        const auto parts = title.split(' ', Qt::SkipEmptyParts);
        for (const auto& part : parts) {
            if (part.startsWith(QStringLiteral("zinc-w="))) {
                w = part.mid(QStringLiteral("zinc-w=").size()).toInt();
            } else if (part.startsWith(QStringLiteral("zinc-h="))) {
                h = part.mid(QStringLiteral("zinc-h=").size()).toInt();
            }
        }
        const auto json = QJsonObject{
            {QStringLiteral("src"), src},
            {QStringLiteral("w"), w},
            {QStringLiteral("h"), h},
        };
        return QString::fromUtf8(QJsonDocument(json).toJson(QJsonDocument::Compact));
    }
    static const QRegularExpression re2(
        R"re(^!\[[^\]]*\]\(([^)]+?)(?:\s+"([^"]*)")?\)\s*$)re");
    if (const auto m = re2.match(line); m.hasMatch()) {
        const auto src = m.captured(1).trimmed();
        const auto title = m.captured(2).trimmed();
        int w = 0;
        int h = 0;
        const auto parts = title.split(' ', Qt::SkipEmptyParts);
        for (const auto& part : parts) {
            if (part.startsWith(QStringLiteral("zinc-w="))) {
                w = part.mid(QStringLiteral("zinc-w=").size()).toInt();
            } else if (part.startsWith(QStringLiteral("zinc-h="))) {
                h = part.mid(QStringLiteral("zinc-h=").size()).toInt();
            }
        }
        const auto json = QJsonObject{
            {QStringLiteral("src"), src},
            {QStringLiteral("w"), w},
            {QStringLiteral("h"), h},
        };
        return QString::fromUtf8(QJsonDocument(json).toJson(QJsonDocument::Compact));
    }
    return std::nullopt;
}

std::optional<QString> parse_columns(const QString& line) {
    static const QRegularExpression re(
        R"(^<!--\s*zinc-columns\s+v1\s+(.+?)\s*-->\s*$)");
    const auto m = re.match(line);
    if (!m.hasMatch()) return std::nullopt;
    const auto json = m.captured(1).trimmed();
    QJsonParseError err{};
    const auto doc = QJsonDocument::fromJson(json.toUtf8(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        return std::nullopt;
    }
    return json;
}

std::optional<QString> parse_table(const QString& line) {
    static const QRegularExpression re(
        R"(^<!--\s*zinc-table\s+v1\s+(.+?)\s*-->\s*$)");
    const auto match = re.match(line);
    if (!match.hasMatch()) return std::nullopt;

    QJsonParseError error{};
    const auto document = QJsonDocument::fromJson(match.captured(1).trimmed().toUtf8(), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        return std::nullopt;
    }
    const auto rows = document.object().value(QStringLiteral("rows"));
    if (!rows.isArray() || rows.toArray().isEmpty()) {
        return std::nullopt;
    }
    for (const auto& row : rows.toArray()) {
        if (!row.isArray() || row.toArray().isEmpty()) return std::nullopt;
    }
    return QString::fromUtf8(document.toJson(QJsonDocument::Compact));
}

QString default_table_json() {
    const QJsonArray emptyRow{QString(), QString(), QString()};
    const QJsonObject table{{QStringLiteral("rows"),
                             QJsonArray{emptyRow, emptyRow, emptyRow}}};
    return QString::fromUtf8(QJsonDocument(table).toJson(QJsonDocument::Compact));
}

QString default_kanban_json() {
    const QJsonObject board{
        {QStringLiteral("columns"),
         QJsonArray{
             QJsonObject{{QStringLiteral("title"), QStringLiteral("To Do")}, // i18n-ignore: serializer fallback; Markdown never depends on the UI language
                         {QStringLiteral("cards"), QJsonArray{QStringLiteral("Plan project")}}}, // i18n-ignore: serializer fallback; Markdown never depends on the UI language
             QJsonObject{{QStringLiteral("title"), QStringLiteral("Doing")},
                         {QStringLiteral("cards"), QJsonArray{}}},
             QJsonObject{{QStringLiteral("title"), QStringLiteral("Done")},
                         {QStringLiteral("cards"), QJsonArray{}}},
         }}};
    return QString::fromUtf8(QJsonDocument(board).toJson(QJsonDocument::Compact));
}

std::optional<QString> parse_kanban(const QString& line) {
    static const QRegularExpression re(
        R"(^<!--\s*zinc-kanban\s+v1\s+(.+?)\s*-->\s*$)");
    const auto m = re.match(line);
    if (!m.hasMatch()) return std::nullopt;
    const auto json = m.captured(1).trimmed();
    QJsonParseError err{};
    const auto doc = QJsonDocument::fromJson(json.toUtf8(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        return std::nullopt;
    }
    const auto obj = doc.object();
    if (!obj.value(QStringLiteral("columns")).isArray()) {
        return std::nullopt;
    }
    return QString::fromUtf8(doc.toJson(QJsonDocument::Compact));
}

// Recurring lists are stored as JSON ({title, columns, items: [{done, cells}]}) but written to
// Markdown as a marker comment carrying the non-tabular fields followed by a GFM table whose first
// column holds task checkboxes, so other Markdown renderers still show a readable list.
QString default_recurring_json() {
    const QJsonObject list{{QStringLiteral("columns"), QJsonArray{QStringLiteral("Item"), QStringLiteral("Qty")}},
                           {QStringLiteral("items"), QJsonArray{}}};
    return QString::fromUtf8(QJsonDocument(list).toJson(QJsonDocument::Compact));
}

QString escape_table_cell(QString text) {
    return text.replace(QLatin1Char('|'), QStringLiteral("\\|")).replace(QLatin1Char('\n'), QStringLiteral("<br>"));
}

QString unescape_table_cell(QString text) {
    return text.trimmed().replace(QStringLiteral("\\|"), QStringLiteral("|")).replace(QStringLiteral("<br>"), QStringLiteral("\n"));
}

QString table_row(const QStringList& cells) {
    return QStringLiteral("| ") + cells.join(QStringLiteral(" | ")) + QStringLiteral(" |");
}

QString recurring_to_markdown(const QString& content) {
    auto object = QJsonDocument::fromJson(content.trimmed().toUtf8()).object();
    if (object.isEmpty()) object = QJsonDocument::fromJson(default_recurring_json().toUtf8()).object();
    QStringList columns;
    for (const auto& column : object.value(QStringLiteral("columns")).toArray()) {
        columns << escape_table_cell(column.toString());
    }
    if (columns.isEmpty()) columns << QStringLiteral("Item");

    QStringList lines;
    lines << table_row(QStringList{QStringLiteral(" ")} + columns);
    QStringList delimiter{QStringLiteral(":-:")};
    for (qsizetype c = 0; c < columns.size(); ++c) delimiter << QStringLiteral("---");
    lines << table_row(delimiter);
    for (const auto& entry : object.value(QStringLiteral("items")).toArray()) {
        const auto item = entry.toObject();
        const auto cells = item.value(QStringLiteral("cells")).toArray();
        QStringList row{item.value(QStringLiteral("done")).toBool() ? QStringLiteral("[x]") : QStringLiteral("[ ]")};
        for (qsizetype c = 0; c < columns.size(); ++c) row << escape_table_cell(cells.at(c).toString());
        lines << table_row(row);
    }

    object.remove(QStringLiteral("columns"));
    object.remove(QStringLiteral("items"));
    const auto meta = QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
    lines.prepend(QStringLiteral("<!-- zinc-recurring v1 %1 -->").arg(meta));
    return lines.join('\n');
}

std::optional<QJsonObject> parse_recurring_marker(const QString& line) {
    static const QRegularExpression re(
        R"(^<!--\s*zinc-recurring\s+v1\s+(.+?)\s*-->\s*$)");
    const auto m = re.match(line);
    if (!m.hasMatch()) return std::nullopt;
    QJsonParseError err{};
    const auto doc = QJsonDocument::fromJson(m.captured(1).trimmed().toUtf8(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return std::nullopt;
    return doc.object();
}

bool is_table_row(const QString& line) {
    return line.trimmed().startsWith(QLatin1Char('|'));
}

// Splits a GFM table row on unescaped pipes, dropping the optional outer pipes.
QStringList split_table_row(const QString& line) {
    QString row = line.trimmed();
    if (row.startsWith(QLatin1Char('|'))) row.remove(0, 1);
    if (row.endsWith(QLatin1Char('|')) && !row.endsWith(QStringLiteral("\\|"))) row.chop(1);
    QStringList cells;
    QString cell;
    for (qsizetype k = 0; k < row.size(); ++k) {
        if (row.at(k) == QLatin1Char('\\') && k + 1 < row.size() && row.at(k + 1) == QLatin1Char('|')) {
            cell += QStringLiteral("\\|");
            ++k;
        } else if (row.at(k) == QLatin1Char('|')) {
            cells << unescape_table_cell(cell);
            cell.clear();
        } else {
            cell += row.at(k);
        }
    }
    cells << unescape_table_cell(cell);
    return cells;
}

bool is_table_delimiter_row(const QString& line) {
    static const QRegularExpression re(R"(^\|?\s*:?-+:?\s*(\|\s*:?-+:?\s*)*\|?$)");
    return re.match(line.trimmed()).hasMatch();
}

QString parse_recurring(QJsonObject meta, const QStringList& rows) {
    QJsonArray columns;
    qsizetype first = 0;
    if (!rows.isEmpty()) {
        const auto header = split_table_row(rows.first());
        for (qsizetype c = 1; c < header.size(); ++c) columns.append(header.at(c));
        first = rows.size() > 1 && is_table_delimiter_row(rows.at(1)) ? 2 : 1;
    }
    if (columns.isEmpty()) columns.append(QStringLiteral("Item"));

    QJsonArray items;
    for (qsizetype r = first; r < rows.size(); ++r) {
        const auto row = split_table_row(rows.at(r));
        QJsonArray cells;
        for (qsizetype c = 0; c < columns.size(); ++c) cells.append(row.value(c + 1));
        items.append(QJsonObject{{QStringLiteral("done"), row.value(0).compare(QStringLiteral("[x]"), Qt::CaseInsensitive) == 0},
                                 {QStringLiteral("cells"), cells}});
    }
    meta.insert(QStringLiteral("columns"), columns);
    meta.insert(QStringLiteral("items"), items);
    return QString::fromUtf8(QJsonDocument(meta).toJson(QJsonDocument::Compact));
}

// Calendars are stored as JSON ({view, year, month | start, mondayFirst, weekNumbers, crossPast,
// days: {"yyyy-MM-dd": [items]}}) but written to Markdown like mdcal: a marker comment carrying
// the settings, then one labelled GFM table per month (twelve for a year, a single row for a
// week) whose day cells list their items as "3<br>- Dentist". The tables hold the items, so
// edits made in other editors come back. Past days are crossed out in the app only, so the
// Markdown does not change from one day to the next.
struct CalendarSettings {
    QString view; // "month", "week" or "year"
    int year = 0;
    int month = 0;
    QDate start; // first day of a week view
    bool mondayFirst = false;
    bool weekNumbers = false;
    bool crossPast = false;
    bool journal = false;   // items come from the notes (Journal.hpp) instead of the tables
    bool pageScope = false; // a journal calendar showing only the pages under its own page
};

struct CalendarPeriod {
    QString label;
    QDate first;
    QDate last;
    QList<QList<QDate>> weeks; // seven consecutive days each
};

QDate week_start(const QDate& date, bool mondayFirst) {
    return date.addDays(-(mondayFirst ? date.dayOfWeek() - 1 : date.dayOfWeek() % 7));
}

CalendarSettings calendar_settings(const QJsonObject& object, const QDate& today) {
    CalendarSettings s;
    const auto view = object.value(QStringLiteral("view")).toString();
    s.view = view == QStringLiteral("week") || view == QStringLiteral("year") ? view : QStringLiteral("month");
    s.mondayFirst = object.value(QStringLiteral("mondayFirst")).toBool();
    s.weekNumbers = object.value(QStringLiteral("weekNumbers")).toBool();
    s.crossPast = object.value(QStringLiteral("crossPast")).toBool();
    s.journal = object.value(QStringLiteral("source")).toString() == QStringLiteral("journal");
    s.pageScope = s.journal && object.value(QStringLiteral("scope")).toString() == QStringLiteral("page");
    const int year = object.value(QStringLiteral("year")).toInt();
    s.year = year >= 1 && year <= 9999 ? year : today.year();
    const int month = object.value(QStringLiteral("month")).toInt();
    s.month = month >= 1 && month <= 12 ? month : today.month();
    s.start = QDate::fromString(object.value(QStringLiteral("start")).toString(), Qt::ISODate);
    if (!s.start.isValid()) s.start = week_start(today, s.mondayFirst);
    return s;
}

QJsonObject calendar_meta(const CalendarSettings& s) {
    QJsonObject meta{{QStringLiteral("view"), s.view}};
    if (s.view == QStringLiteral("week")) meta.insert(QStringLiteral("start"), s.start.toString(Qt::ISODate));
    else meta.insert(QStringLiteral("year"), s.year);
    if (s.view == QStringLiteral("month")) meta.insert(QStringLiteral("month"), s.month);
    if (s.mondayFirst) meta.insert(QStringLiteral("mondayFirst"), true);
    if (s.weekNumbers) meta.insert(QStringLiteral("weekNumbers"), true);
    if (s.crossPast) meta.insert(QStringLiteral("crossPast"), true);
    if (s.journal) meta.insert(QStringLiteral("source"), QStringLiteral("journal"));
    if (s.pageScope) meta.insert(QStringLiteral("scope"), QStringLiteral("page"));
    return meta;
}

CalendarPeriod month_period(int year, int month, bool mondayFirst) {
    const QDate first(year, month, 1);
    CalendarPeriod period{QStringLiteral("%1/%2").arg(year).arg(month), first, first.addDays(first.daysInMonth() - 1), {}};
    for (auto day = week_start(first, mondayFirst); day <= period.last; day = day.addDays(7)) {
        QList<QDate> week;
        for (int d = 0; d < 7; ++d) week << day.addDays(d);
        period.weeks << week;
    }
    return period;
}

QList<CalendarPeriod> calendar_periods(const CalendarSettings& s) {
    if (s.view == QStringLiteral("week")) {
        const auto last = s.start.addDays(6);
        QList<QDate> week;
        for (int d = 0; d < 7; ++d) week << s.start.addDays(d);
        const auto format = QStringLiteral("yyyy/MM/dd");
        return {CalendarPeriod{s.start.toString(format) + QStringLiteral(" - ") + last.toString(format), s.start, last, {week}}};
    }
    if (s.view == QStringLiteral("year")) {
        QList<CalendarPeriod> months;
        for (int m = 1; m <= 12; ++m) months << month_period(s.year, m, s.mondayFirst);
        return months;
    }
    return {month_period(s.year, s.month, s.mondayFirst)};
}

// ISO week of the week's Monday, whichever day the week starts on.
int calendar_week_number(const QList<QDate>& week, bool mondayFirst) {
    return week.at(mondayFirst ? 0 : 1).weekNumber();
}

QString calendar_cell(const QDate& date, const CalendarPeriod& period, const QJsonArray& items) {
    if (date < period.first || date > period.last) return {};
    QString cell = QString::number(date.day());
    for (const auto& item : items) {
        cell += QStringLiteral("<br>- ") + escape_table_cell(item.toString().simplified());
    }
    return cell;
}

QString calendar_to_markdown(const QString& content, const QDate& today) {
    const auto object = QJsonDocument::fromJson(content.trimmed().toUtf8()).object();
    const auto s = calendar_settings(object, today);
    const auto days = object.value(QStringLiteral("days")).toObject();
    // Stored data stays English (Qt day numbers: Monday is 1).
    static const QStringList dayNames{QStringLiteral("Mon"), QStringLiteral("Tue"), QStringLiteral("Wed"),
                                      QStringLiteral("Thu"), QStringLiteral("Fri"), QStringLiteral("Sat"),
                                      QStringLiteral("Sun")};
    const auto meta = QString::fromUtf8(QJsonDocument(calendar_meta(s)).toJson(QJsonDocument::Compact));
    QStringList lines{QStringLiteral("<!-- zinc-calendar v1 %1 -->").arg(meta)};
    const auto periods = calendar_periods(s);
    for (const auto& period : periods) {
        if (lines.size() > 1) lines << QString();
        lines << QStringLiteral("**%1**").arg(period.label) << QString();
        QStringList header;
        if (s.weekNumbers) header << QStringLiteral("Week");
        for (const auto& day : period.weeks.first()) header << dayNames.at(day.dayOfWeek() - 1);
        lines << table_row(header) << table_row(QStringList(header.size(), QStringLiteral(":-:")));
        for (const auto& week : period.weeks) {
            QStringList row;
            if (s.weekNumbers) row << QString::number(calendar_week_number(week, s.mondayFirst));
            for (const auto& day : week) {
                row << calendar_cell(day, period, days.value(day.toString(Qt::ISODate)).toArray());
            }
            lines << table_row(row);
        }
    }
    return lines.join('\n');
}

std::optional<QJsonObject> parse_calendar_marker(const QString& line) {
    static const QRegularExpression re(
        R"(^<!--\s*zinc-calendar\s+v1\s+(.+?)\s*-->\s*$)");
    const auto m = re.match(line);
    if (!m.hasMatch()) return std::nullopt;
    QJsonParseError err{};
    const auto doc = QJsonDocument::fromJson(m.captured(1).trimmed().toUtf8(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return std::nullopt;
    return doc.object();
}

bool is_calendar_label(const QString& line) {
    static const QRegularExpression re(R"(^\*\*[^*]+\*\*$)");
    return re.match(line.trimmed()).hasMatch();
}

struct CalendarExtent {
    QList<QStringList> tables;
    qsizetype lastLine = 0;
};

// The lines after a calendar marker that belong to it: up to `maxTables` tables, each right after
// the marker or after a "**label**" line. A table that follows only a blank line is not taken.
CalendarExtent calendar_extent(qsizetype markerLine, qsizetype count, qsizetype maxTables,
                               const std::function<QString(qsizetype)>& lineAt) {
    CalendarExtent extent{{}, markerLine};
    const auto blank = [&](qsizetype k) { return lineAt(k).trimmed().isEmpty(); };
    while (extent.tables.size() < maxTables) {
        qsizetype k = extent.lastLine + 1;
        qsizetype label = k;
        while (label < count && blank(label)) ++label;
        if (label < count && is_calendar_label(lineAt(label))) {
            k = label + 1;
            while (k < count && blank(k)) ++k;
        }
        if (k >= count || !is_table_row(lineAt(k))) break;
        QStringList rows;
        for (; k < count && is_table_row(lineAt(k)); ++k) rows << lineAt(k);
        extent.tables << rows;
        extent.lastLine = k - 1;
    }
    return extent;
}

qsizetype calendar_max_tables(const QJsonObject& meta) {
    return meta.value(QStringLiteral("view")).toString() == QStringLiteral("year") ? 12 : 1;
}

// A cell's items: its lines after the (optionally struck-out) day number, without list bullets.
QJsonArray calendar_cell_items(const QString& cell) {
    static const QRegularExpression dayNumber(R"(^(~~)?\d{1,2}(~~)?$)");
    static const QRegularExpression bullet(R"(^[-*+]\s+)");
    QJsonArray items;
    const auto parts = cell.split(QLatin1Char('\n'));
    for (qsizetype k = 0; k < parts.size(); ++k) {
        auto text = parts.at(k).trimmed();
        if (k == 0 && dayNumber.match(text).hasMatch()) continue;
        text.remove(bullet);
        if (!text.isEmpty()) items.append(text);
    }
    return items;
}

QString parse_calendar(const QJsonObject& meta, const QList<QStringList>& tables, const QDate& today) {
    const auto s = calendar_settings(meta, today);
    const auto periods = calendar_periods(s);
    const qsizetype offset = s.weekNumbers ? 1 : 0;
    QJsonObject days;
    for (qsizetype p = 0; p < std::min(tables.size(), periods.size()); ++p) {
        const auto& rows = tables.at(p);
        const auto& period = periods.at(p);
        const qsizetype first = rows.size() > 1 && is_table_delimiter_row(rows.at(1)) ? 2 : 1;
        for (qsizetype r = first; r < rows.size() && r - first < period.weeks.size(); ++r) {
            const auto cells = split_table_row(rows.at(r));
            const auto& week = period.weeks.at(r - first);
            for (qsizetype d = 0; d < week.size(); ++d) {
                if (week.at(d) < period.first || week.at(d) > period.last) continue;
                const auto items = calendar_cell_items(cells.value(d + offset));
                if (!items.isEmpty()) days.insert(week.at(d).toString(Qt::ISODate), items);
            }
        }
    }
    auto object = calendar_meta(s);
    object.insert(QStringLiteral("days"), days);
    return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
}

std::optional<QString> parse_chat(const QString& line) {
    static const QRegularExpression re(
        R"(^<!--\s*zinc-chat\s+v1\s+(.+?)\s*-->\s*$)");
    const auto m = re.match(line);
    if (!m.hasMatch()) return std::nullopt;
    const auto json = m.captured(1).trimmed();
    QJsonParseError err{};
    const auto doc = QJsonDocument::fromJson(json.toUtf8(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        return std::nullopt;
    }
    return QString::fromUtf8(doc.toJson(QJsonDocument::Compact));
}

bool is_bulleted_list_item(const QString& line) {
    static const QRegularExpression bulletRe(R"(^\s*-\s+(?!\[).+$)");
    return bulletRe.match(line).hasMatch();
}

} // namespace

MarkdownBlocks::MarkdownBlocks(QObject* parent)
    : QObject(parent) {
}

QString MarkdownBlocks::headerLine() {
    return QStringLiteral("<!-- zinc-blocks v1 -->");
}

bool MarkdownBlocks::isZincBlocksPayload(const QString& markdown) const {
    const auto lines = markdown.split('\n');
    for (const auto& line : lines) {
        const auto trimmed = line.trimmed();
        if (trimmed.isEmpty()) continue;
        return trimmed == headerLine();
    }
    return false;
}

QString MarkdownBlocks::serialize(const QVariantList& blocks) const {
    QStringList out;
    out << headerLine();

    auto emit_block = [&](const QString& s) {
        out << s;
        out << QString();
    };

    for (const auto& entry : blocks) {
        const auto block = entry.toMap();
        const auto type = block.value("blockType").toString();
        const auto content = block.value("content").toString();
        const auto depth = block.value("depth").toInt();
        const auto checked = block.value("checked").toBool();
        const auto collapsed = block.value("collapsed").toBool();
        const auto language = block.value("language").toString();
        const auto headingLevel = block.value("headingLevel").toInt();

        if (type == "heading") {
            const int level = std::clamp(headingLevel == 0 ? 1 : headingLevel, 1, 3);
            emit_block(QString(level, QChar('#')) + " " + content);
        } else if (type == "todo") {
            const auto indent = QString(depth * 2, QChar(' '));
            emit_block(indent + "- [" + (checked ? "x" : " ") + "] " + content);
        } else if (type == "image") {
            emit_block(image_to_markdown(content));
        } else if (type == "columns") {
            const auto json = content.trimmed().isEmpty()
                                  ? QStringLiteral(R"({"cols":["",""]})")
                                  : content.trimmed();
            emit_block(QStringLiteral("<!-- zinc-columns v1 %1 -->").arg(json));
        } else if (type == "table") {
            const auto json = content.trimmed().isEmpty() ? default_table_json() : content.trimmed();
            emit_block(QStringLiteral("<!-- zinc-table v1 %1 -->").arg(json));
        } else if (type == "kanban") {
            const auto json = content.trimmed().isEmpty() ? default_kanban_json() : content.trimmed();
            emit_block(QStringLiteral("<!-- zinc-kanban v1 %1 -->").arg(json));
        } else if (type == "recurring") {
            emit_block(recurring_to_markdown(content));
        } else if (type == "calendar") {
            emit_block(calendar_to_markdown(content, QDate::currentDate()));
        } else if (type == "chat") {
            const auto json = content.trimmed().isEmpty()
                                  ? QStringLiteral(R"({"prompt":"","response":"","status":""})")
                                  : content.trimmed();
            emit_block(QStringLiteral("<!-- zinc-chat v1 %1 -->").arg(json));
        } else if (type == "quote") {
            const auto lines = content.split('\n');
            QStringList quoted;
            quoted.reserve(lines.size());
            for (const auto& line : lines) {
                quoted << (QStringLiteral("> ") + line);
            }
            emit_block(quoted.join('\n'));
        } else if (type == "code") {
            emit_block(code_block_markdown(language, content));
        } else if (type == "divider") {
            emit_block(QStringLiteral("---"));
        } else if (type == "bulleted") {
            emit_block(trim_right_newlines(content));
        } else if (type == "toggle") {
            emit_block(toggle_to_markdown(content, collapsed));
        } else if (type == "link") {
            emit_block(link_to_markdown(content));
        } else {
            emit_block(content);
        }
    }

    while (!out.isEmpty() && out.last().isEmpty()) {
        out.removeLast();
    }
    return out.join('\n') + "\n";
}

QString MarkdownBlocks::serializeContent(const QVariantList& blocks) const {
    QStringList out;

    auto emit_block = [&](const QString& s) {
        out << s;
        out << QString();
    };

    for (const auto& entry : blocks) {
        const auto block = entry.toMap();
        const auto type = block.value("blockType").toString();
        const auto content = block.value("content").toString();
        const auto depth = block.value("depth").toInt();
        const auto checked = block.value("checked").toBool();
        const auto collapsed = block.value("collapsed").toBool();
        const auto language = block.value("language").toString();
        const auto headingLevel = block.value("headingLevel").toInt();

        if (type == "heading") {
            const int level = std::clamp(headingLevel == 0 ? 1 : headingLevel, 1, 3);
            emit_block(QString(level, QChar('#')) + " " + content);
        } else if (type == "todo") {
            const auto indent = QString(depth * 2, QChar(' '));
            emit_block(indent + "- [" + (checked ? "x" : " ") + "] " + content);
        } else if (type == "image") {
            emit_block(image_to_markdown(content));
        } else if (type == "columns") {
            const auto json = content.trimmed().isEmpty()
                                  ? QStringLiteral(R"({"cols":["",""]})")
                                  : content.trimmed();
            emit_block(QStringLiteral("<!-- zinc-columns v1 %1 -->").arg(json));
        } else if (type == "table") {
            const auto json = content.trimmed().isEmpty() ? default_table_json() : content.trimmed();
            emit_block(QStringLiteral("<!-- zinc-table v1 %1 -->").arg(json));
        } else if (type == "kanban") {
            const auto json = content.trimmed().isEmpty() ? default_kanban_json() : content.trimmed();
            emit_block(QStringLiteral("<!-- zinc-kanban v1 %1 -->").arg(json));
        } else if (type == "recurring") {
            emit_block(recurring_to_markdown(content));
        } else if (type == "calendar") {
            emit_block(calendar_to_markdown(content, QDate::currentDate()));
        } else if (type == "chat") {
            const auto json = content.trimmed().isEmpty()
                                  ? QStringLiteral(R"({"prompt":"","response":"","status":""})")
                                  : content.trimmed();
            emit_block(QStringLiteral("<!-- zinc-chat v1 %1 -->").arg(json));
        } else if (type == "quote") {
            const auto lines = content.split('\n');
            QStringList quoted;
            quoted.reserve(lines.size());
            for (const auto& line : lines) {
                quoted << (QStringLiteral("> ") + line);
            }
            emit_block(quoted.join('\n'));
        } else if (type == "code") {
            emit_block(code_block_markdown(language, content));
        } else if (type == "divider") {
            emit_block(QStringLiteral("---"));
        } else if (type == "bulleted") {
            emit_block(trim_right_newlines(content));
        } else if (type == "toggle") {
            emit_block(toggle_to_markdown(content, collapsed));
        } else if (type == "link") {
            emit_block(link_to_markdown(content));
        } else {
            emit_block(content);
        }
    }

    while (!out.isEmpty() && out.last().isEmpty()) {
        out.removeLast();
    }
    return out.join('\n') + "\n";
}

QVariantList MarkdownBlocks::parse(const QString& markdown) const {
    QStringList lines = markdown.split('\n');
    while (!lines.isEmpty() && lines.last().isEmpty()) {
        lines.removeLast();
    }

    int start = 0;
    for (; start < lines.size(); ++start) {
        if (!lines[start].trimmed().isEmpty()) break;
    }
    if (start < lines.size() && lines[start].trimmed() == headerLine()) {
        ++start;
    }

    QVariantList blocks;

    auto emit_paragraph = [&](QStringList& buffer) {
        if (buffer.isEmpty()) return;
        blocks.append(make_block("paragraph", buffer.join('\n')));
        buffer.clear();
    };

    QStringList paragraph;
    for (int i = start; i < lines.size(); ++i) {	
        const auto line = lines[i];
        const auto trimmed = line.trimmed();

        if (is_bulleted_list_item(line)) {
            emit_paragraph(paragraph);

            QStringList listLines;
            listLines << line;
            const int baseIndent = line.indexOf('-');
            for (++i; i < lines.size(); ++i) {
                const auto next = lines[i];
                if (next.trimmed().isEmpty()) {
                    --i;
                    break;
                }
                if (is_bulleted_list_item(next)) {
                    listLines << next;
                    continue;
                }
                // Continuation line: indented beyond the bullet level.
                const int nonSpace = next.indexOf(QRegularExpression("\\S"));
                if (nonSpace >= 0 && nonSpace > baseIndent) {
                    listLines << next;
                    continue;
                }
                --i;
                break;
            }
            blocks.append(make_block("bulleted", listLines.join('\n')));
            continue;
        }

        if (auto cols = parse_columns(line)) {
            emit_paragraph(paragraph);
            blocks.append(make_block("columns", *cols));
            continue;
        }

        if (auto table = parse_table(line)) {
            emit_paragraph(paragraph);
            blocks.append(make_block("table", *table));
            continue;
        }

        if (auto kanban = parse_kanban(line)) {
            emit_paragraph(paragraph);
            blocks.append(make_block("kanban", *kanban));
            continue;
        }

        if (auto meta = parse_recurring_marker(line)) {
            emit_paragraph(paragraph);
            QStringList rows;
            while (i + 1 < lines.size() && is_table_row(lines[i + 1])) rows << lines[++i];
            blocks.append(make_block("recurring", parse_recurring(*meta, rows)));
            continue;
        }

        if (auto meta = parse_calendar_marker(line)) {
            emit_paragraph(paragraph);
            const auto extent = calendar_extent(i, lines.size(), calendar_max_tables(*meta),
                                                [&](qsizetype k) { return lines.at(k); });
            blocks.append(make_block("calendar", parse_calendar(*meta, extent.tables, QDate::currentDate())));
            i = extent.lastLine;
            continue;
        }

        if (auto chat = parse_chat(line)) {
            emit_paragraph(paragraph);
            blocks.append(make_block("chat", *chat));
            continue;
        }

        if (auto image = parse_image(line)) {
            emit_paragraph(paragraph);
            blocks.append(make_block("image", *image));
            continue;
        }

        if (trimmed.startsWith("```")) {
            emit_paragraph(paragraph);

            const auto fenceLength = leading_backtick_run(trimmed);
            const auto language = trimmed.mid(fenceLength).trimmed();
            QStringList code;
            for (++i; i < lines.size(); ++i) {
                if (closes_fence(lines[i].trimmed(), fenceLength)) {
                    break;
                }
                code << lines[i];
            }
            blocks.append(make_block("code", code.join('\n'), 0, false, false, language));
            continue;
        }

        if (trimmed.startsWith("<details")) {
            emit_paragraph(paragraph);

            if (const auto open = details_open_re().match(trimmed); open.hasMatch()) {
                const int close = details_close_index(lines, i + 1, [&](int k) { return lines[k].trimmed(); });
                if (close >= 0) {
                    const auto body = details_body(lines.mid(i + 1, close - i - 1));
                    blocks.append(make_block("toggle", toggle_content(open.captured(2), body), 0, false,
                                             open.captured(1).isEmpty()));
                    i = close;
                    continue;
                }
            }

            static const QRegularExpression detailsRe(
                R"(^<details(\s+open)?>\s*<summary>(.*)</summary>\s*</details>\s*$)");
            const auto m = detailsRe.match(trimmed);
            if (m.hasMatch()) {
                const bool open = !m.captured(1).isEmpty();
                const auto summary = m.captured(2);
                blocks.append(make_block("toggle", summary, 0, false, !open));
                continue;
            }
        }

        if (trimmed == "---") {
            emit_paragraph(paragraph);
            blocks.append(make_block("divider", QString()));
            continue;
        }

        static const QRegularExpression headingRe(R"(^(#{1,3})\s+(.*)$)");
        if (auto m = headingRe.match(trimmed); m.hasMatch()) {
            emit_paragraph(paragraph);
            const int level = m.captured(1).size();
            blocks.append(make_block("heading", m.captured(2), 0, false, false, {}, level));
            continue;
        }

        static const QRegularExpression todoRe(R"(^(\s*)-\s+\[([ xX])\]\s+(.*)$)");
        if (auto m = todoRe.match(line); m.hasMatch()) {
            emit_paragraph(paragraph);
            const auto spaces = m.captured(1).size();
            const int depth = spaces / 2;
            const bool checked = m.captured(2).trimmed().toLower() == "x";
            blocks.append(make_block("todo", m.captured(3), depth, checked));
            continue;
        }

        if (trimmed.startsWith(">")) {
            emit_paragraph(paragraph);
            QStringList quoted;
            for (; i < lines.size(); ++i) {
                const auto t = lines[i].trimmed();
                if (!t.startsWith(">")) {
                    --i;
                    break;
                }
                auto q = t.mid(1);
                if (q.startsWith(' ')) q = q.mid(1);
                quoted << q;
            }
            blocks.append(make_block("quote", quoted.join('\n')));
            continue;
        }

        if (trimmed.isEmpty()) {
            emit_paragraph(paragraph);
            continue;
        }

        paragraph << line;
    }

    emit_paragraph(paragraph);
    return blocks;
}

QVariantList MarkdownBlocks::parseWithSpans(const QString& markdown) const {
    struct Line {
        int start = 0;
        int end = 0; // exclusive, includes newline if present
        QString view;
        QString trimmed;
    };

    QVector<Line> lines;
    lines.reserve(markdown.size() / 20);

    int pos = 0;
    while (pos <= markdown.size()) {
        const int lineStart = pos;
        int lineEnd = markdown.indexOf('\n', pos);
        bool hasNewline = true;
        if (lineEnd < 0) {
            lineEnd = markdown.size();
            hasNewline = false;
        }
        const int lineEndWithNewline = hasNewline ? (lineEnd + 1) : lineEnd;
        const QString lineText = markdown.mid(lineStart, lineEnd - lineStart);
        lines.push_back(Line{
            .start = lineStart,
            .end = lineEndWithNewline,
            .view = lineText,
            .trimmed = lineText.trimmed(),
        });
        if (!hasNewline) break;
        pos = lineEndWithNewline;
    }

    int i = 0;
    while (i < lines.size() && lines[i].trimmed.isEmpty()) ++i;
    if (i < lines.size() && lines[i].trimmed == headerLine()) {
        ++i;
        while (i < lines.size() && lines[i].trimmed.isEmpty()) ++i;
    }

    QVariantList out;
    auto addBlock = [&](const QVariantMap& block, int startOffset, int endOffset) {
        QVariantMap entry = block;
        entry["start"] = startOffset;
        entry["end"] = endOffset;
        entry["raw"] = markdown.mid(startOffset, endOffset - startOffset);
        out.append(entry);
    };

    auto makeParagraph = [&](int startLine, int endLineInclusive) {
        QStringList parts;
        parts.reserve(endLineInclusive - startLine + 1);
        for (int k = startLine; k <= endLineInclusive; ++k) {
            parts << lines[k].view;
        }
        return parts.join('\n');
    };

    while (i < lines.size()) {
        while (i < lines.size() && lines[i].trimmed.isEmpty()) ++i;
        if (i >= lines.size()) break;

        const int blockStartLine = i;
        const int blockStartOffset = lines[i].start;
        const auto trimmed = lines[i].trimmed;

        if (auto cols = parse_columns(lines[i].view)) {
            addBlock(make_block("columns", *cols), blockStartOffset, lines[i].end);
            i = i + 1;
            continue;
        }

        if (auto table = parse_table(lines[i].view)) {
            addBlock(make_block("table", *table), blockStartOffset, lines[i].end);
            i = i + 1;
            continue;
        }

        if (auto kanban = parse_kanban(lines[i].view)) {
            addBlock(make_block("kanban", *kanban), blockStartOffset, lines[i].end);
            i = i + 1;
            continue;
        }

        if (auto meta = parse_recurring_marker(lines[i].view)) {
            QStringList rows;
            int j = i + 1;
            for (; j < lines.size() && is_table_row(lines[j].view); ++j) rows << lines[j].view;
            addBlock(make_block("recurring", parse_recurring(*meta, rows)), blockStartOffset, lines[j - 1].end);
            i = j;
            continue;
        }

        if (auto meta = parse_calendar_marker(lines[i].view)) {
            const auto extent = calendar_extent(i, lines.size(), calendar_max_tables(*meta),
                                                [&](qsizetype k) { return lines[k].view; });
            addBlock(make_block("calendar", parse_calendar(*meta, extent.tables, QDate::currentDate())),
                     blockStartOffset, lines[extent.lastLine].end);
            i = extent.lastLine + 1;
            continue;
        }

        if (auto chat = parse_chat(lines[i].view)) {
            addBlock(make_block("chat", *chat), blockStartOffset, lines[i].end);
            i = i + 1;
            continue;
        }

        if (auto image = parse_image(lines[i].view)) {
            addBlock(make_block("image", *image), blockStartOffset, lines[i].end);
            i = i + 1;
            continue;
        }

        if (trimmed.startsWith("```")) {
            const auto fenceLength = leading_backtick_run(trimmed);
            const auto language = trimmed.mid(fenceLength).trimmed();
            QStringList code;
            int j = i + 1;
            for (; j < lines.size(); ++j) {
                if (closes_fence(lines[j].trimmed, fenceLength)) {
                    break;
                }
                code << lines[j].view;
            }
            const int endLine = (j < lines.size()) ? j : (lines.size() - 1);
            const int blockEndOffset = lines[endLine].end;
            addBlock(make_block("code", code.join('\n'), 0, false, false, language),
                     blockStartOffset, blockEndOffset);
            i = endLine + 1;
            continue;
        }

        if (const auto open = details_open_re().match(trimmed); open.hasMatch()) {
            const int close = details_close_index(lines, i + 1, [&](int k) { return lines[k].trimmed; });
            if (close >= 0) {
                QStringList bodyLines;
                for (int k = i + 1; k < close; ++k) bodyLines << lines[k].view;
                addBlock(make_block("toggle", toggle_content(open.captured(2), details_body(bodyLines)), 0,
                                    false, open.captured(1).isEmpty()),
                         blockStartOffset, lines[close].end);
                i = close + 1;
                continue;
            }
        }

        static const QRegularExpression detailsRe(
            R"(^<details(\s+open)?>\s*<summary>(.*)</summary>\s*</details>\s*$)");
        if (auto m = detailsRe.match(trimmed); m.hasMatch()) {
            const bool open = !m.captured(1).isEmpty();
            addBlock(make_block("toggle", m.captured(2), 0, false, !open),
                     blockStartOffset, lines[i].end);
            i = i + 1;
            continue;
        }

        if (trimmed == "---") {
            addBlock(make_block("divider", QString()), blockStartOffset, lines[i].end);
            i = i + 1;
            continue;
        }

        static const QRegularExpression headingRe(R"(^(#{1,3})\s+(.*)$)");
        if (auto m = headingRe.match(trimmed); m.hasMatch()) {
            const int level = m.captured(1).size();
            addBlock(make_block("heading", m.captured(2), 0, false, false, {}, level),
                     blockStartOffset, lines[i].end);
            i = i + 1;
            continue;
        }

        static const QRegularExpression todoRe(R"(^(\s*)-\s+\[([ xX])\]\s+(.*)$)");
        if (auto m = todoRe.match(lines[i].view); m.hasMatch()) {
            const int spaces = m.captured(1).size();
            const int depth = spaces / 2;
            const bool checked = m.captured(2).trimmed().toLower() == "x";
            addBlock(make_block("todo", m.captured(3), depth, checked),
                     blockStartOffset, lines[i].end);
            i = i + 1;
            continue;
        }

        if (is_bulleted_list_item(lines[i].view)) {
            QStringList listLines;
            listLines << lines[i].view;
            const int baseIndent = lines[i].view.indexOf('-');
            int j = i + 1;
            for (; j < lines.size(); ++j) {
                if (lines[j].trimmed.isEmpty()) break;
                if (is_bulleted_list_item(lines[j].view)) {
                    listLines << lines[j].view;
                    continue;
                }
                const int nonSpace = lines[j].view.indexOf(QRegularExpression("\\S"));
                if (nonSpace >= 0 && nonSpace > baseIndent) {
                    listLines << lines[j].view;
                    continue;
                }
                break;
            }
            const int endLine = j - 1;
            addBlock(make_block("bulleted", listLines.join('\n')),
                     blockStartOffset, lines[endLine].end);
            i = j;
            continue;
        }

        if (trimmed.startsWith(">")) {
            QStringList quoted;
            int j = i;
            for (; j < lines.size(); ++j) {
                const auto t = lines[j].trimmed;
                if (!t.startsWith(">")) break;
                auto q = t.mid(1);
                if (q.startsWith(' ')) q = q.mid(1);
                quoted << q;
            }
            const int endLine = j - 1;
            addBlock(make_block("quote", quoted.join('\n')),
                     blockStartOffset, lines[endLine].end);
            i = j;
            continue;
        }

        // A paragraph ends where parse() would start another block, not only at a blank line.
        const auto startsBlock = [&](const Line& line) {
            static const QRegularExpression headingStart(R"(^(#{1,3})\s+(.*)$)");
            static const QRegularExpression todoStart(R"(^(\s*)-\s+\[([ xX])\]\s+(.*)$)");
            return is_bulleted_list_item(line.view) || parse_columns(line.view) || parse_table(line.view)
                || parse_kanban(line.view) || parse_recurring_marker(line.view) || parse_calendar_marker(line.view) || parse_chat(line.view) || parse_image(line.view)
                || line.trimmed.startsWith("```") || line.trimmed.startsWith("<details") || line.trimmed == "---"
                || headingStart.match(line.trimmed).hasMatch() || todoStart.match(line.view).hasMatch()
                || line.trimmed.startsWith(">");
        };
        int j = i + 1;
        for (; j < lines.size(); ++j) {
            if (lines[j].trimmed.isEmpty() || startsBlock(lines[j])) break;
        }
        const int endLine = j - 1;
        addBlock(make_block("paragraph", makeParagraph(blockStartLine, endLine)),
                 blockStartOffset, lines[endLine].end);
        i = j;
    }

    return out;
}


namespace {
QVariantMap blockIdentity(QVariantMap block) {
    block.remove(QStringLiteral("start"));
    block.remove(QStringLiteral("end"));
    block.remove(QStringLiteral("raw"));
    return block;
}

// Pairs of (original index, edited index) for blocks the edit left unchanged, in order.
QVector<QPair<int, int>> unchangedBlocks(const QVector<QVariantMap>& a, const QVector<QVariantMap>& b) {
    QVector<QPair<int, int>> pairs;
    int prefix = 0;
    while (prefix < a.size() && prefix < b.size() && a[prefix] == b[prefix]) ++prefix;
    int suffix = 0;
    while (suffix < a.size() - prefix && suffix < b.size() - prefix
           && a[a.size() - 1 - suffix] == b[b.size() - 1 - suffix]) ++suffix;
    for (int k = 0; k < prefix; ++k) pairs.append({k, k});
    const int n = int(a.size()) - prefix - suffix;
    const int m = int(b.size()) - prefix - suffix;
    // Longest common subsequence of the changed middle; bounded so huge rewrites stay cheap.
    if (n > 0 && m > 0 && qint64(n) * m <= 4'000'000) {
        QVector<int> table((n + 1) * (m + 1), 0);
        const auto at = [&](int i, int j) -> int& { return table[i * (m + 1) + j]; };
        for (int i = n - 1; i >= 0; --i)
            for (int j = m - 1; j >= 0; --j)
                at(i, j) = a[prefix + i] == b[prefix + j] ? at(i + 1, j + 1) + 1 : std::max(at(i + 1, j), at(i, j + 1));
        for (int i = 0, j = 0; i < n && j < m;) {
            if (a[prefix + i] == b[prefix + j]) { pairs.append({prefix + i, prefix + j}); ++i; ++j; }
            else if (at(i + 1, j) >= at(i, j + 1)) ++i;
            else ++j;
        }
    }
    for (int k = suffix; k > 0; --k) pairs.append({int(a.size()) - k, int(b.size()) - k});
    return pairs;
}
} // namespace

QString MarkdownBlocks::mergePreservingSource(const QString& original, const QString& edited) const {
    const auto spansA = parseWithSpans(original);
    const auto spansB = parseWithSpans(edited);
    if (spansA.isEmpty() || spansB.isEmpty()) return edited;
    QVector<QVariantMap> a, b;
    for (const auto& v : spansA) a.append(blockIdentity(v.toMap()));
    for (const auto& v : spansB) b.append(blockIdentity(v.toMap()));
    QVector<int> matchOf(b.size(), -1);
    for (const auto& [i, j] : unchangedBlocks(a, b)) matchOf[j] = i;

    const auto span = [](const QVariantList& spans, int k) {
        const auto m = spans[k].toMap();
        return QPair<int, int>{m.value(QStringLiteral("start")).toInt(), m.value(QStringLiteral("end")).toInt()};
    };
    const auto slice = [](const QString& text, int from, int to) { return text.mid(from, to - from); };
    QString out;
    const int last = int(b.size()) - 1;
    out += matchOf[0] == 0 ? slice(original, 0, span(spansA, 0).first) : slice(edited, 0, span(spansB, 0).first);
    for (int j = 0; j <= last; ++j) {
        const int i = matchOf[j];
        out += i >= 0 ? slice(original, span(spansA, i).first, span(spansA, i).second)
                      : slice(edited, span(spansB, j).first, span(spansB, j).second);
        if (j == last) break;
        // Keep the original separator only between blocks that were adjacent and unchanged on both sides.
        const bool adjacent = i >= 0 && matchOf[j + 1] == i + 1;
        out += adjacent ? slice(original, span(spansA, i).second, span(spansA, i + 1).first)
                        : slice(edited, span(spansB, j).second, span(spansB, j + 1).first);
    }
    const int lastA = matchOf[last];
    out += lastA == int(a.size()) - 1 ? original.mid(span(spansA, lastA).second) : edited.mid(span(spansB, last).second);
    // Never let reuse change meaning: the merged text must parse to exactly the edited blocks.
    return parse(out) == parse(edited) ? out : edited;
}

} // namespace zinc::ui
