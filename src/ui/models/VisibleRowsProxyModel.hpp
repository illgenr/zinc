#pragma once

#include <QQmlEngine>
#include <QSortFilterProxyModel>

namespace zinc::ui {

// Exposes only the source rows whose "rowVisible" role is true, in source order, so a list
// view creates no delegates for rows under collapsed parents. Each row also carries its source
// row in the "sourceRow" role, kept current when hidden rows are inserted or removed above it.
class VisibleRowsProxyModel : public QSortFilterProxyModel {
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(int count READ count NOTIFY countChanged)

public:
    explicit VisibleRowsProxyModel(QObject* parent = nullptr);

    void setSourceModel(QAbstractItemModel* sourceModel) override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    [[nodiscard]] int count() const { return rowCount(); }

    // Source row shown at proxy row, or -1 when out of range.
    Q_INVOKABLE int mapToSourceRow(int proxyRow) const;
    // Proxy row showing source row, or -1 when that row is hidden or out of range.
    Q_INVOKABLE int mapFromSourceRow(int sourceRow) const;

signals:
    void countChanged();

protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex& sourceParent) const override;

private:
    void emitSourceRowsChanged();

    int visible_role_ = -1;
    int source_row_role_ = Qt::UserRole + 1000;
    int last_count_ = 0;
    QList<QMetaObject::Connection> source_connections_;
};

} // namespace zinc::ui
