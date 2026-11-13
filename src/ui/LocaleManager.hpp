#pragma once

#include <QObject>
#include <QStringList>
#include <QVariantList>
#include <memory>
#include <vector>

class QTranslator;

namespace zinc::ui {

/**
 * Picks the UI language to use.
 *
 * `preference` is "system" (or empty) to follow `uiLanguages` (most preferred first, as from
 * QLocale::uiLanguages()), or a language code. Codes match case-insensitively, with `_` or `-`,
 * on the full tag first and then the primary subtag. An unknown preference behaves like "system".
 * Falls back to "en", the source language.
 */
QString resolveLanguage(const QString& preference, const QStringList& uiLanguages, const QStringList& available);

// The preference to apply at startup: `override` (ZINC_UI_LANGUAGE, for one run, e.g. English App Store
// screenshots on a device set to Japanese) when set, else `stored` (`General/uiLanguage`). Never saved.
QString startupLanguagePreference(const QString& override, const QString& stored);

/**
 * Owns the UI language: installs the app and Qt translators and sets the default QLocale.
 * QML singleton `LocaleManager`. The process-wide instance() is what the app and QML use.
 */
class LocaleManager final : public QObject {
    Q_OBJECT
    // "system" or a language code, as chosen by the user.
    Q_PROPERTY(QString preference READ preference NOTIFY languageChanged)
    // The resolved language code in use.
    Q_PROPERTY(QString language READ language NOTIFY languageChanged)
    // [{ code, name }] with each name in its own language.
    Q_PROPERTY(QVariantList availableLanguages READ availableLanguages CONSTANT)
public:
    explicit LocaleManager(QObject* parent = nullptr);
    ~LocaleManager() override;

    static LocaleManager& instance();
    // Languages with an embedded `:/i18n/zinc_<code>.qm`, source language first.
    static QStringList translatedLanguages();

    QString preference() const { return m_preference; }
    QString language() const { return m_language; }
    QVariantList availableLanguages() const;

    // Whether setLanguage() writes the preference to QSettings (`General/uiLanguage`). Off by default.
    void setPersistent(bool persistent) { m_persistent = persistent; }
    // Replaces QLocale::system().uiLanguages() when resolving "system", for tests.
    void setSystemUiLanguages(const QStringList& languages);
    // Applies the stored preference ("system" when none is stored).
    void loadPreference();

    Q_INVOKABLE void setLanguage(const QString& preference);
    // A UI timestamp with seconds (page history) in the default QLocale; see formatTimestamp().
    Q_INVOKABLE QString formatTimestamp(double msecsSinceEpoch) const;

signals:
    void languageChanged();

private:
    void apply(const QString& preference);
    void removeTranslators();

    QString m_preference;
    QString m_language;
    QStringList m_systemUiLanguages;
    bool m_persistent = false;
    bool m_applied = false;
    std::unique_ptr<QTranslator> m_appTranslator;
    std::vector<std::unique_ptr<QTranslator>> m_qtTranslators;
};

} // namespace zinc::ui
