#include "ui/Journal.hpp"

#include "ui/MarkdownBlocks.hpp"
#include "ui/TemplateMacros.hpp"

#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QRegularExpression>
#include <QUuid>
#include <QVariantMap>
#include <algorithm>
#include <functional>

namespace zinc::ui::journal {

namespace {

// Namespace for journal page ids (QUuid::createUuidV5). Never change it: synced ids depend on it.
const QUuid kPageIdNamespace(QStringLiteral("{6f1d3c52-2b8e-4f7a-9c41-0d5e8a7b3f10}"));

Period macro_period(const QString& name) {
    static const QStringList day{QStringLiteral("date"), QStringLiteral("yesterday"), QStringLiteral("tomorrow"),
                                 QStringLiteral("dddd"), QStringLiteral("ddd"), QStringLiteral("dd"),
                                 QStringLiteral("datetime")};
    static const QStringList week{QStringLiteral("ww"), QStringLiteral("w")};
    static const QStringList month{QStringLiteral("mmmm"), QStringLiteral("mmm"), QStringLiteral("mm")};
    static const QStringList year{QStringLiteral("yyyy"), QStringLiteral("yy"), QStringLiteral("wyear")};
    if (day.contains(name)) return Period::Day;
    if (week.contains(name)) return Period::Week;
    if (month.contains(name)) return Period::Month;
    if (year.contains(name)) return Period::Year;
    return Period::None;
}

// The finest period named by the segment's macros.
Period segment_period(const QString& segment) {
    const auto names = templateMacroNames();
    Period finest = Period::None;
    for (qsizetype i = 0; i < segment.size(); ++i) {
        if (segment.at(i) != QLatin1Char('%')) continue;
        const auto rest = QStringView(segment).mid(i + 1);
        const auto name = std::find_if(names.cbegin(), names.cend(),
                                       [&](const QString& n) { return rest.startsWith(n); });
        if (name == names.cend()) continue;
        finest = std::max(finest, macro_period(*name));
        i += name->size();
    }
    return finest;
}

QStringList pattern_segments(const QString& pattern) {
    QStringList segments;
    for (const auto& part : pattern.split(QLatin1Char('/'))) {
        if (!part.trimmed().isEmpty()) segments << part.trimmed();
    }
    return segments;
}

QJsonObject period_calendar(Period period, const QDate& date) {
    if (period == Period::Week) {
        return {{QStringLiteral("view"), QStringLiteral("week")},
                {QStringLiteral("start"), date.addDays(1 - date.dayOfWeek()).toString(Qt::ISODate)},
                {QStringLiteral("mondayFirst"), true}};
    }
    if (period == Period::Month) {
        return {{QStringLiteral("view"), QStringLiteral("month")},
                {QStringLiteral("year"), date.year()},
                {QStringLiteral("month"), date.month()}};
    }
    return {{QStringLiteral("view"), QStringLiteral("year")}, {QStringLiteral("year"), date.year()}};
}

const PageNode* find_page(const QList<PageNode>& pages, const std::function<bool(const PageNode&)>& matches) {
    const auto it = std::find_if(pages.cbegin(), pages.cend(), matches);
    return it == pages.cend() ? nullptr : &*it;
}

QString join_continuation(const QString& previous, const QString& line) {
    return previous.isEmpty() ? line : previous + QLatin1Char(' ') + line;
}

} // namespace

QString defaultPathPattern() {
    return QStringLiteral("Journal/%wyear/%wyear Week %w/%date"); // i18n-ignore: stored page titles stay English
}

QList<PathSegment> dailyPath(const QString& pattern, const QDate& date) {
    auto segments = pattern_segments(pattern);
    if (segments.isEmpty()) segments = pattern_segments(defaultPathPattern());
    if (segment_period(segments.last()) != Period::Day) segments << QStringLiteral("%date");

    TemplateMacroContext context;
    context.now = QDateTime(date, QTime(0, 0));
    context.locale = QLocale(QLocale::English, QLocale::UnitedStates);

    QList<PathSegment> path;
    for (qsizetype i = 0; i < segments.size(); ++i) {
        const auto title = expandTemplateMacros(segments.at(i), context).simplified();
        if (title.isEmpty()) continue;
        const bool last = i == segments.size() - 1;
        path << PathSegment{title, last ? Period::Day : segment_period(segments.at(i))};
    }
    return path;
}

QString stablePageId(const QString& parentKey, const QString& title) {
    return QUuid::createUuidV5(kPageIdNamespace, parentKey + QLatin1Char('/') + title)
        .toString(QUuid::WithoutBraces);
}

QString rootParentKey(const QString& notebookId) {
    return QStringLiteral("notebook:") + notebookId;
}

QStringList resolvePath(const QList<PageNode>& pages, const QList<PathSegment>& path,
                        const QString& preferredNotebookId) {
    QStringList ids;
    QString parentId;
    for (qsizetype i = 0; i < path.size(); ++i) {
        const auto& title = path.at(i).title;
        const PageNode* found = nullptr;
        if (i == 0) {
            const auto isRoot = [&](const PageNode& p) { return p.parentId.isEmpty() && p.title == title; };
            const auto stableId = stablePageId(rootParentKey(preferredNotebookId), title);
            found = find_page(pages, [&](const PageNode& p) { return isRoot(p) && p.notebookId == preferredNotebookId; });
            if (!found) found = find_page(pages, [&](const PageNode& p) { return p.id == stableId; });
            if (!found) found = find_page(pages, isRoot);
        } else if (!parentId.isEmpty()) {
            const auto stableId = stablePageId(parentId, title);
            found = find_page(pages, [&](const PageNode& p) { return p.parentId == parentId && p.title == title; });
            if (!found) found = find_page(pages, [&](const PageNode& p) { return p.id == stableId; });
        }
        parentId = found ? found->id : QString();
        ids << parentId;
    }
    return ids;
}

QString periodPageMarkdown(Period period, const QDate& date) {
    if (period == Period::None || period == Period::Day) return {};
    auto calendar = period_calendar(period, date);
    calendar.insert(QStringLiteral("source"), QStringLiteral("journal"));
    const QVariantMap block{
        {QStringLiteral("blockType"), QStringLiteral("calendar")},
        {QStringLiteral("content"), QString::fromUtf8(QJsonDocument(calendar).toJson(QJsonDocument::Compact))},
    };
    return MarkdownBlocks().serializeContent({block});
}

QList<Entry> textEntries(const QVariantList& blocks) {
    static const QStringList textTypes{QStringLiteral("paragraph"), QStringLiteral("heading"),
                                       QStringLiteral("quote"), QStringLiteral("toggle")};
    static const QRegularExpression bullet(R"(^(\s*)[-*+]\s+(.*)$)");
    QList<Entry> entries;
    for (qsizetype b = 0; b < blocks.size(); ++b) {
        const auto block = blocks.at(b).toMap();
        const auto type = block.value(QStringLiteral("blockType")).toString();
        const auto content = block.value(QStringLiteral("content")).toString();
        const int index = static_cast<int>(b);
        if (type == QStringLiteral("todo")) {
            entries << Entry{index, EntryKind::Todo, block.value(QStringLiteral("depth")).toInt(),
                             block.value(QStringLiteral("checked")).toBool(), content.simplified()};
            continue;
        }
        const bool list = type == QStringLiteral("bulleted");
        if (!list && !textTypes.contains(type)) continue;
        bool inItem = false;
        for (const auto& line : content.split(QLatin1Char('\n'))) {
            const auto m = bullet.match(line);
            if (list && m.hasMatch()) {
                entries << Entry{index, EntryKind::Bullet, static_cast<int>(m.captured(1).size() / 2), false,
                                 m.captured(2).simplified()};
                inItem = true;
            } else if (list && inItem && !line.trimmed().isEmpty()) {
                entries.last().text = join_continuation(entries.last().text, line.simplified());
            } else if (!line.trimmed().isEmpty()) {
                entries << Entry{index, EntryKind::Text, 0, false, line.simplified()};
            }
        }
    }
    return entries;
}

QList<DateReference> dateReferences(const QList<Entry>& entries) {
    static const QRegularExpression link(
        R"(\[[^\]]*\]\(zinc://date/(\d{4}-\d{2}-\d{2})(?:T(\d{2}:\d{2})(?::\d{2})?)?\))");
    static const QRegularExpression bare(R"(\b(\d{4}-\d{2}-\d{2})(?:[ T](\d{2}:\d{2})(?::\d{2})?)?\b)");
    QList<DateReference> refs;
    for (const auto& entry : entries) {
        struct Found { qsizetype at; QDate date; QString time; };
        QList<Found> found;
        QString rest = entry.text;
        const auto take = [&](const QRegularExpression& re) {
            auto it = re.globalMatch(rest);
            QList<QRegularExpressionMatch> matches;
            while (it.hasNext()) matches << it.next();
            for (const auto& m : matches) {
                const auto date = QDate::fromString(m.captured(1), Qt::ISODate);
                if (date.isValid()) found << Found{m.capturedStart(), date, m.captured(2)};
                // Same-length blanks keep the other matches' positions.
                rest.replace(m.capturedStart(), m.capturedLength(), QString(m.capturedLength(), QLatin1Char(' ')));
            }
        };
        take(link);
        take(bare);
        if (found.isEmpty()) continue;
        std::sort(found.begin(), found.end(), [](const Found& a, const Found& b) { return a.at < b.at; });
        const auto text = plainText(rest).simplified();
        QList<QDate> seen;
        for (const auto& f : found) {
            if (seen.contains(f.date)) continue;
            seen << f.date;
            refs << DateReference{f.date, entry, f.time.isEmpty() ? text : (f.time + QLatin1Char(' ') + text).trimmed()};
        }
    }
    return refs;
}

QString plainText(const QString& markdown) {
    static const QRegularExpression escaped(R"(\\([\\`*_{}\[\]()#+\-.!~|<>]))");
    static const QRegularExpression image(R"(!\[[^\]]*\]\([^)]*\))");
    static const QRegularExpression link(R"(\[([^\]]*)\]\([^)]*\))");
    static const QRegularExpression tag(R"(<[^>]+>)");
    static const QRegularExpression strong(R"(\*\*|__|~~|`)");
    static const QRegularExpression emphasis(R"((?<![\w*_])[*_](\S(?:.*?\S)?)[*_](?![\w*_]))");
    // Escaped characters are parked in the private use area while the markup is removed.
    QString text;
    QString parked;
    auto it = escaped.globalMatch(markdown);
    qsizetype last = 0;
    while (it.hasNext()) {
        const auto m = it.next();
        text += QStringView(markdown).mid(last, m.capturedStart() - last);
        text += QChar(char16_t(0xE000 + parked.size()));
        parked += m.captured(1);
        last = m.capturedEnd();
    }
    text += QStringView(markdown).mid(last);
    text.remove(image);
    text.replace(link, QStringLiteral("\\1"));
    text.remove(tag);
    text.remove(strong);
    text.replace(emphasis, QStringLiteral("\\1"));
    for (qsizetype i = 0; i < parked.size(); ++i) text.replace(QChar(char16_t(0xE000 + i)), parked.at(i));
    return text;
}

QString appendItem(const QString& markdown, const QString& text) {
    static const QRegularExpression bulletLine(R"(^\s*-\s)");
    const auto item = text.simplified();
    if (item.isEmpty()) return markdown;
    auto body = markdown;
    while (!body.isEmpty() && body.back().isSpace()) body.chop(1);
    if (body.isEmpty()) return QStringLiteral("- ") + item + QLatin1Char('\n');
    const auto lastLine = body.mid(body.lastIndexOf(QLatin1Char('\n')) + 1);
    const auto separator = bulletLine.match(lastLine).hasMatch() ? QStringLiteral("\n") : QStringLiteral("\n\n");
    return body + separator + QStringLiteral("- ") + item + QLatin1Char('\n');
}

} // namespace zinc::ui::journal
