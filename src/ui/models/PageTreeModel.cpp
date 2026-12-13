#include "ui/models/PageTreeModel.hpp"

#include "ui/LocaleManager.hpp"
#include "ui/TextCollation.hpp"

#include <QHash>
#include <QSet>
#include <QStringList>
#include <algorithm>
#include <functional>

namespace zinc::ui {

namespace {

// Splits text into alternating digit and non-digit runs, normalizing digits to ASCII.
QStringList title_runs(const QString& text) {
    QStringList runs;
    for (const QChar ch : text) {
        const bool digit = ch.isDigit();
        const QChar normalized = digit ? QChar(u'0' + ch.digitValue()) : ch;
        if (runs.isEmpty() || runs.last().front().isDigit() != digit) {
            runs.append(QString(normalized));
        } else {
            runs.last().append(normalized);
        }
    }
    return runs;
}

int compare_digit_runs(QStringView a, QStringView b) {
    while (a.size() > 1 && a.front() == u'0') a = a.mid(1);
    while (b.size() > 1 && b.front() == u'0') b = b.mid(1);
    if (a.size() != b.size()) return a.size() < b.size() ? -1 : 1;
    return a.compare(b);
}

// Compares titles so digit runs order by numeric value ("9" < "42" < "100").
int compareNumericAware(const QString& a, const QString& b) {
    const auto a_runs = title_runs(a);
    const auto b_runs = title_runs(b);
    const auto shared = std::min(a_runs.size(), b_runs.size());
    for (qsizetype i = 0; i < shared; ++i) {
        const auto& a_run = a_runs.at(i);
        const auto& b_run = b_runs.at(i);
        const int by_run = a_run.front().isDigit() && b_run.front().isDigit()
            ? compare_digit_runs(a_run, b_run)
            : compareUiText(a_run, b_run);
        if (by_run != 0) return by_run;
    }
    if (a_runs.size() != b_runs.size()) return a_runs.size() < b_runs.size() ? -1 : 1;
    return compareUiText(a, b);
}

QString property_name_for_role(int role) {
    switch (role) {
        case PageTreeModel::KindRole:
            return QStringLiteral("kind");
        case PageTreeModel::PageIdRole:
            return QStringLiteral("pageId");
        case PageTreeModel::NotebookIdRole:
            return QStringLiteral("notebookId");
        case PageTreeModel::TitleRole:
            return QStringLiteral("title");
        case PageTreeModel::IconRole:
            return QStringLiteral("icon");
        case PageTreeModel::ParentIdRole:
            return QStringLiteral("parentId");
        case PageTreeModel::ExpandedRole:
            return QStringLiteral("expanded");
        case PageTreeModel::DepthRole:
            return QStringLiteral("depth");
        case PageTreeModel::SortOrderRole:
            return QStringLiteral("sortOrder");
        case PageTreeModel::CreatedAtRole:
            return QStringLiteral("createdAt");
        case PageTreeModel::UpdatedAtRole:
            return QStringLiteral("updatedAt");
        case PageTreeModel::HasChildrenRole:
            return QStringLiteral("hasChildren");
        case PageTreeModel::RowVisibleRole:
            return QStringLiteral("rowVisible");
        case PageTreeModel::IsSharedRole:
            return QStringLiteral("isShared");
        case PageTreeModel::IsIncomingSharedRole:
            return QStringLiteral("isIncomingSharedPage");
        case PageTreeModel::EntryRole:
            return QStringLiteral("entry");
        default:
            return {};
    }
}

} // namespace

PageTreeModel::PageTreeModel(QObject* parent)
    : QAbstractListModel(parent)
{
    connect(&LocaleManager::instance(), &LocaleManager::languageChanged, this, &PageTreeModel::retranslate);
}

QString PageTreeModel::placeholderTitle(const TreeRow& row) {
    if (row.kind == QStringLiteral("shared-root")) return tr("Shared");
    if (row.kind == QStringLiteral("shared-direction"))
        return row.notebook_id == QStringLiteral("shared-outgoing") ? tr("Shared by me") : tr("Shared with me");
    if (row.kind == QStringLiteral("shared-user")) return tr("Unknown User");
    if (row.kind == QStringLiteral("shared-notebook")) return tr("Shared Notebook");
    return row.title;
}

void PageTreeModel::retranslate() {
    for (int i = 0; i < count(); ++i) {
        auto& row = rows_[static_cast<size_t>(i)];
        if (!row.placeholder_title) continue;
        const auto title = placeholderTitle(row);
        if (title == row.title) continue;
        row.title = title;
        emit dataChanged(index(i), index(i), {TitleRole});
    }
}

int PageTreeModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid()) return 0;
    return static_cast<int>(rows_.size());
}

QVariant PageTreeModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= static_cast<int>(rows_.size())) {
        return {};
    }

    const auto& row = rows_[static_cast<size_t>(index.row())];
    switch (role) {
        case KindRole:
            return row.kind;
        case PageIdRole:
            return row.page_id;
        case NotebookIdRole:
            return row.notebook_id;
        case TitleRole:
        case Qt::DisplayRole:
            return row.title;
        case IconRole:
            return row.icon;
        case ParentIdRole:
            return row.parent_id;
        case ExpandedRole:
            return row.expanded;
        case DepthRole:
            return row.depth;
        case SortOrderRole:
            return row.sort_order;
        case CreatedAtRole:
            return row.created_at;
        case UpdatedAtRole:
            return row.updated_at;
        case HasChildrenRole:
            return row.has_children;
        case RowVisibleRole:
            return row.row_visible;
        case IsSharedRole:
            return row.is_shared;
        case IsIncomingSharedRole:
            return row.is_incoming_shared;
        case EntryRole:
            return row.entry;
        default:
            return {};
    }
}

bool PageTreeModel::setData(const QModelIndex& index, const QVariant& value, int role) {
    if (!index.isValid() || index.row() < 0 || index.row() >= static_cast<int>(rows_.size())) {
        return false;
    }

    auto& row = rows_[static_cast<size_t>(index.row())];
    switch (role) {
        case KindRole:
            row.kind = value.toString();
            break;
        case PageIdRole:
            row.page_id = value.toString();
            break;
        case NotebookIdRole:
            row.notebook_id = value.toString();
            break;
        case TitleRole:
            row.title = value.toString();
            break;
        case IconRole:
            row.icon = value.toString();
            break;
        case ParentIdRole:
            row.parent_id = value.toString();
            break;
        case ExpandedRole:
            row.expanded = value.toBool();
            break;
        case DepthRole:
            row.depth = value.toInt();
            break;
        case SortOrderRole:
            row.sort_order = value.toInt();
            break;
        case CreatedAtRole:
            row.created_at = value.toString();
            break;
        case UpdatedAtRole:
            row.updated_at = value.toString();
            break;
        case HasChildrenRole:
            row.has_children = value.toBool();
            break;
        case RowVisibleRole:
            row.row_visible = value.toBool();
            break;
        case IsSharedRole:
            row.is_shared = value.toBool();
            break;
        case IsIncomingSharedRole:
            row.is_incoming_shared = value.toBool();
            break;
        case EntryRole:
            row.entry = value.toMap();
            break;
        default:
            return false;
    }

    row = normalize(row);
    emit dataChanged(index, index, {role});
    return true;
}

QHash<int, QByteArray> PageTreeModel::roleNames() const {
    return {
        {KindRole, "kind"},
        {PageIdRole, "pageId"},
        {NotebookIdRole, "notebookId"},
        {TitleRole, "title"},
        {IconRole, "icon"},
        {ParentIdRole, "parentId"},
        {ExpandedRole, "expanded"},
        {DepthRole, "depth"},
        {SortOrderRole, "sortOrder"},
        {CreatedAtRole, "createdAt"},
        {UpdatedAtRole, "updatedAt"},
        {HasChildrenRole, "hasChildren"},
        {RowVisibleRole, "rowVisible"},
        {IsSharedRole, "isShared"},
        {IsIncomingSharedRole, "isIncomingSharedPage"},
        {EntryRole, "entry"},
    };
}

Qt::ItemFlags PageTreeModel::flags(const QModelIndex& index) const {
    if (!index.isValid()) return Qt::NoItemFlags;
    return Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable;
}

QVariantMap PageTreeModel::get(int index) const {
    if (index < 0 || index >= static_cast<int>(rows_.size())) return {};
    return toVariantMap(rows_[static_cast<size_t>(index)]);
}

void PageTreeModel::setProperty(int index, const QString& property, const QVariant& value) {
    const auto role = roleForPropertyName(property);
    if (role < 0) return;
    setData(this->index(index, 0), value, role);
}

void PageTreeModel::insert(int index, const QVariantMap& row) {
    const int old_count = count();
    const int at = std::max(0, std::min(index, old_count));
    beginInsertRows(QModelIndex(), at, at);
    rows_.insert(rows_.begin() + at, normalize(fromVariantMap(row)));
    endInsertRows();
    emitCountChangedIfNeeded(old_count);
}

void PageTreeModel::append(const QVariantMap& row) {
    insert(count(), row);
}

void PageTreeModel::remove(int index, int countToRemove) {
    if (countToRemove <= 0 || index < 0 || index >= count()) return;
    const int old_count = count();
    const int last = std::min(index + countToRemove, old_count) - 1;
    if (last < index) return;
    beginRemoveRows(QModelIndex(), index, last);
    rows_.erase(rows_.begin() + index, rows_.begin() + last + 1);
    endRemoveRows();
    emitCountChangedIfNeeded(old_count);
}

void PageTreeModel::clear() {
    if (rows_.empty()) return;
    const int old_count = count();
    beginResetModel();
    rows_.clear();
    endResetModel();
    emitCountChangedIfNeeded(old_count);
}

void PageTreeModel::rebuild(const QVariantList& pages,
                            const QVariantList& notebooks,
                            const QVariantMap& expandedStateByNodeKey,
                            const QString& sortMode,
                            const QVariantList& workspaceRows,
                            const QVariantList& outgoingShares) {
    // Outgoing share rows reference local pages and notebooks, which shared-only mode filters out below.
    QHash<QString, QVariantMap> local_page_by_id;
    QHash<QString, std::vector<QVariantMap>> local_pages_by_notebook;
    QHash<QString, QVariantMap> notebook_by_id;
    if (!outgoingShares.isEmpty()) {
        for (const auto& value : pages) {
            const auto map = value.toMap();
            if (map.value(QStringLiteral("isIncomingSharedPage")).toBool()) continue;
            local_page_by_id.insert(map.value(QStringLiteral("pageId")).toString(), map);
            const auto notebook_id = map.value(QStringLiteral("notebookId")).toString();
            if (!notebook_id.isEmpty()) {
                local_pages_by_notebook[notebook_id].push_back(map);
            }
        }
        for (const auto& value : notebooks) {
            const auto map = value.toMap();
            notebook_by_id.insert(map.value(QStringLiteral("notebookId")).toString(), map);
        }
    }

    std::vector<TreeRow> page_rows;
    page_rows.reserve(static_cast<size_t>(pages.size()));
    for (const auto& value : pages) {
        const auto map = value.toMap();
        const bool incoming = map.value(QStringLiteral("isIncomingSharedPage")).toBool();
        if (incoming && map.value(QStringLiteral("shareState")).toString() == QStringLiteral("revoked")) {
            continue;
        }
        if (shared_only_ && !incoming) continue;
        auto row = fromVariantMap(map);
        row.kind = QStringLiteral("page");
        page_rows.push_back(normalize(std::move(row)));
    }

    std::vector<TreeRow> notebook_rows;
    notebook_rows.reserve(static_cast<size_t>(notebooks.size()));
    for (const auto& value : shared_only_ ? QVariantList{} : notebooks) {
        auto row = fromVariantMap(value.toMap());
        row.kind = QStringLiteral("notebook");
        row.page_id.clear();
        row.parent_id.clear();
        row.depth = 0;
        notebook_rows.push_back(normalize(std::move(row)));
    }

    std::vector<TreeRow> local_page_rows;
    std::vector<TreeRow> shared_page_rows;
    local_page_rows.reserve(page_rows.size());
    shared_page_rows.reserve(page_rows.size());
    for (const auto& row : page_rows) {
        if (row.is_incoming_shared) {
            shared_page_rows.push_back(row);
        } else {
            local_page_rows.push_back(row);
        }
    }

    QHash<QString, std::vector<TreeRow>> pages_by_notebook;
    for (const auto& row : local_page_rows) {
        pages_by_notebook[row.notebook_id].push_back(row);
    }

    auto expanded_for_node = [&](const QString& kind, const QString& pageId, const QString& notebookId) {
        const auto key = nodeKeyForParts(kind, pageId, notebookId);
        const auto it = expandedStateByNodeKey.constFind(key);
        return it == expandedStateByNodeKey.cend() ? true : it->toBool();
    };

    const auto compare_rows_for_sort = [&](const TreeRow& a, const TreeRow& b) {
        const auto mode = normalizedSortMode(sortMode);
        if (mode == QStringLiteral("updatedAt")) {
            return compareTimestampDesc(QStringLiteral("updatedAt"), a, b, numeric_title_sort_) < 0;
        }
        if (mode == QStringLiteral("createdAt")) {
            return compareTimestampDesc(QStringLiteral("createdAt"), a, b, numeric_title_sort_) < 0;
        }
        return compareAlpha(a, b, numeric_title_sort_) < 0;
    };

    auto children_map_for = [&](const std::vector<TreeRow>& source) {
        QHash<QString, std::vector<TreeRow>> children;
        for (const auto& row : source) {
            children[row.parent_id].push_back(row);
        }
        for (auto it = children.begin(); it != children.end(); ++it) {
            auto& siblings = it.value();
            std::sort(siblings.begin(), siblings.end(), compare_rows_for_sort);
        }
        return children;
    };

    std::vector<TreeRow> next_rows;

    std::function<void(const QHash<QString, std::vector<TreeRow>>&,
                       const QString&,
                       int,
                       const QString&)> append_tree;
    append_tree = [&](const QHash<QString, std::vector<TreeRow>>& children,
                      const QString& parentId,
                      int depthBase,
                      const QString& notebookId) {
        const auto kids = children.value(parentId);
        for (const auto& child : kids) {
            auto row = child;
            row.depth = depthBase;
            row.notebook_id = notebookId;
            row.expanded = expanded_for_node(QStringLiteral("page"), row.page_id, notebookId);
            next_rows.push_back(std::move(row));
            append_tree(children, child.page_id, depthBase + 1, notebookId);
        }
    };

    const auto loose_pages_children = children_map_for(pages_by_notebook.value(QString()));
    append_tree(loose_pages_children, QString(), 0, QString());

    std::sort(notebook_rows.begin(), notebook_rows.end(), compare_rows_for_sort);

    for (const auto& notebook : notebook_rows) {
        if (notebook.notebook_id.isEmpty()) continue;
        auto row = notebook;
        row.expanded = expanded_for_node(QStringLiteral("notebook"), QString(), row.notebook_id);
        next_rows.push_back(std::move(row));
        append_tree(children_map_for(pages_by_notebook.value(notebook.notebook_id)),
                    QString(),
                    1,
                    notebook.notebook_id);
    }

    // Outgoing grants grouped by contact; rows whose page or notebook no longer exists are dropped.
    struct OutgoingContact {
        QString name;
        std::vector<QVariantMap> pages;
        std::vector<QVariantMap> notebooks;
    };
    QHash<QString, OutgoingContact> outgoing_by_contact;
    for (const auto& value : outgoingShares) {
        const auto grant = value.toMap();
        const auto contact_id = grant.value(QStringLiteral("contactId")).toString().trimmed();
        const auto id = grant.value(QStringLiteral("id")).toString();
        if (contact_id.isEmpty() || id.isEmpty()) continue;
        const bool is_notebook = grant.value(QStringLiteral("kind")).toString() == QStringLiteral("notebook");
        const auto& source = is_notebook ? notebook_by_id : local_page_by_id;
        const auto it = source.constFind(id);
        if (it == source.cend()) continue;
        auto& contact = outgoing_by_contact[contact_id];
        const auto name = grant.value(QStringLiteral("displayName")).toString().trimmed();
        contact.name = name.isEmpty() ? contact_id : name;
        (is_notebook ? contact.notebooks : contact.pages).push_back(*it);
    }

    // An empty title shows the row's translated placeholder (section names).
    const auto push_group_row = [&](const QString& kind, const QString& nodeId, const QString& title,
                                    const QString& icon, int depth) {
        TreeRow row;
        row.kind = kind;
        row.notebook_id = nodeId;
        row.placeholder_title = title.isEmpty();
        row.title = row.placeholder_title ? placeholderTitle(row) : title;
        row.icon = icon;
        row.is_shared = true;
        row.depth = depth;
        row.expanded = expanded_for_node(kind, QString(), nodeId);
        next_rows.push_back(std::move(row));
    };

    const auto shared_section_start = next_rows.size();
    if (!shared_page_rows.empty() || !outgoing_by_contact.isEmpty()) {
        push_group_row(QStringLiteral("shared-root"), QStringLiteral("shared-root"), {}, QStringLiteral("⇄"), 0);
    }
    if (!shared_page_rows.empty()) {
        push_group_row(QStringLiteral("shared-direction"), QStringLiteral("shared-incoming"), {}, QStringLiteral("↘"), 1);

        QHash<QString, std::vector<TreeRow>> pages_by_owner;
        QHash<QString, QString> owner_names;
        for (const auto& row : shared_page_rows) {
            const auto owner_key = !row.share_owner_contact_id.trimmed().isEmpty()
                ? row.share_owner_contact_id.trimmed()
                : (!row.share_owner_name.trimmed().isEmpty()
                    ? row.share_owner_name.trimmed().toCaseFolded()
                    : QStringLiteral("unknown"));
            pages_by_owner[owner_key].push_back(row);
            if (!row.share_owner_name.trimmed().isEmpty()) {
                owner_names[owner_key] = row.share_owner_name.trimmed();
            }
        }

        auto owner_keys = pages_by_owner.keys();
        std::sort(owner_keys.begin(), owner_keys.end(), [&](const QString& a, const QString& b) {
            const auto a_name = owner_names.value(a, a);
            const auto b_name = owner_names.value(b, b);
            return compareUiText(a_name.toCaseFolded(), b_name.toCaseFolded()) < 0;
        });

        for (const auto& owner_key : owner_keys) {
            const auto owner_row_id = QStringLiteral("shared-user:") + owner_key;
            TreeRow owner_row;
            owner_row.kind = QStringLiteral("shared-user");
            owner_row.notebook_id = owner_row_id;
            owner_row.placeholder_title = !owner_names.contains(owner_key);
            owner_row.title = owner_row.placeholder_title ? placeholderTitle(owner_row) : owner_names.value(owner_key);
            owner_row.icon = QStringLiteral("●");
            owner_row.is_shared = true;
            owner_row.depth = 2;
            owner_row.expanded = expanded_for_node(owner_row.kind, QString(), owner_row.notebook_id);
            next_rows.push_back(std::move(owner_row));

            QHash<QString, std::vector<TreeRow>> owner_pages_by_notebook;
            QHash<QString, QString> notebook_names;
            for (const auto& row : pages_by_owner.value(owner_key)) {
                const auto notebook_id = row.share_source_notebook_name.trimmed().isEmpty()
                    ? QString{}
                    : row.share_source_notebook_id;
                owner_pages_by_notebook[notebook_id].push_back(row);
                if (!notebook_id.isEmpty()) {
                    notebook_names[notebook_id] = row.share_source_notebook_name.trimmed();
                }
            }

            const auto append_shared_pages = [&](const std::vector<TreeRow>& source, int depth_base) {
                QSet<QString> available_source_ids;
                QHash<QString, QString> local_id_by_source;
                for (const auto& row : source) {
                    available_source_ids.insert(row.source_page_id);
                    local_id_by_source[row.source_page_id] = row.page_id;
                }

                QHash<QString, std::vector<TreeRow>> children;
                for (const auto& row : source) {
                    const auto source_parent = available_source_ids.contains(row.share_source_parent_page_id)
                        ? row.share_source_parent_page_id
                        : QString{};
                    children[source_parent].push_back(row);
                }
                for (auto it = children.begin(); it != children.end(); ++it) {
                    std::sort(it.value().begin(), it.value().end(), compare_rows_for_sort);
                }

                std::function<void(const QString&, int)> append_children;
                append_children = [&](const QString& source_parent_id, int depth) {
                    for (const auto& child : children.value(source_parent_id)) {
                        auto row = child;
                        row.depth = depth;
                        row.parent_id = local_id_by_source.value(source_parent_id);
                        row.expanded = expanded_for_node(QStringLiteral("page"), row.page_id, row.notebook_id);
                        next_rows.push_back(std::move(row));
                        append_children(child.source_page_id, depth + 1);
                    }
                };
                append_children(QString{}, depth_base);
            };

            append_shared_pages(owner_pages_by_notebook.value(QString{}), 3);

            auto notebook_ids = owner_pages_by_notebook.keys();
            notebook_ids.removeAll(QString{});
            std::sort(notebook_ids.begin(), notebook_ids.end(), [&](const QString& a, const QString& b) {
                const auto a_name = notebook_names.value(a, tr("Shared Notebook"));
                const auto b_name = notebook_names.value(b, tr("Shared Notebook"));
                return compareUiText(a_name.toCaseFolded(), b_name.toCaseFolded()) < 0;
            });
            for (const auto& notebook_id : notebook_ids) {
                TreeRow notebook_row;
                notebook_row.kind = QStringLiteral("shared-notebook");
                notebook_row.notebook_id = QStringLiteral("shared-notebook:") + owner_key + QStringLiteral(":") + notebook_id;
                notebook_row.placeholder_title = !notebook_names.contains(notebook_id);
                notebook_row.title = notebook_row.placeholder_title ? placeholderTitle(notebook_row) : notebook_names.value(notebook_id);
                notebook_row.icon = QStringLiteral("📁");
                notebook_row.is_shared = true;
                notebook_row.depth = 3;
                notebook_row.expanded = expanded_for_node(notebook_row.kind, QString(), notebook_row.notebook_id);
                next_rows.push_back(std::move(notebook_row));
                append_shared_pages(owner_pages_by_notebook.value(notebook_id), 4);
            }
        }
    }

    if (!outgoing_by_contact.isEmpty()) {
        push_group_row(QStringLiteral("shared-direction"), QStringLiteral("shared-outgoing"), {}, QStringLiteral("↗"), 1);

        auto contact_ids = outgoing_by_contact.keys();
        std::sort(contact_ids.begin(), contact_ids.end(), [&](const QString& a, const QString& b) {
            const auto by_name = compareUiText(outgoing_by_contact.value(a).name.toCaseFolded(),
                                                outgoing_by_contact.value(b).name.toCaseFolded());
            return by_name != 0 ? by_name < 0 : a < b;
        });

        for (const auto& contact_id : contact_ids) {
            const auto& contact = outgoing_by_contact[contact_id];
            // The same local page can be shared with several contacts, so node ids are scoped per contact.
            const auto scope = QStringLiteral("shared-out:") + contact_id + QLatin1Char(':');
            push_group_row(QStringLiteral("shared-user"), QStringLiteral("shared-user-out:") + contact_id,
                           contact.name, QStringLiteral("●"), 2);

            // Nest each shared page under its nearest local parent included in the same group.
            const auto append_outgoing_pages = [&](const std::vector<QVariantMap>& page_maps, int depth_base) {
                QSet<QString> included_ids;
                for (const auto& map : page_maps) {
                    const auto page_id = map.value(QStringLiteral("pageId")).toString();
                    if (!page_id.isEmpty()) included_ids.insert(page_id);
                }
                QSet<QString> seen_ids;
                QHash<QString, std::vector<TreeRow>> children;
                for (const auto& map : page_maps) {
                    auto row = normalize(fromVariantMap(map));
                    if (row.page_id.isEmpty() || seen_ids.contains(row.page_id)) continue;
                    seen_ids.insert(row.page_id);
                    QString parent = row.parent_id;
                    while (!parent.isEmpty() && !included_ids.contains(parent)) {
                        parent = local_page_by_id.value(parent).value(QStringLiteral("parentId")).toString();
                    }
                    const auto orig_notebook_id = row.notebook_id;
                    row.kind = QStringLiteral("shared-out-page");
                    row.parent_id = parent;
                    row.entry = QVariantMap{{QStringLiteral("notebookId"), orig_notebook_id}};
                    row.notebook_id = scope + row.page_id;
                    row.is_shared = true;
                    children[parent].push_back(std::move(row));
                }
                for (auto it = children.begin(); it != children.end(); ++it) {
                    std::sort(it.value().begin(), it.value().end(), compare_rows_for_sort);
                }
                std::function<void(const QString&, int)> append_outgoing;
                append_outgoing = [&](const QString& parent_id, int depth) {
                    for (const auto& child : children.value(parent_id)) {
                        auto row = child;
                        row.depth = depth;
                        row.expanded = expanded_for_node(row.kind, QString(), row.notebook_id);
                        next_rows.push_back(std::move(row));
                        append_outgoing(child.page_id, depth + 1);
                    }
                };
                append_outgoing(QString{}, depth_base);
            };

            std::vector<TreeRow> notebook_refs;
            QSet<QString> shared_notebook_ids;
            for (const auto& map : contact.notebooks) {
                auto row = fromVariantMap(map);
                if (row.notebook_id.isEmpty() || shared_notebook_ids.contains(row.notebook_id)) continue;
                shared_notebook_ids.insert(row.notebook_id);
                const auto orig_notebook_id = row.notebook_id;
                row.kind = QStringLiteral("shared-out-notebook");
                row.entry = QVariantMap{{QStringLiteral("notebookId"), orig_notebook_id}};
                row.notebook_id = scope + orig_notebook_id;
                row.page_id.clear();
                row.parent_id.clear();
                row.icon = QStringLiteral("📁");
                row.is_shared = true;
                notebook_refs.push_back(normalize(std::move(row)));
            }
            std::sort(notebook_refs.begin(), notebook_refs.end(), compare_rows_for_sort);
            for (auto& row : notebook_refs) {
                const auto orig_notebook_id = row.entry.value(QStringLiteral("notebookId")).toString();
                row.depth = 3;
                row.expanded = expanded_for_node(row.kind, QString(), row.notebook_id);
                next_rows.push_back(std::move(row));
                append_outgoing_pages(local_pages_by_notebook.value(orig_notebook_id), 4);
            }

            std::vector<QVariantMap> standalone_pages;
            standalone_pages.reserve(contact.pages.size());
            for (const auto& map : contact.pages) {
                const auto notebook_id = map.value(QStringLiteral("notebookId")).toString();
                if (!notebook_id.isEmpty() && shared_notebook_ids.contains(notebook_id)) continue;
                standalone_pages.push_back(map);
            }
            append_outgoing_pages(standalone_pages, 3);
        }
    }

    if (shared_pages_first_) {
        std::rotate(next_rows.begin(),
                    next_rows.begin() + static_cast<std::ptrdiff_t>(shared_section_start),
                    next_rows.end());
    }

    // Workspace file and trash rows arrive already ordered; only expansion is restored here.
    for (const auto& value : shared_only_ ? QVariantList{} : workspaceRows) {
        auto row = fromVariantMap(value.toMap());
        const auto key = nodeKeyForParts(row.kind, QString(), row.notebook_id);
        const auto it = expandedStateByNodeKey.constFind(key);
        if (it != expandedStateByNodeKey.cend()) row.expanded = it->toBool();
        next_rows.push_back(std::move(row));
    }

    beginResetModel();
    rows_ = std::move(next_rows);
    updateDerivedState();
    endResetModel();
    emit countChanged();
}

void PageTreeModel::refreshDerivedState() {
    if (updateDerivedState()) {
        emit dataChanged(index(0, 0), index(count() - 1, 0), {HasChildrenRole, RowVisibleRole});
    }
}

bool PageTreeModel::updateDerivedState() {
    if (rows_.empty()) return false;

    std::vector<bool> next_has_children(rows_.size(), false);
    std::vector<bool> next_visible(rows_.size(), false);
    std::vector<bool> child_visibility_by_depth(1, true);
    bool changed = false;

    for (size_t i = 0; i < rows_.size(); ++i) {
        const auto& row = rows_[i];
        const auto depth = std::max(0, row.depth);
        if (static_cast<size_t>(depth) >= child_visibility_by_depth.size()) {
            child_visibility_by_depth.resize(static_cast<size_t>(depth) + 1, true);
        }
        const bool visible_now = child_visibility_by_depth[static_cast<size_t>(depth)];
        next_visible[i] = visible_now;

        if (child_visibility_by_depth.size() <= static_cast<size_t>(depth + 1)) {
            child_visibility_by_depth.resize(static_cast<size_t>(depth + 2), true);
        }
        child_visibility_by_depth[static_cast<size_t>(depth + 1)] = visible_now && row.expanded;
        child_visibility_by_depth.resize(static_cast<size_t>(depth + 2));

        if (i + 1 < rows_.size()) {
            next_has_children[i] = rows_[i + 1].depth > depth;
        }
    }

    for (size_t i = 0; i < rows_.size(); ++i) {
        auto& row = rows_[i];
        if (row.has_children != next_has_children[i]) {
            row.has_children = next_has_children[i];
            changed = true;
        }
        if (row.row_visible != next_visible[i]) {
            row.row_visible = next_visible[i];
            changed = true;
        }
    }

    return changed;
}

PageTreeModel::TreeRow PageTreeModel::normalize(TreeRow row) {
    static const QStringList valid_kinds{
        QStringLiteral("page"),
        QStringLiteral("notebook"),
        QStringLiteral("shared-root"),
        QStringLiteral("shared-user"),
        QStringLiteral("shared-notebook"),
        QStringLiteral("shared-direction"),
        QStringLiteral("shared-out-page"),
        QStringLiteral("shared-out-notebook"),
        QStringLiteral("files-root"),
        QStringLiteral("file-folder"),
        QStringLiteral("file"),
        QStringLiteral("trash-root"),
        QStringLiteral("trash-item"),
        QStringLiteral("trash-page"),
    };
    if (!valid_kinds.contains(row.kind)) row.kind = QStringLiteral("page");
    if (row.kind == QStringLiteral("page") && row.icon.trimmed().isEmpty()) {
        row.icon = QStringLiteral("📄");
    }
    row.depth = std::max(0, row.depth);
    return row;
}

PageTreeModel::TreeRow PageTreeModel::fromVariantMap(const QVariantMap& map) {
    TreeRow row;
    row.kind = map.value(QStringLiteral("kind"), QStringLiteral("page")).toString();
    row.page_id = map.value(QStringLiteral("pageId")).toString();
    row.notebook_id = map.value(QStringLiteral("notebookId")).toString();
    row.title = map.value(QStringLiteral("title"), map.value(QStringLiteral("name"))).toString();
    row.icon = map.value(QStringLiteral("icon"), QStringLiteral("📄")).toString();
    row.parent_id = map.value(QStringLiteral("parentId")).toString();
    row.expanded = map.value(QStringLiteral("expanded"), true).toBool();
    row.depth = map.value(QStringLiteral("depth")).toInt();
    row.sort_order = map.value(QStringLiteral("sortOrder")).toInt();
    row.created_at = map.value(QStringLiteral("createdAt")).toString();
    row.updated_at = map.value(QStringLiteral("updatedAt")).toString();
    row.has_children = map.value(QStringLiteral("hasChildren")).toBool();
    row.row_visible = map.contains(QStringLiteral("rowVisible"))
        ? map.value(QStringLiteral("rowVisible")).toBool()
        : true;
    row.is_shared = map.value(QStringLiteral("isShared")).toBool();
    row.is_incoming_shared = map.value(QStringLiteral("isIncomingSharedPage")).toBool();
    row.share_owner_contact_id = map.value(QStringLiteral("shareOwnerContactId")).toString();
    row.share_owner_name = map.value(QStringLiteral("shareOwnerName")).toString();
    row.source_page_id = map.value(QStringLiteral("sourcePageId")).toString();
    row.share_source_notebook_id = map.value(QStringLiteral("shareSourceNotebookId")).toString();
    row.share_source_notebook_name = map.value(QStringLiteral("shareSourceNotebookName")).toString();
    row.share_source_parent_page_id = map.value(QStringLiteral("shareSourceParentPageId")).toString();
    row.storage_notebook_id = row.notebook_id;
    row.storage_parent_id = row.parent_id;
    row.storage_depth = row.depth;
    row.entry = map.value(QStringLiteral("entry")).toMap();
    return normalize(std::move(row));
}

QVariantMap PageTreeModel::toVariantMap(const TreeRow& row) {
    QVariantMap map;
    map.insert(QStringLiteral("kind"), row.kind);
    map.insert(QStringLiteral("pageId"), row.page_id);
    map.insert(QStringLiteral("notebookId"), row.notebook_id);
    map.insert(QStringLiteral("title"), row.title);
    map.insert(QStringLiteral("icon"), row.icon.isEmpty() ? QStringLiteral("📄") : row.icon);
    map.insert(QStringLiteral("parentId"), row.parent_id);
    map.insert(QStringLiteral("expanded"), row.expanded);
    map.insert(QStringLiteral("depth"), row.depth);
    map.insert(QStringLiteral("sortOrder"), row.sort_order);
    map.insert(QStringLiteral("createdAt"), row.created_at);
    map.insert(QStringLiteral("updatedAt"), row.updated_at);
    map.insert(QStringLiteral("hasChildren"), row.has_children);
    map.insert(QStringLiteral("rowVisible"), row.row_visible);
    map.insert(QStringLiteral("isShared"), row.is_shared);
    map.insert(QStringLiteral("isIncomingSharedPage"), row.is_incoming_shared);
    map.insert(QStringLiteral("shareOwnerContactId"), row.share_owner_contact_id);
    map.insert(QStringLiteral("shareOwnerName"), row.share_owner_name);
    map.insert(QStringLiteral("sourcePageId"), row.source_page_id);
    map.insert(QStringLiteral("shareSourceNotebookId"), row.share_source_notebook_id);
    map.insert(QStringLiteral("shareSourceNotebookName"), row.share_source_notebook_name);
    map.insert(QStringLiteral("shareSourceParentPageId"), row.share_source_parent_page_id);
    map.insert(QStringLiteral("storageNotebookId"), row.storage_notebook_id);
    map.insert(QStringLiteral("storageParentId"), row.storage_parent_id);
    map.insert(QStringLiteral("storageDepth"), row.storage_depth);
    map.insert(QStringLiteral("entry"), row.entry);
    return map;
}

int PageTreeModel::roleForPropertyName(const QString& property) {
    if (property == QStringLiteral("kind")) return KindRole;
    if (property == QStringLiteral("pageId")) return PageIdRole;
    if (property == QStringLiteral("notebookId")) return NotebookIdRole;
    if (property == QStringLiteral("title")) return TitleRole;
    if (property == QStringLiteral("icon")) return IconRole;
    if (property == QStringLiteral("parentId")) return ParentIdRole;
    if (property == QStringLiteral("expanded")) return ExpandedRole;
    if (property == QStringLiteral("depth")) return DepthRole;
    if (property == QStringLiteral("sortOrder")) return SortOrderRole;
    if (property == QStringLiteral("createdAt")) return CreatedAtRole;
    if (property == QStringLiteral("updatedAt")) return UpdatedAtRole;
    if (property == QStringLiteral("hasChildren")) return HasChildrenRole;
    if (property == QStringLiteral("rowVisible")) return RowVisibleRole;
    if (property == QStringLiteral("isShared")) return IsSharedRole;
    if (property == QStringLiteral("isIncomingSharedPage")) return IsIncomingSharedRole;
    if (property == QStringLiteral("entry")) return EntryRole;
    return -1;
}

QString PageTreeModel::nodeKeyForParts(const QString& kind, const QString& pageId, const QString& notebookId) {
    if (kind == QStringLiteral("page")) return QStringLiteral("page:") + pageId;
    return kind + QStringLiteral(":") + notebookId;
}

void PageTreeModel::setNumericTitleSort(bool enabled) {
    if (numeric_title_sort_ == enabled) return;
    numeric_title_sort_ = enabled;
    emit numericTitleSortChanged();
}

void PageTreeModel::setSharedOnly(bool enabled) {
    if (shared_only_ == enabled) return;
    shared_only_ = enabled;
    emit sharedOnlyChanged();
}

void PageTreeModel::setSharedPagesFirst(bool enabled) {
    if (shared_pages_first_ == enabled) return;
    shared_pages_first_ = enabled;
    emit sharedPagesFirstChanged();
}

int PageTreeModel::compareTitles(const QString& a, const QString& b) const {
    return numeric_title_sort_ ? compareNumericAware(a.toLower(), b.toLower())
                               : compareUiText(a.toLower(), b.toLower());
}

int PageTreeModel::compareAlpha(const TreeRow& a, const TreeRow& b, bool numeric) {
    const auto a_title = a.title.toLower();
    const auto b_title = b.title.toLower();
    const auto by_title = numeric ? compareNumericAware(a_title, b_title)
                                  : compareUiText(a_title, b_title);
    if (by_title != 0) return by_title;
    const auto a_id = !a.page_id.isEmpty() ? a.page_id : a.notebook_id;
    const auto b_id = !b.page_id.isEmpty() ? b.page_id : b.notebook_id;
    return a_id.compare(b_id);
}

int PageTreeModel::compareTimestampDesc(const QString& field, const TreeRow& a, const TreeRow& b, bool numeric) {
    const auto a_ts = field == QStringLiteral("updatedAt") ? a.updated_at : a.created_at;
    const auto b_ts = field == QStringLiteral("updatedAt") ? b.updated_at : b.created_at;
    const auto by_ts = QString::compare(b_ts, a_ts);
    if (by_ts != 0) return by_ts;
    const auto by_alpha = compareAlpha(a, b, numeric);
    if (by_alpha != 0) return by_alpha;
    return a.sort_order - b.sort_order;
}

QString PageTreeModel::normalizedSortMode(const QString& sortMode) {
    if (sortMode == QStringLiteral("updatedAt")) return QStringLiteral("updatedAt");
    if (sortMode == QStringLiteral("createdAt")) return QStringLiteral("createdAt");
    return QStringLiteral("alphabetical");
}

void PageTreeModel::emitCountChangedIfNeeded(int oldCount) {
    if (oldCount != count()) {
        emit countChanged();
    }
}

} // namespace zinc::ui
