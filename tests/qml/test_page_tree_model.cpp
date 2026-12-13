#include <catch2/catch_test_macros.hpp>

#include <QLocale>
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

QVariantMap incomingSharedPage(const QString& pageId,
                               const QString& title,
                               const QString& ownerContactId,
                               const QString& ownerName,
                               const QString& sourcePageId,
                               const QString& sourceNotebookId = {},
                               const QString& sourceNotebookName = {},
                               const QString& sourceParentPageId = {}) {
    auto row = page(pageId, title, {}, {}, 0, {}, {}, true);
    row.insert(QStringLiteral("isIncomingSharedPage"), true);
    row.insert(QStringLiteral("shareOwnerContactId"), ownerContactId);
    row.insert(QStringLiteral("shareOwnerName"), ownerName);
    row.insert(QStringLiteral("sourcePageId"), sourcePageId);
    row.insert(QStringLiteral("shareSourceNotebookId"), sourceNotebookId);
    row.insert(QStringLiteral("shareSourceNotebookName"), sourceNotebookName);
    row.insert(QStringLiteral("shareSourceParentPageId"), sourceParentPageId);
    return row;
}

// One "<depth> <kind> <pageId or title>" line per row, for asserting tree layout at a glance.
QStringList outline(const zinc::ui::PageTreeModel& model) {
    QStringList lines;
    for (int i = 0; i < model.count(); ++i) {
        const auto row = model.get(i);
        const auto id = row.value(QStringLiteral("pageId")).toString();
        lines.append(QString::number(row.value(QStringLiteral("depth")).toInt()) + QLatin1Char(' ')
                     + row.value(QStringLiteral("kind")).toString() + QLatin1Char(' ')
                     + (id.isEmpty() ? row.value(QStringLiteral("title")).toString() : id));
    }
    return lines;
}

QVariantMap outgoingGrant(const QString& kind, const QString& id, const QString& contactId,
                          const QString& displayName) {
    return QVariantMap{
        {QStringLiteral("kind"), kind},
        {QStringLiteral("id"), id},
        {QStringLiteral("contactId"), contactId},
        {QStringLiteral("displayName"), displayName},
        {QStringLiteral("accessMode"), QStringLiteral("edit")},
    };
}

} // namespace

TEST_CASE("PageTreeModel: reset publishes final descendant visibility", "[qml][model][pagetree][performance]") {
    zinc::ui::PageTreeModel model;
    bool resetObserved = false;
    QObject::connect(&model, &QAbstractItemModel::modelReset, &model, [&]() {
        resetObserved = true;
        REQUIRE(model.count() == 2);
        CHECK(model.get(0).value(QStringLiteral("hasChildren")).toBool());
        CHECK_FALSE(model.get(1).value(QStringLiteral("rowVisible")).toBool());
    });
    model.rebuild({page("child", "Child", "nb")}, {notebook("nb", "Notebook")},
                  {{QStringLiteral("notebook:nb"), false}}, QStringLiteral("alphabetical"));
    CHECK(resetObserved);
}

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

TEST_CASE("PageTreeModel: remote-authored workspace pages remain in the local tree", "[qml][model][pagetree]") {
    zinc::ui::PageTreeModel model;

    QVariantList pages;
    pages.append(page(QStringLiteral("shared-a"), QStringLiteral("Aardvark"), {}, {}, 0, {}, {}, true));
    pages.append(page(QStringLiteral("local-z"), QStringLiteral("Zulu")));

    QVariantList notebooks;
    notebooks.append(notebook(QStringLiteral("local-book"), QStringLiteral("Local Book")));

    model.rebuild(pages, notebooks, QVariantMap{}, QStringLiteral("alphabetical"));

    REQUIRE(model.count() == 3);
    REQUIRE(model.get(0).value(QStringLiteral("pageId")).toString() == QStringLiteral("shared-a"));
    REQUIRE(model.get(1).value(QStringLiteral("pageId")).toString() == QStringLiteral("local-z"));
    REQUIRE(model.get(2).value(QStringLiteral("notebookId")).toString() == QStringLiteral("local-book"));
}

TEST_CASE("PageTreeModel: incoming shares are grouped by owner and source hierarchy", "[qml][model][pagetree][share]") {
    zinc::ui::PageTreeModel model;

    QVariantList pages;
    pages.append(page(QStringLiteral("local-page"), QStringLiteral("Local Page")));
    pages.append(incomingSharedPage(QStringLiteral("alice-loose"), QStringLiteral("Loose Page"),
                                    QStringLiteral("alice-id"), QStringLiteral("Alice"),
                                    QStringLiteral("alice-source-loose")));
    pages.append(incomingSharedPage(QStringLiteral("alice-root"), QStringLiteral("Project Root"),
                                    QStringLiteral("alice-id"), QStringLiteral("Alice"),
                                    QStringLiteral("alice-source-root"), QStringLiteral("alice-notebook"),
                                    QStringLiteral("Project Notes")));
    pages.append(incomingSharedPage(QStringLiteral("alice-child"), QStringLiteral("Project Child"),
                                    QStringLiteral("alice-id"), QStringLiteral("Alice"),
                                    QStringLiteral("alice-source-child"), QStringLiteral("alice-notebook"),
                                    QStringLiteral("Project Notes"), QStringLiteral("alice-source-root")));
    pages.append(incomingSharedPage(QStringLiteral("bob-page"), QStringLiteral("Bob Page"),
                                    QStringLiteral("bob-id"), QStringLiteral("Bob"),
                                    QStringLiteral("bob-source")));

    QVariantList notebooks;

    model.rebuild(pages, notebooks, QVariantMap{}, QStringLiteral("alphabetical"));

    CHECK(outline(model) == QStringList{
        QStringLiteral("0 page local-page"),
        QStringLiteral("0 shared-root Shared"),
        QStringLiteral("1 shared-direction Shared with me"),
        QStringLiteral("2 shared-user Alice"),
        QStringLiteral("3 page alice-loose"),
        QStringLiteral("3 shared-notebook Project Notes"),
        QStringLiteral("4 page alice-root"),
        QStringLiteral("5 page alice-child"),
        QStringLiteral("2 shared-user Bob"),
        QStringLiteral("3 page bob-page"),
    });
}

TEST_CASE("PageTreeModel: revoked incoming shares are hidden", "[qml][model][pagetree][share]") {
    zinc::ui::PageTreeModel model;

    auto revoked = incomingSharedPage(
        QStringLiteral("revoked-page"), QStringLiteral("Revoked Page"),
        QStringLiteral("alice-id"), QStringLiteral("Alice"),
        QStringLiteral("alice-source-revoked"));
    revoked.insert(QStringLiteral("shareState"), QStringLiteral("revoked"));

    QVariantList pages;
    pages.append(page(QStringLiteral("local-page"), QStringLiteral("Local Page")));
    pages.append(revoked);

    model.rebuild(pages, QVariantList{}, QVariantMap{}, QStringLiteral("alphabetical"));

    REQUIRE(model.count() == 1);
    REQUIRE(model.get(0).value(QStringLiteral("pageId")).toString()
            == QStringLiteral("local-page"));
}

TEST_CASE("PageTreeModel: nameless source notebooks do not create shared notebook rows",
          "[qml][model][pagetree][share][privacy]") {
    zinc::ui::PageTreeModel model;

    QVariantList pages;
    pages.append(incomingSharedPage(
        QStringLiteral("shared-page"), QStringLiteral("Shared Page"),
        QStringLiteral("alice-id"), QStringLiteral("Alice"),
        QStringLiteral("source-page"), QStringLiteral("private-notebook"), QString()));

    model.rebuild(pages, QVariantList{}, QVariantMap{}, QStringLiteral("alphabetical"));

    CHECK(outline(model) == QStringList{
        QStringLiteral("0 shared-root Shared"),
        QStringLiteral("1 shared-direction Shared with me"),
        QStringLiteral("2 shared-user Alice"),
        QStringLiteral("3 page shared-page"),
    });
}

TEST_CASE("PageTreeModel: numeric title sort compares whole numbers", "[qml][model][pagetree][sort]") {
    const QVariantList pages{
        page(QStringLiteral("p42"), QStringLiteral("Chapter 42")),
        page(QStringLiteral("p9"), QStringLiteral("Chapter 9")),
        page(QStringLiteral("p100"), QStringLiteral("chapter 100")),
        page(QStringLiteral("p10"), QStringLiteral("Chapter 10")),
        page(QStringLiteral("p09"), QStringLiteral("Chapter 09b")),
        page(QStringLiteral("intro"), QStringLiteral("Appendix")),
    };
    const auto titles = [](const zinc::ui::PageTreeModel& model) {
        QStringList result;
        for (int i = 0; i < model.count(); ++i) result.append(model.get(i).value(QStringLiteral("title")).toString());
        return result;
    };

    zinc::ui::PageTreeModel model;
    REQUIRE_FALSE(model.numericTitleSort());
    model.rebuild(pages, {}, {}, QStringLiteral("alphabetical"));
    CHECK(titles(model) == QStringList{QStringLiteral("Appendix"), QStringLiteral("Chapter 09b"),
                                       QStringLiteral("Chapter 10"), QStringLiteral("chapter 100"),
                                       QStringLiteral("Chapter 42"), QStringLiteral("Chapter 9")});

    model.setNumericTitleSort(true);
    model.rebuild(pages, {}, {}, QStringLiteral("alphabetical"));
    CHECK(titles(model) == QStringList{QStringLiteral("Appendix"), QStringLiteral("Chapter 9"),
                                       QStringLiteral("Chapter 09b"), QStringLiteral("Chapter 10"),
                                       QStringLiteral("Chapter 42"), QStringLiteral("chapter 100")});
}

TEST_CASE("PageTreeModel: alphabetical sort follows the UI locale", "[qml][model][pagetree][sort][i18n]") {
    struct RestoreEnglish {
        ~RestoreEnglish() { QLocale::setDefault(QLocale(QLocale::English, QLocale::UnitedStates)); }
    } restore;
    const QVariantList pages{
        page(QStringLiteral("orn"), QStringLiteral("Örn")),
        page(QStringLiteral("zebra"), QStringLiteral("Zebra")),
        page(QStringLiteral("ch10"), QStringLiteral("第10章")),
        page(QStringLiteral("ch2"), QStringLiteral("第２章")),
    };
    const auto titles = [](const zinc::ui::PageTreeModel& model) {
        QStringList result;
        for (int i = 0; i < model.count(); ++i) result.append(model.get(i).value(QStringLiteral("title")).toString());
        return result;
    };

    for (const bool numeric : {false, true}) {
        INFO("numeric " << numeric);
        zinc::ui::PageTreeModel model;
        model.setNumericTitleSort(numeric);
        QLocale::setDefault(QLocale(QLocale::Swedish, QLocale::Sweden));
        model.rebuild(pages, {}, {}, QStringLiteral("alphabetical"));
        const auto swedish = titles(model);
        CHECK(swedish.indexOf(QStringLiteral("Zebra")) < swedish.indexOf(QStringLiteral("Örn")));

        QLocale::setDefault(QLocale(QLocale::German, QLocale::Germany));
        model.rebuild(pages, {}, {}, QStringLiteral("alphabetical"));
        const auto german = titles(model);
        CHECK(german.indexOf(QStringLiteral("Örn")) < german.indexOf(QStringLiteral("Zebra")));
    }

    // Full-width digits count as numbers in the numeric sort.
    QLocale::setDefault(QLocale(QLocale::Japanese, QLocale::Japan));
    zinc::ui::PageTreeModel model;
    model.setNumericTitleSort(true);
    model.rebuild(pages, {}, {}, QStringLiteral("alphabetical"));
    const auto japanese = titles(model);
    CHECK(japanese.indexOf(QStringLiteral("第２章")) < japanese.indexOf(QStringLiteral("第10章")));
}

TEST_CASE("PageTreeModel: shared-only mode hides local pages, notebooks and files", "[qml][model][pagetree][share]") {
    QVariantList pages;
    pages.append(page(QStringLiteral("local-page"), QStringLiteral("Local Page")));
    pages.append(page(QStringLiteral("nb-page"), QStringLiteral("Notebook Page"), QStringLiteral("nb")));
    pages.append(incomingSharedPage(QStringLiteral("alice-page"), QStringLiteral("Alice Page"),
                                    QStringLiteral("alice-id"), QStringLiteral("Alice"),
                                    QStringLiteral("alice-source")));
    const QVariantList notebooks{notebook(QStringLiteral("nb"), QStringLiteral("Notebook"))};
    QVariantMap filesRoot;
    filesRoot.insert(QStringLiteral("kind"), QStringLiteral("files-root"));
    filesRoot.insert(QStringLiteral("notebookId"), QStringLiteral("files-root"));
    filesRoot.insert(QStringLiteral("title"), QStringLiteral("Files"));
    const QVariantList workspaceRows{filesRoot};

    zinc::ui::PageTreeModel model;
    REQUIRE_FALSE(model.sharedOnly());
    model.rebuild(pages, notebooks, QVariantMap{}, QStringLiteral("alphabetical"), workspaceRows);
    REQUIRE(model.count() == 8);

    model.setSharedOnly(true);
    model.rebuild(pages, notebooks, QVariantMap{}, QStringLiteral("alphabetical"), workspaceRows);
    CHECK(outline(model) == QStringList{
        QStringLiteral("0 shared-root Shared"),
        QStringLiteral("1 shared-direction Shared with me"),
        QStringLiteral("2 shared-user Alice"),
        QStringLiteral("3 page alice-page"),
    });
}

TEST_CASE("PageTreeModel: shared pages first moves the shared section above local rows",
          "[qml][model][pagetree][share]") {
    QVariantList pages;
    pages.append(page(QStringLiteral("local-page"), QStringLiteral("Local Page")));
    pages.append(page(QStringLiteral("nb-page"), QStringLiteral("Notebook Page"), QStringLiteral("nb")));
    pages.append(incomingSharedPage(QStringLiteral("alice-page"), QStringLiteral("Alice Page"),
                                    QStringLiteral("alice-id"), QStringLiteral("Alice"),
                                    QStringLiteral("alice-source")));
    const QVariantList notebooks{notebook(QStringLiteral("nb"), QStringLiteral("Notebook"))};
    QVariantMap filesRoot;
    filesRoot.insert(QStringLiteral("kind"), QStringLiteral("files-root"));
    filesRoot.insert(QStringLiteral("notebookId"), QStringLiteral("files-root"));
    filesRoot.insert(QStringLiteral("title"), QStringLiteral("Files"));
    const QVariantList workspaceRows{filesRoot};
    const auto kinds = [](const zinc::ui::PageTreeModel& model) {
        QStringList result;
        for (int i = 0; i < model.count(); ++i) {
            const auto row = model.get(i);
            const auto id = row.value(QStringLiteral("pageId")).toString();
            result.append(id.isEmpty() ? row.value(QStringLiteral("kind")).toString() : id);
        }
        return result;
    };

    zinc::ui::PageTreeModel model;
    REQUIRE_FALSE(model.sharedPagesFirst());
    model.rebuild(pages, notebooks, QVariantMap{}, QStringLiteral("alphabetical"), workspaceRows);
    CHECK(kinds(model) == QStringList{QStringLiteral("local-page"), QStringLiteral("notebook"),
                                      QStringLiteral("nb-page"), QStringLiteral("shared-root"),
                                      QStringLiteral("shared-direction"), QStringLiteral("shared-user"),
                                      QStringLiteral("alice-page"), QStringLiteral("files-root")});

    model.setSharedPagesFirst(true);
    model.rebuild(pages, notebooks, QVariantMap{}, QStringLiteral("alphabetical"), workspaceRows);
    CHECK(kinds(model) == QStringList{QStringLiteral("shared-root"), QStringLiteral("shared-direction"),
                                      QStringLiteral("shared-user"), QStringLiteral("alice-page"),
                                      QStringLiteral("local-page"), QStringLiteral("notebook"),
                                      QStringLiteral("nb-page"), QStringLiteral("files-root")});
    REQUIRE(model.get(2).value(QStringLiteral("hasChildren")).toBool());
    REQUIRE(model.get(5).value(QStringLiteral("hasChildren")).toBool());
}

TEST_CASE("PageTreeModel: outgoing shares are grouped under Shared by me per contact",
          "[qml][model][pagetree][share]") {
    QVariantList pages;
    pages.append(page(QStringLiteral("lists"), QStringLiteral("Shared Lists"), QStringLiteral("nb")));
    pages.append(page(QStringLiteral("grocery"), QStringLiteral("Grocery List"), QStringLiteral("nb"),
                      QStringLiteral("lists")));
    pages.append(page(QStringLiteral("private"), QStringLiteral("Private"), QStringLiteral("nb")));
    pages.append(page(QStringLiteral("solo-child"), QStringLiteral("Solo Child"), QStringLiteral("nb"),
                      QStringLiteral("private")));
    pages.append(incomingSharedPage(QStringLiteral("bob-page"), QStringLiteral("Bob Page"),
                                    QStringLiteral("bob-id"), QStringLiteral("Bob"),
                                    QStringLiteral("bob-source")));
    const QVariantList notebooks{notebook(QStringLiteral("nb"), QStringLiteral("Notebook")),
                                 notebook(QStringLiteral("team"), QStringLiteral("Team"))};
    const QVariantList outgoing{
        outgoingGrant(QStringLiteral("page"), QStringLiteral("grocery"), QStringLiteral("alice-id"), QStringLiteral("Alice")),
        outgoingGrant(QStringLiteral("page"), QStringLiteral("lists"), QStringLiteral("alice-id"), QStringLiteral("Alice")),
        // A child shared without its parent sits directly under the contact.
        outgoingGrant(QStringLiteral("page"), QStringLiteral("solo-child"), QStringLiteral("alice-id"), QStringLiteral("Alice")),
        outgoingGrant(QStringLiteral("notebook"), QStringLiteral("team"), QStringLiteral("alice-id"), QStringLiteral("Alice")),
        outgoingGrant(QStringLiteral("page"), QStringLiteral("lists"), QStringLiteral("carol-id"), QStringLiteral("Carol")),
        // Grants for pages that no longer exist are skipped.
        outgoingGrant(QStringLiteral("page"), QStringLiteral("missing"), QStringLiteral("carol-id"), QStringLiteral("Carol")),
    };

    zinc::ui::PageTreeModel model;
    model.setSharedPagesFirst(true);
    model.rebuild(pages, notebooks, QVariantMap{}, QStringLiteral("alphabetical"), {}, outgoing);

    CHECK(outline(model) == QStringList{
        QStringLiteral("0 shared-root Shared"),
        QStringLiteral("1 shared-direction Shared with me"),
        QStringLiteral("2 shared-user Bob"),
        QStringLiteral("3 page bob-page"),
        QStringLiteral("1 shared-direction Shared by me"),
        QStringLiteral("2 shared-user Alice"),
        QStringLiteral("3 shared-out-notebook Team"),
        QStringLiteral("3 shared-out-page lists"),
        QStringLiteral("4 shared-out-page grocery"),
        QStringLiteral("3 shared-out-page solo-child"),
        QStringLiteral("2 shared-user Carol"),
        QStringLiteral("3 shared-out-page lists"),
        QStringLiteral("0 notebook Notebook"),
        QStringLiteral("1 page private"),
        QStringLiteral("2 page solo-child"),
        QStringLiteral("1 page lists"),
        QStringLiteral("2 page grocery"),
        QStringLiteral("0 notebook Team"),
    });

    // Outgoing rows reference local pages but need their own expansion keys and stay out of page lookups.
    const auto aliceLists = model.get(7);
    const auto carolLists = model.get(11);
    CHECK(aliceLists.value(QStringLiteral("title")).toString() == QStringLiteral("Shared Lists"));
    CHECK(aliceLists.value(QStringLiteral("notebookId")).toString()
          != carolLists.value(QStringLiteral("notebookId")).toString());
    CHECK(model.get(5).value(QStringLiteral("notebookId")).toString()
          != model.get(2).value(QStringLiteral("notebookId")).toString());
    CHECK(model.get(6).value(QStringLiteral("entry")).toMap().value(QStringLiteral("notebookId")).toString()
          == QStringLiteral("team"));

    // Without incoming shares, only the outgoing branch is shown.
    pages.removeLast();
    model.rebuild(pages, notebooks, QVariantMap{}, QStringLiteral("alphabetical"), {}, outgoing);
    CHECK(outline(model).mid(0, 3) == QStringList{
        QStringLiteral("0 shared-root Shared"),
        QStringLiteral("1 shared-direction Shared by me"),
        QStringLiteral("2 shared-user Alice"),
    });

    // Shared-only mode keeps outgoing shares even though local pages are hidden.
    model.setSharedOnly(true);
    model.rebuild(pages, notebooks, QVariantMap{}, QStringLiteral("alphabetical"), {}, outgoing);
    CHECK(model.count() == 9);
    CHECK(model.get(8).value(QStringLiteral("pageId")).toString() == QStringLiteral("lists"));
}

TEST_CASE("PageTreeModel: outgoing shared notebooks list their pages and subpages",
          "[qml][model][pagetree][share]") {
    const QVariantList notebooks{notebook(QStringLiteral("docs"), QStringLiteral("ZincDocs"))};
    const QVariantList pages{
        page(QStringLiteral("alpha"), QStringLiteral("Alpha"), QStringLiteral("docs")),
        page(QStringLiteral("child"), QStringLiteral("Child"), QStringLiteral("docs"),
             QStringLiteral("alpha")),
        page(QStringLiteral("beta"), QStringLiteral("Beta"), QStringLiteral("docs")),
    };
    const QVariantList outgoing{
        outgoingGrant(QStringLiteral("notebook"), QStringLiteral("docs"), QStringLiteral("alice-id"), QStringLiteral("Alice")),
        // Already included via the notebook grant to Alice; must not be duplicated at depth 3.
        outgoingGrant(QStringLiteral("page"), QStringLiteral("beta"), QStringLiteral("alice-id"), QStringLiteral("Alice")),
        // Shared with Bob as a notebook too, to verify independent expansion keys.
        outgoingGrant(QStringLiteral("notebook"), QStringLiteral("docs"), QStringLiteral("bob-id"), QStringLiteral("Bob")),
        // Shared with Carol as an individual page only; still appears at depth 3 under Carol.
        outgoingGrant(QStringLiteral("page"), QStringLiteral("beta"), QStringLiteral("carol-id"), QStringLiteral("Carol")),
    };

    zinc::ui::PageTreeModel model;
    model.setSharedPagesFirst(true);
    model.rebuild(pages, notebooks, QVariantMap{}, QStringLiteral("alphabetical"), {}, outgoing);

    CHECK(outline(model) == QStringList{
        QStringLiteral("0 shared-root Shared"),
        QStringLiteral("1 shared-direction Shared by me"),
        QStringLiteral("2 shared-user Alice"),
        QStringLiteral("3 shared-out-notebook ZincDocs"),
        QStringLiteral("4 shared-out-page alpha"),
        QStringLiteral("5 shared-out-page child"),
        QStringLiteral("4 shared-out-page beta"),
        QStringLiteral("2 shared-user Bob"),
        QStringLiteral("3 shared-out-notebook ZincDocs"),
        QStringLiteral("4 shared-out-page alpha"),
        QStringLiteral("5 shared-out-page child"),
        QStringLiteral("4 shared-out-page beta"),
        QStringLiteral("2 shared-user Carol"),
        QStringLiteral("3 shared-out-page beta"),
        QStringLiteral("0 notebook ZincDocs"),
        QStringLiteral("1 page alpha"),
        QStringLiteral("2 page child"),
        QStringLiteral("1 page beta"),
    });

    const auto aliceDocs = model.get(3);
    const auto bobDocs = model.get(8);
    CHECK(aliceDocs.value(QStringLiteral("hasChildren")).toBool());
    CHECK(bobDocs.value(QStringLiteral("hasChildren")).toBool());
    CHECK(aliceDocs.value(QStringLiteral("notebookId")).toString()
          != bobDocs.value(QStringLiteral("notebookId")).toString());

    // Collapsing Alice's shared notebook hides only Alice's rows, leaving Bob's expanded.
    model.setProperty(3, QStringLiteral("expanded"), false);
    model.refreshDerivedState();
    CHECK_FALSE(model.get(4).value(QStringLiteral("rowVisible")).toBool());
    CHECK_FALSE(model.get(5).value(QStringLiteral("rowVisible")).toBool());
    CHECK_FALSE(model.get(6).value(QStringLiteral("rowVisible")).toBool());
    CHECK(model.get(9).value(QStringLiteral("rowVisible")).toBool());
    CHECK(model.get(10).value(QStringLiteral("rowVisible")).toBool());
    CHECK(model.get(11).value(QStringLiteral("rowVisible")).toBool());

    model.setProperty(3, QStringLiteral("expanded"), true);
    model.refreshDerivedState();
    CHECK(model.get(4).value(QStringLiteral("rowVisible")).toBool());
    CHECK(model.get(5).value(QStringLiteral("rowVisible")).toBool());
    CHECK(model.get(6).value(QStringLiteral("rowVisible")).toBool());

    // Shared-only mode still includes pages under outgoing shared notebooks.
    model.setSharedOnly(true);
    model.rebuild(pages, notebooks, QVariantMap{}, QStringLiteral("alphabetical"), {}, outgoing);
    CHECK(outline(model) == QStringList{
        QStringLiteral("0 shared-root Shared"),
        QStringLiteral("1 shared-direction Shared by me"),
        QStringLiteral("2 shared-user Alice"),
        QStringLiteral("3 shared-out-notebook ZincDocs"),
        QStringLiteral("4 shared-out-page alpha"),
        QStringLiteral("5 shared-out-page child"),
        QStringLiteral("4 shared-out-page beta"),
        QStringLiteral("2 shared-user Bob"),
        QStringLiteral("3 shared-out-notebook ZincDocs"),
        QStringLiteral("4 shared-out-page alpha"),
        QStringLiteral("5 shared-out-page child"),
        QStringLiteral("4 shared-out-page beta"),
        QStringLiteral("2 shared-user Carol"),
        QStringLiteral("3 shared-out-page beta"),
    });
}
