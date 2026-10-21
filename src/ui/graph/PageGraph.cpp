#include "ui/graph/PageGraph.hpp"

#include "ui/TextCollation.hpp"

#include <QRegularExpression>
#include <QtMath>

#include <algorithm>
#include <cmath>

namespace zinc::ui::graph {
namespace {

constexpr qreal kInitialColumnSpacing = 230.0;
constexpr qreal kInitialRowSpacing = 92.0;
constexpr qreal kRepulsion = 5200.0;
constexpr qreal kAttraction = 0.025;
constexpr qreal kLinkLength = 150.0;
constexpr qreal kDamping = 0.72;
constexpr qreal kMaxVelocity = 28.0;

QString page_id_from(const QVariantMap& page) {
    const auto pageId = page.value(QStringLiteral("pageId")).toString();
    return pageId.isEmpty() ? page.value(QStringLiteral("id")).toString() : pageId;
}

QString page_title_from(const QVariantMap& page) {
    const auto title = page.value(QStringLiteral("title")).toString().trimmed();
    return title.isEmpty() ? QStringLiteral("Untitled") : title;
}

QString page_notebook_id_from(const QVariantMap& page) {
    return page.value(QStringLiteral("notebookId")).toString();
}

QPointF limited(const QPointF& value, qreal maxLength) {
    const auto length = std::hypot(value.x(), value.y());
    if (length <= maxLength || length <= 0.0001) {
        return value;
    }
    return value * (maxLength / length);
}

QHash<QString, QPointF> seeded_positions(const QVector<PageNode>& nodes,
                                         const QHash<QString, QPointF>& previousPositions) {
    QHash<QString, QPointF> positions;
    const auto count = std::max<qsizetype>(1, nodes.size());
    const auto columns = std::max<qsizetype>(1, std::ceil(std::sqrt(static_cast<double>(count))));
    const auto rows = std::max<qsizetype>(1, std::ceil(static_cast<double>(count) / columns));
    for (int i = 0; i < nodes.size(); ++i) {
        const auto& node = nodes.at(i);
        if (previousPositions.contains(node.id)) {
            positions.insert(node.id, previousPositions.value(node.id));
            continue;
        }
        if (node.current) {
            positions.insert(node.id, QPointF(0.0, 0.0));
            continue;
        }
        const auto gridIndex = i - 1;
        const auto column = gridIndex % columns;
        const auto row = gridIndex / columns;
        positions.insert(node.id, QPointF((column - (columns - 1) / 2.0) * kInitialColumnSpacing,
                                          (row - (rows - 1) / 2.0) * kInitialRowSpacing));
    }
    return positions;
}

} // namespace

ForceDirectedLayout::ForceDirectedLayout(int iterations)
    : m_iterations(std::max(0, iterations))
{
}

QHash<QString, QPointF> ForceDirectedLayout::layout(
    const QVector<PageNode>& nodes,
    const QVector<PageEdge>& edges,
    const QHash<QString, QPointF>& previousPositions) {
    auto positions = seeded_positions(nodes, previousPositions);
    QHash<QString, QPointF> velocities;
    QSet<QString> nodeIds;
    QSet<QString> pinnedIds;

    for (const auto& node : nodes) {
        nodeIds.insert(node.id);
        velocities.insert(node.id, QPointF());
        if (node.pinned && previousPositions.contains(node.id)) {
            pinnedIds.insert(node.id);
        }
    }

    for (int iteration = 0; iteration < m_iterations; ++iteration) {
        QHash<QString, QPointF> forces;
        for (const auto& node : nodes) {
            forces.insert(node.id, QPointF());
        }

        for (int i = 0; i < nodes.size(); ++i) {
            for (int j = i + 1; j < nodes.size(); ++j) {
                const auto a = nodes.at(i).id;
                const auto b = nodes.at(j).id;
                auto delta = positions.value(a) - positions.value(b);
                auto distance = std::max<qreal>(24.0, std::hypot(delta.x(), delta.y()));
                if (distance <= 24.0) {
                    delta = QPointF(1.0, 0.0);
                }
                const auto force = limited(delta, 1.0) * (kRepulsion / (distance * distance));
                forces[a] += force;
                forces[b] -= force;
            }
        }

        for (const auto& edge : edges) {
            if (!nodeIds.contains(edge.sourceId) || !nodeIds.contains(edge.targetId)) {
                continue;
            }
            auto delta = positions.value(edge.targetId) - positions.value(edge.sourceId);
            const auto distance = std::max<qreal>(1.0, std::hypot(delta.x(), delta.y()));
            const auto force = limited(delta, 1.0) * ((distance - kLinkLength) * kAttraction);
            forces[edge.sourceId] += force;
            forces[edge.targetId] -= force;
        }

        for (const auto& node : nodes) {
            if (pinnedIds.contains(node.id)) {
                positions[node.id] = previousPositions.value(node.id);
                velocities[node.id] = QPointF();
                continue;
            }
            const auto nextVelocity = limited((velocities.value(node.id) + forces.value(node.id)) * kDamping,
                                              kMaxVelocity);
            velocities[node.id] = nextVelocity;
            positions[node.id] += nextVelocity;
        }
    }

    return positions;
}

QHash<QString, QPointF> GraphvizProcessLayout::layout(
    const QVector<PageNode>& nodes,
    const QVector<PageEdge>& edges,
    const QHash<QString, QPointF>& previousPositions) {
    return ForceDirectedLayout(120).layout(nodes, edges, previousPositions);
}

QHash<QString, QPointF> ManualCachedLayout::layout(
    const QVector<PageNode>& nodes,
    const QVector<PageEdge>&,
    const QHash<QString, QPointF>& previousPositions) {
    return seeded_positions(nodes, previousPositions);
}

QSet<QString> extractPageLinks(const QString& markdown) {
    static const QRegularExpression linkPattern(
        QStringLiteral(R"(zinc://page/([A-Za-z0-9_-]+))"));
    QSet<QString> links;
    auto match = linkPattern.globalMatch(markdown);
    while (match.hasNext()) {
        const auto id = match.next().captured(1);
        if (!id.isEmpty()) {
            links.insert(id);
        }
    }
    return links;
}

PageGraph buildLocalPageGraph(
    const QVariantList& pages,
    const QString& currentPageId,
    bool includeAllNotebooks,
    int maxLinkedPages,
    const std::function<QString(const QString&)>& contentForPage) {
    PageGraph graph;
    if (currentPageId.isEmpty()) {
        return graph;
    }

    QHash<QString, QVariantMap> pagesById;
    for (const auto& pageValue : pages) {
        const auto page = pageValue.toMap();
        const auto id = page_id_from(page);
        if (id.isEmpty()) {
            continue;
        }
        pagesById.insert(id, page);
    }

    if (!pagesById.contains(currentPageId)) {
        return graph;
    }

    const auto currentNotebookId = page_notebook_id_from(pagesById.value(currentPageId));
    QSet<QString> included;
    for (auto it = pagesById.cbegin(); it != pagesById.cend(); ++it) {
        if (includeAllNotebooks || page_notebook_id_from(it.value()) == currentNotebookId) {
            included.insert(it.key());
        }
    }

    const bool extractLinks = maxLinkedPages <= 0 || included.size() <= maxLinkedPages;
    QHash<QString, QSet<QString>> linksByPage;
    if (extractLinks) {
        for (const auto& id : included) {
            linksByPage.insert(id, extractPageLinks(contentForPage(id)));
        }
    }

    for (auto it = linksByPage.cbegin(); it != linksByPage.cend(); ++it) {
        if (!included.contains(it.key())) {
            continue;
        }
        for (const auto& targetId : it.value()) {
            if (included.contains(targetId)) {
                graph.edges.append(PageEdge{it.key(), targetId});
            }
        }
    }

    QVector<QString> ids = included.values();
    std::sort(ids.begin(), ids.end(), [&](const QString& a, const QString& b) {
        if (a == currentPageId) return true;
        if (b == currentPageId) return false;
        return compareUiText(page_title_from(pagesById.value(a)), page_title_from(pagesById.value(b))) < 0;
    });

    const auto outgoing = linksByPage.value(currentPageId);
    for (const auto& id : ids) {
        const auto page = pagesById.value(id);
        graph.nodes.append(PageNode{
            .id = id,
            .notebookId = page_notebook_id_from(page),
            .title = page_title_from(page),
            .current = id == currentPageId,
            .backlink = id != currentPageId && linksByPage.value(id).contains(currentPageId),
            .outgoing = id != currentPageId && outgoing.contains(id),
            .pinned = id == currentPageId,
        });
    }

    return graph;
}

QVariantMap toVariantMap(const PageGraph& graph) {
    QVariantList nodes;
    for (const auto& node : graph.nodes) {
        nodes.append(QVariantMap{
            {QStringLiteral("id"), node.id},
            {QStringLiteral("notebookId"), node.notebookId},
            {QStringLiteral("title"), node.title},
            {QStringLiteral("current"), node.current},
            {QStringLiteral("backlink"), node.backlink},
            {QStringLiteral("outgoing"), node.outgoing},
            {QStringLiteral("pinned"), node.pinned},
        });
    }

    QVariantList edges;
    for (const auto& edge : graph.edges) {
        edges.append(QVariantMap{
            {QStringLiteral("sourceId"), edge.sourceId},
            {QStringLiteral("targetId"), edge.targetId},
        });
    }

    return QVariantMap{
        {QStringLiteral("nodes"), nodes},
        {QStringLiteral("edges"), edges},
    };
}

QVariantMap positionsToVariantMap(const QHash<QString, QPointF>& positions) {
    QVariantMap out;
    for (auto it = positions.cbegin(); it != positions.cend(); ++it) {
        out.insert(it.key(), QVariantMap{
            {QStringLiteral("x"), it.value().x()},
            {QStringLiteral("y"), it.value().y()},
        });
    }
    return out;
}

QHash<QString, QPointF> positionsFromVariantMap(const QVariantMap& positions) {
    QHash<QString, QPointF> out;
    for (auto it = positions.cbegin(); it != positions.cend(); ++it) {
        const auto pos = it.value().toMap();
        out.insert(it.key(), QPointF(pos.value(QStringLiteral("x")).toDouble(),
                                     pos.value(QStringLiteral("y")).toDouble()));
    }
    return out;
}

} // namespace zinc::ui::graph
