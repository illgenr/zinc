#pragma once

#include <QDateTime>
#include <QLocale>
#include <QString>

namespace zinc::ui {

/**
 * Format for UI timestamps that need seconds, such as page history versions: the locale's short
 * date and short time, with seconds added after the minutes using the locale's time separator.
 */
QString timestampWithSecondsFormat(const QLocale& locale);

// Formats `dateTime` with timestampWithSecondsFormat(); the default QLocale follows the UI language.
QString formatTimestamp(const QDateTime& dateTime, const QLocale& locale = QLocale());

} // namespace zinc::ui
