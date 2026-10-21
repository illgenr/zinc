#include "ui/graph/PageGraphController.hpp"

#include "ui/DataStore.hpp"

#include <QCoreApplication>
#include <QPointer>
#include <QSettings>

namespace zinc::ui::graph {
namespace {

constexpr const char* kGraphPositionGroup = "graph/page_positions";

QVector<PageNode> nodesFromVariant(const QVariantList& values) {
    QVector<PageNode> nodes;
    nodes.reserve(values.size());
    for (const auto& value : values) {
        const auto map = value.toMap();
        const auto id = map.value(QStringLiteral("id")).toString();
        if (id.isEmpty()) {
            continue;
        }
        nodes.append(PageNode{
            .id = id,
            .notebookId = map.value(QStringLiteral("notebookId")).toString(),
            .title = map.value(QStringLiteral("title")).toString(),
            .current = map.value(QStringLiteral("current")).toBool(),
            .backlink = map.value(QStringLiteral("backlink")).toBool(),
            .outgoing = map.value(QStringLiteral("outgoing")).toBool(),
            .pinned = map.value(QStringLiteral("pinned")).toBool(),
        });
    }
    return nodes;
}

QVector<PageEdge> edgesFromVariant(const QVariantList& values) {
    QVector<PageEdge> edges;
    edges.reserve(values.size());
    for (const auto& value : values) {
        const auto map = value.toMap();
        const auto sourceId = map.value(QStringLiteral("sourceId")).toString();
        const auto targetId = map.value(QStringLiteral("targetId")).toString();
        if (!sourceId.isEmpty() && !targetId.isEmpty()) {
            edges.append(PageEdge{sourceId, targetId});
        }
    }
    return edges;
}

QString positionKey(const QString& pageId, const QString& axis) {
    return pageId + QLatin1Char('/') + axis;
}

} // namespace

PageGraphController::PageGraphController(QObject* parent)
    : QObject(parent)
{
}

PageGraphController* PageGraphController::create(QQmlEngine* engine, QJSEngine*) {
    static QPointer<PageGraphController> instance = nullptr;

    if (!instance) {
        QObject* parent = nullptr;
        if (engine) {
            parent = engine;
        } else if (auto* app = QCoreApplication::instance()) {
            parent = app;
        }
        instance = new PageGraphController(parent);
        if (engine) {
            QQmlEngine::setObjectOwnership(instance, QQmlEngine::CppOwnership);
        }
    } else if (engine && instance->parent() == nullptr) {
        instance->setParent(engine);
        QQmlEngine::setObjectOwnership(instance, QQmlEngine::CppOwnership);
    }

    return instance;
}

QVariantMap PageGraphController::localGraph(const QString& currentPageId,
                                            bool includeAllNotebooks,
                                            int maxLinkedPages) const {
    auto* store = DataStore::create(nullptr, nullptr);
    if (!store || !store->isReady()) {
        return {};
    }

    return toVariantMap(buildLocalPageGraph(
        store->getAllPages(),
        currentPageId,
        includeAllNotebooks,
        maxLinkedPages,
        [store](const QString& pageId) {
            return store->getPageContentMarkdown(pageId);
        }));
}

QVariantMap PageGraphController::layoutGraph(const QVariantMap& graph,
                                             const QVariantMap& previousPositions,
                                             const QString& backend) const {
    const auto nodes = nodesFromVariant(graph.value(QStringLiteral("nodes")).toList());
    const auto edges = edgesFromVariant(graph.value(QStringLiteral("edges")).toList());
    auto layout = makeLayout(backend);
    return positionsToVariantMap(layout->layout(nodes, edges, positionsFromVariantMap(previousPositions)));
}

QVariantMap PageGraphController::cachedPositions(const QVariantList& nodes) const {
    QSettings settings;
    QVariantMap positions;
    settings.beginGroup(QString::fromLatin1(kGraphPositionGroup));
    for (const auto& nodeValue : nodes) {
        const auto id = nodeValue.toMap().value(QStringLiteral("id")).toString();
        if (id.isEmpty()) {
            continue;
        }
        const auto xKey = positionKey(id, QStringLiteral("x"));
        const auto yKey = positionKey(id, QStringLiteral("y"));
        if (!settings.contains(xKey) || !settings.contains(yKey)) {
            continue;
        }
        positions.insert(id, QVariantMap{
            {QStringLiteral("x"), settings.value(xKey).toDouble()},
            {QStringLiteral("y"), settings.value(yKey).toDouble()},
        });
    }
    settings.endGroup();
    return positions;
}

void PageGraphController::cachePosition(const QString& pageId, double x, double y) const {
    if (pageId.isEmpty()) {
        return;
    }
    QSettings settings;
    settings.beginGroup(QString::fromLatin1(kGraphPositionGroup));
    settings.setValue(positionKey(pageId, QStringLiteral("x")), x);
    settings.setValue(positionKey(pageId, QStringLiteral("y")), y);
    settings.endGroup();
}

void PageGraphController::cachePositions(const QVariantMap& positions) const {
    QSettings settings;
    settings.beginGroup(QString::fromLatin1(kGraphPositionGroup));
    for (auto it = positions.cbegin(); it != positions.cend(); ++it) {
        const auto pos = it.value().toMap();
        if (it.key().isEmpty() || !pos.contains(QStringLiteral("x")) || !pos.contains(QStringLiteral("y"))) {
            continue;
        }
        settings.setValue(positionKey(it.key(), QStringLiteral("x")), pos.value(QStringLiteral("x")).toDouble());
        settings.setValue(positionKey(it.key(), QStringLiteral("y")), pos.value(QStringLiteral("y")).toDouble());
    }
    settings.endGroup();
}

void PageGraphController::clearCachedPositions(const QVariantList& nodes) const {
    QSettings settings;
    settings.beginGroup(QString::fromLatin1(kGraphPositionGroup));
    for (const auto& nodeValue : nodes) {
        const auto id = nodeValue.toMap().value(QStringLiteral("id")).toString();
        if (id.isEmpty()) {
            continue;
        }
        settings.remove(positionKey(id, QStringLiteral("x")));
        settings.remove(positionKey(id, QStringLiteral("y")));
    }
    settings.endGroup();
}

std::unique_ptr<IGraphLayout> PageGraphController::makeLayout(const QString& backend) const {
    if (backend == QStringLiteral("manual")) {
        return std::make_unique<ManualCachedLayout>();
    }
    if (backend == QStringLiteral("graphviz")) {
        return std::make_unique<GraphvizProcessLayout>();
    }
    return std::make_unique<ForceDirectedLayout>();
}

} // namespace zinc::ui::graph
