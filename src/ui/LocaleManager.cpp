#include "ui/LocaleManager.hpp"

#include "ui/LocaleFormat.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QLibraryInfo>
#include <QLocale>
#include <QLoggingCategory>
#include <QSettings>
#include <QTranslator>
#include <QVariantMap>

namespace zinc::ui {

namespace {

Q_LOGGING_CATEGORY(zincLocaleLog, "zinc.locale")

const auto kSourceLanguage = QStringLiteral("en");
const auto kSystem = QStringLiteral("system");
const auto kSettingsKey = QStringLiteral("General/uiLanguage");

QString normalizeCode(const QString& code) {
    return code.trimmed().toLower().replace(QLatin1Char('_'), QLatin1Char('-'));
}

// The available code matching `code` on its full tag, else on its primary subtag; empty if none.
QString matchLanguage(const QString& code, const QStringList& available) {
    const auto normalized = normalizeCode(code);
    if (normalized.isEmpty()) return {};
    const auto primary = normalized.section(QLatin1Char('-'), 0, 0);
    for (const auto& tag : {normalized, primary}) {
        for (const auto& candidate : available) {
            if (normalizeCode(candidate) == tag) return candidate;
        }
    }
    return {};
}

bool isSystemPreference(const QString& preference) {
    const auto normalized = normalizeCode(preference);
    return normalized.isEmpty() || normalized == kSystem;
}

QString nativeLanguageName(const QString& code) {
    if (code == QStringLiteral("en")) return QStringLiteral("English");
    if (code == QStringLiteral("ja")) return QString::fromUtf8("日本語");
    if (code == QStringLiteral("en_XA")) return QStringLiteral("Pseudo (en-XA)"); // i18n-ignore: development-only pseudo-locale (L6.1)
    return QLocale(code).nativeLanguageName();
}

// Qt's catalogs for `language`: the ones embedded under :/i18n/qt (CMakeLists.txt), else the
// `qt_<language>` meta catalog in Qt's translations folder.
std::vector<std::unique_ptr<QTranslator>> loadQtTranslators(const QString& language) {
    std::vector<std::unique_ptr<QTranslator>> translators;
    for (const auto& catalog : {QStringLiteral("qtbase"), QStringLiteral("qtdeclarative")}) {
        auto translator = std::make_unique<QTranslator>();
        if (translator->load(QStringLiteral(":/i18n/qt/%1_%2.qm").arg(catalog, language))) {
            translators.push_back(std::move(translator));
        }
    }
    if (!translators.empty()) return translators;
    auto translator = std::make_unique<QTranslator>();
    if (translator->load(QStringLiteral("qt_%1").arg(language), QLibraryInfo::path(QLibraryInfo::TranslationsPath))) {
        translators.push_back(std::move(translator));
    }
    return translators;
}

} // namespace

QString resolveLanguage(const QString& preference, const QStringList& uiLanguages, const QStringList& available) {
    if (!isSystemPreference(preference)) {
        if (const auto match = matchLanguage(preference, available); !match.isEmpty()) return match;
    }
    for (const auto& language : uiLanguages) {
        if (const auto match = matchLanguage(language, available); !match.isEmpty()) return match;
    }
    return kSourceLanguage;
}

QString startupLanguagePreference(const QString& override, const QString& stored) {
    const auto trimmed = override.trimmed();
    return trimmed.isEmpty() ? stored : trimmed;
}

LocaleManager::LocaleManager(QObject* parent)
    : QObject(parent)
    , m_preference(kSystem)
    , m_language(kSourceLanguage)
    , m_systemUiLanguages(QLocale::system().uiLanguages()) {}

LocaleManager::~LocaleManager() {
    removeTranslators();
}

LocaleManager& LocaleManager::instance() {
    static LocaleManager manager;
    return manager;
}

QStringList LocaleManager::translatedLanguages() {
    QStringList languages{kSourceLanguage};
    const auto files = QDir(QStringLiteral(":/i18n")).entryList({QStringLiteral("zinc_*.qm")}, QDir::Files, QDir::Name);
    for (const auto& file : files) {
        const auto code = file.mid(5, file.size() - 8);
        if (!languages.contains(code)) languages.append(code);
    }
    return languages;
}

QVariantList LocaleManager::availableLanguages() const {
    QVariantList languages;
    for (const auto& code : translatedLanguages()) {
        languages.append(QVariantMap{{QStringLiteral("code"), code}, {QStringLiteral("name"), nativeLanguageName(code)}});
    }
    return languages;
}

void LocaleManager::setSystemUiLanguages(const QStringList& languages) {
    m_systemUiLanguages = languages;
}

void LocaleManager::loadPreference() {
    apply(startupLanguagePreference(qEnvironmentVariable("ZINC_UI_LANGUAGE"), QSettings().value(kSettingsKey, kSystem).toString()));
}

void LocaleManager::setLanguage(const QString& preference) {
    apply(preference);
    if (m_persistent) QSettings().setValue(kSettingsKey, m_preference);
}

QString LocaleManager::formatTimestamp(double msecsSinceEpoch) const {
    return zinc::ui::formatTimestamp(QDateTime::fromMSecsSinceEpoch(qint64(msecsSinceEpoch)));
}

void LocaleManager::apply(const QString& preference) {
    const auto normalized = isSystemPreference(preference) ? kSystem : normalizeCode(preference);
    const auto language = resolveLanguage(normalized, m_systemUiLanguages, translatedLanguages());
    if (m_applied && normalized == m_preference && language == m_language) return;

    const bool languageChanging = !m_applied || language != m_language;
    m_applied = true;
    m_preference = normalized;
    m_language = language;

    if (languageChanging) {
        removeTranslators();
        auto appTranslator = std::make_unique<QTranslator>();
        if (appTranslator->load(QStringLiteral(":/i18n/zinc_%1.qm").arg(language))) {
            QCoreApplication::installTranslator(appTranslator.get());
            m_appTranslator = std::move(appTranslator);
        } else {
            qCDebug(zincLocaleLog) << "No app translation for" << language;
        }
        if (language != kSourceLanguage) {
            m_qtTranslators = loadQtTranslators(language);
            for (const auto& translator : m_qtTranslators) QCoreApplication::installTranslator(translator.get());
            if (m_qtTranslators.empty()) qCWarning(zincLocaleLog) << "Qt translations not found for" << language;
        }
    }
    qCInfo(zincLocaleLog) << "UI language" << m_language << "preference" << m_preference;
    // An explicit choice formats like that language; "system" keeps the OS formats.
    QLocale::setDefault(m_preference == kSystem ? QLocale::system() : QLocale(language));
    emit languageChanged();
}

void LocaleManager::removeTranslators() {
    // instance() outlives the application object, which drops its translators itself.
    if (QCoreApplication::instance()) {
        if (m_appTranslator) QCoreApplication::removeTranslator(m_appTranslator.get());
        for (const auto& translator : m_qtTranslators) QCoreApplication::removeTranslator(translator.get());
    }
    m_appTranslator.reset();
    m_qtTranslators.clear();
}

} // namespace zinc::ui
