#include "extensions/SchemeCatalogue.hpp"

#include <QFile>
#include <QHash>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>

namespace zinc::extensions {

namespace {

QString readResource(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QString::fromUtf8(file.readAll());
}

// Parses one double-quoted JavaScript string literal at `i` (which must hold the quote).
// Advances `i` past it; false when it is not one.
bool parseJsString(const QString& s, int& i, QString* out) {
    if (i >= s.size() || s.at(i) != QLatin1Char('"')) {
        return false;
    }
    ++i;
    QString value;
    while (i < s.size() && s.at(i) != QLatin1Char('"')) {
        if (s.at(i) == QLatin1Char('\\') && i + 1 < s.size()) {
            ++i;
        }
        value += s.at(i++);
    }
    if (i >= s.size()) {
        return false;
    }
    ++i;
    *out = value;
    return true;
}

void skipSpace(const QString& s, int& i) {
    while (i < s.size() && (s.at(i).isSpace() || s.at(i) == QLatin1Char(','))) {
        ++i;
    }
}

class StaticSchemeSource final : public AssistSource {
public:
    explicit StaticSchemeSource(SchemeDialect dialect) : dialect_(dialect) {}

    QString id() const override {
        return dialect_ == SchemeDialect::Biwa ? QStringLiteral("static-biwa")
                                               : QStringLiteral("static-gambit");
    }
    int priority() const override { return kAssistPriorityStatic; }
    bool handles(const AssistRequest& request) const override {
        return request.providerId == (dialect_ == SchemeDialect::Biwa ? QLatin1String("biwa")
                                                                     : QLatin1String("gambit"));
    }
    void complete(const AssistRequest& request, std::function<void(AssistResult)> done) override {
        AssistResult result{id(), priority(), {}, std::nullopt, true};
        result.items = validatedCompletions(
            catalogueCompletions(schemeCatalogue(dialect_), request.text, request.cursor,
                                 request.explicitRequest),
            request.text, request.cursor);
        done(std::move(result));
    }
    void hover(const AssistRequest& request, std::function<void(AssistResult)> done) override {
        AssistResult result{id(), priority(), {}, std::nullopt, true};
        if (const auto info = catalogueHover(schemeCatalogue(dialect_), request.text, request.cursor)) {
            result.hover = validateHover(*info, request.text, request.cursor);
        }
        done(std::move(result));
    }

private:
    SchemeDialect dialect_;
};

}  // namespace

QList<CatalogueEntry> parseCatalogueText(const QString& text) {
    QList<CatalogueEntry> out;
    for (const QString& line : text.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        const QStringList f = line.split(QLatin1Char('\t'));
        if (f.size() < 3 || f[1].isEmpty() || f[0].isEmpty()) {
            continue;
        }
        out.append({f[1], f[0], f[2], f.size() > 3 ? f[3] : QString(), {}});
    }
    return out;
}

QList<BiwaGroup> parseBiwaCoreGroups(const QString& source) {
    static const QString marker = QStringLiteral("const ZINC_CORE_GROUPS = [");
    int i = static_cast<int>(source.indexOf(marker));
    if (i < 0) {
        return {};
    }
    i += marker.size();
    QList<BiwaGroup> groups;
    for (;;) {
        skipSpace(source, i);
        if (i >= source.size() || source.at(i) != QLatin1Char('[')) {
            break;  // the closing bracket of the table (or anything unexpected)
        }
        ++i;
        skipSpace(source, i);
        BiwaGroup group;
        if (!parseJsString(source, i, &group.title)) {
            return {};
        }
        skipSpace(source, i);
        QString names;
        for (;;) {
            QString part;
            if (!parseJsString(source, i, &part)) {
                return {};
            }
            names += QLatin1Char(' ') + part;
            skipSpace(source, i);
            if (i < source.size() && source.at(i) == QLatin1Char('+')) {
                ++i;
                skipSpace(source, i);
                continue;
            }
            break;
        }
        if (i >= source.size() || source.at(i) != QLatin1Char(']')) {
            return {};
        }
        ++i;
        group.names = names.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
        groups.append(group);
    }
    return groups;
}

QList<CatalogueEntry> buildBiwaCatalogue(const QList<BiwaGroup>& groups,
                                         const QList<CatalogueEntry>& signatures) {
    QHash<QString, CatalogueEntry> known;
    for (const CatalogueEntry& e : signatures) {
        known.insert(e.name, e);
    }
    QList<CatalogueEntry> out;
    QSet<QString> seen;
    for (const BiwaGroup& group : groups) {
        for (const QString& name : group.names) {
            if (name.startsWith(QLatin1Char('_')) || seen.contains(name)) {
                continue;
            }
            seen.insert(name);
            CatalogueEntry entry{name, QStringLiteral("procedure"), {}, {}, group.title};
            if (const auto it = known.constFind(name); it != known.constEnd()) {
                entry.kind = it->kind;
                entry.signature = it->signature;
                entry.doc = it->doc;
            }
            out.append(entry);
        }
    }
    std::sort(out.begin(), out.end(),
              [](const CatalogueEntry& a, const CatalogueEntry& b) { return a.name < b.name; });
    return out;
}

QList<CatalogueEntry> buildGambitCatalogue(const QList<CatalogueEntry>& manual,
                                           const QList<CatalogueEntry>& signatures) {
    QHash<QString, CatalogueEntry> byName;
    for (const CatalogueEntry& e : manual) {
        byName.insert(e.name, e);
    }
    for (const CatalogueEntry& e : signatures) {
        byName.insert(e.name, e);  // the curated R7RS entry wins over the manual's
    }
    QList<CatalogueEntry> out = byName.values();
    std::sort(out.begin(), out.end(),
              [](const CatalogueEntry& a, const CatalogueEntry& b) { return a.name < b.name; });
    return out;
}

const QList<CatalogueEntry>& schemeCatalogue(SchemeDialect dialect) {
    static QMutex mutex;
    static QList<CatalogueEntry> biwa;
    static QList<CatalogueEntry> gambit;
    static bool built = false;
    QMutexLocker lock(&mutex);
    if (!built) {
        const auto signatures =
            parseCatalogueText(readResource(QStringLiteral(":/zinc/assist/scheme_signatures.txt")));
        biwa = buildBiwaCatalogue(
            parseBiwaCoreGroups(readResource(QStringLiteral(":/zinc/assist/zinc_scheme_bootstrap.js"))),
            signatures);
        gambit = buildGambitCatalogue(
            parseCatalogueText(readResource(QStringLiteral(":/zinc/assist/gambit_catalogue.txt"))),
            signatures);
        built = true;
    }
    return dialect == SchemeDialect::Biwa ? biwa : gambit;
}

QList<CompletionItem> catalogueCompletions(const QList<CatalogueEntry>& entries, const QString& text,
                                           int cursor, bool explicitRequest) {
    if (!isValidOffset(text, cursor)) {
        return {};
    }
    const TokenRange token = identifierAt(text, cursor, TokenSyntax::Scheme);
    const QString prefix = text.mid(token.start, cursor - token.start);
    if (prefix.isEmpty() && !explicitRequest) {
        return {};
    }
    QList<CompletionItem> out;
    for (const CatalogueEntry& e : entries) {
        if (!e.name.startsWith(prefix)) {
            continue;
        }
        CompletionItem item;
        item.label = e.name;
        item.insertText = e.name;
        item.detail = !e.signature.isEmpty() ? e.signature : e.group;
        item.documentation = e.doc;
        item.replaceStart = token.start;
        item.replaceEnd = token.end;
        out.append(item);
        if (out.size() >= limits::kMaxCompletionItems) {
            break;
        }
    }
    return out;
}

std::optional<HoverInfo> catalogueHover(const QList<CatalogueEntry>& entries, const QString& text,
                                        int offset) {
    if (!isValidOffset(text, offset)) {
        return std::nullopt;
    }
    const TokenRange token = identifierAt(text, offset, TokenSyntax::Scheme);
    if (token.start >= token.end) {
        return std::nullopt;
    }
    const QString name = text.mid(token.start, token.end - token.start);
    const auto it = std::lower_bound(entries.cbegin(), entries.cend(), name,
                                     [](const CatalogueEntry& e, const QString& n) { return e.name < n; });
    if (it == entries.cend() || it->name != name) {
        return std::nullopt;
    }
    QStringList lines;
    lines << (!it->signature.isEmpty() ? it->signature : it->name + QLatin1String(": ") + it->kind);
    if (!it->doc.isEmpty()) {
        lines << it->doc;
    } else if (!it->group.isEmpty()) {
        lines << it->group;
    }
    return HoverInfo{lines.join(QLatin1Char('\n')), token.start, token.end};
}

std::shared_ptr<AssistSource> makeStaticSchemeSource(SchemeDialect dialect) {
    return std::make_shared<StaticSchemeSource>(dialect);
}

}  // namespace zinc::extensions
