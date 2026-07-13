#include "ui/models/PageTreeModel.hpp"

#include <QHash>
#include <QStringList>
#include <algorithm>
#include <functional>
#include <optional>

namespace zinc::ui {

namespace {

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
        default:
            return {};
    }
}

} // namespace

PageTreeModel::PageTreeModel(QObject* parent)
    : QAbstractListModel(parent)
{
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
                            const QString& sortMode) {
    std::vector<TreeRow> page_rows;
    page_rows.reserve(static_cast<size_t>(pages.size()));
    for (const auto& value : pages) {
        auto row = fromVariantMap(value.toMap());
        row.kind = QStringLiteral("page");
        page_rows.push_back(normalize(std::move(row)));
    }

    std::vector<TreeRow> notebook_rows;
    notebook_rows.reserve(static_cast<size_t>(notebooks.size()));
    for (const auto& value : notebooks) {
        auto row = fromVariantMap(value.toMap());
        row.kind = QStringLiteral("notebook");
        row.page_id.clear();
        row.parent_id.clear();
        row.depth = 0;
        notebook_rows.push_back(normalize(std::move(row)));
    }

    QHash<QString, std::vector<TreeRow>> pages_by_notebook;
    for (const auto& row : page_rows) {
        pages_by_notebook[row.notebook_id].push_back(row);
    }

    for (auto& notebook : notebook_rows) {
        const auto notebook_pages = pages_by_notebook.value(notebook.notebook_id);
        if (notebook_pages.empty()) continue;
        const auto has_local_page = std::any_of(notebook_pages.begin(),
                                                notebook_pages.end(),
                                                [](const TreeRow& row) {
                                                    return !row.is_shared;
                                                });
        notebook.is_shared = !has_local_page;
    }

    auto expanded_for_node = [&](const QString& kind, const QString& pageId, const QString& notebookId) {
        const auto key = nodeKeyForParts(kind, pageId, notebookId);
        const auto it = expandedStateByNodeKey.constFind(key);
        return it == expandedStateByNodeKey.cend() ? true : it->toBool();
    };

    auto children_map_for = [&](const std::vector<TreeRow>& source) {
        QHash<QString, std::vector<TreeRow>> children;
        for (const auto& row : source) {
            children[row.parent_id].push_back(row);
        }
        const auto compare_rows_for_sort = [&](const TreeRow& a, const TreeRow& b) {
            if (a.is_shared != b.is_shared) {
                return !a.is_shared;
            }
            const auto mode = normalizedSortMode(sortMode);
            if (mode == QStringLiteral("updatedAt")) {
                return compareTimestampDesc(QStringLiteral("updatedAt"), a, b) < 0;
            }
            if (mode == QStringLiteral("createdAt")) {
                return compareTimestampDesc(QStringLiteral("createdAt"), a, b) < 0;
            }
            return compareAlpha(a, b) < 0;
        };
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
                       const QString&,
                       std::optional<bool>)> append_tree;
    append_tree = [&](const QHash<QString, std::vector<TreeRow>>& children,
                      const QString& parentId,
                      int depthBase,
                      const QString& notebookId,
                      std::optional<bool> rootSharedFilter) {
        const auto kids = children.value(parentId);
        for (const auto& child : kids) {
            if (rootSharedFilter.has_value() && child.is_shared != *rootSharedFilter) {
                continue;
            }
            auto row = child;
            row.depth = depthBase;
            row.notebook_id = notebookId;
            row.expanded = expanded_for_node(QStringLiteral("page"), row.page_id, notebookId);
            next_rows.push_back(std::move(row));
            append_tree(children, child.page_id, depthBase + 1, notebookId, std::nullopt);
        }
    };

    const auto loose_pages_children = children_map_for(pages_by_notebook.value(QString()));
    append_tree(loose_pages_children, QString(), 0, QString(), false);

    std::sort(notebook_rows.begin(), notebook_rows.end(), [&](const TreeRow& a, const TreeRow& b) {
        if (a.is_shared != b.is_shared) {
            return !a.is_shared;
        }
        const auto mode = normalizedSortMode(sortMode);
        if (mode == QStringLiteral("updatedAt")) {
            return compareTimestampDesc(QStringLiteral("updatedAt"), a, b) < 0;
        }
        if (mode == QStringLiteral("createdAt")) {
            return compareTimestampDesc(QStringLiteral("createdAt"), a, b) < 0;
        }
        return compareAlpha(a, b) < 0;
    });

    auto append_notebooks = [&](bool shared) {
        for (const auto& notebook : notebook_rows) {
            if (notebook.notebook_id.isEmpty()) continue;
            if (notebook.is_shared != shared) continue;
            auto row = notebook;
            row.expanded = expanded_for_node(QStringLiteral("notebook"), QString(), row.notebook_id);
            next_rows.push_back(std::move(row));
            append_tree(children_map_for(pages_by_notebook.value(notebook.notebook_id)),
                        QString(),
                        1,
                        notebook.notebook_id,
                        std::nullopt);
        }
    };

    append_notebooks(false);
    append_tree(loose_pages_children, QString(), 0, QString(), true);
    append_notebooks(true);

    beginResetModel();
    rows_ = std::move(next_rows);
    endResetModel();
    refreshDerivedState();
    emit countChanged();
}

void PageTreeModel::refreshDerivedState() {
    if (rows_.empty()) return;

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

    if (changed) {
        emit dataChanged(index(0, 0), index(count() - 1, 0), {HasChildrenRole, RowVisibleRole});
    }
}

PageTreeModel::TreeRow PageTreeModel::normalize(TreeRow row) {
    row.kind = row.kind == QStringLiteral("notebook") ? QStringLiteral("notebook") : QStringLiteral("page");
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
    return -1;
}

QString PageTreeModel::nodeKeyForParts(const QString& kind, const QString& pageId, const QString& notebookId) {
    return (kind == QStringLiteral("notebook"))
        ? QStringLiteral("notebook:") + notebookId
        : QStringLiteral("page:") + pageId;
}

int PageTreeModel::compareAlpha(const TreeRow& a, const TreeRow& b) {
    const auto a_title = a.title.toLower();
    const auto b_title = b.title.toLower();
    const auto by_title = QString::localeAwareCompare(a_title, b_title);
    if (by_title != 0) return by_title;
    const auto a_id = !a.page_id.isEmpty() ? a.page_id : a.notebook_id;
    const auto b_id = !b.page_id.isEmpty() ? b.page_id : b.notebook_id;
    return QString::localeAwareCompare(a_id, b_id);
}

int PageTreeModel::compareTimestampDesc(const QString& field, const TreeRow& a, const TreeRow& b) {
    const auto a_ts = field == QStringLiteral("updatedAt") ? a.updated_at : a.created_at;
    const auto b_ts = field == QStringLiteral("updatedAt") ? b.updated_at : b.created_at;
    const auto by_ts = QString::compare(b_ts, a_ts);
    if (by_ts != 0) return by_ts;
    const auto by_alpha = compareAlpha(a, b);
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
