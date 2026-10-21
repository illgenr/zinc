#include <catch2/catch_test_macros.hpp>

#include <QDateTime>
#include <QFile>
#include <QLocale>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QUrl>
#include <memory>

#include "ui/LocaleFormat.hpp"
#include "ui/LocaleManager.hpp"
#include "ui/qml_types.hpp"

using zinc::ui::formatTimestamp;
using zinc::ui::LocaleManager;
using zinc::ui::timestampWithSecondsFormat;

namespace {

struct RestoreEnglish {
    ~RestoreEnglish() {
        LocaleManager::instance().setLanguage(QStringLiteral("en"));
        QLocale::setDefault(QLocale(QLocale::English, QLocale::UnitedStates));
    }
};

const QDateTime kSample(QDate(2026, 3, 7), QTime(14, 5, 9));
// CLDR puts a narrow no-break space (U+202F) before the English AM/PM marker.

} // namespace

TEST_CASE("timestampWithSecondsFormat adds seconds to the locale's short time", "[i18n][locale-format]") {
    CHECK(timestampWithSecondsFormat(QLocale(QLocale::English, QLocale::UnitedStates)) == QStringLiteral("M/d/yy h:mm:ss\u202FAp"));
    CHECK(timestampWithSecondsFormat(QLocale(QLocale::Japanese, QLocale::Japan)) == QStringLiteral("yyyy/MM/dd H:mm:ss"));
    CHECK(timestampWithSecondsFormat(QLocale(QLocale::German, QLocale::Germany)) == QStringLiteral("dd.MM.yy HH:mm:ss"));
    // The seconds take the separator the locale puts before the minutes.
    CHECK(timestampWithSecondsFormat(QLocale(QLocale::Finnish, QLocale::Finland)) == QStringLiteral("d.M.yyyy H.mm.ss"));
}

TEST_CASE("formatTimestamp formats history times in the given or default locale", "[i18n][locale-format]") {
    RestoreEnglish restore;
    CHECK(formatTimestamp(kSample, QLocale(QLocale::English, QLocale::UnitedStates)) == QStringLiteral("3/7/26 2:05:09\u202FPM"));
    CHECK(formatTimestamp(kSample, QLocale(QLocale::Japanese, QLocale::Japan)) == QStringLiteral("2026/03/07 14:05:09"));

    auto& manager = LocaleManager::instance();
    manager.setLanguage(QStringLiteral("ja"));
    CHECK(manager.formatTimestamp(double(kSample.toMSecsSinceEpoch())) == QStringLiteral("2026/03/07 14:05:09"));
    manager.setLanguage(QStringLiteral("en"));
    CHECK(manager.formatTimestamp(double(kSample.toMSecsSinceEpoch())) == QStringLiteral("3/7/26 2:05:09\u202FPM"));
}

TEST_CASE("QML: date picker follows the UI locale for weekdays and the month title", "[qml][i18n][date-picker]") {
    RestoreEnglish restore;
    zinc::ui::registerQmlTypes();
    auto& manager = LocaleManager::instance();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            width: 480; height: 800; visible: true
            DatePickerPopup { objectName: "picker"; selectedDate: new Date(2026, 2, 7) }
        }
    )", QUrl(QStringLiteral("qrc:/qt/qml/zinc/DatePickerLocaleTest.qml")));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    auto* picker = host->findChild<QObject*>(QStringLiteral("picker"));
    REQUIRE(picker);
    REQUIRE(QMetaObject::invokeMethod(picker, "open"));
    auto* weekdays = host->findChild<QQuickItem*>(QStringLiteral("datePickerDayOfWeekRow"));
    auto* grid = host->findChild<QQuickItem*>(QStringLiteral("datePickerMonthGrid"));
    REQUIRE(weekdays);
    REQUIRE(grid);
    const auto localeName = [](QObject* item) { return item->property("locale").value<QLocale>().name(); };

    CHECK(picker->property("monthTitle").toString() == QStringLiteral("March 2026"));
    CHECK(localeName(weekdays) == QStringLiteral("en_US"));

    manager.setLanguage(QStringLiteral("ja"));
    engine.retranslate();
    CHECK(picker->property("monthTitle").toString() == QStringLiteral("2026年3月"));
    CHECK(localeName(weekdays) == QStringLiteral("ja_JP"));
    CHECK(localeName(grid) == QStringLiteral("ja_JP"));
    CHECK(weekdays->property("locale").value<QLocale>().firstDayOfWeek() == Qt::Sunday);

    manager.setLanguage(QStringLiteral("en"));
    engine.retranslate();
    CHECK(picker->property("monthTitle").toString() == QStringLiteral("March 2026"));
    CHECK(localeName(grid) == QStringLiteral("en_US"));
}

TEST_CASE("QML: page history shows version times in the UI locale", "[qml][i18n][history]") {
    const auto readAll = [](const QString& path) {
        QFile file(path);
        REQUIRE(file.open(QIODevice::ReadOnly));
        return QString::fromUtf8(file.readAll());
    };
    const auto view = readAll(QStringLiteral(":/qt/qml/zinc/qml/components/PageHistoryView.qml"));
    CHECK(view.contains(QStringLiteral("LocaleManager.formatTimestamp(Number(modelData.recordedAt))")));
    CHECK_FALSE(view.contains(QStringLiteral("\"MMM d, yyyy hh:mm:ss\"")));
}
