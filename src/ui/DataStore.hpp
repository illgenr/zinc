#pragma once

#include <QDateTime>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <QHash>
#include <QSet>
#include <QJsonObject>
#include <QSqlDatabase>
#include <QTimer>
#include <functional>
#include <memory>

#include "ui/WorkspaceDirectory.hpp"

class QSettings;

namespace zinc::ui {

/**
 * DataStore - SQLite-backed storage for pages and blocks.
 * Exposed to QML as a singleton.
 */
class DataStore : public QObject {
    Q_OBJECT

    Q_PROPERTY(bool documentImportBusy READ documentImportBusy NOTIFY documentImportBusyChanged)
    Q_PROPERTY(bool documentRefreshBusy READ documentRefreshBusy NOTIFY documentImportBusyChanged)
    Q_PROPERTY(QString attachmentSessionId READ attachmentSessionId NOTIFY attachmentContextChanged)
    Q_PROPERTY(QString databasePath READ databasePath NOTIFY databasePathChanged)
    Q_PROPERTY(QUrl workspaceFolder READ workspaceFolder NOTIFY databasePathChanged)
    Q_PROPERTY(bool workspaceMode READ workspaceMode NOTIFY databasePathChanged)
    Q_PROPERTY(QString syncSettingsPath READ syncSettingsPath NOTIFY databasePathChanged)
    Q_PROPERTY(int schemaVersion READ schemaVersion NOTIFY schemaVersionChanged)
    Q_PROPERTY(int pageHistoryDefaultDays READ pageHistoryDefaultDays WRITE setPageHistoryDefaultDays NOTIFY pageHistoryDefaultDaysChanged)
    Q_PROPERTY(QVariantMap pageTitles READ pageTitles NOTIFY pageTitlesChanged)
    Q_PROPERTY(int trashRetentionDays READ trashRetentionDays WRITE setTrashRetentionDays NOTIFY trashRetentionDaysChanged)
    
public:
    using ExternalUrlOpener = std::function<bool(const QUrl&)>;

    explicit DataStore(QObject* parent = nullptr);
    ~DataStore() override;
    
    static DataStore* sharedInstance(QObject* parent = nullptr);
    static void setExternalUrlOpener(ExternalUrlOpener opener);
    static bool openExternalUrl(const QUrl& url);
    static constexpr int kCurrentSchemaVersion = 29;
    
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
    // expandMacros replaces template %macros (dates, %title, ...) in the new page's title and content.
    Q_INVOKABLE QString createPageFromTemplate(const QString& templatePageId,
                                               const QString& title,
                                               const QString& parentId,
                                               const QString& notebookId,
                                               int depth,
                                               int sortOrder,
                                               bool expandMacros = false);
    // Copies or moves a subtree beneath a page or into a notebook; empty on invalid input.
    // A transferred notebook becomes a parent page bearing the notebook's name.
    Q_INVOKABLE QString transferTreeNode(const QString& sourceKind,
                                         const QString& sourceId,
                                         const QString& targetKind,
                                         const QString& targetId,
                                         bool copy);
    // Journal (DataStoreJournal.cpp, Journal.hpp). Dates are ISO yyyy-MM-dd.
    Q_INVOKABLE QString journalPathPattern() const;
    Q_INVOKABLE void setJournalPathPattern(const QString& pattern);
    Q_INVOKABLE QString defaultJournalPathPattern() const;
    // The page titles `pattern` gives a day, from the journal root down (a preview).
    Q_INVOKABLE QStringList journalPathTitles(const QString& pattern, const QString& date) const;
    // The day's journal page, or "" while it does not exist.
    Q_INVOKABLE QString dailyPageId(const QString& date);
    // The day's journal page, created along with any missing parent pages.
    Q_INVOKABLE QString ensureDailyPage(const QString& date);
    // Appends a bullet to the day's journal page.
    Q_INVOKABLE bool appendDailyItem(const QString& date, const QString& text);
    // The journal for a range of days: { pages: { date: pageId }, items: [{ date, pageId, pageTitle,
    // blockIndex, text, kind ("daily" or "reference"), todo, checked }] }. A scope page limits the
    // items to it and the pages under it.
    Q_INVOKABLE QVariantMap journalEntries(const QString& first, const QString& last,
                                           const QString& scopePageId = {});
    Q_INVOKABLE bool renamePage(const QString& pageId, const QString& title);
    Q_INVOKABLE void setPageIcon(const QString& pageId, const QString& icon);
    Q_INVOKABLE void setPageFullWidth(const QString& pageId, bool fullWidth);
    Q_INVOKABLE QStringList fullWidthPageIds() const;
    Q_INVOKABLE void savePage(const QVariantMap& page);
    Q_INVOKABLE void deletePage(const QString& pageId);
    Q_INVOKABLE void saveAllPages(const QVariantList& pages);
    Q_INVOKABLE void savePagesForNotebook(const QString& notebookId, const QVariantList& pages);
    Q_INVOKABLE void updatePageTreePlacements(const QVariantList& pages);
    Q_INVOKABLE void applyPageUpdates(const QVariantList& pages);
    Q_INVOKABLE void applyDeletedPageUpdates(const QVariantList& deletedPages);
    Q_INVOKABLE QVariantList searchPages(const QString& query, int limit = 50);

    // Page trash (docs/page-trash-spec.md). Deleted pages move to trashed_pages with their child
    // pages as one item, keyed by the item's root page. Restore, purge and retention are local.
    Q_INVOKABLE QVariantList trashedPages() const;
    Q_INVOKABLE bool restoreTrashedPage(const QString& pageId);
    Q_INVOKABLE bool purgeTrashedPage(const QString& pageId);
    // Purges items that entered this device's trash more than trashRetentionDays before nowUtc.
    void purgeExpiredTrashedPages(const QDateTime& nowUtc);

    Q_INVOKABLE bool syncAutoSyncEnabled() const;
    Q_INVOKABLE bool setSyncAutoSyncEnabled(bool enabled);
    Q_INVOKABLE QString clientVersionMismatchKey(const QString& localClientVersion,
                                                 const QString& remoteClientVersion) const;
    Q_INVOKABLE QVariantMap dismissedClientVersionMismatches() const;
    Q_INVOKABLE bool isClientVersionMismatchDismissed(const QString& deviceId,
                                                      const QString& localClientVersion,
                                                      const QString& remoteClientVersion) const;
    Q_INVOKABLE bool dismissClientVersionMismatch(const QString& deviceId,
                                                  const QString& localClientVersion,
                                                  const QString& remoteClientVersion);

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

    Q_INVOKABLE QVariantMap windowGeometry();
    Q_INVOKABLE bool setWindowGeometry(const QVariantMap& geometry);
    Q_INVOKABLE QString editorTabLayout() const;
    Q_INVOKABLE void setEditorTabLayout(const QString& layout);
    Q_INVOKABLE int pageTreeSidebarWidth(int defaultWidth) const;
    Q_INVOKABLE void setPageTreeSidebarWidth(int width);

    // Human-facing author name used for page createdBy/lastUpdatedBy metadata.
    Q_INVOKABLE QString currentUserName() const;
    Q_INVOKABLE void setCurrentUserName(const QString& userName);
    // In-memory (non-persisted) user name override/fallback for headless daemon operation.
    void setUserNameOverride(const QString& userName);
    void setUserNameFallback(const QString& userName);
    // Local profile shown to share peers: { color: "#rrggbb", avatar: PNG data URL or "" }.
    // A random palette color is chosen and persisted the first time it is read.
    Q_INVOKABLE QVariantMap currentUserProfile() const;
    Q_INVOKABLE QStringList profileColorPalette() const;
    Q_INVOKABLE bool setCurrentUserColor(const QString& color);
    // Empty clears the picture; otherwise it must be a PNG data URL (see Clipboard.importAvatarImage).
    Q_INVOKABLE bool setCurrentUserAvatar(const QString& avatarDataUrl);
    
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
    Q_INVOKABLE bool savePageContentMarkdown(const QString& pageId, const QString& markdown);

    // Local revision history. An override of -1 inherits the default; 0 disables capture.
    int pageHistoryDefaultDays() const;
    void setPageHistoryDefaultDays(int days);
    Q_INVOKABLE int pageHistoryOverrideDays(const QString& pageId) const;
    Q_INVOKABLE int pageHistoryDays(const QString& pageId) const;
    Q_INVOKABLE void setPageHistoryDays(const QString& pageId, int days);
    Q_INVOKABLE bool capturePageHistory();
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
    // legacyWorkspaceName is the peer's last seen legacy sync workspace name (column
    // workspace_id); an empty one keeps the stored value. SyncController fills it in.
    Q_INVOKABLE void savePairedDevice(const QString& deviceId,
                                      const QString& deviceName,
                                      const QString& legacyWorkspaceName = QString());
    void setPairedDeviceLegacyName(const QString& deviceId, const QString& legacyWorkspaceName);
    Q_INVOKABLE void setPairedDeviceName(const QString& deviceId,
                                         const QString& deviceName);
    Q_INVOKABLE void updatePairedDeviceEndpoint(const QString& deviceId,
                                               const QString& host,
                                               int port);
    Q_INVOKABLE void setPairedDevicePreferredEndpoint(const QString& deviceId,
                                                      const QString& host,
                                                      int port);
    Q_INVOKABLE void removePairedDevice(const QString& deviceId);
    Q_INVOKABLE bool isDevicePaired(const QString& deviceId);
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
    // Profile received from a share peer; invalid fields are dropped. Emits sharedUsersChanged on change.
    Q_INVOKABLE void applySharedUserProfile(const QString& contactId, const QVariantMap& profile);
    Q_INVOKABLE QVariantMap sharedUserProfile(const QString& contactId) const;
    // includeChildPages also grants every current descendant of pageId.
    Q_INVOKABLE void setPageShareAccess(const QString& pageId,
                                        const QString& contactId,
                                        const QString& accessMode,
                                        bool includeChildPages = false);
    Q_INVOKABLE void setNotebookShareAccess(const QString& notebookId,
                                            const QString& contactId,
                                            const QString& accessMode);
    Q_INVOKABLE QVariantList getPageShareGrants(const QString& pageId);
    Q_INVOKABLE QVariantList getNotebookShareGrants(const QString& notebookId);
    // Every page and notebook this user shares out, one row per contact grant, for the page tree.
    Q_INVOKABLE QVariantList getOutgoingShareGrants();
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
    // Resolves a zinc://page/ link target, including an owner's id for an incoming mirror.
    // Returns { pageId, status } where status is "ok", "revoked" or "notShared".
    Q_INVOKABLE QVariantMap resolvePageLink(const QString& pageId) const;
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
    void blockAndRemovePairedDevice(const QString& deviceId,
                                    const QString& deviceName,
                                    const QString& lastHost);
    Q_INVOKABLE void removeUnpairedDevice(const QString& deviceId);

    // Seed the initial "Getting Started" style pages using a sentinel old timestamp so
    // they never win sync conflicts against real user edits from other clients.
    Q_INVOKABLE bool seedDefaultPages();
    // True for pages that ship with the app (the template variable reference): they are read-only.
    Q_INVOKABLE bool isBuiltInPage(const QString& pageId) const;

    // Notebooks
    Q_INVOKABLE QString defaultNotebookId() const;
    // The notebook of saved REPL scripts: the existing one's ID (empty when there is none), and the
    // same but created when missing.
    QString scriptsNotebookId();
    QString ensureScriptsNotebook();
    Q_INVOKABLE QVariantList getAllNotebooks();
    Q_INVOKABLE QVariantMap getNotebook(const QString& notebookId);
    Q_INVOKABLE QString createNotebook(const QString& name);
    Q_INVOKABLE bool renameNotebook(const QString& notebookId, const QString& name);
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
    // Bytes on disk used by the database file plus its SQLite WAL/SHM/journal sidecars.
    Q_INVOKABLE qint64 databaseSizeBytes() const;
    Q_INVOKABLE bool moveDatabaseToFolder(const QUrl& folder);
    Q_INVOKABLE bool openDatabaseFile(const QUrl& file);
    Q_INVOKABLE bool createNewDatabase(const QUrl& folder, const QString& fileName);
    Q_INVOKABLE bool closeDatabase();

    // Native lifecycle API; UI orchestration must flush editors and stop sync before calling.
    bool openWorkspaceDirectory(const QUrl& directory);
    bool openExistingWorkspaceDirectory(const QUrl& directory);
    Q_INVOKABLE bool openAndRememberWorkspace(const QUrl& directory);
    Q_INVOKABLE bool closeAndRememberWorkspace();
    // Remember only after a coordinated switch/close succeeds; restore only at startup.
    bool rememberWorkspaceSelection();
    bool restoreWorkspaceSelection();
    QString workspaceStorageId() const;
    QUrl workspaceFolder() const;
    bool workspaceMode() const;
    bool documentImportBusy() const { return bool(m_documentCopy); }
    bool documentRefreshBusy() const;
    Q_INVOKABLE bool startDocumentRefresh();
    Q_INVOKABLE bool startDocumentImport(const QUrl& source);
    Q_INVOKABLE void cancelDocumentImport();
    Q_INVOKABLE QVariantList workspaceFileEntries(const QString& relativePath = {}) const;
    Q_INVOKABLE bool openWorkspaceFile(const QString& relativePath);
    Q_INVOKABLE QString copyDocumentToWorkspace(const QUrl& source);
    Q_INVOKABLE QVariantList workspaceDocuments() const;
    // Document sync: bounded bytes, stable IDs, seen-state convergence (see workspace-refactor-spec.md).
    bool documentMatches(const QString& documentId, const QString& name, const QString& hash,
                         const QString& versionOf = {}, const QString& versionHash = {});
    // Actual bytes (or a tombstone) with this device's ancestor/preserved heads.
    QByteArray documentPayload(const QString& documentId, bool allowLarge = false);
    // Returns created/updated/current/version/deleted/kept, or empty when rejected.
    QString applyIncomingDocument(const QByteArray& payload, const QString& session, bool allowLarge = false);
    bool applyDocumentPayload(const QByteArray& payload, const QString& session, bool allowLarge = false) {
        return !applyIncomingDocument(payload, session, allowLarge).isEmpty();
    }
    QStringList workspaceTombstoneIds() const;
    Q_INVOKABLE bool deleteWorkspaceDocument(const QString& documentId);
    Q_INVOKABLE bool restoreWorkspaceDocument(const QString& documentId);
    Q_INVOKABLE QVariantList trashedDocuments() const;
    // Days workspace trash entries are kept before the purge run on workspace open; 0 keeps them indefinitely.
    int trashRetentionDays() const;
    void setTrashRetentionDays(int days);
    // File pages: Markdown files under Files edited in Zinc's editors through the ordinary page API.
    // Ids are "doc:<documentId>" (a copied file), "doc:<documentId>/<path in a copied folder>" or
    // "link:<linkId>" (a file symbolic link). Saves write the file itself; nothing enters the pages table.
    Q_INVOKABLE bool isFilePageId(const QString& pageId) const;
    Q_INVOKABLE QString filePageIdForEntry(const QVariantMap& entry) const;
    // Copied Markdown files placed in the page tree, shaped like getAllPages() rows.
    Q_INVOKABLE QVariantList filePages() const;
    // Empty notebook and parent return the file to the Files group. Placement syncs with the document.
    Q_INVOKABLE bool setFilePagePlacement(const QString& pageId, const QString& notebookId,
                                          const QString& parentId, int sortOrder);
    Q_INVOKABLE bool openFilePageExternally(const QString& pageId);
    // Opens any file or folder reference ("doc:..." or "link:...") with the platform handler.
    Q_INVOKABLE bool openFileReference(const QString& reference);
    // Newest placement wins; returns true when the local placement changed.
    bool applyDocumentPlacement(const QString& documentId, const QJsonObject& placement);
    static constexpr int kChunkedDocumentByteLimit = 8 * 1024 * 1024;
    static constexpr int kChunkedDocumentPayloadLimit = 16 * 1024 * 1024;
    Q_INVOKABLE QString localLinkCapabilityError() const;
    Q_INVOKABLE QString createLocalLink(const QUrl& source);
    Q_INVOKABLE QVariantList localLinks() const;
    Q_INVOKABLE bool openLocalLink(const QString& id);
    Q_INVOKABLE bool removeLocalLink(const QString& id);
    QString syncSettingsPath() const;
    QString attachmentsPath() const;
    QString attachmentSessionId() const { return m_attachmentSessionId; }

    // Export folder preferences
    // - defaults to user's home directory when unset/invalid
    // - stored in settings so the picker remembers the last location
    Q_INVOKABLE QUrl exportLastFolder() const;
    Q_INVOKABLE void setExportLastFolder(const QUrl& folder);
    Q_INVOKABLE QUrl parentFolder(const QUrl& folder) const;

    // Export
    struct NotebookDirectExportResult {
        bool ok = false;
        QString error;
        QStringList managedFiles; // sorted relative paths written/kept (e.g. "Page.html", "attachments/<uuid>.png")
        int pageCount = 0;
        int attachmentCount = 0;
        int filesWritten = 0;
        int filesUnchanged = 0;
    };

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
    // Exports a single notebook's pages directly into destinationDir (no notebook subfolder,
    // no zinc-export.json manifest), skipping writes when the existing file bytes are identical.
    NotebookDirectExportResult exportNotebookDirect(const QString& notebookId,
                                                    const QString& destinationDir,
                                                    const QString& format,
                                                    bool includeAttachments = false);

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
    void syncAutoSyncEnabledChanged();
    void dismissedClientVersionMismatchesChanged();
    void pageHistoryDefaultDaysChanged();
    void trashRetentionDaysChanged();
    void pageHistorySettingsChanged(const QString& pageId);
    void pageHistoryChanged(const QString& pageId);
    void pageTitlesChanged();
    void databasePathChanged();
    void attachmentContextChanged();
    void schemaVersionChanged();
    void pagesChanged();
    // A sync from deviceName moved count pages (an item's child pages included) to Trash.
    void pagesMovedToTrashBySync(int count, const QString& deviceName);
    void pageContentChanged(const QString& pageId);
    void journalPathPatternChanged();
    void attachmentsChanged();
    void workspaceDocumentsChanged();
    // A local import, refresh, delete or restore changed managed documents (not incoming sync).
    void localDocumentsChanged();
    void localLinksChanged();
    void documentImportBusyChanged();
    void documentImportFinished(const QString& documentId);
    void documentRefreshFinished(bool success, int changedCount);
    void pairedDevicesChanged();
    void sharedUsersChanged();
    void sharedContactRevocationReady(const QString& contactId);
    void pageShareStateChanged(const QString& pageId);
    void incomingSharedPageRevoked(const QString& pageId);
    void unpairedDevicesChanged();
    void pageConflictsChanged();
    void pageConflictDetected(const QVariantMap& conflict);
    void currentUserNameChanged();
    void currentUserProfileChanged();
    // Emitted when incoming content patches could not be applied because the
    // local content matched neither the patch base nor its expected result.
    void pageContentPatchRejected(const QStringList& pageIds);
    // Emitted when concurrent edits merged cleanly; the merged pages are queued to send back.
    void pagesAutoMerged(const QStringList& pageIds);
    // Emitted when the user resolved a sync conflict; the resolved page is queued to send.
    void pageConflictResolved(const QString& pageId);
    void notebooksChanged();
    void importProgress(const QString& message);
    void error(const QString& message);

private:
    // Inserts a page row with the given id and marks it for sync; emits nothing.
    QString insertPage(const QString& pageId, const QString& title, const QString& parentId,
                       const QString& notebookId, int depth, int sortOrder, const QString& icon,
                       const QString& contentMarkdown);
    std::unique_ptr<QSettings> windowGeometrySettings() const;
    std::unique_ptr<QSettings> uiStateSettings() const;
    std::unique_ptr<QSettings> syncSettings() const;
    bool writeSyncSetting(const QString& key, const QVariant& value);
    void ensurePageHistoryBaseline(const QString& pageId);
    void updatePageHistoryRetention();
    bool prunePageHistory();
    bool migrateLegacyWorkspace();
    bool recoverDocumentImports();
    QJsonObject documentPayloadObject(const QString& documentId, bool allowLarge, QString& failure);
    QString applyDocument(const QJsonObject& object, const QString& session, bool allowLarge, bool versionDedupe);
    QString currentDocumentHead(const QString& documentId) const;
    struct DocumentStates { QStringList ancestors, preserved; };
    DocumentStates documentStates(const QString& documentId) const;
    bool recordDocumentStates(const QString& documentId, const QStringList& heads, const QString& kind);
    QString replaceDocument(const QString& documentId, const QString& name, const QString& head, bool priorDeleted);
    bool moveDocumentToTrash(const QString& documentId, const QString& head);
    QString trashRoot() const;
    void purgeExpiredTrash();
    // Page trash internals (DataStoreTrash.cpp).
    QStringList pageSubtreeIds(const QString& rootId) const;
    QSet<QString> trashedPageIds() const;
    // Returns the ids it moved (pages already gone are skipped).
    QStringList movePagesToTrash(const QStringList& pageIds, const QString& trashedAt);
    bool detachFromTrash(const QString& pageId);
    bool saveTrashedPageContent(const QString& pageId, const QString& markdown);
    void trashRemovedPages(const QStringList& pageIds, const QString& deletedAt);
    void untrashListedPages(const QVariantList& pages);
    void recoverLocalLinks();
    struct DocumentCopy;
    // The local mirror page of an owner's shared page, or empty when none is active.
    QVariantMap activeIncomingMirror(const QString& ownerContactId, const QString& sourcePageId);
    std::shared_ptr<DocumentCopy> m_documentCopy;
    std::shared_ptr<DocumentCopy> prepareDocumentCopy(const QUrl& source);
    void startDocumentWorker(const std::shared_ptr<DocumentCopy>& copy);
    static void hashDocuments(const std::shared_ptr<DocumentCopy>& copy);
    int finishDocumentRefresh(const std::shared_ptr<DocumentCopy>& copy);
    static void stageDocumentCopy(const std::shared_ptr<DocumentCopy>& copy);
    QString finishDocumentCopy(const std::shared_ptr<DocumentCopy>& copy);
    void stopDocumentImport();
    QString workspaceFilePath(const QString& relativePath) const;
    QString filePagePath(const QString& pageId) const;
    QVariantMap filePage(const QString& pageId) const;
    QString readFilePage(const QString& pageId);
    bool saveFilePage(const QString& pageId, const QString& markdown);
    bool backupExternalFileEdit(const QString& pageId, const QString& path, const QByteArray& bytes);
    void notifyFilePagesChanged(const QString& documentId);
    QJsonObject documentPlacement(const QString& documentId) const;
    // Applies tree placements of file pages and returns the note pages. A note moved under a
    // file page keeps its stored placement: file pages are leaves.
    QVariantList placeFilePages(const QVariantList& pages);
    // Bytes last read or written per open file page, and the editor text they correspond to.
    struct FilePageState { QByteArray hash; QString editorText; };
    QHash<QString, FilePageState> m_filePages;
    bool closeConnection();
    bool closeWorkspace(bool rememberSelection);
    bool openWorkspace(const QUrl& directory,
                       bool rememberSelection,
                       WorkspaceDirectory::OpenMode mode = WorkspaceDirectory::OpenMode::CreateOrOpen);
    QString attachmentFilePath(QString id) const;
    QTimer* m_pageHistoryTimer = nullptr;
    void createTables();
    QString getDatabasePath();
    QString ensureDefaultNotebook();
    QString ensureTemplatesNotebook();
    // Rewrites built-in pages (the template variable reference) from the app resources.
    void refreshBuiltInPages();
    // Inserts the template variable reference when it is missing and was not deleted on purpose.
    bool addMissingBuiltInPage(const QString& title, const QString& content);
    
    std::unique_ptr<WorkspaceDirectory> m_workspace;
    bool m_workspaceClosed = false;
    QString m_attachmentSessionId;
    QSqlDatabase m_db;
    bool m_ready = false;
    QVariantMap m_pageTitles;
    bool m_pageTitlesValid = false;
    QString m_userNameOverride;
    QString m_userNameFallback;
};

} // namespace zinc::ui
