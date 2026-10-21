#pragma once

#include <QDateTime>
#include <QLocale>
#include <QString>
#include <QStringList>

namespace zinc::ui {

// Values available to %macros when a page is instantiated from a template.
struct TemplateMacroContext {
    QDateTime now = QDateTime::currentDateTime();
    // Month and weekday names (%mmmm, %dddd, ...) use this locale. The default QLocale follows the
    // UI language (LocaleManager). %date, %datetime, %yesterday and %tomorrow are ISO in every locale.
    QLocale locale;
    QString title;
    QString parentTitle;
    QString notebookName;
    QString userName;
};

// Macro names (without the leading %) recognized by expandTemplateMacros, longest first.
QStringList templateMacroNames();

// Replaces %macros in plain text; unknown macros are left untouched and %% yields a literal %.
QString expandTemplateMacros(const QString& text, const TemplateMacroContext& context);

// Expands macros inside every string of a JSON document; returns the input unchanged if it is not JSON.
QString expandTemplateMacrosInJson(const QString& json, const TemplateMacroContext& context);

// Expands page Markdown, treating embedded zinc block payloads (tables, kanban, ...) as JSON.
QString expandTemplateMacrosInMarkdown(const QString& markdown, const TemplateMacroContext& context);

// Expands one stored block's content according to its block type.
QString expandTemplateMacrosInBlock(const QString& blockType, const QString& content,
                                    const TemplateMacroContext& context);

} // namespace zinc::ui
