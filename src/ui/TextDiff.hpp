#pragma once

#include <QObject>
#include <QQmlEngine>
#include <QString>

namespace zinc::ui {

/**
 * TextDiff - line-based diff/patch for sync.
 * Exposed to QML for computing and applying content patches.
 */
class TextDiff : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

public:
    explicit TextDiff(QObject* parent = nullptr);
    static TextDiff* create(QQmlEngine* engine, QJSEngine*);

    /**
     * Compute patch from base to target. Returns JSON string or empty on error.
     * Use when base == target returns empty (no patch needed).
     */
    Q_INVOKABLE QString computeContentPatch(const QString& baseMarkdown,
                                            const QString& targetMarkdown);

    /**
     * Apply patch to base. Returns merged content or empty on error.
     */
    Q_INVOKABLE QString applyContentPatch(const QString& baseMarkdown,
                                          const QString& patchJson);

    /**
     * Static helper for C++ callers (e.g. DataStore).
     */
    static QString applyContentPatchStatic(const QString& baseMarkdown,
                                           const QString& patchJson);
};

} // namespace zinc::ui
