#pragma once

#include <QList>
#include <QMetaObject>
#include <QObject>
#include <QQuickItem>
#include <QString>
#include <QVariant>

// Text blocks build their editable TextEdit ("editableBlockText") on first focus or edit and show
// only the rendered view until then. Tests that need the editable control ask for it the same way
// the editor does: through the nearest object (scope itself or a descendant) with ensureTextControl().
inline QQuickItem* ensureEditableText(QObject* scope) {
    if (!scope) return nullptr;
    if (auto* existing = scope->findChild<QQuickItem*>(QStringLiteral("editableBlockText"))) return existing;
    QList<QObject*> candidates{scope};
    candidates += scope->findChildren<QObject*>();
    for (auto* object : candidates) {
        if (object->metaObject()->indexOfMethod("ensureTextControl()") < 0) continue;
        QVariant control;
        if (!QMetaObject::invokeMethod(object, "ensureTextControl", Q_RETURN_ARG(QVariant, control))) continue;
        if (auto* item = control.value<QQuickItem*>()) return item;
    }
    return nullptr;
}
