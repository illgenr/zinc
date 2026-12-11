#pragma once

#include <QObject>
#include <QString>
#include <QVariantMap>

namespace zinc::ui {

class Cmark : public QObject {
    Q_OBJECT

public:
    explicit Cmark(QObject* parent = nullptr);

    static Cmark& instance() {
        static Cmark inst;
        return inst;
    }

    Q_INVOKABLE QString toHtml(const QString& markdown, const QVariantMap& pageTitles = {}) const;
    Q_INVOKABLE QString toInlineHtml(const QString& markdown, const QVariantMap& pageTitles = {}) const;
};

} // namespace zinc::ui
