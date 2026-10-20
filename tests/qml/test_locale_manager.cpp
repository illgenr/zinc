#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QFile>
#include <QLocale>
#include <QSettings>
#include <QSignalSpy>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QTest>
#include <memory>

#include "ui/LocaleManager.hpp"
#include "ui/qml_types.hpp"

using zinc::ui::LocaleManager;
using zinc::ui::resolveLanguage;

namespace {

const QStringList kAvailable{QStringLiteral("en"), QStringLiteral("ja")};

// Tests run in English; restore that whatever a test switched to.
struct RestoreEnglish {
    ~RestoreEnglish() { QLocale::setDefault(QLocale(QLocale::English, QLocale::UnitedStates)); }
};

QString formatErrors(const QList<QQmlError>& errors) {
    QStringList lines;
    for (const auto& error : errors) lines.append(error.toString());
    return lines.join('\n');
}

} // namespace

TEST_CASE("resolveLanguage: system preference follows the OS UI languages", "[i18n][locale]") {
    CHECK(resolveLanguage(QStringLiteral("system"), {QStringLiteral("ja-JP"), QStringLiteral("en-US")}, kAvailable)
          == QStringLiteral("ja"));
    CHECK(resolveLanguage(QStringLiteral("system"), {QStringLiteral("ja_JP")}, kAvailable) == QStringLiteral("ja"));
    CHECK(resolveLanguage(QStringLiteral("system"), {QStringLiteral("fr-FR"), QStringLiteral("ja")}, kAvailable)
          == QStringLiteral("ja"));
    CHECK(resolveLanguage(QStringLiteral("system"), {QStringLiteral("fr-FR")}, kAvailable) == QStringLiteral("en"));
    CHECK(resolveLanguage(QStringLiteral("system"), {}, kAvailable) == QStringLiteral("en"));
    CHECK(resolveLanguage(QString(), {QStringLiteral("ja-JP")}, kAvailable) == QStringLiteral("ja"));
}

TEST_CASE("resolveLanguage: explicit preference overrides the OS", "[i18n][locale]") {
    CHECK(resolveLanguage(QStringLiteral("en"), {QStringLiteral("ja-JP")}, kAvailable) == QStringLiteral("en"));
    CHECK(resolveLanguage(QStringLiteral("ja"), {QStringLiteral("en-US")}, kAvailable) == QStringLiteral("ja"));
    CHECK(resolveLanguage(QStringLiteral("JA-jp"), {QStringLiteral("en-US")}, kAvailable) == QStringLiteral("ja"));
}

TEST_CASE("resolveLanguage: unknown preference falls back like system", "[i18n][locale]") {
    CHECK(resolveLanguage(QStringLiteral("xx"), {QStringLiteral("en-US")}, kAvailable) == QStringLiteral("en"));
    CHECK(resolveLanguage(QStringLiteral("fr"), {QStringLiteral("fr-FR")}, kAvailable) == QStringLiteral("en"));
    CHECK(resolveLanguage(QStringLiteral("xx"), {QStringLiteral("ja-JP")}, kAvailable) == QStringLiteral("ja"));
}

TEST_CASE("Translations are embedded for every shipped language", "[i18n][locale]") {
    for (const auto& code : LocaleManager::translatedLanguages()) {
        INFO(code.toStdString());
        CHECK(QFile::exists(QStringLiteral(":/i18n/zinc_%1.qm").arg(code)));
    }
    CHECK(LocaleManager::translatedLanguages().contains(QStringLiteral("en")));
    CHECK(LocaleManager::translatedLanguages().contains(QStringLiteral("ja")));
}

TEST_CASE("LocaleManager lists languages by native name", "[i18n][locale]") {
    LocaleManager manager;
    QStringList codes;
    QStringList names;
    for (const auto& entry : manager.availableLanguages()) {
        const auto map = entry.toMap();
        codes.append(map.value(QStringLiteral("code")).toString());
        names.append(map.value(QStringLiteral("name")).toString());
    }
    CHECK(codes == QStringList{QStringLiteral("en"), QStringLiteral("ja")});
    CHECK(names == QStringList{QStringLiteral("English"), QString::fromUtf8("日本語")});
}

TEST_CASE("LocaleManager switches language, default locale and Qt translations", "[i18n][locale]") {
    RestoreEnglish restore;
    LocaleManager manager;
    manager.setSystemUiLanguages({QStringLiteral("en-US")});
    QSignalSpy changed(&manager, &LocaleManager::languageChanged);

    manager.setLanguage(QStringLiteral("en"));
    CHECK(manager.language() == QStringLiteral("en"));
    const auto afterEnglish = changed.count();

    manager.setLanguage(QStringLiteral("ja"));
    CHECK(manager.preference() == QStringLiteral("ja"));
    CHECK(manager.language() == QStringLiteral("ja"));
    CHECK(changed.count() == afterEnglish + 1);
    CHECK(QLocale().language() == QLocale::Japanese);
    // Qt's own catalogs come with the app translator, so standard buttons are translated.
    CHECK(QCoreApplication::translate("QPlatformTheme", "Cancel") != QStringLiteral("Cancel"));

    manager.setLanguage(QStringLiteral("ja"));
    CHECK(changed.count() == afterEnglish + 1);

    manager.setLanguage(QStringLiteral("system"));
    CHECK(manager.preference() == QStringLiteral("system"));
    CHECK(manager.language() == QStringLiteral("en"));
    CHECK(QCoreApplication::translate("QPlatformTheme", "Cancel") == QStringLiteral("Cancel"));
}

TEST_CASE("LocaleManager removes its translators when destroyed", "[i18n][locale]") {
    RestoreEnglish restore;
    {
        LocaleManager manager;
        manager.setLanguage(QStringLiteral("ja"));
        REQUIRE(QCoreApplication::translate("QPlatformTheme", "Cancel") != QStringLiteral("Cancel"));
    }
    CHECK(QCoreApplication::translate("QPlatformTheme", "Cancel") == QStringLiteral("Cancel"));
}

TEST_CASE("LocaleManager persists the preference only when asked to", "[i18n][locale]") {
    RestoreEnglish restore;
    const auto key = QStringLiteral("General/uiLanguage");
    QSettings().remove(key);

    {
        LocaleManager transient;
        transient.setLanguage(QStringLiteral("ja"));
        CHECK_FALSE(QSettings().contains(key));
    }
    {
        LocaleManager persistent;
        persistent.setPersistent(true);
        persistent.setLanguage(QStringLiteral("ja"));
        CHECK(QSettings().value(key).toString() == QStringLiteral("ja"));
    }
    {
        LocaleManager restored;
        restored.setSystemUiLanguages({QStringLiteral("en-US")});
        restored.loadPreference();
        CHECK(restored.preference() == QStringLiteral("ja"));
        CHECK(restored.language() == QStringLiteral("ja"));
    }
    QSettings().remove(key);
    LocaleManager fresh;
    fresh.loadPreference();
    CHECK(fresh.preference() == QStringLiteral("system"));
}

TEST_CASE("Test harness runs in English", "[i18n][locale]") {
    CHECK(LocaleManager::instance().language() == QStringLiteral("en"));
    CHECK(QLocale().language() == QLocale::English);
}

TEST_CASE("QML: Language setting calls LocaleManager", "[qml][i18n][settings]") {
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
            width: 500; height: 900
            GeneralSettingsPage { anchors.fill: parent }
            readonly property string mirrored: GeneralPreferences.uiLanguage
        }
    )", QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/LanguageSettingHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* combo = root->findChild<QObject*>(QStringLiteral("languageCombo"));
    REQUIRE(combo);
    REQUIRE(combo->property("count").toInt() == 3);
    CHECK(combo->property("currentValue").toString() == manager.preference());

    const auto selectValue = [&](const QString& value) {
        int index = -1;
        REQUIRE(QMetaObject::invokeMethod(combo, "indexOfValue", Q_RETURN_ARG(int, index), Q_ARG(QVariant, value)));
        REQUIRE(index >= 0);
        combo->setProperty("currentIndex", index);
        REQUIRE(QMetaObject::invokeMethod(combo, "activated", Q_ARG(int, index)));
    };

    selectValue(QStringLiteral("ja"));
    CHECK(manager.preference() == QStringLiteral("ja"));
    CHECK(manager.language() == QStringLiteral("ja"));
    CHECK(root->property("mirrored").toString() == QStringLiteral("ja"));

    selectValue(QStringLiteral("en"));
    CHECK(manager.preference() == QStringLiteral("en"));
    CHECK(manager.language() == QStringLiteral("en"));
    CHECK(root->property("mirrored").toString() == QStringLiteral("en"));
}
