#pragma once

#include <QAbstractListModel>
#include <QQmlEngine>
#include <QVariantList>
#include <QVariantMap>
#include <vector>

namespace zinc::ui {

class PageTreeModel : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(int count READ count NOTIFY countChanged)
    // Compare digit runs in titles by value so "Page 9" sorts before "Page 42".
    Q_PROPERTY(bool numericTitleSort READ numericTitleSort WRITE setNumericTitleSort NOTIFY numericTitleSortChanged)
    // Limit rebuilds to incoming shared pages, dropping local pages, notebooks and workspace files.
    Q_PROPERTY(bool sharedOnly READ sharedOnly WRITE setSharedOnly NOTIFY sharedOnlyChanged)
    // Place the "Shared" section above local pages and notebooks instead of after them.
    Q_PROPERTY(bool sharedPagesFirst READ sharedPagesFirst WRITE setSharedPagesFirst NOTIFY sharedPagesFirstChanged)

public:
    enum Roles {
        KindRole = Qt::UserRole + 1,
        PageIdRole,
        NotebookIdRole,
        TitleRole,
        IconRole,
        ParentIdRole,
        ExpandedRole,
        DepthRole,
        SortOrderRole,
        CreatedAtRole,
        UpdatedAtRole,
        HasChildrenRole,
        RowVisibleRole,
        IsSharedRole,
        IsIncomingSharedRole,
        EntryRole,
    };

    explicit PageTreeModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    bool setData(const QModelIndex& index, const QVariant& value, int role) override;
    QHash<int, QByteArray> roleNames() const override;
    Qt::ItemFlags flags(const QModelIndex& index) const override;

    [[nodiscard]] int count() const { return static_cast<int>(rows_.size()); }
    [[nodiscard]] bool numericTitleSort() const { return numeric_title_sort_; }
    void setNumericTitleSort(bool enabled);
    [[nodiscard]] bool sharedOnly() const { return shared_only_; }
    void setSharedOnly(bool enabled);
    [[nodiscard]] bool sharedPagesFirst() const { return shared_pages_first_; }
    void setSharedPagesFirst(bool enabled);

    Q_INVOKABLE QVariantMap get(int index) const;
    Q_INVOKABLE void setProperty(int index, const QString& property, const QVariant& value);
    Q_INVOKABLE void insert(int index, const QVariantMap& row);
    Q_INVOKABLE void append(const QVariantMap& row);
    Q_INVOKABLE void remove(int index, int count = 1);
    Q_INVOKABLE void clear();

    Q_INVOKABLE void rebuild(const QVariantList& pages,
                             const QVariantList& notebooks,
                             const QVariantMap& expandedStateByNodeKey,
                             const QString& sortMode,
                             const QVariantList& workspaceRows = {},
                             const QVariantList& outgoingShares = {});
    Q_INVOKABLE void refreshDerivedState();
    // Case-insensitive title comparison matching the alphabetical tree order.
    Q_INVOKABLE int compareTitles(const QString& a, const QString& b) const;
    // Relabels the "Shared" section rows in the current UI language (runs on LocaleManager::languageChanged).
    void retranslate();

signals:
    void countChanged();
    void numericTitleSortChanged();
    void sharedOnlyChanged();
    void sharedPagesFirstChanged();

private:
    bool updateDerivedState();
    struct TreeRow {
        QString kind = QStringLiteral("page");
        QString page_id;
        QString notebook_id;
        QString title;
        QString icon;
        QString parent_id;
        bool expanded = true;
        int depth = 0;
        int sort_order = 0;
        QString created_at;
        QString updated_at;
        bool has_children = false;
        bool row_visible = true;
        bool is_shared = false;
        bool is_incoming_shared = false;
        QString share_owner_contact_id;
        QString share_owner_name;
        QString source_page_id;
        QString share_source_notebook_id;
        QString share_source_notebook_name;
        QString share_source_parent_page_id;
        QString storage_notebook_id;
        QString storage_parent_id;
        int storage_depth = 0;
        // The title is a translated label (section names, missing-name fallbacks), not user data.
        bool placeholder_title = false;
        // Workspace file/trash rows: the listing entry (paths, ids, availability).
        QVariantMap entry;
    };

    std::vector<TreeRow> rows_;
    bool numeric_title_sort_ = false;
    bool shared_only_ = false;
    bool shared_pages_first_ = false;

    static TreeRow normalize(TreeRow row);
    static TreeRow fromVariantMap(const QVariantMap& map);
    static QVariantMap toVariantMap(const TreeRow& row);
    static int roleForPropertyName(const QString& property);
    static QString nodeKeyForParts(const QString& kind, const QString& pageId, const QString& notebookId);
    static int compareAlpha(const TreeRow& a, const TreeRow& b, bool numeric);
    static int compareTimestampDesc(const QString& field, const TreeRow& a, const TreeRow& b, bool numeric);
    static QString normalizedSortMode(const QString& sortMode);
    static QString placeholderTitle(const TreeRow& row);

    void emitCountChangedIfNeeded(int oldCount);
};

} // namespace zinc::ui
