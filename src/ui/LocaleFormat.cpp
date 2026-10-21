#include "ui/LocaleFormat.hpp"

#include <QRegularExpression>

namespace zinc::ui {

namespace {

QString withSeconds(const QString& timeFormat) {
    if (timeFormat.contains(QLatin1Char('s'))) return timeFormat;
    // "h:mm" -> "h:mm:ss", "H.mm" -> "H.mm.ss"; a format without a separator gets ':'.
    static const QRegularExpression minutes(QStringLiteral(R"(([^A-Za-z']?)mm)"));
    const auto match = minutes.match(timeFormat);
    if (!match.hasMatch()) return timeFormat;
    const auto separator = match.captured(1).isEmpty() ? QStringLiteral(":") : match.captured(1);
    return QString(timeFormat).insert(match.capturedEnd(0), separator + QStringLiteral("ss"));
}

} // namespace

QString timestampWithSecondsFormat(const QLocale& locale) {
    return locale.dateFormat(QLocale::ShortFormat) + QLatin1Char(' ') + withSeconds(locale.timeFormat(QLocale::ShortFormat));
}

QString formatTimestamp(const QDateTime& dateTime, const QLocale& locale) {
    return locale.toString(dateTime, timestampWithSecondsFormat(locale));
}

} // namespace zinc::ui
