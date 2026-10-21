#include "ui/models/VisibleRowsProxyModel.hpp"

#include <algorithm>

namespace zinc::ui {

VisibleRowsProxyModel::VisibleRowsProxyModel(QObject* parent)
    : QSortFilterProxyModel(parent) {
    setDynamicSortFilter(true);
    const auto update_count = [this]() {
        const int next = rowCount();
        if (next == last_count_) return;
        last_count_ = next;
        emit countChanged();
    };
    connect(this, &QAbstractItemModel::rowsInserted, this, update_count);
    connect(this, &QAbstractItemModel::rowsRemoved, this, update_count);
    connect(this, &QAbstractItemModel::modelReset, this, update_count);
    connect(this, &QAbstractItemModel::layoutChanged, this, update_count);
}

void VisibleRowsProxyModel::setSourceModel(QAbstractItemModel* sourceModel) {
    for (const auto& connection : std::as_const(source_connections_)) disconnect(connection);
    source_connections_.clear();

    const auto roles = sourceModel ? sourceModel->roleNames() : QHash<int, QByteArray>{};
    visible_role_ = roles.key(QByteArrayLiteral("rowVisible"), -1);
    const auto max_role = roles.isEmpty() ? Qt::UserRole : *std::max_element(roles.keyBegin(), roles.keyEnd());
    source_row_role_ = std::max(static_cast<int>(Qt::UserRole) + 1000, max_role + 1);
    if (visible_role_ >= 0) setFilterRole(visible_role_);

    QSortFilterProxyModel::setSourceModel(sourceModel);

    // Connected after the base class so the proxy mapping is already updated when these run.
    if (sourceModel) {
        const auto changed = [this]() { emitSourceRowsChanged(); };
        source_connections_ = {
            connect(sourceModel, &QAbstractItemModel::rowsInserted, this, changed),
            connect(sourceModel, &QAbstractItemModel::rowsRemoved, this, changed),
            connect(sourceModel, &QAbstractItemModel::rowsMoved, this, changed),
            connect(sourceModel, &QAbstractItemModel::layoutChanged, this, changed),
        };
    }
    last_count_ = rowCount();
    emit countChanged();
}

QVariant VisibleRowsProxyModel::data(const QModelIndex& index, int role) const {
    if (role == source_row_role_) return index.isValid() ? mapToSource(index).row() : -1;
    return QSortFilterProxyModel::data(index, role);
}

QHash<int, QByteArray> VisibleRowsProxyModel::roleNames() const {
    auto roles = QSortFilterProxyModel::roleNames();
    roles.insert(source_row_role_, QByteArrayLiteral("sourceRow"));
    return roles;
}

int VisibleRowsProxyModel::mapToSourceRow(int proxyRow) const {
    if (proxyRow < 0 || proxyRow >= rowCount()) return -1;
    return mapToSource(index(proxyRow, 0)).row();
}

int VisibleRowsProxyModel::mapFromSourceRow(int sourceRow) const {
    const auto* source = sourceModel();
    if (!source || sourceRow < 0 || sourceRow >= source->rowCount()) return -1;
    return mapFromSource(source->index(sourceRow, 0)).row();
}

bool VisibleRowsProxyModel::filterAcceptsRow(int sourceRow, const QModelIndex& sourceParent) const {
    if (visible_role_ < 0) return true;
    const auto value = sourceModel()->data(sourceModel()->index(sourceRow, 0, sourceParent), visible_role_);
    return !value.isValid() || value.toBool();
}

void VisibleRowsProxyModel::emitSourceRowsChanged() {
    const int rows = rowCount();
    if (rows <= 0) return;
    emit dataChanged(index(0, 0), index(rows - 1, 0), {source_row_role_});
}

} // namespace zinc::ui
