#pragma once

#include "ui/graph/PageGraph.hpp"

#include <QObject>
#include <QQmlEngine>
#include <QVariantMap>

#include <memory>

namespace zinc::ui::graph {

class PageGraphController final : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

public:
    explicit PageGraphController(QObject* parent = nullptr);

    static PageGraphController* create(QQmlEngine* engine, QJSEngine*);

    Q_INVOKABLE QVariantMap localGraph(const QString& currentPageId,
                                       bool includeAllNotebooks = false,
                                       int maxLinkedPages = 0) const;
    Q_INVOKABLE QVariantMap layoutGraph(const QVariantMap& graph,
                                        const QVariantMap& previousPositions,
                                        const QString& backend = QStringLiteral("force")) const;
    Q_INVOKABLE QVariantMap cachedPositions(const QVariantList& nodes) const;
    Q_INVOKABLE void cachePosition(const QString& pageId, double x, double y) const;
    Q_INVOKABLE void cachePositions(const QVariantMap& positions) const;
    Q_INVOKABLE void clearCachedPositions(const QVariantList& nodes) const;

private:
    std::unique_ptr<IGraphLayout> makeLayout(const QString& backend) const;
};

} // namespace zinc::ui::graph
