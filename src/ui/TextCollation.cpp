#include "ui/TextCollation.hpp"

#include <QCollator>
#include <QLocale>
#include <optional>

namespace zinc::ui {

int compareUiText(QStringView a, QStringView b) {
    // Building a collator is costly next to a comparison, and sorts call this many times.
    thread_local std::optional<QCollator> collator;
    const QLocale locale;
    if (!collator || collator->locale() != locale) collator.emplace(locale);
    return collator->compare(a, b);
}

} // namespace zinc::ui
