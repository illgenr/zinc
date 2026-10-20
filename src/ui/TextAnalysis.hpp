#pragma once

#include <QList>
#include <QObject>
#include <QStringView>

class QJSEngine;
class QQmlEngine;

namespace zinc::ui {

// A UTF-16 range inside a string.
struct TextRange {
    qsizetype start = 0;
    qsizetype length = 0;
    friend bool operator==(const TextRange&, const TextRange&) = default;
};

/**
 * Whether `c` is written in a CJK script: Han (including 々 and 〇), Hiragana, Katakana (with the
 * prolonged sound mark ー and half-width forms), Hangul or Bopomofo. CJK punctuation and the
 * ideographic space are not.
 */
bool isCjkCharacter(char32_t c);

// The parts of `text` that contain no CJK character, in order; for example "hello" in "今日はhelloです".
QList<TextRange> nonCjkRuns(QStringView text);

/**
 * Counts words for the editor statistics. Text with spaces between words (including Korean) counts
 * Unicode word segments that hold a letter or number, so punctuation and Markdown markers are not
 * words. Japanese and Chinese have no spaces, so, as word processors do, each Han, Hiragana or
 * Katakana character counts as one word.
 */
int countWords(QStringView text);

// QML singleton `TextAnalysis`.
class TextAnalysis final : public QObject {
    Q_OBJECT
public:
    explicit TextAnalysis(QObject* parent = nullptr) : QObject(parent) {}
    static TextAnalysis* create(QQmlEngine* engine, QJSEngine*);

    Q_INVOKABLE int wordCount(const QString& text) const { return countWords(text); }
};

} // namespace zinc::ui
