#pragma once

#include <QObject>
#include <QJSEngine>
#include <QQmlEngine>
#include <QString>
#include <QUrl>
#include <QVariantList>

namespace zinc::ui {

class Clipboard : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

public:
    explicit Clipboard(QObject* parent = nullptr);

    static Clipboard* create(QQmlEngine* engine, QJSEngine*) {
        static Clipboard instance;
        if (engine) {
            QQmlEngine::setObjectOwnership(&instance, QQmlEngine::CppOwnership);
        }
        return &instance;
    }

    Q_INVOKABLE QString text() const;
    Q_INVOKABLE void setText(const QString& text);
    // Copies a block selection: plain markdown for other apps, plus a private
    // MIME entry so a paste back into Zinc can restore the blocks.
    Q_INVOKABLE void setBlocksMarkdown(const QString& markdown);
    // The block markdown from setBlocksMarkdown, or empty if the clipboard holds something else.
    Q_INVOKABLE QString blocksMarkdown() const;

    // Compact table JSON ({"rows":[[...]]}) for pasting a new table block, or empty.
    Q_INVOKABLE QString tableJson() const;
    // Normalized rows (QVariantList of QStringList) for pasting into an existing TableBlock.
    Q_INVOKABLE QVariantList tableRowsForCellPaste() const;
    // Copies selected table cells as TSV (and HTML when copying 2+ cells).
    Q_INVOKABLE void setTableCells(const QVariantList& rows);

    Q_INVOKABLE bool hasImage() const;
    Q_INVOKABLE QString saveClipboardImage();
    Q_INVOKABLE QString importImageFile(const QUrl& fileUrl);
    // Reads an image and returns a small circular PNG data URL for the user's profile picture.
    Q_INVOKABLE QString importAvatarImage(const QUrl& fileUrl);
};

} // namespace zinc::ui
