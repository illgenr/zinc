#pragma once

#include <QStringView>

namespace zinc::ui {

/**
 * Compares display text (titles, names) in the collation of the default QLocale, which
 * LocaleManager sets to the UI language. Returns <0, 0 or >0.
 *
 * Unlike QString::localeAwareCompare, this follows QLocale::setDefault on every backend Qt
 * provides: ICU (Linux), Windows and macOS. Qt for Android has no ICU, so there both compare
 * by code point.
 */
int compareUiText(QStringView a, QStringView b);

} // namespace zinc::ui
