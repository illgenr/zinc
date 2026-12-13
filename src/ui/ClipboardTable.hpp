#pragma once

#include <QList>
#include <QString>
#include <QStringList>

#include <optional>

namespace zinc::ui::clipboard_table {

enum class HtmlTableKind {
    None,
    MultiCell,
    SingleCell,
};

struct HtmlTableResult {
    HtmlTableKind kind = HtmlTableKind::None;
    QList<QStringList> rows;
};

HtmlTableResult parse_html_table(const QString& html);

std::optional<QList<QStringList>> parse_tsv_table(const QString& text,
                                                  bool allowSmallSingleRow = false);

QString table_rows_to_json(const QList<QStringList>& rows);

QString format_tsv_table(const QList<QStringList>& rows);

QString format_html_table(const QList<QStringList>& rows);

} // namespace zinc::ui::clipboard_table
