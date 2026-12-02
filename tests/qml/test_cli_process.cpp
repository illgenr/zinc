// Characterization tests for the legacy CLI (docs/application-api-inventory.md part 1).
// They run the real `zinc` binary against a temporary --db so main.cpp parsing, stdout bytes,
// stderr text and exit statuses are pinned before and after the application-service refactor.
#include <catch2/catch_test_macros.hpp>

#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QFile>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QTemporaryDir>

#include <functional>

#include "ui/DataStore.hpp"
#include "ui/cli/mutations.hpp"
#include "ui/controllers/DeveloperConsoleController.hpp"

#ifdef ZINC_APP_BINARY_PATH

namespace Catch {
template <>
struct StringMaker<QString> {
    static std::string convert(const QString& value) { return "\"" + value.toStdString() + "\""; }
};
} // namespace Catch

namespace {

struct Run {
    int exitCode = -1;
    QByteArray out;
    QByteArray err;
};

QString uuidPattern() {
    return QStringLiteral("[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}");
}

class ScopedDbEnv {
public:
    explicit ScopedDbEnv(const QString& path) : had_(qEnvironmentVariableIsSet("ZINC_DB_PATH")), old_(qEnvironmentVariable("ZINC_DB_PATH")) {
        qputenv("ZINC_DB_PATH", path.toUtf8());
    }
    ~ScopedDbEnv() {
        if (had_) qputenv("ZINC_DB_PATH", old_.toUtf8());
        else qunsetenv("ZINC_DB_PATH");
    }

private:
    bool had_;
    QString old_;
};

struct Cli {
    QTemporaryDir dir;
    QString db() const { return dir.filePath(QStringLiteral("cli.db")); }

    Run run(const QStringList& args, bool withDb = true, const QByteArray& input = {}, bool offscreen = true) const {
        QProcess process;
        auto env = QProcessEnvironment::systemEnvironment();
        if (offscreen) {
            env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
        } else {
            // No display and no platform override: `zinc api` must not need a GUI platform plugin.
            env.remove(QStringLiteral("QT_QPA_PLATFORM"));
            env.remove(QStringLiteral("DISPLAY"));
            env.remove(QStringLiteral("WAYLAND_DISPLAY"));
        }
        env.remove(QStringLiteral("ZINC_DB_PATH"));
        // Sockets and ownership claims go to a private folder, never to the user's real runtime directory.
        env.insert(QStringLiteral("ZINC_API_RUNTIME_DIR"), dir.filePath(QStringLiteral("runtime")));
        process.setProcessEnvironment(env);
        QStringList full;
        if (withDb) full << QStringLiteral("--db") << db();
        full << args;
        process.start(QStringLiteral(ZINC_APP_BINARY_PATH), full);
        REQUIRE(process.waitForStarted(10000));
        if (!input.isEmpty()) process.write(input);
        process.closeWriteChannel();
        REQUIRE(process.waitForFinished(60000));
        return Run{process.exitCode(), process.readAllStandardOutput(), process.readAllStandardError()};
    }

    // Seeds the database through the in-process store (same file the CLI will open).
    void seed(const std::function<void(zinc::ui::DataStore&)>& fn) const {
        ScopedDbEnv env(db());
        zinc::ui::DataStore store;
        REQUIRE(store.initialize());
        fn(store);
    }

    QString out(const QStringList& args) const {
        const auto r = run(args);
        REQUIRE(r.exitCode == 0);
        return QString::fromUtf8(r.out);
    }

    QString created(const QStringList& args) const {
        auto id = out(args);
        REQUIRE(id.endsWith(QLatin1Char('\n')));
        id.chop(1);
        REQUIRE(QRegularExpression(QStringLiteral("^") + uuidPattern() + QStringLiteral("$")).match(id).hasMatch());
        return id;
    }
};

// stderr without the store's and QML's diagnostic lines (those are not part of the pinned messages).
QString errText(const Run& run) {
    QString out;
    for (const auto& line : QString::fromUtf8(run.err).split(QLatin1Char('\n'))) {
        if (line.isEmpty() || line.startsWith(QStringLiteral("DataStore")) || line.startsWith(QStringLiteral("QML debugging"))) continue;
        out += line + QLatin1Char('\n');
    }
    return out;
}

Run failure(const Cli& cli, const QStringList& args) {
    const auto r = cli.run(args);
    CHECK(r.exitCode == 1);
    CHECK(r.out.isEmpty());
    return r;
}

} // namespace

TEST_CASE("CLI process: list on the default workspace", "[qml][cli-process][list]") {
    Cli cli;
    CHECK(cli.out({"list"}) == QStringLiteral(
        "My Notebook\n  - Getting Started\n  - Projects\n    - Work Project\n  - Personal\nTemplates\n  - Template Variables\n"));
    CHECK(cli.out({"list", "--ids"}) == QStringLiteral(
        "My Notebook (00000000-0000-0000-0000-000000000001)\n"
        "  - Getting Started (default-getting-started)\n"
        "  - Projects (default-projects)\n"
        "    - Work Project (default-work-project)\n"
        "  - Personal (default-personal)\n"
        "Templates (00000000-0000-0000-0000-000000000002)\n"
        "  - Template Variables (default-template-variables)\n"));
    CHECK(cli.out({"list", "--json"}) == QStringLiteral(
        "{\"notebooks\":[{\"name\":\"My Notebook\",\"pages\":[{\"children\":[],\"title\":\"Getting Started\"},"
        "{\"children\":[{\"children\":[],\"title\":\"Work Project\"}],\"title\":\"Projects\"},"
        "{\"children\":[],\"title\":\"Personal\"}]},{\"name\":\"Templates\",\"pages\":[{\"children\":[],\"title\":\"Template Variables\"}]}]}\n"));
    CHECK(cli.out({"list", "--json", "--ids"}) == QStringLiteral(
        "{\"notebooks\":[{\"name\":\"My Notebook\",\"notebookId\":\"00000000-0000-0000-0000-000000000001\",\"pages\":["
        "{\"children\":[],\"pageId\":\"default-getting-started\",\"title\":\"Getting Started\"},"
        "{\"children\":[{\"children\":[],\"pageId\":\"default-work-project\",\"title\":\"Work Project\"}],\"pageId\":\"default-projects\",\"title\":\"Projects\"},"
        "{\"children\":[],\"pageId\":\"default-personal\",\"title\":\"Personal\"}]},"
        "{\"name\":\"Templates\",\"notebookId\":\"00000000-0000-0000-0000-000000000002\",\"pages\":["
        "{\"children\":[],\"pageId\":\"default-template-variables\",\"title\":\"Template Variables\"}]}]}\n"));
    // Options are accepted by every command and --opt=value works.
    CHECK(cli.out({"list", "extra", "--id=ignored", "--name", "ignored"}) == cli.out({"list"}));
}

TEST_CASE("CLI process: empty workspace and loose notes", "[qml][cli-process][list][loose]") {
    Cli cli;
    CHECK(cli.out({"notebook-delete", "--id", "00000000-0000-0000-0000-000000000001", "--delete-pages"})
          == QStringLiteral("00000000-0000-0000-0000-000000000001\n"));
    CHECK(cli.out({"notebook-delete", "--id", "00000000-0000-0000-0000-000000000002", "--delete-pages"})
          == QStringLiteral("00000000-0000-0000-0000-000000000002\n"));
    const auto empty = cli.run({"list"});
    CHECK(empty.exitCode == 0);
    CHECK(empty.out.isEmpty());
    CHECK(cli.out({"list", "--json"}) == QStringLiteral("{\"notebooks\":[]}\n"));

    const auto loose = cli.created({"page-create", "--title", "  Loose One ", "--loose"});
    const auto child = cli.created({"page-create", "--title", "Loose Child", "--parent", loose});
    CHECK(cli.out({"list"}) == QStringLiteral("Loose Notes\n  - Loose One\n    - Loose Child\n"));
    CHECK(cli.out({"list", "--ids"}) == QStringLiteral("Loose Notes\n  - Loose One (%1)\n    - Loose Child (%2)\n").arg(loose, child));
    CHECK(cli.out({"list", "--json", "--ids"})
          == QStringLiteral("{\"looseNotes\":{\"pages\":[{\"children\":[{\"children\":[],\"pageId\":\"%2\",\"title\":\"Loose Child\"}],"
                            "\"pageId\":\"%1\",\"title\":\"Loose One\"}]},\"notebooks\":[]}\n").arg(loose, child));
    CHECK(cli.out({"list", "--json"})
          == QStringLiteral("{\"looseNotes\":{\"pages\":[{\"children\":[{\"children\":[],\"title\":\"Loose Child\"}],\"title\":\"Loose One\"}]},\"notebooks\":[]}\n"));
}

TEST_CASE("CLI process: note output and errors", "[qml][cli-process][note]") {
    Cli cli;
    QString plain, withNewline, empty, dupA, dupB;
    cli.seed([&](zinc::ui::DataStore& store) {
        plain = store.createPage(QStringLiteral("Plain"), QString(), QString(), 0, 0);
        withNewline = store.createPage(QStringLiteral("Newline"), QString(), QString(), 0, 0);
        empty = store.createPage(QStringLiteral("Empty"), QString(), QString(), 0, 0);
        dupA = store.createPage(QStringLiteral("Twin"), QString(), QString(), 0, 0);
        dupB = store.createPage(QStringLiteral("Twin"), QString(), QString(), 0, 0);
        REQUIRE(store.savePageContentMarkdown(plain, QStringLiteral("# Hello")));
        REQUIRE(store.savePageContentMarkdown(withNewline, QStringLiteral("Line\n")));
    });
    REQUIRE_FALSE(plain.isEmpty());

    CHECK(cli.out({"note", "--id", plain}) == QStringLiteral("# Hello\n"));
    CHECK(cli.out({"note", "--id", QStringLiteral("  %1  ").arg(plain)}) == QStringLiteral("# Hello\n"));
    CHECK(cli.out({"note", "--name", "Plain"}) == QStringLiteral("# Hello\n"));
    CHECK(cli.out({"note", "--name", " Plain "}) == QStringLiteral("# Hello\n"));
    CHECK(cli.out({"note", "--id", withNewline}) == QStringLiteral("Line\n"));
    CHECK(cli.out({"note", "--id", plain, "--html"}) == QStringLiteral("<h1>Hello</h1>\n"));
    CHECK(cli.out({"note", "--id", plain, "--json"}) == QStringLiteral("# Hello\n"));
    const auto emptyRun = cli.run({"note", "--id", empty});
    CHECK(emptyRun.exitCode == 0);
    CHECK(emptyRun.out.isEmpty());
    // The built-in page resolves by id and by name.
    CHECK(cli.out({"note", "--name", "Template Variables"}) == cli.out({"note", "--id", "default-template-variables"}));
    CHECK(cli.out({"note", "--id", "default-template-variables"}).endsWith(QLatin1Char('\n')));

    CHECK(errText(failure(cli, {"note", "--name", "Nope"})) == QStringLiteral("Page not found by name: Nope\n"));
    CHECK(errText(failure(cli, {"note", "--id", "missing"})) == QStringLiteral("Page not found: missing\n"));
    CHECK(errText(failure(cli, {"note", "--name", "Twin"})) == QStringLiteral("Multiple pages match name: Twin\n"));
    CHECK(errText(failure(cli, {"note", "--id", "a", "--name", "b"})) == QStringLiteral("Provide exactly one of --id or --name\n"));
    CHECK(errText(failure(cli, {"note"})) == QStringLiteral("Provide exactly one of --id or --name\n"));
    CHECK(errText(failure(cli, {"note", "--id", "   "})) == QStringLiteral("Provide exactly one of --id or --name\n"));
    // Case-sensitive exact match.
    CHECK(errText(failure(cli, {"note", "--name", "plain"})) == QStringLiteral("Page not found by name: plain\n"));
}

TEST_CASE("CLI process: notebook-create and notebook-delete", "[qml][cli-process][notebook]") {
    Cli cli;
    const auto id = cli.created({"notebook-create", "--name", "  Work  "});
    CHECK(cli.out({"list"}).contains(QStringLiteral("\nWork\n")));
    const auto json = cli.out({"notebook-create", "--name", "Two", "--json"});
    CHECK(QRegularExpression(QStringLiteral("^\\{\"notebookId\":\"") + uuidPattern() + QStringLiteral("\"\\}\n$")).match(json).hasMatch());

    CHECK(errText(failure(cli, {"notebook-create", "--name", "   "})) == QStringLiteral("Notebook name is required\n"));
    CHECK(errText(failure(cli, {"notebook-create"})) == QStringLiteral("Notebook name is required\n"));

    // Keep pages as loose notes.
    const auto page = cli.created({"page-create", "--title", "Inside", "--notebook", id});
    CHECK(cli.out({"list"}).contains(QStringLiteral("Work\n  - Inside\n")));
    CHECK(cli.out({"notebook-delete", "--id", QStringLiteral(" %1 ").arg(id)}) == id + QLatin1Char('\n'));
    CHECK(cli.out({"list"}).endsWith(QStringLiteral("Loose Notes\n  - Inside\n")));
    CHECK_FALSE(cli.out({"list"}).contains(QStringLiteral("\nWork\n")));

    // Delete the pages too.
    const auto second = cli.created({"notebook-create", "--name", "Gone"});
    cli.created({"page-create", "--title", "Doomed", "--notebook", second});
    CHECK(cli.out({"notebook-delete", "--id", second, "--delete-pages", "--json"})
          == QStringLiteral("{\"deleted\":true,\"notebookId\":\"%1\"}\n").arg(second));
    CHECK_FALSE(cli.out({"list"}).contains(QStringLiteral("Doomed")));
    CHECK(cli.out({"list"}).contains(QStringLiteral("Inside")));
    CHECK(page.size() > 0);

    CHECK(errText(failure(cli, {"notebook-delete", "--id", "nope"})) == QStringLiteral("Notebook not found: nope\n"));
    CHECK(errText(failure(cli, {"notebook-delete", "--id", id})) == QStringLiteral("Notebook not found: %1\n").arg(id));
    CHECK(errText(failure(cli, {"notebook-delete", "--id", "  "})) == QStringLiteral("Notebook id is required\n"));
    CHECK(errText(failure(cli, {"notebook-delete"})) == QStringLiteral("Notebook id is required\n"));
}

TEST_CASE("CLI process: page-create variants", "[qml][cli-process][page]") {
    Cli cli;
    const auto plain = cli.created({"page-create", "--title", " Plain "});
    CHECK(cli.out({"list"}).contains(QStringLiteral("My Notebook")));
    CHECK(cli.out({"list"}).contains(QStringLiteral("  - Plain\n")));

    const auto json = cli.out({"page-create", "--title", "J", "--json"});
    CHECK(QRegularExpression(QStringLiteral("^\\{\"pageId\":\"") + uuidPattern() + QStringLiteral("\"\\}\n$")).match(json).hasMatch());

    // A notebook id is not checked for existence: the page is stored with it and is then unlisted.
    const auto orphan = cli.created({"page-create", "--title", "Orphan", "--notebook", "no-such-notebook"});
    CHECK_FALSE(cli.out({"list"}).contains(QStringLiteral("Orphan")));
    CHECK(cli.out({"note", "--id", orphan}).isEmpty());

    const auto parent = cli.created({"page-create", "--title", "Parent", "--notebook", "00000000-0000-0000-0000-000000000002"});
    const auto child = cli.created({"page-create", "--title", "Kid", "--parent", parent});
    const auto grand = cli.created({"page-create", "--title", "Grand", "--parent", child});
    CHECK(cli.out({"list"}).contains(QStringLiteral("Templates\n  - Template Variables\n  - Parent\n    - Kid\n      - Grand\n")));
    // Duplicate sibling titles are not renamed.
    cli.created({"page-create", "--title", "Kid", "--parent", parent});
    CHECK(cli.out({"list"}).contains(QStringLiteral("    - Kid\n      - Grand\n    - Kid\n")));
    CHECK(grand.size() > 0);

    CHECK(errText(failure(cli, {"page-create"})) == QStringLiteral("Page title is required\n"));
    CHECK(errText(failure(cli, {"page-create", "--title", " "})) == QStringLiteral("Page title is required\n"));
    CHECK(errText(failure(cli, {"page-create", "--title", "x", "--parent", "nope"})) == QStringLiteral("Parent page not found: nope\n"));
    const auto both = QStringLiteral("Use either --parent OR (--notebook/--loose), not both\n");
    CHECK(errText(failure(cli, {"page-create", "--title", "x", "--parent", parent, "--notebook", "nb"})) == both);
    CHECK(errText(failure(cli, {"page-create", "--title", "x", "--parent", parent, "--loose"})) == both);
    // A blank parent or notebook counts as not given.
    cli.created({"page-create", "--title", "Blank", "--parent", " ", "--notebook", " "});
}

TEST_CASE("CLI process: page-delete", "[qml][cli-process][page-delete]") {
    Cli cli;
    const auto parent = cli.created({"page-create", "--title", "Parent"});
    const auto child = cli.created({"page-create", "--title", "Child", "--parent", parent});
    CHECK(cli.out({"page-delete", "--id", QStringLiteral(" %1 ").arg(parent)}) == parent + QLatin1Char('\n'));
    // The whole subtree went to Trash.
    CHECK_FALSE(cli.out({"list"}).contains(QStringLiteral("Parent")));
    CHECK_FALSE(cli.out({"list"}).contains(QStringLiteral("Child")));
    CHECK(errText(failure(cli, {"page-delete", "--id", child})) == QStringLiteral("Page not found: %1\n").arg(child));
    CHECK(errText(failure(cli, {"note", "--id", parent})) == QStringLiteral("Page not found: %1\n").arg(parent));

    const auto other = cli.created({"page-create", "--title", "Other"});
    CHECK(cli.out({"page-delete", "--id", other, "--json"}) == QStringLiteral("{\"deleted\":true,\"pageId\":\"%1\"}\n").arg(other));

    CHECK(errText(failure(cli, {"page-delete", "--id", "zz"})) == QStringLiteral("Page not found: zz\n"));
    CHECK(errText(failure(cli, {"page-delete", "--id", " "})) == QStringLiteral("Page id is required\n"));
    CHECK(errText(failure(cli, {"page-delete"})) == QStringLiteral("Page id is required\n"));
    // Built-in pages are silently ignored by the store, so the post-check reports the failure.
    CHECK(errText(failure(cli, {"page-delete", "--id", "default-template-variables"}))
          == QStringLiteral("Page delete did not persist\n"));
    CHECK(cli.out({"list"}).contains(QStringLiteral("Template Variables")));
}

TEST_CASE("CLI process: Qt option parsing and store failures", "[qml][cli-process][parsing]") {
    Cli cli;
    auto bogus = cli.run({"--bogus", "list"});
    CHECK(bogus.exitCode == 1);
    CHECK(bogus.out.isEmpty());
    CHECK(errText(bogus) == QStringLiteral("Zinc: Unknown option 'bogus'.\n"));
    auto missing = cli.run({"page-delete", "--id"});
    CHECK(missing.exitCode == 1);
    CHECK(missing.out.isEmpty());
    CHECK(errText(missing) == QStringLiteral("Zinc: Missing value after '--id'.\n"));

    const auto version = cli.run({"--version"});
    CHECK(version.exitCode == 0);
    CHECK(QString::fromUtf8(version.out).startsWith(QStringLiteral("Zinc ")));
    CHECK(cli.run({"-v", "list"}).out == version.out);
    const auto help = cli.run({"--help"});
    CHECK(help.exitCode == 0);
    CHECK(QString::fromUtf8(help.out).contains(QStringLiteral("Usage:")));
    CHECK(QString::fromUtf8(help.out).contains(QStringLiteral("--delete-pages")));
    CHECK(errText(help).isEmpty());

    // The store cannot open: a parent that is a regular file.
    QFile blocker(cli.dir.filePath(QStringLiteral("blocker")));
    REQUIRE(blocker.open(QIODevice::WriteOnly));
    blocker.close();
    const auto bad = cli.run({"--db", cli.dir.filePath(QStringLiteral("blocker/x.db")), "list"}, false);
    CHECK(bad.exitCode == 1);
    CHECK(bad.out.isEmpty());
    CHECK_FALSE(bad.err.isEmpty());
}

TEST_CASE("CLI functions: file pages cannot be deleted", "[qml][cli-process][page-delete][file-page]") {
    QTemporaryDir workspace, source;
    QFile file(source.filePath(QStringLiteral("notes.md")));
    REQUIRE(file.open(QIODevice::WriteOnly));
    file.write("# Notes\n");
    file.close();
    zinc::ui::DataStore store;
    if (!store.openAndRememberWorkspace(QUrl::fromLocalFile(workspace.path()))) SKIP("workspace could not be opened");
    const auto documentId = store.copyDocumentToWorkspace(QUrl::fromLocalFile(file.fileName()));
    REQUIRE_FALSE(documentId.isEmpty());
    const auto pageId = QStringLiteral("doc:") + documentId;
    REQUIRE_FALSE(store.getPage(pageId).isEmpty());
    const auto deleted = zinc::ui::delete_page(store, zinc::ui::DeletePageOptions{.pageId = pageId});
    REQUIRE(deleted.is_err());
    CHECK(deleted.unwrap_err().message == "Page delete did not persist");
    CHECK_FALSE(store.getPage(pageId).isEmpty());
}

TEST_CASE("Developer console: legacy output details", "[qml][developer-console][cli-process]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());
    zinc::ui::DeveloperConsoleController console;
    console.setDataStore(&store);

    CHECK(console.runCommand(QString()) == 0);
    CHECK(console.consoleText().isEmpty());
    CHECK(console.runCommand(QStringLiteral("zinc list --ids")) == 0);
    CHECK(console.consoleText().startsWith(QStringLiteral("> zinc list --ids\nMy Notebook (00000000-0000-0000-0000-000000000001)\n")));
    console.clearConsole();

    CHECK(console.runCommand(QStringLiteral("page-delete --id nope")) == 1);
    CHECK(console.consoleText() == QStringLiteral("> page-delete --id nope\nPage not found: nope\n"));
    console.clearConsole();
    CHECK(console.runCommand(QStringLiteral("bogus")) == 1);
    CHECK(console.consoleText() == QStringLiteral("> bogus\nUnknown command: bogus\n"));
    console.clearConsole();

    CHECK(console.runCommand(QStringLiteral("notebook-create --name \"Quoted Name\" --json")) == 0);
    CHECK(console.consoleText().contains(QStringLiteral("{\"notebookId\":\"")));
    console.clearConsole();

    // The console echoes the untrimmed id (the real CLI prints it trimmed).
    const auto pageId = store.createPage(QStringLiteral("Target"), QString(), QString(), 0, 0);
    REQUIRE_FALSE(pageId.isEmpty());
    CHECK(console.runCommand(QStringLiteral("page-delete --id \"  %1  \" --json").arg(pageId)) == 0);
    CHECK(console.consoleText() == QStringLiteral("> page-delete --id \"  %1  \" --json\n{\"deleted\":true,\"pageId\":\"  %1  \"}\n").arg(pageId));
    console.clearConsole();

    CHECK(console.runCommand(QStringLiteral("page-delete --id default-template-variables")) == 1);
    CHECK(console.consoleText() == QStringLiteral("> page-delete --id default-template-variables\nPage delete did not persist\n"));
}


// ---- zinc api (docs/application-api.md section 11) -----------------------------------------------

namespace {

QJsonObject parseLine(const QByteArray& out) {
    REQUIRE(out.endsWith('\n'));
    QJsonParseError error;
    const auto doc = QJsonDocument::fromJson(out.chopped(1), &error);
    REQUIRE(error.error == QJsonParseError::NoError);
    return doc.object();
}

Run api(const Cli& cli, const QByteArray& request, const QStringList& extra = {}, bool offscreen = false) {
    return cli.run(QStringList{QStringLiteral("api")} + extra, true, request, offscreen);
}

} // namespace

TEST_CASE("zinc api: describe, tree and exit statuses without a display", "[qml][cli-process][api]") {
    Cli cli;
    const auto describe = api(cli, R"({"apiVersion":1,"id":"d1","method":"api.describe"})");
    CHECK(describe.exitCode == 0);
    const auto described = parseLine(describe.out);
    CHECK(described.value("ok").toBool());
    CHECK(described.value("id").toString() == "d1");
    CHECK(described.value("workspace").toString() == "compatibility");
    const auto result = described.value("result").toObject();
    CHECK(result.value("mode").toString() == "headless");
    CHECK(result.value("operations").toArray().size() == 33);
    // Envelope keys keep the documented order (not Qt's sorted order).
    CHECK(describe.out.startsWith("{\"apiVersion\":1,\"id\":\"d1\",\"ok\":true,\"workspace\":\"compatibility\",\"result\":{"));

    const auto tree = api(cli, R"({"apiVersion":1,"id":"t1","method":"tree.get","params":{}})");
    CHECK(tree.exitCode == 0);
    const auto notebooks = parseLine(tree.out).value("result").toObject().value("notebooks").toArray();
    CHECK(notebooks.size() == 2);
    CHECK(notebooks.at(0).toObject().value("name").toString() == "My Notebook");

    // The CLI view of the same data is unchanged by the API existing.
    CHECK(cli.out({"list"}).startsWith(QStringLiteral("My Notebook\n")));
}

TEST_CASE("zinc api: operations, errors and exit codes", "[qml][cli-process][api]") {
    Cli cli;
    const auto created = api(cli, R"({"apiVersion":1,"id":"c1","method":"pages.create","params":{"title":"Via API","loose":true}})");
    CHECK(created.exitCode == 0);
    const auto pageId = parseLine(created.out).value("result").toObject().value("pageId").toString();
    CHECK_FALSE(pageId.isEmpty());
    CHECK(parseLine(created.out).value("result").toObject().value("durability").toString() == "persisted");
    CHECK(cli.out({"list"}).endsWith(QStringLiteral("Loose Notes\n  - Via API\n")));

    const auto got = api(cli, QStringLiteral(R"({"apiVersion":1,"id":"g1","method":"pages.get","params":{"title":"Via API"}})").toUtf8());
    CHECK(got.exitCode == 0);
    CHECK(parseLine(got.out).value("result").toObject().value("page").toObject().value("pageId").toString() == pageId);

    // exit 1: the operation ran and failed.
    const auto notFound = api(cli, R"({"apiVersion":1,"id":"n1","method":"pages.delete","params":{"pageId":"missing"}})");
    CHECK(notFound.exitCode == 1);
    CHECK(notFound.out == QByteArray("{\"apiVersion\":1,\"id\":\"n1\",\"ok\":false,\"workspace\":\"compatibility\",\"error\":"
                                     "{\"code\":\"not-found\",\"message\":\"Page not found: missing\","
                                     "\"details\":{\"id\":\"missing\",\"kind\":\"page\"}}}\n"));
    const auto builtIn = api(cli, R"({"apiVersion":1,"id":"b1","method":"pages.delete","params":{"pageId":"default-template-variables"}})");
    CHECK(builtIn.exitCode == 1);
    CHECK(parseLine(builtIn.out).value("error").toObject().value("code").toString() == "read-only");

    // exit 2: the request was rejected, nothing ran.
    const auto bad = api(cli, "not json");
    CHECK(bad.exitCode == 2);
    CHECK(bad.out == QByteArray("{\"apiVersion\":1,\"id\":null,\"ok\":false,\"error\":{\"code\":\"invalid-request\","
                                "\"message\":\"Request is not valid JSON\",\"details\":{}}}\n"));
    CHECK(api(cli, "").exitCode == 2);
    CHECK(api(cli, R"({"apiVersion":1,"id":"u","method":"pages.create","params":{"title":"x","bogus":1}})").exitCode == 2);
    CHECK(api(cli, R"({"apiVersion":1,"id":"u","method":"nope.nothing"})").exitCode == 2);
    CHECK(api(cli, R"({"apiVersion":2,"id":"u","method":"tree.get"})").exitCode == 2);
    CHECK(api(cli, R"({"apiVersion":1,"id":"u","method":"tree.get"})", {"extra"}).exitCode == 2);
    // Bad arguments say so on stderr only; stdout stays empty.
    const auto extra = api(cli, R"({"apiVersion":1,"id":"u","method":"tree.get"})", {"extra"});
    CHECK(extra.out.isEmpty());
    CHECK(QString::fromUtf8(extra.err).contains(QStringLiteral("unexpected argument")));

    // A request naming another workspace is refused and reports the actual token.
    const auto mismatch = api(cli, R"({"apiVersion":1,"id":"w1","method":"tree.get","workspace":"someone-else"})");
    CHECK(mismatch.exitCode == 3);
    const auto mismatchJson = parseLine(mismatch.out);
    CHECK(mismatchJson.value("workspace").toString() == "compatibility");
    CHECK(mismatchJson.value("error").toObject().value("details").toObject().value("reason").toString() == "mismatch");

    // Diagnostics (the store's log lines) never reach stdout.
    CHECK_FALSE(QString::fromUtf8(got.out).contains(QStringLiteral("DataStore")));
    CHECK(QString::fromUtf8(got.err).contains(QStringLiteral("DataStore")));
}

TEST_CASE("zinc api: pretty output and unavailable storage", "[qml][cli-process][api]") {
    Cli cli;
    const auto pretty = api(cli, R"({"apiVersion":1,"id":"p1","method":"tree.get","params":{"includeLoose":false}})", {"--pretty"});
    CHECK(pretty.exitCode == 0);
    CHECK(pretty.out.startsWith("{\n  \"apiVersion\": 1,\n  \"id\": \"p1\",\n  \"ok\": true,\n  \"workspace\": \"compatibility\",\n  \"result\": {"));
    CHECK(pretty.out.endsWith("\n}\n"));
    parseLine(pretty.out);

    QFile blocker(cli.dir.filePath(QStringLiteral("blocker")));
    REQUIRE(blocker.open(QIODevice::WriteOnly));
    blocker.close();
    const auto badDb = cli.dir.filePath(QStringLiteral("blocker/x.db"));
    const auto run = [&](const QByteArray& request) {
        return cli.run({QStringLiteral("api"), QStringLiteral("--db"), badDb}, false, request, false);
    };
    const auto unavailable = run(R"({"apiVersion":1,"id":"u1","method":"tree.get"})");
    CHECK(unavailable.exitCode == 3);
    CHECK(parseLine(unavailable.out).value("error").toObject().value("code").toString() == "workspace-unavailable");
    // api.describe still answers, with no workspace.
    const auto describe = run(R"({"apiVersion":1,"id":"u2","method":"api.describe"})");
    CHECK(describe.exitCode == 0);
    const auto json = parseLine(describe.out);
    CHECK(json.value("result").toObject().value("workspace").isNull());
    CHECK_FALSE(json.contains("workspace"));
    bool anyAvailable = false;
    for (const auto& op : json.value("result").toObject().value("operations").toArray()) {
        if (op.toObject().value("available").toBool()) anyAvailable = true;
        else {
            const auto name = op.toObject().value("name").toString();
            const bool missingCap = (name == "context.get" || name == "pages.open" || name == "selection.get");
            CHECK(op.toObject().value("unavailableReason").toString()
                  == (missingCap ? "missing-capability" : "no-workspace"));
        }
    }
    // Only api.describe itself is available without a workspace.
    CHECK(anyAvailable);
}

#endif // ZINC_APP_BINARY_PATH
