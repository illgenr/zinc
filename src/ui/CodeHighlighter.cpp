#include "ui/CodeHighlighter.hpp"

#include "ui/CodeTokenizer.hpp"

#include <QColor>
#include <QFont>
#include <QSyntaxHighlighter>
#include <QTextCharFormat>
#include <QTextDocument>

namespace zinc::ui {

class CodeHighlighter::Impl final : public QSyntaxHighlighter {
public:
    Impl(QTextDocument* document, const QString& language, const QVariantMap& colors)
        : QSyntaxHighlighter(document), language_(language) {
        const auto make = [&](const char* key, bool italic = false) {
            QTextCharFormat format;
            const QColor color(colors.value(QLatin1String(key)).toString());
            if (color.isValid()) {
                format.setForeground(color);
            }
            format.setFontItalic(italic);
            return format;
        };
        formats_[static_cast<int>(TokenKind::Comment)] = make("comment", true);
        formats_[static_cast<int>(TokenKind::String)] = make("string");
        formats_[static_cast<int>(TokenKind::Number)] = make("number");
        formats_[static_cast<int>(TokenKind::Keyword)] = make("keyword");
        formats_[static_cast<int>(TokenKind::Constant)] = make("constant");
        formats_[static_cast<int>(TokenKind::Punctuation)] = make("punctuation");
    }

protected:
    void highlightBlock(const QString& text) override {
        int next = 0;
        const auto tokens = tokenizeLine(language_, text, qMax(0, previousBlockState()), &next);
        for (const CodeToken& token : tokens) {
            setFormat(token.start, token.length, formats_[static_cast<int>(token.kind)]);
        }
        setCurrentBlockState(next);
    }

private:
    QString language_;
    QTextCharFormat formats_[6];
};

CodeHighlighter::CodeHighlighter(QObject* parent) : QObject(parent) {}

CodeHighlighter::~CodeHighlighter() {
    delete impl_.data();
}

void CodeHighlighter::setDocument(QQuickTextDocument* document) {
    if (document_ == document) {
        return;
    }
    if (document_) {
        disconnect(document_, nullptr, this, nullptr);
    }
    document_ = document;
    if (document_) {
        connect(document_, &QQuickTextDocument::textDocumentChanged, this, &CodeHighlighter::rebuild);
    }
    emit documentChanged();
    rebuild();
}

void CodeHighlighter::setLanguage(const QString& language) {
    if (language_ == language) {
        return;
    }
    language_ = language;
    emit languageChanged();
    rebuild();
}

void CodeHighlighter::setColors(const QVariantMap& colors) {
    if (colors_ == colors) {
        return;
    }
    colors_ = colors;
    emit colorsChanged();
    rebuild();
}

void CodeHighlighter::rebuild() {
    const bool was = !impl_.isNull();
    delete impl_.data();  // detaches from its document and clears the formats it set
    impl_.clear();
    QTextDocument* document = document_ ? document_->textDocument() : nullptr;
    if (document && isHighlightLanguage(language_)) {
        impl_ = new Impl(document, language_, colors_);
        impl_->rehighlight();
    }
    if (was != !impl_.isNull()) {
        emit activeChanged();
    }
}

}  // namespace zinc::ui
