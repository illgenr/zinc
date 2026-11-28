#pragma once

#include <QObject>
#include <QPointer>
#include <QQuickTextDocument>
#include <QString>
#include <QSyntaxHighlighter>
#include <QVariantMap>

namespace zinc::ui {

/**
 * Colours the code of a REPL cell locally (CodeTokenizer.hpp): no session, helper or adapter is
 * involved, so a cell is coloured the moment it is shown. Attach it to a TextEdit's textDocument
 * and name the language ("scheme", "python"; any other value colours nothing). `colors` maps the
 * token kinds (comment, string, number, keyword, constant, punctuation) to colours; kinds not named
 * keep the text colour. Changes to the document, the language or the colours re-colour it.
 */
class CodeHighlighter : public QObject {
    Q_OBJECT
    Q_PROPERTY(QQuickTextDocument* document READ document WRITE setDocument NOTIFY documentChanged)
    Q_PROPERTY(QString language READ language WRITE setLanguage NOTIFY languageChanged)
    Q_PROPERTY(QVariantMap colors READ colors WRITE setColors NOTIFY colorsChanged)
    Q_PROPERTY(bool active READ active NOTIFY activeChanged)

public:
    explicit CodeHighlighter(QObject* parent = nullptr);
    ~CodeHighlighter() override;

    QQuickTextDocument* document() const { return document_; }
    void setDocument(QQuickTextDocument* document);
    QString language() const { return language_; }
    void setLanguage(const QString& language);
    QVariantMap colors() const { return colors_; }
    void setColors(const QVariantMap& colors);
    // True while a highlighter is attached to a document and the language is known.
    bool active() const { return !impl_.isNull(); }

signals:
    void documentChanged();
    void languageChanged();
    void colorsChanged();
    void activeChanged();

private:
    class Impl;
    void rebuild();

    QPointer<QQuickTextDocument> document_;
    QString language_;
    QVariantMap colors_;
    QPointer<QSyntaxHighlighter> impl_;  // owned by the document; deleted early on a rebuild
};

}  // namespace zinc::ui
