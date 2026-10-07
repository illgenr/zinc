#pragma once

#include <QObject>
#include <QQmlEngine>
#include <QString>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <QSqlDatabase>
#include <QTimer>

namespace zinc::ui {

/**
 * DataStore - SQLite-backed storage for pages and blocks.
 * Exposed to QML as a singleton.
 */
class DataStore : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(QString databasePath READ databasePath NOTIFY databasePathChanged)
    Q_PROPERTY(int schemaVersion READ schemaVersion NOTIFY schemaVersionChanged)
    Q_PROPERTY(int pageHistoryDefaultDays READ pageHistoryDefaultDays WRITE setPageHistoryDefaultDays NOTIFY pageHistoryDefaultDaysChanged)
    Q_PROPERTY(QVariantMap pageTitles READ pageTitles NOTIFY pageTitlesChanged)
    
public:
    explicit DataStore(QObject* parent = nullptr);
    ~DataStore() override;
    
    static DataStore* create(QQmlEngine* engine, QJSEngine*);
    static constexpr int kCurrentSchemaVersion = 24;
    
    // Page operations
    Q_INVOKABLE QVariantList getAllPages();
    QVariantMap pageTitles();
    Q_INVOKABLE QVariantList getPagesForNotebook(const QString& notebookId);
    Q_INVOKABLE QVariantList getPagesForSync();
    Q_INVOKABLE QVariantList getPagesForSyncSince(const QString& updatedAtCursor,
                                                  const QString& pageIdCursor);
    Q_INVOKABLE QVariantList getPendingPagesForSync();
    Q_INVOKABLE void markPendingPagesSynced(const QVariantList& pages);
    // Returns [{pageId, updatedAt, contentHash}] for all pages. contentHash is MD5 of title+content.
    Q_INVOKABLE QVariantList getPageManifest() const;
    // Like getPagesForSync() but skips pages whose local hash matches the peer's known hash.
    // peerManifest is a list of {pageId, contentHash} from the remote peer.
    Q_INVOKABLE QVariantList getPagesForSyncFiltered(const QVariantList& peerManifest) const;
    // Returns [{attachmentId, updatedAt}] for all local attachments. No file I/O — metadata only.
    Q_INVOKABLE QVariantList getAttachmentManifest() const;
    // Like getAttachmentsForSync() but skips attachments whose ID is already in peerManifest.
    // peerManifest is a list of {attachmentId} from the remote peer.
    Q_INVOKABLE QVariantList getAttachmentsForSyncFiltered(const QVariantList& peerManifest) const;
    // Mark pages as "synced base" (used for conflict detection).
    // Accepts either a list of pageId strings or a list of {pageId: "..."} maps.
    Q_INVOKABLE void markPagesAsSynced(const QVariantList& pagesOrIds);

    // Sync conflict handling
    Q_INVOKABLE QVariantList getPageConflicts();
    Q_INVOKABLE QVariantMap getPageConflict(const QString& pageId);
    Q_INVOKABLE bool hasPageConflict(const QString& pageId);
    // Returns { mergedMarkdown: string, clean: bool, kind: string } or empty if not found.
    Q_INVOKABLE QVariantMap previewMergeForPageConflict(const QString& pageId);
    // resolution: "local" | "remote" | "merge"
    Q_INVOKABLE void resolvePageConflict(const QString& pageId, const QString& resolution);
    Q_INVOKABLE QVariantList getDeletedPagesForSync();
    Q_INVOKABLE QVariantList getDeletedPagesForSyncSince(const QString& deletedAtCursor,
                                                         const QString& pageIdCursor);
    Q_INVOKABLE QVariantMap getPage(const QString& pageId);
    Q_INVOKABLE QString createPage(const QString& title,
                                   const QString& parentId,
                                   const QString& notebookId,
                                   int depth,
                                   int sortOrder);
    Q_INVOKABLE QString createPageFromTemplate(const QString& templatePageId,
                                               const QString& title,
                                               const QString& parentId,
                                               const QString& notebookId,
                                               int depth,
                                               int sortOrder);
    // Copies or moves a subtree beneath a page or into a notebook; empty on invalid input.
    // A transferred notebook becomes a parent page bearing the notebook's name.
    Q_INVOKABLE QString transferTreeNode(const QString& sourceKind,
                                         const QString& sourceId,
                                         const QString& targetKind,
                                         const QString& targetId,
                                         bool copy);
    Q_INVOKABLE void renamePage(const QString& pageId, const QString& title);
    Q_INVOKABLE void setPageIcon(const QString& pageId, const QString& icon);
    Q_INVOKABLE void savePage(const QVariantMap& page);
    Q_INVOKABLE void deletePage(const QString& pageId);
    Q_INVOKABLE void saveAllPages(const QVariantList& pages);
    Q_INVOKABLE void savePagesForNotebook(const QString& notebookId, const QVariantList& pages);
    Q_INVOKABLE void updatePageTreePlacements(const QVariantList& pages);
    Q_INVOKABLE void applyPageUpdates(const QVariantList& pages);
    Q_INVOKABLE void applyDeletedPageUpdates(const QVariantList& deletedPages);
    Q_INVOKABLE QVariantList searchPages(const QString& query, int limit = 50);

    Q_INVOKABLE int deletedPagesRetentionLimit() const;
    Q_INVOKABLE void setDeletedPagesRetentionLimit(int limit);

    // UI startup behavior:
    // - mode=0: open last viewed page (default)
    // - mode=1: always open fixed page id (if available)
    Q_INVOKABLE int startupPageMode() const;
    Q_INVOKABLE void setStartupPageMode(int mode);
    Q_INVOKABLE QString startupFixedPageId() const;
    Q_INVOKABLE void setStartupFixedPageId(const QString& pageId);
    Q_INVOKABLE QString lastViewedPageId() const;
    Q_INVOKABLE void setLastViewedPageId(const QString& pageId);
    Q_INVOKABLE QString resolveStartupPageId(const QVariantList& pages) const;

    // Editor mode:
    // - mode=0: hybrid block editor (default)
    // - mode=1: plaintext markdown editor
    Q_INVOKABLE int editorMode() const;
    Q_INVOKABLE void setEditorMode(int mode);
    Q_INVOKABLE bool editorFullWidth() const;
    Q_INVOKABLE void setEditorFullWidth(bool enabled);

    // Cursor position to restore when opening the last viewed page.
    // Stored in settings so app startup can restore it.
    // Values are block-based (BlockEditor), where cursorPos is within the block's text.
    Q_INVOKABLE QVariantMap lastViewedCursor() const;
    Q_INVOKABLE void setLastViewedCursor(const QString& pageId, int blockIndex, int cursorPos);
    // Returns { pageId, blockIndex, cursorPos } for a given startup page id, based on startup mode.
    Q_INVOKABLE QVariantMap resolveStartupCursorHint(const QString& startupPageId) const;

    // Page tree expansion state (per client scope).
    // - clientScope can be a workspace/device/database-derived key from QML.
    // - state maps node keys (e.g. "page:<id>", "notebook:<id>") to booleans.
    Q_INVOKABLE QVariantMap pageTreeExpansionState(const QString& clientScope) const;
    Q_INVOKABLE void setPageTreeExpansionState(const QString& clientScope,
                                               const QVariantMap& state);

    // Human-facing author name used for page createdBy/lastUpdatedBy metadata.
    Q_INVOKABLE QString currentUserName() const;
    Q_INVOKABLE void setCurrentUserName(const QString& userName);
    
    // Block operations  
    Q_INVOKABLE QVariantList getBlocksForPage(const QString& pageId);
    Q_INVOKABLE QVariantList getBlocksForSync();
    Q_INVOKABLE QVariantList getBlocksForSyncSince(const QString& updatedAtCursor,
                                                   const QString& blockIdCursor);
    Q_INVOKABLE void saveBlocksForPage(const QString& pageId, const QVariantList& blocks);
    Q_INVOKABLE void deleteBlocksForPage(const QString& pageId);
    Q_INVOKABLE void applyBlockUpdates(const QVariantList& blocks);

    // Plume-style storage: one markdown document per page.
    Q_INVOKABLE QString getPageContentMarkdown(const QString& pageId);
    Q_INVOKABLE void savePageContentMarkdown(const QString& pageId, const QString& markdown);

    // Local revision history. An override of -1 inherits the default; 0 disables capture.
    int pageHistoryDefaultDays() const;
    void setPageHistoryDefaultDays(int days);
    Q_INVOKABLE int pageHistoryOverrideDays(const QString& pageId) const;
    Q_INVOKABLE int pageHistoryDays(const QString& pageId) const;
    Q_INVOKABLE void setPageHistoryDays(const QString& pageId, int days);
    Q_INVOKABLE void capturePageHistory();
    Q_INVOKABLE QVariantList getPageHistory(const QString& pageId);

    // Attachments (images, etc)
    // Data URL format: data:<mime>;base64,<payload>
    // Returns attachmentId (UUID) or empty on error.
    Q_INVOKABLE QString saveAttachmentFromDataUrl(const QString& dataUrl);
    Q_INVOKABLE QVariantList getAttachmentsForSync();
    Q_INVOKABLE QVariantList getAttachmentsForSyncSince(const QString& updatedAtCursor,
                                                        const QString& attachmentIdCursor);
    Q_INVOKABLE QVariantList getAttachmentsByIds(const QVariantList& attachmentIds);
    Q_INVOKABLE void applyAttachmentUpdates(const QVariantList& attachments);

    // Paired device operations
    Q_INVOKABLE QVariantList getPairedDevices();
    Q_INVOKABLE void savePairedDevice(const QString& deviceId,
                                      const QString& deviceName,
                                      const QString& workspaceId);
    Q_INVOKABLE void setPairedDeviceName(const QString& deviceId,
                                         const QString& deviceName);
    Q_INVOKABLE void updatePairedDeviceEndpoint(const QString& deviceId,
                                               const QString& host,
                                               int port);
    Q_INVOKABLE void setPairedDevicePreferredEndpoint(const QString& deviceId,
                                                      const QString& host,
                                                      int port);
    Q_INVOKABLE void removePairedDevice(const QString& deviceId);
    Q_INVOKABLE void clearPairedDevices();

    // Human users paired through the page/notebook sharing flow.
    Q_INVOKABLE QVariantList getSharedUsers();
    Q_INVOKABLE void saveSharedUser(const QString& displayName,
                                    const QString& deviceName);
    Q_INVOKABLE void saveSharedContact(const QString& contactId,
                                       const QString& displayName,
                                       const QString& deviceName,
                                       const QString& shareChannelId,
                                       const QString& host,
                                       int port);
    Q_INVOKABLE void removeSharedContact(const QString& contactId);
    Q_INVOKABLE void setPageShareAccess(const QString& pageId,
                                        const QString& contactId,
                                        const QString& accessMode);
    Q_INVOKABLE void setNotebookShareAccess(const QString& notebookId,
                                            const QString& contactId,
                                            const QString& accessMode);
    Q_INVOKABLE QVariantList getPageShareGrants(const QString& pageId);
    Q_INVOKABLE QVariantList getNotebookShareGrants(const QString& notebookId);
    Q_INVOKABLE void revokePageShareAccess(const QString& pageId,
                                           const QString& contactId);
    Q_INVOKABLE void revokeNotebookShareAccess(const QString& notebookId,
                                               const QString& contactId);
    Q_INVOKABLE QVariantList getPendingShareRevocations(const QString& contactId);
    Q_INVOKABLE void freezeIncomingSharedPages(const QString& contactId,
                                               const QVariantList& sourcePageIds);
    Q_INVOKABLE void revokeIncomingSharedPages(const QString& contactId,
                                               const QVariantList& sourcePageIds);
    Q_INVOKABLE QVariantList getSharePagesForContact(const QString& contactId);
    Q_INVOKABLE void applyIncomingSharedPages(const QString& contactId,
                                              const QVariantList& pages);

    // Page sharing is deliberately separate from workspace sync. Incoming pages
    // retain their source id so later direct-share updates can target the copy.
    Q_INVOKABLE QVariantMap pageShareState(const QString& pageId) const;
    Q_INVOKABLE void setIncomingPageShare(const QString& pageId,
                                          const QString& sourcePageId,
                                          const QString& ownerName,
                                          const QString& accessMode);
    Q_INVOKABLE void freezeIncomingPageShare(const QString& pageId);
    Q_INVOKABLE QString duplicateIncomingSharedPage(const QString& pageId);

    // Unpaired device blocklist: explicitly unpaired peers that must not
    // reconnect or re-trigger approval prompts until re-paired on purpose.
    Q_INVOKABLE QVariantList getUnpairedDevices();
    Q_INVOKABLE bool isDeviceUnpaired(const QString& deviceId);
    Q_INVOKABLE void addUnpairedDevice(const QString& deviceId,
                                       const QString& deviceName,
                                       const QString& lastHost);
    Q_INVOKABLE void removeUnpairedDevice(const QString& deviceId);

    // Seed the initial "Getting Started" style pages using a sentinel old timestamp so
    // they never win sync conflicts against real user edits from other clients.
    Q_INVOKABLE bool seedDefaultPages();

    // Notebooks
    Q_INVOKABLE QString defaultNotebookId() const;
    Q_INVOKABLE QVariantList getAllNotebooks();
    Q_INVOKABLE QVariantMap getNotebook(const QString& notebookId);
    Q_INVOKABLE QString createNotebook(const QString& name);
    Q_INVOKABLE void renameNotebook(const QString& notebookId, const QString& name);
    Q_INVOKABLE void deleteNotebook(const QString& notebookId);
    Q_INVOKABLE void deleteNotebook(const QString& notebookId, bool deletePages);
    Q_INVOKABLE QVariantList getNotebooksForSync();
    Q_INVOKABLE QVariantList getNotebooksForSyncSince(const QString& updatedAtCursor,
                                                      const QString& notebookIdCursor);
    Q_INVOKABLE void applyNotebookUpdates(const QVariantList& notebooks);
    Q_INVOKABLE QVariantList getDeletedNotebooksForSync();
    Q_INVOKABLE QVariantList getDeletedNotebooksForSyncSince(const QString& deletedAtCursor,
                                                             const QString& notebookIdCursor);
    Q_INVOKABLE void applyDeletedNotebookUpdates(const QVariantList& deletedNotebooks);
    
    // Initialize database
    Q_INVOKABLE bool initialize();
    Q_INVOKABLE bool isReady() const { return m_ready; }
    
    // Database management
    Q_INVOKABLE QString databasePath() const;
    Q_INVOKABLE bool resetDatabase();
    Q_INVOKABLE bool runMigrations();
    Q_INVOKABLE int schemaVersion() const;
    Q_INVOKABLE QUrl databaseFolder() const;
    Q_INVOKABLE bool moveDatabaseToFolder(const QUrl& folder);
    Q_INVOKABLE bool openDatabaseFile(const QUrl& file);
    Q_INVOKABLE bool createNewDatabase(const QUrl& folder, const QString& fileName);
    Q_INVOKABLE void closeDatabase();

    // Export folder preferences
    // - defaults to user's home directory when unset/invalid
    // - stored in settings so the picker remembers the last location
    Q_INVOKABLE QUrl exportLastFolder() const;
    Q_INVOKABLE void setExportLastFolder(const QUrl& folder);
    Q_INVOKABLE QUrl parentFolder(const QUrl& folder) const;

    // Export
    // - notebookIds empty => export all notebooks
    // - destinationFolder must be a local file URL
    // - format: "markdown" | "html"
    Q_INVOKABLE bool exportNotebooks(const QVariantList& notebookIds,
                                     const QUrl& destinationFolder,
                                     const QString& format);
    // When includeAttachments=true, attachment files referenced from exported pages are copied
    // into an "attachments/" folder alongside the exported pages and links are rewritten.
    Q_INVOKABLE bool exportNotebooks(const QVariantList& notebookIds,
                                     const QUrl& destinationFolder,
                                     const QString& format,
                                     bool includeAttachments);

    // Import (backup/restore)
    // - sourceFolder must be a local folder URL containing a Zinc export
    // - format: "auto" | "markdown" | "html" | "notion"
    // - when replaceExisting=true, the current DB + attachments are wiped before import
    Q_INVOKABLE bool importNotebooks(const QUrl& sourceFolder,
                                     const QString& format,
                                     bool replaceExisting);
    // Import plain files dropped from the OS into pages.
    // - fileUrls: list of local file URLs (supports .txt, .md, .markdown, .html, .htm)
    // - targetParentPageId: when set, imported pages become children of this page
    // - targetNotebookId: used when targetParentPageId is empty; ignored when parent is provided
    // Returns a list of imported page ids.
    Q_INVOKABLE QVariantList importPagesFromFiles(const QVariantList& fileUrls,
                                                  const QString& targetParentPageId,
                                                  const QString& targetNotebookId);

    // Filesystem helpers (used by custom folder pickers)
    // - returns the created folder URL, or an invalid URL on error
    Q_INVOKABLE QUrl createFolder(const QUrl& parentFolder, const QString& name);
    
signals:
    void pageHistoryDefaultDaysChanged();
    void pageHistorySettingsChanged(const QString& pageId);
    void pageHistoryChanged(const QString& pageId);
    void pageTitlesChanged();
    void databasePathChanged();
    void schemaVersionChanged();
    void pagesChanged();
    void pageContentChanged(const QString& pageId);
    void attachmentsChanged();
    void pairedDevicesChanged();
    void sharedUsersChanged();
    void sharedContactRevocationReady(const QString& contactId);
    void pageShareStateChanged(const QString& pageId);
    void incomingSharedPageRevoked(const QString& pageId);
    void unpairedDevicesChanged();
    void pageConflictsChanged();
    void pageConflictDetected(const QVariantMap& conflict);
    void currentUserNameChanged();
    // Emitted when incoming content patches could not be applied because the
    // local content matched neither the patch base nor its expected result.
    void pageContentPatchRejected(const QStringList& pageIds);
    void notebooksChanged();
    void importProgress(const QString& message);
    void error(const QString& message);

private:
    void ensurePageHistoryBaseline(const QString& pageId);
    void updatePageHistoryRetention();
    void prunePageHistory();
    QTimer* m_pageHistoryTimer = nullptr;
    void createTables();
    QString getDatabasePath();
    QString ensureDefaultNotebook();
    
    QSqlDatabase m_db;
    bool m_ready = false;
    QVariantMap m_pageTitles;
    bool m_pageTitlesValid = false;
};

} // namespace zinc::ui
