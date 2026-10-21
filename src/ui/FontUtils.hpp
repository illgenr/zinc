#pragma once

#include <QLocale>
#include <QObject>
#include <QQmlEngine>
#include <QJSEngine>
#include <QtQml/qqml.h>

namespace zinc::ui {

// The first family in `preferred` that is in `installed` (ignoring case, returned as installed), else
// `fallback`. QML's font.family takes one name: a CSS-style "Inter, SF Pro Text" list is read as a
// single family that does not exist, so a preference list is resolved here first.
QString firstInstalledFamily(const QStringList& preferred, const QStringList& installed, const QString& fallback);

// Japanese fonts for kanji and kana, most preferred first: Noto, then macOS, then Windows.
QStringList japaneseFallbackFamilies();

// Whether Han characters should prefer Japanese glyph forms; not on a Chinese system.
bool prefersJapaneseHan(const QLocale& system);

/**
 * Registers japaneseFallbackFamilies() as application fallback fonts for Han, Hiragana and Katakana,
 * ahead of the system fallbacks. The UI font still renders Latin text; only characters it lacks
 * use these. Without them Qt picks a fallback by script, and Windows uses a Chinese font for kanji
 * unless its own UI language is Japanese. Does nothing on a Chinese system (prefersJapaneseHan())
 * or when called again. Needs a QGuiApplication.
 */
void installJapaneseFallbackFonts(const QLocale& system);

class FontUtils : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

public:
    explicit FontUtils(QObject* parent = nullptr);

    static FontUtils* create(QQmlEngine* engine, QJSEngine*) {
        static FontUtils instance;
        engine->setObjectOwnership(&instance, QQmlEngine::CppOwnership);
        return &instance;
    }

    Q_INVOKABLE QStringList systemFontFamilies() const;
    // firstInstalledFamily() against the installed fonts, falling back to the system UI font, or to
    // the system fixed-pitch font for a `monospace` list.
    Q_INVOKABLE QString resolveFamily(const QStringList& preferred, bool monospace = false) const;
};

} // namespace zinc::ui
