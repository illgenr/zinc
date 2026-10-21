#include "ui/InlineRichTextHighlighter.hpp"
#include "ui/SpellChecker.hpp"

#include <QColor>
#include <QQuickTextDocument>
#include <QSyntaxHighlighter>
#include <QTextBlock>
#include <QTextCharFormat>
#include <QTextDocument>
#include <QMetaObject>
#include <QTextLayout>
#include <functional>

#include <algorithm>
#include <vector>

namespace zinc::ui {
namespace {

struct SpellingData : QTextBlockUserData {
    QVariantList words;
};

struct InlineAttrs {
    QString fontFamily;
    int fontPointSize = 0;
    QColor color;
    bool hasColor = false;
    QString href;
    bool bold = false;
    bool italic = false;
    bool underline = false;
    bool strike = false;

    bool operator==(const InlineAttrs& o) const {
        return fontFamily == o.fontFamily && fontPointSize == o.fontPointSize && hasColor == o.hasColor &&
               (!hasColor || color == o.color) && href == o.href && bold == o.bold && italic == o.italic &&
               underline == o.underline && strike == o.strike;
    }
};

struct Run {
    int start = 0;
    int end = 0;
    InlineAttrs attrs;
};

InlineAttrs attrsFromVariantMap(const QVariantMap& m) {
    InlineAttrs a;
    a.fontFamily = m.value(QStringLiteral("fontFamily")).toString();
    a.fontPointSize = m.value(QStringLiteral("fontPointSize")).toInt();
    const auto colorStr = m.value(QStringLiteral("color")).toString();
    if (!colorStr.isEmpty()) {
        const QColor c(colorStr);
        if (c.isValid()) {
            a.color = c;
            a.hasColor = true;
        }
    }
    a.href = m.value(QStringLiteral("href")).toString();
    a.bold = m.value(QStringLiteral("bold")).toBool();
    a.italic = m.value(QStringLiteral("italic")).toBool();
    a.underline = m.value(QStringLiteral("underline")).toBool();
    a.strike = m.value(QStringLiteral("strike")).toBool();
    return a;
}

std::vector<Run> runsFromVariantList(const QVariantList& list) {
    std::vector<Run> out;
    out.reserve(static_cast<size_t>(list.size()));
    for (const auto& v : list) {
        const auto m = v.toMap();
        Run r;
        r.start = m.value(QStringLiteral("start")).toInt();
        r.end = m.value(QStringLiteral("end")).toInt();
        r.attrs = attrsFromVariantMap(m.value(QStringLiteral("attrs")).toMap());
        if (r.end > r.start) {
            out.push_back(std::move(r));
        }
    }
    std::sort(out.begin(), out.end(), [](const Run& a, const Run& b) { return a.start < b.start; });
    return out;
}

QTextCharFormat toFormat(const InlineAttrs& a) {
    QTextCharFormat f;
    if (!a.fontFamily.isEmpty()) f.setFontFamilies({a.fontFamily});
    if (a.fontPointSize > 0) f.setFontPointSize(a.fontPointSize);
    if (a.hasColor) {
        f.setForeground(a.color);
    } else if (!a.href.isEmpty()) {
        f.setForeground(QColor(QStringLiteral("#2f6fed")));
    }
    if (a.bold) f.setFontWeight(QFont::Bold);
    if (a.italic) f.setFontItalic(true);
    if (a.underline || !a.href.isEmpty()) f.setFontUnderline(true);
    if (a.strike) f.setFontStrikeOut(true);
    return f;
}

} // namespace

class InlineRichTextHighlighter::Impl final : public QSyntaxHighlighter {
public:
    explicit Impl(QTextDocument* doc, std::function<void()> changed)
        : QSyntaxHighlighter(doc), m_changed(std::move(changed)) {}

    void setSpelling(bool enabled) { m_spellCheckEnabled = enabled; }

    void setRuns(const QVariantList& runs) {
        m_runs = runsFromVariantList(runs);
        rehighlight();
    }

protected:
    void highlightBlock(const QString& text) override {
        const int blockPos = currentBlock().position();
        const int blockEnd = blockPos + text.size();

        for (const auto& r : m_runs) {
            if (r.end <= blockPos) continue;
            if (r.start >= blockEnd) break;
            const int a = std::max(r.start, blockPos);
            const int b = std::min(r.end, blockEnd);
            if (b <= a) continue;
            setFormat(a - blockPos, b - a, toFormat(r.attrs));
        }

        auto* spelling = new SpellingData;
        if (m_spellCheckEnabled) spelling->words = SpellChecker::instance().checkIfLoaded(text);
        setCurrentBlockUserData(spelling);
        m_changed();
    }

private:
    std::vector<Run> m_runs;
    bool m_spellCheckEnabled = false;
    std::function<void()> m_changed;
};

InlineRichTextHighlighter::InlineRichTextHighlighter(QObject* parent)
    : QObject(parent) {
    connect(&SpellChecker::instance(), &SpellChecker::dictionaryChanged,
            this, &InlineRichTextHighlighter::scheduleApply);
    connect(&SpellChecker::instance(), &SpellChecker::personalWordsChanged,
            this, &InlineRichTextHighlighter::scheduleApply);
}

InlineRichTextHighlighter::~InlineRichTextHighlighter() {
    delete m_impl;
}

QQuickTextDocument* InlineRichTextHighlighter::document() const {
    return m_document;
}

void InlineRichTextHighlighter::setDocument(QQuickTextDocument* doc) {
    if (m_document == doc) return;
    if (m_document) disconnect(m_document, nullptr, this, nullptr);
    m_document = doc;
    if (m_document) connect(m_document, &QQuickTextDocument::textDocumentChanged,
                            this, &InlineRichTextHighlighter::scheduleApply);
    emit documentChanged();
    scheduleApply();
}

QVariantList InlineRichTextHighlighter::runs() const {
    return m_runs;
}

void InlineRichTextHighlighter::setRuns(const QVariantList& runs) {
    if (m_runs == runs) return;
    m_runs = runs;
    emit runsChanged();
    scheduleApply();
}

void InlineRichTextHighlighter::setSpellCheckEnabled(bool enabled) {
    if (m_spellCheckEnabled == enabled) return;
    m_spellCheckEnabled = enabled;
    emit spellCheckEnabledChanged();
    scheduleApply();
}

void InlineRichTextHighlighter::scheduleSpellingUpdate() {
    if (m_spellingUpdateScheduled) return;
    m_spellingUpdateScheduled = true;
    QMetaObject::invokeMethod(this, [this]() {
        m_spellingUpdateScheduled = false;
        QVariantList words;
        auto* doc = m_document ? m_document->textDocument() : nullptr;
        if (doc && m_spellCheckEnabled) {
            for (auto block = doc->begin(); block.isValid(); block = block.next()) {
                const auto* data = dynamic_cast<SpellingData*>(block.userData());
                if (!data) continue;
                for (const auto& value : data->words) {
                    auto word = value.toMap();
                    word[QStringLiteral("start")] = block.position() + word.value("start").toInt();
                    words.append(word);
                }
            }
        }
        if (m_misspellings == words) return;
        m_misspellings = words;
        emit misspellingsChanged();
    }, Qt::QueuedConnection);
}

QVariantList InlineRichTextHighlighter::spellingSegments() const {
    QVariantList segments;
    auto* doc = m_document ? m_document->textDocument() : nullptr;
    if (!doc || !m_spellCheckEnabled) return segments;
    for (const auto& value : m_misspellings) {
        const auto word = value.toMap();
        const int position = word.value("start").toInt();
        const auto block = doc->findBlock(position);
        const auto* layout = block.layout();
        if (!layout) continue;
        const int start = position - block.position();
        const int end = start + word.value("length").toInt();
        for (int i = 0; i < layout->lineCount(); ++i) {
            const auto line = layout->lineAt(i);
            const int a = std::max(start, line.textStart());
            const int b = std::min(end, line.textStart() + line.textLength());
            if (b <= a) continue;
            segments.append(QVariantMap{{"start", block.position() + a},
                {"advance", line.cursorToX(b) - line.cursorToX(a)}});
        }
    }
    return segments;
}

void InlineRichTextHighlighter::rebuildHighlighter() {
    if (m_impl) {
        m_impl->deleteLater();
        m_impl = nullptr;
    }
    if (!m_document) return;
    auto* doc = m_document->textDocument();
    if (!doc) return;
    m_impl = new Impl(doc, [this]() { scheduleSpellingUpdate(); });
    m_impl->setSpelling(m_spellCheckEnabled);
    m_impl->setRuns(m_runs);
}

void InlineRichTextHighlighter::scheduleApply() {
    if (m_apply_scheduled) return;
    m_apply_scheduled = true;
    QMetaObject::invokeMethod(this, [this]() { applyNow(); }, Qt::QueuedConnection);
}

void InlineRichTextHighlighter::applyNow() {
    m_apply_scheduled = false;
    scheduleSpellingUpdate();

    if (!m_document) {
        if (m_impl) {
            m_impl->deleteLater();
            m_impl = nullptr;
        }
        return;
    }

    auto* doc = m_document->textDocument();
    if (!doc) {
        if (m_impl) {
            m_impl->deleteLater();
            m_impl = nullptr;
        }
        return;
    }

    if (!m_impl || m_impl->document() != doc) {
        rebuildHighlighter();
        return;
    }

    m_impl->setSpelling(m_spellCheckEnabled);
    m_impl->setRuns(m_runs);
}

} // namespace zinc::ui
