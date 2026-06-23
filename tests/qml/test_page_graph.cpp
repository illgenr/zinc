#include "ui/graph/PageGraph.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>

using namespace zinc::ui::graph;

namespace {

QVariantMap page(const QString& id, const QString& title, const QString& notebookId = QStringLiteral("notebook-a")) {
    return QVariantMap{
        {QStringLiteral("pageId"), id},
        {QStringLiteral("notebookId"), notebookId},
        {QStringLiteral("title"), title},
    };
}

bool hasNode(const PageGraph& graph, const QString& id) {
    return std::any_of(graph.nodes.cbegin(), graph.nodes.cend(), [&](const PageNode& node) {
        return node.id == id;
    });
}

bool hasEdge(const PageGraph& graph, const QString& sourceId, const QString& targetId) {
    return std::any_of(graph.edges.cbegin(), graph.edges.cend(), [&](const PageEdge& edge) {
        return edge.sourceId == sourceId && edge.targetId == targetId;
    });
}

const PageNode* findNode(const PageGraph& graph, const QString& id) {
    const auto it = std::find_if(graph.nodes.cbegin(), graph.nodes.cend(), [&](const PageNode& node) {
        return node.id == id;
    });
    return it == graph.nodes.cend() ? nullptr : &(*it);
}

} // namespace

TEST_CASE("PageGraph: notebook graph includes all current-notebook pages", "[qml][graph]") {
    const QVariantList pages{
        page(QStringLiteral("current"), QStringLiteral("Current")),
        page(QStringLiteral("outgoing"), QStringLiteral("Outgoing")),
        page(QStringLiteral("backlink"), QStringLiteral("Backlink")),
        page(QStringLiteral("unrelated"), QStringLiteral("Unrelated")),
        page(QStringLiteral("other-notebook"), QStringLiteral("Other Notebook"), QStringLiteral("notebook-b")),
    };

    const auto graph = buildLocalPageGraph(pages, QStringLiteral("current"), false, 0, [](const QString& id) {
        if (id == QStringLiteral("current")) {
            return QStringLiteral("[Outgoing](zinc://page/outgoing)");
        }
        if (id == QStringLiteral("backlink")) {
            return QStringLiteral("[Current](zinc://page/current)");
        }
        return QString();
    });

    REQUIRE(graph.nodes.size() == 4);
    REQUIRE(hasNode(graph, QStringLiteral("current")));
    REQUIRE(hasNode(graph, QStringLiteral("outgoing")));
    REQUIRE(hasNode(graph, QStringLiteral("backlink")));
    REQUIRE(hasNode(graph, QStringLiteral("unrelated")));
    REQUIRE_FALSE(hasNode(graph, QStringLiteral("other-notebook")));
    REQUIRE(hasEdge(graph, QStringLiteral("current"), QStringLiteral("outgoing")));
    REQUIRE(hasEdge(graph, QStringLiteral("backlink"), QStringLiteral("current")));

    const auto* current = findNode(graph, QStringLiteral("current"));
    const auto* outgoing = findNode(graph, QStringLiteral("outgoing"));
    const auto* backlink = findNode(graph, QStringLiteral("backlink"));
    REQUIRE(current != nullptr);
    REQUIRE(outgoing != nullptr);
    REQUIRE(backlink != nullptr);
    CHECK(current->current);
    CHECK(current->pinned);
    CHECK(outgoing->outgoing);
    CHECK_FALSE(outgoing->backlink);
    CHECK(backlink->backlink);
    CHECK_FALSE(backlink->outgoing);
}

TEST_CASE("PageGraph: all notebooks graph widens page scope", "[qml][graph]") {
    const QVariantList pages{
        page(QStringLiteral("current"), QStringLiteral("Current"), QStringLiteral("notebook-a")),
        page(QStringLiteral("same-notebook"), QStringLiteral("Same Notebook"), QStringLiteral("notebook-a")),
        page(QStringLiteral("other-notebook"), QStringLiteral("Other Notebook"), QStringLiteral("notebook-b")),
    };

    const auto graph = buildLocalPageGraph(pages, QStringLiteral("current"), true, 0, [](const QString&) {
        return QString();
    });

    REQUIRE(graph.nodes.size() == 3);
    CHECK(hasNode(graph, QStringLiteral("current")));
    CHECK(hasNode(graph, QStringLiteral("same-notebook")));
    CHECK(hasNode(graph, QStringLiteral("other-notebook")));
}

TEST_CASE("PageGraph: large scopes can skip link extraction", "[qml][graph]") {
    const QVariantList pages{
        page(QStringLiteral("current"), QStringLiteral("Current"), QStringLiteral("notebook-a")),
        page(QStringLiteral("linked"), QStringLiteral("Linked"), QStringLiteral("notebook-a")),
    };
    int contentReads = 0;

    const auto graph = buildLocalPageGraph(pages, QStringLiteral("current"), false, 1, [&](const QString&) {
        ++contentReads;
        return QStringLiteral("[Linked](zinc://page/linked)");
    });

    REQUIRE(graph.nodes.size() == 2);
    CHECK(graph.edges.isEmpty());
    CHECK(contentReads == 0);
}

TEST_CASE("PageGraph: force layout preserves pinned previous positions", "[qml][graph]") {
    const QVector<PageNode> nodes{
        PageNode{.id = QStringLiteral("current"), .title = QStringLiteral("Current"), .current = true, .pinned = true},
        PageNode{.id = QStringLiteral("linked"), .title = QStringLiteral("Linked")},
    };
    const QVector<PageEdge> edges{
        PageEdge{QStringLiteral("current"), QStringLiteral("linked")},
    };
    const QHash<QString, QPointF> previous{
        {QStringLiteral("current"), QPointF(42.0, 24.0)},
    };

    const auto positions = ForceDirectedLayout(20).layout(nodes, edges, previous);

    REQUIRE(positions.contains(QStringLiteral("current")));
    REQUIRE(positions.contains(QStringLiteral("linked")));
    CHECK(positions.value(QStringLiteral("current")) == QPointF(42.0, 24.0));
    CHECK(positions.value(QStringLiteral("linked")) != QPointF());
}

TEST_CASE("PageGraph: manual layout reuses cached positions", "[qml][graph]") {
    const QVector<PageNode> nodes{
        PageNode{.id = QStringLiteral("a"), .title = QStringLiteral("A")},
        PageNode{.id = QStringLiteral("b"), .title = QStringLiteral("B")},
    };
    const QHash<QString, QPointF> previous{
        {QStringLiteral("a"), QPointF(10.0, 20.0)},
        {QStringLiteral("b"), QPointF(30.0, 40.0)},
    };

    const auto positions = ManualCachedLayout().layout(nodes, {}, previous);

    CHECK(positions.value(QStringLiteral("a")) == QPointF(10.0, 20.0));
    CHECK(positions.value(QStringLiteral("b")) == QPointF(30.0, 40.0));
}
