#pragma once

#include <QLocale>
#include <QObject>
#include <QQmlEngine>
#include <QJSEngine>
#include <QtQml/qqml.h>

namespace zinc::ui {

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
};

} // namespace zinc::ui
