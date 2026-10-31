#include "ui/TemplateMacros.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <algorithm>
#include <functional>
#include <utility>
#include <vector>

namespace zinc::ui {

namespace {

using MacroValue = std::function<QString(const TemplateMacroContext&)>;

QString format_now(const TemplateMacroContext& context, const QString& format) {
    return context.locale.toString(context.now, format);
}

QString iso_date(const QDate& date) {
    return date.toString(Qt::ISODate);
}

const std::vector<std::pair<QString, MacroValue>>& macro_table() {
    static const auto table = [] {
        std::vector<std::pair<QString, MacroValue>> macros{
            {QStringLiteral("%"), [](const auto&) { return QStringLiteral("%"); }},
            {QStringLiteral("datetime"), [](const auto& c) { return format_now(c, QStringLiteral("yyyy-MM-dd HH:mm")); }},
            {QStringLiteral("date"), [](const auto& c) { return iso_date(c.now.date()); }},
            {QStringLiteral("time"), [](const auto& c) { return format_now(c, QStringLiteral("HH:mm")); }},
            {QStringLiteral("yesterday"), [](const auto& c) { return iso_date(c.now.date().addDays(-1)); }},
            {QStringLiteral("tomorrow"), [](const auto& c) { return iso_date(c.now.date().addDays(1)); }},
            {QStringLiteral("yyyy"), [](const auto& c) { return format_now(c, QStringLiteral("yyyy")); }},
            {QStringLiteral("yy"), [](const auto& c) { return format_now(c, QStringLiteral("yy")); }},
            {QStringLiteral("mmmm"), [](const auto& c) { return format_now(c, QStringLiteral("MMMM")); }},
            {QStringLiteral("mmm"), [](const auto& c) { return format_now(c, QStringLiteral("MMM")); }},
            {QStringLiteral("mm"), [](const auto& c) { return format_now(c, QStringLiteral("MM")); }},
            {QStringLiteral("dddd"), [](const auto& c) { return format_now(c, QStringLiteral("dddd")); }},
            {QStringLiteral("ddd"), [](const auto& c) { return format_now(c, QStringLiteral("ddd")); }},
            {QStringLiteral("dd"), [](const auto& c) { return format_now(c, QStringLiteral("dd")); }},
            {QStringLiteral("hh"), [](const auto& c) { return format_now(c, QStringLiteral("HH")); }},
            {QStringLiteral("mi"), [](const auto& c) { return format_now(c, QStringLiteral("mm")); }},
            {QStringLiteral("ss"), [](const auto& c) { return format_now(c, QStringLiteral("ss")); }},
            {QStringLiteral("ww"), [](const auto& c) {
                 return QStringLiteral("%1").arg(c.now.date().weekNumber(), 2, 10, QLatin1Char('0'));
             }},
            {QStringLiteral("w"), [](const auto& c) { return QString::number(c.now.date().weekNumber()); }},
            // The year the ISO week belongs to: 2025-12-30 is in week 1 of 2026.
            {QStringLiteral("wyear"), [](const auto& c) {
                 int year = 0;
                 c.now.date().weekNumber(&year);
                 return QString::number(year);
             }},
            {QStringLiteral("title"), [](const auto& c) { return c.title; }},
            {QStringLiteral("parent"), [](const auto& c) { return c.parentTitle; }},
            {QStringLiteral("notebook"), [](const auto& c) { return c.notebookName; }},
            {QStringLiteral("user"), [](const auto& c) { return c.userName; }},
        };
        // Longest names first so %yyyy wins over %yy and %datetime over %date.
        std::stable_sort(macros.begin(), macros.end(), [](const auto& a, const auto& b) {
            return a.first.size() > b.first.size();
        });
        return macros;
    }();
    return table;
}

QJsonValue expand_json_value(const QJsonValue& value, const TemplateMacroContext& context) {
    if (value.isString()) return expandTemplateMacros(value.toString(), context);
    if (value.isArray()) {
        QJsonArray expanded;
        for (const auto& item : value.toArray()) expanded.append(expand_json_value(item, context));
        return expanded;
    }
    if (value.isObject()) {
        const auto object = value.toObject();
        QJsonObject expanded;
        for (auto it = object.begin(); it != object.end(); ++it) {
            expanded.insert(it.key(), expand_json_value(it.value(), context));
        }
        return expanded;
    }
    return value;
}

bool is_json_block_type(const QString& blockType) {
    static const QStringList types{QStringLiteral("table"), QStringLiteral("kanban"), QStringLiteral("recurring"), QStringLiteral("calendar"),
                                   QStringLiteral("columns"), QStringLiteral("chat")};
    return types.contains(blockType);
}

} // namespace

QStringList templateMacroNames() {
    QStringList names;
    for (const auto& [name, value] : macro_table()) names.append(name);
    return names;
}

namespace {

QString expand_macros(const QString& text, const TemplateMacroContext& context,
                      const std::function<QString(QString)>& transform) {
    if (!text.contains(QLatin1Char('%'))) return text;
    const auto& macros = macro_table();
    QString result;
    result.reserve(text.size());
    qsizetype i = 0;
    while (i < text.size()) {
        if (text.at(i) != QLatin1Char('%')) {
            result.append(text.at(i++));
            continue;
        }
        const auto rest = QStringView(text).mid(i + 1);
        const auto match = std::find_if(macros.begin(), macros.end(), [&](const auto& macro) {
            return rest.startsWith(macro.first);
        });
        if (match == macros.end()) {
            result.append(text.at(i++));
            continue;
        }
        result.append(transform(match->second(context)));
        i += 1 + match->first.size();
    }
    return result;
}

} // namespace

QString expandTemplateMacros(const QString& text, const TemplateMacroContext& context) {
    return expand_macros(text, context, [](QString value) { return value; });
}

QString expandTemplateMacrosInJson(const QString& json, const TemplateMacroContext& context) {
    if (!json.contains(QLatin1Char('%'))) return json;
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(json.toUtf8(), &error);
    if (error.error != QJsonParseError::NoError) return json;
    const auto root = document.isArray() ? QJsonValue(document.array()) : QJsonValue(document.object());
    const auto expanded = expand_json_value(root, context);
    const auto out = expanded.isArray() ? QJsonDocument(expanded.toArray()) : QJsonDocument(expanded.toObject());
    return QString::fromUtf8(out.toJson(QJsonDocument::Compact));
}

QString expandTemplateMacrosInMarkdown(const QString& markdown, const TemplateMacroContext& context) {
    if (!markdown.contains(QLatin1Char('%'))) return markdown;
    static const QRegularExpression payload_line(
        QStringLiteral(R"(^(\s*<!--\s*zinc-[a-z]+\s+v\d+\s+)(.+?)(\s*-->\s*)$)"));
    auto lines = markdown.split(QLatin1Char('\n'));
    for (auto& line : lines) {
        const auto match = payload_line.match(line);
        // In table rows (e.g. recurring lists) a macro value must not split the cell it lands in.
        line = match.hasMatch()
            ? match.captured(1) + expandTemplateMacrosInJson(match.captured(2), context) + match.captured(3)
            : line.trimmed().startsWith(QLatin1Char('|'))
                ? expand_macros(line, context, [](QString value) { return value.replace(QLatin1Char('|'), QStringLiteral("\\|")); })
                : expandTemplateMacros(line, context);
    }
    return lines.join(QLatin1Char('\n'));
}

QString expandTemplateMacrosInBlock(const QString& blockType, const QString& content,
                                    const TemplateMacroContext& context) {
    return is_json_block_type(blockType) ? expandTemplateMacrosInJson(content, context)
                                         : expandTemplateMacros(content, context);
}

} // namespace zinc::ui
