#include <catch2/catch_test_macros.hpp>

#include <QSignalSpy>
#include <algorithm>
#include <QVariantMap>

#include "ui/models/PageTreeModel.hpp"
#include "ui/models/VisibleRowsProxyModel.hpp"

namespace {

QVariantMap row(const QString& kind, const QString& id, int depth, bool expanded = true) {
    return QVariantMap{
        {QStringLiteral("kind"), kind},
        {kind == QStringLiteral("notebook") ? QStringLiteral("notebookId") : QStringLiteral("pageId"), id},
        {QStringLiteral("title"), id},
        {QStringLiteral("depth"), depth},
        {QStringLiteral("expanded"), expanded},
    };
}

// Source rows: 0 nb (collapsed), 1 a (hidden), 2 b (hidden), 3 top.
void fillCollapsedNotebook(zinc::ui::PageTreeModel& model) {
    model.append(row(QStringLiteral("notebook"), QStringLiteral("nb"), 0, false));
    model.append(row(QStringLiteral("page"), QStringLiteral("a"), 1));
    model.append(row(QStringLiteral("page"), QStringLiteral("b"), 1));
    model.append(row(QStringLiteral("page"), QStringLiteral("top"), 0));
    model.refreshDerivedState();
}

int sourceRowRole(const zinc::ui::VisibleRowsProxyModel& proxy) {
    return proxy.roleNames().key(QByteArrayLiteral("sourceRow"), -1);
}

} // namespace

TEST_CASE("VisibleRowsProxyModel: hides rows under collapsed parents", "[qml][model][pagetree]") {
    zinc::ui::PageTreeModel model;
    fillCollapsedNotebook(model);
    zinc::ui::VisibleRowsProxyModel proxy;
    proxy.setSourceModel(&model);

    REQUIRE(proxy.count() == 2);
    CHECK(proxy.mapToSourceRow(0) == 0);
    CHECK(proxy.mapToSourceRow(1) == 3);
    CHECK(proxy.mapToSourceRow(2) == -1);
    CHECK(proxy.mapFromSourceRow(0) == 0);
    CHECK(proxy.mapFromSourceRow(1) == -1);
    CHECK(proxy.mapFromSourceRow(3) == 1);
    CHECK(proxy.mapFromSourceRow(4) == -1);
    CHECK(proxy.data(proxy.index(1, 0), sourceRowRole(proxy)).toInt() == 3);
    CHECK(proxy.roleNames().key(QByteArrayLiteral("pageId"), -1) >= 0);
}

TEST_CASE("VisibleRowsProxyModel: expanding a parent shows its children", "[qml][model][pagetree]") {
    zinc::ui::PageTreeModel model;
    fillCollapsedNotebook(model);
    zinc::ui::VisibleRowsProxyModel proxy;
    proxy.setSourceModel(&model);
    QSignalSpy countSpy(&proxy, &zinc::ui::VisibleRowsProxyModel::countChanged);

    model.setProperty(0, QStringLiteral("expanded"), true);
    model.refreshDerivedState();

    REQUIRE(proxy.count() == 4);
    CHECK(countSpy.count() >= 1);
    CHECK(proxy.mapFromSourceRow(2) == 2);

    model.setProperty(0, QStringLiteral("expanded"), false);
    model.refreshDerivedState();
    CHECK(proxy.count() == 2);
}

TEST_CASE("VisibleRowsProxyModel: sourceRow follows hidden rows inserted above", "[qml][model][pagetree]") {
    zinc::ui::PageTreeModel model;
    fillCollapsedNotebook(model);
    zinc::ui::VisibleRowsProxyModel proxy;
    proxy.setSourceModel(&model);
    const int role = sourceRowRole(proxy);
    QSignalSpy dataSpy(&proxy, &QAbstractItemModel::dataChanged);

    model.insert(1, row(QStringLiteral("page"), QStringLiteral("c"), 1));
    model.refreshDerivedState();

    REQUIRE(proxy.count() == 2);
    CHECK(proxy.data(proxy.index(1, 0), role).toInt() == 4);
    const bool sourceRowsNotified = std::any_of(dataSpy.cbegin(), dataSpy.cend(), [role](const QList<QVariant>& args) {
        return args.at(2).value<QList<int>>().contains(role);
    });
    CHECK(sourceRowsNotified);
}
