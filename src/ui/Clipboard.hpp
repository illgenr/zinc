#pragma once

#include <QObject>
#include <QJSEngine>
#include <QQmlEngine>
#include <QString>
#include <QUrl>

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

    Q_INVOKABLE bool hasImage() const;
    Q_INVOKABLE QString saveClipboardImage();
    Q_INVOKABLE QString importImageFile(const QUrl& fileUrl);
    // Reads an image and returns a small circular PNG data URL for the user's profile picture.
    Q_INVOKABLE QString importAvatarImage(const QUrl& fileUrl);
};

} // namespace zinc::ui
