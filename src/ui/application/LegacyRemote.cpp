#include "ui/application/LegacyRemote.hpp"

#include <QJsonDocument>
#include <QJsonObject>

#include <functional>

#include "application/Operations.hpp"
#include "ui/Cmark.hpp"
#include "ui/application/ApiRouting.hpp"

namespace zinc::ui {

namespace {

QString line(const QJsonObject& obj) {
    return QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact)) + QLatin1Char('\n');
}

LegacyRoute done(int exitCode, QString out, QString err = {}) {
    LegacyRoute r;
    r.kind = LegacyRoute::Kind::Done;
    r.exitCode = exitCode;
    r.out = std::move(out);
    r.err = std::move(err);
    return r;
}

// Routes `method`; on a remote success calls `format(result)` for the stdout text.
LegacyRoute route(const QString& method, const QJsonObject& params,
                  const std::function<LegacyRoute(const QJsonObject&)>& format) {
    application::ParsedRequest request;
    request.apiVersion = application::kApiVersion;
    request.id = QStringLiteral("cli-1");
    request.method = method;
    request.params = params;
    auto routed = routeRequest(request, routingOptionsFromEnvironment());
    if (routed.kind == RoutedOutcome::Kind::Headless) {
        LegacyRoute r;
        r.kind = LegacyRoute::Kind::Local;
        r.claim = std::move(routed.claim);
        return r;
    }
    if (!routed.response.ok) {
        // Historical form: the message alone on stderr, exit status 1.
        return done(1, {}, routed.response.error.message + QLatin1Char('\n'));
    }
    return format(routed.response.result);
}

} // namespace

LegacyRoute legacy_list(const ListTreeOptions& options, bool json) {
    return route(QStringLiteral("tree.get"), QJsonObject{{QStringLiteral("includeLoose"), options.includeLooseNotes}},
                 [&](const QJsonObject& result) {
                     const auto tree = application::treeFromJson(result);
                     if (!tree) return done(1, {}, QStringLiteral("The running Zinc sent an unreadable tree\n")); // i18n-ignore: legacy CLI text stays English
                     return done(0, json ? format_tree_json(*tree, options) : format_tree(*tree, options));
                 });
}

LegacyRoute legacy_note(const NoteOptions& options) {
    QJsonObject params;
    if (!options.pageId.isEmpty()) params.insert(QStringLiteral("pageId"), options.pageId);
    if (!options.name.isEmpty()) params.insert(QStringLiteral("title"), options.name);
    return route(QStringLiteral("pages.get"), params, [&](const QJsonObject& result) {
        const auto kind = result.value(QStringLiteral("page")).toObject().value(QStringLiteral("kind")).toString();
        // Historical quirk kept: a file page printed nothing.
        const auto markdown = kind == QLatin1String("file") ? QString() : result.value(QStringLiteral("markdown")).toString();
        auto text = options.html ? Cmark().toHtml(markdown) : markdown;
        if (!text.isEmpty() && !text.endsWith(QLatin1Char('\n'))) text += QLatin1Char('\n');
        return done(0, text);
    });
}

LegacyRoute legacy_notebook_create(const CreateNotebookOptions& options, bool json) {
    return route(QStringLiteral("notebooks.create"), QJsonObject{{QStringLiteral("name"), options.name}},
                 [&](const QJsonObject& result) {
                     const auto id = result.value(QStringLiteral("notebookId")).toString();
                     return done(0, json ? line(QJsonObject{{QStringLiteral("notebookId"), id}}) : id + QLatin1Char('\n'));
                 });
}

LegacyRoute legacy_notebook_delete(const DeleteNotebookOptions& options, bool json) {
    return route(QStringLiteral("notebooks.delete"),
                 QJsonObject{{QStringLiteral("notebookId"), options.notebookId}, {QStringLiteral("deletePages"), options.deletePages}},
                 [&](const QJsonObject&) {
                     const auto id = options.notebookId.trimmed();
                     if (json) return done(0, line(QJsonObject{{QStringLiteral("notebookId"), id}, {QStringLiteral("deleted"), true}}));
                     return done(0, id.isEmpty() ? QString() : id + QLatin1Char('\n'));
                 });
}

LegacyRoute legacy_page_create(const CreatePageOptions& options, bool json) {
    QJsonObject params{{QStringLiteral("title"), options.title}};
    if (!options.notebookId.isEmpty()) params.insert(QStringLiteral("notebookId"), options.notebookId);
    if (!options.parentPageId.isEmpty()) params.insert(QStringLiteral("parentPageId"), options.parentPageId);
    if (options.loose) params.insert(QStringLiteral("loose"), true);
    return route(QStringLiteral("pages.create"), params, [&](const QJsonObject& result) {
        const auto id = result.value(QStringLiteral("pageId")).toString();
        return done(0, json ? line(QJsonObject{{QStringLiteral("pageId"), id}}) : id + QLatin1Char('\n'));
    });
}

LegacyRoute legacy_page_delete(const DeletePageOptions& options, bool json) {
    return route(QStringLiteral("pages.delete"), QJsonObject{{QStringLiteral("pageId"), options.pageId}},
                 [&](const QJsonObject&) {
                     const auto id = options.pageId.trimmed();
                     if (json) return done(0, line(QJsonObject{{QStringLiteral("pageId"), id}, {QStringLiteral("deleted"), true}}));
                     return done(0, id.isEmpty() ? QString() : id + QLatin1Char('\n'));
                 });
}

} // namespace zinc::ui
