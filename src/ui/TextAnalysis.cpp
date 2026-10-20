#include "ui/TextAnalysis.hpp"

#include <QQmlEngine>
#include <QTextBoundaryFinder>

namespace zinc::ui {

namespace {

// Scripts written without spaces between words; Hangul is CJK but spaced.
bool isUnspacedCharacter(char32_t c) {
    return isCjkCharacter(c) && QChar::script(c) != QChar::Script_Hangul;
}

} // namespace

bool isCjkCharacter(char32_t c) {
    // The prolonged sound marks have script Common but only occur in kana words.
    if (c == U'ー' || c == U'ｰ') return true;
    switch (QChar::script(c)) {
    case QChar::Script_Han:
    case QChar::Script_Hiragana:
    case QChar::Script_Katakana:
    case QChar::Script_Hangul:
    case QChar::Script_Bopomofo:
        return true;
    default:
        return false;
    }
}

QList<TextRange> nonCjkRuns(QStringView text) {
    QList<TextRange> runs;
    qsizetype runStart = -1;
    for (qsizetype i = 0; i < text.size();) {
        const bool pair = i + 1 < text.size() && text[i].isHighSurrogate() && text[i + 1].isLowSurrogate();
        const char32_t c = pair ? QChar::surrogateToUcs4(text[i], text[i + 1]) : text[i].unicode();
        if (isCjkCharacter(c)) {
            if (runStart >= 0) runs.append({runStart, i - runStart});
            runStart = -1;
        } else if (runStart < 0) {
            runStart = i;
        }
        i += pair ? 2 : 1;
    }
    if (runStart >= 0) runs.append({runStart, text.size() - runStart});
    return runs;
}

int countWords(QStringView text) {
    int count = 0;
    QTextBoundaryFinder finder(QTextBoundaryFinder::Word, text.data(), text.size());
    qsizetype start = 0;
    while (finder.toNextBoundary() != -1) {
        const auto end = finder.position();
        int unspaced = 0;
        for (const auto c : text.sliced(start, end - start).toUcs4()) {
            if (isUnspacedCharacter(c)) ++unspaced;
        }
        // EndOfItem marks the end of a segment that is a word (letters or numbers).
        if (unspaced > 0) count += unspaced;
        else if (finder.boundaryReasons() & QTextBoundaryFinder::EndOfItem) ++count;
        start = end;
    }
    return count;
}

TextAnalysis* TextAnalysis::create(QQmlEngine* engine, QJSEngine*) {
    static TextAnalysis instance;
    engine->setObjectOwnership(&instance, QQmlEngine::CppOwnership);
    return &instance;
}

} // namespace zinc::ui
