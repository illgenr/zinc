#include "ui/DataStore.hpp"
#include "ui/WorkspaceDirectory.hpp"
#include "ui/MarkdownBlocks.hpp"
#include <QDateTime>
#include <QElapsedTimer>
#include <QTimeZone>
#include <QCoreApplication>
#include <QEventLoop>
#include <QPointer>
#include <QSqlQuery>
#include <QSqlError>
#include <QStandardPaths>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QCryptographicHash>
#include <QSettings>
#include <QSet>
#include <QDebug>
#include <QHash>
#include <QSignalBlocker>
#include <QRegularExpression>
#include <QStringConverter>
#include <QTextStream>
#include <QUuid>
#include <algorithm>
#include <iterator>
#include <array>
#include <numeric>
#include <tuple>
#include <optional>

#include "core/three_way_merge.hpp"
#include "network/hello_policy.hpp"
#include "network/sync_trace.hpp"
#include "ui/Cmark.hpp"
#include "ui/LocaleManager.hpp"
#include "ui/PageSyncDelta.hpp"
#include "ui/TemplateMacros.hpp"
#include "ui/TextDiff.hpp"
#include "ui/UserProfile.hpp"

static void initDefaultPagesResource() {
    Q_INIT_RESOURCE(zinc_default_pages);
}

namespace zinc::ui {

DataStore* DataStore::sharedInstance(QObject* parent) {
    static QPointer<DataStore> instance = nullptr;

    if (!instance) {
        QObject* resolvedParent = parent ? parent : QCoreApplication::instance();
        instance = new DataStore(resolvedParent);
    } else if (parent && (instance->parent() == nullptr || instance->parent() == QCoreApplication::instance())) {
        instance->setParent(parent);
    }

    return instance;
}

namespace {

constexpr const char* kSettingsStartupMode = "ui/startup_mode";
constexpr const char* kSettingsStartupFixedPageId = "ui/startup_fixed_page_id";
constexpr const char* kSettingsLastViewedPageId = "ui/last_viewed_page_id";
constexpr const char* kSettingsEditorMode = "ui/editor_mode";
constexpr const char* kSettingsLastViewedCursorPageId = "ui/last_viewed_cursor_page_id";
constexpr const char* kSettingsLastViewedCursorBlockIndex = "ui/last_viewed_cursor_block_index";
constexpr const char* kSettingsLastViewedCursorPos = "ui/last_viewed_cursor_pos";
constexpr const char* kSettingsExportLastFolder = "ui/export_last_folder";
constexpr const char* kSettingsPageTreeExpansionState = "ui/page_tree_expansion_state";
constexpr const char* kSettingsDatabasePath = "storage/database_path";
constexpr const char* kSettingsDeviceName = "sync/device_name";
constexpr const char* kSettingsUserDisplayName = "user/display_name";
constexpr const char* kSettingsUserDisplayNameAliases = "user/display_name_aliases";
constexpr const char* kSettingsUserProfileColor = "user/profile_color";
constexpr const char* kSettingsUserAvatar = "user/avatar";
constexpr qint64 kDeleteConflictSkewToleranceMs = 1000;
constexpr auto kDefaultPagesSeedTimestamp = "1900-01-01 00:00:00.000";
const QString kDefaultPageIcon = QStringLiteral("📄");

const QStringList kWindowGeometryKeys{QStringLiteral("x"), QStringLiteral("y"),
                                      QStringLiteral("width"), QStringLiteral("height")};

QString local_ui_state_path() {
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)
        + QStringLiteral("/ui-state.ini");
}

std::unique_ptr<QSettings> local_ui_state_settings() {
    const auto path = local_ui_state_path();
    if (QFileInfo::exists(path) && !QFileInfo(path).isFile()) return nullptr;
    return std::make_unique<QSettings>(path, QSettings::IniFormat);
}

QString normalize_page_icon(const QVariant& value) {
    const auto icon = value.toString().trimmed();
    return icon.isEmpty() ? kDefaultPageIcon : icon.left(16);
}
constexpr auto kDefaultNotebookId = "00000000-0000-0000-0000-000000000001";
// Seeded with the default pages. The name stays English in every language because PageTree finds
// templates by it (templatesNotebookName).
constexpr auto kTemplatesNotebookId = "00000000-0000-0000-0000-000000000002";
constexpr auto kTemplatesNotebookName = "Templates"; // i18n-ignore: notebook looked up by name
// Saved REPL scripts (ReplScriptStore) live here. Same scheme as Templates: a fixed ID, found by
// name first, English in every language.
constexpr auto kScriptsNotebookId = "00000000-0000-0000-0000-000000000003";
constexpr auto kScriptsNotebookName = "Scripts"; // i18n-ignore: notebook looked up by name
// Built-in pages ship with the app: they cannot be edited, renamed, moved or deleted on their own,
// and their content is refreshed from the resources at startup.
constexpr auto kTemplateVariablesPageId = "default-template-variables";
constexpr auto kTemplateVariablesFile = "Templates/Template_Variables.md"; // i18n-ignore: resource path

bool is_built_in_page(const QString& pageId) {
    return pageId == QLatin1String(kTemplateVariablesPageId);
}

// Tree saves rewrite every row they are given and delete the rest; built-in pages take part in neither.
QVariantList without_built_in_pages(const QVariantList& pages) {
    QVariantList out;
    out.reserve(pages.size());
    std::copy_if(pages.cbegin(), pages.cend(), std::back_inserter(out), [](const QVariant& page) {
        return !is_built_in_page(page.toMap().value(QStringLiteral("pageId")).toString());
    });
    return out;
}
// Seed text in the UI language (decision 31): the user's to rename afterwards.
QString default_notebook_name() {
    //: Name of the notebook created on first run, which holds the default pages.
    return DataStore::tr("My Notebook");
}

// The resource folder with the default pages for `language`: `default_pages/<language>/` when
// `languageFolders` has one, else the English `default_pages/` (L5.1). Each holds `My_Notebook/`
// and `Templates/` with the same file names.
QString default_pages_folder(const QString& language, const QStringList& languageFolders) {
    QStringList available{QStringLiteral("en")};
    available += languageFolders;
    const auto match = resolveLanguage(language, {}, available);
    return match == QStringLiteral("en")
        ? QStringLiteral(":/zinc/default_pages/")
        : QStringLiteral(":/zinc/default_pages/%1/").arg(match);
}

QString default_pages_folder_for_ui_language() {
    auto folders = QDir(QStringLiteral(":/zinc/default_pages")).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    folders.removeAll(QStringLiteral("My_Notebook"));
    folders.removeAll(QStringLiteral("Templates"));
    return default_pages_folder(LocaleManager::instance().language(), folders);
}

QString now_timestamp_utc() {
    return QDateTime::currentDateTimeUtc().toString("yyyy-MM-dd HH:mm:ss.zzz");
}

// Content-only MD5 used to validate content patch bases on receive; collision
// resistance is not required here.
QString content_markdown_hash(const QString& content) {
    return QString::fromLatin1(
        QCryptographicHash::hash(content.toUtf8(), QCryptographicHash::Md5).toHex());
}

QString current_device_name() {
    QSettings settings;
    const auto name = settings.value(QString::fromLatin1(kSettingsDeviceName)).toString().trimmed();
    return name.isEmpty() ? QStringLiteral("This Device") : name; // i18n-ignore: advertised to peers
}

QString configured_user_name() {
    QSettings settings;
    return settings.value(QString::fromLatin1(kSettingsUserDisplayName)).toString().trimmed();
}

QString normalized_user_name(const QString& name) {
    const auto trimmed = name.trimmed();
    return trimmed.isEmpty() ? current_device_name() : trimmed;
}

QString current_user_name() {
    return normalized_user_name(configured_user_name());
}

QStringList local_author_aliases(QSettings& settings) {
    QStringList aliases = settings.value(QString::fromLatin1(kSettingsUserDisplayNameAliases)).toStringList();
    aliases.removeAll(QString());
    aliases.removeDuplicates();
    return aliases;
}

void add_local_author_alias(QSettings& settings, const QString& name) {
    const auto normalized = normalized_user_name(name);
    auto aliases = local_author_aliases(settings);
    if (!aliases.contains(normalized)) {
        aliases.append(normalized);
        settings.setValue(QString::fromLatin1(kSettingsUserDisplayNameAliases), aliases);
    }
}

QSet<QString> local_author_names() {
    QSettings settings;
    QSet<QString> names;
    names.insert(current_user_name());
    names.insert(current_device_name());
    for (const auto& alias : local_author_aliases(settings)) {
        const auto normalized = alias.trimmed();
        if (!normalized.isEmpty()) {
            names.insert(normalized);
        }
    }
    return names;
}

bool page_authors_are_shared(const QString& createdBy,
                             const QString& lastUpdatedBy,
                             const QSet<QString>& localAuthors) {
    const auto created = createdBy.trimmed();
    const auto updated = lastUpdatedBy.trimmed();
    if (!created.isEmpty() && !localAuthors.contains(created)) return true;
    if (!updated.isEmpty() && !localAuthors.contains(updated)) return true;
    return false;
}

// View-only incoming shares and built-in pages refuse local edits.
bool page_is_read_only(const QSqlDatabase& database, const QString& pageId) {
    if (pageId.isEmpty()) return false;
    if (is_built_in_page(pageId)) return true;
    QSqlQuery query(database);
    query.prepare(R"SQL(
        SELECT 1
        FROM incoming_page_shares
        WHERE page_id = ? AND state = 'active' AND access_mode = 'view'
    )SQL");
    query.addBindValue(pageId);
    return query.exec() && query.next();
}

int normalize_startup_mode(int mode) {
    return (mode == 1) ? 1 : 0;
}

int normalize_editor_mode(int mode) {
    return (mode == 1) ? 1 : 0;
}

QString normalize_export_format(const QString& format) {
    const auto f = format.trimmed().toLower();
    if (f == QStringLiteral("markdown") || f == QStringLiteral("md")) return QStringLiteral("markdown");
    if (f == QStringLiteral("html") || f == QStringLiteral("htm")) return QStringLiteral("html");
    return {};
}

QString read_utf8_text_file_or_empty(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        qWarning() << "DataStore: Failed to open default page resource:" << path;
        return QStringLiteral("");
    }
    auto bytes = file.readAll();
    // Trim UTF-8 BOM when present.
    if (bytes.size() >= 3 &&
        static_cast<unsigned char>(bytes[0]) == 0xEF &&
        static_cast<unsigned char>(bytes[1]) == 0xBB &&
        static_cast<unsigned char>(bytes[2]) == 0xBF) {
        bytes = bytes.mid(3);
    }
    return QString::fromUtf8(bytes);
}

QString default_notebook_id_if_exists(QSqlDatabase& db) {
    QSqlQuery q(db);
    q.prepare("SELECT 1 FROM notebooks WHERE id = ? LIMIT 1");
    q.addBindValue(QString::fromLatin1(kDefaultNotebookId));
    if (q.exec() && q.next()) {
        return QString::fromLatin1(kDefaultNotebookId);
    }
    return QStringLiteral("");
}

bool is_fresh_database_for_default_seeding(QSqlDatabase& db) {
    QSqlQuery q(db);
    if (!q.exec("SELECT COUNT(*) FROM pages")) return false;
    if (!q.next()) return false;
    if (q.value(0).toInt() != 0) return false;
    q.finish();

    if (!q.exec("SELECT COUNT(*) FROM deleted_pages")) return false;
    if (!q.next()) return false;
    if (q.value(0).toInt() != 0) return false;
    q.finish();

    if (!q.exec("SELECT COUNT(*) FROM deleted_notebooks")) return false;
    if (!q.next()) return false;
    if (q.value(0).toInt() != 0) return false;
    q.finish();

    // Pages in Trash mean the user has used this database (missing before migration 29).
    if (q.exec("SELECT COUNT(*) FROM trashed_pages") && q.next() && q.value(0).toInt() != 0) return false;

    return true;
}

QString sanitize_path_component(const QString& input) {
    const auto trimmed = input.trimmed();
    if (trimmed.isEmpty()) return {};

    QString out;
    out.reserve(trimmed.size());
    bool lastUnderscore = false;
    for (const auto ch : trimmed) {
        const bool alnum = ch.isLetterOrNumber();
        const bool allowedPunct = (ch == QLatin1Char('_')) || (ch == QLatin1Char('-')) || (ch == QLatin1Char(' '));
        if (alnum) {
            out += ch;
            lastUnderscore = false;
            continue;
        }
        if (allowedPunct) {
            if (!lastUnderscore) {
                out += QLatin1Char('_');
                lastUnderscore = true;
            }
            continue;
        }
        if (!lastUnderscore) {
            out += QLatin1Char('_');
            lastUnderscore = true;
        }
    }

    out = out.trimmed();
    while (out.endsWith(QLatin1Char('_'))) out.chop(1);
    while (out.startsWith(QLatin1Char('_'))) out.remove(0, 1);
    if (out.size() > 80) out = out.left(80);
    return out;
}

QString sanitize_export_component(const QString& input) {
    const auto trimmed = input.trimmed();
    if (trimmed.isEmpty()) return {};

    QString out;
    out.reserve(trimmed.size());

    auto push_space = [&]() {
        if (out.isEmpty()) return;
        if (out.endsWith(QLatin1Char(' '))) return;
        out += QLatin1Char(' ');
    };

    for (const auto ch : trimmed) {
        const bool safe =
            ch.isLetterOrNumber() ||
            ch == QLatin1Char('-') ||
            ch == QLatin1Char('_') ||
            ch == QLatin1Char('.') ||
            ch == QLatin1Char(' ');
        if (safe) {
            if (ch == QLatin1Char(' ')) {
                push_space();
            } else {
                out += ch;
            }
            continue;
        }

        // Replace common illegal filesystem characters and other punctuation with a single space.
        // This keeps the exported names readable while still being broadly cross-platform safe.
        push_space();
    }

    out = out.trimmed();
    while (out.endsWith(QLatin1Char('.'))) out.chop(1);
    while (out.endsWith(QLatin1Char(' '))) out.chop(1);

    if (out == QStringLiteral(".") || out == QStringLiteral("..")) return {};
    return out;
}

QString unique_with_counter_suffix(const QString& base, const QSet<QString>& used) {
    if (base.isEmpty()) return {};
    if (!used.contains(base)) return base;
    for (int i = 2;; ++i) {
        const auto candidate = QStringLiteral("%1 (%2)").arg(base).arg(i);
        if (!used.contains(candidate)) return candidate;
    }
}

QString unique_file_name_for_stem(const QString& stem, const QString& extension, const QSet<QString>& used) {
    if (stem.isEmpty() || extension.isEmpty()) return {};
    const auto base = stem + QLatin1Char('.') + extension;
    if (!used.contains(base)) return base;
    for (int i = 2;; ++i) {
        const auto candidate = QStringLiteral("%1 (%2).%3").arg(stem).arg(i).arg(extension);
        if (!used.contains(candidate)) return candidate;
    }
}

bool write_text_file(const QString& filePath, const QString& text, QString* outError) {
    QSaveFile f(filePath);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) {
        if (outError) *outError = f.errorString();
        return false;
    }
    QTextStream stream(&f);
    stream.setEncoding(QStringConverter::Utf8);
    stream << text;
    stream.flush();
    if (stream.status() != QTextStream::Ok) {
        if (outError) *outError = DataStore::tr("Write failed");
        return false;
    }
    if (!f.commit()) {
        if (outError) *outError = f.errorString();
        return false;
    }
    return true;
}

QString html_document_for_page(const QString& title,
                               const QString& markdown,
                               const QString& pageId,
                               const QString& notebookId,
                               const QHash<QString, QString>& pageIdToFileName,
                               const QVariantMap& pageTitles) {
    const Cmark cmark;
    const auto render_task_list_checkboxes = [](const QString& html) -> QString {
        if (html.isEmpty()) return html;

        static const QRegularExpression re(QStringLiteral(R"(<li>(\s*(?:<p>)?)\s*\[( |x|X)\]\s*)"));

        QString out;
        out.reserve(html.size());

        int last = 0;
        auto it = re.globalMatch(html);
        while (it.hasNext()) {
            const auto m = it.next();
            out += html.mid(last, m.capturedStart(0) - last);

            const auto prefix = m.captured(1);
            const auto marker = m.captured(2);
            const bool checked = (marker == QStringLiteral("x")) || (marker == QStringLiteral("X"));
            const auto checkbox = checked
                ? QStringLiteral("<input type=\"checkbox\" checked disabled onclick=\"return false\" /> ")
                : QStringLiteral("<input type=\"checkbox\" disabled onclick=\"return false\" /> ");

            out += QStringLiteral("<li>") + prefix + checkbox;
            last = m.capturedEnd(0);
        }
        out += html.mid(last);
        return out;
    };

    const auto rewrite_page_links = [&](const QString& html) -> QString {
        if (html.isEmpty()) return html;
        if (pageIdToFileName.isEmpty()) return html;

        static const QRegularExpression re(QStringLiteral(R"(href=\"zinc://page/([^\"]+)\")"));

        QString out;
        out.reserve(html.size());
        int last = 0;
        auto it = re.globalMatch(html);
        while (it.hasNext()) {
            const auto m = it.next();
            out += html.mid(last, m.capturedStart(0) - last);
            const auto pageId = m.captured(1);
            const auto fileName = pageIdToFileName.value(pageId);
            if (!fileName.isEmpty()) {
                out += QStringLiteral("href=\"") + fileName.toHtmlEscaped() + QLatin1Char('"');
            } else {
                out += m.captured(0);
            }
            last = m.capturedEnd(0);
        }
        out += html.mid(last);
        return out;
    };

    auto body = cmark.toHtml(markdown, pageTitles);
    body = render_task_list_checkboxes(body);
    body = rewrite_page_links(body);
    const auto embeddedMarkdown = markdown.toHtmlEscaped();
    const auto canonicalUrl = QString::fromLatin1(QUrl::toPercentEncoding(pageIdToFileName.value(pageId)));
    return QStringLiteral(
               "<!doctype html>\n"
               "<html>\n"
               "<head>\n"
               "  <meta charset=\"utf-8\" />\n"
               "  <meta name=\"viewport\" content=\"width=device-width, initial-scale=1\" />\n"
               "  <meta name=\"zinc-page-id\" content=\"%3\" />\n"
               "  <meta name=\"zinc-notebook-id\" content=\"%4\" />\n"
               "  <meta name=\"zinc-export\" content=\"1\" />\n"
               "  <link rel=\"canonical\" href=\"%6\" />\n"
               "  <title>%1</title>\n"
               "  <style>\n"
               "    :root { color-scheme: light dark; }\n"
               "    body { font-family: system-ui, -apple-system, Segoe UI, Roboto, Arial, sans-serif; margin: 2rem; max-width: 900px; line-height: 1.5; }\n"
               "    img { max-width: 100%%; height: auto; }\n"
               "    pre { padding: 0.75rem 1rem; overflow: auto; border-radius: 8px; background: rgba(127,127,127,0.12); }\n"
               "    code { font-family: ui-monospace, SFMono-Regular, Menlo, Monaco, Consolas, \"Liberation Mono\", \"Courier New\", monospace; }\n"
               "    a { color: #2f7cff; }\n"
               "    input[type=checkbox] { margin-right: 0.5rem; }\n"
               "    #zinc-markdown { display: none; }\n"
               "  </style>\n"
               "</head>\n"
               "<body>\n"
               "<textarea id=\"zinc-markdown\">%5</textarea>\n"
               "%2\n"
               "</body>\n"
               "</html>\n")
        .arg(title.toHtmlEscaped(), body, pageId.toHtmlEscaped(), notebookId.toHtmlEscaped(), embeddedMarkdown, canonicalUrl);
}

QString attachment_extension_for_mime(const QString& mime) {
    const auto m = mime.trimmed().toLower();
    if (m == QStringLiteral("image/png")) return QStringLiteral("png");
    if (m == QStringLiteral("image/jpeg")) return QStringLiteral("jpg");
    if (m == QStringLiteral("image/jpg")) return QStringLiteral("jpg");
    if (m == QStringLiteral("image/webp")) return QStringLiteral("webp");
    if (m == QStringLiteral("image/gif")) return QStringLiteral("gif");
    if (m == QStringLiteral("image/bmp")) return QStringLiteral("bmp");
    if (m == QStringLiteral("image/svg+xml")) return QStringLiteral("svg");

    const auto slash = m.indexOf(QLatin1Char('/'));
    if (slash < 0) return QStringLiteral("bin");
    auto ext = m.mid(slash + 1);
    const auto plus = ext.indexOf(QLatin1Char('+'));
    if (plus >= 0) ext = ext.left(plus);
    ext = sanitize_path_component(ext).toLower();
    if (ext.isEmpty()) return QStringLiteral("bin");
    return ext;
}

QSet<QString> collect_attachment_ids_from_markdown(const QString& markdown) {
    QSet<QString> out;
    if (markdown.isEmpty()) return out;
    static const QRegularExpression re(QStringLiteral(R"(image://attachments/([0-9a-fA-F-]{36}))"));
    auto it = re.globalMatch(markdown);
    while (it.hasNext()) {
        const auto m = it.next();
        const auto id = m.captured(1);
        if (!id.isEmpty()) out.insert(id);
    }
    return out;
}

QString rewrite_attachment_urls_in_markdown(const QString& markdown, const QHash<QString, QString>& idToRelativePath) {
    if (markdown.isEmpty()) return markdown;
    if (idToRelativePath.isEmpty()) return markdown;

    static const QRegularExpression re(QStringLiteral(R"(image://attachments/([0-9a-fA-F-]{36}))"));

    QString out;
    out.reserve(markdown.size());

    int last = 0;
    auto it = re.globalMatch(markdown);
    while (it.hasNext()) {
        const auto m = it.next();
        out += markdown.mid(last, m.capturedStart(0) - last);

        const auto id = m.captured(1);
        const auto mapped = idToRelativePath.value(id);
        out += mapped.isEmpty() ? m.captured(0) : mapped;

        last = m.capturedEnd(0);
    }
    out += markdown.mid(last);
    return out;
}

QString rewrite_exported_attachment_paths_to_zinc_urls(const QString& text) {
    if (text.isEmpty()) return text;
    static const QRegularExpression re(QStringLiteral(R"((?:\./)?attachments/([0-9a-fA-F-]{36})\.[A-Za-z0-9]+)"));

    QString out;
    out.reserve(text.size());

    int last = 0;
    auto it = re.globalMatch(text);
    while (it.hasNext()) {
        const auto m = it.next();
        out += text.mid(last, m.capturedStart(0) - last);
        out += QStringLiteral("image://attachments/") + m.captured(1);
        last = m.capturedEnd(0);
    }
    out += text.mid(last);
    return out;
}

std::optional<QString> extract_embedded_markdown_from_zinc_html(const QString& html) {
    if (html.isEmpty()) return std::nullopt;
    static const QRegularExpression re(
        QStringLiteral(R"(<textarea[^>]*\bid\s*=\s*\"zinc-markdown\"[^>]*>([\s\S]*?)</textarea>)"));
    const auto m = re.match(html);
    if (!m.hasMatch()) return std::nullopt;

    const auto decode_entities = [](const QString& in) -> QString {
        if (in.isEmpty()) return in;
        static const QRegularExpression ent(QStringLiteral(R"(&(#x[0-9A-Fa-f]+|#[0-9]+|amp|lt|gt|quot|apos);)"));

        QString out;
        out.reserve(in.size());

        int last = 0;
        auto it = ent.globalMatch(in);
        while (it.hasNext()) {
            const auto mm = it.next();
            out += in.mid(last, mm.capturedStart(0) - last);
            const auto token = mm.captured(1);
            if (token == QStringLiteral("amp")) out += QLatin1Char('&');
            else if (token == QStringLiteral("lt")) out += QLatin1Char('<');
            else if (token == QStringLiteral("gt")) out += QLatin1Char('>');
            else if (token == QStringLiteral("quot")) out += QLatin1Char('"');
            else if (token == QStringLiteral("apos")) out += QLatin1Char('\'');
            else if (token.startsWith(QStringLiteral("#x")) || token.startsWith(QStringLiteral("#X"))) {
                bool ok = false;
                const auto cp = token.mid(2).toUInt(&ok, 16);
                const char32_t c = static_cast<char32_t>(cp);
                out += ok ? QString::fromUcs4(&c, 1) : mm.captured(0);
            } else if (token.startsWith(QLatin1Char('#'))) {
                bool ok = false;
                const auto cp = token.mid(1).toUInt(&ok, 10);
                const char32_t c = static_cast<char32_t>(cp);
                out += ok ? QString::fromUcs4(&c, 1) : mm.captured(0);
            } else {
                out += mm.captured(0);
            }
            last = mm.capturedEnd(0);
        }
        out += in.mid(last);
        return out;
    };

    return decode_entities(m.captured(1));
}

QString normalize_import_format(const QString& format) {
    const auto f = format.trimmed().toLower();
    if (f.isEmpty() || f == QStringLiteral("auto")) return QStringLiteral("auto");
    if (f == QStringLiteral("notion")) return QStringLiteral("notion");
    return normalize_export_format(f);
}

QString strip_notion_export_suffix(const QString& baseName) {
    auto stem = baseName.trimmed();
    if (stem.endsWith(QStringLiteral("_all"), Qt::CaseInsensitive)) {
        stem.chop(4);
        stem = stem.trimmed();
    }

    static const QRegularExpression re(
        QStringLiteral(R"(^(.*?)[\s_-]+([0-9a-fA-F]{32}|[0-9a-fA-F]{8}(?:-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12})$)"));
    if (const auto m = re.match(stem); m.hasMatch()) {
        const auto candidate = m.captured(1).trimmed();
        if (!candidate.isEmpty()) return candidate;
    }
    return stem;
}

bool is_notion_page_extension(const QString& ext) {
    const auto e = ext.trimmed().toLower();
    return e == QStringLiteral("md")
        || e == QStringLiteral("markdown")
        || e == QStringLiteral("html")
        || e == QStringLiteral("htm")
        || e == QStringLiteral("csv");
}

bool is_notion_attachment_extension(const QString& ext) {
    const auto e = ext.trimmed().toLower();
    return e == QStringLiteral("png")
        || e == QStringLiteral("jpg")
        || e == QStringLiteral("jpeg")
        || e == QStringLiteral("webp")
        || e == QStringLiteral("gif")
        || e == QStringLiteral("bmp")
        || e == QStringLiteral("svg");
}

QString notion_workspace_name_from_index_html(const QString& rootPath) {
    QFile f(QDir(rootPath).filePath(QStringLiteral("index.html")));
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return {};
    const auto html = QString::fromUtf8(f.readAll());
    static const QRegularExpression re(QStringLiteral(R"(Workspace name:\s*([^<\r\n]+))")); // i18n-ignore: parses an export
    if (const auto m = re.match(html); m.hasMatch()) {
        return m.captured(1).trimmed();
    }
    return {};
}

QString notion_normalize_relative_path(const QString& rel) {
    auto out = QDir::cleanPath(rel);
    out.replace(QLatin1Char('\\'), QLatin1Char('/'));
    if (out.startsWith(QStringLiteral("./"))) out.remove(0, 2);
    if (out == QStringLiteral(".")) return {};
    return out;
}

QString notion_resolve_relative_target(const QString& sourceDirRel, const QString& rawTarget) {
    auto t = rawTarget.trimmed();
    if (t.isEmpty()) return {};
    if (t.startsWith(QLatin1Char('<')) && t.endsWith(QLatin1Char('>')) && t.size() >= 2) {
        t = t.mid(1, t.size() - 2);
    }
    const auto hashIndex = t.indexOf(QLatin1Char('#'));
    if (hashIndex >= 0) t = t.left(hashIndex);
    const auto queryIndex = t.indexOf(QLatin1Char('?'));
    if (queryIndex >= 0) t = t.left(queryIndex);
    if (t.isEmpty()) return {};

    if (t.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive) ||
        t.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive) ||
        t.startsWith(QStringLiteral("mailto:"), Qt::CaseInsensitive) ||
        t.startsWith(QStringLiteral("zinc://"), Qt::CaseInsensitive) ||
        t.startsWith(QStringLiteral("image://"), Qt::CaseInsensitive) ||
        t.startsWith(QStringLiteral("data:"), Qt::CaseInsensitive)) {
        return {};
    }

    const auto decoded = QUrl::fromPercentEncoding(t.toUtf8());
    if (decoded.isEmpty()) return {};

    QString combined;
    if (decoded.startsWith(QLatin1Char('/'))) {
        combined = decoded.mid(1);
    } else {
        combined = sourceDirRel.isEmpty() ? decoded : QDir(sourceDirRel).filePath(decoded);
    }
    const auto normalized = notion_normalize_relative_path(combined);
    if (normalized.isEmpty() || normalized == QStringLiteral("..") || normalized.startsWith(QStringLiteral("../"))) {
        return {};
    }
    return normalized;
}

QString notion_rewrite_internal_links(const QString& markdown,
                                      const QString& sourceDirRel,
                                      const QHash<QString, QString>& replacementByRelativePath) {
    if (markdown.isEmpty() || replacementByRelativePath.isEmpty()) return markdown;

    QString out;
    out.reserve(markdown.size());
    int cursor = 0;

    static const QRegularExpression mdLinkRe(QStringLiteral(R"((!?\[[^\]]*\]\()([^)]+)(\)))"));
    auto mdIt = mdLinkRe.globalMatch(markdown);
    while (mdIt.hasNext()) {
        const auto m = mdIt.next();
        const auto target = m.captured(2);

        auto pathPart = target;
        auto suffix = QString{};
        const auto space = target.indexOf(QLatin1Char(' '));
        if (space >= 0) {
            pathPart = target.left(space);
            suffix = target.mid(space);
        }

        const auto resolved = notion_resolve_relative_target(sourceDirRel, pathPart);
        const auto replacement = replacementByRelativePath.value(resolved);
        if (replacement.isEmpty()) continue;

        out += markdown.mid(cursor, m.capturedStart(0) - cursor);
        out += m.captured(1);
        out += replacement + suffix;
        out += m.captured(3);
        cursor = m.capturedEnd(0);
    }
    out += markdown.mid(cursor);

    QString outHtml;
    outHtml.reserve(out.size());
    cursor = 0;
    static const QRegularExpression htmlAttrRe(QStringLiteral(R"(((?:href|src)\s*=\s*")([^"]+)("))"),
                                               QRegularExpression::CaseInsensitiveOption);
    auto htmlIt = htmlAttrRe.globalMatch(out);
    while (htmlIt.hasNext()) {
        const auto m = htmlIt.next();
        const auto resolved = notion_resolve_relative_target(sourceDirRel, m.captured(2));
        const auto replacement = replacementByRelativePath.value(resolved);
        if (replacement.isEmpty()) continue;

        outHtml += out.mid(cursor, m.capturedStart(0) - cursor);
        outHtml += m.captured(1);
        outHtml += replacement;
        outHtml += m.captured(3);
        cursor = m.capturedEnd(0);
    }
    outHtml += out.mid(cursor);

    return outHtml;
}

QVector<QStringList> parse_csv_rows(const QString& csvText) {
    QVector<QStringList> rows;
    QStringList row;
    QString field;
    bool inQuotes = false;

    auto push_field = [&]() {
        auto normalized = field;
        if (normalized.endsWith(QLatin1Char('\r'))) normalized.chop(1);
        row.append(normalized);
        field.clear();
    };

    auto push_row = [&]() {
        push_field();
        rows.append(row);
        row.clear();
    };

    for (int i = 0; i < csvText.size(); ++i) {
        const auto ch = csvText.at(i);
        if (inQuotes) {
            if (ch == QLatin1Char('"')) {
                const bool escapedQuote = (i + 1 < csvText.size() && csvText.at(i + 1) == QLatin1Char('"'));
                if (escapedQuote) {
                    field += QLatin1Char('"');
                    ++i;
                } else {
                    inQuotes = false;
                }
            } else {
                field += ch;
            }
            continue;
        }

        if (ch == QLatin1Char('"')) {
            inQuotes = true;
            continue;
        }
        if (ch == QLatin1Char(',')) {
            push_field();
            continue;
        }
        if (ch == QLatin1Char('\n')) {
            push_row();
            continue;
        }
        field += ch;
    }

    if (!field.isEmpty() || !row.isEmpty()) {
        push_row();
    }
    return rows;
}

QString markdown_escape_table_cell(const QString& cell) {
    auto out = cell;
    out.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    out.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    out.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    out.replace(QLatin1Char('|'), QStringLiteral("\\|"));
    out.replace(QLatin1Char('\n'), QStringLiteral("<br>"));
    return out;
}

QString notion_csv_to_markdown_table(const QString& csvText) {
    const auto rows = parse_csv_rows(csvText);
    if (rows.isEmpty()) return QStringLiteral("|  |\n| --- |\n");

    int cols = 0;
    for (const auto& row : rows) cols = std::max(cols, static_cast<int>(row.size()));
    if (cols <= 0) return QStringLiteral("|  |\n| --- |\n");

    auto to_table_line = [&](const QStringList& src) -> QString {
        QString line = QStringLiteral("|");
        for (int c = 0; c < cols; ++c) {
            const auto value = (c < src.size()) ? src.at(c) : QString{};
            line += QLatin1Char(' ') + markdown_escape_table_cell(value) + QStringLiteral(" |");
        }
        return line;
    };

    QString out;
    out += to_table_line(rows.front());
    out += QLatin1Char('\n');
    out += QLatin1Char('|');
    for (int c = 0; c < cols; ++c) {
        out += QStringLiteral(" --- |");
    }
    out += QLatin1Char('\n');

    for (int i = 1; i < rows.size(); ++i) {
        out += to_table_line(rows.at(i));
        out += QLatin1Char('\n');
    }

    return out;
}

QString normalize_parent_id(const QVariant& value);
QString normalize_title(const QVariant& value);

bool prepare_import_page_upsert_query(QSqlQuery& query) {
    return query.prepare(R"SQL(
        INSERT INTO pages (id, notebook_id, title, parent_id, content_markdown, depth, sort_order, updated_at)
        VALUES (?, ?, ?, ?, ?, ?, ?, ?)
        ON CONFLICT(id) DO UPDATE SET
            notebook_id = excluded.notebook_id,
            title = excluded.title,
            parent_id = excluded.parent_id,
            content_markdown = excluded.content_markdown,
            depth = excluded.depth,
            sort_order = excluded.sort_order,
            updated_at = excluded.updated_at;
    )SQL");
}

bool upsert_import_page(QSqlQuery& query,
                        const QString& pageId,
                        const QString& notebookId,
                        const QString& title,
                        const QString& parentId,
                        const QString& contentMarkdown,
                        int depth,
                        int sortOrder,
                        const QString& updatedAt) {
    query.bindValue(0, pageId);
    query.bindValue(1, notebookId);
    query.bindValue(2, normalize_title(title));
    query.bindValue(3, normalize_parent_id(parentId));
    query.bindValue(4, contentMarkdown);
    query.bindValue(5, depth);
    query.bindValue(6, sortOrder);
    query.bindValue(7, updatedAt);
    const bool ok = query.exec();
    query.finish();
    return ok;
}

QString safe_resolve_export_relative_path(const QString& rootPath, const QString& relativePath) {
    if (relativePath.isEmpty()) return {};
    const auto cleaned = QDir::cleanPath(relativePath);
    if (cleaned.startsWith(QLatin1Char('/')) || cleaned.startsWith(QLatin1Char('\\'))) return {};
    if (cleaned == QStringLiteral("..") || cleaned.startsWith(QStringLiteral("../")) ||
        cleaned.startsWith(QStringLiteral("..\\"))) {
        return {};
    }
    return QDir(rootPath).filePath(cleaned);
}

QString normalize_notebook_name(const QVariant& value);

QString unique_notebook_name_for_import(const QString& desired, const QSet<QString>& existingNames) {
    const auto base = normalize_notebook_name(desired);
    if (!existingNames.contains(base)) return base;
    for (int i = 2;; ++i) {
        const auto candidate = QStringLiteral("%1 (%2)").arg(base).arg(i);
        if (!existingNames.contains(candidate)) return candidate;
    }
}

QString strip_legacy_notebook_dir_name(const QString& dirName) {
    // Old export used "<name>_<idprefix8>".
    static const QRegularExpression re(QStringLiteral(R"(^(.*)_([0-9a-fA-F]{8})$)"));
    if (const auto m = re.match(dirName); m.hasMatch()) {
        const auto stem = m.captured(1).trimmed();
        return stem.isEmpty() ? dirName : stem;
    }
    return dirName;
}

QVariantMap parse_legacy_page_file_stem(const QString& stem) {
    // Old export used "%1-%2-%3" where:
    // - %1 is 4-digit sort order
    // - %2 is a sanitized title
    // - %3 is 8-char id prefix
    QVariantMap out;
    static const QRegularExpression re(QStringLiteral(R"(^(\\d{4})-(.+)-[0-9a-fA-F]{8}$)"));
    if (const auto m = re.match(stem); m.hasMatch()) {
        out.insert(QStringLiteral("sortOrder"), m.captured(1).toInt());
        out.insert(QStringLiteral("title"), m.captured(2).trimmed());
        return out;
    }
    out.insert(QStringLiteral("title"), stem.trimmed());
    out.insert(QStringLiteral("sortOrder"), 0);
    return out;
}

QString normalize_imported_title_from_filename(const QString& baseName) {
    const auto parsed = parse_legacy_page_file_stem(baseName);
    auto raw = parsed.value(QStringLiteral("title")).toString();
    // Old sanitize_path_component replaced spaces with underscores; try to make it readable again.
    return raw.contains(QLatin1Char('_')) ? raw.replace(QLatin1Char('_'), QLatin1Char(' ')).trimmed() : raw;
}

int normalize_imported_sort_order_from_filename(const QString& baseName) {
    return parse_legacy_page_file_stem(baseName).value(QStringLiteral("sortOrder")).toInt();
}

bool is_html_extension(const QString& ext) {
    const auto e = ext.trimmed().toLower();
    return e == QStringLiteral("html") || e == QStringLiteral("htm");
}

QString unique_imported_page_title(const QString& desired, const QSet<QString>& existingTitles) {
    const auto normalized = desired.trimmed();
    const auto base = normalized.isEmpty() ? QStringLiteral("Untitled") : normalized;
    if (!existingTitles.contains(base)) return base;
    for (int i = 2;; ++i) {
        const auto candidate = QStringLiteral("%1 (%2)").arg(base).arg(i);
        if (!existingTitles.contains(candidate)) return candidate;
    }
}

QString unique_sibling_page_title(QSqlDatabase& db,
                                  const QString& desired,
                                  const QString& parentId,
                                  const QString& notebookId) {
    const auto base = normalize_title(desired);
    QSqlQuery query(db);
    query.prepare(QStringLiteral("SELECT title FROM pages WHERE notebook_id = ? AND parent_id = ?"));
    query.addBindValue(notebookId);
    query.addBindValue(normalize_parent_id(parentId));
    if (!query.exec()) {
        return base;
    }

    QSet<QString> siblingTitles;
    while (query.next()) {
        siblingTitles.insert(query.value(0).toString());
    }
    if (!siblingTitles.contains(base)) {
        return base;
    }
    for (int i = 1;; ++i) {
        const auto candidate = QStringLiteral("%1 (%2)").arg(base).arg(i);
        if (!siblingTitles.contains(candidate)) {
            return candidate;
        }
    }
}

bool is_probably_binary_payload(const QByteArray& bytes) {
    if (bytes.isEmpty()) return false;

    int suspiciousControls = 0;
    for (char c : bytes) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (uc == 0) return true;
        if ((uc < 0x20 && uc != '\n' && uc != '\r' && uc != '\t') || uc == 0x7F) {
            ++suspiciousControls;
        }
    }

    return suspiciousControls > (bytes.size() / 8);
}

QString render_ascii_from_bytes(const QByteArray& bytes) {
    QString out;
    out.reserve(bytes.size());
    for (char c : bytes) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (uc == '\n' || uc == '\r' || uc == '\t') {
            out += QLatin1Char(static_cast<char>(uc));
            continue;
        }
        if (uc >= 0x20 && uc <= 0x7E) {
            out += QLatin1Char(static_cast<char>(uc));
            continue;
        }
        out += QLatin1Char('.');
    }
    return out;
}

QString mime_from_extension(const QString& ext) {
    const auto e = ext.trimmed().toLower();
    if (e == QStringLiteral("png")) return QStringLiteral("image/png");
    if (e == QStringLiteral("jpg") || e == QStringLiteral("jpeg")) return QStringLiteral("image/jpeg");
    if (e == QStringLiteral("webp")) return QStringLiteral("image/webp");
    if (e == QStringLiteral("gif")) return QStringLiteral("image/gif");
    if (e == QStringLiteral("bmp")) return QStringLiteral("image/bmp");
    if (e == QStringLiteral("svg")) return QStringLiteral("image/svg+xml");
    return QStringLiteral("application/octet-stream");
}

QString rewrite_zinc_attachment_ids(const QString& markdown, const QHash<QString, QString>& oldToNew) {
    if (markdown.isEmpty()) return markdown;
    if (oldToNew.isEmpty()) return markdown;
    static const QRegularExpression re(QStringLiteral(R"(image://attachments/([0-9a-fA-F-]{36}))"));

    QString out;
    out.reserve(markdown.size());
    int last = 0;
    auto it = re.globalMatch(markdown);
    while (it.hasNext()) {
        const auto m = it.next();
        out += markdown.mid(last, m.capturedStart(0) - last);
        const auto oldId = m.captured(1);
        const auto mapped = oldToNew.value(oldId);
        out += mapped.isEmpty() ? m.captured(0) : (QStringLiteral("image://attachments/") + mapped);
        last = m.capturedEnd(0);
    }
    out += markdown.mid(last);
    return out;
}

QString rewrite_zinc_page_links(const QString& markdown, const QHash<QString, QString>& oldToNew) {
    if (markdown.isEmpty()) return markdown;
    if (oldToNew.isEmpty()) return markdown;
    static const QRegularExpression re(QStringLiteral(R"(zinc://page/([0-9a-fA-F-]{36}))"));

    QString out;
    out.reserve(markdown.size());
    int last = 0;
    auto it = re.globalMatch(markdown);
    while (it.hasNext()) {
        const auto m = it.next();
        out += markdown.mid(last, m.capturedStart(0) - last);
        const auto oldId = m.captured(1);
        const auto mapped = oldToNew.value(oldId);
        out += mapped.isEmpty() ? m.captured(0) : (QStringLiteral("zinc://page/") + mapped);
        last = m.capturedEnd(0);
    }
    out += markdown.mid(last);
    return out;
}


int startup_page_mode() {
    QSettings settings;
    return normalize_startup_mode(settings.value(QString::fromLatin1(kSettingsStartupMode), 0).toInt());
}

int editor_mode() {
    QSettings settings;
    return normalize_editor_mode(settings.value(QString::fromLatin1(kSettingsEditorMode), 0).toInt());
}

QString export_last_folder_path() {
    QSettings settings;
    return settings.value(QString::fromLatin1(kSettingsExportLastFolder), QString{}).toString();
}

QString database_path_override_from_settings() {
    QSettings settings;
    return settings.value(QString::fromLatin1(kSettingsDatabasePath), QString{}).toString();
}

void set_database_path_override_in_settings(const QString& absoluteFilePath) {
    QSettings settings;
    if (absoluteFilePath.trimmed().isEmpty()) {
        settings.remove(QString::fromLatin1(kSettingsDatabasePath));
        return;
    }
    settings.setValue(QString::fromLatin1(kSettingsDatabasePath), absoluteFilePath);
}

QString page_tree_expansion_settings_key(const QString& clientScope) {
    const auto scope = clientScope.trimmed();
    if (scope.isEmpty()) {
        return QString::fromLatin1(kSettingsPageTreeExpansionState) + QStringLiteral("/default");
    }
    const auto digest =
        QCryptographicHash::hash(scope.toUtf8(), QCryptographicHash::Sha256).toHex();
    return QString::fromLatin1(kSettingsPageTreeExpansionState)
        + QLatin1Char('/') + QString::fromLatin1(digest);
}

int normalize_cursor_int(int value) {
    return (value < 0) ? -1 : value;
}

QVariantMap startup_cursor_hint(int mode,
                                const QString& startupPageId,
                                const QString& cursorPageId,
                                int blockIndex,
                                int cursorPos) {
    QVariantMap hint;
    if (startupPageId.isEmpty()) {
        return hint;
    }

    hint.insert(QStringLiteral("pageId"), startupPageId);

    if (mode == 1) {
        hint.insert(QStringLiteral("blockIndex"), 0);
        hint.insert(QStringLiteral("cursorPos"), 0);
        return hint;
    }

    const bool cursorMatches =
        !cursorPageId.isEmpty() && cursorPageId == startupPageId && blockIndex >= 0 && cursorPos >= 0;
    if (cursorMatches) {
        hint.insert(QStringLiteral("blockIndex"), blockIndex);
        hint.insert(QStringLiteral("cursorPos"), cursorPos);
        return hint;
    }

    hint.insert(QStringLiteral("blockIndex"), 0);
    hint.insert(QStringLiteral("cursorPos"), 0);
    return hint;
}

QString page_id_from_variant_map(const QVariantMap& page) {
    const auto pageId = page.value(QStringLiteral("pageId")).toString();
    if (!pageId.isEmpty()) return pageId;
    return page.value(QStringLiteral("id")).toString();
}

// The user's first page: startup never lands on the built-in reference unless it was last viewed,
// so a workspace without notes still opens on no page.
QString first_page_id(const QVariantList& pages) {
    const auto own = std::find_if(pages.cbegin(), pages.cend(), [](const QVariant& page) {
        return !is_built_in_page(page_id_from_variant_map(page.toMap()));
    });
    return own != pages.cend() ? page_id_from_variant_map(own->toMap()) : QString();
}

QSet<QString> page_ids_set(const QVariantList& pages) {
    QSet<QString> ids;
    ids.reserve(pages.size());
    for (const auto& v : pages) {
        const auto page = v.toMap();
        const auto id = page_id_from_variant_map(page);
        if (!id.isEmpty()) {
            ids.insert(id);
        }
    }
    return ids;
}

QString resolve_startup_page_id(int mode,
                               const QString& lastViewedId,
                               const QString& fixedId,
                               const QVariantList& pages) {
    const auto ids = page_ids_set(pages);
    const auto has = [&ids](const QString& id) { return !id.isEmpty() && ids.contains(id); };

    if (pages.isEmpty()) return {};

    if (mode == 1) {
        if (has(fixedId)) return fixedId;
        if (has(lastViewedId)) return lastViewedId;
        return first_page_id(pages);
    }

    if (has(lastViewedId)) return lastViewedId;
    return first_page_id(pages);
}

void upsert_deleted_page(QSqlDatabase& db,
                         const QString& pageId,
                         const QString& deletedAt) {
    if (pageId.isEmpty()) return;

    QSqlQuery upsert(db);
    upsert.prepare(R"SQL(
        INSERT INTO deleted_pages (page_id, deleted_at)
        VALUES (?, ?)
        ON CONFLICT(page_id) DO UPDATE SET
            deleted_at = excluded.deleted_at;
    )SQL");
    upsert.addBindValue(pageId);
    upsert.addBindValue(deletedAt);
    upsert.exec();
}

QString resolve_database_path() {
    const auto overridePath = qEnvironmentVariable("ZINC_DB_PATH");
    if (!overridePath.isEmpty()) {
        QFileInfo info(overridePath);
        QDir dir(info.absolutePath());
        if (!dir.exists()) {
            dir.mkpath(".");
        }
        return info.absoluteFilePath();
    }

    const auto overrideFromSettings = database_path_override_from_settings();
    if (!overrideFromSettings.isEmpty()) {
        QFileInfo info(overrideFromSettings);
        QDir dir(info.absolutePath());
        if (!dir.exists()) {
            dir.mkpath(".");
        }
        return info.absoluteFilePath();
    }

    QString dataPath = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir dir(dataPath);
    if (!dir.exists()) {
        dir.mkpath(".");
    }
    return dataPath + "/zinc.db";
}

QString resolve_attachments_dir() {
    const auto overrideDir = qEnvironmentVariable("ZINC_ATTACHMENTS_DIR");
    if (!overrideDir.isEmpty()) {
        QDir dir(overrideDir);
        if (!dir.exists()) {
            dir.mkpath(".");
        }
        return dir.absolutePath();
    }

    const auto overrideDb = qEnvironmentVariable("ZINC_DB_PATH");
    if (!overrideDb.isEmpty()) {
        QFileInfo info(overrideDb);
        QDir dir(info.absolutePath() + "/attachments");
        if (!dir.exists()) {
            dir.mkpath(".");
        }
        return dir.absolutePath();
    }

    const auto overrideFromSettings = database_path_override_from_settings();
    if (!overrideFromSettings.isEmpty()) {
        QFileInfo info(overrideFromSettings);
        QDir dir(info.absolutePath() + "/attachments");
        if (!dir.exists()) {
            dir.mkpath(".");
        }
        return dir.absolutePath();
    }

    QString dataPath = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir dir(dataPath + "/attachments");
    if (!dir.exists()) {
        dir.mkpath(".");
    }
    return dir.absolutePath();
}

QString normalize_attachment_id(QString id) {
    if (id.startsWith('/')) id.remove(0, 1);
    const auto queryIndex = id.indexOf('?');
    if (queryIndex >= 0) id = id.left(queryIndex);
    return id;
}

bool is_safe_attachment_id(const QString& id) {
    if (id.isEmpty()) return false;
    if (id.contains('/') || id.contains('\\')) return false;
    return true;
}


bool write_bytes_atomic(const QString& path, const QByteArray& bytes) {
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    if (file.write(bytes) != bytes.size()) {
        return false;
    }
    return file.commit();
}

std::optional<QByteArray> read_file_bytes(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        return std::nullopt;
    }
    return f.readAll();
}

QString normalize_parent_id(const QVariant& value) {
    const auto str = value.toString();
    return str.isNull() ? QString() : str;
}

QString normalize_title(const QVariant& value) {
    const auto raw = value.toString().trimmed();
    if (raw.isEmpty()) {
        return QStringLiteral("Untitled");
    }
    return raw;
}

QString normalize_notebook_name(const QVariant& value) {
    const auto raw = value.toString().trimmed();
    if (raw.isEmpty()) {
        return QStringLiteral("Untitled Notebook"); // i18n-ignore: stored sentinel, shown by Placeholders.js
    }
    return raw;
}

QDateTime parse_timestamp(const QString& value) {
    QDateTime dt = QDateTime::fromString(value, "yyyy-MM-dd HH:mm:ss.zzz");
    if (!dt.isValid()) {
        dt = QDateTime::fromString(value, "yyyy-MM-dd HH:mm:ss");
    }
    if (!dt.isValid()) {
        dt = QDateTime::fromString(value, Qt::ISODate);
    }
    if (dt.isValid() && dt.timeSpec() == Qt::LocalTime) {
        // SQLite CURRENT_TIMESTAMP is UTC but parses as LocalTime; treat as UTC without shifting.
        dt.setTimeZone(QTimeZone::UTC);
    }
    return dt;
}

QString normalize_timestamp(const QVariant& value) {
    const auto raw = value.toString().trimmed();
    if (raw.isEmpty()) {
        return now_timestamp_utc();
    }
    const auto dt = parse_timestamp(raw);
    if (!dt.isValid()) {
        return raw;
    }
    return dt.toUTC().toString("yyyy-MM-dd HH:mm:ss.zzz");
}

QString timestamp_after(const QString& previous) {
    auto candidate = parse_timestamp(now_timestamp_utc());
    if (!candidate.isValid()) {
        candidate = QDateTime::currentDateTimeUtc();
    }
    const auto previousTime = parse_timestamp(previous);
    if (previousTime.isValid() && previousTime >= candidate) {
        candidate = previousTime.addMSecs(1);
    }
    return candidate.toUTC().toString("yyyy-MM-dd HH:mm:ss.zzz");
}

bool sync_conflict_debug_enabled() {
    return qEnvironmentVariableIsSet("ZINC_DEBUG_SYNC") ||
           qEnvironmentVariableIsSet("ZINC_DEBUG_SYNC_CONFLICTS");
}

// Two peers holding different bodies under the same updated_at must pick the same winner,
// otherwise each adopts the other's version on every sync. Real content beats an empty body.
bool remote_wins_equal_timestamp_tie(const QString& localMd, const QString& remoteMd) {
    if (localMd.isEmpty() != remoteMd.isEmpty()) {
        return localMd.isEmpty();
    }
    return remoteMd > localMd;
}

bool sync_profile_enabled() {
    return qEnvironmentVariableIsSet("ZINC_DEBUG_SYNC") ||
           qEnvironmentVariableIsSet("ZINC_PROFILE_SYNC");
}

QString monotonic_conflict_resolution_timestamp(const QVariantMap& conflict) {
    auto candidate = parse_timestamp(now_timestamp_utc());
    if (!candidate.isValid()) {
        candidate = QDateTime::currentDateTimeUtc();
    }

    const auto localUpdated = parse_timestamp(conflict.value(QStringLiteral("localUpdatedAt")).toString());
    const auto remoteUpdated = parse_timestamp(conflict.value(QStringLiteral("remoteUpdatedAt")).toString());
    if (localUpdated.isValid() && localUpdated >= candidate) {
        candidate = localUpdated.addMSecs(1);
    }
    if (remoteUpdated.isValid() && remoteUpdated >= candidate) {
        candidate = remoteUpdated.addMSecs(1);
    }
    return candidate.toUTC().toString("yyyy-MM-dd HH:mm:ss.zzz");
}

QString merge_conflict_title(const QString& baseTitle,
                             const QString& localTitle,
                             const QString& remoteTitle) {
    const auto base = normalize_title(baseTitle);
    const auto local = normalize_title(localTitle);
    const auto remote = normalize_title(remoteTitle);

    if (local == remote) {
        return local;
    }
    if (local == base && remote != base) {
        return remote;
    }
    if (remote == base && local != base) {
        return local;
    }
    return QStringLiteral("%1 | %2").arg(local, remote);
}

// The merged text when local and remote edits since base do not overlap.
std::optional<QString> clean_three_way_merge(const QString& baseMd, const QString& localMd, const QString& remoteMd) {
    const auto base = baseMd.toUtf8();
    const auto ours = localMd.toUtf8();
    const auto theirs = remoteMd.toUtf8();
    const auto result = zinc::three_way_merge_text(
        std::string_view(base.constData(), static_cast<size_t>(base.size())),
        std::string_view(ours.constData(), static_cast<size_t>(ours.size())),
        std::string_view(theirs.constData(), static_cast<size_t>(theirs.size())));
    if (!result.clean()) return std::nullopt;
    return QString::fromUtf8(result.merged);
}

// True when `title` is `part` or a " | " join that contains it, as merge_conflict_title builds.
bool title_includes(const QString& title, const QString& part) {
    if (title == part) return true;
    const auto parts = title.split(QStringLiteral(" | "));
    return parts.size() > 1 && parts.contains(part);
}

// The merged title unless both sides renamed the page differently.
std::optional<QString> clean_title_merge(const QString& baseTitle, const QString& localTitle, const QString& remoteTitle) {
    const auto base = normalize_title(baseTitle);
    const auto local = normalize_title(localTitle);
    const auto remote = normalize_title(remoteTitle);
    if (local != remote && local != base && remote != base) return std::nullopt;
    return merge_conflict_title(base, local, remote);
}

} // namespace

DataStore::DataStore(QObject* parent)
    : QObject(parent)
{
    m_pageHistoryTimer = new QTimer(this);
    m_pageHistoryTimer->setInterval(30000);
    connect(m_pageHistoryTimer, &QTimer::timeout, this, &DataStore::capturePageHistory);
    connect(this, &DataStore::pagesChanged, this, [this] {
        m_pageTitlesValid = false;
        emit pageTitlesChanged();
    });
}

DataStore::~DataStore() {
    stopDocumentImport();
    capturePageHistory();
    if (m_db.isOpen()) {
        m_db.close();
    }
    const auto connection = m_db.connectionName();
    m_db = {};
    // QSqlDatabase requires QCoreApplication; avoid noisy shutdown warnings when static
    // destruction order causes this destructor to run after Q(Core|Gui)Application teardown.
    if (QCoreApplication::instance() && !connection.isEmpty() && QSqlDatabase::contains(connection)) {
        QSqlDatabase::removeDatabase(connection);
    }
}

QString DataStore::getDatabasePath() {
    return databasePath();
}

bool DataStore::initialize() {
    if (m_ready) return true;
    if (m_workspaceClosed) return false;

    initDefaultPagesResource();
    
    QString dbPath = getDatabasePath();
    qDebug() << "DataStore: Opening database at" << dbPath;
    
    const auto connectionName = QStringLiteral("zinc_datastore");
    if (QSqlDatabase::contains(connectionName)) {
        m_db = QSqlDatabase::database(connectionName, false);
        if (m_db.isValid() && m_db.isOpen() && m_db.databaseName() != dbPath) {
            m_db.close();
        }
    } else {
        m_db = QSqlDatabase::addDatabase("QSQLITE", connectionName);
    }
    m_db.setDatabaseName(dbPath);
    
    if (!m_db.isOpen() && !m_db.open()) {
        qWarning() << "DataStore: Failed to open database:" << m_db.lastError().text();
        emit error(tr("Failed to open database: %1").arg(m_db.lastError().text()));
        return false;
    }
    
    createTables();
    m_ready = true;
    if (!runMigrations()) {
        m_ready = false;
        m_db.close();
        return false;
    }
    if (!m_workspace && is_fresh_database_for_default_seeding(m_db)) {
        seedDefaultPages();
    }
    refreshBuiltInPages();
    ensureDefaultNotebook();
    QDir().mkpath(attachmentsPath());
    if (m_workspace && !recoverDocumentImports()) {
        m_ready = false;
        m_db.close();
        return false;
    }
    if (m_workspace) {
        recoverLocalLinks();
        purgeExpiredTrash();
    }
    purgeExpiredTrashedPages(QDateTime::currentDateTimeUtc());
    m_pageHistoryTimer->start();
    qDebug() << "DataStore: Database initialized successfully";
    m_attachmentSessionId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_filePages.clear();
    emit attachmentContextChanged();
    emit databasePathChanged();
    emit schemaVersionChanged();
    return true;
}

void DataStore::createTables() {
    QSqlQuery query(m_db);
    
    // Pages table
    query.exec(R"(
        CREATE TABLE IF NOT EXISTS pages (
            id TEXT PRIMARY KEY,
            notebook_id TEXT NOT NULL DEFAULT '',
            title TEXT NOT NULL DEFAULT 'Untitled',
            icon TEXT NOT NULL DEFAULT '📄',
            parent_id TEXT,
            content_markdown TEXT NOT NULL DEFAULT '',
            full_width INTEGER NOT NULL DEFAULT 0,
            depth INTEGER DEFAULT 0,
            sort_order INTEGER DEFAULT 0,
            last_synced_at TEXT DEFAULT '',
            last_synced_title TEXT DEFAULT '',
            last_synced_content_markdown TEXT NOT NULL DEFAULT '',
            created_by TEXT NOT NULL DEFAULT '',
            last_updated_by TEXT NOT NULL DEFAULT '',
            created_at TEXT DEFAULT CURRENT_TIMESTAMP,
            updated_at TEXT DEFAULT CURRENT_TIMESTAMP
        )
    )");

    query.exec(R"(
        CREATE TABLE IF NOT EXISTS notebooks (
            id TEXT PRIMARY KEY,
            name TEXT NOT NULL DEFAULT 'Untitled Notebook',
            sort_order INTEGER DEFAULT 0,
            created_at TEXT DEFAULT CURRENT_TIMESTAMP,
            updated_at TEXT DEFAULT CURRENT_TIMESTAMP
        )
    )");

    query.exec(R"(
        CREATE TABLE IF NOT EXISTS deleted_notebooks (
            notebook_id TEXT PRIMARY KEY,
            deleted_at TEXT NOT NULL
        )
    )");

    query.exec(R"(
        CREATE TABLE IF NOT EXISTS deleted_pages (
            page_id TEXT PRIMARY KEY,
            deleted_at TEXT NOT NULL
        )
    )");

    // Page conflicts (detected when both sides changed since last synced base)
    query.exec(R"(
        CREATE TABLE IF NOT EXISTS page_conflicts (
            page_id TEXT PRIMARY KEY,
            base_updated_at TEXT NOT NULL DEFAULT '',
            local_updated_at TEXT NOT NULL DEFAULT '',
            remote_updated_at TEXT NOT NULL DEFAULT '',
            base_title TEXT NOT NULL DEFAULT '',
            local_title TEXT NOT NULL DEFAULT '',
            remote_title TEXT NOT NULL DEFAULT '',
            local_device_name TEXT NOT NULL DEFAULT '',
            remote_device_name TEXT NOT NULL DEFAULT '',
            base_content_markdown TEXT NOT NULL DEFAULT '',
            local_content_markdown TEXT NOT NULL DEFAULT '',
            remote_content_markdown TEXT NOT NULL DEFAULT '',
            created_at TEXT DEFAULT CURRENT_TIMESTAMP
        )
    )");

    query.exec(R"(
        CREATE TABLE IF NOT EXISTS pending_page_sync (
            page_id TEXT PRIMARY KEY,
            base_updated_at TEXT NOT NULL DEFAULT '',
            base_content_markdown TEXT NOT NULL DEFAULT '',
            updated_at TEXT NOT NULL,
            content_patch TEXT NOT NULL DEFAULT '',
            content_markdown TEXT,
            force_full INTEGER NOT NULL DEFAULT 0,
            created_at TEXT DEFAULT CURRENT_TIMESTAMP
        )
    )");
    
    // Blocks table
    query.exec(R"(
        CREATE TABLE IF NOT EXISTS blocks (
            id TEXT PRIMARY KEY,
            page_id TEXT NOT NULL,
            block_type TEXT NOT NULL DEFAULT 'paragraph',
            content TEXT DEFAULT '',
            depth INTEGER DEFAULT 0,
            checked INTEGER DEFAULT 0,
            collapsed INTEGER DEFAULT 0,
            language TEXT DEFAULT '',
            heading_level INTEGER DEFAULT 0,
            sort_order INTEGER DEFAULT 0,
            created_at TEXT DEFAULT CURRENT_TIMESTAMP,
            updated_at TEXT DEFAULT CURRENT_TIMESTAMP,
            FOREIGN KEY (page_id) REFERENCES pages(id) ON DELETE CASCADE
        )
    )");

    // Paired devices table
    query.exec(R"(
        CREATE TABLE IF NOT EXISTS paired_devices (
            device_id TEXT PRIMARY KEY,
            device_name TEXT NOT NULL,
            workspace_id TEXT NOT NULL,
            preferred_host TEXT,
            preferred_port INTEGER,
            host TEXT,
            port INTEGER,
            last_seen TEXT,
            paired_at TEXT DEFAULT CURRENT_TIMESTAMP
        )
    )");

    query.exec(R"SQL(
        CREATE TABLE IF NOT EXISTS shared_users (
            display_name TEXT PRIMARY KEY COLLATE NOCASE,
            contact_id TEXT NOT NULL DEFAULT '',
            device_name TEXT NOT NULL DEFAULT '',
            share_channel_id TEXT NOT NULL DEFAULT '',
            host TEXT NOT NULL DEFAULT '',
            port INTEGER NOT NULL DEFAULT 0,
            paired_at TEXT NOT NULL,
            updated_at TEXT NOT NULL
        )
    )SQL");

    query.exec(R"SQL(
        CREATE TABLE IF NOT EXISTS shared_user_profiles (
            contact_id TEXT PRIMARY KEY,
            color TEXT NOT NULL DEFAULT '',
            avatar TEXT NOT NULL DEFAULT '',
            updated_at TEXT NOT NULL
        )
    )SQL");

    query.exec(R"SQL(
        CREATE TABLE IF NOT EXISTS incoming_page_shares (
            page_id TEXT PRIMARY KEY,
            source_page_id TEXT NOT NULL,
            owner_contact_id TEXT NOT NULL DEFAULT '',
            owner_name TEXT NOT NULL DEFAULT '',
            source_notebook_id TEXT NOT NULL DEFAULT '',
            source_notebook_name TEXT NOT NULL DEFAULT '',
            source_parent_page_id TEXT NOT NULL DEFAULT '',
            access_mode TEXT NOT NULL CHECK(access_mode IN ('view', 'edit')),
            state TEXT NOT NULL CHECK(state IN ('active', 'frozen', 'revoked')) DEFAULT 'active',
            received_at TEXT NOT NULL,
            updated_at TEXT NOT NULL,
            FOREIGN KEY (page_id) REFERENCES pages(id) ON DELETE CASCADE
        )
    )SQL");

    // Unpaired device blocklist: explicitly unpaired peers that must not
    // reconnect or re-trigger approval prompts until re-paired on purpose.
    query.exec(R"(
        CREATE TABLE IF NOT EXISTS unpaired_devices (
            device_id TEXT PRIMARY KEY,
            device_name TEXT NOT NULL DEFAULT '',
            last_host TEXT,
            unpaired_at TEXT DEFAULT CURRENT_TIMESTAMP
        )
    )");

    // Attachments table (file-backed; bytes live on disk)
    query.exec(R"(
        CREATE TABLE IF NOT EXISTS attachments (
            id TEXT PRIMARY KEY,
            mime_type TEXT NOT NULL,
            file_name TEXT NOT NULL,
            created_at TEXT DEFAULT CURRENT_TIMESTAMP,
            updated_at TEXT DEFAULT CURRENT_TIMESTAMP
        )
    )");

    // Create index for faster lookups
    query.exec("CREATE INDEX IF NOT EXISTS idx_blocks_page_id ON blocks(page_id)");
    query.exec("CREATE INDEX IF NOT EXISTS idx_pages_parent_id ON pages(parent_id)");
    query.exec("CREATE INDEX IF NOT EXISTS idx_pages_notebook_id ON pages(notebook_id)");
    query.exec("CREATE INDEX IF NOT EXISTS idx_pages_updated_at_id ON pages(updated_at, id)");
    query.exec("CREATE INDEX IF NOT EXISTS idx_deleted_pages_deleted_at ON deleted_pages(deleted_at)");
    query.exec("CREATE INDEX IF NOT EXISTS idx_deleted_notebooks_deleted_at ON deleted_notebooks(deleted_at)");
    query.exec("CREATE INDEX IF NOT EXISTS idx_paired_devices_workspace_id ON paired_devices(workspace_id)");
    query.exec("CREATE INDEX IF NOT EXISTS idx_shared_users_updated_at ON shared_users(updated_at, display_name)");
    query.exec("CREATE UNIQUE INDEX IF NOT EXISTS idx_shared_users_contact_id ON shared_users(contact_id) WHERE contact_id <> ''");
    query.exec("CREATE INDEX IF NOT EXISTS idx_incoming_page_shares_source ON incoming_page_shares(source_page_id)");
    query.exec(R"SQL(
        CREATE TABLE IF NOT EXISTS page_share_grants (
            page_id TEXT NOT NULL,
            contact_id TEXT NOT NULL,
            access_mode TEXT NOT NULL CHECK(access_mode IN ('view', 'edit')),
            updated_at TEXT NOT NULL,
            PRIMARY KEY (page_id, contact_id),
            FOREIGN KEY (page_id) REFERENCES pages(id) ON DELETE CASCADE
        )
    )SQL");
    query.exec("CREATE INDEX IF NOT EXISTS idx_page_share_grants_contact ON page_share_grants(contact_id, page_id)");
    query.exec(R"SQL(
        CREATE TABLE IF NOT EXISTS notebook_share_grants (
            notebook_id TEXT NOT NULL,
            contact_id TEXT NOT NULL,
            access_mode TEXT NOT NULL CHECK(access_mode IN ('view', 'edit')),
            updated_at TEXT NOT NULL,
            PRIMARY KEY (notebook_id, contact_id),
            FOREIGN KEY (notebook_id) REFERENCES notebooks(id) ON DELETE CASCADE
        )
    )SQL");
    query.exec("CREATE INDEX IF NOT EXISTS idx_notebook_share_grants_contact ON notebook_share_grants(contact_id, notebook_id)");
    query.exec(R"SQL(
        CREATE TABLE IF NOT EXISTS pending_share_revocations (
            contact_id TEXT NOT NULL,
            source_page_id TEXT NOT NULL,
            created_at TEXT NOT NULL,
            PRIMARY KEY (contact_id, source_page_id)
        )
    )SQL");
    query.exec("CREATE INDEX IF NOT EXISTS idx_attachments_updated_at ON attachments(updated_at, id)");
    query.exec("CREATE INDEX IF NOT EXISTS idx_page_conflicts_created_at ON page_conflicts(created_at, page_id)");
    query.exec("CREATE INDEX IF NOT EXISTS idx_pending_page_sync_updated_at_id ON pending_page_sync(updated_at, page_id)");
}

QVariantMap DataStore::pageTitles() {
    if (!m_ready) return {};
    if (m_pageTitlesValid) return m_pageTitles;
    m_pageTitles.clear();
    QSqlQuery query(m_db);
    query.exec("SELECT id, title FROM pages");
    while (query.next()) m_pageTitles.insert(query.value(0).toString(), query.value(1).toString());
    m_pageTitlesValid = true;
    return m_pageTitles;
}

QVariantList DataStore::getAllPages() {
    QVariantList pages;
    
    if (!m_ready) {
        qWarning() << "DataStore: Not initialized";
        return pages;
    }
    
    const auto localAuthors = local_author_names();

    QSqlQuery query(m_db);
    query.exec("SELECT id, notebook_id, title, icon, parent_id, depth, sort_order, created_by, last_updated_by, created_at, updated_at FROM pages ORDER BY sort_order, created_at");
    
    while (query.next()) {
        QVariantMap page;
        page["pageId"] = query.value(0).toString();
        page["notebookId"] = query.value(1).toString();
        page["title"] = query.value(2).toString();
        page["icon"] = normalize_page_icon(query.value(3));
        page["parentId"] = query.value(4).toString();
        page["depth"] = query.value(5).toInt();
        page["sortOrder"] = query.value(6).toInt();
        const auto createdBy = query.value(7).toString();
        const auto lastUpdatedBy = query.value(8).toString();
        page["createdBy"] = createdBy;
        page["lastUpdatedBy"] = lastUpdatedBy;
        const auto shareState = pageShareState(page.value(QStringLiteral("pageId")).toString());
        for (auto it = shareState.cbegin(); it != shareState.cend(); ++it) {
            page.insert(it.key(), it.value());
        }
        page["isShared"] = shareState.value(QStringLiteral("isIncomingSharedPage")).toBool()
            || page_authors_are_shared(createdBy, lastUpdatedBy, localAuthors);
        page["createdAt"] = query.value(9).toString();
        page["updatedAt"] = query.value(10).toString();
        pages.append(page);
    }
    
    return pages;
}

QVariantList DataStore::getPagesForNotebook(const QString& notebookId) {
    QVariantList pages;
    if (!m_ready) {
        return pages;
    }

    // Empty notebookId means "loose notes" (no notebook).
    const auto resolvedNotebookId = notebookId;

    const auto localAuthors = local_author_names();

    QSqlQuery query(m_db);
    query.prepare(R"SQL(
        SELECT id, notebook_id, title, icon, parent_id, depth, sort_order, created_by, last_updated_by, created_at, updated_at
        FROM pages
        WHERE notebook_id = ?
        ORDER BY sort_order, created_at
    )SQL");
    query.addBindValue(resolvedNotebookId);
    query.exec();

    while (query.next()) {
        QVariantMap page;
        page["pageId"] = query.value(0).toString();
        page["notebookId"] = query.value(1).toString();
        page["title"] = query.value(2).toString();
        page["icon"] = normalize_page_icon(query.value(3));
        page["parentId"] = query.value(4).toString();
        page["depth"] = query.value(5).toInt();
        page["sortOrder"] = query.value(6).toInt();
        const auto createdBy = query.value(7).toString();
        const auto lastUpdatedBy = query.value(8).toString();
        page["createdBy"] = createdBy;
        page["lastUpdatedBy"] = lastUpdatedBy;
        const auto shareState = pageShareState(page.value(QStringLiteral("pageId")).toString());
        for (auto it = shareState.cbegin(); it != shareState.cend(); ++it) {
            page.insert(it.key(), it.value());
        }
        page["isShared"] = shareState.value(QStringLiteral("isIncomingSharedPage")).toBool()
            || page_authors_are_shared(createdBy, lastUpdatedBy, localAuthors);
        page["createdAt"] = query.value(9).toString();
        page["updatedAt"] = query.value(10).toString();
        pages.append(page);
    }

    return pages;
}

namespace {

QString make_snippet(const QString& text, const QString& query, int contextChars) {
    const auto trimmed = text.trimmed();
    if (trimmed.isEmpty()) {
        return {};
    }

    const int maxLen = std::max(0, contextChars * 2);
    const auto queryTrimmed = query.trimmed();
    if (queryTrimmed.isEmpty()) {
        if (trimmed.size() <= maxLen) {
            return trimmed;
        }
        return trimmed.left(maxLen) + QStringLiteral("...");
    }

    const int idx = trimmed.indexOf(queryTrimmed, 0, Qt::CaseInsensitive);
    if (idx < 0) {
        if (trimmed.size() <= maxLen) {
            return trimmed;
        }
        return trimmed.left(maxLen) + QStringLiteral("...");
    }

    const int start = std::max(0, idx - contextChars);
    const int end = std::min(trimmed.size(), idx + queryTrimmed.size() + contextChars);

    QString snippet;
    if (start > 0) snippet += QStringLiteral("...");
    snippet += trimmed.mid(start, end - start);
    if (end < trimmed.size()) snippet += QStringLiteral("...");
    return snippet;
}

bool contains_case_insensitive(const QString& haystack, const QString& needle) {
    if (needle.isEmpty()) return true;
    return haystack.indexOf(needle, 0, Qt::CaseInsensitive) >= 0;
}

QString display_text_for_block(const QVariantMap& block) {
    const auto type = block.value("blockType").toString();
    const auto content = block.value("content").toString();
    if (type == QStringLiteral("link")) {
        const auto parts = content.split('|');
        const auto title = parts.value(1, QStringLiteral("Untitled"));
        return title;
    }
    return content;
}

} // namespace

QVariantList DataStore::searchPages(const QString& query, int limit) {
    QVariantList out;
    if (!m_ready) {
        return out;
    }

    const auto trimmed = query.trimmed();
    if (trimmed.isEmpty()) {
        return out;
    }

    const int clampedLimit = std::clamp(limit, 1, 200);

    QSqlQuery q(m_db);
    q.prepare(R"SQL(
        SELECT id, title, content_markdown
        FROM pages
        WHERE instr(lower(title), lower(?)) > 0
           OR instr(lower(content_markdown), lower(?)) > 0
        ORDER BY updated_at DESC, id ASC
        LIMIT ?
    )SQL");
    q.addBindValue(trimmed);
    q.addBindValue(trimmed);
    q.addBindValue(clampedLimit);

    if (!q.exec()) {
        qWarning() << "DataStore: searchPages failed:" << q.lastError().text();
        return out;
    }

    MarkdownBlocks codec;
    while (q.next()) {
        const auto pageId = q.value(0).toString();
        const auto title = q.value(1).toString();
        const auto markdown = q.value(2).toString();

        const bool titleMatch = contains_case_insensitive(title, trimmed);

        QVariantList blocks;
        if (!markdown.trimmed().isEmpty()) {
            blocks = codec.parseWithSpans(markdown);
        }

        bool anyBlockMatch = false;
        for (int i = 0; i < blocks.size(); ++i) {
            const auto block = blocks[i].toMap();
            const auto text = display_text_for_block(block);
            if (!contains_case_insensitive(text, trimmed)) {
                continue;
            }
            anyBlockMatch = true;

            QVariantMap result;
            result["pageId"] = pageId;
            result["blockId"] = QString();
            result["blockIndex"] = i;
            result["pageTitle"] = title;
            result["snippet"] = make_snippet(text, trimmed, 60);
            result["rank"] = titleMatch ? 1.0 : 0.5;
            out.append(result);
            if (out.size() >= clampedLimit) {
                return out;
            }
        }

        if (!anyBlockMatch && titleMatch) {
            QVariantMap result;
            result["pageId"] = pageId;
            result["blockId"] = QString();
            result["blockIndex"] = -1;
            result["pageTitle"] = title;
            result["snippet"] = make_snippet(title, trimmed, 30);
            result["rank"] = 1.0;
            out.append(result);
            if (out.size() >= clampedLimit) {
                return out;
            }
        }
    }
    return out;
}

QVariantList DataStore::getPagesForSync() {
    QVariantList pages;
    if (!m_ready) {
        qWarning() << "DataStore: Not initialized";
        return pages;
    }

    QElapsedTimer timer;
    if (sync_profile_enabled()) {
        timer.start();
    }

    QSqlQuery query(m_db);
    query.exec("SELECT id, notebook_id, title, icon, parent_id, content_markdown, depth, sort_order, created_by, last_updated_by, updated_at, full_width FROM pages ORDER BY sort_order, created_at");

    while (query.next()) {
        if (is_built_in_page(query.value(0).toString())) continue; // each device ships its own copy
        QVariantMap page;
        page["pageId"] = query.value(0).toString();
        page["notebookId"] = query.value(1).toString();
        page["title"] = query.value(2).toString();
        page["icon"] = normalize_page_icon(query.value(3));
        page["parentId"] = query.value(4).toString();
        page["contentMarkdown"] = query.value(5).toString();
        page["depth"] = query.value(6).toInt();
        page["sortOrder"] = query.value(7).toInt();
        page["createdBy"] = query.value(8).toString();
        page["lastUpdatedBy"] = query.value(9).toString();
        page["updatedAt"] = query.value(10).toString();
        page["fullWidth"] = query.value(11).toBool();
        pages.append(page);
    }

    if (sync_profile_enabled()) {
        qInfo() << "[SYNC_PROFILE] DataStore::getPagesForSync count=" << pages.size()
                << "elapsed_ms=" << timer.elapsed();
    }
    qDebug() << "DataStore: getPagesForSync count=" << pages.size();
    return pages;
}

QVariantList DataStore::getPagesForSyncSince(const QString& updatedAtCursor,
                                             const QString& pageIdCursor) {
    if (updatedAtCursor.isEmpty()) {
        return getPagesForSync();
    }

    QVariantList pages;
    if (!m_ready) {
        qWarning() << "DataStore: Not initialized";
        return pages;
    }

    QElapsedTimer timer;
    if (sync_profile_enabled()) {
        timer.start();
    }

    QSqlQuery query(m_db);
    query.prepare(R"SQL(
        SELECT id, notebook_id, title, icon, parent_id, content_markdown, depth, sort_order, created_by, last_updated_by, updated_at, full_width
        FROM pages
        WHERE updated_at > ?
           OR (updated_at = ? AND id > ?)
        ORDER BY updated_at, id
    )SQL");
    query.addBindValue(updatedAtCursor);
    query.addBindValue(updatedAtCursor);
    query.addBindValue(pageIdCursor);

    if (!query.exec()) {
        qWarning() << "DataStore: getPagesForSyncSince query failed:" << query.lastError().text();
        return pages;
    }

    while (query.next()) {
        if (is_built_in_page(query.value(0).toString())) continue; // each device ships its own copy
        QVariantMap page;
        page["pageId"] = query.value(0).toString();
        page["notebookId"] = query.value(1).toString();
        page["title"] = query.value(2).toString();
        page["icon"] = normalize_page_icon(query.value(3));
        page["parentId"] = query.value(4).toString();
        page["contentMarkdown"] = query.value(5).toString();
        page["depth"] = query.value(6).toInt();
        page["sortOrder"] = query.value(7).toInt();
        page["createdBy"] = query.value(8).toString();
        page["lastUpdatedBy"] = query.value(9).toString();
        page["updatedAt"] = query.value(10).toString();
        page["fullWidth"] = query.value(11).toBool();
        pages.append(page);
    }

    if (sync_profile_enabled()) {
        qInfo() << "[SYNC_PROFILE] DataStore::getPagesForSyncSince count=" << pages.size()
                << "cursorAt=" << updatedAtCursor << "cursorId=" << pageIdCursor
                << "elapsed_ms=" << timer.elapsed();
    }
    qDebug() << "DataStore: getPagesForSyncSince count=" << pages.size()
             << "cursorAt=" << updatedAtCursor << "cursorId=" << pageIdCursor;
    return pages;
}

QVariantList DataStore::getPendingPagesForSync() {
    QVariantList pages;
    if (!m_ready) {
        qWarning() << "DataStore: Not initialized";
        return pages;
    }

    QSqlQuery query(m_db);
    query.prepare(R"SQL(
        SELECT p.id, p.notebook_id, p.title, p.icon, p.parent_id, p.depth, p.sort_order,
               p.created_by, p.last_updated_by, p.updated_at,
               s.base_updated_at, s.content_patch, s.content_markdown, s.force_full,
               s.base_content_markdown, p.content_markdown, p.full_width
        FROM pending_page_sync s
        JOIN pages p ON p.id = s.page_id
        ORDER BY s.updated_at, s.page_id
    )SQL");
    if (!query.exec()) {
        qWarning() << "DataStore: getPendingPagesForSync query failed:" << query.lastError().text();
        return pages;
    }

    while (query.next()) {
        if (is_built_in_page(query.value(0).toString())) continue; // each device ships its own copy
        QVariantMap page;
        page["pageId"] = query.value(0).toString();
        page["notebookId"] = query.value(1).toString();
        page["title"] = query.value(2).toString();
        page["icon"] = normalize_page_icon(query.value(3));
        page["parentId"] = query.value(4).toString();
        page["depth"] = query.value(5).toInt();
        page["sortOrder"] = query.value(6).toInt();
        page["createdBy"] = query.value(7).toString();
        page["lastUpdatedBy"] = query.value(8).toString();
        page["updatedAt"] = query.value(9).toString();
        page["fullWidth"] = query.value(16).toBool();

        const auto patch = query.value(11).toString();
        const bool forceFull = query.value(13).toInt() != 0;
        if (!patch.isEmpty() && !forceFull) {
            page["contentPatch"] = patch;
            page["baseUpdatedAt"] = query.value(10).toString();
            // The pending row's patch always rebases onto the latest content,
            // so the page's current markdown is the patch result.
            page["baseHash"] = content_markdown_hash(query.value(14).toString());
            page["resultHash"] = content_markdown_hash(query.value(15).toString());
        } else if (forceFull || !query.value(12).isNull()) {
            page["contentMarkdown"] = query.value(12).toString();
        }
        pages.append(page);
    }

    if (sync_profile_enabled()) {
        qDebug() << "DataStore: getPendingPagesForSync count=" << pages.size();
    }
    return pages;
}

void DataStore::markPendingPagesSynced(const QVariantList& pages) {
    if (!m_ready || pages.isEmpty()) return;

    QSqlQuery query(m_db);
    query.prepare(QStringLiteral(
        "DELETE FROM pending_page_sync WHERE page_id = ? AND updated_at = ?"));

    int count = 0;
    m_db.transaction();
    for (const auto& entry : pages) {
        const auto page = entry.toMap();
        const auto pageId = page.value(QStringLiteral("pageId")).toString();
        const auto updatedAt = page.value(QStringLiteral("updatedAt")).toString();
        if (pageId.isEmpty() || updatedAt.isEmpty()) continue;

        query.bindValue(0, pageId);
        query.bindValue(1, updatedAt);
        if (query.exec()) {
            const int removed = query.numRowsAffected();
            count += removed;
            if (removed > 0) {
                // The peer now holds exactly this version, so it is the common ancestor of the
                // next divergence. Without it a page's creator has no base and cannot tell an
                // offline edit from an old copy.
                QSqlQuery base(m_db);
                base.prepare(QStringLiteral(
                    "UPDATE pages SET last_synced_at = updated_at, last_synced_title = title, "
                    "last_synced_content_markdown = content_markdown "
                    "WHERE id = ? AND updated_at = ? "
                    "AND NOT EXISTS (SELECT 1 FROM page_conflicts WHERE page_id = ?)"));
                base.addBindValue(pageId);
                base.addBindValue(updatedAt);
                base.addBindValue(pageId);
                base.exec();
            }
        } else {
            qWarning() << "DataStore: mark pending page synced failed:" << query.lastError().text();
        }
        query.finish();
    }
    m_db.commit();

    network::write_sync_trace(QStringLiteral("pending_page_sync_mark_sent"), {
        {QStringLiteral("count"), count},
    });
}

namespace {
// Hash page display metadata + content with MD5; collision resistance is not required here.
// Full width only contributes when set, so narrow pages hash like peers that predate the field.
QString page_content_hash(const QString& title, const QString& icon, const QString& content, bool fullWidth) {
    QCryptographicHash h(QCryptographicHash::Md5);
    h.addData(title.toUtf8());
    h.addData("\n");
    h.addData(icon.toUtf8());
    h.addData("\n");
    h.addData(content.toUtf8());
    if (fullWidth) h.addData("\nfull-width");
    return QString::fromLatin1(h.result().toHex());
}

void delete_pending_page_sync(QSqlDatabase& db, const QString& pageId) {
    if (pageId.isEmpty()) return;
    QSqlQuery q(db);
    q.prepare(QStringLiteral("DELETE FROM pending_page_sync WHERE page_id = ?"));
    q.addBindValue(pageId);
    if (!q.exec()) {
        qWarning() << "DataStore: delete pending page sync failed:" << q.lastError().text();
    }
}

void mark_page_pending_for_sync(QSqlDatabase& db,
                                const QString& pageId,
                                const QString& fallbackBaseUpdatedAt,
                                const QString& fallbackBaseMarkdown,
                                const QString& updatedAt,
                                const std::optional<QString>& latestMarkdown) {
    if (pageId.isEmpty() || updatedAt.isEmpty()) return;

    QString baseUpdatedAt = fallbackBaseUpdatedAt;
    QString baseMarkdown = fallbackBaseMarkdown;

    QSqlQuery existing(db);
    existing.prepare(QStringLiteral(
        "SELECT base_updated_at, base_content_markdown FROM pending_page_sync WHERE page_id = ?"));
    existing.addBindValue(pageId);
    if (existing.exec() && existing.next()) {
        baseUpdatedAt = existing.value(0).toString();
        baseMarkdown = existing.value(1).toString();
    }
    existing.finish();
    if (baseUpdatedAt.isNull()) baseUpdatedAt = QStringLiteral("");
    if (baseMarkdown.isNull()) baseMarkdown = QStringLiteral("");

    QString contentPatch = QStringLiteral("");
    QVariant contentMarkdown;
    bool forceFull = false;
    if (latestMarkdown.has_value()) {
        const auto delta = build_page_sync_delta(baseUpdatedAt, baseMarkdown, updatedAt, *latestMarkdown);
        contentPatch = delta.content_patch;
        if (contentPatch.isNull()) contentPatch = QStringLiteral("");
        forceFull = delta.force_full;
        if (forceFull) {
            contentMarkdown = delta.content_markdown;
        }
        network::write_sync_trace(QStringLiteral("pending_page_sync_upsert"), {
            {QStringLiteral("pageId"), pageId},
            {QStringLiteral("usesPatch"), page_sync_delta_uses_patch(delta)},
            {QStringLiteral("patchBytes"), delta.content_patch.toUtf8().size()},
            {QStringLiteral("fullBytes"), latestMarkdown->toUtf8().size()},
        });
    } else {
        network::write_sync_trace(QStringLiteral("pending_page_sync_upsert"), {
            {QStringLiteral("pageId"), pageId},
            {QStringLiteral("usesPatch"), false},
            {QStringLiteral("patchBytes"), 0},
            {QStringLiteral("fullBytes"), 0},
        });
    }

    QSqlQuery upsert(db);
    upsert.prepare(R"SQL(
        INSERT INTO pending_page_sync (
            page_id, base_updated_at, base_content_markdown, updated_at,
            content_patch, content_markdown, force_full
        )
        VALUES (?, ?, ?, ?, ?, ?, ?)
        ON CONFLICT(page_id) DO UPDATE SET
            base_updated_at = excluded.base_updated_at,
            base_content_markdown = excluded.base_content_markdown,
            updated_at = excluded.updated_at,
            content_patch = excluded.content_patch,
            content_markdown = excluded.content_markdown,
            force_full = excluded.force_full;
    )SQL");
    upsert.addBindValue(pageId);
    upsert.addBindValue(baseUpdatedAt);
    upsert.addBindValue(baseMarkdown);
    upsert.addBindValue(updatedAt);
    upsert.addBindValue(contentPatch);
    upsert.addBindValue(contentMarkdown);
    upsert.addBindValue(forceFull ? 1 : 0);
    if (!upsert.exec()) {
        qWarning() << "DataStore: upsert pending page sync failed:" << upsert.lastError().text();
    }
}
} // namespace

QVariantList DataStore::getPageManifest() const {
    QVariantList manifest;
    if (!m_ready) return manifest;

    QElapsedTimer timer;
    if (sync_profile_enabled()) timer.start();

    QSqlQuery query(m_db);
    query.exec("SELECT id, updated_at, title, icon, content_markdown, full_width FROM pages ORDER BY sort_order, created_at");

    while (query.next()) {
        if (is_built_in_page(query.value(0).toString())) continue; // each device ships its own copy
        QVariantMap entry;
        entry["pageId"]      = query.value(0).toString();
        entry["updatedAt"]   = query.value(1).toString();
        entry["contentHash"] = page_content_hash(query.value(2).toString(),
                                                 normalize_page_icon(query.value(3)),
                                                 query.value(4).toString(),
                                                 query.value(5).toBool());
        manifest.append(entry);
    }

    if (sync_profile_enabled()) {
        qInfo() << "[SYNC_PROFILE] DataStore::getPageManifest count=" << manifest.size()
                << "elapsed_ms=" << timer.elapsed();
    }
    return manifest;
}

QVariantList DataStore::getPagesForSyncFiltered(const QVariantList& peerManifest) const {
    if (!m_ready) return {};

    // Build peer hash map: pageId -> contentHash
    QHash<QString, QString> peerHashes;
    peerHashes.reserve(peerManifest.size());
    for (const auto& v : peerManifest) {
        const auto m = v.toMap();
        const QString id   = m.value(QStringLiteral("pageId")).toString();
        const QString hash = m.value(QStringLiteral("contentHash")).toString();
        if (!id.isEmpty()) peerHashes.insert(id, hash);
    }

    QElapsedTimer timer;
    if (sync_profile_enabled()) timer.start();

    QVariantList pages;
    QSqlQuery query(m_db);
    query.exec("SELECT id, notebook_id, title, icon, parent_id, content_markdown, depth, sort_order, "
               "created_by, last_updated_by, updated_at, full_width FROM pages ORDER BY sort_order, created_at");

    while (query.next()) {
        if (is_built_in_page(query.value(0).toString())) continue; // each device ships its own copy
        const QString id      = query.value(0).toString();
        const QString title   = query.value(2).toString();
        const QString icon    = normalize_page_icon(query.value(3));
        const QString content = query.value(5).toString();

        const bool fullWidth  = query.value(11).toBool();
        const QString localHash = page_content_hash(title, icon, content, fullWidth);
        const auto it = peerHashes.constFind(id);
        if (it != peerHashes.constEnd() && it.value() == localHash) {
            continue; // peer already has this exact page
        }

        QVariantMap page;
        page["pageId"]          = id;
        page["notebookId"]      = query.value(1).toString();
        page["title"]           = title;
        page["icon"]            = icon;
        page["parentId"]        = query.value(4).toString();
        page["contentMarkdown"] = content;
        page["depth"]           = query.value(6).toInt();
        page["sortOrder"]       = query.value(7).toInt();
        page["createdBy"]       = query.value(8).toString();
        page["lastUpdatedBy"]   = query.value(9).toString();
        page["updatedAt"]       = query.value(10).toString();
        page["fullWidth"]       = fullWidth;
        pages.append(page);
    }

    if (sync_profile_enabled()) {
        qInfo() << "[SYNC_PROFILE] DataStore::getPagesForSyncFiltered"
                << "peer_manifest=" << peerManifest.size()
                << "filtered_out=" << (peerManifest.size() - (pages.size() < peerManifest.size()
                                        ? static_cast<int>(peerManifest.size()) - pages.size() : 0))
                << "sending=" << pages.size()
                << "elapsed_ms=" << timer.elapsed();
    }
    return pages;
}

void DataStore::markPagesAsSynced(const QVariantList& pagesOrIds) {
    if (!m_ready) return;
    if (pagesOrIds.isEmpty()) return;

    auto pageIdFor = [](const QVariant& v) -> QString {
        if (v.canConvert<QVariantMap>()) {
            const auto m = v.toMap();
            return m.value(QStringLiteral("pageId")).toString();
        }
        return v.toString();
    };

    m_db.transaction();
    QSqlQuery q(m_db);
    q.prepare(R"SQL(
        UPDATE pages
        SET last_synced_at = updated_at,
            last_synced_title = title,
            last_synced_content_markdown = content_markdown
        WHERE id = ?
          AND NOT EXISTS (SELECT 1 FROM page_conflicts WHERE page_id = ?)
    )SQL");

    for (const auto& v : pagesOrIds) {
        const auto pageId = pageIdFor(v);
        if (pageId.isEmpty()) continue;
        q.bindValue(0, pageId);
        q.bindValue(1, pageId);
        q.exec();
        q.finish();
    }
    m_db.commit();
}

QVariantList DataStore::getPageConflicts() {
    QVariantList out;
    if (!m_ready) return out;

    QSqlQuery q(m_db);
    q.exec(R"SQL(
        SELECT page_id, local_title, remote_title,
               local_device_name, remote_device_name,
               local_updated_at, remote_updated_at, created_at
        FROM page_conflicts
        WHERE page_id NOT IN (SELECT id FROM trashed_pages)
        ORDER BY created_at DESC, page_id ASC
    )SQL");

    while (q.next()) {
        QVariantMap row;
        row["pageId"] = q.value(0).toString();
        row["localTitle"] = q.value(1).toString();
        row["remoteTitle"] = q.value(2).toString();
        row["localDeviceName"] = q.value(3).toString();
        row["remoteDeviceName"] = q.value(4).toString();
        row["localUpdatedAt"] = q.value(5).toString();
        row["remoteUpdatedAt"] = q.value(6).toString();
        row["createdAt"] = q.value(7).toString();
        out.append(row);
    }
    return out;
}

QVariantMap DataStore::getPageConflict(const QString& pageId) {
    QVariantMap out;
    if (!m_ready || pageId.isEmpty()) return out;

    QSqlQuery q(m_db);
    q.prepare(R"SQL(
        SELECT page_id,
               base_updated_at, local_updated_at, remote_updated_at,
               base_title, local_title, remote_title,
               local_device_name, remote_device_name,
               base_content_markdown, local_content_markdown, remote_content_markdown,
               created_at
        FROM page_conflicts
        WHERE page_id = ?
    )SQL");
    q.addBindValue(pageId);
    if (!q.exec() || !q.next()) {
        return out;
    }

    out["pageId"] = q.value(0).toString();
    out["baseUpdatedAt"] = q.value(1).toString();
    out["localUpdatedAt"] = q.value(2).toString();
    out["remoteUpdatedAt"] = q.value(3).toString();
    out["baseTitle"] = q.value(4).toString();
    out["localTitle"] = q.value(5).toString();
    out["remoteTitle"] = q.value(6).toString();
    out["localDeviceName"] = q.value(7).toString();
    out["remoteDeviceName"] = q.value(8).toString();
    out["baseContentMarkdown"] = q.value(9).toString();
    out["localContentMarkdown"] = q.value(10).toString();
    out["remoteContentMarkdown"] = q.value(11).toString();
    out["createdAt"] = q.value(12).toString();
    return out;
}

bool DataStore::hasPageConflict(const QString& pageId) {
    if (!m_ready || pageId.isEmpty()) return false;
    QSqlQuery q(m_db);
    q.prepare("SELECT 1 FROM page_conflicts WHERE page_id = ? LIMIT 1");
    q.addBindValue(pageId);
    return q.exec() && q.next();
}

QVariantMap DataStore::previewMergeForPageConflict(const QString& pageId) {
    QVariantMap out;
    const auto conflict = getPageConflict(pageId);
    if (conflict.isEmpty()) return out;

    const auto base = conflict.value(QStringLiteral("baseContentMarkdown")).toString().toUtf8();
    const auto ours = conflict.value(QStringLiteral("localContentMarkdown")).toString().toUtf8();
    const auto theirs = conflict.value(QStringLiteral("remoteContentMarkdown")).toString().toUtf8();

    const auto result = zinc::three_way_merge_text(
        std::string_view(base.constData(), static_cast<size_t>(base.size())),
        std::string_view(ours.constData(), static_cast<size_t>(ours.size())),
        std::string_view(theirs.constData(), static_cast<size_t>(theirs.size())));

    out["mergedMarkdown"] = QString::fromUtf8(result.merged);
    out["clean"] = result.clean();
    out["kind"] = (result.kind == zinc::ThreeWayMergeResult::Kind::Clean)
        ? QStringLiteral("clean")
        : (result.kind == zinc::ThreeWayMergeResult::Kind::Conflict)
            ? QStringLiteral("conflict")
            : QStringLiteral("fallback");
    out["mergedTitle"] = merge_conflict_title(conflict.value(QStringLiteral("baseTitle")).toString(),
                                              conflict.value(QStringLiteral("localTitle")).toString(),
                                              conflict.value(QStringLiteral("remoteTitle")).toString());
    return out;
}

void DataStore::resolvePageConflict(const QString& pageId, const QString& resolution) {
    if (!m_ready || pageId.isEmpty()) return;

    const auto conflict = getPageConflict(pageId);
    if (conflict.isEmpty()) return;

    const auto resolvedUpdatedAt = monotonic_conflict_resolution_timestamp(conflict);

    const auto localTitle = conflict.value(QStringLiteral("localTitle")).toString();
    const auto remoteTitle = conflict.value(QStringLiteral("remoteTitle")).toString();
    const auto baseTitle = conflict.value(QStringLiteral("baseTitle")).toString();
    const auto localMd = conflict.value(QStringLiteral("localContentMarkdown")).toString();
    const auto remoteMd = conflict.value(QStringLiteral("remoteContentMarkdown")).toString();

    QString resolvedTitle;
    QString resolvedMd;

    if (resolution == QStringLiteral("remote")) {
        resolvedTitle = normalize_title(remoteTitle);
        resolvedMd = remoteMd;
    } else if (resolution == QStringLiteral("merge")) {
        const auto preview = previewMergeForPageConflict(pageId);
        if (preview.value(QStringLiteral("kind")).toString() != QStringLiteral("clean")) {
            qWarning() << "DataStore: refusing non-clean conflict merge"
                       << "pageId=" << pageId
                       << "kind=" << preview.value(QStringLiteral("kind")).toString();
            return;
        }
        resolvedTitle = merge_conflict_title(baseTitle, localTitle, remoteTitle);
        resolvedMd = preview.value(QStringLiteral("mergedMarkdown")).toString();
    } else {
        // Default: keep local
        resolvedTitle = normalize_title(localTitle);
        resolvedMd = localMd;
    }

    if (sync_conflict_debug_enabled()) {
        qInfo() << "DataStore: resolvePageConflict"
                << "pageId=" << pageId
                << "resolution=" << resolution
                << "localUpdatedAt=" << conflict.value(QStringLiteral("localUpdatedAt")).toString()
                << "remoteUpdatedAt=" << conflict.value(QStringLiteral("remoteUpdatedAt")).toString()
                << "resolvedUpdatedAt=" << resolvedUpdatedAt
                << "localBytes=" << localMd.toUtf8().size()
                << "remoteBytes=" << remoteMd.toUtf8().size()
                << "resolvedBytes=" << resolvedMd.toUtf8().size();
    }

    m_db.transaction();

    QSqlQuery upsert(m_db);
    upsert.prepare(R"SQL(
        INSERT INTO pages (
            id, notebook_id, title, parent_id, content_markdown, depth, sort_order,
            last_synced_at, last_synced_title, last_synced_content_markdown,
            updated_at
        )
        VALUES (
            ?,
            COALESCE((SELECT notebook_id FROM pages WHERE id = ?), ?),
            ?,
            COALESCE((SELECT parent_id FROM pages WHERE id = ?), ''),
            ?,
            COALESCE((SELECT depth FROM pages WHERE id = ?), 0),
            COALESCE((SELECT sort_order FROM pages WHERE id = ?), 0),
            ?,
            ?,
            ?,
            ?
        )
        ON CONFLICT(id) DO UPDATE SET
            title = excluded.title,
            content_markdown = excluded.content_markdown,
            updated_at = excluded.updated_at,
            last_synced_at = excluded.last_synced_at,
            last_synced_title = excluded.last_synced_title,
            last_synced_content_markdown = excluded.last_synced_content_markdown;
    )SQL");
    upsert.addBindValue(pageId);
    upsert.addBindValue(pageId);
    upsert.addBindValue(ensureDefaultNotebook());
    upsert.addBindValue(resolvedTitle);
    upsert.addBindValue(pageId);
    upsert.addBindValue(resolvedMd);
    upsert.addBindValue(pageId);
    upsert.addBindValue(pageId);
    upsert.addBindValue(resolvedUpdatedAt);
    upsert.addBindValue(resolvedTitle);
    upsert.addBindValue(resolvedMd);
    upsert.addBindValue(resolvedUpdatedAt);
    upsert.exec();

    QSqlQuery del(m_db);
    del.prepare("DELETE FROM page_conflicts WHERE page_id = ?");
    del.addBindValue(pageId);
    del.exec();

    // The peer holds the conflict's remote version, so the resolution goes out as a delta on
    // top of it. A pending row left from the local edit diffs against an older base the peer
    // no longer has, so it is replaced rather than extended.
    delete_pending_page_sync(m_db, pageId);
    mark_page_pending_for_sync(m_db, pageId,
                               conflict.value(QStringLiteral("remoteUpdatedAt")).toString(),
                               remoteMd, resolvedUpdatedAt, resolvedMd);

    m_db.commit();

    emit pagesChanged();
    emit pageContentChanged(pageId);
    emit pageConflictsChanged();
    emit pageConflictResolved(pageId);
}

QVariantList DataStore::getDeletedPagesForSync() {
    QVariantList deletedPages;
    if (!m_ready) {
        return deletedPages;
    }

    QSqlQuery query(m_db);
    query.exec(R"SQL(
        SELECT page_id, deleted_at
        FROM deleted_pages
        ORDER BY deleted_at, page_id
    )SQL");

    while (query.next()) {
        QVariantMap entry;
        entry["pageId"] = query.value(0).toString();
        entry["deletedAt"] = query.value(1).toString();
        deletedPages.append(entry);
    }
    return deletedPages;
}

namespace {

struct ParsedDataUrl {
    QString mime;
    QByteArray bytes;
};

std::optional<ParsedDataUrl> parse_data_url(const QString& dataUrl) {
    // data:<mime>;base64,<payload>
    static const QRegularExpression re(R"(^data:([^;]+);base64,(.+)$)");
    const auto m = re.match(dataUrl);
    if (!m.hasMatch()) return std::nullopt;
    const auto mime = m.captured(1).trimmed();
    const auto b64 = m.captured(2).trimmed();
    if (mime.isEmpty() || b64.isEmpty()) return std::nullopt;

    const auto bytes = QByteArray::fromBase64(b64.toLatin1(), QByteArray::Base64Encoding);
    if (bytes.isEmpty()) return std::nullopt;
    return ParsedDataUrl{mime, bytes};
}

} // namespace

QString DataStore::saveAttachmentFromDataUrl(const QString& dataUrl) {
    if (!m_ready) return {};
    const auto parsed = parse_data_url(dataUrl);
    if (!parsed) return {};

    const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const auto updatedAt = now_timestamp_utc();

    if (!write_bytes_atomic(attachmentFilePath(id), parsed->bytes)) {
        qWarning() << "DataStore: saveAttachmentFromDataUrl failed to write file id=" << id;
        return {};
    }

    QSqlQuery upsert(m_db);
    upsert.prepare(R"SQL(
        INSERT INTO attachments (id, mime_type, file_name, updated_at)
        VALUES (?, ?, ?, ?)
        ON CONFLICT(id) DO UPDATE SET
            mime_type = excluded.mime_type,
            file_name = excluded.file_name,
            updated_at = excluded.updated_at;
    )SQL");
    upsert.addBindValue(id);
    upsert.addBindValue(parsed->mime);
    upsert.addBindValue(id);
    upsert.addBindValue(updatedAt);
    if (!upsert.exec()) {
        qWarning() << "DataStore: saveAttachmentFromDataUrl failed:" << upsert.lastError().text();
        return {};
    }

    emit attachmentsChanged();
    return id;
}

QVariantList DataStore::getAttachmentsForSync() {
    QVariantList out;
    if (!m_ready) return out;

    QSqlQuery query(m_db);
    query.exec(R"SQL(
        SELECT id, mime_type, file_name, updated_at
        FROM attachments
        ORDER BY updated_at, id
    )SQL");

    while (query.next()) {
        const auto id = query.value(0).toString();
        const auto fileName = query.value(2).toString().isEmpty() ? id : query.value(2).toString();
        const auto path = attachmentFilePath(fileName);
        const auto bytes = read_file_bytes(path);
        if (!bytes || bytes->isEmpty()) {
            qWarning() << "DataStore: Missing attachment file id=" << id << "path=" << path;
            continue;
        }
        QVariantMap entry;
        entry["attachmentId"] = id;
        entry["mimeType"] = query.value(1).toString();
        entry["dataBase64"] = QString::fromLatin1(bytes->toBase64());
        entry["updatedAt"] = query.value(3).toString();
        out.append(entry);
    }
    return out;
}

QVariantList DataStore::getAttachmentsForSyncSince(const QString& updatedAtCursor,
                                                   const QString& attachmentIdCursor) {
    if (updatedAtCursor.isEmpty()) {
        return getAttachmentsForSync();
    }

    QVariantList out;
    if (!m_ready) return out;

    QSqlQuery query(m_db);
    query.prepare(R"SQL(
        SELECT id, mime_type, file_name, updated_at
        FROM attachments
        WHERE updated_at > ?
           OR (updated_at = ? AND id > ?)
        ORDER BY updated_at, id
    )SQL");
    query.addBindValue(updatedAtCursor);
    query.addBindValue(updatedAtCursor);
    query.addBindValue(attachmentIdCursor);
    if (!query.exec()) {
        qWarning() << "DataStore: getAttachmentsForSyncSince query failed:" << query.lastError().text();
        return out;
    }

    while (query.next()) {
        const auto id = query.value(0).toString();
        const auto fileName = query.value(2).toString().isEmpty() ? id : query.value(2).toString();
        const auto path = attachmentFilePath(fileName);
        const auto bytes = read_file_bytes(path);
        if (!bytes || bytes->isEmpty()) {
            qWarning() << "DataStore: Missing attachment file id=" << id << "path=" << path;
            continue;
        }
        QVariantMap entry;
        entry["attachmentId"] = id;
        entry["mimeType"] = query.value(1).toString();
        entry["dataBase64"] = QString::fromLatin1(bytes->toBase64());
        entry["updatedAt"] = query.value(3).toString();
        out.append(entry);
    }
    return out;
}

QVariantList DataStore::getAttachmentManifest() const {
    QVariantList manifest;
    if (!m_ready) return manifest;

    QElapsedTimer timer;
    if (sync_profile_enabled()) timer.start();

    QSqlQuery query(m_db);
    query.exec("SELECT id, updated_at FROM attachments ORDER BY updated_at, id");
    while (query.next()) {
        QVariantMap entry;
        entry["attachmentId"] = query.value(0).toString();
        entry["updatedAt"]    = query.value(1).toString();
        manifest.append(entry);
    }

    if (sync_profile_enabled()) {
        qInfo() << "[SYNC_PROFILE] DataStore::getAttachmentManifest count=" << manifest.size()
                << "elapsed_ms=" << timer.elapsed();
    }
    return manifest;
}

QVariantList DataStore::getAttachmentsForSyncFiltered(const QVariantList& peerManifest) const {
    if (!m_ready) return {};

    QSet<QString> peerIds;
    peerIds.reserve(peerManifest.size());
    for (const auto& v : peerManifest) {
        const QString id = v.toMap().value(QStringLiteral("attachmentId")).toString();
        if (!id.isEmpty()) peerIds.insert(id);
    }

    QElapsedTimer timer;
    if (sync_profile_enabled()) timer.start();

    QVariantList out;
    QSqlQuery query(m_db);
    query.exec("SELECT id, mime_type, file_name, updated_at FROM attachments ORDER BY updated_at, id");
    while (query.next()) {
        const QString id = query.value(0).toString();
        if (peerIds.contains(id)) continue; // peer already has this attachment

        const QString fileName = query.value(2).toString().isEmpty() ? id : query.value(2).toString();
        const auto bytes = read_file_bytes(attachmentFilePath(fileName));
        if (!bytes || bytes->isEmpty()) {
            qWarning() << "DataStore: Missing attachment file id=" << id;
            continue;
        }
        QVariantMap entry;
        entry["attachmentId"] = id;
        entry["mimeType"]     = query.value(1).toString();
        entry["dataBase64"]   = QString::fromLatin1(bytes->toBase64());
        entry["updatedAt"]    = query.value(3).toString();
        out.append(entry);
    }

    if (sync_profile_enabled()) {
        qInfo() << "[SYNC_PROFILE] DataStore::getAttachmentsForSyncFiltered"
                << "peer_manifest=" << peerManifest.size()
                << "sending=" << out.size()
                << "elapsed_ms=" << timer.elapsed();
    }
    return out;
}

QVariantList DataStore::getAttachmentsByIds(const QVariantList& attachmentIds) {
    QVariantList out;
    if (!m_ready) return out;
    if (attachmentIds.isEmpty()) return out;

    QSet<QString> ids;
    ids.reserve(attachmentIds.size());
    for (const auto& item : attachmentIds) {
        const auto id = normalize_attachment_id(item.toString());
        if (id.isEmpty() || !is_safe_attachment_id(id)) continue;
        ids.insert(id);
    }
    if (ids.isEmpty()) return out;

    QStringList placeholders;
    placeholders.reserve(ids.size());
    for (int i = 0; i < ids.size(); ++i) {
        placeholders.append(QStringLiteral("?"));
    }

    QSqlQuery query(m_db);
    query.prepare(QStringLiteral(
        "SELECT id, mime_type, file_name, updated_at "
        "FROM attachments "
        "WHERE id IN (%1) "
        "ORDER BY updated_at, id").arg(placeholders.join(',')));
    for (const auto& id : ids) {
        query.addBindValue(id);
    }
    if (!query.exec()) {
        qWarning() << "DataStore: getAttachmentsByIds query failed:" << query.lastError().text();
        return out;
    }

    while (query.next()) {
        const auto id = query.value(0).toString();
        const auto fileName = query.value(2).toString().isEmpty() ? id : query.value(2).toString();
        const auto path = attachmentFilePath(fileName);
        const auto bytes = read_file_bytes(path);
        if (!bytes || bytes->isEmpty()) {
            qWarning() << "DataStore: Missing attachment file id=" << id << "path=" << path;
            continue;
        }
        QVariantMap entry;
        entry["attachmentId"] = id;
        entry["mimeType"] = query.value(1).toString();
        entry["dataBase64"] = QString::fromLatin1(bytes->toBase64());
        entry["updatedAt"] = query.value(3).toString();
        out.append(entry);
    }
    return out;
}

void DataStore::applyAttachmentUpdates(const QVariantList& attachments) {
    if (!m_ready) return;
    if (attachments.isEmpty()) return;

    const bool debugAttachments = qEnvironmentVariableIsSet("ZINC_DEBUG_ATTACHMENTS");
    const bool debugSync = qEnvironmentVariableIsSet("ZINC_DEBUG_SYNC");

    // Pre-fetch existing attachment IDs to avoid redundant file writes and DB upserts.
    // Attachments are immutable once written — if we already have it, skip entirely.
    QSet<QString> existingIds;
    {
        QSqlQuery existingQuery(m_db);
        existingQuery.exec("SELECT id FROM attachments");
        while (existingQuery.next()) {
            existingIds.insert(existingQuery.value(0).toString());
        }
    }

    m_db.transaction();

    QSqlQuery upsert(m_db);
    upsert.prepare(R"SQL(
        INSERT INTO attachments (id, mime_type, file_name, updated_at)
        VALUES (?, ?, ?, ?)
        ON CONFLICT(id) DO UPDATE SET
            mime_type = excluded.mime_type,
            file_name = excluded.file_name,
            updated_at = excluded.updated_at;
    )SQL");

    int newCount = 0;
    for (const auto& item : attachments) {
        const auto map = item.toMap();
        const auto id = map.value(QStringLiteral("attachmentId")).toString().isEmpty()
            ? map.value(QStringLiteral("id")).toString()
            : map.value(QStringLiteral("attachmentId")).toString();
        const auto mime = map.value(QStringLiteral("mimeType")).toString().isEmpty()
            ? map.value(QStringLiteral("mime_type")).toString()
            : map.value(QStringLiteral("mimeType")).toString();
        const auto b64 = map.value(QStringLiteral("dataBase64")).toString().isEmpty()
            ? (map.value(QStringLiteral("data_base64")).toString().isEmpty()
                ? map.value(QStringLiteral("data")).toString()
                : map.value(QStringLiteral("data_base64")).toString())
            : map.value(QStringLiteral("dataBase64")).toString();
        const auto updatedAt = map.value(QStringLiteral("updatedAt")).toString().isEmpty()
            ? map.value(QStringLiteral("updated_at")).toString()
            : map.value(QStringLiteral("updatedAt")).toString();
        if (id.isEmpty() || mime.isEmpty() || b64.isEmpty() || updatedAt.isEmpty()) continue;

        const auto normalizedId = normalize_attachment_id(id);
        if (!is_safe_attachment_id(normalizedId)) continue;

        // Skip if we already have this attachment — avoids disk I/O and the DB upsert.
        if (existingIds.contains(normalizedId)) continue;

        const auto bytes = QByteArray::fromBase64(b64.toLatin1(), QByteArray::Base64Encoding);
        if (bytes.isEmpty()) continue;
        if (!write_bytes_atomic(attachmentFilePath(normalizedId), bytes)) continue;

        upsert.bindValue(0, normalizedId);
        upsert.bindValue(1, mime);
        upsert.bindValue(2, normalizedId);
        upsert.bindValue(3, updatedAt);
        upsert.exec();
        upsert.finish();
        ++newCount;
    }

    m_db.commit();
    if (debugAttachments || debugSync) {
        QSqlQuery countQuery(m_db);
        countQuery.exec(QStringLiteral("SELECT COUNT(*) FROM attachments"));
        const int afterCount = countQuery.next() ? countQuery.value(0).toInt() : -1;
        qInfo() << "DataStore: applyAttachmentUpdates total=" << attachments.size()
                << "new=" << newCount
                << "skippedExisting=" << (attachments.size() - newCount)
                << "attachmentsCountAfter=" << afterCount;
    }
    // Only notify listeners when at least one new attachment was actually written.
    // Emitting unconditionally was causing an echo loop: received attachments →
    // attachmentsChanged → scheduleOutgoingSnapshot → re-send the same attachments.
    if (newCount > 0) {
        emit attachmentsChanged();
    }
}

QVariantList DataStore::getDeletedPagesForSyncSince(const QString& deletedAtCursor,
                                                    const QString& pageIdCursor) {
    if (deletedAtCursor.isEmpty()) {
        return getDeletedPagesForSync();
    }

    QVariantList deletedPages;
    if (!m_ready) {
        return deletedPages;
    }

    QSqlQuery query(m_db);
    query.prepare(R"SQL(
        SELECT page_id, deleted_at
        FROM deleted_pages
        WHERE deleted_at > ?
           OR (deleted_at = ? AND page_id > ?)
        ORDER BY deleted_at, page_id
    )SQL");
    query.addBindValue(deletedAtCursor);
    query.addBindValue(deletedAtCursor);
    query.addBindValue(pageIdCursor);

    if (!query.exec()) {
        qWarning() << "DataStore: getDeletedPagesForSyncSince query failed:" << query.lastError().text();
        return deletedPages;
    }

    while (query.next()) {
        QVariantMap entry;
        entry["pageId"] = query.value(0).toString();
        entry["deletedAt"] = query.value(1).toString();
        deletedPages.append(entry);
    }
    return deletedPages;
}

QVariantMap DataStore::getPage(const QString& pageId) {
    QVariantMap page;
    
    if (!m_ready) return page;
    if (isFilePageId(pageId)) return filePage(pageId);
    
    QSqlQuery query(m_db);
    query.prepare("SELECT id, notebook_id, title, icon, parent_id, content_markdown, depth, sort_order, created_by, last_updated_by, created_at, updated_at, full_width FROM pages WHERE id = ?");
    query.addBindValue(pageId);
    
    if (query.exec() && query.next()) {
        page["pageId"] = query.value(0).toString();
        page["notebookId"] = query.value(1).toString();
        page["title"] = query.value(2).toString();
        page["icon"] = normalize_page_icon(query.value(3));
        page["parentId"] = query.value(4).toString();
        page["contentMarkdown"] = query.value(5).toString();
        page["depth"] = query.value(6).toInt();
        page["sortOrder"] = query.value(7).toInt();
        const auto createdBy = query.value(8).toString();
        const auto lastUpdatedBy = query.value(9).toString();
        page["createdBy"] = createdBy;
        page["lastUpdatedBy"] = lastUpdatedBy;
        page["isShared"] = page_authors_are_shared(createdBy, lastUpdatedBy, local_author_names());
        page["createdAt"] = query.value(10).toString();
        page["updatedAt"] = query.value(11).toString();
        page["fullWidth"] = query.value(12).toBool();
        const auto shareState = pageShareState(pageId);
        for (auto it = shareState.cbegin(); it != shareState.cend(); ++it) {
            page.insert(it.key(), it.value());
        }
        page["isShared"] = shareState.value(QStringLiteral("isIncomingSharedPage")).toBool()
            || page.value(QStringLiteral("isShared")).toBool();
    }
    
    return page;
}

QString DataStore::createPage(const QString& title,
                              const QString& parentId,
                              const QString& notebookId,
                              int depth,
                              int sortOrder) {
    // File pages are leaves: notes cannot be nested under a file another device may lack.
    // Built-in pages hold no subpages either.
    if (!m_ready || isFilePageId(parentId) || is_built_in_page(parentId)) return {};

    // A subpage lives in its parent's notebook. Resolving it here (not leaving it empty) also
    // lets the sibling title check below see the parent's existing children.
    const auto resolvedNotebookId =
        !notebookId.isEmpty() ? notebookId
        : parentId.isEmpty()  ? ensureDefaultNotebook()
                              : getPage(parentId).value(QStringLiteral("notebookId")).toString();
    const auto resolvedTitle = unique_sibling_page_title(m_db, title, parentId, resolvedNotebookId);
    const auto pageId = insertPage(QUuid::createUuid().toString(QUuid::WithoutBraces), resolvedTitle,
                                   parentId, resolvedNotebookId, depth, sortOrder, kDefaultPageIcon, {});
    if (!pageId.isEmpty()) emit pagesChanged();
    return pageId;
}

QString DataStore::insertPage(const QString& pageId,
                              const QString& title,
                              const QString& parentId,
                              const QString& notebookId,
                              int depth,
                              int sortOrder,
                              const QString& icon,
                              const QString& contentMarkdown) {
    const auto updatedAt = now_timestamp_utc();
    const auto authorName = current_user_name();

    QSqlQuery query(m_db);
    query.prepare(R"SQL(
        INSERT INTO pages (
            id, notebook_id, title, icon, parent_id, content_markdown, depth, sort_order,
            created_by, last_updated_by, updated_at
        )
        VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
    )SQL");
    query.addBindValue(pageId);
    query.addBindValue(notebookId);
    query.addBindValue(title);
    query.addBindValue(icon);
    query.addBindValue(normalize_parent_id(parentId));
    query.addBindValue(contentMarkdown.isNull() ? QStringLiteral("") : contentMarkdown);
    query.addBindValue(std::max(depth, 0));
    query.addBindValue(sortOrder);
    query.addBindValue(authorName);
    query.addBindValue(authorName);
    query.addBindValue(updatedAt);
    if (!query.exec()) {
        qWarning() << "DataStore: Failed to create page:" << query.lastError().text();
        emit error(tr("Failed to create page: %1").arg(query.lastError().text()));
        return {};
    }

    // A page recreated with a known id (journal pages) must not stay deleted for sync.
    QSqlQuery tombstone(m_db);
    tombstone.prepare(QStringLiteral("DELETE FROM deleted_pages WHERE page_id = ?"));
    tombstone.addBindValue(pageId);
    tombstone.exec();

    mark_page_pending_for_sync(m_db, pageId, QString(), QString(), updatedAt,
                               contentMarkdown.isEmpty() ? std::nullopt : std::optional<QString>(contentMarkdown));
    return pageId;
}

QString DataStore::createPageFromTemplate(const QString& templatePageId,
                                          const QString& title,
                                          const QString& parentId,
                                          const QString& notebookId,
                                          int depth,
                                          int sortOrder,
                                          bool expandMacros) {
    if (!m_ready || templatePageId.isEmpty() || isFilePageId(templatePageId) || isFilePageId(parentId)) {
        return {};
    }

    const auto templatePage = getPage(templatePageId);
    if (templatePage.isEmpty()) {
        return {};
    }

    TemplateMacroContext macros;
    macros.userName = current_user_name();
    macros.parentTitle = parentId.isEmpty() ? QString() : getPage(parentId).value(QStringLiteral("title")).toString();
    const auto expandTitle = [&](const QString& text) {
        return expandMacros ? expandTemplateMacros(text, macros) : text;
    };
    const auto resolvedTitle = normalize_title(expandTitle(
        title.trimmed().isEmpty()
            ? templatePage.value(QStringLiteral("title")).toString()
            : title));
    const auto pageId = createPage(resolvedTitle, parentId, notebookId, depth, sortOrder);
    if (pageId.isEmpty()) {
        return {};
    }
    // Content macros see the final title (after de-duplication) and resolved notebook.
    const auto createdPage = getPage(pageId);
    macros.title = createdPage.value(QStringLiteral("title")).toString();
    macros.notebookName = getNotebook(createdPage.value(QStringLiteral("notebookId")).toString())
                              .value(QStringLiteral("name")).toString();

    const auto templateIcon = normalize_page_icon(templatePage.value(QStringLiteral("icon")));
    if (templateIcon != kDefaultPageIcon) {
        setPageIcon(pageId, templateIcon);
    }
    setPageFullWidth(pageId, templatePage.value(QStringLiteral("fullWidth")).toBool());
    const auto templateMarkdown = getPageContentMarkdown(templatePageId);
    savePageContentMarkdown(pageId, expandMacros ? expandTemplateMacrosInMarkdown(templateMarkdown, macros)
                                                 : templateMarkdown);

    const auto templateBlocks = getBlocksForPage(templatePageId);
    if (!templateBlocks.isEmpty()) {
        QVariantList clonedBlocks;
        clonedBlocks.reserve(templateBlocks.size());
        for (const auto& entry : templateBlocks) {
            auto block = entry.toMap();
            block.insert(QStringLiteral("blockId"),
                         QUuid::createUuid().toString(QUuid::WithoutBraces));
            if (expandMacros) {
                block.insert(QStringLiteral("content"),
                             expandTemplateMacrosInBlock(block.value(QStringLiteral("blockType")).toString(),
                                                         block.value(QStringLiteral("content")).toString(),
                                                         macros));
            }
            clonedBlocks.append(block);
        }
        saveBlocksForPage(pageId, clonedBlocks);
    }

    return pageId;
}

QString DataStore::transferTreeNode(const QString& sourceKind,
                                     const QString& sourceId,
                                     const QString& targetKind,
                                     const QString& targetId,
                                     bool copy) {
    if (!m_ready || sourceId.isEmpty() || targetId.isEmpty()) return {};
    if (sourceKind != "page" && sourceKind != "notebook") return {};
    if (targetKind != "page" && targetKind != "notebook") return {};
    if (targetKind == "page" && isFilePageId(targetId)) return {};
    // A built-in page can be copied but not moved, and holds no subpages.
    if ((!copy && is_built_in_page(sourceId)) || (targetKind == "page" && is_built_in_page(targetId))) return {};
    if (sourceKind == "page" && isFilePageId(sourceId)) {
        // A copied Markdown file moves (never copies) by changing its synced placement.
        if (copy) return {};
        int nextOrder = 0;
        const auto siblings = getAllPages() + filePages();
        for (const auto& entry : siblings) {
            const auto page = entry.toMap();
            const bool sibling = targetKind == "page" ? page.value("parentId").toString() == targetId
                : page.value("parentId").toString().isEmpty() && page.value("notebookId").toString() == targetId;
            if (sibling) nextOrder = std::max(nextOrder, page.value("sortOrder").toInt() + 1);
        }
        return setFilePagePlacement(sourceId, targetKind == "notebook" ? targetId : QString(),
                                    targetKind == "page" ? targetId : QString(), nextOrder) ? sourceId : QString();
    }

    const auto source = sourceKind == "page" ? getPage(sourceId) : getNotebook(sourceId);
    const auto target = targetKind == "page" ? getPage(targetId) : getNotebook(targetId);
    if (source.isEmpty() || target.isEmpty()) return {};
    // Incoming shares have their own hierarchy and cannot be relocated locally.
    if (source.value("isIncomingSharedPage").toBool()
        || target.value("isIncomingSharedPage").toBool()) return {};
    const QString notebookId = targetKind == "page"
        ? target.value("notebookId").toString() : targetId;
    const QString parentId = targetKind == "page" ? targetId : QString();

    // Capture the complete source before creating anything, including for copies into descendants.
    const auto pages = getAllPages();
    QHash<QString, QVariantMap> byId;
    QHash<QString, QStringList> children;
    QStringList orderedIds;
    int nextOrder = 0;
    for (const auto& entry : pages) {
        const auto page = entry.toMap();
        const auto id = page.value("pageId").toString();
        byId.insert(id, page);
        children[page.value("parentId").toString()].append(id);
        if (page.value("notebookId").toString() == notebookId
            && page.value("parentId").toString() == parentId) {
            nextOrder = std::max(nextOrder, page.value("sortOrder").toInt() + 1);
        }
        if (sourceKind == "notebook" && page.value("notebookId").toString() == sourceId
            && page.value("parentId").toString().isEmpty()) {
            orderedIds.append(id);
        }
    }
    int depth = notebookId.isEmpty() ? 0 : 1;
    QSet<QString> ancestors;
    for (QString ancestor = parentId; !ancestor.isEmpty();
         ancestor = byId.value(ancestor).value("parentId").toString()) {
        if (ancestors.contains(ancestor)) return {};
        ancestors.insert(ancestor);
        ++depth;
    }
    if (sourceKind == "page") orderedIds.append(sourceId);
    QSet<QString> included;
    for (int i = 0; i < orderedIds.size(); ++i) {
        const auto id = orderedIds[i];
        if (included.contains(id)) return {};
        included.insert(id);
        if (byId.value(id).value("isIncomingSharedPage").toBool()) return {};
        orderedIds.append(children.value(id));
    }
    if (!copy && ((targetKind == "page" && included.contains(targetId))
        || (sourceKind == "notebook" && notebookId == sourceId))) return {};

    // Existing helpers persist sync metadata; publish only the finished hierarchy to the UI.
    QSignalBlocker blocker(this);
    QString resultId = sourceId;
    QString destinationParent = parentId;
    int rootDepth = depth;
    if (sourceKind == "notebook") {
        resultId = createPage(source.value("name").toString(), parentId, notebookId, depth, nextOrder);
        if (resultId.isEmpty()) return {};
        destinationParent = resultId;
        rootDepth++;
    }
    QHash<QString, QString> transferredIds;
    QHash<QString, int> transferredDepths;
    QVariantList placements;
    for (const auto& id : orderedIds) {
        const auto page = byId.value(id);
        const auto oldParent = page.value("parentId").toString();
        const bool isRoot = !included.contains(oldParent);
        const QString newParent = isRoot ? destinationParent : transferredIds.value(oldParent);
        const int newDepth = isRoot ? rootDepth : transferredDepths.value(oldParent) + 1;
        const int order = isRoot && sourceKind == "page" ? nextOrder : page.value("sortOrder").toInt();
        const QString newId = copy
            ? createPageFromTemplate(id, page.value("title").toString(), newParent, notebookId, newDepth, order)
            : id;
        if (newId.isEmpty()) return {};
        transferredIds.insert(id, newId);
        transferredDepths.insert(id, newDepth);
        placements.append(QVariantMap{{"pageId", newId}, {"notebookId", notebookId},
                                     {"parentId", newParent}, {"depth", newDepth}, {"sortOrder", order}});
        if (sourceKind == "page" && id == sourceId) resultId = newId;
    }
    updatePageTreePlacements(placements);
    if (sourceKind == "notebook" && !copy) deleteNotebook(sourceId, false);
    blocker.unblock();
    if (sourceKind == "notebook" && !copy) emit notebooksChanged();
    emit pagesChanged();
    return resultId;
}

bool DataStore::renamePage(const QString& pageId, const QString& title) {
    if (!m_ready) return false;
    if (pageId.isEmpty() || isFilePageId(pageId)) return false;
    if (page_is_read_only(m_db, pageId)) return false;

    ensurePageHistoryBaseline(pageId);

    QString oldUpdatedAt;
    QString oldMarkdown;
    {
        QSqlQuery existing(m_db);
        existing.prepare(QStringLiteral("SELECT updated_at, content_markdown FROM pages WHERE id = ?"));
        existing.addBindValue(pageId);
        if (existing.exec() && existing.next()) {
            oldUpdatedAt = existing.value(0).toString();
            oldMarkdown = existing.value(1).toString();
        }
    }

    const auto updatedAt = timestamp_after(oldUpdatedAt);
    const auto authorName = current_user_name();
    QSqlQuery query(m_db);
    query.prepare("UPDATE pages SET title = ?, last_updated_by = ?, updated_at = ? WHERE id = ?");
    query.addBindValue(normalize_title(title));
    query.addBindValue(authorName);
    query.addBindValue(updatedAt);
    query.addBindValue(pageId);
    if (!query.exec()) {
        qWarning() << "DataStore: Failed to rename page:" << query.lastError().text();
        emit error(tr("Failed to rename page: %1").arg(query.lastError().text()));
        return false;
    }
    if (query.numRowsAffected() <= 0) return false;
    mark_page_pending_for_sync(m_db, pageId, oldUpdatedAt, oldMarkdown, updatedAt, std::nullopt);
    emit pagesChanged();
    return true;
}

void DataStore::setPageIcon(const QString& pageId, const QString& icon) {
    if (!m_ready) return;
    if (pageId.isEmpty() || isFilePageId(pageId)) return;
    if (page_is_read_only(m_db, pageId)) return;

    QString oldUpdatedAt;
    QString oldMarkdown;
    {
        QSqlQuery existing(m_db);
        existing.prepare(QStringLiteral("SELECT updated_at, content_markdown FROM pages WHERE id = ?"));
        existing.addBindValue(pageId);
        if (existing.exec() && existing.next()) {
            oldUpdatedAt = existing.value(0).toString();
            oldMarkdown = existing.value(1).toString();
        }
    }

    const auto updatedAt = timestamp_after(oldUpdatedAt);
    const auto authorName = current_user_name();
    QSqlQuery query(m_db);
    query.prepare("UPDATE pages SET icon = ?, last_updated_by = ?, updated_at = ? WHERE id = ?");
    query.addBindValue(normalize_page_icon(icon));
    query.addBindValue(authorName);
    query.addBindValue(updatedAt);
    query.addBindValue(pageId);
    if (!query.exec()) {
        qWarning() << "DataStore: Failed to set page icon:" << query.lastError().text();
        emit error(tr("Failed to set page icon: %1").arg(query.lastError().text()));
        return;
    }
    if (query.numRowsAffected() <= 0) return;
    mark_page_pending_for_sync(m_db, pageId, oldUpdatedAt, oldMarkdown, updatedAt, std::nullopt);
    emit pagesChanged();
}

void DataStore::setPageFullWidth(const QString& pageId, bool fullWidth) {
    if (!m_ready) return;
    if (pageId.isEmpty() || isFilePageId(pageId)) return;
    if (page_is_read_only(m_db, pageId)) return;

    QString oldUpdatedAt;
    QString oldMarkdown;
    {
        QSqlQuery existing(m_db);
        existing.prepare(QStringLiteral("SELECT updated_at, content_markdown, full_width FROM pages WHERE id = ?"));
        existing.addBindValue(pageId);
        if (!existing.exec() || !existing.next()) return;
        if (existing.value(2).toBool() == fullWidth) return;
        oldUpdatedAt = existing.value(0).toString();
        oldMarkdown = existing.value(1).toString();
    }

    const auto updatedAt = timestamp_after(oldUpdatedAt);
    QSqlQuery query(m_db);
    query.prepare("UPDATE pages SET full_width = ?, last_updated_by = ?, updated_at = ? WHERE id = ?");
    query.addBindValue(fullWidth ? 1 : 0);
    query.addBindValue(current_user_name());
    query.addBindValue(updatedAt);
    query.addBindValue(pageId);
    if (!query.exec()) {
        qWarning() << "DataStore: Failed to set page full width:" << query.lastError().text();
        emit error(tr("Failed to set page full width: %1").arg(query.lastError().text()));
        return;
    }
    if (query.numRowsAffected() <= 0) return;
    mark_page_pending_for_sync(m_db, pageId, oldUpdatedAt, oldMarkdown, updatedAt, std::nullopt);
    emit pagesChanged();
}

QStringList DataStore::fullWidthPageIds() const {
    QStringList ids;
    if (!m_ready) return ids;
    QSqlQuery query(m_db);
    if (!query.exec(QStringLiteral("SELECT id FROM pages WHERE full_width != 0 ORDER BY id"))) return ids;
    while (query.next()) ids.append(query.value(0).toString());
    return ids;
}

void DataStore::savePage(const QVariantMap& page) {
    if (!m_ready) return;
    
    const QString pageId = page.value(QStringLiteral("pageId")).toString();
    if (pageId.isEmpty() || isFilePageId(pageId)) return;
    if (page_is_read_only(m_db, pageId)) return;
    if (trashedPageIds().contains(pageId)) return; // a stale editor must not re-create a trashed page

    ensurePageHistoryBaseline(pageId);

    QString oldUpdatedAt;
    QString oldMarkdown;
    bool oldFullWidth = false;
    {
        QSqlQuery existing(m_db);
        existing.prepare(QStringLiteral("SELECT updated_at, content_markdown, full_width FROM pages WHERE id = ?"));
        existing.addBindValue(pageId);
        if (existing.exec() && existing.next()) {
            oldUpdatedAt = existing.value(0).toString();
            oldMarkdown = existing.value(1).toString();
            oldFullWidth = existing.value(2).toBool();
        }
    }

    const bool hasNotebookId = page.contains(QStringLiteral("notebookId"));
    const QString notebookId = hasNotebookId
        ? page.value(QStringLiteral("notebookId")).toString()
        : ensureDefaultNotebook();

    QSqlQuery query(m_db);
    query.prepare(R"SQL(
        INSERT INTO pages (
            id, notebook_id, title, icon, parent_id, content_markdown, depth, sort_order,
            created_by, last_updated_by, updated_at, full_width
        )
        VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
        ON CONFLICT(id) DO UPDATE SET
            notebook_id = excluded.notebook_id,
            title = excluded.title,
            icon = excluded.icon,
            parent_id = excluded.parent_id,
            content_markdown = excluded.content_markdown,
            full_width = excluded.full_width,
            depth = excluded.depth,
            sort_order = excluded.sort_order,
            created_by = COALESCE(NULLIF(excluded.created_by, ''), pages.created_by),
            last_updated_by = COALESCE(NULLIF(excluded.last_updated_by, ''), pages.last_updated_by),
            updated_at = excluded.updated_at;
    )SQL");
    
    const QString updatedAt = timestamp_after(oldUpdatedAt);
    const QString authorName = current_user_name();
    query.addBindValue(pageId);
    query.addBindValue(notebookId);
    query.addBindValue(normalize_title(page.value("title")));
    query.addBindValue(normalize_page_icon(page.value(QStringLiteral("icon"))));
    query.addBindValue(normalize_parent_id(page.value("parentId")));
    query.addBindValue(page.value("contentMarkdown").toString());
    query.addBindValue(page["depth"].toInt());
    query.addBindValue(page["sortOrder"].toInt());
    query.addBindValue(page.value(QStringLiteral("createdBy")).toString().trimmed().isEmpty()
                           ? authorName
                           : page.value(QStringLiteral("createdBy")).toString().trimmed());
    query.addBindValue(page.value(QStringLiteral("lastUpdatedBy")).toString().trimmed().isEmpty()
                           ? authorName
                           : page.value(QStringLiteral("lastUpdatedBy")).toString().trimmed());
    query.addBindValue(updatedAt);
    query.addBindValue(page.contains(QStringLiteral("fullWidth"))
                           ? page.value(QStringLiteral("fullWidth")).toBool()
                           : oldFullWidth);
    
    if (!query.exec()) {
        qWarning() << "DataStore: Failed to save page:" << query.lastError().text();
        emit error(tr("Failed to save page: %1").arg(query.lastError().text()));
        return;
    }

    const QString latestMarkdown = page.value("contentMarkdown").toString();
    if (latestMarkdown != oldMarkdown) {
        mark_page_pending_for_sync(m_db, pageId, oldUpdatedAt, oldMarkdown, updatedAt, latestMarkdown);
    } else {
        mark_page_pending_for_sync(m_db, pageId, oldUpdatedAt, oldMarkdown, updatedAt, std::nullopt);
    }
    emit pagesChanged();
}

void DataStore::deletePage(const QString& pageId) {
    if (!m_ready || isFilePageId(pageId) || is_built_in_page(pageId)) return;
    
    const QString deletedAt = now_timestamp_utc();
    // The page and its child pages move to Trash as one item; each gets a deletion record.
    auto ids = pageSubtreeIds(pageId);
    if (ids.isEmpty()) ids.append(pageId);

    m_db.transaction();
    for (const auto& id : ids) deleteBlocksForPage(id);
    movePagesToTrash(ids, deletedAt);
    for (const auto& id : ids) {
        delete_pending_page_sync(m_db, id);
        upsert_deleted_page(m_db, id, deletedAt);
    }
    if (!m_db.commit()) {
        m_db.rollback();
        emit error(tr("Failed to delete page: %1").arg(m_db.lastError().text()));
        return;
    }
    emit pagesChanged();
}

// Pages removed from a saved tree list go to Trash, grouped by subtree, with deletion records.
void DataStore::trashRemovedPages(const QStringList& pageIds, const QString& deletedAt) {
    for (const auto& id : pageIds) deleteBlocksForPage(id);
    movePagesToTrash(pageIds, deletedAt);
    for (const auto& id : pageIds) upsert_deleted_page(m_db, id, deletedAt);
}

void DataStore::untrashListedPages(const QVariantList& pages) {
    const auto trashed = trashedPageIds();
    if (trashed.isEmpty()) return;
    for (const auto& entry : pages) {
        const auto id = entry.toMap().value(QStringLiteral("pageId")).toString();
        if (trashed.contains(id)) detachFromTrash(id);
    }
}

void DataStore::saveAllPages(const QVariantList& treePages) {
    if (!m_ready) return;
    const auto pages = placeFilePages(without_built_in_pages(treePages));
    
    m_db.transaction();
    const QString updatedAt = now_timestamp_utc();
    const QString deletedAt = updatedAt;
    
    // Delete pages not present anymore (if any)
    QStringList ids{QString::fromLatin1(kTemplateVariablesPageId)};
    ids.reserve(pages.size() + 1);
    for (int i = 0; i < pages.size(); ++i) {
        const auto page = pages[i].toMap();
        const auto id = page.value("pageId").toString();
        if (!id.isEmpty()) {
            ids.push_back(id);
        }
    }
    QString placeholders;
    if (!ids.isEmpty()) {
        // Track which pages are being deleted so peers can remove them on sync/reconnect.
        placeholders.clear();
        placeholders.reserve(ids.size() * 2);
        for (int i = 0; i < ids.size(); ++i) {
            placeholders += (i == 0) ? "?" : ",?";
        }
        QSqlQuery removedQuery(m_db);
        removedQuery.prepare("SELECT id FROM pages WHERE id NOT IN (" + placeholders + ")");
        for (int i = 0; i < ids.size(); ++i) {
            removedQuery.addBindValue(ids[i]);
        }
        QStringList removedIds;
        if (removedQuery.exec()) {
            while (removedQuery.next()) removedIds.append(removedQuery.value(0).toString());
        }
        removedQuery.finish();
        trashRemovedPages(removedIds, deletedAt);
    } else {
        // Incoming page list is empty: treat as delete-all.
        QSqlQuery allIds(m_db);
        allIds.exec("SELECT id FROM pages");
        QStringList removedIds;
        while (allIds.next()) removedIds.append(allIds.value(0).toString());
        allIds.finish();
        trashRemovedPages(removedIds, deletedAt);
    }
    // A page listed again (an undo, or a list read before a page was trashed) leaves Trash.
    untrashListedPages(pages);

    QSqlQuery selectQuery(m_db);
    selectQuery.prepare("SELECT notebook_id, title, icon, parent_id, depth, sort_order, updated_at, content_markdown FROM pages WHERE id = ?");

    QSqlQuery insertQuery(m_db);
    insertQuery.prepare(R"SQL(
        INSERT INTO pages (id, notebook_id, title, icon, parent_id, content_markdown, depth, sort_order, updated_at)
        VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)
    )SQL");

    QSqlQuery updateContentQuery(m_db);
    updateContentQuery.prepare(R"SQL(
        UPDATE pages
        SET notebook_id = ?, title = ?, icon = ?, parent_id = ?, depth = ?, sort_order = ?, updated_at = ?
        WHERE id = ?
    )SQL");

    QSqlQuery updateOrderQuery(m_db);
    updateOrderQuery.prepare(R"SQL(
        UPDATE pages
        SET notebook_id = ?, parent_id = ?, depth = ?, sort_order = ?, updated_at = ?
        WHERE id = ?
    )SQL");

    for (int i = 0; i < pages.size(); ++i) {
        const auto page = pages[i].toMap();
        const QString pageId = page.value("pageId").toString();
        if (pageId.isEmpty()) continue;

        const bool hasNotebookId = page.contains(QStringLiteral("notebookId"));
        const QString notebookId = hasNotebookId
            ? page.value(QStringLiteral("notebookId")).toString()
            : ensureDefaultNotebook();
        const QString title = normalize_title(page.value("title"));
        const QString icon = normalize_page_icon(page.value(QStringLiteral("icon")));
        const QString parentId = normalize_parent_id(page.value("parentId"));
        const int depth = page.value("depth").toInt();
        const int sortOrder = page.contains("sortOrder") ? page.value("sortOrder").toInt() : i;

        selectQuery.bindValue(0, pageId);
        bool exists = false;
        QString existingNotebook;
        QString existingTitle;
        QString existingIcon;
        QString existingParent;
        int existingDepth = 0;
        int existingOrder = 0;
        QString existingUpdatedAt;
        QString existingMarkdown;
        if (selectQuery.exec() && selectQuery.next()) {
            exists = true;
            existingNotebook = selectQuery.value(0).toString();
            existingTitle = selectQuery.value(1).toString();
            existingIcon = normalize_page_icon(selectQuery.value(2));
            existingParent = selectQuery.value(3).toString();
            existingDepth = selectQuery.value(4).toInt();
            existingOrder = selectQuery.value(5).toInt();
            existingUpdatedAt = selectQuery.value(6).toString();
            existingMarkdown = selectQuery.value(7).toString();
        }
        selectQuery.finish();

        if (!exists) {
            insertQuery.bindValue(0, pageId);
            insertQuery.bindValue(1, notebookId);
            insertQuery.bindValue(2, title);
            insertQuery.bindValue(3, icon);
            insertQuery.bindValue(4, parentId);
            insertQuery.bindValue(5, QStringLiteral(""));
            insertQuery.bindValue(6, depth);
            insertQuery.bindValue(7, sortOrder);
            insertQuery.bindValue(8, updatedAt);
            if (!insertQuery.exec()) {
                qWarning() << "DataStore: Failed to insert page:" << insertQuery.lastError().text();
            }
            insertQuery.finish();
            mark_page_pending_for_sync(m_db, pageId, QString(), QString(), updatedAt, std::nullopt);
            continue;
        }

        const bool notebookChanged = (existingNotebook != notebookId);
        const bool contentChanged = notebookChanged ||
                                    (existingTitle != title) ||
                                    (existingIcon != icon) ||
                                    (existingParent != parentId) ||
                                    (existingDepth != depth);
        const bool orderChanged = (existingOrder != sortOrder);

        if (contentChanged) {
            updateContentQuery.bindValue(0, notebookId);
            updateContentQuery.bindValue(1, title);
            updateContentQuery.bindValue(2, icon);
            updateContentQuery.bindValue(3, parentId);
            updateContentQuery.bindValue(4, depth);
            updateContentQuery.bindValue(5, sortOrder);
            updateContentQuery.bindValue(6, updatedAt);
            updateContentQuery.bindValue(7, pageId);
            if (!updateContentQuery.exec()) {
                qWarning() << "DataStore: Failed to update page:" << updateContentQuery.lastError().text();
            }
            updateContentQuery.finish();
            mark_page_pending_for_sync(m_db, pageId, existingUpdatedAt, existingMarkdown, updatedAt, std::nullopt);
        } else if (orderChanged) {
            updateOrderQuery.bindValue(0, notebookId);
            updateOrderQuery.bindValue(1, parentId);
            updateOrderQuery.bindValue(2, depth);
            updateOrderQuery.bindValue(3, sortOrder);
            updateOrderQuery.bindValue(4, updatedAt);
            updateOrderQuery.bindValue(5, pageId);
            if (!updateOrderQuery.exec()) {
                qWarning() << "DataStore: Failed to update page order:" << updateOrderQuery.lastError().text();
            }
            updateOrderQuery.finish();
            mark_page_pending_for_sync(m_db, pageId, existingUpdatedAt, existingMarkdown, updatedAt, std::nullopt);
        }
    }
    
    m_db.commit();
    emit pagesChanged();
}

void DataStore::savePagesForNotebook(const QString& notebookId, const QVariantList& treePages) {
    if (!m_ready) return;
    const auto pages = placeFilePages(without_built_in_pages(treePages));

    // Empty notebookId means "loose notes" (no notebook).
    const auto resolvedNotebookId = notebookId;

    m_db.transaction();
    const QString updatedAt = now_timestamp_utc();
    const QString deletedAt = updatedAt;

    QStringList ids{QString::fromLatin1(kTemplateVariablesPageId)};
    ids.reserve(pages.size() + 1);
    for (int i = 0; i < pages.size(); ++i) {
        const auto page = pages[i].toMap();
        const auto id = page.value("pageId").toString();
        if (!id.isEmpty()) {
            ids.push_back(id);
        }
    }

    QString placeholders;
    if (!ids.isEmpty()) {
        placeholders.reserve(ids.size() * 2);
        for (int i = 0; i < ids.size(); ++i) {
            placeholders += (i == 0) ? "?" : ",?";
        }

        QSqlQuery removedQuery(m_db);
        removedQuery.prepare("SELECT id FROM pages WHERE notebook_id = ? AND id NOT IN (" + placeholders + ")");
        removedQuery.addBindValue(resolvedNotebookId);
        for (int i = 0; i < ids.size(); ++i) {
            removedQuery.addBindValue(ids[i]);
        }
        QStringList removedIds;
        if (removedQuery.exec()) {
            while (removedQuery.next()) removedIds.append(removedQuery.value(0).toString());
        }
        removedQuery.finish();
        trashRemovedPages(removedIds, deletedAt);
    } else {
        QSqlQuery allIds(m_db);
        allIds.prepare("SELECT id FROM pages WHERE notebook_id = ?");
        allIds.addBindValue(resolvedNotebookId);
        allIds.exec();
        QStringList removedIds;
        while (allIds.next()) removedIds.append(allIds.value(0).toString());
        allIds.finish();
        trashRemovedPages(removedIds, deletedAt);
    }
    untrashListedPages(pages);

    QSqlQuery selectQuery(m_db);
    selectQuery.prepare("SELECT title, icon, parent_id, depth, sort_order, updated_at, content_markdown FROM pages WHERE id = ?");

    QSqlQuery insertQuery(m_db);
    insertQuery.prepare(R"SQL(
        INSERT INTO pages (id, notebook_id, title, icon, parent_id, content_markdown, depth, sort_order, updated_at)
        VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)
    )SQL");

    QSqlQuery updateContentQuery(m_db);
    updateContentQuery.prepare(R"SQL(
        UPDATE pages
        SET notebook_id = ?, title = ?, icon = ?, parent_id = ?, depth = ?, sort_order = ?, updated_at = ?
        WHERE id = ?
    )SQL");

    QSqlQuery updateOrderQuery(m_db);
    updateOrderQuery.prepare(R"SQL(
        UPDATE pages
        SET notebook_id = ?, parent_id = ?, depth = ?, sort_order = ?, updated_at = ?
        WHERE id = ?
    )SQL");

    for (int i = 0; i < pages.size(); ++i) {
        const auto page = pages[i].toMap();
        const QString pageId = page.value("pageId").toString();
        if (pageId.isEmpty()) continue;

        const QString title = normalize_title(page.value("title"));
        const QString icon = normalize_page_icon(page.value(QStringLiteral("icon")));
        const QString parentId = normalize_parent_id(page.value("parentId"));
        const int depth = page.value("depth").toInt();
        const int sortOrder = page.contains("sortOrder") ? page.value("sortOrder").toInt() : i;

        selectQuery.bindValue(0, pageId);
        bool exists = false;
        QString existingTitle;
        QString existingIcon;
        QString existingParent;
        int existingDepth = 0;
        int existingOrder = 0;
        QString existingUpdatedAt;
        QString existingMarkdown;
        if (selectQuery.exec() && selectQuery.next()) {
            exists = true;
            existingTitle = selectQuery.value(0).toString();
            existingIcon = normalize_page_icon(selectQuery.value(1));
            existingParent = selectQuery.value(2).toString();
            existingDepth = selectQuery.value(3).toInt();
            existingOrder = selectQuery.value(4).toInt();
            existingUpdatedAt = selectQuery.value(5).toString();
            existingMarkdown = selectQuery.value(6).toString();
        }
        selectQuery.finish();

        if (!exists) {
            insertQuery.bindValue(0, pageId);
            insertQuery.bindValue(1, resolvedNotebookId);
            insertQuery.bindValue(2, title);
            insertQuery.bindValue(3, icon);
            insertQuery.bindValue(4, parentId);
            insertQuery.bindValue(5, QStringLiteral(""));
            insertQuery.bindValue(6, depth);
            insertQuery.bindValue(7, sortOrder);
            insertQuery.bindValue(8, updatedAt);
            if (!insertQuery.exec()) {
                qWarning() << "DataStore: Failed to insert page:" << insertQuery.lastError().text();
            }
            insertQuery.finish();
            mark_page_pending_for_sync(m_db, pageId, QString(), QString(), updatedAt, std::nullopt);
            continue;
        }

        const bool contentChanged = (existingTitle != title) ||
                                    (existingIcon != icon) ||
                                    (existingParent != parentId) ||
                                    (existingDepth != depth);
        const bool orderChanged = (existingOrder != sortOrder);

        if (contentChanged) {
            updateContentQuery.bindValue(0, resolvedNotebookId);
            updateContentQuery.bindValue(1, title);
            updateContentQuery.bindValue(2, icon);
            updateContentQuery.bindValue(3, parentId);
            updateContentQuery.bindValue(4, depth);
            updateContentQuery.bindValue(5, sortOrder);
            updateContentQuery.bindValue(6, updatedAt);
            updateContentQuery.bindValue(7, pageId);
            if (!updateContentQuery.exec()) {
                qWarning() << "DataStore: Failed to update page:" << updateContentQuery.lastError().text();
            }
            updateContentQuery.finish();
            mark_page_pending_for_sync(m_db, pageId, existingUpdatedAt, existingMarkdown, updatedAt, std::nullopt);
        } else if (orderChanged) {
            updateOrderQuery.bindValue(0, resolvedNotebookId);
            updateOrderQuery.bindValue(1, parentId);
            updateOrderQuery.bindValue(2, depth);
            updateOrderQuery.bindValue(3, sortOrder);
            updateOrderQuery.bindValue(4, updatedAt);
            updateOrderQuery.bindValue(5, pageId);
            if (!updateOrderQuery.exec()) {
                qWarning() << "DataStore: Failed to update page order:" << updateOrderQuery.lastError().text();
            }
            updateOrderQuery.finish();
            mark_page_pending_for_sync(m_db, pageId, existingUpdatedAt, existingMarkdown, updatedAt, std::nullopt);
        }
    }

    m_db.commit();
    emit pagesChanged();
}

void DataStore::updatePageTreePlacements(const QVariantList& treePages) {
    if (!m_ready || treePages.isEmpty()) return;
    const auto pages = placeFilePages(treePages);
    if (pages.isEmpty()) return;

    m_db.transaction();
    const QString updatedAt = now_timestamp_utc();

    QSqlQuery selectQuery(m_db);
    selectQuery.prepare(R"SQL(
        SELECT notebook_id, parent_id, depth, sort_order, updated_at, content_markdown
        FROM pages
        WHERE id = ?
    )SQL");

    QSqlQuery updateQuery(m_db);
    updateQuery.prepare(R"SQL(
        UPDATE pages
        SET notebook_id = ?, parent_id = ?, depth = ?, sort_order = ?, updated_at = ?
        WHERE id = ?
    )SQL");

    bool changed = false;
    for (const auto& entry : pages) {
        const auto page = entry.toMap();
        const QString pageId = page.value(QStringLiteral("pageId")).toString();
        if (pageId.isEmpty()) continue;

        const QString notebookId = page.value(QStringLiteral("notebookId")).toString();
        const QString parentId = normalize_parent_id(page.value(QStringLiteral("parentId")));
        const int depth = std::max(0, page.value(QStringLiteral("depth")).toInt());
        const int sortOrder = page.value(QStringLiteral("sortOrder")).toInt();

        selectQuery.bindValue(0, pageId);
        if (!selectQuery.exec() || !selectQuery.next()) {
            selectQuery.finish();
            continue;
        }

        const QString existingNotebook = selectQuery.value(0).toString();
        const QString existingParent = selectQuery.value(1).toString();
        const int existingDepth = selectQuery.value(2).toInt();
        const int existingOrder = selectQuery.value(3).toInt();
        const QString existingUpdatedAt = selectQuery.value(4).toString();
        const QString existingMarkdown = selectQuery.value(5).toString();
        selectQuery.finish();

        if (existingNotebook == notebookId &&
            existingParent == parentId &&
            existingDepth == depth &&
            existingOrder == sortOrder) {
            continue;
        }

        updateQuery.bindValue(0, notebookId);
        updateQuery.bindValue(1, parentId);
        updateQuery.bindValue(2, depth);
        updateQuery.bindValue(3, sortOrder);
        updateQuery.bindValue(4, updatedAt);
        updateQuery.bindValue(5, pageId);
        if (!updateQuery.exec()) {
            qWarning() << "DataStore: Failed to update page tree placement:" << updateQuery.lastError().text();
            updateQuery.finish();
            continue;
        }
        updateQuery.finish();
        mark_page_pending_for_sync(m_db, pageId, existingUpdatedAt, existingMarkdown, updatedAt, std::nullopt);
        changed = true;
    }

    m_db.commit();
    if (changed) {
        emit pagesChanged();
    }
}

void DataStore::applyPageUpdates(const QVariantList& incomingPages) {
    if (!m_ready) return;
    // Every device ships its own copy of the built-in pages.
    const auto pages = without_built_in_pages(incomingPages);
    if (sync_profile_enabled()) {
        qDebug() << "DataStore: applyPageUpdates incoming count=" << pages.size();
    }
    network::write_sync_trace(QStringLiteral("apply_page_updates_start"), {
        {QStringLiteral("count"), pages.size()},
    });

    QElapsedTimer totalTimer;
    if (sync_profile_enabled()) {
        totalTimer.start();
    }

    bool changed = false;
    QSet<QString> conflictPageIds;
    m_db.transaction();

    const auto defaultNotebookFallback = default_notebook_id_if_exists(m_db);

    QSqlQuery tombstoneDelete(m_db);
    tombstoneDelete.prepare("DELETE FROM deleted_pages WHERE page_id = ?");

    QSqlQuery conflictUpsert(m_db);
    conflictUpsert.prepare(R"SQL(
        INSERT INTO page_conflicts (
            page_id,
            base_updated_at, local_updated_at, remote_updated_at,
            base_title, local_title, remote_title,
            local_device_name, remote_device_name,
            base_content_markdown, local_content_markdown, remote_content_markdown
        )
        VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
        ON CONFLICT(page_id) DO UPDATE SET
            base_updated_at = excluded.base_updated_at,
            local_updated_at = excluded.local_updated_at,
            remote_updated_at = excluded.remote_updated_at,
            base_title = excluded.base_title,
            local_title = excluded.local_title,
            remote_title = excluded.remote_title,
            local_device_name = excluded.local_device_name,
            remote_device_name = excluded.remote_device_name,
            base_content_markdown = excluded.base_content_markdown,
            local_content_markdown = excluded.local_content_markdown,
            remote_content_markdown = excluded.remote_content_markdown,
            created_at = CURRENT_TIMESTAMP;
    )SQL");

    QSqlQuery conflictDelete(m_db);
    conflictDelete.prepare("DELETE FROM page_conflicts WHERE page_id = ?");

    QSqlQuery pendingDelete(m_db);
    pendingDelete.prepare("DELETE FROM pending_page_sync WHERE page_id = ?");

    QSqlQuery upsertQuery(m_db);
    upsertQuery.prepare(R"SQL(
        INSERT INTO pages (
            id, notebook_id, title, icon, parent_id, content_markdown, depth, sort_order,
            created_by, last_updated_by,
            last_synced_at, last_synced_title, last_synced_content_markdown,
            updated_at, full_width
        )
        VALUES (?, ?, ?, ?, ?, COALESCE(?, ''), ?, ?, ?, ?, ?, ?, COALESCE(?, ''), ?, ?)
        ON CONFLICT(id) DO UPDATE SET
            notebook_id = excluded.notebook_id,
            title = excluded.title,
            icon = excluded.icon,
            full_width = excluded.full_width,
            parent_id = excluded.parent_id,
            content_markdown = COALESCE(excluded.content_markdown, pages.content_markdown),
            depth = excluded.depth,
            sort_order = excluded.sort_order,
            created_by = COALESCE(NULLIF(excluded.created_by, ''), pages.created_by),
            last_updated_by = COALESCE(NULLIF(excluded.last_updated_by, ''), pages.last_updated_by),
            last_synced_at = excluded.last_synced_at,
            last_synced_title = excluded.last_synced_title,
            last_synced_content_markdown = COALESCE(excluded.last_synced_content_markdown, pages.last_synced_content_markdown),
            updated_at = excluded.updated_at;
    )SQL");

    QSet<QString> contentChangedPages;
    // Content-only edits (the per-keystroke case) skip pagesChanged, which reloads the page
    // tree, tabs and title bindings; local saves already signal only pageContentChanged.
    bool treeChanged = false;
    QSet<QString> resolvedConflictPageIds;
    QStringList rejectedPatchPageIds;
    QStringList autoMergedPageIds;

    // A page in this device's trash comes back when a version newer than its deletion arrives
    // (a restore on another device, or an edit the deletion did not see). It returns as it was
    // trashed, so the update below applies to it like any other local page.
    QHash<QString, QString> untrashedRemoteUpdated;
    if (const auto trashed = trashedPageIds(); !trashed.isEmpty()) {
        QSqlQuery tombstone(m_db);
        tombstone.prepare(QStringLiteral("SELECT deleted_at FROM deleted_pages WHERE page_id = ?"));
        for (const auto& entry : pages) {
            const auto page = entry.toMap();
            const auto id = page.value(QStringLiteral("pageId")).toString();
            if (!trashed.contains(id)) continue;
            tombstone.bindValue(0, id);
            const auto deletedTime = tombstone.exec() && tombstone.next()
                ? parse_timestamp(tombstone.value(0).toString()) : QDateTime();
            tombstone.finish();
            const auto remoteTime = parse_timestamp(normalize_timestamp(page.value(QStringLiteral("updatedAt"))));
            if (deletedTime.isValid() && (!remoteTime.isValid() || deletedTime > remoteTime)) continue;
            if (detachFromTrash(id)) {
                untrashedRemoteUpdated.insert(id, normalize_timestamp(page.value(QStringLiteral("updatedAt"))));
            }
        }
    }

    // Batch pre-fetch: collect page IDs and load pages, tombstones, conflicts in bulk.
    QStringList pageIds;
    for (const auto& entry : pages) {
        const auto page = entry.toMap();
        const QString id = page.value("pageId").toString();
        if (!id.isEmpty()) {
            pageIds.append(id);
        }
    }

    struct PageRow {
        QString localUpdated;
        QString localTitle;
        QString localIcon;
        bool localFullWidth = false;
        QString localMd;
        QString localCreatedBy;
        QString localLastUpdatedBy;
        QString baseUpdated;
        QString baseTitle;
        QString baseMd;
        QString localNotebook;
        QString localParent;
        int localDepth = 0;
        int localSortOrder = 0;
        bool exists = false;
    };
    QHash<QString, PageRow> localPageMap;
    QHash<QString, QString> tombstoneMap;
    struct ConflictRow {
        QString conflictLocalUpdated;
        QString conflictRemoteUpdated;
        QString conflictLocalTitle;
        QString conflictLocalMd;
        QString conflictLocalDeviceName;
        QString conflictRemoteDeviceName;
    };
    QHash<QString, ConflictRow> conflictMap;

    constexpr int kBatchLimit = 500;
    for (int offset = 0; offset < pageIds.size(); offset += kBatchLimit) {
        const int end = std::min(offset + kBatchLimit, static_cast<int>(pageIds.size()));
        QStringList batch;
        for (int i = offset; i < end; ++i) {
            batch.append(pageIds[i]);
        }
        if (batch.isEmpty()) continue;

        QString placeholders;
        for (int i = 0; i < batch.size(); ++i) {
            if (i > 0) placeholders += QLatin1String(",");
            placeholders += QLatin1String("?");
        }

        QSqlQuery batchPages(m_db);
        batchPages.prepare(QStringLiteral(
            "SELECT id, updated_at, title, icon, content_markdown, "
            "COALESCE(created_by, ''), COALESCE(last_updated_by, ''), "
            "COALESCE(last_synced_at, ''), COALESCE(last_synced_title, ''), "
            "COALESCE(last_synced_content_markdown, ''), full_width, "
            "COALESCE(notebook_id, ''), parent_id, depth, sort_order "
            "FROM pages WHERE id IN (%1)").arg(placeholders));
        for (int i = 0; i < batch.size(); ++i) {
            batchPages.addBindValue(batch[i]);
        }
        if (batchPages.exec()) {
            while (batchPages.next()) {
                const QString id = batchPages.value(0).toString();
                PageRow row;
                row.localUpdated = batchPages.value(1).toString();
                row.localTitle = batchPages.value(2).toString();
                row.localIcon = normalize_page_icon(batchPages.value(3));
                row.localMd = batchPages.value(4).toString();
                row.localCreatedBy = batchPages.value(5).toString();
                row.localLastUpdatedBy = batchPages.value(6).toString();
                row.baseUpdated = batchPages.value(7).toString();
                row.baseTitle = batchPages.value(8).toString();
                row.baseMd = batchPages.value(9).toString();
                row.localFullWidth = batchPages.value(10).toBool();
                row.localNotebook = batchPages.value(11).toString();
                row.localParent = normalize_parent_id(batchPages.value(12));
                row.localDepth = batchPages.value(13).toInt();
                row.localSortOrder = batchPages.value(14).toInt();
                row.exists = true;
                localPageMap.insert(id, row);
            }
        }

        QSqlQuery batchTombstones(m_db);
        batchTombstones.prepare(QStringLiteral(
            "SELECT page_id, deleted_at FROM deleted_pages WHERE page_id IN (%1)").arg(placeholders));
        for (int i = 0; i < batch.size(); ++i) {
            batchTombstones.addBindValue(batch[i]);
        }
        if (batchTombstones.exec()) {
            while (batchTombstones.next()) {
                tombstoneMap.insert(batchTombstones.value(0).toString(),
                                   batchTombstones.value(1).toString());
            }
        }

        QSqlQuery batchConflicts(m_db);
        batchConflicts.prepare(QStringLiteral(
            "SELECT page_id, local_updated_at, remote_updated_at, local_title, local_content_markdown, "
            "COALESCE(local_device_name, ''), COALESCE(remote_device_name, '') "
            "FROM page_conflicts WHERE page_id IN (%1)").arg(placeholders));
        for (int i = 0; i < batch.size(); ++i) {
            batchConflicts.addBindValue(batch[i]);
        }
        if (batchConflicts.exec()) {
            while (batchConflicts.next()) {
                ConflictRow row;
                row.conflictLocalUpdated = batchConflicts.value(1).toString();
                row.conflictRemoteUpdated = batchConflicts.value(2).toString();
                row.conflictLocalTitle = batchConflicts.value(3).toString();
                row.conflictLocalMd = batchConflicts.value(4).toString();
                row.conflictLocalDeviceName = batchConflicts.value(5).toString();
                row.conflictRemoteDeviceName = batchConflicts.value(6).toString();
                conflictMap.insert(batchConflicts.value(0).toString(), row);
            }
        }
    }

    // If a remote update matches our current local title+content but timestamps drifted (e.g. due to
    // autosave or platform clock granularity), advance the sync-base without overwriting local state.
    QSqlQuery markSynced(m_db);
    markSynced.prepare(R"SQL(
        UPDATE pages
        SET last_synced_at = updated_at,
            last_synced_title = title,
            last_synced_content_markdown = content_markdown
        WHERE id = ?
          AND NOT EXISTS (SELECT 1 FROM page_conflicts WHERE page_id = ?)
    )SQL");

    const QString fallbackAuthorName = current_user_name();
    const QString fallbackDeviceName = current_device_name();

    for (const auto& entry : pages) {
        auto page = entry.toMap();
        const QString pageId = page.value("pageId").toString();
        if (pageId.isEmpty()) {
            continue;
        }

        const bool hasNotebookId = page.contains(QStringLiteral("notebookId"));
        const QString remoteNotebook = hasNotebookId
            ? page.value(QStringLiteral("notebookId")).toString()
            : defaultNotebookFallback;
        const QString remoteUpdated = normalize_timestamp(page.value("updatedAt"));
        QDateTime remoteTime = parse_timestamp(remoteUpdated);
        const QString remoteTitle = normalize_title(page.value("title"));
        const QString remoteIcon = normalize_page_icon(page.value(QStringLiteral("icon")));
        bool hasRemoteContent = page.contains(QStringLiteral("contentMarkdown"));
        QString remoteMd = hasRemoteContent ? page.value("contentMarkdown").toString() : QString();
        // A patch verified against our current content was made with all our edits in view.
        bool patchBuiltOnLocal = false;

        if (!hasRemoteContent && page.contains(QStringLiteral("contentPatch"))) {
            const QString patchJson = page.value(QStringLiteral("contentPatch")).toString();
            const PageRow& localRowForPatch = localPageMap.value(pageId);
            const QString baseMd = localRowForPatch.localMd;
            // Patches are applied to the current local content, so validate that it
            // actually matches the base the sender diffed against. Without this check
            // a re-delivered patch duplicates its inserted lines.
            const QString expectedBaseHash = page.value(QStringLiteral("baseHash")).toString();
            const QString expectedResultHash = page.value(QStringLiteral("resultHash")).toString();
            const QString expectedBaseUpdatedRaw = page.value(QStringLiteral("baseUpdatedAt")).toString();
            const QString expectedBaseUpdated = expectedBaseUpdatedRaw.isEmpty()
                ? QString()
                : normalize_timestamp(expectedBaseUpdatedRaw);
            const QString localHash = (expectedBaseHash.isEmpty() && expectedResultHash.isEmpty())
                ? QString()
                : content_markdown_hash(baseMd);
            if (!expectedResultHash.isEmpty() && localHash == expectedResultHash) {
                // Patch already applied locally; converge without re-applying.
                remoteMd = baseMd;
                hasRemoteContent = true;
            } else if (!expectedBaseHash.isEmpty() && localHash != expectedBaseHash) {
                if (sync_conflict_debug_enabled()) {
                    qInfo() << "DataStore: rejected content patch (base diverged)"
                            << "pageId=" << pageId
                            << "remoteUpdatedAt=" << remoteUpdated;
                }
                rejectedPatchPageIds.append(pageId);
                continue;
            } else if (expectedBaseHash.isEmpty() && expectedResultHash.isEmpty()
                       && !expectedBaseUpdated.isEmpty()
                       && localRowForPatch.localUpdated != expectedBaseUpdated) {
                if (localRowForPatch.localUpdated == remoteUpdated) {
                    // A legacy peer without content hashes re-delivered the same update.
                    // Its base timestamp proves the current content is already beyond
                    // the patch base, so applying it again would duplicate insertions.
                    continue;
                }
                rejectedPatchPageIds.append(pageId);
                continue;
            } else if (!patchJson.isEmpty() && !baseMd.isEmpty()) {
                const QString applied = TextDiff::applyContentPatchStatic(baseMd, patchJson);
                if (!applied.isEmpty()) {
                    remoteMd = applied;
                    hasRemoteContent = true;
                    patchBuiltOnLocal = !expectedBaseHash.isEmpty()
                        || (!expectedBaseUpdated.isEmpty() && localRowForPatch.localUpdated == expectedBaseUpdated);
                }
            }
        }
        const QString remoteCreatedBy = page.value(QStringLiteral("createdBy")).toString().trimmed();
        const QString remoteLastUpdatedBy = page.value(QStringLiteral("lastUpdatedBy")).toString().trimmed();
        const QString remoteDeviceNameFromSync = page.value(QStringLiteral("remoteDeviceName")).toString().trimmed();
        if (sync_conflict_debug_enabled() && hasRemoteContent) {
            qInfo() << "DataStore: applyPageUpdates incoming page"
                    << "pageId=" << pageId
                    << "remoteUpdatedAt=" << remoteUpdated
                    << "remoteBytes=" << remoteMd.toUtf8().size();
        }

        QString deletedAt = tombstoneMap.value(pageId);
        if (!deletedAt.isEmpty()) {
            QDateTime deletedTime = parse_timestamp(deletedAt);
            if (deletedTime.isValid() && remoteTime.isValid() && deletedTime > remoteTime) {
                continue;
            }
            if (deletedTime.isValid() && remoteTime.isValid() && deletedTime <= remoteTime) {
                tombstoneDelete.bindValue(0, pageId);
                tombstoneDelete.exec();
                tombstoneDelete.finish();
            }
        }

        const PageRow& localRow = localPageMap.value(pageId);
        const QString localUpdated = localRow.localUpdated;
        const QString localTitle = localRow.localTitle;
        const QString localIcon = localRow.localIcon;
        const bool localFullWidth = localRow.localFullWidth;
        // Peers that predate per-page width omit the field; keep the local value for them.
        const bool remoteFullWidth = page.contains(QStringLiteral("fullWidth"))
            ? page.value(QStringLiteral("fullWidth")).toBool()
            : localFullWidth;
        const QString localMd = localRow.localMd;
        const QString localCreatedBy = localRow.localCreatedBy;
        const QString localLastUpdatedBy = localRow.localLastUpdatedBy;
        const QString localDeviceName = fallbackDeviceName;
        const QString baseUpdated = localRow.baseUpdated;
        const QString baseTitle = localRow.baseTitle;
        const QString baseMd = localRow.baseMd;

        QDateTime localTime;
        if (!localUpdated.isEmpty()) {
            localTime = parse_timestamp(localUpdated);
        }

        const ConflictRow& conflictRow = conflictMap.value(pageId);
        const QString conflictLocalUpdated = conflictRow.conflictLocalUpdated;
        const QString conflictRemoteUpdated = conflictRow.conflictRemoteUpdated;
        const QString conflictLocalTitle = conflictRow.conflictLocalTitle;
        const QString conflictLocalMd = conflictRow.conflictLocalMd;
        const QString conflictLocalDeviceName = conflictRow.conflictLocalDeviceName;
        const QString conflictRemoteDeviceName = conflictRow.conflictRemoteDeviceName;

        const QString remoteDeviceName = !remoteDeviceNameFromSync.isEmpty()
            ? remoteDeviceNameFromSync
            : remoteLastUpdatedBy.isEmpty()
                ? (remoteCreatedBy.isEmpty() ? QStringLiteral("Other device") : remoteCreatedBy) // i18n-ignore: stored sentinel, shown by Placeholders.js
                : remoteLastUpdatedBy;

        const auto tryResolveExistingConflict = [&]() -> bool {
            if (conflictLocalUpdated.isEmpty() || conflictRemoteUpdated.isEmpty()) return false;
            if (!hasRemoteContent) return false;
            if (localUpdated.isEmpty()) return false;

            // Only auto-clear if the user's local content hasn't changed since the conflict
            // was recorded (timestamps may drift due to autosave or other no-op updates).
            if (localMd != conflictLocalMd) return false;
            if (normalize_title(localTitle) != normalize_title(conflictLocalTitle)) return false;

            const auto conflictLocalTime = parse_timestamp(conflictLocalUpdated);
            const auto conflictRemoteTime = parse_timestamp(conflictRemoteUpdated);
            if (!conflictLocalTime.isValid() || !conflictRemoteTime.isValid() || !remoteTime.isValid()) return false;

            const auto threshold = std::max(conflictLocalTime, conflictRemoteTime);
            if (remoteTime <= threshold) return false;

            conflictDelete.bindValue(0, pageId);
            conflictDelete.exec();
            conflictDelete.finish();
            resolvedConflictPageIds.insert(pageId);
            if (sync_conflict_debug_enabled()) {
                qInfo() << "DataStore: conflict auto-cleared from incoming newer update"
                        << "pageId=" << pageId
                        << "conflictLocalUpdatedAt=" << conflictLocalUpdated
                        << "conflictRemoteUpdatedAt=" << conflictRemoteUpdated
                        << "conflictLocalDeviceName=" << conflictLocalDeviceName
                        << "conflictRemoteDeviceName=" << conflictRemoteDeviceName
                        << "incomingUpdatedAt=" << remoteUpdated
                        << "localBytes=" << localMd.toUtf8().size()
                        << "incomingBytes=" << remoteMd.toUtf8().size();
            }
            return true;
        };

        const bool resolvedExistingConflict = tryResolveExistingConflict();

        const QString remoteParent = normalize_parent_id(page.value("parentId"));
        const int remoteDepth = page.value("depth").toInt();
        const int remoteSortOrder = page.value("sortOrder").toInt();
        // Peers that omit notebookId cannot move a page between notebooks.
        const QString comparedRemoteNotebook = hasNotebookId ? remoteNotebook : localRow.localNotebook;

        const bool equalTimestampTie = !resolvedExistingConflict &&
            localTime.isValid() && remoteTime.isValid() && localTime == remoteTime;
        // Both peers must pick the same side of a tie, or each adopts the other's version and they
        // swap on every exchange. Content decides first; otherwise the metadata tuple decides.
        const bool localWinsTie = equalTimestampTie &&
            ((hasRemoteContent && localMd != remoteMd)
                 ? !remote_wins_equal_timestamp_tie(localMd, remoteMd)
                 : std::make_tuple(normalize_title(localTitle), localIcon, localFullWidth,
                                   localRow.localNotebook, localRow.localParent,
                                   localRow.localDepth, localRow.localSortOrder) >
                       std::make_tuple(remoteTitle, remoteIcon, remoteFullWidth,
                                       comparedRemoteNotebook, remoteParent,
                                       remoteDepth, remoteSortOrder));
        if (localWinsTie) {
            if (sync_conflict_debug_enabled()) {
                qInfo() << "DataStore: skip incoming page (local wins equal-timestamp tie)"
                        << "pageId=" << pageId
                        << "updatedAt=" << remoteUpdated
                        << "localBytes=" << localMd.toUtf8().size()
                        << "remoteBytes=" << remoteMd.toUtf8().size();
            }
            continue;
        }

        struct AutoMerge {
            QString title;
            QString md;
            QString updatedAt;
        };
        std::optional<AutoMerge> autoMerge;

        // Set when the conflict row already describes exactly this pair of versions.
        bool conflictAlreadyRecorded = false;

        // An empty sync base means "unknown" (older data, or a push whose acknowledgement never
        // ran). The version before our first unsent edit, kept in the pending row, is then the
        // best common ancestor: it is what the peer last saw of this page. Without one (a page
        // never sent) the remote simply wins.
        struct EffectiveBase { QString updatedAt, title, md; };
        const auto effectiveBase = [&]() -> std::optional<EffectiveBase> {
            if (!baseUpdated.isEmpty()) return EffectiveBase{baseUpdated, baseTitle, baseMd};
            QSqlQuery q(m_db);
            q.prepare(QStringLiteral(
                "SELECT base_updated_at, base_content_markdown FROM pending_page_sync WHERE page_id = ?"));
            q.addBindValue(pageId);
            if (!q.exec() || !q.next() || q.value(0).toString().isEmpty()) return std::nullopt;
            return EffectiveBase{q.value(0).toString(), localTitle, q.value(1).toString()};
        };

        // localNewer: the incoming version is older than ours. Nothing is applied either way, but a
        // divergence both sides cannot merge is recorded here too, so this device learns of it
        // instead of being overwritten when the other device resolves.
        const auto maybeStoreConflict = [&](bool localNewer) -> bool {
            if (resolvedExistingConflict) return false;
            if (localUpdated.isEmpty()) return false;
            if (!remoteTime.isValid()) return false;

            const auto base = effectiveBase();
            if (!base) return false;
            const QString& baseUpdated = base->updatedAt;
            const QString& baseTitle = base->title;
            const QString& baseMd = base->md;

            const auto baseTime = parse_timestamp(baseUpdated);
            if (!localTime.isValid() || !baseTime.isValid()) return false;

            const bool localChangedSinceBase = localTime > baseTime;
            const bool remoteChangedSinceBase = remoteTime > baseTime;
            if (!localChangedSinceBase || !remoteChangedSinceBase) {
                if (sync_conflict_debug_enabled() && hasRemoteContent && localChangedSinceBase != remoteChangedSinceBase) {
                    qInfo() << "DataStore: conflict skipped (one side unchanged since base)"
                            << "pageId=" << pageId
                            << "localChangedSinceBase=" << localChangedSinceBase
                            << "remoteChangedSinceBase=" << remoteChangedSinceBase
                            << "baseUpdatedAt=" << baseUpdated
                            << "localUpdatedAt=" << localUpdated
                            << "remoteUpdatedAt=" << remoteUpdated;
                }
                return false;
            }

            if (!hasRemoteContent) return false;

            // nullopt when both sides changed the same title or lines.
            const auto mergedTitle = clean_title_merge(baseTitle, localTitle, remoteTitle);
            // A title the peer already built from ours ("ours | theirs") carries our rename.
            const bool localTitleKept = (mergedTitle && *mergedTitle == remoteTitle)
                || title_includes(remoteTitle, normalize_title(localTitle));
            const auto mergedMd = (mergedTitle && !(localTitleKept && patchBuiltOnLocal))
                ? clean_three_way_merge(baseMd, localMd, remoteMd)
                : std::nullopt;
            const auto remoteCoversLocalBody = (mergedMd == remoteMd);
            const auto remoteCoversLocalBodyViaMerge = !mergedMd
                && localTitleKept && clean_three_way_merge(baseMd, localMd, remoteMd) == remoteMd;

            // The sync base only advances on receive, so a peer sending our edits back with its
            // own on top looks like both sides diverged even though applying it loses nothing.
            if (localTitleKept && (patchBuiltOnLocal || remoteCoversLocalBody || remoteCoversLocalBodyViaMerge)) {
                if (sync_conflict_debug_enabled()) {
                    qInfo() << "DataStore: conflict skipped (remote already includes local edits)"
                            << "pageId=" << pageId
                            << "patchBuiltOnLocal=" << patchBuiltOnLocal
                            << "baseUpdatedAt=" << baseUpdated
                            << "localUpdatedAt=" << localUpdated
                            << "remoteUpdatedAt=" << remoteUpdated;
                }
                return false;
            }

            if (localTime == remoteTime) {
                if (sync_conflict_debug_enabled()) {
                    qInfo() << "DataStore: conflict skipped (equal update timestamp)"
                            << "pageId=" << pageId
                            << "baseUpdatedAt=" << baseUpdated
                            << "localUpdatedAt=" << localUpdated
                            << "remoteUpdatedAt=" << remoteUpdated;
                }
                return false;
            }

            const bool sameTitle = normalize_title(localTitle) == remoteTitle;
            const bool sameIcon = normalize_page_icon(localIcon) == remoteIcon;
            const bool sameContent = localMd == remoteMd;
            if (sameTitle && sameIcon && sameContent) {
                // Both changed timestamps but converged to same content; a width-only
                // difference falls through to last-writer-wins below.
                if (sync_conflict_debug_enabled()) {
                    qInfo() << "DataStore: conflict skipped (content converged)"
                            << "pageId=" << pageId
                            << "baseUpdatedAt=" << baseUpdated
                            << "localUpdatedAt=" << localUpdated
                            << "remoteUpdatedAt=" << remoteUpdated;
                }
                return false;
            }

            // Non-overlapping edits merge silently; the merge is newer than both sides so the
            // peer adopts it when it is sent back.
            if (mergedMd) {
                if (localNewer) return false; // the older device merges and sends the result
                autoMerge = AutoMerge{*mergedTitle, *mergedMd,
                                      timestamp_after(localTime > remoteTime ? localUpdated : remoteUpdated)};
                qInfo() << "DataStore: conflict auto-merged"
                        << "pageId=" << pageId
                        << "baseUpdatedAt=" << baseUpdated
                        << "localUpdatedAt=" << localUpdated
                        << "remoteUpdatedAt=" << remoteUpdated
                        << "mergedUpdatedAt=" << autoMerge->updatedAt;
                return false;
            }

            if (conflictMap.contains(pageId) && conflictLocalUpdated == localUpdated
                && conflictRemoteUpdated == remoteUpdated) {
                conflictAlreadyRecorded = true;
                return true;
            }
            conflictUpsert.bindValue(0, pageId);
            conflictUpsert.bindValue(1, baseUpdated);
            conflictUpsert.bindValue(2, localUpdated);
            conflictUpsert.bindValue(3, remoteUpdated);
            conflictUpsert.bindValue(4, baseTitle);
            conflictUpsert.bindValue(5, localTitle);
            conflictUpsert.bindValue(6, remoteTitle);
            conflictUpsert.bindValue(7, localDeviceName);
            conflictUpsert.bindValue(8, remoteDeviceName);
            conflictUpsert.bindValue(9, baseMd);
            conflictUpsert.bindValue(10, localMd);
            conflictUpsert.bindValue(11, remoteMd);
            const bool ok = conflictUpsert.exec();
            conflictUpsert.finish();
            return ok;
        };

        const bool localIsNewer = !resolvedExistingConflict && localTime.isValid() && remoteTime.isValid()
            && localTime > remoteTime;
        if (maybeStoreConflict(localIsNewer)) {
            if (conflictAlreadyRecorded) continue;
            qInfo() << "DataStore: conflict detected"
                    << "pageId=" << pageId
                    << "baseUpdatedAt=" << baseUpdated
                    << "localUpdatedAt=" << localUpdated
                    << "remoteUpdatedAt=" << remoteUpdated
                    << "localBytes=" << localMd.toUtf8().size()
                    << "remoteBytes=" << remoteMd.toUtf8().size();
            conflictPageIds.insert(pageId);
            continue;
        }

        if (localIsNewer) {
            if (sync_conflict_debug_enabled()) {
                qInfo() << "DataStore: skip incoming page (local newer than remote)"
                        << "pageId=" << pageId
                        << "localUpdatedAt=" << localUpdated
                        << "remoteUpdatedAt=" << remoteUpdated
                        << "localBytes=" << localMd.toUtf8().size()
                        << "remoteBytes=" << (hasRemoteContent ? remoteMd.toUtf8().size() : -1);
            }
            continue;
        }


        if (!localUpdated.isEmpty() && hasRemoteContent) {
            const bool sameTitle = normalize_title(localTitle) == remoteTitle;
            const bool sameIcon = normalize_page_icon(localIcon) == remoteIcon;
            const bool sameContent = localMd == remoteMd;
            // A move or reorder leaves title and content unchanged, so position must match too.
            const bool samePosition =
                localRow.localNotebook == comparedRemoteNotebook &&
                localRow.localParent == remoteParent &&
                localRow.localDepth == remoteDepth &&
                localRow.localSortOrder == remoteSortOrder;
            if (sameTitle && sameIcon && sameContent && localFullWidth == remoteFullWidth && samePosition) {
                markSynced.bindValue(0, pageId);
                markSynced.bindValue(1, pageId);
                markSynced.exec();
                markSynced.finish();
                pendingDelete.bindValue(0, pageId);
                pendingDelete.exec();
                pendingDelete.finish();
                continue;
            }
        }

        // An auto-merge stores the merged page while the sync base stays at the remote version.
        const QString appliedTitle = autoMerge ? autoMerge->title : remoteTitle;
        const QString appliedMd = autoMerge ? autoMerge->md : remoteMd;
        const QString appliedUpdated = autoMerge ? autoMerge->updatedAt : remoteUpdated;

        upsertQuery.bindValue(0, pageId);
        upsertQuery.bindValue(1, remoteNotebook);
        upsertQuery.bindValue(2, appliedTitle);
        upsertQuery.bindValue(3, remoteIcon);
        upsertQuery.bindValue(4, remoteParent);
        if (hasRemoteContent) {
            upsertQuery.bindValue(5, appliedMd);
            contentChangedPages.insert(pageId);
        } else {
            upsertQuery.bindValue(5, QVariant());
        }
        upsertQuery.bindValue(6, remoteDepth);
        upsertQuery.bindValue(7, remoteSortOrder);
        upsertQuery.bindValue(8,
                              remoteCreatedBy.isEmpty()
                                  ? (localCreatedBy.isEmpty() ? fallbackAuthorName : localCreatedBy)
                                  : remoteCreatedBy);
        upsertQuery.bindValue(9,
                              remoteLastUpdatedBy.isEmpty()
                                  ? (localLastUpdatedBy.isEmpty() ? fallbackAuthorName : localLastUpdatedBy)
                                  : remoteLastUpdatedBy);
        upsertQuery.bindValue(10, remoteUpdated);
        upsertQuery.bindValue(11, remoteTitle);
        if (hasRemoteContent) {
            upsertQuery.bindValue(12, remoteMd);
        } else {
            upsertQuery.bindValue(12, QVariant());
        }
        upsertQuery.bindValue(13, appliedUpdated);
        upsertQuery.bindValue(14, remoteFullWidth);
        if (!upsertQuery.exec()) {
            qWarning() << "DataStore: Failed to apply page update:" << upsertQuery.lastError().text();
        } else {
            changed = true;
            PageRow updatedRow = localPageMap.value(pageId);
            const bool contentOnlyEdit =
                updatedRow.exists &&
                hasRemoteContent &&
                normalize_title(updatedRow.localTitle) == appliedTitle &&
                updatedRow.localIcon == remoteIcon &&
                updatedRow.localFullWidth == remoteFullWidth &&
                updatedRow.localNotebook == remoteNotebook &&
                updatedRow.localParent == remoteParent &&
                updatedRow.localDepth == remoteDepth &&
                updatedRow.localSortOrder == remoteSortOrder;
            if (!contentOnlyEdit) {
                treeChanged = true;
            }
            updatedRow.exists = true;
            updatedRow.localNotebook = remoteNotebook;
            updatedRow.localParent = remoteParent;
            updatedRow.localDepth = remoteDepth;
            updatedRow.localSortOrder = remoteSortOrder;
            updatedRow.localUpdated = appliedUpdated;
            updatedRow.localTitle = appliedTitle;
            updatedRow.localIcon = remoteIcon;
            updatedRow.localFullWidth = remoteFullWidth;
            if (hasRemoteContent) {
                updatedRow.localMd = appliedMd;
                updatedRow.baseMd = remoteMd;
            }
            updatedRow.localCreatedBy = remoteCreatedBy.isEmpty()
                ? (localCreatedBy.isEmpty() ? fallbackAuthorName : localCreatedBy)
                : remoteCreatedBy;
            updatedRow.localLastUpdatedBy = remoteLastUpdatedBy.isEmpty()
                ? (localLastUpdatedBy.isEmpty() ? fallbackAuthorName : localLastUpdatedBy)
                : remoteLastUpdatedBy;
            updatedRow.baseUpdated = remoteUpdated;
            updatedRow.baseTitle = remoteTitle;
            localPageMap.insert(pageId, updatedRow);
            pendingDelete.bindValue(0, pageId);
            pendingDelete.exec();
            pendingDelete.finish();
            if (autoMerge) {
                mark_page_pending_for_sync(m_db, pageId, remoteUpdated, remoteMd, appliedUpdated, appliedMd);
                autoMergedPageIds.append(pageId);
            }
        }
        upsertQuery.finish();
    }

    // A page that came out of Trash identical to the incoming version keeps its old updated_at
    // above; it takes the incoming one, so the deletion records the restore beat cannot remove it again.
    if (!untrashedRemoteUpdated.isEmpty()) {
        QSqlQuery adopt(m_db);
        adopt.prepare(QStringLiteral("UPDATE pages SET updated_at = ?, last_synced_at = ? WHERE id = ? AND updated_at < ?"));
        for (auto it = untrashedRemoteUpdated.cbegin(); it != untrashedRemoteUpdated.cend(); ++it) {
            if (conflictPageIds.contains(it.key()) || rejectedPatchPageIds.contains(it.key())) continue;
            for (const auto& value : QVariantList{it.value(), it.value(), it.key(), it.value()}) adopt.addBindValue(value);
            adopt.exec();
            adopt.finish();
        }
    }
    m_db.commit();
    if (!untrashedRemoteUpdated.isEmpty()) {
        changed = true;
        treeChanged = true;
    }

    if (sync_profile_enabled()) {
        qInfo() << "[SYNC_PROFILE] DataStore::applyPageUpdates count=" << pages.size()
                << "changed=" << changed
                << "contentChanged=" << contentChangedPages.size()
                << "conflicts=" << conflictPageIds.size()
                << "elapsed_ms=" << totalTimer.elapsed();
    }
    network::write_sync_trace(QStringLiteral("apply_page_updates_done"), {
        {QStringLiteral("count"), pages.size()},
        {QStringLiteral("changed"), changed},
        {QStringLiteral("contentChanged"), contentChangedPages.size()},
        {QStringLiteral("conflicts"), conflictPageIds.size()},
        {QStringLiteral("elapsedMs"), sync_profile_enabled() ? static_cast<int>(totalTimer.elapsed()) : -1},
    });

    if (changed) {
        if (sync_profile_enabled()) {
            qDebug() << "DataStore: applyPageUpdates changed";
        }
        for (const auto& pageId : contentChangedPages) {
            network::write_sync_trace(QStringLiteral("page_content_changed"), {
                {QStringLiteral("pageId"), pageId},
                {QStringLiteral("source"), QStringLiteral("applyPageUpdates")},
            });
            emit pageContentChanged(pageId);
        }
        if (treeChanged) {
            emit pagesChanged();
        }
    }
    if (!conflictPageIds.isEmpty()) {
        emit pageConflictsChanged();
        for (const auto& pageId : conflictPageIds) {
            const auto conflict = getPageConflict(pageId);
            if (!conflict.isEmpty()) {
                emit pageConflictDetected(conflict);
            }
        }
    }
    if (!resolvedConflictPageIds.isEmpty()) {
        emit pageConflictsChanged();
    }
    if (!rejectedPatchPageIds.isEmpty()) {
        emit pageContentPatchRejected(rejectedPatchPageIds);
    }
    if (!autoMergedPageIds.isEmpty()) {
        emit pagesAutoMerged(autoMergedPageIds);
    }
}

QString DataStore::getPageContentMarkdown(const QString& pageId) {
    if (!m_ready || pageId.isEmpty()) {
        return {};
    }
    if (isFilePageId(pageId)) return readFilePage(pageId);
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral("SELECT content_markdown FROM pages WHERE id = ?"));
    query.addBindValue(pageId);
    if (!query.exec() || !query.next()) {
        return {};
    }
    return query.value(0).toString();
}

bool DataStore::savePageContentMarkdown(const QString& pageId, const QString& markdown) {
    if (!m_ready || pageId.isEmpty()) {
        return false;
    }
    if (isFilePageId(pageId)) return saveFilePage(pageId, markdown);
    if (page_is_read_only(m_db, pageId)) return false;
    // An editor still open on a trashed page keeps its text in the trashed copy, which a restore
    // brings back; the save never re-creates the page outside Trash.
    if (trashedPageIds().contains(pageId)) return saveTrashedPageContent(pageId, markdown);

    ensurePageHistoryBaseline(pageId);

    QString oldUpdatedAt;
    QString oldMarkdown;
    {
        QSqlQuery existing(m_db);
        existing.prepare(QStringLiteral("SELECT updated_at, content_markdown FROM pages WHERE id = ?"));
        existing.addBindValue(pageId);
        if (existing.exec() && existing.next()) {
            oldUpdatedAt = existing.value(0).toString();
            oldMarkdown = existing.value(1).toString();
            if (oldMarkdown == markdown) {
                return true;
            }
        }
    }

    const QString updatedAt = timestamp_after(oldUpdatedAt);
    const QString authorName = current_user_name();
    network::write_sync_trace(QStringLiteral("local_edit"), {
        {QStringLiteral("pageId"), pageId},
        {QStringLiteral("contentBytes"), markdown.toUtf8().size()},
    });

    QSqlQuery query(m_db);
    query.prepare(R"SQL(
        INSERT INTO pages (
            id, notebook_id, title, parent_id, content_markdown, depth, sort_order,
            created_by, last_updated_by, updated_at
        )
        VALUES (?, COALESCE((SELECT notebook_id FROM pages WHERE id = ?), ?),
                COALESCE((SELECT title FROM pages WHERE id = ?), 'Untitled'),
                COALESCE((SELECT parent_id FROM pages WHERE id = ?), ''),
                ?, COALESCE((SELECT depth FROM pages WHERE id = ?), 0),
                COALESCE((SELECT sort_order FROM pages WHERE id = ?), 0),
                COALESCE(NULLIF((SELECT created_by FROM pages WHERE id = ?), ''), ?),
                ?,
                ?)
        ON CONFLICT(id) DO UPDATE SET
            content_markdown = excluded.content_markdown,
            last_updated_by = excluded.last_updated_by,
            updated_at = excluded.updated_at;
    )SQL");
    query.addBindValue(pageId);
    query.addBindValue(pageId);
    query.addBindValue(ensureDefaultNotebook());
    query.addBindValue(pageId);
    query.addBindValue(pageId);
    query.addBindValue(markdown);
    query.addBindValue(pageId);
    query.addBindValue(pageId);
    query.addBindValue(pageId);
    query.addBindValue(authorName);
    query.addBindValue(authorName);
    query.addBindValue(updatedAt);

    if (!query.exec()) {
        qWarning() << "DataStore: Failed to save page content:" << query.lastError().text();
        emit error(tr("Failed to save page content: %1").arg(query.lastError().text()));
        return false;
    }

    mark_page_pending_for_sync(m_db, pageId, oldUpdatedAt, oldMarkdown, updatedAt, markdown);
    network::write_sync_trace(QStringLiteral("datastore_save_done"), {
        {QStringLiteral("pageId"), pageId},
        {QStringLiteral("contentBytes"), markdown.toUtf8().size()},
    });
    network::write_sync_trace(QStringLiteral("page_content_changed"), {
        {QStringLiteral("pageId"), pageId},
        {QStringLiteral("source"), QStringLiteral("savePageContentMarkdown")},
    });
    emit pageContentChanged(pageId);
    return true;
}

void DataStore::applyDeletedPageUpdates(const QVariantList& deletedPages) {
    if (!m_ready) return;

    auto subtreePageIds = [&](const QString& rootId) {
        QStringList ids;
        if (rootId.isEmpty()) {
            return ids;
        }
        ids.append(rootId);
        for (int i = 0; i < ids.size(); ++i) {
            QSqlQuery children(m_db);
            children.prepare("SELECT id FROM pages WHERE parent_id = ?");
            children.addBindValue(ids[i]);
            if (!children.exec()) {
                continue;
            }
            while (children.next()) {
                const QString childId = children.value(0).toString();
                if (!childId.isEmpty() && !ids.contains(childId)) {
                    ids.append(childId);
                }
            }
        }
        return ids;
    };

    QStringList trashIds;
    QHash<QString, QString> trashedBy; // page id -> the sending device's name
    m_db.transaction();

    QSqlQuery tombstoneSelect(m_db);
    tombstoneSelect.prepare("SELECT deleted_at FROM deleted_pages WHERE page_id = ?");

    QSqlQuery pageStateSelect(m_db);
    pageStateSelect.prepare(R"SQL(
        SELECT updated_at
        FROM pages
        WHERE id = ?
    )SQL");

    QSqlQuery conflictSelect(m_db);
    conflictSelect.prepare("SELECT 1 FROM page_conflicts WHERE page_id = ? LIMIT 1");

    QSqlQuery pageExists(m_db);
    pageExists.prepare("SELECT 1 FROM pages WHERE id = ? LIMIT 1");

    for (const auto& entry : deletedPages) {
        const auto deleted = entry.toMap();
        const QString pageId = deleted.value("pageId").toString();
        if (pageId.isEmpty()) {
            continue;
        }

        const QString remoteDeletedAt = normalize_timestamp(deleted.value("deletedAt"));
        QDateTime remoteDeletedTime = parse_timestamp(remoteDeletedAt);
        if (!remoteDeletedTime.isValid()) {
            qInfo() << "DataStore: skip incoming delete with invalid timestamp"
                    << "pageId=" << pageId
                    << "deletedAt=" << remoteDeletedAt;
            continue;
        }

        tombstoneSelect.bindValue(0, pageId);
        QString localDeletedAt;
        if (tombstoneSelect.exec() && tombstoneSelect.next()) {
            localDeletedAt = tombstoneSelect.value(0).toString();
        }
        tombstoneSelect.finish();

        if (!localDeletedAt.isEmpty()) {
            QDateTime localDeletedTime = parse_timestamp(localDeletedAt);
            if (localDeletedTime.isValid() && remoteDeletedTime.isValid() &&
                localDeletedTime > remoteDeletedTime) {
                continue;
            }
            // Peers re-send every tombstone on connect; one already applied is a no-op.
            if (localDeletedTime.isValid() && localDeletedTime == remoteDeletedTime) {
                pageExists.bindValue(0, pageId);
                const bool stillPresent = pageExists.exec() && pageExists.next();
                pageExists.finish();
                if (!stillPresent) {
                    continue;
                }
            }
        }

        const auto ids = subtreePageIds(pageId);
        bool safeToDeleteSubtree = !ids.isEmpty();
        for (const auto& id : ids) {
            conflictSelect.bindValue(0, id);
            const bool hasConflict = conflictSelect.exec() && conflictSelect.next();
            conflictSelect.finish();
            if (hasConflict) {
                qInfo() << "DataStore: skip incoming delete because page has unresolved conflict"
                        << "rootPageId=" << pageId
                        << "conflictPageId=" << id
                        << "deletedAt=" << remoteDeletedAt;
                safeToDeleteSubtree = false;
                break;
            }

            pageStateSelect.bindValue(0, id);
            QString localUpdatedAt;
            if (pageStateSelect.exec() && pageStateSelect.next()) {
                localUpdatedAt = pageStateSelect.value(0).toString();
            }
            pageStateSelect.finish();

            if (!localUpdatedAt.isEmpty()) {
                const auto localUpdatedTime = parse_timestamp(localUpdatedAt);
                const bool clearlyNewerLocalEdit =
                    !localUpdatedTime.isValid() ||
                    remoteDeletedTime.msecsTo(localUpdatedTime) > kDeleteConflictSkewToleranceMs;
                if (clearlyNewerLocalEdit) {
                    qInfo() << "DataStore: skip incoming delete because local page is newer"
                            << "rootPageId=" << pageId
                            << "pageId=" << id
                            << "localUpdatedAt=" << localUpdatedAt
                            << "deletedAt=" << remoteDeletedAt;
                    safeToDeleteSubtree = false;
                    break;
                }
            }
        }
        if (!safeToDeleteSubtree) {
            continue;
        }

        const auto deviceName = deleted.value(QStringLiteral("remoteDeviceName")).toString().trimmed();
        for (const auto& id : ids) {
            if (!trashedBy.contains(id)) {
                trashIds.append(id);
                trashedBy.insert(id, deviceName);
            }
            upsert_deleted_page(m_db, id, remoteDeletedAt);
        }
    }

    // Trashed pages start their retention period now, whenever the deletion was made.
    for (const auto& id : trashIds) deleteBlocksForPage(id);
    const auto moved = movePagesToTrash(trashIds, now_timestamp_utc());
    m_db.commit();
    if (!moved.isEmpty()) {
        emit pagesChanged();
        QMap<QString, int> countByDevice;
        for (const auto& id : moved) countByDevice[trashedBy.value(id)] += 1;
        for (auto it = countByDevice.cbegin(); it != countByDevice.cend(); ++it) {
            emit pagesMovedToTrashBySync(it.value(), it.key());
        }
    }
}

std::unique_ptr<QSettings> DataStore::windowGeometrySettings() const {
    auto settings = local_ui_state_settings();
    if (!settings) return nullptr;
    settings->beginGroup(QStringLiteral("WindowGeometry"));
    return settings;
}

std::unique_ptr<QSettings> DataStore::uiStateSettings() const {
    if (m_workspaceClosed) return nullptr;
    if (workspaceStorageId().isEmpty()) return std::make_unique<QSettings>();
    auto settings = local_ui_state_settings();
    if (!settings) return nullptr;
    settings->beginGroup(QStringLiteral("workspaces/") + workspaceStorageId());
    return settings;
}

std::unique_ptr<QSettings> DataStore::syncSettings() const {
    if (m_workspaceClosed) return nullptr;
    const auto path = syncSettingsPath();
    if (!path.isEmpty() && QFileInfo::exists(path) && !QFileInfo(path).isFile()) return nullptr;
    return path.isEmpty() ? std::make_unique<QSettings>()
        : std::make_unique<QSettings>(path, QSettings::IniFormat);
}

bool DataStore::writeSyncSetting(const QString& key, const QVariant& value) {
    auto settings = syncSettings();
    if (!settings) {
        emit error(tr("Cannot save sync settings: workspace settings are unavailable"));
        return false;
    }
    if (!settings->isWritable()) {
        emit error(tr("Failed to save sync settings"));
        return false;
    }
    const auto previous = settings->value(key);
    if (settings->status() != QSettings::NoError) {
        emit error(tr("Failed to read sync settings"));
        return false;
    }
    settings->setValue(key, value);
    settings->sync();
    if (settings->status() == QSettings::NoError) return true;
    if (previous.isValid()) settings->setValue(key, previous);
    else settings->remove(key);
    emit error(tr("Failed to save sync settings"));
    return false;
}

bool DataStore::syncAutoSyncEnabled() const {
    auto settings = syncSettings();
    return settings ? settings->value(QStringLiteral("Sync/autoSyncEnabled"), true).toBool() : true;
}

bool DataStore::setSyncAutoSyncEnabled(bool enabled) {
    if (!writeSyncSetting(QStringLiteral("Sync/autoSyncEnabled"), enabled)) return false;
    emit syncAutoSyncEnabledChanged();
    return true;
}

namespace {

QVariantMap parse_dismissed_client_version_mismatches(const QVariant& raw) {
    if (raw.typeId() == QMetaType::QVariantMap) {
        return zinc::network::normalize_dismissed_client_version_mismatches(raw.toMap());
    }
    const auto bytes = raw.toString().trimmed().toUtf8();
    if (bytes.isEmpty()) return {};
    const auto doc = QJsonDocument::fromJson(bytes);
    if (!doc.isObject()) return {};
    return zinc::network::normalize_dismissed_client_version_mismatches(doc.object().toVariantMap());
}

} // namespace

QString DataStore::clientVersionMismatchKey(const QString& localClientVersion,
                                            const QString& remoteClientVersion) const {
    return zinc::network::client_version_mismatch_key(localClientVersion, remoteClientVersion);
}

QVariantMap DataStore::dismissedClientVersionMismatches() const {
    auto settings = syncSettings();
    if (!settings) return {};
    return parse_dismissed_client_version_mismatches(
        settings->value(QStringLiteral("Sync/dismissedClientVersionMismatches")));
}

bool DataStore::isClientVersionMismatchDismissed(const QString& deviceId,
                                                 const QString& localClientVersion,
                                                 const QString& remoteClientVersion) const {
    return zinc::network::is_client_version_mismatch_dismissed(
        dismissedClientVersionMismatches(), deviceId, localClientVersion, remoteClientVersion);
}

bool DataStore::dismissClientVersionMismatch(const QString& deviceId,
                                             const QString& localClientVersion,
                                             const QString& remoteClientVersion) {
    if (deviceId.trimmed().isEmpty()) return false;
    const auto updated = zinc::network::with_client_version_mismatch_dismissed(
        dismissedClientVersionMismatches(), deviceId, localClientVersion, remoteClientVersion);
    const auto serialized = QString::fromUtf8(
        QJsonDocument::fromVariant(updated).toJson(QJsonDocument::Compact));
    if (!writeSyncSetting(QStringLiteral("Sync/dismissedClientVersionMismatches"), serialized)) {
        return false;
    }
    emit dismissedClientVersionMismatchesChanged();
    return true;
}

int DataStore::startupPageMode() const {
    return startup_page_mode();
}

void DataStore::setStartupPageMode(int mode) {
    QSettings settings;
    settings.setValue(QString::fromLatin1(kSettingsStartupMode), normalize_startup_mode(mode));
}

QString DataStore::startupFixedPageId() const {
    auto settings = uiStateSettings();
    return settings ? settings->value(QString::fromLatin1(kSettingsStartupFixedPageId)).toString() : QString{};
}

void DataStore::setStartupFixedPageId(const QString& pageId) {
    auto settings = uiStateSettings();
    if (!settings) return;
    settings->setValue(QString::fromLatin1(kSettingsStartupFixedPageId), pageId);
}

QString DataStore::lastViewedPageId() const {
    auto settings = uiStateSettings();
    return settings ? settings->value(QString::fromLatin1(kSettingsLastViewedPageId)).toString() : QString{};
}

void DataStore::setLastViewedPageId(const QString& pageId) {
    auto settings = uiStateSettings();
    if (!settings) return;
    settings->setValue(QString::fromLatin1(kSettingsLastViewedPageId), pageId);
}

QString DataStore::resolveStartupPageId(const QVariantList& pages) const {
    return resolve_startup_page_id(startup_page_mode(),
                                  lastViewedPageId(),
                                  startupFixedPageId(),
                                  pages);
}

int DataStore::editorMode() const {
    return editor_mode();
}

void DataStore::setEditorMode(int mode) {
    QSettings settings;
    settings.setValue(QString::fromLatin1(kSettingsEditorMode), normalize_editor_mode(mode));
}

QVariantMap DataStore::lastViewedCursor() const {
    auto settings = uiStateSettings();
    return {{QStringLiteral("pageId"), settings ? settings->value(QString::fromLatin1(kSettingsLastViewedCursorPageId)).toString() : QString{}},
            {QStringLiteral("blockIndex"), settings ? settings->value(QString::fromLatin1(kSettingsLastViewedCursorBlockIndex), -1).toInt() : -1},
            {QStringLiteral("cursorPos"), settings ? settings->value(QString::fromLatin1(kSettingsLastViewedCursorPos), -1).toInt() : -1}};
}

void DataStore::setLastViewedCursor(const QString& pageId, int blockIndex, int cursorPos) {
    auto settings = uiStateSettings();
    if (!settings) return;
    settings->setValue(QString::fromLatin1(kSettingsLastViewedCursorPageId), pageId);
    settings->setValue(QString::fromLatin1(kSettingsLastViewedCursorBlockIndex),
                      normalize_cursor_int(blockIndex));
    settings->setValue(QString::fromLatin1(kSettingsLastViewedCursorPos),
                      normalize_cursor_int(cursorPos));
}

QVariantMap DataStore::resolveStartupCursorHint(const QString& startupPageId) const {
    const auto cursor = lastViewedCursor();
    return startup_cursor_hint(startup_page_mode(),
                               startupPageId,
                               cursor.value(QStringLiteral("pageId")).toString(),
                               cursor.value(QStringLiteral("blockIndex")).toInt(),
                               cursor.value(QStringLiteral("cursorPos")).toInt());
}

QVariantMap DataStore::pageTreeExpansionState(const QString& clientScope) const {
    auto settings = uiStateSettings();
    if (!settings) return {};
    const auto stored =
        settings->value((workspaceStorageId().isEmpty() ? page_tree_expansion_settings_key(clientScope) : QString::fromLatin1(kSettingsPageTreeExpansionState)), QVariantMap{}).toMap();
    QVariantMap normalized;
    for (auto it = stored.constBegin(); it != stored.constEnd(); ++it) {
        const auto key = it.key().trimmed();
        if (key.isEmpty()) {
            continue;
        }
        normalized.insert(key, it.value().toBool());
    }
    return normalized;
}

void DataStore::setPageTreeExpansionState(const QString& clientScope,
                                          const QVariantMap& state) {
    QVariantMap normalized;
    for (auto it = state.constBegin(); it != state.constEnd(); ++it) {
        const auto key = it.key().trimmed();
        if (key.isEmpty()) {
            continue;
        }
        normalized.insert(key, it.value().toBool());
    }
    auto settings = uiStateSettings();
    if (!settings) return;
    settings->setValue((workspaceStorageId().isEmpty() ? page_tree_expansion_settings_key(clientScope) : QString::fromLatin1(kSettingsPageTreeExpansionState)), normalized);
}

QVariantMap DataStore::windowGeometry() {
    QSettings legacy;
    legacy.beginGroup(QStringLiteral("WindowGeometry"));
    auto settings = windowGeometrySettings();
    const bool canMigrate = settings && settings->isWritable()
        && settings->status() == QSettings::NoError;
    QVariantMap geometry;
    QStringList copiedKeys;
    for (const auto& key : kWindowGeometryKeys) {
        const auto saved = settings ? settings->value(key) : QVariant{};
        const auto value = saved.isValid() ? saved : legacy.value(key);
        if (value.isValid()) geometry.insert(key, value);
        if (canMigrate && !saved.isValid() && value.isValid()) {
            settings->setValue(key, value);
            copiedKeys.append(key);
        }
    }
    if (canMigrate) {
        settings->sync();
        if (settings->status() == QSettings::NoError) {
            for (const auto& key : kWindowGeometryKeys) legacy.remove(key);
            legacy.sync();
        } else {
            for (const auto& key : copiedKeys) settings->remove(key);
        }
    }
    return geometry;
}

bool DataStore::setWindowGeometry(const QVariantMap& geometry) {
    windowGeometry();
    auto settings = windowGeometrySettings();
    if (settings && settings->isWritable() && settings->status() == QSettings::NoError) {
        for (const auto& key : kWindowGeometryKeys) {
            if (geometry.contains(key)) settings->setValue(key, geometry.value(key));
        }
        settings->sync();
        if (settings->status() == QSettings::NoError) return true;
    }
    emit error(tr("Failed to save window geometry"));
    return false;
}

QString DataStore::editorTabLayout() const {
    auto settings = uiStateSettings();
    return settings ? settings->value(QStringLiteral("EditorTabs/layout")).toString() : QString{};
}

void DataStore::setEditorTabLayout(const QString& layout) {
    auto settings = uiStateSettings();
    if (!settings) return;
    settings->setValue(QStringLiteral("EditorTabs/layout"), layout);
    settings->sync();
}

int DataStore::pageTreeSidebarWidth(int defaultWidth) const {
    auto settings = uiStateSettings();
    return settings ? settings->value(QStringLiteral("UILayout/pageTreeWidth"), defaultWidth).toInt() : defaultWidth;
}

void DataStore::setPageTreeSidebarWidth(int width) {
    auto settings = uiStateSettings();
    if (!settings) return;
    settings->setValue(QStringLiteral("UILayout/pageTreeWidth"), width);
    settings->sync();
}

QString DataStore::currentUserName() const {
    if (!m_userNameOverride.isEmpty()) {
        return m_userNameOverride;
    }
    const auto configured = configured_user_name();
    if (!configured.isEmpty()) {
        return configured;
    }
    if (!m_userNameFallback.isEmpty()) {
        return m_userNameFallback;
    }
    return current_device_name();
}

void DataStore::setUserNameOverride(const QString& userName) {
    const auto previous = currentUserName();
    m_userNameOverride = userName.trimmed();
    if (previous != currentUserName()) {
        emit currentUserNameChanged();
    }
}

void DataStore::setUserNameFallback(const QString& userName) {
    const auto previous = currentUserName();
    m_userNameFallback = userName.trimmed();
    if (previous != currentUserName()) {
        emit currentUserNameChanged();
    }
}

void DataStore::setCurrentUserName(const QString& userName) {
    const auto normalized = normalized_user_name(userName);
    const auto previousEffective = currentUserName();
    const auto previousStored = current_user_name();

    QSettings settings;
    add_local_author_alias(settings, previousStored);
    add_local_author_alias(settings, current_device_name());
    settings.setValue(QString::fromLatin1(kSettingsUserDisplayName), normalized);

    if (previousEffective != currentUserName()) {
        emit currentUserNameChanged();
        emit pagesChanged();
    }
}

QVariantMap DataStore::currentUserProfile() const {
    QSettings settings;
    auto color = user_profile::sanitized_profile_color(
        settings.value(QString::fromLatin1(kSettingsUserProfileColor)).toString());
    if (color.isEmpty()) {
        color = user_profile::random_profile_color();
        settings.setValue(QString::fromLatin1(kSettingsUserProfileColor), color);
    }
    const auto avatar = user_profile::sanitized_avatar_data_url(
        settings.value(QString::fromLatin1(kSettingsUserAvatar)).toString());
    return {
        {QStringLiteral("color"), color},
        {QStringLiteral("avatar"), avatar},
        {QStringLiteral("avatarHash"), user_profile::avatar_hash(avatar)},
    };
}

QStringList DataStore::profileColorPalette() const {
    return user_profile::color_palette();
}

bool DataStore::setCurrentUserColor(const QString& color) {
    const auto sanitized = user_profile::sanitized_profile_color(color);
    if (sanitized.isEmpty()) return false;
    QSettings settings;
    if (settings.value(QString::fromLatin1(kSettingsUserProfileColor)).toString() != sanitized) {
        settings.setValue(QString::fromLatin1(kSettingsUserProfileColor), sanitized);
        emit currentUserProfileChanged();
    }
    return true;
}

bool DataStore::setCurrentUserAvatar(const QString& avatarDataUrl) {
    const auto sanitized = user_profile::sanitized_avatar_data_url(avatarDataUrl);
    if (sanitized.isEmpty() && !avatarDataUrl.isEmpty()) return false;
    QSettings settings;
    if (settings.value(QString::fromLatin1(kSettingsUserAvatar)).toString() != sanitized) {
        if (sanitized.isEmpty()) settings.remove(QString::fromLatin1(kSettingsUserAvatar));
        else settings.setValue(QString::fromLatin1(kSettingsUserAvatar), sanitized);
        emit currentUserProfileChanged();
    }
    return true;
}

QVariantList DataStore::getBlocksForSync() {
    QVariantList blocks;
    if (!m_ready) {
        return blocks;
    }

    QSqlQuery query(m_db);
    query.exec(R"SQL(
        SELECT id, page_id, block_type, content, depth, checked, collapsed, language, heading_level, sort_order, updated_at
        FROM blocks
        ORDER BY page_id, sort_order, created_at
    )SQL");

    while (query.next()) {
        QVariantMap block;
        block["blockId"] = query.value(0).toString();
        block["pageId"] = query.value(1).toString();
        block["blockType"] = query.value(2).toString();
        block["content"] = query.value(3).toString();
        block["depth"] = query.value(4).toInt();
        block["checked"] = query.value(5).toBool();
        block["collapsed"] = query.value(6).toBool();
        block["language"] = query.value(7).toString();
        block["headingLevel"] = query.value(8).toInt();
        block["sortOrder"] = query.value(9).toInt();
        block["updatedAt"] = query.value(10).toString();
        blocks.append(block);
    }

    return blocks;
}

QVariantList DataStore::getBlocksForSyncSince(const QString& updatedAtCursor,
                                              const QString& blockIdCursor) {
    if (updatedAtCursor.isEmpty()) {
        return getBlocksForSync();
    }

    QVariantList blocks;
    if (!m_ready) {
        return blocks;
    }

    QSqlQuery query(m_db);
    query.prepare(R"SQL(
        SELECT id, page_id, block_type, content, depth, checked, collapsed, language, heading_level, sort_order, updated_at
        FROM blocks
        WHERE updated_at > ?
           OR (updated_at = ? AND id > ?)
        ORDER BY updated_at, id
    )SQL");
    query.addBindValue(updatedAtCursor);
    query.addBindValue(updatedAtCursor);
    query.addBindValue(blockIdCursor);

    if (!query.exec()) {
        qWarning() << "DataStore: getBlocksForSyncSince query failed:" << query.lastError().text();
        return blocks;
    }

    while (query.next()) {
        QVariantMap block;
        block["blockId"] = query.value(0).toString();
        block["pageId"] = query.value(1).toString();
        block["blockType"] = query.value(2).toString();
        block["content"] = query.value(3).toString();
        block["depth"] = query.value(4).toInt();
        block["checked"] = query.value(5).toBool();
        block["collapsed"] = query.value(6).toBool();
        block["language"] = query.value(7).toString();
        block["headingLevel"] = query.value(8).toInt();
        block["sortOrder"] = query.value(9).toInt();
        block["updatedAt"] = query.value(10).toString();
        blocks.append(block);
    }

    return blocks;
}

void DataStore::applyBlockUpdates(const QVariantList& blocks) {
    if (!m_ready) return;

    QSet<QString> changedPages;
    m_db.transaction();

    QSqlQuery selectQuery(m_db);
    selectQuery.prepare("SELECT updated_at FROM blocks WHERE id = ?");

    QSqlQuery upsertQuery(m_db);
    upsertQuery.prepare(R"SQL(
        INSERT INTO blocks (
            id, page_id, block_type, content, depth, checked, collapsed, language, heading_level, sort_order, updated_at
        )
        VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
        ON CONFLICT(id) DO UPDATE SET
            page_id = excluded.page_id,
            block_type = excluded.block_type,
            content = excluded.content,
            depth = excluded.depth,
            checked = excluded.checked,
            collapsed = excluded.collapsed,
            language = excluded.language,
            heading_level = excluded.heading_level,
            sort_order = excluded.sort_order,
            updated_at = excluded.updated_at;
    )SQL");

    for (const auto& entry : blocks) {
        const auto block = entry.toMap();
        const QString blockId = block.value("blockId").toString();
        const QString pageId = block.value("pageId").toString();
        if (blockId.isEmpty() || pageId.isEmpty()) {
            continue;
        }

        const QString remoteUpdated = normalize_timestamp(block.value("updatedAt"));
        QDateTime remoteTime = parse_timestamp(remoteUpdated);

        selectQuery.bindValue(0, blockId);
        QString localUpdated;
        if (selectQuery.exec() && selectQuery.next()) {
            localUpdated = selectQuery.value(0).toString();
        }
        selectQuery.finish();

        if (!localUpdated.isEmpty()) {
            QDateTime localTime = parse_timestamp(localUpdated);
            if (localTime.isValid() && remoteTime.isValid() && localTime > remoteTime) {
                continue;
            }
        }

        upsertQuery.bindValue(0, blockId);
        upsertQuery.bindValue(1, pageId);
        upsertQuery.bindValue(2, block.value("blockType").toString());
        upsertQuery.bindValue(3, block.value("content").toString());
        upsertQuery.bindValue(4, block.value("depth").toInt());
        upsertQuery.bindValue(5, block.value("checked").toBool() ? 1 : 0);
        upsertQuery.bindValue(6, block.value("collapsed").toBool() ? 1 : 0);
        upsertQuery.bindValue(7, block.value("language").toString());
        upsertQuery.bindValue(8, block.value("headingLevel").toInt());
        upsertQuery.bindValue(9, block.value("sortOrder").toInt());
        upsertQuery.bindValue(10, remoteUpdated);

        if (upsertQuery.exec()) {
            changedPages.insert(pageId);
        } else {
            qWarning() << "DataStore: Failed to apply block update:" << upsertQuery.lastError().text();
        }
        upsertQuery.finish();
    }

    m_db.commit();
    for (const auto& pageId : changedPages) {
        emit pageContentChanged(pageId);
    }
}

QVariantList DataStore::getBlocksForPage(const QString& pageId) {
    QVariantList blocks;
    
    if (!m_ready) return blocks;
    
    QSqlQuery query(m_db);
    query.prepare(R"(
        SELECT id, block_type, content, depth, checked, collapsed, language, heading_level, sort_order, updated_at
        FROM blocks WHERE page_id = ? ORDER BY sort_order
    )");
    query.addBindValue(pageId);
    
    if (query.exec()) {
        while (query.next()) {
            QVariantMap block;
            block["blockId"] = query.value(0).toString();
            block["blockType"] = query.value(1).toString();
            block["content"] = query.value(2).toString();
            block["depth"] = query.value(3).toInt();
            block["checked"] = query.value(4).toBool();
            block["collapsed"] = query.value(5).toBool();
            block["language"] = query.value(6).toString();
            block["headingLevel"] = query.value(7).toInt();
            block["sortOrder"] = query.value(8).toInt();
            block["updatedAt"] = query.value(9).toString();
            blocks.append(block);
        }
    }
    
    return blocks;
}

void DataStore::saveBlocksForPage(const QString& pageId, const QVariantList& blocks) {
    if (!m_ready || isFilePageId(pageId)) return;
    if (page_is_read_only(m_db, pageId)) return;
    
    m_db.transaction();
    const QString updatedAt = now_timestamp_utc();
    
    // Delete existing blocks for this page
    QSqlQuery deleteQuery(m_db);
    deleteQuery.prepare("DELETE FROM blocks WHERE page_id = ?");
    deleteQuery.addBindValue(pageId);
    deleteQuery.exec();
    
    // Insert new blocks
    QSqlQuery query(m_db);
    query.prepare(R"(
        INSERT INTO blocks (id, page_id, block_type, content, depth, checked, collapsed, language, heading_level, sort_order, updated_at)
        VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
    )");
    
    for (int i = 0; i < blocks.size(); ++i) {
        QVariantMap block = blocks[i].toMap();
        query.addBindValue(block["blockId"].toString());
        query.addBindValue(pageId);
        query.addBindValue(block["blockType"].toString());
        query.addBindValue(block["content"].toString());
        query.addBindValue(block["depth"].toInt());
        query.addBindValue(block["checked"].toBool() ? 1 : 0);
        query.addBindValue(block["collapsed"].toBool() ? 1 : 0);
        query.addBindValue(block["language"].toString());
        query.addBindValue(block["headingLevel"].toInt());
        query.addBindValue(i);
        query.addBindValue(updatedAt);
        
        if (!query.exec()) {
            qWarning() << "DataStore: Failed to save block:" << query.lastError().text();
        }
    }
    
    m_db.commit();
    emit pageContentChanged(pageId);
}

void DataStore::deleteBlocksForPage(const QString& pageId) {
    if (!m_ready || isFilePageId(pageId)) return;
    if (page_is_read_only(m_db, pageId)) return;
    
    QSqlQuery query(m_db);
    query.prepare("DELETE FROM blocks WHERE page_id = ?");
    query.addBindValue(pageId);
    
    if (!query.exec()) {
        qWarning() << "DataStore: Failed to delete blocks:" << query.lastError().text();
    }
}

QVariantList DataStore::getPairedDevices() {
    QVariantList devices;
    if (!m_ready) return devices;

    QSqlQuery query(m_db);
    query.exec(R"SQL(
        SELECT
            device_id,
            device_name,
            workspace_id,
            COALESCE(NULLIF(preferred_host, ''), host) AS display_host,
            COALESCE(NULLIF(preferred_port, 0), port) AS display_port,
            host AS last_seen_host,
            port AS last_seen_port,
            last_seen,
            paired_at
        FROM paired_devices
        ORDER BY paired_at DESC
    )SQL");

    while (query.next()) {
        QVariantMap device;
        device["deviceId"] = query.value(0).toString();
        device["deviceName"] = query.value(1).toString();
        device["workspaceName"] = query.value(2).toString();
        device["workspaceId"] = query.value(2).toString();
        device["host"] = query.value(3).toString();
        device["port"] = query.value(4).toInt();
        device["lastSeenHost"] = query.value(5).toString();
        device["lastSeenPort"] = query.value(6).toInt();
        device["lastSeen"] = query.value(7).toString();
        device["pairedAt"] = query.value(8).toString();
        devices.append(device);
    }

    return devices;
}

void DataStore::savePairedDevice(const QString& deviceId,
                                 const QString& deviceName,
                                 const QString& legacyWorkspaceName) {
    if (!m_ready) return;
    if (deviceId.isEmpty()) return;

    QSqlQuery query(m_db);

    query.prepare(R"SQL(
        INSERT INTO paired_devices (device_id, device_name, workspace_id, last_seen)
        VALUES (?, ?, ?, CURRENT_TIMESTAMP)
        ON CONFLICT(device_id) DO UPDATE SET
            device_name = excluded.device_name,
            workspace_id = COALESCE(NULLIF(excluded.workspace_id, ''), paired_devices.workspace_id),
            last_seen = excluded.last_seen;
    )SQL");
    query.addBindValue(deviceId);
    query.addBindValue(deviceName);
    // workspace_id is NOT NULL; an empty string means "keep the stored name".
    const auto legacyName = legacyWorkspaceName.trimmed();
    query.addBindValue(legacyName.isNull() ? QString::fromLatin1("") : legacyName);

    if (!query.exec()) {
        qWarning() << "DataStore: Failed to save paired device:" << query.lastError().text();
        return;
    }

    // Explicit re-pairing clears any unpair block for this device.
    removeUnpairedDevice(deviceId);

    emit pairedDevicesChanged();
}

bool is_default_device_placeholder(const QString& value) {
    return value.trimmed().compare(QStringLiteral("This Device"), Qt::CaseInsensitive) == 0; // i18n-ignore: placeholder comparison
}

QVariantList DataStore::getSharedUsers() {
    QVariantList users;
    if (!m_ready) return users;

    QSqlQuery query(m_db);
    query.exec(R"SQL(
        SELECT display_name, contact_id, device_name, share_channel_id, host, port, paired_at, updated_at
        FROM shared_users
        ORDER BY updated_at DESC, display_name COLLATE NOCASE ASC
    )SQL");

    while (query.next()) {
        QVariantMap user;
        const auto storedDisplayName = query.value(0).toString();
        const auto deviceName = query.value(2).toString();
        const auto displayName =
            is_default_device_placeholder(storedDisplayName) &&
                    !deviceName.trimmed().isEmpty() &&
                    !is_default_device_placeholder(deviceName)
                ? deviceName.trimmed()
                : storedDisplayName;
        user["displayName"] = displayName;
        user["contactId"] = query.value(1).toString();
        user["deviceName"] = deviceName;
        user["shareChannelId"] = query.value(3).toString();
        user["host"] = query.value(4).toString();
        user["port"] = query.value(5).toInt();
        user["pairedAt"] = query.value(6).toString();
        user["updatedAt"] = query.value(7).toString();
        users.append(user);
    }

    return users;
}

void DataStore::saveSharedUser(const QString& displayName,
                               const QString& deviceName) {
    if (!m_ready) return;
    const auto trimmedDisplayName = displayName.trimmed();
    if (trimmedDisplayName.isEmpty()) return;

    const auto now = now_timestamp_utc();
    QSqlQuery query(m_db);
    query.prepare(R"SQL(
        INSERT INTO shared_users (display_name, device_name, paired_at, updated_at)
        VALUES (?, ?, ?, ?)
        ON CONFLICT(display_name) DO UPDATE SET
            device_name = excluded.device_name,
            updated_at = excluded.updated_at;
    )SQL");
    query.addBindValue(trimmedDisplayName);
    query.addBindValue(deviceName.trimmed());
    query.addBindValue(now);
    query.addBindValue(now);

    if (!query.exec()) {
        qWarning() << "DataStore: Failed to save shared user:" << query.lastError().text();
        return;
    }

    emit sharedUsersChanged();
}

void DataStore::saveSharedContact(const QString& contactId,
                                  const QString& displayName,
                                  const QString& deviceName,
                                  const QString& shareChannelId,
                                  const QString& host,
                                  int port) {
    if (!m_ready) return;
    const auto id = contactId.trimmed();
    const auto dev = deviceName.trimmed();
    const auto channel = shareChannelId.trimmed();
    if (id.isEmpty() || channel.isEmpty()) return;

    auto baseName = displayName.trimmed();
    if (baseName.isEmpty() ||
        (is_default_device_placeholder(baseName) && !dev.isEmpty() && !is_default_device_placeholder(dev))) {
        baseName = !dev.isEmpty() ? dev : id.left(8);
    }

    const auto nameTakenByOther = [this, &id](const QString& candidate) {
        QSqlQuery check(m_db);
        check.prepare("SELECT 1 FROM shared_users WHERE display_name = ? AND contact_id <> ? LIMIT 1");
        check.addBindValue(candidate);
        check.addBindValue(id);
        return check.exec() && check.next();
    };

    QString name = baseName;
    if (nameTakenByOther(name)) {
        if (!dev.isEmpty() && dev.compare(baseName, Qt::CaseInsensitive) != 0) {
            const auto withDevice = QStringLiteral("%1 (%2)").arg(baseName, dev);
            if (!nameTakenByOther(withDevice)) {
                name = withDevice;
            }
        }
        if (nameTakenByOther(name)) {
            for (int suffix = 2;; ++suffix) {
                const auto candidate = QStringLiteral("%1 (%2)").arg(baseName).arg(suffix);
                if (!nameTakenByOther(candidate)) {
                    name = candidate;
                    break;
                }
            }
        }
    }

    // A null QString binds as SQL NULL; these columns are NOT NULL, so a missing name or host is ''.
    const auto notNull = [](const QString& value) { return value.isNull() ? QStringLiteral("") : value; };
    const auto boundDev = notNull(dev);
    const auto boundHost = notNull(host.trimmed());
    const int boundPort = std::max(port, 0);

    QString pairedAt;
    QSqlQuery existing(m_db);
    existing.prepare(
        "SELECT display_name, device_name, share_channel_id, host, port, paired_at "
        "FROM shared_users WHERE contact_id = ? LIMIT 1");
    existing.addBindValue(id);
    if (existing.exec() && existing.next()) {
        const auto existingName = existing.value(0).toString();
        const auto existingDev = existing.value(1).toString();
        const auto existingChannel = existing.value(2).toString();
        const auto existingHost = existing.value(3).toString();
        const int existingPort = existing.value(4).toInt();
        pairedAt = existing.value(5).toString();
        if (existingName == name && existingDev == boundDev && existingChannel == channel &&
            existingHost == boundHost && existingPort == boundPort) {
            return;
        }
    }
    existing.finish();

    QSqlQuery removeDuplicate(m_db);
    removeDuplicate.prepare("DELETE FROM shared_users WHERE contact_id = ? AND display_name <> ?");
    removeDuplicate.addBindValue(id);
    removeDuplicate.addBindValue(name);
    removeDuplicate.exec();

    const auto now = now_timestamp_utc();
    const auto effectivePairedAt = pairedAt.trimmed().isEmpty() ? now : pairedAt;
    QSqlQuery query(m_db);
    query.prepare(R"SQL(
        INSERT INTO shared_users (
            display_name, contact_id, device_name, share_channel_id, host, port, paired_at, updated_at
        ) VALUES (?, ?, ?, ?, ?, ?, ?, ?)
        ON CONFLICT(display_name) DO UPDATE SET
            contact_id = excluded.contact_id,
            device_name = excluded.device_name,
            share_channel_id = excluded.share_channel_id,
            host = excluded.host,
            port = excluded.port,
            updated_at = excluded.updated_at
    )SQL");
    query.addBindValue(name);
    query.addBindValue(id);
    query.addBindValue(boundDev);
    query.addBindValue(channel);
    query.addBindValue(boundHost);
    query.addBindValue(boundPort);
    query.addBindValue(effectivePairedAt);
    query.addBindValue(now);
    if (!query.exec()) {
        qWarning() << "DataStore: Failed to save shared contact:" << query.lastError().text();
        return;
    }
    emit sharedUsersChanged();
}

void DataStore::removeSharedContact(const QString& contactId) {
    if (!m_ready) return;
    const auto id = contactId.trimmed();
    if (id.isEmpty()) return;

    QStringList revokedIncomingPageIds;
    QSqlQuery incomingPages(m_db);
    incomingPages.prepare(
        "SELECT page_id FROM incoming_page_shares "
        "WHERE owner_contact_id = ? AND state = 'active'");
    incomingPages.addBindValue(id);
    if (incomingPages.exec()) {
        while (incomingPages.next()) {
            revokedIncomingPageIds.append(incomingPages.value(0).toString());
        }
    }

    QSet<QString> revokedOutgoingPageIds;
    QSqlQuery outgoingPages(m_db);
    outgoingPages.prepare(R"SQL(
        SELECT page_id FROM page_share_grants WHERE contact_id = ?
        UNION
        SELECT p.id
        FROM pages p
        JOIN notebook_share_grants g ON g.notebook_id = p.notebook_id
        WHERE g.contact_id = ?
    )SQL");
    outgoingPages.addBindValue(id);
    outgoingPages.addBindValue(id);
    if (outgoingPages.exec()) {
        while (outgoingPages.next()) {
            revokedOutgoingPageIds.insert(outgoingPages.value(0).toString());
        }
    }

    if (!m_db.transaction()) return;
    const auto execute = [this, &id](const QString& sql) {
        QSqlQuery query(m_db);
        query.prepare(sql);
        query.addBindValue(id);
        return query.exec();
    };
    const auto now = now_timestamp_utc();
    QSqlQuery queueRevocation(m_db);
    queueRevocation.prepare(R"SQL(
        INSERT INTO pending_share_revocations (contact_id, source_page_id, created_at)
        VALUES (?, ?, ?)
        ON CONFLICT(contact_id, source_page_id) DO NOTHING
    )SQL");
    bool queuedAll = true;
    for (const auto& pageId : revokedOutgoingPageIds) {
        queueRevocation.bindValue(0, id);
        queueRevocation.bindValue(1, pageId);
        queueRevocation.bindValue(2, now);
        queuedAll = queueRevocation.exec() && queuedAll;
        queueRevocation.finish();
    }

    QSqlQuery revokeIncoming(m_db);
    revokeIncoming.prepare(
        "UPDATE incoming_page_shares SET state = 'revoked', updated_at = ? "
        "WHERE owner_contact_id = ? AND state = 'active'");
    revokeIncoming.addBindValue(now);
    revokeIncoming.addBindValue(id);

    if (!queuedAll ||
        !execute(QStringLiteral("DELETE FROM page_share_grants WHERE contact_id = ?")) ||
        !execute(QStringLiteral("DELETE FROM notebook_share_grants WHERE contact_id = ?")) ||
        !revokeIncoming.exec() ||
        !m_db.commit()) {
        m_db.rollback();
        return;
    }

    qInfo() << "SHARE: removing shared contact"
            << "contact_id=" << id
            << "outgoing_revocations=" << revokedOutgoingPageIds.size()
            << "incoming_revocations=" << revokedIncomingPageIds.size();
    for (const auto& pageId : revokedIncomingPageIds) {
        emit pageShareStateChanged(pageId);
        emit incomingSharedPageRevoked(pageId);
    }
    emit pagesChanged();

    // ShareContactService handles this synchronously while the contact and
    // its channel are still available.
    emit sharedContactRevocationReady(id);

    if (!execute(QStringLiteral("DELETE FROM shared_users WHERE contact_id = ?"))) {
        qWarning() << "SHARE: failed to remove shared contact" << "contact_id=" << id;
        return;
    }
    execute(QStringLiteral("DELETE FROM shared_user_profiles WHERE contact_id = ?"));
    emit sharedUsersChanged();
}

void DataStore::applySharedUserProfile(const QString& contactId, const QVariantMap& profile) {
    const auto id = contactId.trimmed();
    if (!m_ready || id.isEmpty()) return;
    const auto color = user_profile::sanitized_profile_color(profile.value(QStringLiteral("color")).toString());

    QString storedColor;
    QString storedAvatar;
    bool hasStored = false;
    QSqlQuery existing(m_db);
    existing.prepare(QStringLiteral("SELECT color, avatar FROM shared_user_profiles WHERE contact_id = ?"));
    existing.addBindValue(id);
    if (existing.exec() && existing.next()) {
        hasStored = true;
        storedColor = existing.value(0).toString();
        storedAvatar = existing.value(1).toString();
    }
    existing.finish();

    // Senders include the picture only when it changed; otherwise just its hash. An empty hash
    // means the picture was removed, and an unknown hash keeps the last picture until it arrives.
    QString avatar;
    if (profile.contains(QStringLiteral("avatar"))) {
        avatar = user_profile::sanitized_avatar_data_url(profile.value(QStringLiteral("avatar")).toString());
    } else if (!profile.value(QStringLiteral("avatarHash")).toString().isEmpty()) {
        avatar = storedAvatar;
    }

    if (hasStored && storedColor == color && storedAvatar == avatar) return;

    QSqlQuery query(m_db);
    query.prepare(R"SQL(
        INSERT INTO shared_user_profiles (contact_id, color, avatar, updated_at)
        VALUES (?, ?, ?, ?)
        ON CONFLICT(contact_id) DO UPDATE SET
            color = excluded.color,
            avatar = excluded.avatar,
            updated_at = excluded.updated_at
    )SQL");
    // Sanitizers return null strings for rejected input; bind empty text, not SQL NULL.
    query.addBindValue(id);
    query.addBindValue(color.isNull() ? QStringLiteral("") : color);
    query.addBindValue(avatar.isNull() ? QStringLiteral("") : avatar);
    query.addBindValue(now_timestamp_utc());
    if (!query.exec()) {
        qWarning() << "SHARE: failed to save shared user profile" << "contact_id=" << id
                   << "error=" << query.lastError().text();
        return;
    }
    emit sharedUsersChanged();
}

QVariantMap DataStore::sharedUserProfile(const QString& contactId) const {
    const auto id = contactId.trimmed();
    QString color;
    QString avatar;
    if (m_ready && !id.isEmpty()) {
        QSqlQuery query(m_db);
        query.prepare(QStringLiteral("SELECT color, avatar FROM shared_user_profiles WHERE contact_id = ?"));
        query.addBindValue(id);
        if (query.exec() && query.next()) {
            color = query.value(0).toString();
            avatar = query.value(1).toString();
        }
    }
    return {
        {QStringLiteral("color"), color.isEmpty() ? user_profile::fallback_profile_color(id) : color},
        {QStringLiteral("avatar"), avatar},
    };
}

void DataStore::setPageShareAccess(const QString& pageId,
                                   const QString& contactId,
                                   const QString& accessMode,
                                   bool includeChildPages) {
    if (!m_ready || pageId.trimmed().isEmpty() || contactId.trimmed().isEmpty()) return;
    const auto mode = accessMode.trimmed().toLower() == QStringLiteral("edit")
        ? QStringLiteral("edit")
        : QStringLiteral("view");

    QStringList pageIds{pageId.trimmed()};
    if (includeChildPages) {
        QSqlQuery descendants(m_db);
        descendants.prepare(R"SQL(
            WITH RECURSIVE subtree(id) AS (
                SELECT id FROM pages WHERE parent_id = ?
                UNION
                SELECT p.id FROM pages p JOIN subtree s ON p.parent_id = s.id
            )
            SELECT id FROM subtree
        )SQL");
        descendants.addBindValue(pageId.trimmed());
        if (descendants.exec()) {
            while (descendants.next()) pageIds.append(descendants.value(0).toString());
        }
    }

    QSqlQuery query(m_db);
    query.prepare(R"SQL(
        INSERT INTO page_share_grants (page_id, contact_id, access_mode, updated_at)
        VALUES (?, ?, ?, ?)
        ON CONFLICT(page_id, contact_id) DO UPDATE SET
            access_mode = excluded.access_mode,
            updated_at = excluded.updated_at
    )SQL");
    QSqlQuery clearRevocation(m_db);
    clearRevocation.prepare(
        "DELETE FROM pending_share_revocations WHERE contact_id = ? AND source_page_id = ?");
    const auto now = now_timestamp_utc();
    for (const auto& id : std::as_const(pageIds)) {
        query.bindValue(0, id);
        query.bindValue(1, contactId.trimmed());
        query.bindValue(2, mode);
        query.bindValue(3, now);
        if (!query.exec()) {
            qWarning() << "DataStore: Failed to save page share grant:" << query.lastError().text();
            return;
        }
        clearRevocation.bindValue(0, contactId.trimmed());
        clearRevocation.bindValue(1, id);
        clearRevocation.exec();
    }
    emit pagesChanged();
}

void DataStore::setNotebookShareAccess(const QString& notebookId,
                                       const QString& contactId,
                                       const QString& accessMode) {
    if (!m_ready || notebookId.trimmed().isEmpty() || contactId.trimmed().isEmpty()) return;
    const auto mode = accessMode.trimmed().toLower() == QStringLiteral("edit")
        ? QStringLiteral("edit")
        : QStringLiteral("view");
    QSqlQuery query(m_db);
    query.prepare(R"SQL(
        INSERT INTO notebook_share_grants (notebook_id, contact_id, access_mode, updated_at)
        VALUES (?, ?, ?, ?)
        ON CONFLICT(notebook_id, contact_id) DO UPDATE SET
            access_mode = excluded.access_mode,
            updated_at = excluded.updated_at
    )SQL");
    query.addBindValue(notebookId.trimmed());
    query.addBindValue(contactId.trimmed());
    query.addBindValue(mode);
    query.addBindValue(now_timestamp_utc());
    if (!query.exec()) {
        qWarning() << "DataStore: Failed to save notebook share grant:" << query.lastError().text();
        return;
    }
    QSqlQuery clearRevocations(m_db);
    clearRevocations.prepare(R"SQL(
        DELETE FROM pending_share_revocations
        WHERE contact_id = ?
          AND source_page_id IN (SELECT id FROM pages WHERE notebook_id = ?)
    )SQL");
    clearRevocations.addBindValue(contactId.trimmed());
    clearRevocations.addBindValue(notebookId.trimmed());
    clearRevocations.exec();
    emit pagesChanged();
}

QVariantList DataStore::getOutgoingShareGrants() {
    QVariantList grants;
    if (!m_ready) return grants;

    QSqlQuery query(m_db);
    if (!query.exec(R"SQL(
        SELECT 'page', g.page_id, g.contact_id,
               COALESCE(NULLIF(CASE WHEN lower(u.display_name) = 'this device' THEN '' ELSE u.display_name END, ''),
                        NULLIF(u.device_name, ''), g.contact_id),
               g.access_mode
        FROM page_share_grants g
        JOIN pages p ON p.id = g.page_id
        LEFT JOIN shared_users u ON u.contact_id = g.contact_id
        UNION ALL
        SELECT 'notebook', g.notebook_id, g.contact_id,
               COALESCE(NULLIF(CASE WHEN lower(u.display_name) = 'this device' THEN '' ELSE u.display_name END, ''),
                        NULLIF(u.device_name, ''), g.contact_id),
               g.access_mode
        FROM notebook_share_grants g
        JOIN notebooks n ON n.id = g.notebook_id
        LEFT JOIN shared_users u ON u.contact_id = g.contact_id
    )SQL")) {
        qWarning() << "DataStore: Failed to list outgoing share grants:" << query.lastError().text();
        return grants;
    }
    while (query.next()) {
        grants.append(QVariantMap{
            {QStringLiteral("kind"), query.value(0).toString()},
            {QStringLiteral("id"), query.value(1).toString()},
            {QStringLiteral("contactId"), query.value(2).toString()},
            {QStringLiteral("displayName"), query.value(3).toString()},
            {QStringLiteral("accessMode"), query.value(4).toString()},
        });
    }
    return grants;
}

QVariantList DataStore::getPageShareGrants(const QString& pageId) {
    QVariantList grants;
    if (!m_ready || pageId.trimmed().isEmpty()) return grants;

    QSqlQuery query(m_db);
    query.prepare(R"SQL(
        SELECT g.contact_id,
               COALESCE(NULLIF(CASE WHEN lower(u.display_name) = 'this device' THEN '' ELSE u.display_name END, ''),
                        NULLIF(u.device_name, ''), g.contact_id),
               COALESCE(u.device_name, ''),
               g.access_mode
        FROM page_share_grants g
        LEFT JOIN shared_users u ON u.contact_id = g.contact_id
        WHERE g.page_id = ?
        ORDER BY 2 COLLATE NOCASE, g.contact_id
    )SQL");
    query.addBindValue(pageId.trimmed());
    if (!query.exec()) return grants;
    while (query.next()) {
        grants.append(QVariantMap{
            {QStringLiteral("contactId"), query.value(0).toString()},
            {QStringLiteral("displayName"), query.value(1).toString()},
            {QStringLiteral("deviceName"), query.value(2).toString()},
            {QStringLiteral("accessMode"), query.value(3).toString()},
        });
    }
    return grants;
}

QVariantList DataStore::getNotebookShareGrants(const QString& notebookId) {
    QVariantList grants;
    if (!m_ready || notebookId.trimmed().isEmpty()) return grants;

    QSqlQuery query(m_db);
    query.prepare(R"SQL(
        SELECT g.contact_id,
               COALESCE(NULLIF(CASE WHEN lower(u.display_name) = 'this device' THEN '' ELSE u.display_name END, ''),
                        NULLIF(u.device_name, ''), g.contact_id),
               COALESCE(u.device_name, ''),
               g.access_mode
        FROM notebook_share_grants g
        LEFT JOIN shared_users u ON u.contact_id = g.contact_id
        WHERE g.notebook_id = ?
        ORDER BY 2 COLLATE NOCASE, g.contact_id
    )SQL");
    query.addBindValue(notebookId.trimmed());
    if (!query.exec()) return grants;
    while (query.next()) {
        grants.append(QVariantMap{
            {QStringLiteral("contactId"), query.value(0).toString()},
            {QStringLiteral("displayName"), query.value(1).toString()},
            {QStringLiteral("deviceName"), query.value(2).toString()},
            {QStringLiteral("accessMode"), query.value(3).toString()},
        });
    }
    return grants;
}

void DataStore::revokePageShareAccess(const QString& pageId, const QString& contactId) {
    if (!m_ready || pageId.trimmed().isEmpty() || contactId.trimmed().isEmpty()) return;
    QSqlQuery removeGrant(m_db);
    removeGrant.prepare("DELETE FROM page_share_grants WHERE page_id = ? AND contact_id = ?");
    removeGrant.addBindValue(pageId.trimmed());
    removeGrant.addBindValue(contactId.trimmed());
    if (!removeGrant.exec()) return;

    QSqlQuery inheritedGrant(m_db);
    inheritedGrant.prepare(R"SQL(
        SELECT 1
        FROM pages p
        JOIN notebook_share_grants g ON g.notebook_id = p.notebook_id
        WHERE p.id = ? AND g.contact_id = ?
        LIMIT 1
    )SQL");
    inheritedGrant.addBindValue(pageId.trimmed());
    inheritedGrant.addBindValue(contactId.trimmed());
    if (inheritedGrant.exec() && inheritedGrant.next()) {
        emit pagesChanged();
        return;
    }

    QSqlQuery queue(m_db);
    queue.prepare(R"SQL(
        INSERT INTO pending_share_revocations (contact_id, source_page_id, created_at)
        VALUES (?, ?, ?)
        ON CONFLICT(contact_id, source_page_id) DO NOTHING
    )SQL");
    queue.addBindValue(contactId.trimmed());
    queue.addBindValue(pageId.trimmed());
    queue.addBindValue(now_timestamp_utc());
    if (!queue.exec()) return;
    qInfo() << "SHARE: queued page revocation"
            << "contact_id=" << contactId.trimmed()
            << "source_page_id=" << pageId.trimmed();
    emit pagesChanged();
}

void DataStore::revokeNotebookShareAccess(const QString& notebookId,
                                          const QString& contactId) {
    if (!m_ready || notebookId.trimmed().isEmpty() || contactId.trimmed().isEmpty()) return;

    QSqlQuery removeGrant(m_db);
    removeGrant.prepare(
        "DELETE FROM notebook_share_grants WHERE notebook_id = ? AND contact_id = ?");
    removeGrant.addBindValue(notebookId.trimmed());
    removeGrant.addBindValue(contactId.trimmed());
    if (!removeGrant.exec()) return;

    QSqlQuery pages(m_db);
    pages.prepare(R"SQL(
        SELECT p.id
        FROM pages p
        LEFT JOIN page_share_grants g
          ON g.page_id = p.id AND g.contact_id = ?
        WHERE p.notebook_id = ? AND g.page_id IS NULL
    )SQL");
    pages.addBindValue(contactId.trimmed());
    pages.addBindValue(notebookId.trimmed());
    if (!pages.exec()) return;

    QStringList revokedPageIds;
    while (pages.next()) revokedPageIds.append(pages.value(0).toString());

    QSqlQuery queue(m_db);
    queue.prepare(R"SQL(
        INSERT INTO pending_share_revocations (contact_id, source_page_id, created_at)
        VALUES (?, ?, ?)
        ON CONFLICT(contact_id, source_page_id) DO NOTHING
    )SQL");
    for (const auto& pageId : revokedPageIds) {
        queue.bindValue(0, contactId.trimmed());
        queue.bindValue(1, pageId);
        queue.bindValue(2, now_timestamp_utc());
        queue.exec();
        queue.finish();
    }
    qInfo() << "SHARE: queued notebook revocation"
            << "contact_id=" << contactId.trimmed()
            << "notebook_id=" << notebookId.trimmed()
            << "page_count=" << revokedPageIds.size();
    emit pagesChanged();
}

QVariantList DataStore::getPendingShareRevocations(const QString& contactId) {
    QVariantList ids;
    if (!m_ready || contactId.trimmed().isEmpty()) return ids;
    QSqlQuery query(m_db);
    query.prepare("SELECT source_page_id FROM pending_share_revocations WHERE contact_id = ? ORDER BY created_at");
    query.addBindValue(contactId.trimmed());
    if (!query.exec()) return ids;
    while (query.next()) ids.append(query.value(0).toString());
    return ids;
}

void DataStore::freezeIncomingSharedPages(const QString& contactId,
                                          const QVariantList& sourcePageIds) {
    if (!m_ready || contactId.trimmed().isEmpty()) return;
    QSqlQuery query(m_db);
    query.prepare(R"SQL(
        UPDATE incoming_page_shares
        SET state = 'frozen', updated_at = ?
        WHERE owner_contact_id = ? AND source_page_id = ? AND state = 'active'
    )SQL");
    for (const auto& entry : sourcePageIds) {
        const auto sourcePageId = entry.toString().trimmed();
        if (sourcePageId.isEmpty()) continue;
        query.bindValue(0, now_timestamp_utc());
        query.bindValue(1, contactId.trimmed());
        query.bindValue(2, sourcePageId);
        if (!query.exec() || query.numRowsAffected() <= 0) continue;
        QSqlQuery localPage(m_db);
        localPage.prepare("SELECT page_id FROM incoming_page_shares WHERE owner_contact_id = ? AND source_page_id = ?");
        localPage.addBindValue(contactId.trimmed());
        localPage.addBindValue(sourcePageId);
        if (localPage.exec() && localPage.next()) emit pageShareStateChanged(localPage.value(0).toString());
    }
    emit pagesChanged();
}

void DataStore::revokeIncomingSharedPages(const QString& contactId,
                                          const QVariantList& sourcePageIds) {
    const auto ownerContactId = contactId.trimmed();
    if (!m_ready || ownerContactId.isEmpty()) return;

    QSqlQuery localPage(m_db);
    localPage.prepare(R"SQL(
        SELECT page_id
        FROM incoming_page_shares
        WHERE owner_contact_id = ? AND source_page_id = ? AND state = 'active'
    )SQL");
    QSqlQuery revoke(m_db);
    revoke.prepare(R"SQL(
        UPDATE incoming_page_shares
        SET state = 'revoked', updated_at = ?
        WHERE owner_contact_id = ? AND source_page_id = ? AND state = 'active'
    )SQL");

    for (const auto& entry : sourcePageIds) {
        const auto sourcePageId = entry.toString().trimmed();
        if (sourcePageId.isEmpty()) continue;

        localPage.bindValue(0, ownerContactId);
        localPage.bindValue(1, sourcePageId);
        if (!localPage.exec() || !localPage.next()) {
            qInfo() << "SHARE: ignored incoming page revocation without active mapping"
                    << "contact_id=" << ownerContactId
                    << "source_page_id=" << sourcePageId;
            localPage.finish();
            continue;
        }
        const auto localPageId = localPage.value(0).toString();
        localPage.finish();

        revoke.bindValue(0, now_timestamp_utc());
        revoke.bindValue(1, ownerContactId);
        revoke.bindValue(2, sourcePageId);
        if (!revoke.exec() || revoke.numRowsAffected() <= 0) {
            qWarning() << "SHARE: failed to apply incoming page revocation"
                       << "contact_id=" << ownerContactId
                       << "source_page_id=" << sourcePageId
                       << "rows_affected=" << revoke.numRowsAffected()
                       << "error=" << revoke.lastError().text();
            revoke.finish();
            continue;
        }
        revoke.finish();

        qInfo() << "SHARE: applied incoming page revocation"
                << "contact_id=" << ownerContactId
                << "source_page_id=" << sourcePageId
                << "local_page_id=" << localPageId;
        emit pageShareStateChanged(localPageId);
        emit incomingSharedPageRevoked(localPageId);
    }
    emit pagesChanged();
}

QVariantList DataStore::getSharePagesForContact(const QString& contactId) {
    QVariantList pages;
    if (!m_ready || contactId.trimmed().isEmpty()) return pages;

    QSet<QString> explicitlySharedNotebookIds;
    QSqlQuery sharedNotebooks(m_db);
    sharedNotebooks.prepare(
        "SELECT notebook_id FROM notebook_share_grants WHERE contact_id = ?");
    sharedNotebooks.addBindValue(contactId.trimmed());
    if (sharedNotebooks.exec()) {
        while (sharedNotebooks.next()) {
            explicitlySharedNotebookIds.insert(sharedNotebooks.value(0).toString());
        }
    }

    const auto buildSharePayload = [this](const QVariantMap& page,
                                          const QString& sourcePageId,
                                          const QString& accessMode,
                                          bool includeNotebookMetadata,
                                          bool collaboratorEdit) {
        auto payload = page;
        const bool incomingShare = page.value(QStringLiteral("isIncomingSharedPage")).toBool();
        auto sourceNotebookId = incomingShare
            ? page.value(QStringLiteral("shareSourceNotebookId")).toString()
            : page.value(QStringLiteral("notebookId")).toString();
        auto sourceNotebookName = incomingShare
            ? page.value(QStringLiteral("shareSourceNotebookName")).toString()
            : QString{};
        if (!includeNotebookMetadata) {
            sourceNotebookId.clear();
            sourceNotebookName.clear();
            payload[QStringLiteral("notebookId")] = QString{};
        } else if (sourceNotebookName.isEmpty() && !sourceNotebookId.isEmpty()) {
            sourceNotebookName = getNotebook(sourceNotebookId).value(QStringLiteral("name")).toString();
        }

        payload[QStringLiteral("sourcePageId")] = sourcePageId;
        payload[QStringLiteral("sharePayloadKind")] = collaboratorEdit
            ? QStringLiteral("collaboratorEdit")
            : QStringLiteral("ownerShare");
        payload[QStringLiteral("shareAccessMode")] = accessMode;
        payload[QStringLiteral("shareOwnerName")] = currentUserName();
        payload[QStringLiteral("shareSourceNotebookId")] = sourceNotebookId;
        payload[QStringLiteral("shareSourceNotebookName")] = sourceNotebookName;
        payload[QStringLiteral("shareSourceParentPageId")] = incomingShare
            ? page.value(QStringLiteral("shareSourceParentPageId")).toString()
            : page.value(QStringLiteral("parentId")).toString();
        return payload;
    };

    QSet<QString> emittedPageIds;
    QSqlQuery grants(m_db);
    grants.prepare("SELECT page_id, access_mode FROM page_share_grants WHERE contact_id = ?");
    grants.addBindValue(contactId.trimmed());
    if (grants.exec()) {
        while (grants.next()) {
            const auto pageId = grants.value(0).toString();
            const auto page = getPage(pageId);
            if (page.isEmpty()) continue;
            pages.append(buildSharePayload(
                page,
                pageId,
                grants.value(1).toString(),
                explicitlySharedNotebookIds.contains(
                    page.value(QStringLiteral("notebookId")).toString()),
                false));
            emittedPageIds.insert(pageId);
        }
    }

    QSqlQuery editableIncoming(m_db);
    editableIncoming.prepare(R"SQL(
        SELECT page_id, source_page_id
        FROM incoming_page_shares
        WHERE owner_contact_id = ? AND state = 'active' AND access_mode = 'edit'
    )SQL");
    editableIncoming.addBindValue(contactId.trimmed());
    if (editableIncoming.exec()) {
        while (editableIncoming.next()) {
            const auto localPageId = editableIncoming.value(0).toString();
            if (emittedPageIds.contains(localPageId)) continue;
            const auto page = getPage(localPageId);
            if (page.isEmpty()) continue;
            pages.append(buildSharePayload(page,
                                           editableIncoming.value(1).toString(),
                                           QStringLiteral("edit"),
                                           false,
                                           true));
        }
    }

    QSqlQuery notebookGrants(m_db);
    notebookGrants.prepare(R"SQL(
        SELECT p.id, g.access_mode
        FROM pages p
        JOIN notebook_share_grants g ON g.notebook_id = p.notebook_id
        WHERE g.contact_id = ?
    )SQL");
    notebookGrants.addBindValue(contactId.trimmed());
    if (notebookGrants.exec()) {
        while (notebookGrants.next()) {
            const auto pageId = notebookGrants.value(0).toString();
            if (emittedPageIds.contains(pageId)) continue;
            const auto page = getPage(pageId);
            if (page.isEmpty()) continue;
            pages.append(buildSharePayload(
                page, pageId, notebookGrants.value(1).toString(), true, false));
        }
    }
    return pages;
}

void DataStore::applyIncomingSharedPages(const QString& contactId,
                                         const QVariantList& pages) {
    if (!m_ready || contactId.trimmed().isEmpty() || pages.isEmpty()) return;
    // Parents first, so shared child pages can nest under an already-mirrored parent.
    auto ordered = pages;
    std::stable_sort(ordered.begin(), ordered.end(), [](const QVariant& a, const QVariant& b) {
        return a.toMap().value(QStringLiteral("depth")).toInt()
            < b.toMap().value(QStringLiteral("depth")).toInt();
    });
    for (const auto& entry : std::as_const(ordered)) {
        auto incoming = entry.toMap();
        const auto sourcePageId = incoming.value(QStringLiteral("sourcePageId")).toString().trimmed();
        if (sourcePageId.isEmpty()) continue;
        const auto payloadKind =
            incoming.value(QStringLiteral("sharePayloadKind")).toString().trimmed();
        const auto existingSourcePage = getPage(sourcePageId);
        const bool collaboratorEdit = payloadKind == QStringLiteral("collaboratorEdit")
            || (payloadKind.isEmpty() && !existingSourcePage.isEmpty()
                && !existingSourcePage.value(
                    QStringLiteral("isIncomingSharedPage")).toBool());
        const auto nonNull = [](QString value) {
            return value.isNull() ? QStringLiteral("") : value;
        };
        const auto ownerName = nonNull(incoming.value(QStringLiteral("shareOwnerName")).toString().trimmed().isEmpty()
            ? incoming.value(QStringLiteral("createdBy")).toString().trimmed()
            : incoming.value(QStringLiteral("shareOwnerName")).toString().trimmed());
        const auto sourceNotebookId = nonNull(incoming.value(QStringLiteral("shareSourceNotebookId")).toString().trimmed());
        const auto sourceNotebookName = nonNull(incoming.value(QStringLiteral("shareSourceNotebookName")).toString().trimmed());
        const auto sourceParentPageId = nonNull(incoming.value(QStringLiteral("shareSourceParentPageId")).toString().trimmed());

        QString localPageId;
        QString state;
        bool incomingMirror = false;
        bool existingMirror = false;
        QString newMirrorUpdatedAt;

        if (collaboratorEdit) {
            QSqlQuery editGrant(m_db);
            editGrant.prepare(R"SQL(
                SELECT COALESCE(pg.access_mode, ng.access_mode)
                FROM pages p
                LEFT JOIN page_share_grants pg
                  ON pg.page_id = p.id AND pg.contact_id = ?
                LEFT JOIN notebook_share_grants ng
                  ON ng.notebook_id = p.notebook_id AND ng.contact_id = ?
                WHERE p.id = ?
                  AND COALESCE(pg.access_mode, ng.access_mode) = 'edit'
                LIMIT 1
            )SQL");
            editGrant.addBindValue(contactId.trimmed());
            editGrant.addBindValue(contactId.trimmed());
            editGrant.addBindValue(sourcePageId);
            if (!editGrant.exec() || !editGrant.next()) {
                qInfo() << "SHARE: ignored collaborator edit without active grant"
                        << "contact_id=" << contactId.trimmed()
                        << "source_page_id=" << sourcePageId
                        << "payload_kind=" << payloadKind;
                continue;
            }
            localPageId = sourcePageId;
            incoming[QStringLiteral("notebookId")] =
                nonNull(existingSourcePage.value(QStringLiteral("notebookId")).toString());
            incoming[QStringLiteral("parentId")] =
                nonNull(existingSourcePage.value(QStringLiteral("parentId")).toString());
            incoming[QStringLiteral("depth")] =
                existingSourcePage.value(QStringLiteral("depth"));
            incoming[QStringLiteral("sortOrder")] =
                existingSourcePage.value(QStringLiteral("sortOrder"));
            incoming[QStringLiteral("createdAt")] =
                existingSourcePage.value(QStringLiteral("createdAt"));
            incoming[QStringLiteral("createdBy")] =
                existingSourcePage.value(QStringLiteral("createdBy"));
            qInfo() << "SHARE: applying collaborator edit"
                    << "contact_id=" << contactId.trimmed()
                    << "source_page_id=" << sourcePageId;
        }

        QSqlQuery mapping(m_db);
        mapping.prepare(R"SQL(
            SELECT page_id, state FROM incoming_page_shares
            WHERE source_page_id = ? AND owner_contact_id = ?
        )SQL");
        mapping.addBindValue(sourcePageId);
        mapping.addBindValue(contactId.trimmed());
        if (collaboratorEdit) {
            // The active edit grant above targets the owner's existing page.
        } else if (mapping.exec() && mapping.next()) {
            localPageId = mapping.value(0).toString();
            state = mapping.value(1).toString();
            if (state == QStringLiteral("frozen")) continue;
            // A mirror the user moved to Trash stays there; restoring it resumes updates.
            if (trashedPageIds().contains(localPageId)) continue;
            const auto reactivating = state == QStringLiteral("revoked");
            incomingMirror = true;
            existingMirror = true;
            QSqlQuery updateMapping(m_db);
            updateMapping.prepare(R"SQL(
                UPDATE incoming_page_shares
                SET owner_name = ?, source_notebook_id = ?, source_notebook_name = ?,
                    source_parent_page_id = ?, access_mode = ?, state = 'active', updated_at = ?
                WHERE page_id = ?
            )SQL");
            updateMapping.addBindValue(ownerName);
            updateMapping.addBindValue(sourceNotebookId);
            updateMapping.addBindValue(sourceNotebookName);
            updateMapping.addBindValue(sourceParentPageId);
            updateMapping.addBindValue(
                incoming.value(QStringLiteral("shareAccessMode")).toString()
                        == QStringLiteral("edit")
                    ? QStringLiteral("edit")
                    : QStringLiteral("view"));
            updateMapping.addBindValue(now_timestamp_utc());
            updateMapping.addBindValue(localPageId);
            updateMapping.exec();
            if (reactivating) {
                qInfo() << "SHARE: reactivated incoming shared page"
                        << "contact_id=" << contactId.trimmed()
                        << "source_page_id=" << sourcePageId
                        << "local_page_id=" << localPageId;
            }
        } else {
            localPageId = createPage(incoming.value(QStringLiteral("title")).toString(),
                                     QString(), QString(), 0, 0);
            if (localPageId.isEmpty()) continue;
            incomingMirror = true;
            newMirrorUpdatedAt = getPage(localPageId).value(QStringLiteral("updatedAt")).toString();
            QSqlQuery insertMapping(m_db);
            insertMapping.prepare(R"SQL(
                INSERT INTO incoming_page_shares (
                    page_id, source_page_id, owner_contact_id, owner_name,
                    source_notebook_id, source_notebook_name, source_parent_page_id, access_mode,
                    state, received_at, updated_at
                ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, 'active', ?, ?)
            )SQL");
            const auto now = now_timestamp_utc();
            insertMapping.addBindValue(localPageId);
            insertMapping.addBindValue(sourcePageId);
            insertMapping.addBindValue(contactId.trimmed());
            insertMapping.addBindValue(ownerName);
            insertMapping.addBindValue(sourceNotebookId);
            insertMapping.addBindValue(sourceNotebookName);
            insertMapping.addBindValue(sourceParentPageId);
            insertMapping.addBindValue(incoming.value(QStringLiteral("shareAccessMode")).toString() == QStringLiteral("edit")
                ? QStringLiteral("edit") : QStringLiteral("view"));
            insertMapping.addBindValue(now);
            insertMapping.addBindValue(now);
            if (!insertMapping.exec()) {
                qWarning() << "DataStore: Failed to save incoming share mapping:"
                           << insertMapping.lastError().text();
                continue;
            }
        }

        incoming["pageId"] = localPageId;
        if (incomingMirror) {
            // The owner's tree position is meaningless here; keep where the mirror sits locally.
            const auto localMirror = existingMirror ? getPage(localPageId) : QVariantMap();
            if (!localMirror.isEmpty()) {
                incoming["parentId"] = localMirror.value(QStringLiteral("parentId"));
                incoming["notebookId"] = localMirror.value(QStringLiteral("notebookId"));
                incoming["depth"] = localMirror.value(QStringLiteral("depth"));
                incoming["sortOrder"] = localMirror.value(QStringLiteral("sortOrder"));
            } else {
                const auto parentMirror = sourceParentPageId.isEmpty()
                    ? QVariantMap()
                    : activeIncomingMirror(contactId.trimmed(), sourceParentPageId);
                if (!parentMirror.isEmpty()) {
                    incoming["parentId"] = parentMirror.value(QStringLiteral("pageId"));
                    incoming["notebookId"] = parentMirror.value(QStringLiteral("notebookId"));
                    incoming["depth"] = parentMirror.value(QStringLiteral("depth")).toInt() + 1;
                } else {
                    incoming["parentId"] = QString();
                    incoming["notebookId"] = ensureDefaultNotebook();
                    incoming["depth"] = 0;
                }
                incoming["sortOrder"] = 0;
            }
            const auto remoteTime = parse_timestamp(normalize_timestamp(incoming.value(QStringLiteral("updatedAt"))));
            const auto mirrorTime = parse_timestamp(newMirrorUpdatedAt);
            if (!newMirrorUpdatedAt.isEmpty() &&
                (!remoteTime.isValid() || (mirrorTime.isValid() && remoteTime <= mirrorTime))) {
                incoming["updatedAt"] = timestamp_after(newMirrorUpdatedAt);
            }
        }
        applyPageUpdates(QVariantList{incoming});
        emit pageShareStateChanged(localPageId);
    }
}

QVariantMap DataStore::pageShareState(const QString& pageId) const {
    QVariantMap state;
    // Built-in pages are reported here too, so every page row and getPage() carry isReadOnly.
    const bool builtIn = is_built_in_page(pageId);
    state["isBuiltIn"] = builtIn;
    state["isIncomingSharedPage"] = false;
    state["isReadOnly"] = builtIn;
    state["shareState"] = QStringLiteral("local");
    state["shareAccessMode"] = QString();
    state["shareOwnerContactId"] = QString();
    state["shareOwnerName"] = QString();
    state["sourcePageId"] = QString();
    state["shareSourceNotebookId"] = QString();
    state["shareSourceNotebookName"] = QString();
    state["shareSourceParentPageId"] = QString();
    if (!m_ready || pageId.isEmpty()) return state;

    QSqlQuery query(m_db);
    query.prepare(R"SQL(
        SELECT source_page_id, owner_contact_id, owner_name,
               source_notebook_id, source_notebook_name, source_parent_page_id,
               access_mode, state
        FROM incoming_page_shares
        WHERE page_id = ?
    )SQL");
    query.addBindValue(pageId);
    if (!query.exec() || !query.next()) return state;

    const auto accessMode = query.value(6).toString();
    const auto shareState = query.value(7).toString();
    state["isIncomingSharedPage"] = true;
    state["isReadOnly"] = builtIn || shareState == QStringLiteral("revoked")
        || (shareState == QStringLiteral("active") && accessMode == QStringLiteral("view"));
    state["shareState"] = shareState;
    state["shareAccessMode"] = accessMode;
    state["shareOwnerContactId"] = query.value(1).toString();
    state["shareOwnerName"] = query.value(2).toString();
    state["sourcePageId"] = query.value(0).toString();
    state["shareSourceNotebookId"] = query.value(3).toString();
    state["shareSourceNotebookName"] = query.value(4).toString();
    state["shareSourceParentPageId"] = query.value(5).toString();
    return state;
}

QVariantMap DataStore::activeIncomingMirror(const QString& ownerContactId,
                                            const QString& sourcePageId) {
    QSqlQuery query(m_db);
    query.prepare(R"SQL(
        SELECT page_id FROM incoming_page_shares
        WHERE owner_contact_id = ? AND source_page_id = ? AND state != 'revoked'
        LIMIT 1
    )SQL");
    query.addBindValue(ownerContactId);
    query.addBindValue(sourcePageId);
    if (!query.exec() || !query.next()) return {};
    return getPage(query.value(0).toString());
}

QVariantMap DataStore::resolvePageLink(const QString& pageId) const {
    const auto id = pageId.trimmed();
    const auto result = [](const QString& resolvedId, const QString& status) {
        return QVariantMap{{QStringLiteral("pageId"), resolvedId},
                           {QStringLiteral("status"), status}};
    };
    if (!m_ready || id.isEmpty()) return result(QString(), QStringLiteral("notShared"));

    // Prefer the page itself, then a mirror of it shared by its owner; an active mirror wins.
    QSqlQuery query(m_db);
    query.prepare(R"SQL(
        SELECT p.id, COALESCE(s.state, 'local')
        FROM pages p
        LEFT JOIN incoming_page_shares s ON s.page_id = p.id
        WHERE p.id = ? OR s.source_page_id = ?
        ORDER BY (p.id = ?) DESC, (COALESCE(s.state, 'local') = 'revoked') ASC
        LIMIT 1
    )SQL");
    query.addBindValue(id);
    query.addBindValue(id);
    query.addBindValue(id);
    if (!query.exec() || !query.next()) return result(QString(), QStringLiteral("notShared"));
    const auto resolvedId = query.value(0).toString();
    return query.value(1).toString() == QStringLiteral("revoked")
        ? result(resolvedId, QStringLiteral("revoked"))
        : result(resolvedId, QStringLiteral("ok"));
}

void DataStore::setIncomingPageShare(const QString& pageId,
                                     const QString& sourcePageId,
                                     const QString& ownerName,
                                     const QString& accessMode) {
    if (!m_ready || pageId.isEmpty() || sourcePageId.isEmpty()) return;
    const auto mode = accessMode.trimmed().toLower() == QStringLiteral("edit")
        ? QStringLiteral("edit")
        : QStringLiteral("view");
    const auto now = now_timestamp_utc();
    QSqlQuery query(m_db);
    query.prepare(R"SQL(
        INSERT INTO incoming_page_shares (
            page_id, source_page_id, owner_name, access_mode, state, received_at, updated_at
        ) VALUES (?, ?, ?, ?, 'active', ?, ?)
        ON CONFLICT(page_id) DO UPDATE SET
            source_page_id = excluded.source_page_id,
            owner_name = excluded.owner_name,
            access_mode = excluded.access_mode,
            state = 'active',
            updated_at = excluded.updated_at
    )SQL");
    query.addBindValue(pageId);
    query.addBindValue(sourcePageId);
    query.addBindValue(ownerName.trimmed());
    query.addBindValue(mode);
    query.addBindValue(now);
    query.addBindValue(now);
    if (!query.exec()) {
        qWarning() << "DataStore: Failed to save incoming page share:" << query.lastError().text();
        return;
    }
    emit pageShareStateChanged(pageId);
    emit pagesChanged();
}

void DataStore::freezeIncomingPageShare(const QString& pageId) {
    if (!m_ready || pageId.isEmpty()) return;
    QSqlQuery query(m_db);
    query.prepare("UPDATE incoming_page_shares SET state = 'frozen', updated_at = ? WHERE page_id = ?");
    query.addBindValue(now_timestamp_utc());
    query.addBindValue(pageId);
    if (!query.exec() || query.numRowsAffected() <= 0) return;
    emit pageShareStateChanged(pageId);
    emit pagesChanged();
}

QString DataStore::duplicateIncomingSharedPage(const QString& pageId) {
    if (!m_ready || pageId.isEmpty()) return {};
    const auto source = getPage(pageId);
    if (!source.value("isIncomingSharedPage").toBool()) return {};

    const auto copyId = createPage(source.value("title").toString(), QString(),
                                   QString(), 0, 0);
    if (copyId.isEmpty()) return {};
    setPageIcon(copyId, source.value("icon").toString());
    setPageFullWidth(copyId, source.value("fullWidth").toBool());
    savePageContentMarkdown(copyId, source.value("contentMarkdown").toString());
    return copyId;
}

void DataStore::setPairedDeviceLegacyName(const QString& deviceId,
                                          const QString& legacyWorkspaceName) {
    if (!m_ready) return;
    const auto trimmedId = deviceId.trimmed();
    const auto trimmedName = legacyWorkspaceName.trimmed();
    if (trimmedId.isEmpty() || trimmedName.isEmpty()) return;

    QSqlQuery query(m_db);
    query.prepare(R"SQL(
        UPDATE paired_devices SET workspace_id = ?
        WHERE device_id = ? AND workspace_id IS NOT ?;
    )SQL");
    query.addBindValue(trimmedName);
    query.addBindValue(trimmedId);
    query.addBindValue(trimmedName);
    if (!query.exec()) {
        qWarning() << "DataStore: Failed to save paired device legacy name:" << query.lastError().text();
        return;
    }
    if (query.numRowsAffected() > 0) {
        emit pairedDevicesChanged();
    }
}

void DataStore::setPairedDeviceName(const QString& deviceId,
                                    const QString& deviceName) {
    if (!m_ready) return;
    const auto trimmedId = deviceId.trimmed();
    const auto trimmedName = deviceName.trimmed();
    if (trimmedId.isEmpty() || trimmedName.isEmpty()) return;

    QSqlQuery query(m_db);
    query.prepare(R"SQL(
        UPDATE paired_devices
        SET device_name = ?,
            last_seen = CURRENT_TIMESTAMP
        WHERE device_id = ?;
    )SQL");
    query.addBindValue(trimmedName);
    query.addBindValue(trimmedId);

    if (!query.exec()) {
        qWarning() << "DataStore: Failed to rename paired device:" << query.lastError().text();
        return;
    }
    if (query.numRowsAffected() > 0) {
        emit pairedDevicesChanged();
    }
}

void DataStore::updatePairedDeviceEndpoint(const QString& deviceId,
                                          const QString& host,
                                          int port) {
    if (!m_ready) return;
    if (deviceId.isEmpty()) return;

    QSqlQuery query(m_db);
    query.prepare(R"SQL(
        UPDATE paired_devices
        SET host = ?, port = ?, last_seen = CURRENT_TIMESTAMP
        WHERE device_id = ?;
    )SQL");
    query.addBindValue(host);
    query.addBindValue(port);
    query.addBindValue(deviceId);

    if (!query.exec()) {
        qWarning() << "DataStore: Failed to update paired device endpoint:" << query.lastError().text();
        return;
    }
    const auto updated = query.numRowsAffected();
    if (updated > 0) {
        emit pairedDevicesChanged();
    }
}

void DataStore::setPairedDevicePreferredEndpoint(const QString& deviceId,
                                                 const QString& host,
                                                 int port) {
    if (!m_ready) return;
    if (deviceId.isEmpty()) return;

    const auto trimmedHost = host.trimmed();
    if (trimmedHost.isEmpty()) return;
    if (port <= 0 || port > 65535) return;

    QSqlQuery query(m_db);
    query.prepare(R"SQL(
        UPDATE paired_devices
        SET preferred_host = ?,
            preferred_port = ?,
            host = ?,
            port = ?,
            last_seen = CURRENT_TIMESTAMP
        WHERE device_id = ?;
    )SQL");
    query.addBindValue(trimmedHost);
    query.addBindValue(port);
    query.addBindValue(trimmedHost);
    query.addBindValue(port);
    query.addBindValue(deviceId);

    if (!query.exec()) {
        qWarning() << "DataStore: Failed to set paired device preferred endpoint:" << query.lastError().text();
        return;
    }
    const auto updated = query.numRowsAffected();
    if (updated > 0) {
        emit pairedDevicesChanged();
    }
}

void DataStore::removePairedDevice(const QString& deviceId) {
    if (!m_ready) return;

    QSqlQuery query(m_db);
    query.prepare("DELETE FROM paired_devices WHERE device_id = ?");
    query.addBindValue(deviceId);

    if (!query.exec()) {
        qWarning() << "DataStore: Failed to remove paired device:" << query.lastError().text();
        return;
    }

    emit pairedDevicesChanged();
}

void DataStore::clearPairedDevices() {
    if (!m_ready) return;

    QSqlQuery query(m_db);
    if (!query.exec("DELETE FROM paired_devices")) {
        qWarning() << "DataStore: Failed to clear paired devices:" << query.lastError().text();
        return;
    }
    emit pairedDevicesChanged();
}

QVariantList DataStore::getUnpairedDevices() {
    QVariantList devices;
    if (!m_ready) return devices;

    QSqlQuery query(m_db);
    if (!query.exec(QStringLiteral(
            "SELECT device_id, device_name, last_host, unpaired_at "
            "FROM unpaired_devices ORDER BY unpaired_at DESC, device_id"))) {
        qWarning() << "DataStore: Failed to load unpaired devices:" << query.lastError().text();
        return devices;
    }
    while (query.next()) {
        devices.append(QVariantMap{
            {QStringLiteral("deviceId"), query.value(0).toString()},
            {QStringLiteral("deviceName"), query.value(1).toString()},
            {QStringLiteral("lastHost"), query.value(2).toString()},
            {QStringLiteral("unpairedAt"), query.value(3).toString()},
        });
    }
    return devices;
}

bool DataStore::isDevicePaired(const QString& deviceId) {
    if (!m_ready || deviceId.isEmpty()) return false;

    QSqlQuery query(m_db);
    query.prepare(QStringLiteral("SELECT 1 FROM paired_devices WHERE device_id = ?"));
    query.addBindValue(deviceId);
    return query.exec() && query.next();
}

bool DataStore::isDeviceUnpaired(const QString& deviceId) {
    if (!m_ready || deviceId.isEmpty()) return false;

    QSqlQuery query(m_db);
    query.prepare(QStringLiteral("SELECT 1 FROM unpaired_devices WHERE device_id = ?"));
    query.addBindValue(deviceId);
    return query.exec() && query.next();
}

void DataStore::addUnpairedDevice(const QString& deviceId,
                                  const QString& deviceName,
                                  const QString& lastHost) {
    if (!m_ready || deviceId.isEmpty()) return;

    QSqlQuery query(m_db);
    query.prepare(R"SQL(
        INSERT INTO unpaired_devices (device_id, device_name, last_host, unpaired_at)
        VALUES (?, ?, ?, CURRENT_TIMESTAMP)
        ON CONFLICT(device_id) DO UPDATE SET
            device_name = excluded.device_name,
            last_host = excluded.last_host,
            unpaired_at = excluded.unpaired_at;
    )SQL");
    query.addBindValue(deviceId);
    query.addBindValue(deviceName);
    query.addBindValue(lastHost);

    if (!query.exec()) {
        qWarning() << "DataStore: Failed to add unpaired device:" << query.lastError().text();
        return;
    }
    emit unpairedDevicesChanged();
}

void DataStore::blockAndRemovePairedDevice(const QString& deviceId,
                                          const QString& deviceName,
                                          const QString& lastHost) {
    if (!m_ready || deviceId.isEmpty() || !m_db.transaction()) return;

    QSqlQuery block(m_db);
    block.prepare(R"SQL(
        INSERT INTO unpaired_devices (device_id, device_name, last_host, unpaired_at)
        VALUES (?, ?, ?, CURRENT_TIMESTAMP)
        ON CONFLICT(device_id) DO UPDATE SET
            device_name = excluded.device_name,
            last_host = excluded.last_host,
            unpaired_at = excluded.unpaired_at;
    )SQL");
    block.addBindValue(deviceId);
    block.addBindValue(deviceName);
    block.addBindValue(lastHost);
    QSqlQuery remove(m_db);
    remove.prepare("DELETE FROM paired_devices WHERE device_id = ?");
    remove.addBindValue(deviceId);
    if (!block.exec() || !remove.exec() || !m_db.commit()) {
        m_db.rollback();
        qWarning() << "DataStore: Failed to unpair device" << deviceId;
        return;
    }

    // Both writes must finish before a notification can replace this workspace.
    const auto session = m_attachmentSessionId;
    emit unpairedDevicesChanged();
    if (m_attachmentSessionId != session) return;
    emit pairedDevicesChanged();
}

void DataStore::removeUnpairedDevice(const QString& deviceId) {
    if (!m_ready || deviceId.isEmpty()) return;

    QSqlQuery query(m_db);
    query.prepare(QStringLiteral("DELETE FROM unpaired_devices WHERE device_id = ?"));
    query.addBindValue(deviceId);

    if (!query.exec()) {
        qWarning() << "DataStore: Failed to remove unpaired device:" << query.lastError().text();
        return;
    }
    if (query.numRowsAffected() > 0) {
        emit unpairedDevicesChanged();
    }
}

bool DataStore::isBuiltInPage(const QString& pageId) const {
    return is_built_in_page(pageId);
}

bool DataStore::seedDefaultPages() {
    if (!m_ready) return false;

    enum class Notebook { Default, Templates };
    struct DefaultPage {
        const char* id;
        const char* title;
        const char* parent;
        const char* fileName;
        int depth;
        int sortOrder;
        Notebook notebook;
    };

    static constexpr DefaultPage defaults[] = {
        {"default-getting-started", QT_TRANSLATE_NOOP("zinc::ui::DataStore", "Getting Started"), "", "My_Notebook/Getting_Started.md", 0, 0, Notebook::Default},
        {"default-projects", QT_TRANSLATE_NOOP("zinc::ui::DataStore", "Projects"), "", "My_Notebook/Projects.md", 0, 1, Notebook::Default},
        {"default-work-project", QT_TRANSLATE_NOOP("zinc::ui::DataStore", "Work Project"), "default-projects", "My_Notebook/Work_Project.md", 1, 2, Notebook::Default},
        {"default-personal", QT_TRANSLATE_NOOP("zinc::ui::DataStore", "Personal"), "", "My_Notebook/Personal.md", 0, 3, Notebook::Default},
        //: Title of the built-in, read-only page in the Templates notebook that lists the %variables
        {kTemplateVariablesPageId, QT_TRANSLATE_NOOP("zinc::ui::DataStore", "Template Variables"), "", kTemplateVariablesFile, 0, 0, Notebook::Templates},
    };
    // Titles and content are seed text in the UI language (decision 31).
    const auto folder = default_pages_folder_for_ui_language();

    bool insertedAny = false;
    m_db.transaction();

    QSqlQuery insert(m_db);
    insert.prepare(R"SQL(
        INSERT INTO pages (id, notebook_id, title, parent_id, content_markdown, depth, sort_order, created_at, updated_at)
        VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)
        ON CONFLICT(id) DO NOTHING;
    )SQL");

    const auto notebookId = ensureDefaultNotebook();
    const auto templatesNotebookId = ensureTemplatesNotebook();
    const auto seedTs = QString::fromLatin1(kDefaultPagesSeedTimestamp);
    for (const auto& page : defaults) {
        const auto content = read_utf8_text_file_or_empty(folder + QString::fromLatin1(page.fileName));
        insert.bindValue(0, QString::fromLatin1(page.id));
        insert.bindValue(1, page.notebook == Notebook::Templates ? templatesNotebookId : notebookId);
        insert.bindValue(2, tr(page.title));
        insert.bindValue(3, QString::fromLatin1(page.parent));
        insert.bindValue(4, content);
        insert.bindValue(5, page.depth);
        insert.bindValue(6, page.sortOrder);
        insert.bindValue(7, seedTs);
        insert.bindValue(8, seedTs);
        if (!insert.exec()) {
            qWarning() << "DataStore: seedDefaultPages failed:" << insert.lastError().text();
        } else if (insert.numRowsAffected() > 0) {
            insertedAny = true;
        }
        insert.finish();
    }

    m_db.commit();
    if (insertedAny) {
        emit pagesChanged();
    }
    return insertedAny;
}

QString DataStore::defaultNotebookId() const {
    return QString::fromLatin1(kDefaultNotebookId);
}

QVariantList DataStore::getAllNotebooks() {
    QVariantList notebooks;
    if (!m_ready) return notebooks;

    ensureDefaultNotebook();

    QSqlQuery q(m_db);
    q.exec(R"SQL(
        SELECT id, name, sort_order, created_at, updated_at
        FROM notebooks
        ORDER BY sort_order, created_at
    )SQL");
    while (q.next()) {
        QVariantMap nb;
        nb["notebookId"] = q.value(0).toString();
        nb["name"] = q.value(1).toString();
        nb["sortOrder"] = q.value(2).toInt();
        nb["createdAt"] = q.value(3).toString();
        nb["updatedAt"] = q.value(4).toString();
        notebooks.append(nb);
    }
    return notebooks;
}

QVariantMap DataStore::getNotebook(const QString& notebookId) {
    QVariantMap nb;
    if (!m_ready) return nb;
    if (notebookId.isEmpty()) return nb;

    QSqlQuery q(m_db);
    q.prepare("SELECT id, name, sort_order FROM notebooks WHERE id = ?");
    q.addBindValue(notebookId);
    if (q.exec() && q.next()) {
        nb["notebookId"] = q.value(0).toString();
        nb["name"] = q.value(1).toString();
        nb["sortOrder"] = q.value(2).toInt();
    }
    return nb;
}

QString DataStore::createNotebook(const QString& name) {
    if (!m_ready) return {};

    const auto notebookId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const auto now = now_timestamp_utc();
    const auto nbName = normalize_notebook_name(name);

    QSqlQuery q(m_db);
    q.prepare(R"SQL(
        INSERT INTO notebooks (id, name, sort_order, created_at, updated_at)
        VALUES (?, ?, 0, ?, ?)
        ON CONFLICT(id) DO NOTHING;
    )SQL");
    q.addBindValue(notebookId);
    q.addBindValue(nbName);
    q.addBindValue(now);
    q.addBindValue(now);
    if (!q.exec()) {
        qWarning() << "DataStore: Failed to create notebook:" << q.lastError().text();
        emit error(tr("Failed to create notebook: %1").arg(q.lastError().text()));
        return {};
    }

    emit notebooksChanged();
    return notebookId;
}

bool DataStore::renameNotebook(const QString& notebookId, const QString& name) {
    if (!m_ready) return false;
    if (notebookId.isEmpty()) return false;

    const auto nbName = normalize_notebook_name(name);
    const auto now = now_timestamp_utc();

    QSqlQuery q(m_db);
    q.prepare("UPDATE notebooks SET name = ?, updated_at = ? WHERE id = ?");
    q.addBindValue(nbName);
    q.addBindValue(now);
    q.addBindValue(notebookId);
    if (!q.exec()) {
        qWarning() << "DataStore: Failed to rename notebook:" << q.lastError().text();
        emit error(tr("Failed to rename notebook: %1").arg(q.lastError().text()));
        return false;
    }
    if (q.numRowsAffected() <= 0) return false;
    emit notebooksChanged();
    return true;
}

void DataStore::deleteNotebook(const QString& notebookId) {
    deleteNotebook(notebookId, false);
}

void DataStore::deleteNotebook(const QString& notebookId, bool deletePages) {
    if (!m_ready) return;
    if (notebookId.isEmpty()) return;

    const auto deletedAt = now_timestamp_utc();
    m_db.transaction();

    if (deletePages) {
        // Delete pages in the notebook (best-effort). Also tombstone them for sync.
        QStringList pageIds;
        {
            QSqlQuery q(m_db);
            q.prepare("SELECT id FROM pages WHERE notebook_id = ?");
            q.addBindValue(notebookId);
            if (q.exec()) {
                while (q.next()) {
                    const auto id = q.value(0).toString();
                    if (!id.isEmpty()) {
                        pageIds.push_back(id);
                    }
                }
            }
        }

        // The built-in reference page is erased (it is rebuilt at startup and never synced);
        // every other page goes to Trash.
        QStringList trashIds;
        for (const auto& pageId : pageIds) {
            if (!is_built_in_page(pageId)) trashIds.append(pageId);
        }
        trashRemovedPages(trashIds, deletedAt);

        QSqlQuery delPages(m_db);
        delPages.prepare("DELETE FROM pages WHERE notebook_id = ?");
        delPages.addBindValue(notebookId);
        delPages.exec();
        // Its deletion record keeps refreshBuiltInPages from adding it back.
        for (const auto& pageId : pageIds) {
            if (is_built_in_page(pageId)) upsert_deleted_page(m_db, pageId, deletedAt);
        }
    } else {
        // Preserve pages as "Loose notes" (empty notebookId).
        QSqlQuery move(m_db);
        move.prepare("UPDATE pages SET notebook_id = '' WHERE notebook_id = ?");
        move.addBindValue(notebookId);
        move.exec();
    }

    QSqlQuery tombstone(m_db);
    tombstone.prepare(R"SQL(
        INSERT INTO deleted_notebooks (notebook_id, deleted_at)
        VALUES (?, ?)
        ON CONFLICT(notebook_id) DO UPDATE SET
            deleted_at = excluded.deleted_at;
    )SQL");
    tombstone.addBindValue(notebookId);
    tombstone.addBindValue(deletedAt);
    tombstone.exec();

    QSqlQuery del(m_db);
    del.prepare("DELETE FROM notebooks WHERE id = ?");
    del.addBindValue(notebookId);
    del.exec();

    m_db.commit();
    emit notebooksChanged();
    emit pagesChanged();
}

QVariantList DataStore::getNotebooksForSync() {
    QVariantList out;
    if (!m_ready) return out;

    ensureDefaultNotebook();

    QSqlQuery q(m_db);
    q.exec(R"SQL(
        SELECT id, name, sort_order, updated_at
        FROM notebooks
        ORDER BY updated_at, id
    )SQL");
    while (q.next()) {
        QVariantMap nb;
        nb["notebookId"] = q.value(0).toString();
        nb["name"] = q.value(1).toString();
        nb["sortOrder"] = q.value(2).toInt();
        nb["updatedAt"] = q.value(3).toString();
        out.append(nb);
    }
    return out;
}

QVariantList DataStore::getNotebooksForSyncSince(const QString& updatedAtCursor,
                                                 const QString& notebookIdCursor) {
    if (updatedAtCursor.isEmpty()) {
        return getNotebooksForSync();
    }

    QVariantList out;
    if (!m_ready) return out;

    ensureDefaultNotebook();

    QSqlQuery q(m_db);
    q.prepare(R"SQL(
        SELECT id, name, sort_order, updated_at
        FROM notebooks
        WHERE updated_at > ?
           OR (updated_at = ? AND id > ?)
        ORDER BY updated_at, id
    )SQL");
    q.addBindValue(updatedAtCursor);
    q.addBindValue(updatedAtCursor);
    q.addBindValue(notebookIdCursor);
    if (!q.exec()) {
        return out;
    }
    while (q.next()) {
        QVariantMap nb;
        nb["notebookId"] = q.value(0).toString();
        nb["name"] = q.value(1).toString();
        nb["sortOrder"] = q.value(2).toInt();
        nb["updatedAt"] = q.value(3).toString();
        out.append(nb);
    }
    return out;
}

void DataStore::applyNotebookUpdates(const QVariantList& notebooks) {
    if (!m_ready) return;
    if (notebooks.isEmpty()) return;

    bool changed = false;
    m_db.transaction();

    QSqlQuery select(m_db);
    select.prepare("SELECT updated_at, name, sort_order FROM notebooks WHERE id = ?");

    QSqlQuery upsert(m_db);
    upsert.prepare(R"SQL(
        INSERT INTO notebooks (id, name, sort_order, updated_at)
        VALUES (?, ?, ?, ?)
        ON CONFLICT(id) DO UPDATE SET
            name = excluded.name,
            sort_order = excluded.sort_order,
            updated_at = excluded.updated_at;
    )SQL");

    for (const auto& entry : notebooks) {
        const auto nb = entry.toMap();
        const auto id = nb.value(QStringLiteral("notebookId")).toString();
        if (id.isEmpty()) continue;

        const auto remoteUpdated = normalize_timestamp(nb.value(QStringLiteral("updatedAt")));
        const auto remoteTime = parse_timestamp(remoteUpdated);

        const auto remoteName = normalize_notebook_name(nb.value(QStringLiteral("name")));
        const auto remoteSortOrder = nb.value(QStringLiteral("sortOrder")).toInt();

        select.bindValue(0, id);
        QString localUpdated;
        QString localName;
        int localSortOrder = 0;
        if (select.exec() && select.next()) {
            localUpdated = select.value(0).toString();
            localName = select.value(1).toString();
            localSortOrder = select.value(2).toInt();
        }
        select.finish();

        if (!localUpdated.isEmpty()) {
            const auto localTime = parse_timestamp(localUpdated);
            if (localTime.isValid() && remoteTime.isValid() && localTime > remoteTime) {
                continue;
            }
            // Peers re-send every notebook on connect; skip ones we already hold unchanged.
            if (localTime.isValid() && localTime == remoteTime &&
                localName == remoteName && localSortOrder == remoteSortOrder) {
                continue;
            }
        }

        upsert.bindValue(0, id);
        upsert.bindValue(1, remoteName);
        upsert.bindValue(2, remoteSortOrder);
        upsert.bindValue(3, remoteUpdated);
        if (upsert.exec()) {
            changed = true;
        }
        upsert.finish();
    }

    m_db.commit();
    if (changed) {
        emit notebooksChanged();
    }
}

QVariantList DataStore::getDeletedNotebooksForSync() {
    QVariantList out;
    if (!m_ready) return out;

    QSqlQuery q(m_db);
    q.exec(R"SQL(
        SELECT notebook_id, deleted_at
        FROM deleted_notebooks
        ORDER BY deleted_at, notebook_id
    )SQL");
    while (q.next()) {
        QVariantMap row;
        row["notebookId"] = q.value(0).toString();
        row["deletedAt"] = q.value(1).toString();
        out.append(row);
    }
    return out;
}

QVariantList DataStore::getDeletedNotebooksForSyncSince(const QString& deletedAtCursor,
                                                        const QString& notebookIdCursor) {
    if (deletedAtCursor.isEmpty()) {
        return getDeletedNotebooksForSync();
    }
    QVariantList out;
    if (!m_ready) return out;

    QSqlQuery q(m_db);
    q.prepare(R"SQL(
        SELECT notebook_id, deleted_at
        FROM deleted_notebooks
        WHERE deleted_at > ?
           OR (deleted_at = ? AND notebook_id > ?)
        ORDER BY deleted_at, notebook_id
    )SQL");
    q.addBindValue(deletedAtCursor);
    q.addBindValue(deletedAtCursor);
    q.addBindValue(notebookIdCursor);
    if (!q.exec()) return out;
    while (q.next()) {
        QVariantMap row;
        row["notebookId"] = q.value(0).toString();
        row["deletedAt"] = q.value(1).toString();
        out.append(row);
    }
    return out;
}

void DataStore::applyDeletedNotebookUpdates(const QVariantList& deletedNotebooks) {
    if (!m_ready) return;
    if (deletedNotebooks.isEmpty()) return;

    bool notebooksChangedAny = false;
    bool pagesChangedAny = false;
    m_db.transaction();

    QSqlQuery select(m_db);
    select.prepare("SELECT updated_at FROM notebooks WHERE id = ?");

    QSqlQuery move(m_db);
    move.prepare("UPDATE pages SET notebook_id = '' WHERE notebook_id = ?");

    QSqlQuery del(m_db);
    del.prepare("DELETE FROM notebooks WHERE id = ?");

    QSqlQuery tombstoneSelect(m_db);
    tombstoneSelect.prepare("SELECT deleted_at FROM deleted_notebooks WHERE notebook_id = ?");

    QSqlQuery tombstone(m_db);
    tombstone.prepare(R"SQL(
        INSERT INTO deleted_notebooks (notebook_id, deleted_at)
        VALUES (?, ?)
        ON CONFLICT(notebook_id) DO UPDATE SET
            deleted_at = excluded.deleted_at;
    )SQL");

    for (const auto& entry : deletedNotebooks) {
        const auto row = entry.toMap();
        const auto id = row.value(QStringLiteral("notebookId")).toString();
        if (id.isEmpty()) continue;
        if (id == QString::fromLatin1(kDefaultNotebookId)) continue;

        const auto remoteDeleted = normalize_timestamp(row.value(QStringLiteral("deletedAt")));
        const auto remoteTime = parse_timestamp(remoteDeleted);

        select.bindValue(0, id);
        QString localUpdated;
        if (select.exec() && select.next()) {
            localUpdated = select.value(0).toString();
        }
        select.finish();

        if (!localUpdated.isEmpty()) {
            const auto localTime = parse_timestamp(localUpdated);
            if (localTime.isValid() && remoteTime.isValid() && localTime > remoteTime) {
                continue;
            }
        } else {
            // Peers re-send every tombstone on connect; one already recorded is a no-op.
            tombstoneSelect.bindValue(0, id);
            QString localDeleted;
            if (tombstoneSelect.exec() && tombstoneSelect.next()) {
                localDeleted = tombstoneSelect.value(0).toString();
            }
            tombstoneSelect.finish();
            const auto localDeletedTime = parse_timestamp(localDeleted);
            if (localDeletedTime.isValid() && remoteTime.isValid() && localDeletedTime >= remoteTime) {
                continue;
            }
        }

        move.bindValue(0, id);
        if (move.exec() && move.numRowsAffected() > 0) {
            pagesChangedAny = true;
        }
        move.finish();

        del.bindValue(0, id);
        if (del.exec() && del.numRowsAffected() > 0) {
            notebooksChangedAny = true;
        }
        del.finish();

        tombstone.bindValue(0, id);
        tombstone.bindValue(1, remoteDeleted);
        tombstone.exec();
        tombstone.finish();
    }

    m_db.commit();
    if (notebooksChangedAny) emit notebooksChanged();
    if (pagesChangedAny) emit pagesChanged();
}

QString DataStore::databasePath() const {
    if (m_workspace) return m_workspace->databasePath();
    return m_workspaceClosed ? QString() : resolve_database_path();
}

bool DataStore::resetDatabase() {
    if (m_workspaceClosed) {
        emit error(tr("Reset database failed: no workspace is open"));
        return false;
    }
    if (m_workspace) {
        QSqlQuery documents(m_db);
        if (!documents.exec("SELECT 1 FROM workspace_documents LIMIT 1") || documents.next()) {
            emit error(tr("Database reset is unavailable while this workspace has managed-document records."));
            return false;
        }
    }
    qDebug() << "DataStore: Resetting database...";

    const auto pairedDevices = getPairedDevices();
    const auto sharedUsers = getSharedUsers();
    const auto unpairedDevices = getUnpairedDevices();
    
    if (m_db.isOpen()) {
        m_db.close();
    }
    
    m_ready = false;
    
    QString dbPath = databasePath();
    
    // Remove the database file
    if (QFile::exists(dbPath)) {
        if (!QFile::remove(dbPath)) {
            qWarning() << "DataStore: Failed to remove database file";
            emit error(tr("Failed to remove database file"));
            return false;
        }
        qDebug() << "DataStore: Database file removed";
    }
    
    // Also remove the journal and wal files if they exist
    QFile::remove(dbPath + "-journal");
    QFile::remove(dbPath + "-wal");
    QFile::remove(dbPath + "-shm");

    // Remove attachments stored alongside the DB (best-effort).
    QDir(attachmentsPath()).removeRecursively();
    
    // Reinitialize
    if (!initialize()) {
        qWarning() << "DataStore: Failed to reinitialize database after reset";
        return false;
    }

    for (const auto& entry : pairedDevices) {
        const auto device = entry.toMap();
        const auto deviceId = device.value(QStringLiteral("deviceId")).toString().trimmed();
        const auto deviceName = device.value(QStringLiteral("deviceName")).toString().trimmed();
        const auto workspaceName = device.value(QStringLiteral("workspaceName")).toString().trimmed();
        if (deviceId.isEmpty() || workspaceName.isEmpty()) {
            continue;
        }

        savePairedDevice(deviceId,
                         deviceName.isEmpty() ? QStringLiteral("Paired device") : deviceName, // i18n-ignore: stored
                         workspaceName);

        const auto preferredHost = device.value(QStringLiteral("host")).toString().trimmed();
        const auto preferredPort = device.value(QStringLiteral("port")).toInt();
        if (!preferredHost.isEmpty() && preferredPort > 0) {
            setPairedDevicePreferredEndpoint(deviceId, preferredHost, preferredPort);
            continue;
        }

        const auto lastSeenHost = device.value(QStringLiteral("lastSeenHost")).toString().trimmed();
        const auto lastSeenPort = device.value(QStringLiteral("lastSeenPort")).toInt();
        if (!lastSeenHost.isEmpty() && lastSeenPort > 0) {
            updatePairedDeviceEndpoint(deviceId, lastSeenHost, lastSeenPort);
        }
    }

    for (const auto& entry : unpairedDevices) {
        const auto device = entry.toMap();
        addUnpairedDevice(device.value(QStringLiteral("deviceId")).toString(),
                          device.value(QStringLiteral("deviceName")).toString(),
                          device.value(QStringLiteral("lastHost")).toString());
    }

    for (const auto& entry : sharedUsers) {
        const auto user = entry.toMap();
        if (user.value(QStringLiteral("contactId")).toString().isEmpty()) {
            saveSharedUser(user.value(QStringLiteral("displayName")).toString(),
                           user.value(QStringLiteral("deviceName")).toString());
        } else {
            saveSharedContact(user.value(QStringLiteral("contactId")).toString(),
                              user.value(QStringLiteral("displayName")).toString(),
                              user.value(QStringLiteral("deviceName")).toString(),
                              user.value(QStringLiteral("shareChannelId")).toString(),
                              user.value(QStringLiteral("host")).toString(),
                              user.value(QStringLiteral("port")).toInt());
        }
    }
    
    qDebug() << "DataStore: Database reset complete";
    emit databasePathChanged();
    emit schemaVersionChanged();
    emit pairedDevicesChanged();
    emit sharedUsersChanged();
    emit pagesChanged();
    return true;
}

bool DataStore::runMigrations() {
    if (!m_ready) {
        qWarning() << "DataStore: Cannot run migrations - database not ready";
        return false;
    }
    
    QSqlQuery query(m_db);
    
    // Check current schema version
    query.exec("PRAGMA user_version");
    int currentVersion = 0;
    if (query.next()) {
        currentVersion = query.value(0).toInt();
    }
    query.finish();
    
    qDebug() << "DataStore: Current schema version:" << currentVersion;
    
    // Migration 1: Initial schema (version 0 -> 1)
    if (currentVersion < 1) {
        qDebug() << "DataStore: Running migration to version 1";
        
        m_db.transaction();
        
        // Ensure tables exist with all columns
        createTables();
        
        // Mark migration complete
        query.exec("PRAGMA user_version = 1");
        
        m_db.commit();
        currentVersion = 1;
    }
    
    // Migration 2: Paired devices table
    if (currentVersion < 2) {
        qDebug() << "DataStore: Running migration to version 2";
        m_db.transaction();
        QSqlQuery migration(m_db);
        migration.exec(R"(
            CREATE TABLE IF NOT EXISTS paired_devices (
                device_id TEXT PRIMARY KEY,
                device_name TEXT NOT NULL,
                workspace_id TEXT NOT NULL,
                preferred_host TEXT,
                preferred_port INTEGER,
                host TEXT,
                port INTEGER,
                last_seen TEXT,
                paired_at TEXT DEFAULT CURRENT_TIMESTAMP
            )
        )");
        migration.exec("CREATE INDEX IF NOT EXISTS idx_paired_devices_workspace_id ON paired_devices(workspace_id)");
        migration.exec("PRAGMA user_version = 2");
        m_db.commit();
        currentVersion = 2;
    }

    // Migration 3: Endpoint fields on paired devices.
    if (currentVersion < 3) {
        qDebug() << "DataStore: Running migration to version 3";
        m_db.transaction();
        QSqlQuery migration(m_db);
        QSet<QString> columns;
        QSqlQuery info(m_db);
        if (info.exec("PRAGMA table_info(paired_devices)")) {
            while (info.next()) {
                columns.insert(info.value(1).toString());
            }
        }
        if (!columns.contains("host")) {
            migration.exec("ALTER TABLE paired_devices ADD COLUMN host TEXT");
        }
        if (!columns.contains("port")) {
            migration.exec("ALTER TABLE paired_devices ADD COLUMN port INTEGER");
        }
        if (!columns.contains("last_seen")) {
            migration.exec("ALTER TABLE paired_devices ADD COLUMN last_seen TEXT");
        }
        migration.exec("PRAGMA user_version = 3");
        m_db.commit();
        currentVersion = 3;
    }

    // Migration 4: Plume-style markdown storage per page.
    // - Add pages.content_markdown
    // - Backfill pages.content_markdown from legacy blocks table when empty
    if (currentVersion < 4) {
        qDebug() << "DataStore: Running migration to version 4";
        m_db.transaction();

        QSet<QString> pageColumns;
        QSqlQuery pageInfo(m_db);
        if (pageInfo.exec("PRAGMA table_info(pages)")) {
            while (pageInfo.next()) {
                pageColumns.insert(pageInfo.value(1).toString());
            }
        }

        QSqlQuery migration(m_db);
        if (!pageColumns.contains(QStringLiteral("content_markdown"))) {
            migration.exec("ALTER TABLE pages ADD COLUMN content_markdown TEXT NOT NULL DEFAULT ''");
        }

        QSet<QString> tables;
        QSqlQuery tableQuery(m_db);
        if (tableQuery.exec("SELECT name FROM sqlite_master WHERE type='table'")) {
            while (tableQuery.next()) {
                tables.insert(tableQuery.value(0).toString());
            }
        }

        if (tables.contains(QStringLiteral("blocks"))) {
            MarkdownBlocks codec;

            QSqlQuery pagesQuery(m_db);
            pagesQuery.exec("SELECT id FROM pages");

            QSqlQuery blocksQuery(m_db);
            blocksQuery.prepare(R"SQL(
                SELECT block_type, content, depth, checked, collapsed, language, heading_level
                FROM blocks
                WHERE page_id = ?
                ORDER BY sort_order
            )SQL");

            QSqlQuery update(m_db);
            update.prepare("UPDATE pages SET content_markdown = ? WHERE id = ? AND content_markdown = ''");

            while (pagesQuery.next()) {
                const QString pageId = pagesQuery.value(0).toString();
                if (pageId.isEmpty()) continue;

                blocksQuery.bindValue(0, pageId);
                if (!blocksQuery.exec()) {
                    blocksQuery.finish();
                    continue;
                }

                QVariantList blocks;
                while (blocksQuery.next()) {
                    QVariantMap block;
                    block["blockType"] = blocksQuery.value(0).toString();
                    block["content"] = blocksQuery.value(1).toString();
                    block["depth"] = blocksQuery.value(2).toInt();
                    block["checked"] = blocksQuery.value(3).toBool();
                    block["collapsed"] = blocksQuery.value(4).toBool();
                    block["language"] = blocksQuery.value(5).toString();
                    block["headingLevel"] = blocksQuery.value(6).toInt();
                    blocks.append(block);
                }
                blocksQuery.finish();

                if (blocks.isEmpty()) {
                    continue;
                }

                const auto markdown = codec.serializeContent(blocks);
                update.bindValue(0, markdown);
                update.bindValue(1, pageId);
                update.exec();
                update.finish();
            }
        }

        migration.exec("PRAGMA user_version = 4");
        m_db.commit();
        currentVersion = 4;
    }

    // Migration 5: Attachments table for image blobs.
    if (currentVersion < 5) {
        qDebug() << "DataStore: Running migration to version 5";
        m_db.transaction();
        QSqlQuery migration(m_db);
        migration.exec(R"(
            CREATE TABLE IF NOT EXISTS attachments (
                id TEXT PRIMARY KEY,
                mime_type TEXT NOT NULL,
                data BLOB NOT NULL,
                created_at TEXT DEFAULT CURRENT_TIMESTAMP,
                updated_at TEXT DEFAULT CURRENT_TIMESTAMP
            )
        )");
        migration.exec("CREATE INDEX IF NOT EXISTS idx_attachments_updated_at ON attachments(updated_at, id)");
        migration.exec("PRAGMA user_version = 5");
        m_db.commit();
        currentVersion = 5;
    }

    // Migration 6: Move attachment blobs to disk and store only metadata in SQLite.
    if (currentVersion < 6) {
        qDebug() << "DataStore: Running migration to version 6";
        // Phase 1: copy metadata + write blobs to disk into a staging table.
        m_db.transaction();

        QSqlQuery migration(m_db);
        auto execChecked = [&](const QString& sql) -> bool {
            if (migration.exec(sql)) return true;
            qWarning() << "DataStore: Migration 6 SQL failed:" << migration.lastError().text()
                       << "sql=" << sql;
            return false;
        };

        bool ok = true;
        ok = ok && execChecked(QStringLiteral("DROP TABLE IF EXISTS attachments_v6"));
        ok = ok && execChecked(QString::fromUtf8(R"SQL(
            CREATE TABLE attachments_v6 (
                id TEXT PRIMARY KEY,
                mime_type TEXT NOT NULL,
                file_name TEXT NOT NULL,
                created_at TEXT DEFAULT CURRENT_TIMESTAMP,
                updated_at TEXT DEFAULT CURRENT_TIMESTAMP
            )
        )SQL"));

        QSet<QString> columns;
        QSqlQuery info(m_db);
        if (info.exec("PRAGMA table_info(attachments)")) {
            while (info.next()) {
                columns.insert(info.value(1).toString());
            }
        }
        info.finish();

        if (!columns.isEmpty()) {
            const bool hasData = columns.contains(QStringLiteral("data"));
            const bool hasFileName = columns.contains(QStringLiteral("file_name"));
            const bool hasCreatedAt = columns.contains(QStringLiteral("created_at"));
            const bool hasUpdatedAt = columns.contains(QStringLiteral("updated_at"));

            QSqlQuery select(m_db);
            if (hasData) {
                ok = ok && select.exec("SELECT id, mime_type, data, created_at, updated_at FROM attachments");
            } else if (hasFileName && hasCreatedAt && hasUpdatedAt) {
                ok = ok && select.exec("SELECT id, mime_type, file_name, created_at, updated_at FROM attachments");
            } else if (hasFileName) {
                ok = ok && select.exec("SELECT id, mime_type, file_name FROM attachments");
            } else {
                ok = ok && select.exec("SELECT id, mime_type FROM attachments");
            }
            if (!ok) {
                qWarning() << "DataStore: Migration 6 select failed:" << select.lastError().text();
            }

            QSqlQuery insert(m_db);
            insert.prepare(R"SQL(
                INSERT INTO attachments_v6 (id, mime_type, file_name, created_at, updated_at)
                VALUES (?, ?, ?, COALESCE(NULLIF(?, ''), CURRENT_TIMESTAMP), COALESCE(NULLIF(?, ''), CURRENT_TIMESTAMP))
                ON CONFLICT(id) DO UPDATE SET
                    mime_type = excluded.mime_type,
                    file_name = excluded.file_name,
                    created_at = excluded.created_at,
                    updated_at = excluded.updated_at;
            )SQL");

            while (ok && select.next()) {
                const auto id = normalize_attachment_id(select.value(0).toString());
                const auto mime = select.value(1).toString();
                if (id.isEmpty() || mime.isEmpty() || !is_safe_attachment_id(id)) {
                    continue;
                }

                QString fileName = id;
                QString createdAt;
                QString updatedAt;

                if (hasData) {
                    const auto bytes = select.value(2).toByteArray();
                    if (!bytes.isEmpty()) {
                        const auto path = attachmentFilePath(id);
                        if (!QFile::exists(path)) {
                            write_bytes_atomic(path, bytes);
                        }
                    }
                    createdAt = select.value(3).toString();
                    updatedAt = select.value(4).toString();
                } else if (hasFileName && hasCreatedAt && hasUpdatedAt) {
                    fileName = select.value(2).toString().isEmpty() ? id : select.value(2).toString();
                    createdAt = select.value(3).toString();
                    updatedAt = select.value(4).toString();
                } else if (hasFileName) {
                    fileName = select.value(2).toString().isEmpty() ? id : select.value(2).toString();
                }

                insert.bindValue(0, id);
                insert.bindValue(1, mime);
                insert.bindValue(2, fileName);
                insert.bindValue(3, createdAt);
                insert.bindValue(4, updatedAt);
                if (!insert.exec()) {
                    ok = false;
                    qWarning() << "DataStore: Migration 6 insert failed:" << insert.lastError().text();
                }
                insert.finish();
            }
            select.finish();
        }

        if (!ok) {
            qWarning() << "DataStore: Migration 6 failed; rolling back";
            m_db.rollback();
            return false;
        }

        m_db.commit();

        // Phase 2: swap staging table into place.
        m_db.transaction();
        ok = ok && execChecked(QStringLiteral("DROP TABLE IF EXISTS attachments"));
        ok = ok && execChecked(QStringLiteral("ALTER TABLE attachments_v6 RENAME TO attachments"));
        ok = ok && execChecked(QStringLiteral("CREATE INDEX IF NOT EXISTS idx_attachments_updated_at ON attachments(updated_at, id)"));
        ok = ok && execChecked(QStringLiteral("PRAGMA user_version = 6"));
        if (!ok) {
            qWarning() << "DataStore: Migration 6 failed; rolling back";
            m_db.rollback();
            return false;
        }
        m_db.commit();
        currentVersion = 6;
    }

    // Migration 7: Add sync-base metadata and conflict table for pages.
    if (currentVersion < 7) {
        qDebug() << "DataStore: Running migration to version 7";
        m_db.transaction();

        QSqlQuery migration(m_db);

        // Ensure page sync-base columns exist.
        QSet<QString> pageColumns;
        QSqlQuery pageInfo(m_db);
        if (pageInfo.exec("PRAGMA table_info(pages)")) {
            while (pageInfo.next()) {
                pageColumns.insert(pageInfo.value(1).toString());
            }
        }
        pageInfo.finish();

        if (!pageColumns.contains(QStringLiteral("last_synced_at"))) {
            migration.exec("ALTER TABLE pages ADD COLUMN last_synced_at TEXT DEFAULT ''");
        }
        if (!pageColumns.contains(QStringLiteral("last_synced_title"))) {
            migration.exec("ALTER TABLE pages ADD COLUMN last_synced_title TEXT DEFAULT ''");
        }
        if (!pageColumns.contains(QStringLiteral("last_synced_content_markdown"))) {
            migration.exec("ALTER TABLE pages ADD COLUMN last_synced_content_markdown TEXT NOT NULL DEFAULT ''");
        }

        // Initialize base to current values so upgrade does not immediately prompt.
        migration.exec(R"SQL(
            UPDATE pages
            SET last_synced_at = updated_at,
                last_synced_title = title,
                last_synced_content_markdown = content_markdown
            WHERE COALESCE(last_synced_at, '') = '';
        )SQL");

        // Conflicts table.
        migration.exec(R"SQL(
            CREATE TABLE IF NOT EXISTS page_conflicts (
                page_id TEXT PRIMARY KEY,
                base_updated_at TEXT NOT NULL DEFAULT '',
                local_updated_at TEXT NOT NULL DEFAULT '',
                remote_updated_at TEXT NOT NULL DEFAULT '',
                base_title TEXT NOT NULL DEFAULT '',
                local_title TEXT NOT NULL DEFAULT '',
                remote_title TEXT NOT NULL DEFAULT '',
                local_device_name TEXT NOT NULL DEFAULT '',
                remote_device_name TEXT NOT NULL DEFAULT '',
                base_content_markdown TEXT NOT NULL DEFAULT '',
                local_content_markdown TEXT NOT NULL DEFAULT '',
                remote_content_markdown TEXT NOT NULL DEFAULT '',
                created_at TEXT DEFAULT CURRENT_TIMESTAMP
            )
        )SQL");
        migration.exec("CREATE INDEX IF NOT EXISTS idx_page_conflicts_created_at ON page_conflicts(created_at, page_id)");

        migration.exec("PRAGMA user_version = 7");
        m_db.commit();
        currentVersion = 7;
    }

    // Migration 8: Notebooks and page.notebook_id.
    if (currentVersion < 8) {
        qDebug() << "DataStore: Running migration to version 8";
        m_db.transaction();

        QSqlQuery migration(m_db);

        migration.exec(R"SQL(
            CREATE TABLE IF NOT EXISTS notebooks (
                id TEXT PRIMARY KEY,
                name TEXT NOT NULL DEFAULT 'Untitled Notebook',
                sort_order INTEGER DEFAULT 0,
                created_at TEXT DEFAULT CURRENT_TIMESTAMP,
                updated_at TEXT DEFAULT CURRENT_TIMESTAMP
            )
        )SQL");

        QSet<QString> pageColumns;
        QSqlQuery pageInfo(m_db);
        if (pageInfo.exec("PRAGMA table_info(pages)")) {
            while (pageInfo.next()) {
                pageColumns.insert(pageInfo.value(1).toString());
            }
        }
        pageInfo.finish();

        if (!pageColumns.contains(QStringLiteral("notebook_id"))) {
            migration.exec("ALTER TABLE pages ADD COLUMN notebook_id TEXT NOT NULL DEFAULT ''");
        }

        const auto now = now_timestamp_utc();
        QSqlQuery upsertDefault(m_db);
        upsertDefault.prepare(R"SQL(
            INSERT INTO notebooks (id, name, sort_order, created_at, updated_at)
            VALUES (?, ?, 0, ?, ?)
            ON CONFLICT(id) DO UPDATE SET
                name = excluded.name,
                updated_at = excluded.updated_at;
        )SQL");
        upsertDefault.addBindValue(QString::fromLatin1(kDefaultNotebookId));
        upsertDefault.addBindValue(default_notebook_name());
        upsertDefault.addBindValue(now);
        upsertDefault.addBindValue(now);
        upsertDefault.exec();

        QSqlQuery backfill(m_db);
        backfill.prepare(R"SQL(
            UPDATE pages
            SET notebook_id = ?
            WHERE COALESCE(notebook_id, '') = '';
        )SQL");
        backfill.addBindValue(QString::fromLatin1(kDefaultNotebookId));
        backfill.exec();

        migration.exec("CREATE INDEX IF NOT EXISTS idx_pages_notebook_id ON pages(notebook_id)");

        migration.exec("PRAGMA user_version = 8");
        m_db.commit();
        currentVersion = 8;
    }

    // Migration 9: deleted_notebooks table.
    if (currentVersion < 9) {
        qDebug() << "DataStore: Running migration to version 9";
        m_db.transaction();

        QSqlQuery migration(m_db);
        migration.exec(R"SQL(
            CREATE TABLE IF NOT EXISTS deleted_notebooks (
                notebook_id TEXT PRIMARY KEY,
                deleted_at TEXT NOT NULL
            )
        )SQL");
        migration.exec("CREATE INDEX IF NOT EXISTS idx_deleted_notebooks_deleted_at ON deleted_notebooks(deleted_at)");

        migration.exec("PRAGMA user_version = 9");
        m_db.commit();
        currentVersion = 9;
    }

    // Migration 10: Normalize timestamp strings to a canonical UTC format so that
    // SQL string comparisons (e.g., updated_at cursors) behave consistently across platforms/versions.
    if (currentVersion < 10) {
        qDebug() << "DataStore: Running migration to version 10";
        m_db.transaction();

        auto tableColumns = [&](const QString& table) -> QSet<QString> {
            QSet<QString> cols;
            QSqlQuery info(m_db);
            info.exec(QStringLiteral("PRAGMA table_info(%1)").arg(table));
            while (info.next()) {
                cols.insert(info.value(1).toString());
            }
            info.finish();
            return cols;
        };

        auto normalizeColumn = [&](const QString& table, const QString& pk, const QString& col) {
            const auto cols = tableColumns(table);
            if (!cols.contains(pk) || !cols.contains(col)) {
                return;
            }

            QSqlQuery select(m_db);
            select.prepare(QStringLiteral("SELECT %1, %2 FROM %3 WHERE COALESCE(%2, '') != ''")
                               .arg(pk, col, table));

            QSqlQuery update(m_db);
            update.prepare(QStringLiteral("UPDATE %1 SET %2 = ? WHERE %3 = ?")
                               .arg(table, col, pk));

            if (!select.exec()) {
                qWarning() << "DataStore: Migration 10 select failed table=" << table
                           << "col=" << col << ":" << select.lastError().text();
                return;
            }

            while (select.next()) {
                const auto id = select.value(0).toString();
                const auto raw = select.value(1).toString();
                const auto normalized = normalize_timestamp(raw);
                if (normalized == raw) {
                    continue;
                }
                update.bindValue(0, normalized);
                update.bindValue(1, id);
                if (!update.exec()) {
                    qWarning() << "DataStore: Migration 10 update failed table=" << table
                               << "col=" << col << ":" << update.lastError().text();
                }
                update.finish();
            }
            select.finish();
        };

        normalizeColumn(QStringLiteral("pages"), QStringLiteral("id"), QStringLiteral("created_at"));
        normalizeColumn(QStringLiteral("pages"), QStringLiteral("id"), QStringLiteral("updated_at"));
        normalizeColumn(QStringLiteral("pages"), QStringLiteral("id"), QStringLiteral("last_synced_at"));

        normalizeColumn(QStringLiteral("deleted_pages"), QStringLiteral("page_id"), QStringLiteral("deleted_at"));

        normalizeColumn(QStringLiteral("page_conflicts"), QStringLiteral("page_id"), QStringLiteral("base_updated_at"));
        normalizeColumn(QStringLiteral("page_conflicts"), QStringLiteral("page_id"), QStringLiteral("local_updated_at"));
        normalizeColumn(QStringLiteral("page_conflicts"), QStringLiteral("page_id"), QStringLiteral("remote_updated_at"));
        normalizeColumn(QStringLiteral("page_conflicts"), QStringLiteral("page_id"), QStringLiteral("created_at"));

        normalizeColumn(QStringLiteral("notebooks"), QStringLiteral("id"), QStringLiteral("created_at"));
        normalizeColumn(QStringLiteral("notebooks"), QStringLiteral("id"), QStringLiteral("updated_at"));

        normalizeColumn(QStringLiteral("deleted_notebooks"), QStringLiteral("notebook_id"), QStringLiteral("deleted_at"));

        normalizeColumn(QStringLiteral("attachments"), QStringLiteral("id"), QStringLiteral("created_at"));
        normalizeColumn(QStringLiteral("attachments"), QStringLiteral("id"), QStringLiteral("updated_at"));

        normalizeColumn(QStringLiteral("blocks"), QStringLiteral("id"), QStringLiteral("created_at"));
        normalizeColumn(QStringLiteral("blocks"), QStringLiteral("id"), QStringLiteral("updated_at"));

        normalizeColumn(QStringLiteral("paired_devices"), QStringLiteral("device_id"), QStringLiteral("last_seen"));
        normalizeColumn(QStringLiteral("paired_devices"), QStringLiteral("device_id"), QStringLiteral("paired_at"));

        QSqlQuery migration(m_db);
        migration.exec("PRAGMA user_version = 10");
        m_db.commit();
        currentVersion = 10;
    }

    // Migration 11: Preferred (manual) endpoint fields for paired devices.
    if (currentVersion < 11) {
        qDebug() << "DataStore: Running migration to version 11";
        m_db.transaction();

        QSet<QString> columns;
        QSqlQuery info(m_db);
        if (info.exec("PRAGMA table_info(paired_devices)")) {
            while (info.next()) {
                columns.insert(info.value(1).toString());
            }
        }
        info.finish();

        QSqlQuery migration(m_db);
        if (!columns.contains(QStringLiteral("preferred_host"))) {
            migration.exec("ALTER TABLE paired_devices ADD COLUMN preferred_host TEXT");
        }
        if (!columns.contains(QStringLiteral("preferred_port"))) {
            migration.exec("ALTER TABLE paired_devices ADD COLUMN preferred_port INTEGER");
        }

        migration.exec("PRAGMA user_version = 11");
        m_db.commit();
        currentVersion = 11;
    }

    // Migration 12: page authorship metadata.
    if (currentVersion < 12) {
        qDebug() << "DataStore: Running migration to version 12";
        m_db.transaction();

        QSet<QString> columns;
        QSqlQuery info(m_db);
        if (info.exec("PRAGMA table_info(pages)")) {
            while (info.next()) {
                columns.insert(info.value(1).toString());
            }
        }
        info.finish();

        QSqlQuery migration(m_db);
        if (!columns.contains(QStringLiteral("created_by"))) {
            migration.exec("ALTER TABLE pages ADD COLUMN created_by TEXT NOT NULL DEFAULT ''");
        }
        if (!columns.contains(QStringLiteral("last_updated_by"))) {
            migration.exec("ALTER TABLE pages ADD COLUMN last_updated_by TEXT NOT NULL DEFAULT ''");
        }

        const auto deviceName = current_user_name();
        QSqlQuery backfill(m_db);
        backfill.prepare(R"SQL(
            UPDATE pages
            SET created_by = CASE
                    WHEN COALESCE(created_by, '') = '' THEN ?
                    ELSE created_by
                END,
                last_updated_by = CASE
                    WHEN COALESCE(last_updated_by, '') = '' THEN COALESCE(NULLIF(created_by, ''), ?)
                    ELSE last_updated_by
                END
        )SQL");
        backfill.addBindValue(deviceName);
        backfill.addBindValue(deviceName);
        backfill.exec();

        migration.exec("PRAGMA user_version = 12");
        m_db.commit();
        currentVersion = 12;
    }

    // Migration 13: Index for sync cursor queries (getPagesForSyncSince).
    if (currentVersion < 13) {
        qDebug() << "DataStore: Running migration to version 13 (idx_pages_updated_at_id)";
        m_db.transaction();

        QSqlQuery migration(m_db);
        migration.exec("CREATE INDEX IF NOT EXISTS idx_pages_updated_at_id ON pages(updated_at, id)");
        migration.exec("PRAGMA user_version = 13");
        m_db.commit();
        currentVersion = 13;
    }

    // Migration 14: Store local/remote device names in page conflicts.
    if (currentVersion < 14) {
        qDebug() << "DataStore: Running migration to version 14";
        m_db.transaction();

        QSet<QString> columns;
        QSqlQuery info(m_db);
        if (info.exec("PRAGMA table_info(page_conflicts)")) {
            while (info.next()) {
                columns.insert(info.value(1).toString());
            }
        }
        info.finish();

        QSqlQuery migration(m_db);
        if (!columns.contains(QStringLiteral("local_device_name"))) {
            migration.exec("ALTER TABLE page_conflicts ADD COLUMN local_device_name TEXT NOT NULL DEFAULT ''");
        }
        if (!columns.contains(QStringLiteral("remote_device_name"))) {
            migration.exec("ALTER TABLE page_conflicts ADD COLUMN remote_device_name TEXT NOT NULL DEFAULT ''");
        }

        QSqlQuery backfill(m_db);
        backfill.prepare(R"SQL(
            UPDATE page_conflicts
            SET local_device_name = CASE
                    WHEN COALESCE(local_device_name, '') = '' THEN ?
                    ELSE local_device_name
                END,
                remote_device_name = CASE
                    WHEN COALESCE(remote_device_name, '') = '' THEN 'Other device'
                    ELSE remote_device_name
                END
            WHERE 1 = 1
        )SQL");
        backfill.addBindValue(current_device_name());
        backfill.exec();

        migration.exec("PRAGMA user_version = 14");
        m_db.commit();
        currentVersion = 14;
    }

    // Migration 15: pending outbound page sync outbox.
    if (currentVersion < 15) {
        qDebug() << "DataStore: Running migration to version 15";
        m_db.transaction();

        QSqlQuery migration(m_db);
        migration.exec(R"SQL(
            CREATE TABLE IF NOT EXISTS pending_page_sync (
                page_id TEXT PRIMARY KEY,
                base_updated_at TEXT NOT NULL DEFAULT '',
                base_content_markdown TEXT NOT NULL DEFAULT '',
                updated_at TEXT NOT NULL,
                content_patch TEXT NOT NULL DEFAULT '',
                content_markdown TEXT,
                force_full INTEGER NOT NULL DEFAULT 0,
                created_at TEXT DEFAULT CURRENT_TIMESTAMP
            )
        )SQL");
        migration.exec("CREATE INDEX IF NOT EXISTS idx_pending_page_sync_updated_at_id ON pending_page_sync(updated_at, page_id)");
        migration.exec("PRAGMA user_version = 15");
        m_db.commit();
        currentVersion = 15;
    }

    // Migration 16: Page icons.
    if (currentVersion < 16) {
        qDebug() << "DataStore: Running migration to version 16";
        m_db.transaction();

        QSet<QString> columns;
        QSqlQuery info(m_db);
        if (info.exec("PRAGMA table_info(pages)")) {
            while (info.next()) {
                columns.insert(info.value(1).toString());
            }
        }
        info.finish();

        QSqlQuery migration(m_db);
        if (!columns.contains(QStringLiteral("icon"))) {
            migration.exec("ALTER TABLE pages ADD COLUMN icon TEXT NOT NULL DEFAULT '📄'");
        }
        migration.exec("UPDATE pages SET icon = '📄' WHERE COALESCE(icon, '') = ''");
        migration.exec("PRAGMA user_version = 16");
        m_db.commit();
        currentVersion = 16;
    }

    // Migration 17: Users paired through page/notebook sharing.
    if (currentVersion < 17) {
        qDebug() << "DataStore: Running migration to version 17";
        m_db.transaction();

        QSqlQuery migration(m_db);
        migration.exec(R"SQL(
            CREATE TABLE IF NOT EXISTS shared_users (
                display_name TEXT PRIMARY KEY COLLATE NOCASE,
                device_name TEXT NOT NULL DEFAULT '',
                paired_at TEXT NOT NULL,
                updated_at TEXT NOT NULL
            )
        )SQL");
        migration.exec("CREATE INDEX IF NOT EXISTS idx_shared_users_updated_at ON shared_users(updated_at, display_name)");
        migration.exec("PRAGMA user_version = 17");
        m_db.commit();
        currentVersion = 17;
    }

    // Migration 18: independent incoming page-share state and access mode.
    if (currentVersion < 18) {
        qDebug() << "DataStore: Running migration to version 18";
        m_db.transaction();

        QSqlQuery migration(m_db);
        migration.exec(R"SQL(
            CREATE TABLE IF NOT EXISTS incoming_page_shares (
                page_id TEXT PRIMARY KEY,
                source_page_id TEXT NOT NULL,
                owner_name TEXT NOT NULL DEFAULT '',
                access_mode TEXT NOT NULL CHECK(access_mode IN ('view', 'edit')),
                state TEXT NOT NULL CHECK(state IN ('active', 'frozen')) DEFAULT 'active',
                received_at TEXT NOT NULL,
                updated_at TEXT NOT NULL,
                FOREIGN KEY (page_id) REFERENCES pages(id) ON DELETE CASCADE
            )
        )SQL");
        migration.exec("CREATE INDEX IF NOT EXISTS idx_incoming_page_shares_source ON incoming_page_shares(source_page_id)");
        migration.exec("PRAGMA user_version = 18");
        m_db.commit();
        currentVersion = 18;
    }

    // Migration 19: direct-contact identity, endpoint, and page ACLs.
    if (currentVersion < 19) {
        qDebug() << "DataStore: Running migration to version 19";
        m_db.transaction();

        QSet<QString> sharedUserColumns;
        QSqlQuery sharedUserInfo(m_db);
        if (sharedUserInfo.exec("PRAGMA table_info(shared_users)")) {
            while (sharedUserInfo.next()) sharedUserColumns.insert(sharedUserInfo.value(1).toString());
        }
        QSqlQuery migration(m_db);
        if (!sharedUserColumns.contains(QStringLiteral("contact_id"))) {
            migration.exec("ALTER TABLE shared_users ADD COLUMN contact_id TEXT NOT NULL DEFAULT ''");
        }
        if (!sharedUserColumns.contains(QStringLiteral("share_channel_id"))) {
            migration.exec("ALTER TABLE shared_users ADD COLUMN share_channel_id TEXT NOT NULL DEFAULT ''");
        }
        if (!sharedUserColumns.contains(QStringLiteral("host"))) {
            migration.exec("ALTER TABLE shared_users ADD COLUMN host TEXT NOT NULL DEFAULT ''");
        }
        if (!sharedUserColumns.contains(QStringLiteral("port"))) {
            migration.exec("ALTER TABLE shared_users ADD COLUMN port INTEGER NOT NULL DEFAULT 0");
        }

        QSet<QString> incomingShareColumns;
        QSqlQuery incomingShareInfo(m_db);
        if (incomingShareInfo.exec("PRAGMA table_info(incoming_page_shares)")) {
            while (incomingShareInfo.next()) incomingShareColumns.insert(incomingShareInfo.value(1).toString());
        }
        if (!incomingShareColumns.contains(QStringLiteral("owner_contact_id"))) {
            migration.exec("ALTER TABLE incoming_page_shares ADD COLUMN owner_contact_id TEXT NOT NULL DEFAULT ''");
        }

        migration.exec("CREATE UNIQUE INDEX IF NOT EXISTS idx_shared_users_contact_id ON shared_users(contact_id) WHERE contact_id <> ''");
        migration.exec(R"SQL(
            CREATE TABLE IF NOT EXISTS page_share_grants (
                page_id TEXT NOT NULL,
                contact_id TEXT NOT NULL,
                access_mode TEXT NOT NULL CHECK(access_mode IN ('view', 'edit')),
                updated_at TEXT NOT NULL,
                PRIMARY KEY (page_id, contact_id),
                FOREIGN KEY (page_id) REFERENCES pages(id) ON DELETE CASCADE
            )
        )SQL");
        migration.exec("CREATE INDEX IF NOT EXISTS idx_page_share_grants_contact ON page_share_grants(contact_id, page_id)");
        migration.exec("PRAGMA user_version = 19");
        m_db.commit();
        currentVersion = 19;
    }

    // Migration 20: notebook-level ACLs for future pages in a shared notebook.
    if (currentVersion < 20) {
        qDebug() << "DataStore: Running migration to version 20";
        m_db.transaction();
        QSqlQuery migration(m_db);
        migration.exec(R"SQL(
            CREATE TABLE IF NOT EXISTS notebook_share_grants (
                notebook_id TEXT NOT NULL,
                contact_id TEXT NOT NULL,
                access_mode TEXT NOT NULL CHECK(access_mode IN ('view', 'edit')),
                updated_at TEXT NOT NULL,
                PRIMARY KEY (notebook_id, contact_id),
                FOREIGN KEY (notebook_id) REFERENCES notebooks(id) ON DELETE CASCADE
            )
        )SQL");
        migration.exec("CREATE INDEX IF NOT EXISTS idx_notebook_share_grants_contact ON notebook_share_grants(contact_id, notebook_id)");
        migration.exec("PRAGMA user_version = 20");
        m_db.commit();
        currentVersion = 20;
    }

    // Migration 21: durable remote revocation events.
    if (currentVersion < 21) {
        qDebug() << "DataStore: Running migration to version 21";
        m_db.transaction();
        QSqlQuery migration(m_db);
        migration.exec(R"SQL(
            CREATE TABLE IF NOT EXISTS pending_share_revocations (
                contact_id TEXT NOT NULL,
                source_page_id TEXT NOT NULL,
                created_at TEXT NOT NULL,
                PRIMARY KEY (contact_id, source_page_id)
            )
        )SQL");
        migration.exec("PRAGMA user_version = 21");
        m_db.commit();
        currentVersion = 21;
    }

    // Migration 22: source hierarchy for incoming direct-share mirrors.
    if (currentVersion < 22) {
        qDebug() << "DataStore: Running migration to version 22";
        m_db.transaction();
        QSet<QString> incomingShareColumns;
        QSqlQuery incomingShareInfo(m_db);
        if (incomingShareInfo.exec("PRAGMA table_info(incoming_page_shares)")) {
            while (incomingShareInfo.next()) incomingShareColumns.insert(incomingShareInfo.value(1).toString());
        }
        QSqlQuery migration(m_db);
        if (!incomingShareColumns.contains(QStringLiteral("source_notebook_id"))) {
            migration.exec("ALTER TABLE incoming_page_shares ADD COLUMN source_notebook_id TEXT NOT NULL DEFAULT ''");
        }
        if (!incomingShareColumns.contains(QStringLiteral("source_notebook_name"))) {
            migration.exec("ALTER TABLE incoming_page_shares ADD COLUMN source_notebook_name TEXT NOT NULL DEFAULT ''");
        }
        if (!incomingShareColumns.contains(QStringLiteral("source_parent_page_id"))) {
            migration.exec("ALTER TABLE incoming_page_shares ADD COLUMN source_parent_page_id TEXT NOT NULL DEFAULT ''");
        }
        migration.exec("PRAGMA user_version = 22");
        m_db.commit();
        currentVersion = 22;
    }

    // Migration 23: distinguish ACL revocation from freezing a retained copy.
    if (currentVersion < 23) {
        qDebug() << "DataStore: Running migration to version 23";
        if (!m_db.transaction()) return false;

        QSqlQuery migration(m_db);
        const auto execChecked = [&](const QString& sql) {
            if (migration.exec(sql)) return true;
            qWarning() << "DataStore: migration 23 failed:" << migration.lastError().text();
            return false;
        };
        bool ok = execChecked(R"SQL(
            CREATE TABLE incoming_page_shares_v23 (
                page_id TEXT PRIMARY KEY,
                source_page_id TEXT NOT NULL,
                owner_name TEXT NOT NULL DEFAULT '',
                access_mode TEXT NOT NULL CHECK(access_mode IN ('view', 'edit')),
                state TEXT NOT NULL CHECK(state IN ('active', 'frozen', 'revoked')) DEFAULT 'active',
                received_at TEXT NOT NULL,
                updated_at TEXT NOT NULL,
                owner_contact_id TEXT NOT NULL DEFAULT '',
                source_notebook_id TEXT NOT NULL DEFAULT '',
                source_notebook_name TEXT NOT NULL DEFAULT '',
                source_parent_page_id TEXT NOT NULL DEFAULT '',
                FOREIGN KEY (page_id) REFERENCES pages(id) ON DELETE CASCADE
            )
        )SQL");
        ok = ok && execChecked(R"SQL(
            INSERT INTO incoming_page_shares_v23 (
                page_id, source_page_id, owner_name, access_mode, state,
                received_at, updated_at, owner_contact_id, source_notebook_id,
                source_notebook_name, source_parent_page_id
            )
            SELECT page_id, source_page_id, owner_name, access_mode, state,
                   received_at, updated_at, owner_contact_id, source_notebook_id,
                   source_notebook_name, source_parent_page_id
            FROM incoming_page_shares
        )SQL");
        ok = ok && execChecked(QStringLiteral("DROP TABLE incoming_page_shares"));
        ok = ok && execChecked(QStringLiteral(
            "ALTER TABLE incoming_page_shares_v23 RENAME TO incoming_page_shares"));
        ok = ok && execChecked(QStringLiteral(
            "CREATE INDEX idx_incoming_page_shares_source "
            "ON incoming_page_shares(source_page_id)"));
        ok = ok && execChecked(QStringLiteral("PRAGMA user_version = 23"));

        if (!ok || !m_db.commit()) {
            m_db.rollback();
            return false;
        }
        currentVersion = 23;
    }

    // Migration 24: local page-history checkpoints, inverse deltas and retention overrides.
    if (currentVersion < 24) {
        if (!m_db.transaction()) return false;
        QSqlQuery migration(m_db);
        const QStringList statements{
            QStringLiteral(R"SQL(CREATE TABLE page_history_settings (
                page_id TEXT PRIMARY KEY REFERENCES pages(id) ON DELETE CASCADE,
                days INTEGER NOT NULL CHECK(days >= 0)))SQL"),
            QStringLiteral(R"SQL(CREATE TABLE page_history_state (
                page_id TEXT PRIMARY KEY REFERENCES pages(id) ON DELETE CASCADE,
                title TEXT NOT NULL, content_markdown TEXT NOT NULL,
                recorded_at INTEGER NOT NULL, expires_at INTEGER NOT NULL))SQL"),
            QStringLiteral(R"SQL(CREATE TABLE page_history_entries (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                page_id TEXT NOT NULL REFERENCES pages(id) ON DELETE CASCADE,
                recorded_at INTEGER NOT NULL, expires_at INTEGER NOT NULL,
                previous_recorded_at INTEGER NOT NULL, previous_title TEXT NOT NULL,
                reverse_patch TEXT NOT NULL, group_id TEXT NOT NULL,
                group_started_at INTEGER NOT NULL, first_line INTEGER NOT NULL, last_line INTEGER NOT NULL))SQL"),
            QStringLiteral("CREATE INDEX idx_page_history_page ON page_history_entries(page_id, id)"),
            QStringLiteral("CREATE INDEX idx_page_history_expiry ON page_history_entries(expires_at)"),
            QStringLiteral(R"SQL(CREATE TRIGGER delete_page_history AFTER DELETE ON pages BEGIN
                DELETE FROM page_history_entries WHERE page_id = OLD.id;
                DELETE FROM page_history_state WHERE page_id = OLD.id;
                DELETE FROM page_history_settings WHERE page_id = OLD.id;
            END)SQL"),
            QStringLiteral("PRAGMA user_version = 24")
        };
        for (const auto& statement : statements) {
            if (!migration.exec(statement)) {
                qWarning() << "DataStore: migration 24 failed:" << migration.lastError().text();
                m_db.rollback();
                return false;
            }
        }
        if (!m_db.commit()) { m_db.rollback(); return false; }
        currentVersion = 24;
    }

    // Migration 25: managed copies and restartable local import bookkeeping.
    if (currentVersion < 25) {
        if (!m_db.transaction()) return false;
        QSqlQuery migration(m_db);
        if (!migration.exec(QStringLiteral(R"SQL(CREATE TABLE workspace_documents (
                id TEXT PRIMARY KEY, name TEXT NOT NULL UNIQUE COLLATE NOCASE,
                is_directory INTEGER NOT NULL, content_hash TEXT NOT NULL DEFAULT '',
                state TEXT NOT NULL CHECK(state IN ('staging', 'prepared', 'ready'))))SQL"))
            || !migration.exec(QStringLiteral("PRAGMA user_version = 25"))
            || !m_db.commit()) {
            m_db.rollback();
            return false;
        }
        currentVersion = 25;
    }

    // Migration 26: names are labels, not identities; heads, recoverable replacement/deletion and seen states.
    if (currentVersion < 26) {
        if (!m_db.transaction()) return false;
        QSqlQuery migration(m_db);
        const QStringList statements{
            QStringLiteral(R"SQL(CREATE TABLE workspace_documents_v26 (
                id TEXT PRIMARY KEY, name TEXT NOT NULL,
                is_directory INTEGER NOT NULL, content_hash TEXT NOT NULL DEFAULT '',
                state TEXT NOT NULL CHECK(state IN ('staging', 'prepared', 'ready', 'replacing', 'deleting', 'deleted')),
                pending_hash TEXT NOT NULL DEFAULT '', trash_entry TEXT NOT NULL DEFAULT '',
                version_of TEXT NOT NULL DEFAULT '', version_hash TEXT NOT NULL DEFAULT ''))SQL"),
            QStringLiteral("INSERT INTO workspace_documents_v26(id, name, is_directory, content_hash, state) "
                           "SELECT id, name, is_directory, content_hash, state FROM workspace_documents"),
            QStringLiteral("DROP TABLE workspace_documents"),
            QStringLiteral("ALTER TABLE workspace_documents_v26 RENAME TO workspace_documents"),
            QStringLiteral(R"SQL(CREATE TABLE workspace_document_states (
                document_id TEXT NOT NULL, head TEXT NOT NULL,
                kind TEXT NOT NULL CHECK(kind IN ('ancestor', 'preserved')),
                recorded_at INTEGER NOT NULL, PRIMARY KEY(document_id, head)))SQL"),
            QStringLiteral("INSERT INTO workspace_document_states(document_id, head, kind, recorded_at) "
                           "SELECT id, content_hash, 'ancestor', 0 FROM workspace_documents "
                           "WHERE state = 'ready' AND content_hash != ''"),
            QStringLiteral("PRAGMA user_version = 26")
        };
        for (const auto& statement : statements) {
            if (!migration.exec(statement)) {
                qWarning() << "DataStore: migration 26 failed:" << migration.lastError().text();
                m_db.rollback();
                return false;
            }
        }
        if (!m_db.commit()) { m_db.rollback(); return false; }
        currentVersion = 26;
    }

    // Migration 27: synced page-tree placement for copied Markdown files edited as pages.
    if (currentVersion < 27) {
        if (!m_db.transaction()) return false;
        QSqlQuery migration(m_db);
        const QStringList statements{
            QStringLiteral("ALTER TABLE workspace_documents ADD COLUMN placement_notebook_id TEXT NOT NULL DEFAULT ''"),
            QStringLiteral("ALTER TABLE workspace_documents ADD COLUMN placement_parent_id TEXT NOT NULL DEFAULT ''"),
            QStringLiteral("ALTER TABLE workspace_documents ADD COLUMN placement_sort_order INTEGER NOT NULL DEFAULT 0"),
            QStringLiteral("ALTER TABLE workspace_documents ADD COLUMN placement_updated_at TEXT NOT NULL DEFAULT ''"),
            QStringLiteral("PRAGMA user_version = 27")
        };
        for (const auto& statement : statements) {
            if (!migration.exec(statement)) {
                qWarning() << "DataStore: migration 27 failed:" << migration.lastError().text();
                m_db.rollback();
                return false;
            }
        }
        if (!m_db.commit()) { m_db.rollback(); return false; }
        currentVersion = 27;
    }

    // Migration 28: synced per-page full-width editor layout.
    if (currentVersion < 28) {
        if (!m_db.transaction()) return false;
        QSet<QString> columns;
        QSqlQuery info(m_db);
        if (info.exec(QStringLiteral("PRAGMA table_info(pages)"))) {
            while (info.next()) columns.insert(info.value(1).toString());
        }
        info.finish();
        QSqlQuery migration(m_db);
        const bool ok = (columns.contains(QStringLiteral("full_width"))
                         || migration.exec(QStringLiteral("ALTER TABLE pages ADD COLUMN full_width INTEGER NOT NULL DEFAULT 0")))
            && migration.exec(QStringLiteral("PRAGMA user_version = 28"));
        if (!ok) {
            qWarning() << "DataStore: migration 28 failed:" << migration.lastError().text();
            m_db.rollback();
            return false;
        }
        if (!m_db.commit()) { m_db.rollback(); return false; }
        currentVersion = 28;
    }

    // Migration 29: page trash. Deleted pages move here (with their child pages, as one item keyed
    // by trash_root_id) instead of being erased, and keep their history until purged.
    if (currentVersion < 29) {
        if (!m_db.transaction()) return false;
        QSqlQuery migration(m_db);
        const QStringList statements{
            QStringLiteral(R"SQL(CREATE TABLE trashed_pages (
                id TEXT PRIMARY KEY,
                notebook_id TEXT NOT NULL DEFAULT '',
                title TEXT NOT NULL DEFAULT 'Untitled',
                icon TEXT NOT NULL DEFAULT '📄',
                parent_id TEXT,
                content_markdown TEXT NOT NULL DEFAULT '',
                full_width INTEGER NOT NULL DEFAULT 0,
                depth INTEGER DEFAULT 0,
                sort_order INTEGER DEFAULT 0,
                last_synced_at TEXT DEFAULT '',
                last_synced_title TEXT DEFAULT '',
                last_synced_content_markdown TEXT NOT NULL DEFAULT '',
                created_by TEXT NOT NULL DEFAULT '',
                last_updated_by TEXT NOT NULL DEFAULT '',
                created_at TEXT,
                updated_at TEXT,
                trash_root_id TEXT NOT NULL,
                trashed_at TEXT NOT NULL))SQL"),
            QStringLiteral("CREATE INDEX idx_trashed_pages_root ON trashed_pages(trash_root_id)"),
            // History now follows the page into trash and is removed when the page is purged.
            QStringLiteral("DROP TRIGGER IF EXISTS delete_page_history"),
            QStringLiteral("PRAGMA user_version = 29")
        };
        for (const auto& statement : statements) {
            if (!migration.exec(statement)) {
                qWarning() << "DataStore: migration 29 failed:" << migration.lastError().text();
                m_db.rollback();
                return false;
            }
        }
        if (!m_db.commit()) { m_db.rollback(); return false; }
        currentVersion = 29;
    }

    qDebug() << "DataStore: Migrations complete. Schema version:" << currentVersion;
    emit schemaVersionChanged();
    return true;
}

bool DataStore::exportNotebooks(const QVariantList& notebookIds,
                                const QUrl& destinationFolder,
                                const QString& format) {
    return exportNotebooks(notebookIds, destinationFolder, format, false);
}

bool DataStore::exportNotebooks(const QVariantList& notebookIds,
                                const QUrl& destinationFolder,
                                const QString& format,
                                bool includeAttachments) {
    if (!m_ready) {
        emit error(tr("Export failed: database not initialized"));
        return false;
    }

    const auto normalizedFormat = normalize_export_format(format);
    if (normalizedFormat.isEmpty()) {
        emit error(tr("Export failed: unsupported format"));
        return false;
    }

    if (!destinationFolder.isValid() || !destinationFolder.isLocalFile()) {
        emit error(tr("Export failed: destination must be a local folder"));
        return false;
    }

    const auto rootPath = QDir(destinationFolder.toLocalFile()).absolutePath();
    if (rootPath.isEmpty()) {
        emit error(tr("Export failed: invalid destination folder"));
        return false;
    }
    if (!QDir().mkpath(rootPath)) {
        emit error(tr("Export failed: could not create destination folder"));
        return false;
    }

    const auto resolvedNotebookIds = [&]() -> QStringList {
        if (!notebookIds.isEmpty()) {
            QStringList ids;
            ids.reserve(notebookIds.size());
            for (const auto& v : notebookIds) {
                const auto id = v.toString();
                if (!id.isEmpty()) ids.append(id);
            }
            return ids;
        }
        const auto notebooks = getAllNotebooks();
        QStringList ids;
        ids.reserve(notebooks.size());
        for (const auto& entry : notebooks) {
            const auto nb = entry.toMap();
            const auto id = nb.value(QStringLiteral("notebookId")).toString();
            if (!id.isEmpty()) ids.append(id);
        }
        return ids;
    }();

    const auto extension = (normalizedFormat == QStringLiteral("html")) ? QStringLiteral("html") : QStringLiteral("md");

    QSet<QString> usedNotebookDirNames;
    QJsonArray notebooksJson;
    QJsonArray pagesJson;
    QJsonArray attachmentsJson;

    for (const auto& notebookId : resolvedNotebookIds) {
        const auto nb = getNotebook(notebookId);
        const auto notebookNameRaw = nb.value(QStringLiteral("name")).toString();
        const auto notebookName = sanitize_export_component(notebookNameRaw).isEmpty()
            ? QStringLiteral("Notebook")
            : sanitize_export_component(notebookNameRaw);

        const auto notebookDirName = unique_with_counter_suffix(notebookName, usedNotebookDirNames);
        usedNotebookDirNames.insert(notebookDirName);
        const auto notebookDirPath = QDir(rootPath).filePath(notebookDirName);
        if (!QDir().mkpath(notebookDirPath)) {
            emit error(tr("Export failed: could not create notebook folder"));
            return false;
        }

        {
            QJsonObject nbObj;
            nbObj.insert(QStringLiteral("notebookId"), notebookId);
            nbObj.insert(QStringLiteral("name"), notebookNameRaw);
            nbObj.insert(QStringLiteral("folder"), notebookDirName);
            notebooksJson.append(nbObj);
        }

        QSqlQuery q(m_db);
        q.prepare(R"SQL(
            SELECT id, title, content_markdown, sort_order, created_at
            FROM pages
            WHERE notebook_id = ?
            ORDER BY sort_order, created_at
        )SQL");
        q.addBindValue(notebookId);
        if (!q.exec()) {
            emit error(tr("Export failed: could not query pages"));
            return false;
        }

        struct PageRow {
            QString pageId;
            QString title;
            QString markdown;
            int sortOrder = 0;
        };

        QList<PageRow> pages;
        QSet<QString> attachmentIds;

        while (q.next()) {
            PageRow row;
            row.pageId = q.value(0).toString();
            row.title = normalize_title(q.value(1));
            row.markdown = q.value(2).toString();
            row.sortOrder = q.value(3).toInt();
            pages.append(row);
            if (includeAttachments) {
                attachmentIds.unite(collect_attachment_ids_from_markdown(row.markdown));
            }
        }

        QHash<QString, QString> attachmentIdToRelativePath;
        if (includeAttachments && !attachmentIds.isEmpty()) {
            const auto attachmentsDirPath = QDir(notebookDirPath).filePath(QStringLiteral("attachments"));
            if (!QDir().mkpath(attachmentsDirPath)) {
                emit error(tr("Export failed: could not create attachments folder"));
                return false;
            }

            QSqlQuery a(m_db);
            a.prepare(QStringLiteral("SELECT mime_type, file_name FROM attachments WHERE id = ?"));

            for (const auto& attachmentId : attachmentIds) {
                a.bindValue(0, attachmentId);
                if (!a.exec() || !a.next()) {
                    emit error(tr("Export failed: missing attachment %1").arg(attachmentId));
                    return false;
                }
                const auto mime = a.value(0).toString();
                const auto fileName = a.value(1).toString().isEmpty() ? attachmentId : a.value(1).toString();

                const auto srcPath = attachmentFilePath(fileName);
                const auto bytes = read_file_bytes(srcPath);
                if (!bytes || bytes->isEmpty()) {
                    emit error(tr("Export failed: missing attachment file %1").arg(attachmentId));
                    return false;
                }

                const auto ext = attachment_extension_for_mime(mime);
                const auto outFileName = attachmentId + QLatin1Char('.') + ext;
                const auto dstPath = QDir(attachmentsDirPath).filePath(outFileName);
                if (!write_bytes_atomic(dstPath, *bytes)) {
                    emit error(tr("Export failed: could not write attachment %1").arg(attachmentId));
                    return false;
                }

                attachmentIdToRelativePath.insert(attachmentId, QStringLiteral("attachments/%1").arg(outFileName));
                {
                    QJsonObject aObj;
                    aObj.insert(QStringLiteral("attachmentId"), attachmentId);
                    aObj.insert(QStringLiteral("mimeType"), mime);
                    aObj.insert(QStringLiteral("file"), notebookDirName + QStringLiteral("/attachments/") + outFileName);
                    attachmentsJson.append(aObj);
                }
                a.finish();
            }
        }

        const auto pageIdToFileName = [&]() -> QHash<QString, QString> {
            QHash<QString, QString> out;
            out.reserve(pages.size());
            QSet<QString> usedFileNames;
            for (const auto& row : pages) {
                const auto pageId = row.pageId;
                const auto title = row.title;
                const auto fileTitle = sanitize_export_component(title).isEmpty()
                    ? QStringLiteral("Untitled")
                    : sanitize_export_component(title);
                const auto fileName = unique_file_name_for_stem(fileTitle, extension, usedFileNames);
                usedFileNames.insert(fileName);
                out.insert(pageId, fileName);

                QJsonObject pObj;
                pObj.insert(QStringLiteral("pageId"), pageId);
                pObj.insert(QStringLiteral("notebookId"), notebookId);
                pObj.insert(QStringLiteral("title"), title);
                pObj.insert(QStringLiteral("sortOrder"), row.sortOrder);
                pObj.insert(QStringLiteral("file"), notebookDirName + QLatin1Char('/') + fileName);
                pagesJson.append(pObj);
            }
            return out;
        }();

        for (const auto& row : pages) {
            const auto pageId = row.pageId;
            const auto title = row.title;
            const auto markdown = includeAttachments
                ? rewrite_attachment_urls_in_markdown(row.markdown, attachmentIdToRelativePath)
                : row.markdown;

            const auto fileName = pageIdToFileName.value(pageId);
            const auto filePath = QDir(notebookDirPath).filePath(fileName);

            const auto payload = (normalizedFormat == QStringLiteral("html"))
                ? html_document_for_page(title, markdown, pageId, notebookId, pageIdToFileName, pageTitles())
                : (markdown.endsWith(QLatin1Char('\n')) ? markdown : (markdown + QLatin1Char('\n')));

            QString err;
            if (!write_text_file(filePath, payload, &err)) {
                emit error(tr("Export failed: %1").arg(err));
                return false;
            }
        }
    }

    {
        QJsonObject manifest;
        manifest.insert(QStringLiteral("version"), 1);
        manifest.insert(QStringLiteral("format"), normalizedFormat);
        manifest.insert(QStringLiteral("includeAttachments"), includeAttachments);
        manifest.insert(QStringLiteral("notebooks"), notebooksJson);
        manifest.insert(QStringLiteral("pages"), pagesJson);
        manifest.insert(QStringLiteral("attachments"), attachmentsJson);

        const auto outPath = QDir(rootPath).filePath(QStringLiteral("zinc-export.json"));
        const auto bytes = QJsonDocument(manifest).toJson(QJsonDocument::Indented);
        QString err;
        if (!write_text_file(outPath, QString::fromUtf8(bytes), &err)) {
            emit error(tr("Export failed: %1").arg(err));
            return false;
        }
    }

    return true;
}

DataStore::NotebookDirectExportResult DataStore::exportNotebookDirect(const QString& notebookId,
                                                                      const QString& destinationDir,
                                                                      const QString& format,
                                                                      bool includeAttachments) {
    NotebookDirectExportResult result;

    if (!m_ready) {
        result.error = QStringLiteral("Export failed: database not initialized"); // i18n-ignore: daemon auto-export diagnostic
        return result;
    }
    if (notebookId.trimmed().isEmpty()) {
        result.error = QStringLiteral("Export failed: notebook id is empty"); // i18n-ignore: daemon auto-export diagnostic
        return result;
    }
    const auto nb = getNotebook(notebookId);
    if (nb.isEmpty()) {
        result.error = QStringLiteral("Export failed: notebook not found: %1").arg(notebookId); // i18n-ignore: daemon auto-export diagnostic
        return result;
    }
    const auto normalizedFormat = normalize_export_format(format);
    if (normalizedFormat.isEmpty()) {
        result.error = QStringLiteral("Export failed: unsupported format: %1").arg(format); // i18n-ignore: daemon auto-export diagnostic
        return result;
    }
    if (destinationDir.trimmed().isEmpty()) {
        result.error = QStringLiteral("Export failed: invalid destination folder"); // i18n-ignore: daemon auto-export diagnostic
        return result;
    }

    const auto rootPath = QDir(destinationDir).absolutePath();
    if (rootPath.isEmpty()) {
        result.error = QStringLiteral("Export failed: invalid destination folder"); // i18n-ignore: daemon auto-export diagnostic
        return result;
    }
    if (!QDir().mkpath(rootPath)) {
        result.error = QStringLiteral("Export failed: could not create destination folder: %1").arg(rootPath); // i18n-ignore: daemon auto-export diagnostic
        return result;
    }

    const auto writeBytesIfChanged = [&](const QString& filePath, const QByteArray& bytes, bool* wrote) -> bool {
        const QFileInfo info(filePath);
        if (info.exists() && info.isFile() && !info.isSymLink() && info.size() == bytes.size()) {
            const auto existing = read_file_bytes(filePath);
            if (existing && *existing == bytes) {
                if (wrote) *wrote = false;
                return true;
            }
        }
        if (!write_bytes_atomic(filePath, bytes)) {
            return false;
        }
        if (wrote) *wrote = true;
        return true;
    };

    QSqlQuery q(m_db);
    q.prepare(R"SQL(
        SELECT id, title, content_markdown, sort_order, created_at
        FROM pages
        WHERE notebook_id = ?
        ORDER BY sort_order, created_at, id
    )SQL");
    q.addBindValue(notebookId);
    if (!q.exec()) {
        result.error = QStringLiteral("Export failed: could not query pages: %1").arg(q.lastError().text()); // i18n-ignore: daemon auto-export diagnostic
        return result;
    }

    struct PageRow {
        QString pageId;
        QString title;
        QString markdown;
    };

    QList<PageRow> pages;
    QSet<QString> attachmentIdSet;
    while (q.next()) {
        PageRow row;
        row.pageId = q.value(0).toString();
        row.title = normalize_title(q.value(1));
        row.markdown = q.value(2).toString();
        pages.append(row);
        if (includeAttachments) {
            attachmentIdSet.unite(collect_attachment_ids_from_markdown(row.markdown));
        }
    }

    QStringList managedFiles;
    int filesWritten = 0;
    int filesUnchanged = 0;

    QHash<QString, QString> attachmentIdToRelativePath;
    if (includeAttachments && !attachmentIdSet.isEmpty()) {
        QStringList sortedAttachmentIds = attachmentIdSet.values();
        sortedAttachmentIds.sort();

        const auto attachmentsDirPath = QDir(rootPath).filePath(QStringLiteral("attachments"));
        if (!QDir().mkpath(attachmentsDirPath)) {
            result.error = QStringLiteral("Export failed: could not create attachments folder: %1").arg(attachmentsDirPath); // i18n-ignore: daemon auto-export diagnostic
            return result;
        }

        QSqlQuery a(m_db);
        a.prepare(QStringLiteral("SELECT mime_type, file_name FROM attachments WHERE id = ?"));

        for (const auto& attachmentId : sortedAttachmentIds) {
            a.bindValue(0, attachmentId);
            if (!a.exec() || !a.next()) {
                result.error = QStringLiteral("Export failed: missing attachment %1").arg(attachmentId); // i18n-ignore: daemon auto-export diagnostic
                return result;
            }
            const auto mime = a.value(0).toString();
            const auto fileName = a.value(1).toString().isEmpty() ? attachmentId : a.value(1).toString();
            a.finish();

            const auto srcPath = attachmentFilePath(fileName);
            const auto bytes = read_file_bytes(srcPath);
            if (!bytes || bytes->isEmpty()) {
                result.error = QStringLiteral("Export failed: missing attachment file %1").arg(attachmentId); // i18n-ignore: daemon auto-export diagnostic
                return result;
            }

            const auto ext = attachment_extension_for_mime(mime);
            const auto outFileName = attachmentId + QLatin1Char('.') + ext;
            const auto relPath = QStringLiteral("attachments/%1").arg(outFileName);
            const auto dstPath = QDir(attachmentsDirPath).filePath(outFileName);
            bool wrote = false;
            if (!writeBytesIfChanged(dstPath, *bytes, &wrote)) {
                result.error = QStringLiteral("Export failed: could not write attachment %1").arg(attachmentId); // i18n-ignore: daemon auto-export diagnostic
                return result;
            }
            if (wrote) ++filesWritten;
            else ++filesUnchanged;

            attachmentIdToRelativePath.insert(attachmentId, relPath);
            managedFiles.append(relPath);
        }
    }

    const auto extension = (normalizedFormat == QStringLiteral("html")) ? QStringLiteral("html") : QStringLiteral("md");
    QHash<QString, QString> pageIdToFileName;
    pageIdToFileName.reserve(pages.size());
    QSet<QString> usedFileNames;
    for (const auto& row : pages) {
        const auto sanitized = sanitize_export_component(row.title);
        const auto stem = sanitized.isEmpty() ? QStringLiteral("Untitled") : sanitized; // i18n-ignore: exported filename fallback
        const auto fileName = unique_file_name_for_stem(stem, extension, usedFileNames);
        usedFileNames.insert(fileName);
        pageIdToFileName.insert(row.pageId, fileName);
    }

    const auto allPageTitles = (normalizedFormat == QStringLiteral("html")) ? pageTitles() : QVariantMap{};

    for (const auto& row : pages) {
        const auto markdown = includeAttachments
            ? rewrite_attachment_urls_in_markdown(row.markdown, attachmentIdToRelativePath)
            : row.markdown;

        const auto fileName = pageIdToFileName.value(row.pageId);
        const auto filePath = QDir(rootPath).filePath(fileName);

        const auto payloadText = (normalizedFormat == QStringLiteral("html"))
            ? html_document_for_page(row.title, markdown, row.pageId, notebookId, pageIdToFileName, allPageTitles)
            : (markdown.endsWith(QLatin1Char('\n')) ? markdown : (markdown + QLatin1Char('\n')));
        const auto payloadBytes = payloadText.toUtf8();

        bool wrote = false;
        if (!writeBytesIfChanged(filePath, payloadBytes, &wrote)) {
            result.error = QStringLiteral("Export failed: could not write file %1").arg(filePath); // i18n-ignore: daemon auto-export diagnostic
            return result;
        }
        if (wrote) ++filesWritten;
        else ++filesUnchanged;

        managedFiles.append(fileName);
    }

    managedFiles.sort();
    result.ok = true;
    result.managedFiles = managedFiles;
    result.pageCount = pages.size();
    result.attachmentCount = attachmentIdToRelativePath.size();
    result.filesWritten = filesWritten;
    result.filesUnchanged = filesUnchanged;
    return result;
}

bool DataStore::importNotebooks(const QUrl& sourceFolder,
                                const QString& format,
                                bool replaceExisting) {
    if (!m_ready) {
        emit error(tr("Import failed: database not initialized"));
        return false;
    }

    const auto normalizedFormat = normalize_import_format(format);
    if (normalizedFormat.isEmpty()) {
        emit error(tr("Import failed: unsupported format"));
        return false;
    }

    if (!sourceFolder.isValid() || !sourceFolder.isLocalFile()) {
        emit error(tr("Import failed: source must be a local folder"));
        return false;
    }

    const auto rootPath = QDir(sourceFolder.toLocalFile()).absolutePath();
    if (rootPath.isEmpty()) {
        emit error(tr("Import failed: invalid source folder"));
        return false;
    }
    if (!QDir(rootPath).exists()) {
        emit error(tr("Import failed: source folder does not exist"));
        return false;
    }

    if (normalizedFormat == QStringLiteral("notion")) {
        qInfo() << "DataStore: Notion import started from" << rootPath
                << "replaceExisting=" << replaceExisting;
        emit importProgress(tr("Scanning Notion export..."));
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);

        if (replaceExisting) {
            if (!resetDatabase()) {
                emit error(tr("Import failed: could not reset database"));
                return false;
            }
        }

        const auto now = now_timestamp_utc();
        const QDir rootDir(rootPath);

        struct NotionEntry {
            QString absPath;
            QString relPath;
            QString dirRelPath;
            QString extension;
            QString title;
            QString pageId;
        };

        QVector<NotionEntry> entries;
        QDirIterator filesIt(rootPath, QDir::Files, QDirIterator::Subdirectories);
        while (filesIt.hasNext()) {
            const QFileInfo info(filesIt.next());
            const auto rel = notion_normalize_relative_path(rootDir.relativeFilePath(info.absoluteFilePath()));
            if (rel.isEmpty()) continue;

            const auto ext = info.suffix().trimmed().toLower();
            if (!is_notion_page_extension(ext)) continue;
            if (rel.compare(QStringLiteral("index.html"), Qt::CaseInsensitive) == 0) continue;
            if (ext == QStringLiteral("csv") &&
                info.completeBaseName().endsWith(QStringLiteral("_all"), Qt::CaseInsensitive)) {
                continue;
            }

            auto title = strip_notion_export_suffix(info.completeBaseName()).trimmed();
            if (title.isEmpty()) title = info.completeBaseName().trimmed();
            if (title.isEmpty()) title = QStringLiteral("Untitled");

            const auto dirRel = notion_normalize_relative_path(QFileInfo(rel).path());
            entries.push_back(NotionEntry{
                .absPath = info.absoluteFilePath(),
                .relPath = rel,
                .dirRelPath = (dirRel == QStringLiteral(".")) ? QString{} : dirRel,
                .extension = ext,
                .title = title,
            });
        }

        if (entries.isEmpty()) {
            qWarning() << "DataStore: Notion import found no page-like files in" << rootPath;
            emit error(tr("Import failed: no Notion pages found"));
            return false;
        }

        std::sort(entries.begin(), entries.end(), [](const NotionEntry& a, const NotionEntry& b) {
            return a.relPath.toLower() < b.relPath.toLower();
        });
        qInfo() << "DataStore: Notion import discovered" << entries.size() << "page files";

        QSet<QString> existingNotebookNames;
        {
            const auto existing = getAllNotebooks();
            for (const auto& v : existing) {
                const auto nb = v.toMap();
                existingNotebookNames.insert(nb.value(QStringLiteral("name")).toString());
            }
        }

        const auto desiredName = [&]() -> QString {
            const auto workspace = notion_workspace_name_from_index_html(rootPath).trimmed();
            if (!workspace.isEmpty()) return workspace;
            const auto base = QFileInfo(rootPath).fileName().trimmed();
            if (!base.isEmpty()) return base;
            //: Notebook a Notion export is imported into when the export has no name
            return tr("Imported Notion");
        }();
        const auto notebookName = unique_notebook_name_for_import(desiredName, existingNotebookNames);
        const auto notebookId = createNotebook(notebookName);
        if (notebookId.isEmpty()) {
            qWarning() << "DataStore: Notion import failed to create notebook name=" << notebookName;
            emit error(tr("Import failed: could not create notebook"));
            return false;
        }
        qInfo() << "DataStore: Notion import target notebook" << notebookName << notebookId;
        emit importProgress(tr("Importing into notebook: %1").arg(notebookName));
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);

        QHash<QString, QString> replacementByRelativePath;
        replacementByRelativePath.reserve(entries.size());
        for (auto& entry : entries) {
            entry.pageId = QUuid::createUuid().toString(QUuid::WithoutBraces);
            replacementByRelativePath.insert(entry.relPath, QStringLiteral("zinc://page/") + entry.pageId);
        }

        QHash<QString, int> ownerPriority;
        QHash<QString, QString> ownerByDirectory;
        for (const auto& entry : entries) {
            const auto candidateDir = notion_normalize_relative_path(
                entry.dirRelPath.isEmpty()
                    ? entry.title
                    : QDir(entry.dirRelPath).filePath(entry.title));
            if (candidateDir.isEmpty()) continue;
            if (!QDir(rootPath).exists(candidateDir)) continue;

            const int priority = (entry.extension == QStringLiteral("csv")) ? 1 : 2;
            if (ownerPriority.value(candidateDir, -1) > priority) continue;
            ownerPriority.insert(candidateDir, priority);
            ownerByDirectory.insert(candidateDir, entry.pageId);
        }
        qInfo() << "DataStore: Notion import directory owners mapped" << ownerByDirectory.size();

        {
            constexpr int kNotionAttachmentBatchSize = 64;
            int importedAttachmentCount = 0;
            QVariantList attachmentUpdates;
            attachmentUpdates.reserve(kNotionAttachmentBatchSize);
            QDirIterator mediaIt(rootPath, QDir::Files, QDirIterator::Subdirectories);
            while (mediaIt.hasNext()) {
                const QFileInfo info(mediaIt.next());
                const auto ext = info.suffix().trimmed().toLower();
                if (!is_notion_attachment_extension(ext)) continue;

                const auto bytes = read_file_bytes(info.absoluteFilePath());
                if (!bytes || bytes->isEmpty()) continue;

                const auto attachmentId = QUuid::createUuid().toString(QUuid::WithoutBraces);
                QVariantMap a;
                a.insert(QStringLiteral("attachmentId"), attachmentId);
                a.insert(QStringLiteral("mimeType"), mime_from_extension(ext));
                a.insert(QStringLiteral("dataBase64"), QString::fromLatin1(bytes->toBase64()));
                a.insert(QStringLiteral("updatedAt"), now);
                attachmentUpdates.append(a);

                const auto rel = notion_normalize_relative_path(rootDir.relativeFilePath(info.absoluteFilePath()));
                replacementByRelativePath.insert(rel, QStringLiteral("image://attachments/") + attachmentId);

                if (attachmentUpdates.size() >= kNotionAttachmentBatchSize) {
                    importedAttachmentCount += attachmentUpdates.size();
                    applyAttachmentUpdates(attachmentUpdates);
                    attachmentUpdates.clear();
                }
            }
            if (!attachmentUpdates.isEmpty()) {
                importedAttachmentCount += attachmentUpdates.size();
                applyAttachmentUpdates(attachmentUpdates);
            }
            qInfo() << "DataStore: Notion import stored attachments count=" << importedAttachmentCount;
        }

        QHash<QString, int> depthByPageId;
        QHash<QString, int> nextSortByParent;
        if (!m_db.transaction()) {
            emit error(tr("Import failed: could not start page import transaction"));
            return false;
        }
        QSqlQuery pageUpsertQuery(m_db);
        if (!prepare_import_page_upsert_query(pageUpsertQuery)) {
            m_db.rollback();
            emit error(tr("Import failed: could not prepare page import query"));
            return false;
        }

        int processed = 0;
        for (const auto& entry : entries) {
            ++processed;
            const auto progress = tr("Importing %1/%2: %3")
                                      .arg(processed)
                                      .arg(entries.size())
                                      .arg(entry.relPath);
            emit importProgress(progress);
            qInfo().noquote() << "DataStore:" << progress;
            QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);

            QFile f(entry.absPath);
            if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
                qWarning() << "DataStore: Notion import failed to open file" << entry.absPath
                           << "error=" << f.errorString();
                m_db.rollback();
                emit error(tr("Import failed: could not read Notion file"));
                return false;
            }
            auto markdown = QString::fromUtf8(f.readAll());
            if (entry.extension == QStringLiteral("html") || entry.extension == QStringLiteral("htm")) {
                if (const auto embedded = extract_embedded_markdown_from_zinc_html(markdown); embedded) {
                    markdown = *embedded;
                }
            } else if (entry.extension == QStringLiteral("csv")) {
                markdown = notion_csv_to_markdown_table(markdown);
            }

            markdown = notion_rewrite_internal_links(markdown, entry.dirRelPath, replacementByRelativePath);

            const auto parentId = ownerByDirectory.value(entry.dirRelPath);
            const auto depth = parentId.isEmpty() ? 0 : (depthByPageId.value(parentId, 0) + 1);
            const auto sortOrder = nextSortByParent.value(parentId, 0);
            nextSortByParent.insert(parentId, sortOrder + 1);
            depthByPageId.insert(entry.pageId, depth);

            if (!upsert_import_page(pageUpsertQuery,
                                    entry.pageId,
                                    notebookId,
                                    entry.title,
                                    parentId,
                                    markdown,
                                    depth,
                                    sortOrder,
                                    now)) {
                m_db.rollback();
                emit error(tr("Import failed: could not save imported Notion page"));
                return false;
            }
            qInfo() << "DataStore: Notion import saved page"
                    << "title=" << entry.title
                    << "id=" << entry.pageId
                    << "parentId=" << parentId
                    << "depth=" << depth;
        }
        if (!m_db.commit()) {
            m_db.rollback();
            emit error(tr("Import failed: could not commit page import transaction"));
            return false;
        }

        qInfo() << "DataStore: Notion import completed pages=" << processed;
        emit pagesChanged();
        emit importProgress(tr("Import complete."));
        return true;
    }

    QFile manifestFile(QDir(rootPath).filePath(QStringLiteral("zinc-export.json")));
    QJsonObject manifest;
    if (manifestFile.exists()) {
        if (!manifestFile.open(QIODevice::ReadOnly)) {
            emit error(tr("Import failed: could not read zinc-export.json"));
            return false;
        }
        const auto doc = QJsonDocument::fromJson(manifestFile.readAll());
        if (!doc.isObject()) {
            emit error(tr("Import failed: invalid zinc-export.json"));
            return false;
        }
        manifest = doc.object();
    } else if (normalizedFormat == QStringLiteral("auto")) {
        emit error(tr("Import failed: missing zinc-export.json"));
        return false;
    }

    const auto manifestFormat = manifest.value(QStringLiteral("format")).toString().trimmed().toLower();
    const auto resolvedFormat = [&]() -> QString {
        if (!manifestFormat.isEmpty()) {
            return normalize_export_format(manifestFormat);
        }
        if (normalizedFormat == QStringLiteral("auto")) {
            return {};
        }
        return normalizedFormat;
    }();
    if (resolvedFormat.isEmpty()) {
        emit error(tr("Import failed: could not determine format"));
        return false;
    }

    if (replaceExisting) {
        if (!resetDatabase()) {
            emit error(tr("Import failed: could not reset database"));
            return false;
        }
    }

    const auto now = now_timestamp_utc();

    struct ReadPageMarkdownResult {
        bool ok = false;
        bool missingEmbeddedMarkdown = false;
        QString markdown;
    };

    const auto read_markdown_from_file = [&](const QString& absPath) -> ReadPageMarkdownResult {
        QFile f(absPath);
        if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
            return {};
        }
        const auto rawText = QString::fromUtf8(f.readAll());
        if (resolvedFormat == QStringLiteral("markdown")) {
            return {.ok = true, .missingEmbeddedMarkdown = false, .markdown = rawText};
        }
        if (resolvedFormat == QStringLiteral("html")) {
            const auto extracted = extract_embedded_markdown_from_zinc_html(rawText);
            if (!extracted) {
                return {.ok = true, .missingEmbeddedMarkdown = true, .markdown = {}};
            }
            return {.ok = true, .missingEmbeddedMarkdown = false, .markdown = *extracted};
        }
        return {};
    };

    const bool hasManifest = manifestFile.exists();
    if (hasManifest) {
        const auto notebooksArr = manifest.value(QStringLiteral("notebooks")).toArray();
        const auto pagesArr = manifest.value(QStringLiteral("pages")).toArray();
        const auto attachmentsArr = manifest.value(QStringLiteral("attachments")).toArray();

        QSet<QString> existingNotebookNames;
        {
            const auto existing = getAllNotebooks();
            for (const auto& v : existing) {
                const auto nb = v.toMap();
                existingNotebookNames.insert(nb.value(QStringLiteral("name")).toString());
            }
        }

        QHash<QString, QString> notebookIdMap;
        notebookIdMap.reserve(notebooksArr.size());
        if (replaceExisting) {
            QVariantList notebookUpdates;
            notebookUpdates.reserve(notebooksArr.size());
            int sortOrder = 0;
            for (const auto& v : notebooksArr) {
                const auto obj = v.toObject();
                const auto notebookId = obj.value(QStringLiteral("notebookId")).toString();
                if (notebookId.isEmpty()) continue;
                QVariantMap nb;
                nb.insert(QStringLiteral("notebookId"), notebookId);
                nb.insert(QStringLiteral("name"), obj.value(QStringLiteral("name")).toString());
                nb.insert(QStringLiteral("sortOrder"), sortOrder++);
                nb.insert(QStringLiteral("updatedAt"), now);
                notebookUpdates.append(nb);
                notebookIdMap.insert(notebookId, notebookId);
            }
            if (!notebookUpdates.isEmpty()) {
                applyNotebookUpdates(notebookUpdates);
            }
        } else {
            for (const auto& v : notebooksArr) {
                const auto obj = v.toObject();
                const auto oldId = obj.value(QStringLiteral("notebookId")).toString();
                if (oldId.isEmpty()) continue;

                const auto desired = obj.value(QStringLiteral("name")).toString();
                const auto uniqueName = unique_notebook_name_for_import(desired, existingNotebookNames);
                existingNotebookNames.insert(uniqueName);

                const auto newId = createNotebook(uniqueName);
                if (newId.isEmpty()) {
                    emit error(tr("Import failed: could not create notebook"));
                    return false;
                }
                notebookIdMap.insert(oldId, newId);
            }
        }

        // Precompute page id mapping for duplicate imports so internal links can be rewritten.
        QHash<QString, QString> pageIdMap;
        pageIdMap.reserve(pagesArr.size());
        for (const auto& v : pagesArr) {
            const auto obj = v.toObject();
            const auto oldPageId = obj.value(QStringLiteral("pageId")).toString();
            if (oldPageId.isEmpty()) continue;
            pageIdMap.insert(oldPageId,
                             replaceExisting ? oldPageId : QUuid::createUuid().toString(QUuid::WithoutBraces));
        }

        QHash<QString, QString> attachmentIdMap;
        attachmentIdMap.reserve(attachmentsArr.size());

        QVariantList attachmentUpdates;
        attachmentUpdates.reserve(attachmentsArr.size());
        for (const auto& v : attachmentsArr) {
            const auto obj = v.toObject();
            const auto oldId = obj.value(QStringLiteral("attachmentId")).toString();
            const auto mimeType = obj.value(QStringLiteral("mimeType")).toString();
            const auto rel = obj.value(QStringLiteral("file")).toString();
            if (oldId.isEmpty() || mimeType.isEmpty() || rel.isEmpty()) continue;

            const auto abs = safe_resolve_export_relative_path(rootPath, rel);
            if (abs.isEmpty()) {
                emit error(tr("Import failed: invalid attachment path"));
                return false;
            }
            const auto bytes = read_file_bytes(abs);
            if (!bytes || bytes->isEmpty()) {
                emit error(tr("Import failed: missing attachment file %1").arg(oldId));
                return false;
            }

            const auto newId = replaceExisting ? oldId : QUuid::createUuid().toString(QUuid::WithoutBraces);
            attachmentIdMap.insert(oldId, newId);

            QVariantMap a;
            a.insert(QStringLiteral("attachmentId"), newId);
            a.insert(QStringLiteral("mimeType"), mimeType);
            a.insert(QStringLiteral("dataBase64"), QString::fromLatin1(bytes->toBase64()));
            a.insert(QStringLiteral("updatedAt"), now);
            attachmentUpdates.append(a);
        }
        if (!attachmentUpdates.isEmpty()) {
            applyAttachmentUpdates(attachmentUpdates);
        }

        if (!m_db.transaction()) {
            emit error(tr("Import failed: could not start page import transaction"));
            return false;
        }
        QSqlQuery pageUpsertQuery(m_db);
        if (!prepare_import_page_upsert_query(pageUpsertQuery)) {
            m_db.rollback();
            emit error(tr("Import failed: could not prepare page import query"));
            return false;
        }

        for (const auto& v : pagesArr) {
            const auto obj = v.toObject();
            const auto oldPageId = obj.value(QStringLiteral("pageId")).toString();
            const auto oldNotebookId = obj.value(QStringLiteral("notebookId")).toString();
            const auto title = obj.value(QStringLiteral("title")).toString();
            const auto rel = obj.value(QStringLiteral("file")).toString();
            const auto sortOrder = obj.value(QStringLiteral("sortOrder")).toInt();
            if (oldPageId.isEmpty() || rel.isEmpty()) continue;

            const auto abs = safe_resolve_export_relative_path(rootPath, rel);
            if (abs.isEmpty()) {
                m_db.rollback();
                emit error(tr("Import failed: invalid page path"));
                return false;
            }

            const auto read = read_markdown_from_file(abs);
            if (!read.ok) {
                m_db.rollback();
                emit error(tr("Import failed: could not read page file"));
                return false;
            }
            if (read.missingEmbeddedMarkdown) {
                m_db.rollback();
                emit error(tr("Import failed: HTML file missing embedded markdown"));
                return false;
            }

            auto markdown = read.markdown;

            markdown = rewrite_exported_attachment_paths_to_zinc_urls(markdown);
            markdown = rewrite_zinc_attachment_ids(markdown, attachmentIdMap);
            if (!replaceExisting) {
                markdown = rewrite_zinc_page_links(markdown, pageIdMap);
            }

            const auto newPageId = pageIdMap.value(oldPageId, oldPageId);
            const auto newNotebookId = notebookIdMap.value(oldNotebookId, oldNotebookId);

            if (!upsert_import_page(pageUpsertQuery,
                                    newPageId,
                                    newNotebookId,
                                    title,
                                    QString{},
                                    markdown,
                                    0,
                                    sortOrder,
                                    now)) {
                m_db.rollback();
                emit error(tr("Import failed: could not save imported page"));
                return false;
            }
        }
        if (!m_db.commit()) {
            m_db.rollback();
            emit error(tr("Import failed: could not commit page import transaction"));
            return false;
        }
        emit pagesChanged();

        return true;
    }

    // No manifest: treat the folder as a best-effort import.
    // - Each immediate subfolder becomes a notebook.
    // - Files in that notebook folder become pages.
    // - attachments/ is imported if present and markdown references are rewritten.
    if (normalizedFormat == QStringLiteral("auto")) {
        emit error(tr("Import failed: missing zinc-export.json"));
        return false;
    }

    QSet<QString> existingNotebookNames;
    {
        const auto existing = getAllNotebooks();
        for (const auto& v : existing) {
            const auto nb = v.toMap();
            existingNotebookNames.insert(nb.value(QStringLiteral("name")).toString());
        }
    }

    const auto import_notebook_dir = [&](const QDir& nbDir, const QString& notebookNameRaw) -> bool {
        const auto uniqueName = unique_notebook_name_for_import(notebookNameRaw, existingNotebookNames);
        existingNotebookNames.insert(uniqueName);
        const auto notebookId = createNotebook(uniqueName);
        if (notebookId.isEmpty()) {
            emit error(tr("Import failed: could not create notebook"));
            return false;
        }

        // Attachments (optional)
        QHash<QString, QString> attachmentIdMap;
        {
            const QDir attachmentsDir(nbDir.filePath(QStringLiteral("attachments")));
            if (attachmentsDir.exists()) {
                const auto files = attachmentsDir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot);
                QVariantList attachmentUpdates;
                attachmentUpdates.reserve(files.size());
                for (const auto& info : files) {
                    const auto base = info.baseName();
                    const auto ext = info.suffix();
                    if (base.size() != 36) continue; // expect UUID
                    const auto bytes = read_file_bytes(info.absoluteFilePath());
                    if (!bytes || bytes->isEmpty()) continue;

                    const auto newId = replaceExisting ? base : QUuid::createUuid().toString(QUuid::WithoutBraces);
                    attachmentIdMap.insert(base, newId);

                    QVariantMap a;
                    a.insert(QStringLiteral("attachmentId"), newId);
                    a.insert(QStringLiteral("mimeType"), mime_from_extension(ext));
                    a.insert(QStringLiteral("dataBase64"), QString::fromLatin1(bytes->toBase64()));
                    a.insert(QStringLiteral("updatedAt"), now);
                    attachmentUpdates.append(a);
                }
                if (!attachmentUpdates.isEmpty()) {
                    applyAttachmentUpdates(attachmentUpdates);
                }
            }
        }

        const auto pageFiles = nbDir.entryInfoList(QStringList{QStringLiteral("*.%1").arg(resolvedFormat == QStringLiteral("html") ? "html" : "md")},
                                                   QDir::Files | QDir::NoDotAndDotDot);
        if (!m_db.transaction()) {
            emit error(tr("Import failed: could not start page import transaction"));
            return false;
        }
        QSqlQuery pageUpsertQuery(m_db);
        if (!prepare_import_page_upsert_query(pageUpsertQuery)) {
            m_db.rollback();
            emit error(tr("Import failed: could not prepare page import query"));
            return false;
        }

        int insertedPages = 0;
        for (const auto& info : pageFiles) {
            const auto read = read_markdown_from_file(info.absoluteFilePath());
            if (!read.ok) {
                m_db.rollback();
                emit error(tr("Import failed: could not read page file"));
                return false;
            }
            if (read.missingEmbeddedMarkdown) {
                m_db.rollback();
                emit error(tr("Import failed: HTML file missing embedded markdown"));
                return false;
            }
            auto markdown = read.markdown;

            markdown = rewrite_exported_attachment_paths_to_zinc_urls(markdown);
            markdown = rewrite_zinc_attachment_ids(markdown, attachmentIdMap);

            const auto title = normalize_imported_title_from_filename(info.completeBaseName());
            const auto sortOrder = normalize_imported_sort_order_from_filename(info.completeBaseName());
            const auto pageId = QUuid::createUuid().toString(QUuid::WithoutBraces);

            if (!upsert_import_page(pageUpsertQuery,
                                    pageId,
                                    notebookId,
                                    title,
                                    QString{},
                                    markdown,
                                    0,
                                    sortOrder,
                                    now)) {
                m_db.rollback();
                emit error(tr("Import failed: could not save imported page"));
                return false;
            }
            insertedPages++;
        }
        if (!m_db.commit()) {
            m_db.rollback();
            emit error(tr("Import failed: could not commit page import transaction"));
            return false;
        }
        if (insertedPages > 0) {
            emit pagesChanged();
        }
        return true;
    };

    QDir rootDir(rootPath);
    const auto notebookDirs = rootDir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
    bool importedAny = false;
    for (const auto& dirInfo : notebookDirs) {
        QDir nbDir(dirInfo.absoluteFilePath());
        const auto rawName = strip_legacy_notebook_dir_name(dirInfo.fileName());
        if (import_notebook_dir(nbDir, rawName)) {
            importedAny = true;
        } else {
            return false;
        }
    }

    // If there are no notebook subdirectories, treat the root folder itself as a single notebook.
    if (!importedAny) {
        const auto rawName = QFileInfo(rootPath).fileName().isEmpty() ? QStringLiteral("Imported") : QFileInfo(rootPath).fileName();
        if (!import_notebook_dir(rootDir, rawName)) {
            return false;
        }
        importedAny = true;
    }

    if (!importedAny) {
        emit error(tr("Import failed: no notebooks found"));
        return false;
    }

    return true;
}

QVariantList DataStore::importPagesFromFiles(const QVariantList& fileUrls,
                                             const QString& targetParentPageId,
                                             const QString& targetNotebookId) {
    QVariantList importedPageIds;
    if (!m_ready) {
        emit error(tr("Import failed: database not initialized"));
        return importedPageIds;
    }

    QString resolvedParentId = normalize_parent_id(targetParentPageId);
    QString resolvedNotebookId = targetNotebookId;
    int resolvedDepth = 0;

    if (!resolvedParentId.isEmpty()) {
        QSqlQuery parentQuery(m_db);
        parentQuery.prepare(QStringLiteral("SELECT notebook_id, depth FROM pages WHERE id = ? LIMIT 1"));
        parentQuery.addBindValue(resolvedParentId);
        if (!parentQuery.exec() || !parentQuery.next()) {
            emit error(tr("Import failed: target parent page not found"));
            return importedPageIds;
        }
        resolvedNotebookId = parentQuery.value(0).toString();
        resolvedDepth = parentQuery.value(1).toInt() + 1;
    }

    QSqlQuery siblingQuery(m_db);
    siblingQuery.prepare(QStringLiteral(
        "SELECT sort_order, title FROM pages WHERE notebook_id = ? AND parent_id = ?"));
    siblingQuery.addBindValue(resolvedNotebookId);
    siblingQuery.addBindValue(resolvedParentId);
    if (!siblingQuery.exec()) {
        emit error(tr("Import failed: could not read current pages"));
        return importedPageIds;
    }

    int nextSortOrder = 0;
    QSet<QString> siblingTitles;
    while (siblingQuery.next()) {
        nextSortOrder = std::max(nextSortOrder, siblingQuery.value(0).toInt() + 1);
        siblingTitles.insert(siblingQuery.value(1).toString());
    }

    if (!m_db.transaction()) {
        emit error(tr("Import failed: could not start page import transaction"));
        return importedPageIds;
    }
    QSqlQuery pageUpsertQuery(m_db);
    if (!prepare_import_page_upsert_query(pageUpsertQuery)) {
        m_db.rollback();
        emit error(tr("Import failed: could not prepare page import query"));
        return importedPageIds;
    }
    const auto now = now_timestamp_utc();

    for (const auto& value : fileUrls) {
        const auto fileUrl = value.toUrl();
        if (!fileUrl.isValid() || !fileUrl.isLocalFile()) continue;

        const QFileInfo info(fileUrl.toLocalFile());
        if (!info.exists() || !info.isFile()) continue;

        QFile f(info.absoluteFilePath());
        if (!f.open(QIODevice::ReadOnly)) continue;
        const auto bytes = f.readAll();
        const auto rawText = QString::fromUtf8(bytes);

        QString markdown;
        const auto ext = info.suffix().trimmed().toLower();
        if (is_html_extension(ext)) {
            if (const auto embedded = extract_embedded_markdown_from_zinc_html(rawText); embedded) {
                markdown = *embedded;
            } else {
                markdown = rawText;
            }
        } else if (is_probably_binary_payload(bytes)) {
            markdown = render_ascii_from_bytes(bytes);
        } else {
            markdown = rawText;
        }

        const auto titleBase = info.fileName().isEmpty()
            ? normalize_imported_title_from_filename(info.completeBaseName())
            : info.fileName();
        const auto title = unique_imported_page_title(titleBase, siblingTitles);
        siblingTitles.insert(title);

        const auto pageId = QUuid::createUuid().toString(QUuid::WithoutBraces);

        if (!upsert_import_page(pageUpsertQuery,
                                pageId,
                                resolvedNotebookId,
                                title,
                                resolvedParentId,
                                markdown,
                                resolvedDepth,
                                nextSortOrder++,
                                now)) {
            m_db.rollback();
            emit error(tr("Import failed: could not save imported page"));
            return {};
        }

        importedPageIds.append(pageId);
    }
    if (!m_db.commit()) {
        m_db.rollback();
        emit error(tr("Import failed: could not commit page import transaction"));
        return {};
    }
    if (!importedPageIds.isEmpty()) {
        emit pagesChanged();
    }

    if (importedPageIds.isEmpty()) {
        emit error(tr("Import failed: no files were dropped"));
    }

    return importedPageIds;
}

QUrl DataStore::createFolder(const QUrl& parentFolder, const QString& name) {
    if (!parentFolder.isValid() || !parentFolder.isLocalFile()) {
        emit error(tr("Create folder failed: invalid parent folder"));
        return {};
    }

    const auto parentPath = QDir(parentFolder.toLocalFile()).absolutePath();
    if (parentPath.isEmpty() || !QDir(parentPath).exists()) {
        emit error(tr("Create folder failed: parent folder does not exist"));
        return {};
    }

    const auto raw = name.trimmed();
    const auto cleaned = sanitize_export_component(raw);
    if (cleaned.isEmpty() || cleaned == QStringLiteral(".") || cleaned == QStringLiteral("..")) {
        emit error(tr("Create folder failed: invalid folder name"));
        return {};
    }
    if (cleaned.contains('/') || cleaned.contains('\\')) {
        emit error(tr("Create folder failed: invalid folder name"));
        return {};
    }

    QDir dir(parentPath);
    const auto full = dir.filePath(cleaned);
    if (QDir(full).exists()) {
        return QUrl::fromLocalFile(QDir(full).absolutePath());
    }
    if (!dir.mkdir(cleaned)) {
        emit error(tr("Create folder failed: could not create folder"));
        return {};
    }
    return QUrl::fromLocalFile(QDir(full).absolutePath());
}

// Keeps the built-in page in step with this app version and UI language. Only the local copy
// changes (updated_at is kept), so devices never sync it back and forth. Databases and workspace
// folders made before it existed (or never seeded) gain it with its Templates notebook, unless the
// user deleted it along with that notebook.
void DataStore::refreshBuiltInPages() {
    const auto content = read_utf8_text_file_or_empty(default_pages_folder_for_ui_language()
                                                      + QString::fromLatin1(kTemplateVariablesFile));
    if (content.isEmpty()) return;
    if (addMissingBuiltInPage(tr("Template Variables"), content)) {
        emit notebooksChanged();
        emit pagesChanged();
        return;
    }
    QSqlQuery update(m_db);
    update.prepare(R"SQL(
        UPDATE pages SET title = ?, content_markdown = ?, last_synced_title = ?, last_synced_content_markdown = ?
        WHERE id = ? AND (title <> ? OR content_markdown <> ?)
    )SQL");
    const auto title = tr("Template Variables");
    for (const auto& value : {title, content, title, content, QString::fromLatin1(kTemplateVariablesPageId), title, content}) {
        update.addBindValue(value);
    }
    if (update.exec() && update.numRowsAffected() > 0) emit pagesChanged();
}

bool DataStore::addMissingBuiltInPage(const QString& title, const QString& content) {
    const auto id = QString::fromLatin1(kTemplateVariablesPageId);
    QSqlQuery present(m_db);
    present.prepare(QStringLiteral("SELECT 1 FROM pages WHERE id = ? UNION ALL SELECT 1 FROM deleted_pages WHERE page_id = ?"));
    present.addBindValue(id);
    present.addBindValue(id);
    if (!present.exec() || present.next()) return false;
    present.finish();

    m_db.transaction();
    QSqlQuery insert(m_db);
    insert.prepare(R"SQL(
        INSERT INTO pages (id, notebook_id, title, parent_id, content_markdown, depth, sort_order, created_at, updated_at)
        VALUES (?, ?, ?, '', ?, 0, 0, ?, ?)
        ON CONFLICT(id) DO NOTHING;
    )SQL");
    const auto seedTs = QString::fromLatin1(kDefaultPagesSeedTimestamp);
    for (const auto& value : {id, ensureTemplatesNotebook(), title, content, seedTs, seedTs}) {
        insert.addBindValue(value);
    }
    const bool inserted = insert.exec() && insert.numRowsAffected() > 0;
    if (!inserted) qWarning() << "DataStore: adding the template variable reference failed:" << insert.lastError().text();
    m_db.commit();
    return inserted;
}

// The notebook PageTree lists templates from, found by name so an existing one is reused.
QString DataStore::ensureTemplatesNotebook() {
    const auto name = QString::fromLatin1(kTemplatesNotebookName);
    QSqlQuery existing(m_db);
    existing.prepare(QStringLiteral("SELECT id FROM notebooks WHERE name = ? ORDER BY sort_order, created_at LIMIT 1"));
    existing.addBindValue(name);
    if (existing.exec() && existing.next()) return existing.value(0).toString();

    QSqlQuery insert(m_db);
    insert.prepare(R"SQL(
        INSERT INTO notebooks (id, name, sort_order, created_at, updated_at)
        VALUES (?, ?, 1, ?, ?)
        ON CONFLICT(id) DO NOTHING;
    )SQL");
    // Seed data, dated like the default pages so it never sorts ahead of the user's own notebooks.
    const auto seedTs = QString::fromLatin1(kDefaultPagesSeedTimestamp);
    insert.addBindValue(QString::fromLatin1(kTemplatesNotebookId));
    insert.addBindValue(name);
    insert.addBindValue(seedTs);
    insert.addBindValue(seedTs);
    insert.exec();
    return QString::fromLatin1(kTemplatesNotebookId);
}

QString DataStore::scriptsNotebookId() {
    if (!m_ready) return {};
    QSqlQuery existing(m_db);
    existing.prepare(QStringLiteral("SELECT id FROM notebooks WHERE name = ? ORDER BY sort_order, created_at LIMIT 1"));
    existing.addBindValue(QString::fromLatin1(kScriptsNotebookName));
    if (existing.exec() && existing.next()) return existing.value(0).toString();
    return {};
}

// Created on the first script saved to the database, never at startup. Found by name so a
// notebook that arrived by sync is reused; otherwise it gets the fixed ID, so two devices that
// each create it converge on one row instead of two notebooks.
QString DataStore::ensureScriptsNotebook() {
    if (!m_ready) return {};
    const auto existing = scriptsNotebookId();
    if (!existing.isEmpty()) return existing;

    const auto id = QString::fromLatin1(kScriptsNotebookId);
    const auto now = now_timestamp_utc();
    QSqlQuery insert(m_db);
    insert.prepare(R"SQL(
        INSERT INTO notebooks (id, name, sort_order, created_at, updated_at)
        VALUES (?, ?, 2, ?, ?)
        ON CONFLICT(id) DO NOTHING;
    )SQL");
    insert.addBindValue(id);
    insert.addBindValue(QString::fromLatin1(kScriptsNotebookName));
    insert.addBindValue(now);
    insert.addBindValue(now);
    if (!insert.exec()) {
        qWarning() << "DataStore: Failed to create the Scripts notebook:" << insert.lastError().text();
        return {};
    }
    // A notebook deleted earlier must not stay deleted for sync now that it is back.
    QSqlQuery tombstone(m_db);
    tombstone.prepare(QStringLiteral("DELETE FROM deleted_notebooks WHERE notebook_id = ?"));
    tombstone.addBindValue(id);
    tombstone.exec();
    emit notebooksChanged();
    return id;
}

QString DataStore::ensureDefaultNotebook() {
    if (!m_ready) return QString::fromLatin1(kDefaultNotebookId);

    // If the user deleted the default notebook, never recreate it implicitly.
    QSqlQuery tombstone(m_db);
    tombstone.prepare("SELECT 1 FROM deleted_notebooks WHERE notebook_id = ? LIMIT 1");
    tombstone.addBindValue(QString::fromLatin1(kDefaultNotebookId));
    if (tombstone.exec() && tombstone.next()) {
        return QString::fromLatin1(kDefaultNotebookId);
    }

    QSqlQuery ensure(m_db);
    ensure.prepare(R"SQL(
        INSERT INTO notebooks (id, name, sort_order, created_at, updated_at)
        VALUES (?, ?, 0, ?, ?)
        ON CONFLICT(id) DO NOTHING;
    )SQL");
    const auto now = now_timestamp_utc();
    ensure.addBindValue(QString::fromLatin1(kDefaultNotebookId));
    ensure.addBindValue(default_notebook_name());
    ensure.addBindValue(now);
    ensure.addBindValue(now);
    ensure.exec();

    return QString::fromLatin1(kDefaultNotebookId);
}

int DataStore::schemaVersion() const {
    if (!m_ready) return -1;
    
    QSqlQuery query(m_db);
    query.exec("PRAGMA user_version");
    if (query.next()) {
        return query.value(0).toInt();
    }
    return -1;
}

QUrl DataStore::exportLastFolder() const {
    const auto saved = export_last_folder_path();
    if (!saved.isEmpty()) {
        const QDir d(saved);
        if (d.exists()) {
            return QUrl::fromLocalFile(d.absolutePath());
        }
    }
    return QUrl::fromLocalFile(QDir::homePath());
}

void DataStore::setExportLastFolder(const QUrl& folder) {
    QSettings settings;
    if (!folder.isValid() || !folder.isLocalFile()) {
        settings.remove(QString::fromLatin1(kSettingsExportLastFolder));
        return;
    }
    const auto path = QDir(folder.toLocalFile()).absolutePath();
    settings.setValue(QString::fromLatin1(kSettingsExportLastFolder), path);
}

QUrl DataStore::parentFolder(const QUrl& folder) const {
    if (!folder.isValid() || !folder.isLocalFile()) {
        return QUrl::fromLocalFile(QDir::homePath());
    }
    const auto path = QDir(folder.toLocalFile()).absolutePath();
    QDir dir(path);
    if (!dir.cdUp()) {
        return QUrl::fromLocalFile(path);
    }
    return QUrl::fromLocalFile(dir.absolutePath());
}

QUrl DataStore::databaseFolder() const {
    const QFileInfo info(databasePath());
    if (!info.exists() && info.absolutePath().isEmpty()) {
        return QUrl::fromLocalFile(QDir::homePath());
    }
    return QUrl::fromLocalFile(QDir(info.absolutePath()).absolutePath());
}

qint64 DataStore::databaseSizeBytes() const {
    const auto path = databasePath();
    if (path.isEmpty()) return 0;
    const std::array<const char*, 4> suffixes{"", "-wal", "-shm", "-journal"};
    return std::accumulate(suffixes.begin(), suffixes.end(), qint64{0}, [&](qint64 total, const char* suffix) {
        const QFileInfo info(path + QLatin1String(suffix));
        return total + (info.isFile() ? info.size() : 0);
    });
}

namespace {

bool copy_dir_recursive(const QString& srcPath, const QString& dstPath) {
    QDir src(srcPath);
    if (!src.exists()) return true;

    if (!QDir().mkpath(dstPath)) {
        return false;
    }

    const auto entries = src.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot);
    for (const auto& info : entries) {
        const auto dstItem = QDir(dstPath).filePath(info.fileName());
        if (info.isDir()) {
            if (!copy_dir_recursive(info.absoluteFilePath(), dstItem)) return false;
        } else {
            QFile::remove(dstItem);
            if (!QFile::copy(info.absoluteFilePath(), dstItem)) return false;
        }
    }
    return true;
}

} // namespace

bool DataStore::moveDatabaseToFolder(const QUrl& folder) {
    if (m_workspace || m_workspaceClosed) {
        emit error(tr("Use workspace actions to change workspace storage."));
        return false;
    }
    if (qEnvironmentVariableIsSet("ZINC_DB_PATH")) {
        emit error(tr("Move database failed: ZINC_DB_PATH is set (path is controlled by environment)"));
        return false;
    }
    if (!m_ready) {
        emit error(tr("Move database failed: database not initialized"));
        return false;
    }
    if (!folder.isValid() || !folder.isLocalFile()) {
        emit error(tr("Move database failed: destination must be a local folder"));
        return false;
    }

    const auto dstDirPath = QDir(folder.toLocalFile()).absolutePath();
    if (dstDirPath.isEmpty()) {
        emit error(tr("Move database failed: invalid destination folder"));
        return false;
    }
    if (!QDir().mkpath(dstDirPath)) {
        emit error(tr("Move database failed: could not create destination folder"));
        return false;
    }

    const auto oldDbPath = QFileInfo(m_db.databaseName()).absoluteFilePath();
    const auto newDbPath = QFileInfo(QDir(dstDirPath).filePath(QStringLiteral("zinc.db"))).absoluteFilePath();
    if (oldDbPath.isEmpty() || newDbPath.isEmpty()) {
        emit error(tr("Move database failed: invalid database path"));
        return false;
    }
    if (QDir::cleanPath(oldDbPath) == QDir::cleanPath(newDbPath)) {
        return true;
    }
    if (QFileInfo::exists(newDbPath)) {
        emit error(tr("Move database failed: destination already contains zinc.db"));
        return false;
    }

    if (!capturePageHistory()) return false;
    const auto oldAttachmentsDir = attachmentsPath();
    const auto newAttachmentsDir = QDir(dstDirPath).filePath(QStringLiteral("attachments"));

    // Close the DB before copying.
    m_db.close();
    m_ready = false;

    const auto copy_one = [&](const QString& src, const QString& dst) -> bool {
        if (!QFileInfo::exists(src)) return true;
        QFile::remove(dst);
        return QFile::copy(src, dst);
    };

    // Copy DB and sidecar files.
    if (!copy_one(oldDbPath, newDbPath) ||
        !copy_one(oldDbPath + QStringLiteral("-wal"), newDbPath + QStringLiteral("-wal")) ||
        !copy_one(oldDbPath + QStringLiteral("-shm"), newDbPath + QStringLiteral("-shm")) ||
        !copy_one(oldDbPath + QStringLiteral("-journal"), newDbPath + QStringLiteral("-journal"))) {
        emit error(tr("Move database failed: could not copy database files"));
        // Best-effort reopen old DB.
        initialize();
        return false;
    }

    // Copy attachments unless they're controlled by env var.
    if (!qEnvironmentVariableIsSet("ZINC_ATTACHMENTS_DIR")) {
        if (!copy_dir_recursive(oldAttachmentsDir, newAttachmentsDir)) {
            emit error(tr("Move database failed: could not copy attachments"));
            initialize();
            return false;
        }
    }

    const auto prevOverride = database_path_override_from_settings();
    set_database_path_override_in_settings(newDbPath);
    if (!initialize()) {
        set_database_path_override_in_settings(prevOverride);
        initialize();
        emit error(tr("Move database failed: could not open database at new location"));
        return false;
    }

    // Best-effort delete the old copies if attachments aren't env-controlled.
    QFile::remove(oldDbPath);
    QFile::remove(oldDbPath + QStringLiteral("-wal"));
    QFile::remove(oldDbPath + QStringLiteral("-shm"));
    QFile::remove(oldDbPath + QStringLiteral("-journal"));
    if (!qEnvironmentVariableIsSet("ZINC_ATTACHMENTS_DIR")) {
        const auto expectedOldAttachments = QDir(QFileInfo(oldDbPath).absolutePath()).filePath(QStringLiteral("attachments"));
        if (QDir::cleanPath(expectedOldAttachments) == QDir::cleanPath(oldAttachmentsDir) &&
            QDir::cleanPath(oldAttachmentsDir) != QDir::cleanPath(newAttachmentsDir)) {
            QDir(oldAttachmentsDir).removeRecursively();
        }
    }

    emit databasePathChanged();
    emit schemaVersionChanged();
    emit notebooksChanged();
    emit pagesChanged();
    emit attachmentsChanged();
    return true;
}

bool DataStore::openDatabaseFile(const QUrl& file) {
    if (m_workspace || m_workspaceClosed) {
        emit error(tr("Use workspace actions to change workspace storage."));
        return false;
    }
    if (qEnvironmentVariableIsSet("ZINC_DB_PATH")) {
        emit error(tr("Open database failed: ZINC_DB_PATH is set (path is controlled by environment)"));
        return false;
    }
    if (!file.isValid() || !file.isLocalFile()) {
        emit error(tr("Open database failed: file must be a local path"));
        return false;
    }

    const auto path = QFileInfo(file.toLocalFile()).absoluteFilePath();
    if (path.isEmpty()) {
        emit error(tr("Open database failed: invalid file path"));
        return false;
    }
    if (!QFileInfo::exists(path)) {
        emit error(tr("Open database failed: file does not exist"));
        return false;
    }
    if (QFileInfo(path).isDir()) {
        emit error(tr("Open database failed: path is a directory"));
        return false;
    }

    const auto prevOverride = database_path_override_from_settings();
    const auto prevDbPath = resolve_database_path();

    if (!closeDatabase()) return false;
    set_database_path_override_in_settings(path);
    if (!initialize()) {
        set_database_path_override_in_settings(prevOverride);
        initialize();
        emit error(tr("Open database failed: could not open database"));
        return false;
    }

    if (prevDbPath != resolve_database_path()) {
        emit databasePathChanged();
    }
    emit schemaVersionChanged();
    emit notebooksChanged();
    emit pagesChanged();
    emit attachmentsChanged();
    return true;
}

bool DataStore::createNewDatabase(const QUrl& folder, const QString& fileName) {
    if (m_workspace || m_workspaceClosed) {
        emit error(tr("Use workspace actions to change workspace storage."));
        return false;
    }
    if (qEnvironmentVariableIsSet("ZINC_DB_PATH")) {
        emit error(tr("Create database failed: ZINC_DB_PATH is set (path is controlled by environment)"));
        return false;
    }
    if (!folder.isValid() || !folder.isLocalFile()) {
        emit error(tr("Create database failed: destination must be a local folder"));
        return false;
    }

    const auto dstDirPath = QDir(folder.toLocalFile()).absolutePath();
    if (dstDirPath.isEmpty()) {
        emit error(tr("Create database failed: invalid destination folder"));
        return false;
    }
    if (!QDir().mkpath(dstDirPath)) {
        emit error(tr("Create database failed: could not create destination folder"));
        return false;
    }

    const auto cleaned = sanitize_export_component(fileName.trimmed());
    if (cleaned.isEmpty()) {
        emit error(tr("Create database failed: invalid file name"));
        return false;
    }

    const auto finalName = cleaned.contains(QLatin1Char('.'))
        ? cleaned
        : (cleaned + QStringLiteral(".db"));
    const auto newDbPath = QFileInfo(QDir(dstDirPath).filePath(finalName)).absoluteFilePath();
    if (newDbPath.isEmpty()) {
        emit error(tr("Create database failed: invalid file path"));
        return false;
    }
    if (QFileInfo::exists(newDbPath)) {
        emit error(tr("Create database failed: file already exists"));
        return false;
    }

    const auto prevOverride = database_path_override_from_settings();
    const auto prevDbPath = resolve_database_path();

    if (!closeDatabase()) return false;
    set_database_path_override_in_settings(newDbPath);
    if (!initialize()) {
        set_database_path_override_in_settings(prevOverride);
        initialize();
        emit error(tr("Create database failed: could not create/open database"));
        return false;
    }

    if (prevDbPath != resolve_database_path()) {
        emit databasePathChanged();
    }
    emit schemaVersionChanged();
    emit notebooksChanged();
    emit pagesChanged();
    emit attachmentsChanged();
    return true;
}

bool DataStore::closeConnection() {
    m_filePages.clear();
    if (documentImportBusy()) { emit error(tr("Cancel or finish the current file operation before changing workspaces.")); return false; }
    if (!capturePageHistory()) return false;
    m_pageHistoryTimer->stop();
    if (m_db.isOpen()) m_db.close();
    const auto connection = m_db.connectionName();
    m_db = {};
    if (QCoreApplication::instance() && !connection.isEmpty() && QSqlDatabase::contains(connection)) {
        QSqlDatabase::removeDatabase(connection);
    }
    m_ready = false;
    m_pageTitles.clear();
    m_pageTitlesValid = false;
    return true;
}

bool DataStore::closeDatabase() {
    return closeWorkspace(false);
}

bool DataStore::closeAndRememberWorkspace() {
    return closeWorkspace(true);
}

bool DataStore::closeWorkspace(bool rememberSelection) {
    if (rememberSelection && (qEnvironmentVariableIsSet("ZINC_DB_PATH")
                              || qEnvironmentVariableIsSet("ZINC_ATTACHMENTS_DIR"))) {
        emit error(tr("Workspace changes are disabled while storage paths are controlled by environment variables."));
        return false;
    }
    const bool wasReady = m_ready;
    const bool wasClosed = m_workspaceClosed;
    if (!closeConnection()) return false;
    if (rememberSelection) {
        m_workspaceClosed = true;
        if (!rememberWorkspaceSelection()) {
            m_workspaceClosed = wasClosed;
            if (wasReady && !initialize()) {
                emit error(tr("Workspace closure failed and the previous database could not be reopened."));
            }
            return false;
        }
    }
    m_attachmentSessionId.clear();
    emit attachmentContextChanged();
    if (m_workspace || rememberSelection) {
        m_workspace.reset();
        m_workspaceClosed = true;
        emit databasePathChanged();
    }
    emit schemaVersionChanged();
    emit notebooksChanged();
    emit pagesChanged();
    emit attachmentsChanged();
    emit pairedDevicesChanged();
    emit sharedUsersChanged();
    return true;
}

bool DataStore::rememberWorkspaceSelection() {
    if (qEnvironmentVariableIsSet("ZINC_DB_PATH") || qEnvironmentVariableIsSet("ZINC_ATTACHMENTS_DIR")
        || (!m_workspace && !m_workspaceClosed)) {
        emit error(tr("Only an explicit workspace selection can be remembered."));
        return false;
    }
    auto settings = local_ui_state_settings();
    const auto key = QStringLiteral("Application/workspaceSelection");
    if (settings) {
        settings->sync();
        if (settings->isWritable() && settings->status() == QSettings::NoError) {
            const auto previous = settings->value(key);
            settings->setValue(key, QVariantMap{
                {QStringLiteral("closed"), m_workspaceClosed},
                {QStringLiteral("path"), m_workspace && !m_workspaceClosed ? m_workspace->rootPath() : QString{}}});
            settings->sync();
            if (settings->status() == QSettings::NoError) return true;
            if (previous.isValid()) settings->setValue(key, previous);
            else settings->remove(key);
        }
    }
    emit error(tr("Failed to remember workspace selection."));
    return false;
}

namespace {
QString legacy_migration_root() {
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
}

// iOS gives the app a new data container (its HOME) when it is reinstalled or updated and moves
// its files there, so a path saved inside the previous container is rebased onto the current one.
QString relocated_app_container_path(const QString& path) {
    static const QRegularExpression container(
        QStringLiteral("^(?:/private)?/var/mobile/Containers/Data/Application/[^/]+(/.*)?$"));
    const auto match = container.match(path);
    return match.hasMatch() ? QDir::homePath() + match.captured(1) : path;
}

bool same_existing_path(const QString& a, const QString& b) {
    const auto canonical = QFileInfo(a).canonicalFilePath();
    return a == b || (!canonical.isEmpty() && canonical == QFileInfo(b).canonicalFilePath());
}

QString legacy_migration_journal() {
    return QDir(legacy_migration_root()).filePath("legacy-workspace-migration.json");
}

QJsonObject read_legacy_migration() {
    const auto path = legacy_migration_journal();
    QFile file(path);
    if (QFileInfo(path).isSymLink() || !file.open(QIODevice::ReadOnly)) return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}

bool write_legacy_migration(const QJsonObject& record) {
    QSaveFile file(legacy_migration_journal());
    const auto bytes = QJsonDocument(record).toJson();
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

QStringList legacy_view_keys(const QString& source) {
    return {QString::fromLatin1(kSettingsStartupFixedPageId), QString::fromLatin1(kSettingsLastViewedPageId),
            QString::fromLatin1(kSettingsLastViewedCursorPageId), QString::fromLatin1(kSettingsLastViewedCursorBlockIndex),
            QString::fromLatin1(kSettingsLastViewedCursorPos), QStringLiteral("EditorTabs/layout"),
            QStringLiteral("UILayout/pageTreeWidth"), page_tree_expansion_settings_key(source)};
}

bool finish_legacy_migration(QJsonObject record) {
    if (record.value("cleanupDone").toBool()) return true;
    QSettings legacy;
    if (QFileInfo(legacy.fileName()).isDir() || !legacy.isWritable()
        || legacy.status() != QSettings::NoError) return false;
    const auto allowedKeys = legacy_view_keys(record.value("source").toString());
    QVariantMap removed;
    for (const auto& key : record.value("uiKeys").toArray()) {
        if (allowedKeys.contains(key.toString()) && legacy.contains(key.toString())) {
            removed.insert(key.toString(), legacy.value(key.toString()));
            legacy.remove(key.toString());
        }
    }
    legacy.sync();
    if (legacy.status() != QSettings::NoError) {
        // QSettings shares pending changes between instances, even after a failed write.
        for (auto it = removed.cbegin(); it != removed.cend(); ++it) legacy.setValue(it.key(), it.value());
        return false;
    }
    record.insert("cleanupDone", true);
    return write_legacy_migration(record);
}

bool valid_legacy_snapshot(const QString& path) {
    if (!QFileInfo(path).isFile() || QFileInfo(path).isSymLink()) return false;
    const auto name = "zinc_legacy_check_" + QUuid::createUuid().toString(QUuid::WithoutBraces);
    bool valid = false;
    {
        auto database = QSqlDatabase::addDatabase("QSQLITE", name);
        database.setDatabaseName(path);
        database.setConnectOptions("QSQLITE_OPEN_READONLY");
        if (database.open()) {
            QSqlQuery query(database);
            valid = query.exec("PRAGMA quick_check") && query.next() && query.value(0).toString() == "ok";
            query.finish();
            valid = valid && query.exec("PRAGMA user_version") && query.next()
                && query.value(0).toInt() <= DataStore::kCurrentSchemaVersion;
        }
    }
    QSqlDatabase::removeDatabase(name);
    return valid;
}

bool snapshot_legacy_database(const QString& source, const QString& destination) {
    const auto name = "zinc_legacy_backup_" + QUuid::createUuid().toString(QUuid::WithoutBraces);
    bool copied = false;
    {
        auto database = QSqlDatabase::addDatabase("QSQLITE", name);
        database.setDatabaseName(source);
        database.setConnectOptions("QSQLITE_OPEN_READONLY");
        if (database.open()) {
            QSqlQuery backup(database);
            backup.prepare("VACUUM INTO ?");
            backup.addBindValue(destination);
            copied = backup.exec();
        }
    }
    QSqlDatabase::removeDatabase(name);
    return copied && valid_legacy_snapshot(destination);
}

bool copy_legacy_attachments(const QString& source, const QString& destination) {
    const QFileInfo directory(source);
    if (!directory.isDir() || !directory.isReadable() || directory.isSymLink()) return false;
    const auto entries = QDir(source).entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
    for (const auto& entry : entries) {
        if (entry.isSymLink()) return false;
        const auto target = QDir(destination).filePath(entry.fileName());
        if (entry.isDir()) {
            if (!QDir().mkdir(target) || !copy_legacy_attachments(entry.absoluteFilePath(), target)) return false;
        } else {
            if (!entry.isFile() || !QFile::copy(entry.absoluteFilePath(), target)) return false;
            QFile original(entry.absoluteFilePath()), copied(target);
            QCryptographicHash originalHash(QCryptographicHash::Sha256), copiedHash(QCryptographicHash::Sha256);
            if (!original.open(QIODevice::ReadOnly) || !copied.open(QIODevice::ReadOnly)
                || !originalHash.addData(&original) || !copiedHash.addData(&copied)
                || originalHash.result() != copiedHash.result()) return false;
        }
    }
    return true;
}
} // namespace

bool DataStore::migrateLegacyWorkspace() {
    const auto source = QFileInfo(resolve_database_path()).absoluteFilePath();
    const auto destination = QDir(legacy_migration_root()).filePath("Legacy Workspace"); // i18n-ignore: folder name
    const auto stage = destination + ".migrating";
    const auto fail = [this](const QString& message) {
        //: %1 is a reason such as "cannot create migration staging."
        emit error(tr("Legacy workspace migration failed: %1 Originals were retained; restart Zinc to retry.").arg(message));
        return false;
    };
    if (!QDir().mkpath(legacy_migration_root())) return fail(tr("cannot create application-local storage."));
    QLockFile migrationLock(QDir(legacy_migration_root()).filePath("legacy-workspace-migration.lock"));
    migrationLock.setStaleLockTime(0);
    if (!migrationLock.tryLock()) return fail(tr("another Zinc process is migrating this store."));

    auto record = read_legacy_migration();
    if (QFileInfo::exists(legacy_migration_journal()) || QFileInfo(legacy_migration_journal()).isSymLink()) {
        if (record.value("formatVersion").toInt() != 1
            || !same_existing_path(relocated_app_container_path(record.value("source").toString()), source))
            return fail(tr("the migration journal is invalid or belongs to another legacy database."));
    } else {
        for (const auto& path : {destination, stage}) {
            if (QFileInfo::exists(path) || QFileInfo(path).isSymLink()) return fail(tr("destination already exists: %1").arg(path));
        }
        record = {{"formatVersion", 1}, {"source", source}, {"ready", false}};
        if (!write_legacy_migration(record)) return fail(tr("cannot record migration ownership."));
        qInfo("DataStore: Legacy migration journal saved");
    }
    for (const auto& path : {destination, stage}) {
        if (QFileInfo(path).isSymLink()) return fail(tr("migration storage must not be a symbolic link."));
    }
    if (!QFileInfo::exists(destination)) {
        if (record.value("ready").toBool() && !QFileInfo(stage).isDir())
            return fail(tr("the prepared workspace is missing."));
        // The durable journal reserves this staging directory before its creation.
        // Preserve completed workspace metadata on retry so storage identity stays stable.
        if (!QFileInfo::exists(stage + "/.zinc/workspace.json")) {
            if (QFileInfo::exists(stage) && !QDir(stage).removeRecursively()) return fail(tr("cannot clear incomplete staging."));
            if (!QDir().mkdir(stage)) return fail(tr("cannot create migration staging."));
        }
        QFile pending(stage + "/.zinc-legacy-migration");
        if (QFileInfo(pending.fileName()).isSymLink() || !pending.open(QIODevice::WriteOnly)
            || pending.write("Migration pending\n") < 0) // i18n-ignore: marker file content
            return fail(tr("cannot protect incomplete staging."));
        pending.close();
        QString failure;
        auto workspace = WorkspaceDirectory::open(stage, failure, true);
        if (!workspace) return fail(failure);
        qInfo("DataStore: Legacy migration staging created");
        if (!record.value("ready").toBool()) {
            if (!valid_legacy_snapshot(source))
                return fail(tr("the original database is unreadable or unsupported."));
            for (const auto& suffix : {"", "-wal", "-shm", "-journal"}) {
                const auto path = workspace->databasePath() + suffix;
                if (QFileInfo(path).isSymLink() || (QFileInfo::exists(path) && !QFile::remove(path)))
                    return fail(tr("cannot clear the previous staged snapshot."));
            }
            // Upgrade only the adopted copy when it opens; retain the source schema/data.
            if (!snapshot_legacy_database(source, workspace->databasePath()))
                return fail(tr("cannot create a consistent SQLite snapshot."));
            qInfo("DataStore: Legacy migration snapshot copied");
            if (!QDir(workspace->attachmentsPath()).removeRecursively()
                || !QDir().mkdir(workspace->attachmentsPath())
                || !copy_legacy_attachments(attachmentsPath(), workspace->attachmentsPath()))
                return fail(tr("cannot copy or verify attachments; check permissions and remove symbolic links from the attachment source."));

            QSettings legacy;
            legacy.sync();
            auto deviceId = legacy.value("sync/device_id").toString();
            if (QUuid(deviceId).isNull()) {
                deviceId = QUuid::createUuid().toString(QUuid::WithoutBraces);
                legacy.setValue("sync/device_id", deviceId);
            }
            legacy.setValue("sync/workspace_devices/" + workspace->storageId() + "/device_id", deviceId);
            legacy.sync();
            if (legacy.status() != QSettings::NoError) return fail(tr("cannot preserve this device's local identity."));
            QSettings sync(QDir(stage).filePath(".zinc/local/sync.ini"), QSettings::IniFormat);
            sync.clear();
            for (const auto& key : legacy.allKeys()) {
                if ((key.startsWith("sync/") || key.startsWith("Sync/"))
                    && key != "sync/device_id" && !key.startsWith("sync/workspace_devices/"))
                    sync.setValue(key, legacy.value(key));
            }
            sync.sync();
            if (sync.status() != QSettings::NoError) return fail(tr("cannot preserve workspace sync configuration."));
            auto state = local_ui_state_settings();
            if (!state) return fail(tr("local UI state is unavailable."));
            state->beginGroup("workspaces/" + workspace->storageId());
            QJsonArray copiedKeys;
            for (const auto& key : legacy_view_keys(source)) {
                if (!legacy.contains(key)) continue;
                const auto target = key.startsWith(QString::fromLatin1(kSettingsPageTreeExpansionState) + '/')
                    ? QString::fromLatin1(kSettingsPageTreeExpansionState) : key;
                state->setValue(target, legacy.value(key));
                copiedKeys.append(key);
            }
            state->endGroup();
            state->sync();
            if (state->status() != QSettings::NoError) return fail(tr("cannot preserve scoped UI state."));
            record.insert("uiKeys", copiedKeys);
            record.insert("ready", true);
            if (!write_legacy_migration(record)) return fail(tr("cannot record the validated migration snapshot."));
            qInfo("DataStore: Legacy migration ready recorded");
        }
        if (!valid_legacy_snapshot(workspace->databasePath())) return fail(tr("the prepared database is invalid."));
        workspace.reset();
        if (!QDir().rename(stage, destination)) return fail(tr("cannot publish the prepared workspace."));
        qInfo("DataStore: Legacy migration published");
    } else if (!record.value("ready").toBool()) {
        return fail(tr("an unexpected workspace occupies the migration destination."));
    }
    if (!valid_legacy_snapshot(destination + "/.zinc/zinc.db")) return fail(tr("the published database is invalid."));
    const auto pending = destination + "/.zinc-legacy-migration";
    if (QFileInfo(pending).isSymLink() || (QFileInfo::exists(pending) && !QFile::remove(pending)))
        return fail(tr("cannot release the completed migration marker."));
    if (!openAndRememberWorkspace(QUrl::fromLocalFile(destination))) return fail(tr("cannot open and remember the migrated workspace."));
    qInfo("DataStore: Legacy migration selection committed");
    if (!finish_legacy_migration(record)) emit error(tr("Legacy workspace opened, but obsolete UI settings cleanup will retry at startup."));
    return true;
}

bool DataStore::restoreWorkspaceSelection() {
    if (m_ready || m_workspace) {
        emit error(tr("Startup workspace restoration requires an inactive datastore."));
        return false;
    }
    if (qEnvironmentVariableIsSet("ZINC_DB_PATH") || qEnvironmentVariableIsSet("ZINC_ATTACHMENTS_DIR")) {
        return initialize();
    }
    auto settings = local_ui_state_settings();
    if (settings) settings->sync();
    if (!settings || settings->status() != QSettings::NoError) {
        m_workspaceClosed = true;
        emit error(tr("Failed to read saved workspace selection."));
        return false;
    }
    const auto saved = settings->value(QStringLiteral("Application/workspaceSelection"));
    if (!saved.isValid()) {
        if (!QFileInfo::exists(resolve_database_path()) && !QFileInfo::exists(legacy_migration_journal())) return initialize();
        if (migrateLegacyWorkspace()) return true;
        closeConnection();
        m_db.close();
        m_ready = false;
        m_workspace.reset();
        m_workspaceClosed = true;
        m_attachmentSessionId.clear();
        return false;
    }
    const auto selection = saved.toMap();
    m_workspaceClosed = true;
    if (selection.value(QStringLiteral("closed")).toBool()) return true;
    const auto isWorkspace = [](const QString& root) {
        return !root.isEmpty() && QFileInfo(QDir(root).filePath(QStringLiteral(".zinc/workspace.json"))).isFile();
    };
    const auto saved_path = selection.value(QStringLiteral("path")).toString();
    const auto relocated = relocated_app_container_path(saved_path);
    const auto path = isWorkspace(saved_path) || !isWorkspace(relocated) ? saved_path : relocated;
    if (!isWorkspace(path)) {
        emit error(tr("Saved workspace is unavailable: %1").arg(saved_path));
        return false;
    }
    if (!openWorkspaceDirectory(QUrl::fromLocalFile(path))) return false;
    if (path != saved_path) {
        qInfo() << "DataStore: Saved workspace moved with the app container to" << path;
        rememberWorkspaceSelection();
    }
    const auto migration = read_legacy_migration();
    if (same_existing_path(path, QDir(legacy_migration_root()).filePath("Legacy Workspace")) // i18n-ignore: folder name
        && migration.value("ready").toBool() && !finish_legacy_migration(migration))
        emit error(tr("Legacy workspace opened, but obsolete UI settings cleanup will retry at startup."));
    return true;
}

bool DataStore::openWorkspaceDirectory(const QUrl& directory) {
    return openWorkspace(directory, false);
}

bool DataStore::openExistingWorkspaceDirectory(const QUrl& directory) {
    return openWorkspace(directory, false, WorkspaceDirectory::OpenMode::ExistingOnly);
}

bool DataStore::openAndRememberWorkspace(const QUrl& directory) {
    return openWorkspace(directory, true);
}

bool DataStore::openWorkspace(const QUrl& directory, bool rememberSelection, WorkspaceDirectory::OpenMode mode) {
    if (documentImportBusy()) { emit error(tr("Cancel or finish the current file operation before changing workspaces.")); return false; }
    if (qEnvironmentVariableIsSet("ZINC_DB_PATH") || qEnvironmentVariableIsSet("ZINC_ATTACHMENTS_DIR")) {
        emit error(tr("Workspace changes are disabled while storage paths are controlled by environment variables."));
        return false;
    }
    if (!directory.isLocalFile()) {
        emit error(tr("Workspace must be a writable local directory."));
        return false;
    }
    if (m_workspace && QFileInfo(directory.toLocalFile()).canonicalFilePath() == m_workspace->rootPath()) {
        if (!QFileInfo(m_workspace->databasePath()).isFile()) {
            emit error(tr("The active workspace database is missing or is not a file."));
            return false;
        }
        QString failure;
        if (!m_workspace->validate(failure)) {
            emit error(failure);
            return false;
        }
        return !rememberSelection || rememberWorkspaceSelection();
    }
    QString failure;
    auto candidate = WorkspaceDirectory::open(directory.toLocalFile(), failure, false, mode);
    if (!candidate) {
        emit error(failure);
        return false;
    }
    if (mode == WorkspaceDirectory::OpenMode::ExistingOnly && !QFileInfo(candidate->databasePath()).isFile()) {
        emit error(tr("Workspace database does not exist: %1").arg(candidate->databasePath()));
        return false;
    }
    // Validate existing SQLite content read-only before releasing the usable session.
    if (QFileInfo::exists(candidate->databasePath())) {
        const auto connectionName = QUuid::createUuid().toString(QUuid::WithoutBraces);
        bool valid = false;
        {
            auto database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
            database.setDatabaseName(candidate->databasePath());
            database.setConnectOptions(QStringLiteral("QSQLITE_OPEN_READONLY"));
            if (database.open()) {
                QSqlQuery query(database);
                valid = query.exec(QStringLiteral("PRAGMA quick_check")) && query.next()
                    && query.value(0).toString() == QStringLiteral("ok");
                query.finish();
                valid = valid && query.exec(QStringLiteral("PRAGMA user_version")) && query.next()
                    && query.value(0).toInt() <= kCurrentSchemaVersion;
            }
        }
        QSqlDatabase::removeDatabase(connectionName);
        if (!valid) {
            emit error(tr("Workspace database is invalid or uses an unsupported schema."));
            return false;
        }
    }
    const bool wasReady = m_ready;
    if (!closeConnection()) return false;
    auto previous = std::move(m_workspace);
    const bool wasClosed = m_workspaceClosed;
    m_workspace = std::move(candidate);
    m_workspaceClosed = false;
    if (!initialize() || (rememberSelection && !rememberWorkspaceSelection())) {
        closeConnection();
        m_workspace = std::move(previous);
        m_workspaceClosed = wasClosed;
        if (wasReady && !initialize()) {
            emit error(tr("Workspace opening failed and the previous database could not be reopened."));
        } else {
            emit error(tr("Workspace opening failed; previous session restored."));
        }
        return false;
    }
    emit notebooksChanged();
    emit pagesChanged();
    emit attachmentsChanged();
    emit pairedDevicesChanged();
    emit sharedUsersChanged();
    return true;
}

QString DataStore::syncSettingsPath() const {
    return m_workspace ? QDir(m_workspace->rootPath()).filePath(QStringLiteral(".zinc/local/sync.ini")) : QString{};
}

QString DataStore::workspaceStorageId() const {
    return m_workspace ? m_workspace->storageId() : QString();
}

QUrl DataStore::workspaceFolder() const {
    return m_workspace ? QUrl::fromLocalFile(m_workspace->rootPath()) : QUrl{};
}

bool DataStore::workspaceMode() const {
    return m_workspace || m_workspaceClosed;
}

QString DataStore::attachmentsPath() const {
    if (m_workspace) return m_workspace->attachmentsPath();
    return m_workspaceClosed ? QString() : resolve_attachments_dir();
}

QString DataStore::attachmentFilePath(QString id) const {
    return QDir(attachmentsPath()).filePath(normalize_attachment_id(std::move(id)));
}

} // namespace zinc::ui
