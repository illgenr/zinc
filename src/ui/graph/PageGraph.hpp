#pragma once

#include <QHash>
#include <QPointF>
#include <QSet>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>

#include <functional>
#include <memory>

namespace zinc::ui::graph {

struct PageNode {
    QString id;
    QString notebookId;
    QString title;
    bool current = false;
    bool backlink = false;
    bool outgoing = false;
    bool pinned = false;
};

struct PageEdge {
    QString sourceId;
    QString targetId;
};

struct PageGraph {
    QVector<PageNode> nodes;
    QVector<PageEdge> edges;
};

class IGraphLayout {
public:
    virtual ~IGraphLayout() = default;

    virtual QHash<QString, QPointF> layout(
        const QVector<PageNode>& nodes,
        const QVector<PageEdge>& edges,
        const QHash<QString, QPointF>& previousPositions) = 0;
};

class ForceDirectedLayout final : public IGraphLayout {
public:
    explicit ForceDirectedLayout(int iterations = 180);

    QHash<QString, QPointF> layout(
        const QVector<PageNode>& nodes,
        const QVector<PageEdge>& edges,
        const QHash<QString, QPointF>& previousPositions) override;

private:
    int m_iterations = 180;
};

class GraphvizProcessLayout final : public IGraphLayout {
public:
    QHash<QString, QPointF> layout(
        const QVector<PageNode>& nodes,
        const QVector<PageEdge>& edges,
        const QHash<QString, QPointF>& previousPositions) override;
};

class ManualCachedLayout final : public IGraphLayout {
public:
    QHash<QString, QPointF> layout(
        const QVector<PageNode>& nodes,
        const QVector<PageEdge>& edges,
        const QHash<QString, QPointF>& previousPositions) override;
};

PageGraph buildLocalPageGraph(
    const QVariantList& pages,
    const QString& currentPageId,
    bool includeAllNotebooks,
    int maxLinkedPages,
    const std::function<QString(const QString&)>& contentForPage);

QSet<QString> extractPageLinks(const QString& markdown);

QVariantMap toVariantMap(const PageGraph& graph);
QVariantMap positionsToVariantMap(const QHash<QString, QPointF>& positions);
QHash<QString, QPointF> positionsFromVariantMap(const QVariantMap& positions);

} // namespace zinc::ui::graph
