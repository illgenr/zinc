#pragma once

#include <QJSEngine>
#include <QObject>
#include <QQmlEngine>
#include <QString>
#include <QVariantMap>

namespace zinc::ui {

class Cmark : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

public:
    explicit Cmark(QObject* parent = nullptr);

    static Cmark* create(QQmlEngine* engine, QJSEngine*) {
        static Cmark instance;
        if (engine) {
            QQmlEngine::setObjectOwnership(&instance, QQmlEngine::CppOwnership);
        }
        return &instance;
    }

    Q_INVOKABLE QString toHtml(const QString& markdown, const QVariantMap& pageTitles = {}) const;
};

} // namespace zinc::ui
