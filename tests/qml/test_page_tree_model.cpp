#include <catch2/catch_test_macros.hpp>

#include <QVariantList>
#include <QVariantMap>

#include "ui/models/PageTreeModel.hpp"

namespace {

QVariantMap page(const QString& pageId,
                 const QString& title,
                 const QString& notebookId = {},
                 const QString& parentId = {},
                 int sortOrder = 0,
                 const QString& createdAt = {},
                 const QString& updatedAt = {},
                 bool isShared = false) {
    QVariantMap row;
    row.insert(QStringLiteral("pageId"), pageId);
    row.insert(QStringLiteral("title"), title);
    row.insert(QStringLiteral("notebookId"), notebookId);
    row.insert(QStringLiteral("parentId"), parentId);
    row.insert(QStringLiteral("sortOrder"), sortOrder);
    row.insert(QStringLiteral("createdAt"), createdAt);
    row.insert(QStringLiteral("updatedAt"), updatedAt);
    row.insert(QStringLiteral("isShared"), isShared);
    return row;
}

QVariantMap notebook(const QString& notebookId,
                     const QString& name,
                     int sortOrder = 0,
                     const QString& createdAt = {},
                     const QString& updatedAt = {}) {
    QVariantMap row;
    row.insert(QStringLiteral("notebookId"), notebookId);
    row.insert(QStringLiteral("name"), name);
    row.insert(QStringLiteral("sortOrder"), sortOrder);
    row.insert(QStringLiteral("createdAt"), createdAt);
    row.insert(QStringLiteral("updatedAt"), updatedAt);
    return row;
}

} // namespace

TEST_CASE("PageTreeModel: rebuild sorts and flattens tree rows", "[qml][model][pagetree]") {
    zinc::ui::PageTreeModel model;

    QVariantList pages;
    pages.append(page(QStringLiteral("page-z"), QStringLiteral("Zulu")));
    pages.append(page(QStringLiteral("page-a"), QStringLiteral("Alpha")));
    pages.append(page(QStringLiteral("child-b"), QStringLiteral("Bravo Child"), QStringLiteral("nb-1"), QStringLiteral("root-b")));
    pages.append(page(QStringLiteral("root-b"), QStringLiteral("Bravo Root"), QStringLiteral("nb-1")));

    QVariantList notebooks;
    notebooks.append(notebook(QStringLiteral("nb-2"), QStringLiteral("Zulu Book")));
    notebooks.append(notebook(QStringLiteral("nb-1"), QStringLiteral("Alpha Book")));

    model.rebuild(pages, notebooks, QVariantMap{}, QStringLiteral("alphabetical"));

    REQUIRE(model.count() == 6);
    REQUIRE(model.get(0).value(QStringLiteral("title")).toString() == QStringLiteral("Alpha"));
    REQUIRE(model.get(1).value(QStringLiteral("title")).toString() == QStringLiteral("Zulu"));
    REQUIRE(model.get(2).value(QStringLiteral("kind")).toString() == QStringLiteral("notebook"));
    REQUIRE(model.get(2).value(QStringLiteral("title")).toString() == QStringLiteral("Alpha Book"));
    REQUIRE(model.get(3).value(QStringLiteral("title")).toString() == QStringLiteral("Bravo Root"));
    REQUIRE(model.get(3).value(QStringLiteral("depth")).toInt() == 1);
    REQUIRE(model.get(3).value(QStringLiteral("hasChildren")).toBool() == true);
    REQUIRE(model.get(4).value(QStringLiteral("title")).toString() == QStringLiteral("Bravo Child"));
    REQUIRE(model.get(4).value(QStringLiteral("depth")).toInt() == 2);
    REQUIRE(model.get(5).value(QStringLiteral("title")).toString() == QStringLiteral("Zulu Book"));
}

TEST_CASE("PageTreeModel: collapsed ancestors hide descendants", "[qml][model][pagetree]") {
    zinc::ui::PageTreeModel model;

    QVariantList pages;
    pages.append(page(QStringLiteral("root"), QStringLiteral("Root")));
    pages.append(page(QStringLiteral("child"), QStringLiteral("Child"), {}, QStringLiteral("root")));

    QVariantMap expanded;
    expanded.insert(QStringLiteral("page:root"), false);

    model.rebuild(pages, QVariantList{}, expanded, QStringLiteral("alphabetical"));

    REQUIRE(model.count() == 2);
    REQUIRE(model.get(0).value(QStringLiteral("hasChildren")).toBool() == true);
    REQUIRE(model.get(0).value(QStringLiteral("rowVisible")).toBool() == true);
    REQUIRE(model.get(1).value(QStringLiteral("rowVisible")).toBool() == false);

    model.setProperty(0, QStringLiteral("expanded"), true);
    model.refreshDerivedState();

    REQUIRE(model.get(1).value(QStringLiteral("rowVisible")).toBool() == true);
}

TEST_CASE("PageTreeModel: shared root pages are grouped at the bottom", "[qml][model][pagetree]") {
    zinc::ui::PageTreeModel model;

    QVariantList pages;
    pages.append(page(QStringLiteral("shared-a"), QStringLiteral("Aardvark"), {}, {}, 0, {}, {}, true));
    pages.append(page(QStringLiteral("local-z"), QStringLiteral("Zulu")));

    QVariantList notebooks;
    notebooks.append(notebook(QStringLiteral("local-book"), QStringLiteral("Local Book")));

    model.rebuild(pages, notebooks, QVariantMap{}, QStringLiteral("alphabetical"));

    REQUIRE(model.count() == 3);
    REQUIRE(model.get(0).value(QStringLiteral("pageId")).toString() == QStringLiteral("local-z"));
    REQUIRE(model.get(1).value(QStringLiteral("notebookId")).toString() == QStringLiteral("local-book"));
    REQUIRE(model.get(2).value(QStringLiteral("pageId")).toString() == QStringLiteral("shared-a"));
    REQUIRE(model.get(2).value(QStringLiteral("isShared")).toBool());
}

TEST_CASE("PageTreeModel: fully shared notebooks are grouped below local notebooks", "[qml][model][pagetree]") {
    zinc::ui::PageTreeModel model;

    QVariantList pages;
    pages.append(page(QStringLiteral("shared-child"),
                      QStringLiteral("Shared Child"),
                      QStringLiteral("shared-book"),
                      {},
                      0,
                      {},
                      {},
                      true));
    pages.append(page(QStringLiteral("local-child"), QStringLiteral("Local Child"), QStringLiteral("local-book")));

    QVariantList notebooks;
    notebooks.append(notebook(QStringLiteral("shared-book"), QStringLiteral("A Shared Book")));
    notebooks.append(notebook(QStringLiteral("local-book"), QStringLiteral("Zulu Local Book")));

    model.rebuild(pages, notebooks, QVariantMap{}, QStringLiteral("alphabetical"));

    REQUIRE(model.count() == 4);
    REQUIRE(model.get(0).value(QStringLiteral("notebookId")).toString() == QStringLiteral("local-book"));
    REQUIRE(model.get(2).value(QStringLiteral("notebookId")).toString() == QStringLiteral("shared-book"));
    REQUIRE(model.get(2).value(QStringLiteral("isShared")).toBool());
}
