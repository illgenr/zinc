#pragma once

#include <QObject>
#include <QPointer>
#include <QVariantList>

#include <QQuickTextDocument>
class QTextDocument;

namespace zinc::ui {

class InlineRichTextHighlighter : public QObject {
    Q_OBJECT
    Q_PROPERTY(QQuickTextDocument* document READ document WRITE setDocument NOTIFY documentChanged)
    Q_PROPERTY(QVariantList runs READ runs WRITE setRuns NOTIFY runsChanged)
    Q_PROPERTY(bool spellCheckEnabled READ spellCheckEnabled WRITE setSpellCheckEnabled NOTIFY spellCheckEnabledChanged)
    Q_PROPERTY(QVariantList misspellings READ misspellings NOTIFY misspellingsChanged)

public:
    explicit InlineRichTextHighlighter(QObject* parent = nullptr);
    ~InlineRichTextHighlighter() override;

    QQuickTextDocument* document() const;
    void setDocument(QQuickTextDocument* doc);

    QVariantList runs() const;
    void setRuns(const QVariantList& runs);

    bool spellCheckEnabled() const { return m_spellCheckEnabled; }
    void setSpellCheckEnabled(bool enabled);
    QVariantList misspellings() const { return m_misspellings; }
    Q_INVOKABLE QVariantList spellingSegments() const;
    Q_INVOKABLE void applyNow();

signals:
    void documentChanged();
    void runsChanged();
    void spellCheckEnabledChanged();
    void misspellingsChanged();

private:
    void rebuildHighlighter();
    void scheduleApply();
    void scheduleSpellingUpdate();

    QPointer<QQuickTextDocument> m_document;
    QVariantList m_runs;
    bool m_spellCheckEnabled = false;
    QVariantList m_misspellings;
    bool m_spellingUpdateScheduled = false;
    bool m_apply_scheduled = false;

    class Impl;
    QPointer<Impl> m_impl;
};

} // namespace zinc::ui
