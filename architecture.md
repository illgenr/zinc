# Zinc Notes – Architecture (LLM-oriented)

This document is a high-signal map of the project so an LLM (or a new engineer) can quickly find the right files to change for UI, editor, persistence, and sync behavior.

## Big Picture

Zinc is a Qt Quick (QML) note app with a C++ backend. The UI lives in QML; persistence and sync live primarily in `src/ui` and `src/network`.

At runtime:

- `src/main.cpp` starts `QQmlApplicationEngine` and loads QML `zinc/Main` (`qml/Main.qml`).
- QML talks to C++ via registered QML types/singletons (`src/ui/qml_types.cpp`).
- The note “document” is stored per-page as a single markdown string in SQLite (`DataStore.savePageContentMarkdown`).
- Sync is a snapshot-based JSON protocol over a secure TCP connection (`network::SyncManager`), orchestrated by QML (`qml/Main.qml`).
- Large outbound sync snapshots are chunked in QML before they are handed to `SyncController`, so one logical full sync may produce several `PagesSnapshot` messages instead of one giant JSON blob.

## Build & Targets (CMake)

Top-level build config: `CMakeLists.txt`.

Main libraries:

- `zinc_core` (`src/core/*`): pure-ish business logic and utilities (e.g., merge, commands, fractional index).
- `zinc_storage` (`src/storage/*`): low-level SQLite wrapper + migrations (not the same as the UI datastore).
- `zinc_crypto` (`src/crypto/*`): keys, Noise sessions, encryption helpers.
- `zinc_network` (`src/network/*`): discovery, transport, sync manager.
- `zinc_ui` (`src/ui/*`): QML bridge layer (DataStore, controllers, models, QML helpers).

Executables:

- `appzinc` (desktop binary named `zinc`): QML app (`src/main.cpp`) + QML module (`qt_add_qml_module`).
- `zinc_qml_tests`: Catch2 host that loads the same QML module offscreen.

Key feature flags:

- `ZINC_USE_SQLCIPHER`: optional SQLCipher support (mostly for `src/storage`, not the QML datastore).

## Module Map (Where to Look)

### QML UI (`qml/`)

Entry point:

- `qml/Main.qml`: the application shell, wiring of dialogs, editor, sync orchestration, and snapshot send/receive.

Core UI components:

- `qml/components/BlockEditor.qml`: the note editor (block list, autosave, cursor movement signals, remote refresh behavior).
- `qml/components/EditorTabCache.qml`: lazily owns an editor per visited tab and editor mode within a window. After the first rendered frame, restored tabs warm asynchronously one at a time in the visible editor mode. Returning to unchanged content preserves controls, undo history, and viewport; leaving or closing a tab flushes dirty content. Storage changes invalidate cached content, and database closure releases the cache.
- `qml/components/Block.qml`: wrapper for a single block; hosts the remote-cursor indicator and connects to per-block `TextEdit`.
- `qml/components/blocks/*.qml`: block implementations (`ParagraphBlock.qml`, `TodoBlock.qml`, etc).
- `qml/components/PageTree.qml`: page list/navigation and page-title updates.
  - `updatePageTitlePreview(pageId, newTitle)`: UI-only title update (no save/re-sort).
  - `updatePageTitle(pageId, newTitle)`: persisted title update (saves + re-sorts according to `sortMode`).
  - `loadPagesFromStorage()`: rebuilds the flat page-tree model from `DataStore` and must preserve both selection and viewport across delete/rename/sort churn.

PageTree viewport notes:

- `PageTree` is a `ListView` over a rebuilt flat model, so rename/delete in alphabetical mode can temporarily leave the view in a partial rebuild state.
- During rebuild, `ListView.count`/`contentHeight` may transiently collapse to only the first realized rows before the full model is restored.
- The viewport restore logic in `PageTree.qml` therefore treats the pre-mutation scroll offset as authoritative and defers clamping/restoration until the full `contentHeight` has stabilized.
- Clearing `ListView.currentIndex` during reload is unsafe here: the eventual stable state depends on syncing `currentIndex` back to the selected page after rebuild.
- Deleting the selected page must immediately choose a replacement visible page and update the active editor, otherwise the tree and editor can keep pointing at a deleted node.

Dialogs:

- `qml/dialogs/SettingsDialog.qml`: settings pages (Sync settings, Data, etc).
- `qml/dialogs/PairingDialog.qml`: device pairing / connect workflow.
- `qml/dialogs/SyncConflictDialog.qml`: conflict resolution UI.

Preferences (QML singletons):

- `qml/theme/ThemeManager.qml`: theme + font scale persistence (Qt `Settings`).
- `qml/sync/SyncPreferences.qml`: sync preferences (currently `autoSyncEnabled`).
- Settings > Sync > Enable sync is `SyncController.syncEnabled` (workspace `sync.ini` key `Sync/syncEnabled`, default on, loaded by `tryAutoStart`). Turning it off calls `stopSync()` live (listener, discovery and peer connections close, so paired peers show this device as offline) and `startSync()`/`tryAutoStart()` refuse until it is turned back on, which reuses the same start path as a normal launch and reconnects to paired devices. It is distinct from Auto sync (outbound pushes only) and from the `--no-sync` launch flag (Main never starts sync).

Reusable header buttons:

- `qml/components/SyncButtons.qml`: settings button + conditional manual sync.

### QML ↔ C++ bridge (`src/ui/`)

Registration:

- `src/ui/qml_types.cpp`: registers QML singletons/types under modules `zinc` and `Zinc 1.0`.

Important singleton ownership rule:

- If a QML singleton factory returns a pointer to a static instance (e.g. `static Foo instance; return &instance;`), it must set `QQmlEngine::CppOwnership` for that instance when an engine is provided, otherwise the `QQmlEngine` may attempt to `delete` non-heap memory during teardown.
  - Pattern: `QQmlEngine::setObjectOwnership(&instance, QQmlEngine::CppOwnership);`

Persistence / state:

- `src/ui/DataStore.hpp`, `src/ui/DataStore.cpp`: the canonical app datastore (SQLite via `QSqlDatabase`).
  - Stores pages, notebooks, attachments, paired devices, and sync conflict state.
  - Exposes invokables/signals used by QML (e.g., `pagesChanged`, `pageContentChanged`, `applyPageUpdates`).
  - Seeds the initial starter pages with reserved non-user ids:
    - `default-getting-started`
    - `default-projects`
    - `default-work-project`
    - `default-personal`
  - Those ids must stay distinct from real synced/user page ids. Using simple numeric ids for seeded defaults causes fresh-database sync collisions where remote pages can overwrite the local starter-page identity and confuse selection/startup behavior.

Workspace directory refactor (storage lifecycle and initial full-shell switching implemented):

- File pages (2026-10-16): Markdown files under Files are edited through the ordinary page API with ids `doc:<documentId>[/<path in a copied folder>]` and `link:<linkId>` (`DataStore::isFilePageId()`). `getPage`/`getPageContentMarkdown`/`savePageContentMarkdown` route those ids to the file (`DataStoreDocuments.cpp`); they never become `pages` rows, page history or note sync. Saves merge through `MarkdownBlocks::mergePreservingSource()`, which keeps the original bytes of unchanged blocks (front matter, lazy quotes), the file's BOM and CRLF convention, and back up a version changed outside Zinc since load to `.zinc/trash/external-edits/`. A managed save records the new head, so automatic file sync sends it. Copied root Markdown files carry a synced tree placement (`workspace_documents.placement_*`, schema 27, newest wins; carried on document payloads and offers); `filePages()` feeds placed rows to PageTree, unresolved placements stay under Files. File pages are leaves with fixed titles. Non-Markdown references open with the platform handler (`openFileReference`). `/File`, `/Folder`, `/File link` and `/Folder link` slash commands pick through `WorkspaceFilesPane.requestFileReference()` and insert a `zinc://page/<reference>` link.

- Deferred block focus retains its requested cursor position across retries while delegates are unavailable. Previously the first retry reset the position to the end-of-text sentinel, producing a cursor jump after delayed block creation. A runtime editor regression reproduces delayed publication and verifies the requested position, alongside tab cursor restoration checks.

- `scripts/workspace_uat.py` prepares Linux acceptance samples and launches the ordinary debug application in separate A/B XDG profiles with automatic sync disabled. It preserves profiles for restart testing and clears compatibility database/attachment overrides. It does not alter shipping startup, configure pairing, or establish native-device/LAN acceptance.

- Files exposes `Remove link` for local references, including missing targets, through the existing validated `DataStore::removeLocalLink()` backend. Only the local symlink and its metadata are removed; original targets and managed documents are unaffected. Broken rows remain actionable for removal but cannot open. The shell action checks workspace session ownership after navigation notifications and reports success/failure without writing feedback into a replacement session.

- Main and detached tab removal checks the session-wide inline/title/content/history flush before changing tab ownership. Individual close, pop-out/pop-in, and moves between windows retain their source tabs/caches when a save fails, matching detached-window close policy. Both mode-switch controls use the same checked flush because the editor mode is shared across windows. A failure in any cached editor can reject these operations; retries preserve pending titles and content. Same-window drops reorder the existing tab list without removing the window or its editor cache. Cross-window moves resolve destination metadata after the checked saves/source removal, preserving pending destination titles.

- PageTree inline commits return success and clear their draft only after persistence succeeds. Page renames keep the displayed stored title unchanged on write failure; notebook creation and renaming surface datastore errors. `DataStore::renameNotebook()` returns a checked boolean. Main and WorkspacePreview reject workspace switch/close when an inline write fails, retaining the typed text for retry. Main accesses the instantiated mobile PageTree through `mobilePageTreeItem`, since its component-local id is unavailable to the root save coordinator. A shared shell/preview regression covers page rename, notebook creation, and notebook rename failures/retries at both widths for switch and close.

- `zinc --workspace-preview` loads `qml/WorkspacePreview.qml` in the separate `Zinc Workspace Preview` settings namespace. It reuses PageTree and BlockEditor with a single editor, flushes before native remembered open/close commits, resets editor state after successful switches, and starts no sync controller. This local-note assessment surface supports desktop/mobile widths; broader Main integration verification, migration, documents, and mobile folder permissions remain pending. The remembered commit APIs are QML-invokable for this coordinator; raw directory opening remains native-only.

- The preview displays `DataStore.workspaceFolder`, retains failed title edits until `renamePage()` reports success, and retries them before navigation, switching, closing, or exit. Cursor persistence is suppressed during page loading and workspace replacement; startup restoration uses the existing cursor/startup preference resolver, including its start-at-beginning mode. Editor cursor caches are cleared after successful workspace replacement.

- `src/ui/WorkspaceDirectory.*` validates or creates the version 1 workspace layout and holds an exclusive `QLockFile` at `<workspace>/.zinc-workspace.lock`. `DataStore::openWorkspaceDirectory` retains that context while the database is open; it is a native C++ API, deliberately not QML-invokable until editor/sync lifecycle orchestration is in place.
- `.zinc/workspace.json` stores `formatVersion` and a generated UUID `storageId`; moving the directory preserves identity. SQLite uses `.zinc/zinc.db` and attachments use `.zinc/attachments/`. New workspace databases omit starter notes while preserving the existing default-notebook convention. Pairing records and page history stay in that workspace's SQLite database.
- Reopening the active directory requires its database file to remain present and revalidates owned directories, metadata/identity, and database writability while retaining the current session and lock. Main/preview tests at desktop/mobile widths revoke Linux attachment-directory permissions or displace the open database, verify the error and retained note/session, restore access, and retry successfully, including a full close/reopen. This does not establish Android/iOS permission behavior.
- Candidate directories and existing SQLite integrity/schema versions are validated before releasing the old database. History capture and database close return success; a history failure retains the active session and lock. A candidate initialization/migration failure reopens the previous database. Closing a workspace clears its storage context and blocks implicit legacy initialization in the current process. Legacy database move/open/create actions reject an active or explicitly closed workspace, and environment-controlled database/attachment paths reject workspace opening.
- Attachment requests receive a directory snapshot before entering the thread pool; completion checks a shared session generation so old results cannot populate a new session. The application supplies paths from DataStore, including legacy settings overrides. `ImageBlock` adds DataStore's transient attachment-session key to its rendered URL, preserving the stored Markdown/JSON source; the provider rejects stale-session URLs. These keys keep Qt's image cache separate across database sessions. The provider reports an error when no texture is available. When attachment bytes arrive, ImageBlock changes a transient retry query for failed or loading attachment images so a note opened before its bytes can recover without reopening. Ready images keep their existing cache entry; stored note content is unchanged. A full-shell flow at desktop/mobile widths uses encrypted localhost TCP and rendered-pixel checks for late delivery, pending decoding during workspace replacement, old-session packet rejection, and distinct same-ID image contents after returning to the original workspace. The same journey runs with either an in-process SyncManager peer or an isolated child-process peer using the real TCP stack. A test-only atomic mailbox controls the child; acknowledgements avoid pumping Main's event queue before replacement, and both modes wait for remote Hello before fresh delivery. Main remains in the test process with offscreen software rendering; this does not establish native mobile or LAN/mDNS acceptance.
- Creation reserves `.zinc/`, `files/`, and `links/`, preserves unrelated entries, and writes metadata atomically after creating the owned directories. Ordinary creation failures remove only empty directories created by that attempt. An interrupted incomplete layout is rejected rather than overwritten; recovery currently requires inspection of the reserved paths.
- `src/ui/DataStoreDocuments.cpp` implements the managed-copy backend. Schema 25 added `workspace_documents` for UUID identity, original name, directory flag, aggregate SHA-256 and staging/prepared/ready state; schema 26 adds heads, seen states and recoverable replacement/deletion (see Convergence and deletion below). Files/folders copy into `.zinc/local/document-staging/<id>/<name>` and publish by renaming the whole ID directory to `files/<id>/<name>`. Duplicate names, recursive/owned sources, nonlocal URLs and source symbolic links are rejected; nested/hidden files and empty directories are preserved, with Zinc metadata omitted. On startup, unfinished stages are removed, and prepared publication is completed in SQLite without deleting published bytes. Note sync/manifests/exports remain unchanged and exclude these entries. Database Reset rejects workspaces with document records to preserve their metadata and bytes; document-aware reset semantics are pending. Main uses a single cancellable QThread for staged byte copying/hashing, with 1 MiB reads and cancellation checks between chunks/entries; SQLite and publication stay on the GUI thread. Workspace transitions/close reject busy imports before retiring context, and destruction cancels/joins before releasing the lock. `WorkspaceFilesPane.qml` adds session-bound file/folder pickers, Flow controls, nested folder browsing, listing/missing-state refresh, and platform opening in both sidebars; stale picker acceptance is ignored. Opening validates registered managed paths and refuses traversal and symlink parents. Files Refresh also checks managed-document hashes asynchronously using the same tree/byte hash and single cancellable worker as imports. A read-only traversal skips local links, rejects symlink parents/entries and detected file/folder changes, and reads in 1 MiB chunks. The GUI thread commits changed hashes in one transaction; errors/cancellation preserve the previous hashes. Busy checks retain the workspace lock/context and block imports/transitions; shutdown cancels/joins. Completion is bound to the transient session and is suppressed if the busy-clear notification switches workspaces. Both panes report the update count while retaining the document-sync-pending label; browsing reloads listings without scanning bytes. This is a manual point-in-time check, without a watcher or frozen payload: transfer must stage/verify bytes before sending. Native capability acceptance and document sync remain outstanding. Native-platform acceptance is tracked separately and does not gate this independent implementation.
- Managed-document transport has an opt-in encrypted TCP channel (`DocumentPayload`, 0x42). A receiver must be installed before enabling it with `SyncManager::setDocumentTransferEnabled()` before start. Hello advertises numeric `documentProtocol: 1` only when enabled; missing, malformed or other versions retain note sync without document support. Sending and receiving require a completed Hello, negotiated support, approval, a non-pairing connection and a nonempty payload of at most 512 KiB. Stop discards connection capability state and queued socket traffic. `SyncController` installs a session-bound queued receiver and enables the channel only when starting sync with a ready explicit workspace; legacy/closed stores and pairing listeners do not advertise document support. Main Files panes expose a themed Send copy action for individual managed documents. `DataStore::documentPayload()` stages immutable bytes in a JSON tree envelope (base64 files plus explicit directories) and hashes those actual bytes, independently of stale manually refreshed metadata. Initial copies are limited to 256 KiB aggregate file bytes, 512 entries, 64 nesting levels, 1024-character paths and the 512-KiB envelope. The receiver checks canonical UUIDs, portable names, parent-first paths, case-insensitive collisions, base64 and the aggregate hash, writes into the existing document-staging pipeline, verifies staged bytes, then publishes with the existing prepared/ready recovery semantics. Equal existing copies are idempotent; differing versions or name collisions are rejected with existing copies retained. Busy imports/checks reject receipt with a retry message. Pending delivery is discarded after stop/rebind or datastore session replacement. The small initial envelope is processed synchronously with bounded byte/entry limits; automatic document manifests, updates/conflict resolution and deletion propagation remain pending; bounded larger/chunked transfers and cancellation are described below. Receipt-capable peers additionally negotiate numeric `documentReceipts: 1`. `DocumentReceipt` (0x43, at most 1024 bytes) is separate from copy payloads and is gated by the same approval/connection checks. Each copy to a capable peer carries a fresh transfer UUID; the receiver acknowledges only after verified publication or verification of an identical existing copy. The sender matches transfer UUID, peer connection, document ID, advertised hash and datastore session, removes completed requests and ignores duplicate/unmatched/retired receipts. Per-transfer 15-second timers report unconfirmed delivery on missing receipts; disconnect reports unconfirmed and stop/rebinding retires timers. Files panes show queued, received, rejected or unconfirmed feedback for the last requested document, identifying the responding device; older copy-only peers receive unchanged envelopes and remain queued/unconfirmed. Feedback uses the existing themed wrapping status label. Separate-process receiver tests at both widths verify Main sender feedback, actual binary bytes, duplicate delivery, busy/save rejection and retry, differing-byte preservation and receiver reopen. Local links are never enumerated for transfer. Loopback document delivery is not implemented. Full-shell in-process localhost TCP tests cover both widths, Files listing/Send copy, binary/hidden/nested/empty content, stable IDs/hashes/reopen, malformed/truncated/corrupt input, busy checks, SQLite rollback/retry, redirected Linux storage and replacement during queued delivery; native-platform and independently launched shipping-app acceptance remain open.
- Larger manual copies negotiate numeric `documentChunks: 1` in addition to document protocol/receipts. The separate `DocumentChunk` (0x44) channel caps JSON messages at 96 KiB and decoded chunks at 64 KiB. Transfers carry at most 8 MiB aggregate file bytes, 512 entries and a 16-MiB serialized envelope, preserving the existing path/nesting/name checks. A begin packet binds transfer/document/hash, connection and datastore session; the receiver acknowledges its next byte offset before the sender queues each data chunk. Exactly one incoming envelope is retained per controller; competing transfers/file operations reject with a receipt. An immutable bounded sender envelope is shared across target peers. Small copies keep the original wire format; larger copies skip peers without chunk support and report incomplete targeting. Each side refreshes a 15-second inactivity timer per accepted chunk/offset. Complete envelopes must match their SHA-256 and header document/hash before the existing staged/verified publication runs. Partial envelopes exist only in bounded memory, so cancellation, timeout, disconnect, stop/rebinding, destruction and workspace replacement leave no partial document record or file. Both Files panes expose themed progress and Cancel transfer; cancelling a send reports delivery unconfirmed because already completed publication cannot be retracted. Retries start from byte zero; persistent resume remains deferred. Payload preparation and final decoding/verification/publication remain synchronous under the fixed limits; cancellation is processed between network chunks, not inside those bounded phases. Separate-process Main journeys at 480px/1100px cover 2-MiB binary copies, the exact 8-MiB folder boundary with hidden bytes/empty folders, over-limit rejection, busy/save failure/retry, differing-copy retention, actual Cancel control and successful resend/reopen. Real Main/TCP tests reject corrupt/out-of-order chunks and retire a partial incoming envelope alongside pending sends on replacement. Native device/LAN and independently launched shipping-app acceptance remain open.

Manual version updates reuse the document channel: Main Files `Send version` sets optional boolean `keepBoth` in the existing envelope. After verifying the entire incoming tree, a receiver whose original differs derives a separate UUID with UUIDv5(original UUID, incoming SHA-256), adds a visible version/hash suffix while retaining the file extension, rebuilds root paths/tree hash and reuses `applyDocumentPayload` without `keepBoth`. Thus publication/recovery and path/collision checks stay shared; identical retries reuse the preserved copy, while externally edited preserved versions reject rather than overwrite. The original remains untouched. Old receivers safely reject differing originals through their existing overwrite checks. This is manual keep-both publication, not merging, automatic reconciliation or deletion propagation.

Main Files `Send all versions` snapshots managed-document IDs/names and connected document targets, requires receipt support on every target, and reuses keep-both delivery sequentially. Only the active document's immutable payload is captured; pending receipts must drain before advancing. A document is confirmed only if all captured targets queued it and returned accepted receipts. Failures/timeouts/disconnects count as needing attention without blocking the remaining queue, and the final summary lists those document names. Batch state participates in `documentTransferBusy`; cancellation clears the queue before retiring active receipts, and session reset clears it alongside pending inbound/outbound transfers. Deferred advances carry a batch UUID so retired callbacks cannot restart another batch. Small-copy receipts and chunked progress retain the existing transport. The negotiated hash-check extension below now avoids sending unchanged bytes to updated peers; this remains manual one-way delivery.

The bulk action is now labeled `Send changes`. Numeric `documentOffers: 1`, gated by document/receipt support, opts into a separate 1-KiB `DocumentOffer` (0x45) channel. Before sending each document's bytes to a capable target, the sender offers its captured identity/name/hash. `DataStore::documentMatches` hashes actual bounded bytes using the shared tree collector, checking the original and deterministic preserved-version UUID; preserved roots are normalized to the offered name for comparison. No refresh metadata or persistent inventory is trusted. A matching result completes that target without payload delivery; a nonmatching result sends the same captured envelope through the original small/chunked path. Results match transfer/document/hash, peer connection and datastore session, and offers share receipt timeout/cancel/reset handling. Old peers retain full-copy fallback. Batch summaries include documents for which every target already had the content. This is manual one-way change discovery; checks are synchronous and point-in-time under the existing 8-MiB/512-entry limit, with no background watcher, bulk manifest or deletion propagation.

**Convergence and deletion (schema 26; supersedes the reject/always-keep-both behavior described above).** `workspace_documents.name` is a label, not an identity (no `UNIQUE`; local import still rejects a visible case-insensitive name collision). Each document has a head: its tree hash, or `deleted:<hash>` for a tombstone. `workspace_document_states` records per-document `ancestor` heads (states this device's original held: import, Refresh, captured send bytes, applied create/update/delete/restore, observed receiver bytes) and `preserved` heads (content held only as a keep-both version), at most 128 each. Payloads carry both lists plus `versionOf`/`versionHash` for version documents. `DataStore::applyIncomingDocument()` decides, against the receiver's actual bytes: equal → `current`; receiver head in sender ancestors → `updated` (fast-forward; replaced bytes move to `.zinc/trash/<id>/<entry>/`); incoming head already seen → `current` (stale); receiver head in sender preserved → materialize the same deterministic version locally, then update; otherwise conflict → `version` (keep both), `kept` for a tombstone (edit beats delete), or resurrection when the receiver holds a tombstone. A received version whose original's head equals `versionHash` is `current`. Replacement and deletion record `replacing`/`deleting` with `pending_hash`/`trash_entry` before moving bytes; `recoverDocumentImports()` rolls them forward or back on reopen and returns orphaned restore staging to trash. Files rows offer Send (keep-both semantics) and Delete (themed confirmation); a Trash view lists deleted documents with Restore. Send changes includes tombstones, sent only to peers advertising `documentTombstones: 1`, without offers. Receipts carry an `outcome` shown in Files status. Import, Refresh, payloads and verification share one tree-hash helper, and imports reject non-portable names up front.

**Files in the page tree and automatic file sync (supersedes the Files pane, per-row Send and Show Trash descriptions above).** `PageTree.workspaceTreeRows()` lists managed copies (recursively, capped at 2,000 rows), local links and trashed documents; `PageTreeModel::rebuild()` appends them after notebooks and Shared Pages as `files-root`/`file-folder`/`file` and `trash-root`/`trash-item` rows whose `entry` role carries the listing map. Tapping a file opens it with the platform handler; folders expand in place; the row menu offers Open, Move to Trash…, Remove link and Restore, routed to the sidebar's `WorkspaceFilesPane` (`filesController`), which keeps pickers, confirmations and a transient status/cancel strip. `DataStore::localDocumentsChanged` (import, Refresh with changes, delete, restore; never incoming applies) and newly ready document peers schedule a jittered automatic Send-changes batch in `SyncController` while the workspace auto-sync preference is on; busy controllers defer it, and failed automatic batches retry up to three times with backoff. Zinc → File → Sync Files Now (`zincSendChangesMenuItem`) remains the manual path.

**Trash retention (2026-10-16).** `DataStore::trashRetentionDays` (per-workspace sync setting `Workspace/trashRetentionDays`, default 7, 0 = keep forever; Settings → Data → Trash) bounds `.zinc/trash`. Database initialization calls `purgeExpiredTrash()` after `recoverDocumentImports()`/`recoverLocalLinks()`: entry folders older than the cutoff (by modification time) are removed unless a `replacing`/`deleting` row references them; a matching `deleted` row's `trash_entry` is cleared first, so the tombstone survives but the document leaves Trash.

- `.zinc/local/` is reserved for local workspace configuration; manually copying it is not a supported device-pairing method. Device identity must remain in application-local storage when configuration isolation is implemented.
- Editor caches defer schema-close clearing while Main's workspace coordinator is active. A failed legacy open can close and reopen the database before returning failure; that transient schema notification must retain the saved editor/cache for rollback. Successful transitions explicitly clear all caches through the coordinator. The automatic-restart flow now covers failed legacy open/create/move over encrypted localhost TCP with draft preservation and fresh delivery at desktop/mobile widths; the fixture waits for the remote Hello before sending fresh snapshots.
- `EditorTabCache.flushAll()` includes hidden tabs; `release()` retains the cache if any save fails. Tab-model removal also retains a cache entry when its save fails, allowing the same editor/draft to be restored and retried. Main remains responsible for checked tab-model mutations; this cache safeguard does not veto an already changed model or explicit object destruction. `Main.flushAllEditors()` and `releaseEditorCaches()` coordinate the mobile/desktop caches and both modes in detached windows, flushing every cache before clearing any. Clearing detaches editor pages and stops block-editor save/merge timers before deferred destruction.
- Detached window delegates use a persistent `ListModel` of window IDs and resolve current tab metadata from Main. Tab activation loads on a zero-interval timer after cache bindings settle; metadata refreshes retain the live window and hidden editors. Native/menu window close uses the checked session editor/history flush, retaining the registered window on failure. Queued cache focus callbacks drop work after cache/editor destruction. Markdown ignores unchanged-text notifications relative to its loaded content, so an untouched hidden mode cannot overwrite edits saved by another mode; real deletions still save.
- Editor flush methods return success and retain dirty content after a failed database save; loading a different page stops on that failure. Sync snapshot resets invalidate queued worker completions with a session generation, clear buffered input and activity timers, and run when stopping sync or replacing its datastore.
- SyncManager stop invalidates queued handshake/connection notifications, releases connections even when its listener never started, and detaches loopback endpoints. Loopback deliveries check both sender and recipient session generations. Reinitializing a manager stops its previous session. Inbound batch application checks its session after each datastore call, cancelling the remainder if a callback resets or replaces the store. Snapshot dispatch also checks its session after each notification/coordinator call so synchronous workspace changes cannot enqueue old data or finish activity in the replacement session. Discovery notification dispatch checks the same generation before inserting a peer endpoint, preventing synchronous switch/close/rollback handlers from repopulating cleared discovery state; injected manager-event tests also verify fresh discovery after explicit restart. Handshake and approval handlers check again after discovery updates, whose notifications can synchronously replace the workspace, before sending pending requests or forwarding notifications that persist paired-device endpoints. Main integration tests seed distinct A/B endpoints for the same device and verify switch/close/rollback isolation plus fresh updates after explicit restart. Main integration coverage uses an isolated loopback peer at desktop/mobile widths for switch, close, rejected selection, queued presence, and explicit rollback restart; successful loopback/TCP transition coverage is described below; discovery-service callback guards have injected-backend coverage; live unpair/re-grant TCP coverage is described below, while end-to-end discovery remains pending.
- Main's hostname-pairing acceptance captures the datastore session before sending the response or persisting trust. It checks that session after calls that can synchronously replace the workspace, preventing an old acceptance from persisting trust or approving the peer in the replacement. Acceptance only saves the pairing; it never reconfigures or restarts sync. Full-shell localhost TCP coverage exercises pending-request replacement, replacement during persistence, ordinary acceptance, fresh delivery, and reopen persistence at desktop/mobile widths.
- Bulk trust revocation captures SyncManager's session generation before collecting stale peers. Each disconnect can synchronously switch workspaces; if the generation changes, the remaining disconnects and autoconnect pruning stop. A two-peer full-shell localhost TCP regression replaces A with B during the first disconnect, reconnects both peers in B, verifies fresh delivery from both, and confirms A's persisted trust removal at desktop/mobile widths.
- `SyncController.shutdownWorkspaceSession()` stops sync, cancels pending device/share requests, clears discovery/configuration/trust, exits pairing flow, and detaches the datastore without deleting persisted settings. Ordinary `stopSync()` retains configuration for restart. Datastore subscriptions follow `setDataStore()`; a binding generation rejects queued signals from prior bindings, including when the same store object is later reused. Peer unpairing updates the currently bound datastore.
- Main closes session-bound pairing/request dialogs immediately after workspace-session shutdown, including when selection persistence fails. Retaining the device-pairing dialog previously suppressed automatic rollback restart. An isolated loopback regression now verifies automatic restart after rejected open/close at desktop/mobile widths, with pairing open/closed, stable device identity, rejection of queued old snapshots, and receipt of fresh snapshots. The same fixture now also covers encrypted localhost TCP handshakes and reconnects, with persisted peer trust and LAN discovery disabled. Both transports verify automatic rollback restart after rejected open/close and successful A → B → A replacement, close/reopen, pairing open/closed, distinct stable workspace device identities and trust records, dropped old-session snapshots, and fresh snapshot receipt at desktop/mobile widths. Loopback detach/disconnect now notifies both managers; queued disconnect notifications cannot clear a fresh connection, and a retired transport edge cannot receive queued messages. The fixture changes only Main's automatic-networking guard after configuring the isolated session; it does not establish LAN discovery or native mobile-platform behavior.
- SyncController persists explicit-workspace channel/device names in `.zinc/local/sync.ini`, resolved from the active datastore path. Fresh workspaces do not fall back to global sync configuration. Device UUIDs remain in application-local QSettings under `sync/workspace_devices/<storageId>/device_id`, stable across directory moves; legacy/environment mode keeps `sync/device_id`. Self-connection checks use the same identity scope. Configuration write failures report an error and retain runtime names.
- Auto-sync and deleted-page retention now share the workspace `sync.ini` path supplied by DataStore. The QML SyncPreferences singleton reloads on database changes and persists toggles through DataStore; legacy/environment mode retains the existing global keys. New workspaces default to auto-sync enabled and 100 deletion records. Every pruning path reads the active workspace limit. Failed preference writes report errors without pruning, and closed workspaces cannot write these preferences into global settings.
- GUI startup restores a saved workspace selection before QML and attachment-provider setup. `rememberWorkspaceSelection()` persists the active path or explicit closed state as one application-state record in the local state file. Native `openAndRememberWorkspace()` and `closeAndRememberWorkspace()` combine storage changes with that commit for the interactive coordinator. They retain the old workspace lock until persistence succeeds, reopen the old connection on a failed commit, and release a rejected candidate lock. History failures prevent both storage and selection changes. Remembered close also supports the legacy compatibility store without deleting its database, while environment-controlled paths reject interactive commits. `restoreWorkspaceSelection()` rejects use on an active datastore, requires existing workspace metadata, and leaves the store closed on a missing/invalid workspace or unreadable state file. Environment-controlled paths bypass saved selection; no saved selection retains legacy compatibility. Closed startup does not auto-start sync. Startup captures restoration errors before QML loads and provides `workspaceStartupError` to Main and WorkspacePreview. Their existing themed, wrapping error labels show the cause and Open Workspace recovery guidance; a failed recovery retains the remembered selection, and a successful open clears the message and commits the replacement folder.
- Main offers Workspace menu actions and a closed-workspace screen with Open Workspace and Settings access. The redundant Open/Close toolbar above the menu is removed at desktop/mobile widths; that header only reserves space when displaying a workspace error. The mobile notes-list Zinc logo opens the same menu as the desktop logo, preserving access to workspace actions without an extra toolbar. The coordinator commits inline/title/content edits and history, persists outgoing view state, shuts down sync, then commits the native selection change. Failed commits retain editor caches and rebind/restart the prior datastore session. Successful transitions clear all live editor caches, tabs/history, pairing/share/conflict UI, and pending cursor/search state, restore the selected workspace's sidebar/startup/tab state, then rebind sync. Deferred Main callbacks check that the shell still exists and that its workspace UI generation matches; detached tab-shortcut focus callbacks also check their own window still exists; cursor/snapshot scheduling and transient datastore UI handlers are suppressed during replacement. Mobile caches are accessed through the instantiated mobile page, rather than a component-local id outside its scope.
- Main shares checked inline/title/editor/history flushing between workspace transitions, window closing, and mobile inactive/hidden/suspended events. Failed saves cancel window closing and mobile Back navigation, retaining editors for retry and displaying the datastore error. Background events attempt a save but cannot prevent the operating system from suspending or terminating the process.
- Restartable legacy migration runs only during saved-selection restoration, before editors or sync start. A separate read-only SQLite connection uses `VACUUM INTO` to produce a consistent snapshot, including committed WAL changes. Integrity/schema checks validate the copy; normal workspace opening upgrades only the copied database, preserving the original schema and data even if attachment copying fails. Attachments are copied recursively with byte hashes, including hidden files and empty folders; inaccessible paths and symbolic links reject migration. The original database and attachment directory remain in place, including custom `storage/database_path` stores. Environment-controlled paths bypass migration.
- A durable application-local `legacy-workspace-migration.json` journal reserves `Legacy Workspace.migrating` before staging starts. A process lock serializes migration; `.zinc-legacy-migration` prevents ordinary opening of an incomplete stage. Retries preserve staged workspace metadata/storage ID, replace incomplete payloads, or finish publication of a ready snapshot. Atomic directory rename publishes the workspace. Failure before selection persistence leaves startup closed and retains both originals and the prepared copy for retry. A published copy is reopened without another import. Phase diagnostics identify journal, staging, snapshot, ready, publication, and selection boundaries; POSIX child-process termination regressions verify recovery at each boundary.
- Migration copies global `sync/` and `Sync/` configuration into workspace `sync.ini`, excluding device identities. The legacy device UUID is retained in application QSettings and copied into the new workspace's device-ID key; it never enters portable workspace settings. Fixed/last page IDs, cursor, tabs, sidebar width, and the current source-path tree state are copied into workspace-scoped `ui-state.ini`. Global appearance/startup-mode preferences stay global. Source view keys are removed only after the workspace selection commits; interrupted cleanup retries at later startup. Existing window-geometry migration remains independent.
- All six CLI datastore commands restore the same workspace selection as the GUI and reject an explicitly closed selection. `--db` and environment overrides retain compatibility behavior. CLI access uses the workspace lock, so a concurrent independent writer cannot bypass ownership by opening the retained legacy copy implicitly.
- `DataStore.workspaceMode` distinguishes explicit active/closed workspaces from legacy compatibility mode. Legacy database-management buttons are disabled in workspace mode to prevent bypassing the coordinator. In compatibility mode, both Settings layouts route Open/Create/Move/Close through `Main.changeLegacyDatabase()` and the shared transition coordinator: checked saves and history precede sync shutdown, failed operations retain editor caches and restart the prior session, and successful operations clear session UI and restore startup state. Data settings without a shell coordinator cannot execute database transitions. Startup migration preserves the legacy device ID and copies workspace view state; external documents and document sync remain pending. Schema-23 upgrade and POSIX process-termination acceptance are covered; native-platform migration verification remains pending. Real detached-window switching now has dirty hidden-tab/mode, save failure, selection rollback, release, and restoration regressions. Live peer/reconnect races and broader multiwindow/tab-move behavior still need integration verification. The existing QML `--no-sync` behavior is now registered as a CLI option for isolated full-shell assessment.
- Settings reset uses `Main.resetWorkspaceData()` and the same checked-save/history, sync-shutdown, and session-UI replacement path as workspace changes. Failed saves retain the note, editor, and confirmation for retry. Successful reset releases editor caches while retaining workspace storage identity. The Reset confirmation captures the transient datastore session when shown and rejects execution after replacement, close, or reopen, preventing a confirmation from one workspace from resetting another.
- Closed-workspace Settings disable notebook import/export, migrations/reset, sync/device settings, user pairing, and pending reset/device-edit confirmation actions. Availability follows the datastore schema state across close/reopen; global user preferences, including username editing, remain available. Main also rejects pairing requests from Settings while no database is active.

Controllers:

- `src/ui/controllers/SyncController.*`: QML-facing sync façade; wraps `network::SyncManager`, parses snapshots, emits QML-friendly signals; handles presence/cursor state.
  - Device names and the legacy sync workspace name (`sync/workspace_name`) use workspace `sync.ini` for explicit workspaces and global QSettings in legacy mode. Device IDs always stay in application-local QSettings, scoped by storage ID for explicit workspaces; see the workspace ownership notes above.
  - Devices sync with exactly their paired devices. The legacy workspace name is generated once (`zinc-` + 8 hex digits), never shown, and only fills wire fields that released clients compare; see `zincProtocol.md` and `docs/sync-workspace-removal-spec.md`.
  - Noise static keys are derived from `device_id` via `crypto::hash` + `keypair_from_seed` for stable identity across restarts; ephemeral configs use fresh keys.
  - `configure(...)` / `configureTransient(...)` (C++ only) set an explicit legacy name for tests; `tryAutoStart(...)` migrates or generates it.
  - `saveIdentity(deviceName)` persists the device name immediately and restarts sync if required.
- `src/ui/controllers/EditorController.*`: editor-related helpers (where present).
- `src/ui/controllers/sync_presence.*`: presence payload serialize/parse (cursor + auto-sync flag).

Models (QML-friendly list models):

- `src/ui/models/PageTreeModel.*`, `BlockModel.*`, `SearchResultModel.*`

Markdown helpers:

- `src/ui/MarkdownBlocks.*`: parse/serialize block lists to markdown.
- `src/ui/Cmark.*`: markdown → HTML rendering.
- `src/ui/InlineRichText.*`: inline formatting spans used by block `TextEdit`s.
- Internal page links use stable `zinc://page/<id>` targets. `DataStore.pageTitles` supplies a cached ID-to-title map, invalidated before `pageTitlesChanged`. Block editors and HTML rendering resolve labels from this map; renames refresh visible links without rewriting source notes. Missing targets retain their stored labels. HTML exports resolve current labels before replacing internal targets with exported filenames. Each exported HTML document includes a self-referencing `rel="canonical"` link using its URL-encoded filename, relative to its export folder.
- `src/ui/InlineRichTextHighlighter.*`: applies inline spans and caches spelling results per text paragraph via `QSyntaxHighlighter`. It checks existing text when attached or when the underlying document changes, and rechecks changed paragraphs on edits.
- `qml/components/SpellCheckHighlighter.qml` positions small `src/ui/SpellingUnderline.*` painted strips beneath misspellings, including wrapped words. The strips draw a triangular wave in `ThemeManager.danger` independently of the text renderer.
- `src/ui/SpellChecker.*`: shared Nuspell checks, suggestions, and undoable text replacements. Nuspell 5.1.6 is vendored in `third_party/nuspell` and links ICU on desktop; the embedded English (US) dictionary is in `src/assets/dictionaries`. General Settings selects an embedded, imported, or installed dictionary. Discovery uses Nuspell’s default and LibreOffice folders plus legacy Myspell `dicts` folders, and refreshes when settings open. Complete readable `.aff`/`.dic` pairs are listed without loading them until selected. Imported pairs are copied into the app data `dictionaries` folder; installed pairs are loaded from their existing location. Selection and personal accepted-word lists for each dictionary are stored there in `settings.ini`, and changes recheck all open documents. The spelling menu adds words to these lists. The dictionary import picker opens in the selected dictionary’s actual folder, using the app data dictionary folder for embedded English. `GeneralPreferences.spellCheckEnabled` controls desktop checking and `qml/components/SpellCheckMenu.qml` supplies correction menus.

Attachments:

- `src/ui/AttachmentAsyncImageProvider.*`: `image://attachments/<id>` provider (async; decodes in thread pool to avoid blocking UI during sync).
- `src/core/text_diff.*`: line-based diff/patch for sync; `src/ui/TextDiff.*` exposes compute/apply to QML.

### Network & Sync (`src/network/`)

Transport:

- `src/network/transport.*`: framed message transport + Noise handshake.
  - Message types include `PagesSnapshot` and `PresenceUpdate` (cursor/presence).

Sync management:

- `src/network/sync_manager.*`: manages discovery, connections, broadcast of page snapshots, and presence updates.

- `UdpDiscoveryBackend::onReadyRead()` holds a guarded pointer to the socket that began a receive loop. Peer callbacks may synchronously stop discovery during workspace replacement; the loop stops when that socket is retired rather than dereferencing a cleared socket or consuming the replacement session's socket. Retired sockets close and detach immediately, with deletion deferred until Qt finishes its read notifications. Local-only UDP regressions cover stop/restart with pending announcements and fresh delivery after restart; native LAN/mDNS still requires acceptance checks.
- `DiscoveryService` binds backend callbacks to a browsing generation and guarded service pointer. Stop invalidates the generation and clears peer state before calling the backend, so shutdown callbacks cannot repopulate it. Copied discovery/update/lost callbacks from an old generation are ignored after restart; discovered/lost notification dispatch also stops when a receiver replaces browsing synchronously. An injected-backend regression verifies these service transitions without network access. End-to-end discovery across workspace changes and native backend delivery remain separate acceptance work.
- Local unpairing commits the blocklist entry and paired-device deletion in one `DataStore::blockAndRemovePairedDevice()` transaction before notifying subscribers. Either database-write failure rolls back both changes. A notification may synchronously switch workspaces; the committed source stays unpaired, the replacement's pairing stays intact, and the remaining notification is suppressed after a session change. Main regressions at desktop/mobile widths use encrypted localhost TCP to switch during blocklist/disconnect notifications, reconnect with the replacement's trust, reject a blocked reconnect without approval, and re-grant trust while sync stays active. LAN discovery is disabled. The pre-existing best-effort peer notification still precedes local persistence; database rollback is not a distributed rollback.

Discovery:

- `src/network/discovery.*`, `udp_discovery_backend.*`: peer discovery (mDNS/Avahi when available, or UDP backend).

Pairing protocol:

- `src/network/pairing.*`: pairing message handling.

### Core logic (`src/core/`, `src/crdt/`)

Merge logic:

- `src/core/three_way_merge.*`: used by `DataStore` conflict detection/resolution.

Other utilities:

- fractional index, commands, etc.

CRDT:

- `src/crdt/*` exists but the current app-level sync flow is snapshot-based through `DataStore` + `PagesSnapshot` messages (not incremental CRDT replication).

### Storage library (`src/storage/`)

There is a separate low-level SQLite wrapper + migrations here (`storage::Database`, `storage/migrations.hpp`).

Important: the shipped app datastore used by QML is `src/ui/DataStore.cpp` (Qt SQL), not `src/storage/*`.

## Key Runtime Data Flows

### 1) Editing → Persisting a Page

1. QML `BlockEditor` maintains an in-memory `ListModel` of blocks (`qml/components/BlockEditor.qml`).
2. On edit, block content updates call `scheduleAutosave()` which:
   - marks the editor `dirty`
   - debounces saves via timers (faster in realtime mode)
3. `saveBlocks()` serializes blocks to markdown via `MarkdownBlocks.serializeContent(...)` and calls:
   - `DataStore.savePageContentMarkdown(pageId, markdown)`
4. `DataStore` writes `pages.content_markdown`, bumps `updated_at`, and emits `pageContentChanged(pageId)`.

Relevant files:

- `qml/components/BlockEditor.qml`
- `src/ui/MarkdownBlocks.cpp`
- `src/ui/DataStore.cpp` (`savePageContentMarkdown`)

Notes on editor teardown safety:

- When a key handler deletes the currently focused block, prefer deferring model mutation (e.g. `Qt.callLater`) and/or moving focus first to avoid destroying the `TextEdit` while it is still processing the key event.

### 2) Persisted Changes → Snapshot Sync Outbound

The app syncs by sending “deltas since cursor” from the local DB, but those deltas are batched into bounded JSON snapshots before transport. **Content is diff-based when possible**: after the first send of a page, subsequent sends use `contentPatch` (line-based diff from last sent) instead of full `contentMarkdown` when the patch is smaller. One keystroke typically produces a small patch (~tens of bytes) rather than the full page.

1. `BlockEditor` emits `contentSaved(pageId)` after a successful save.
2. `qml/Main.qml` listens and calls `scheduleOutgoingSnapshot()`.
3. On timer fire, `sendLocalSnapshot(full=false)` collects deltas via `DataStore.get*ForSyncSince(...)`.
4. `sendLocalSnapshot(...)` splits large payloads into several `PagesSnapshot` JSON messages (pages, deleted pages, notebooks, deleted notebooks, attachments) capped by `maxSnapshotPayloadBytes` in `qml/Main.qml`.
5. Each chunk is sent to:
   - `SyncController.sendPageSnapshot(payload)`
6. `SyncController` forwards bytes into `network::SyncManager::sendPageSnapshot(...)`, broadcasting to connected peers.

Relevant files:

- `qml/Main.qml` (`scheduleOutgoingSnapshot`, `sendLocalSnapshot`)
- `src/ui/DataStore.cpp` (`getPagesForSyncSince`, `getAttachmentsForSyncSince`, etc.)
- `src/ui/controllers/SyncController.cpp`
- `src/network/sync_manager.cpp`

### 3) Snapshot Sync Inbound → Applying to Local DB → Updating UI

1. Remote `PagesSnapshot` arrives in `network::SyncManager`, emitted to `SyncController`.
2. `SyncController` parses JSON and emits typed signals:
   - `pageSnapshotReceivedPages(...)`, `attachmentSnapshotReceivedAttachments(...)`, etc.
3. `qml/Main.qml` buffers incoming arrays into `_pendingIncoming*` properties and starts `incomingSnapshotCoalesceTimer` (interval 0).
4. On the next event-loop tick, `flushPendingIncomingSnapshots()` applies all buffered arrays to the DB in order (preserving `contentPatch` sequencing). Multiple snapshots that arrive during one render cycle are batched into a single flush, so `DataStore` signals fire back-to-back and `BlockEditor`'s burst detection coalesces most re-renders.
5. `DataStore` writes new rows, emits:
   - `pagesChanged`
   - `pageContentChanged(pageId)` for content-bearing page updates
6. `Main.qml` refreshes `currentPage.title` from `DataStore.getPage(currentPage.id)` on `pagesChanged` so incoming title-only sync updates are reflected in the active editor/title bar.
7. `BlockEditor` listens to `pageContentChanged` and merges/reloads current page content from DB.

Relevant files:

- `src/network/sync_manager.cpp` (message receive)
- `src/ui/controllers/SyncController.cpp` (parse + signals)
- `qml/Main.qml` (apply incoming)
- `src/ui/DataStore.cpp` (apply updates)
- `qml/components/BlockEditor.qml` (merge from storage)

Notes:

- A “full sync” is no longer guaranteed to be one wire message. Receivers must tolerate a sequence of `PagesSnapshot` messages that together represent one logical refresh.
- **Real-time latency**: Incoming snapshots are coalesced via `incomingSnapshotCoalesceTimer` (interval 0) so that multiple snapshots arriving during one QML render cycle are applied in a single `flushPendingIncomingSnapshots()` batch. This prevents the slow device from falling progressively behind the sender: N snapshots produce at most 2 `mergeBlocksFromStorage` calls (one immediate, the rest coalesced by `BlockEditor.remoteMergeCoalesceTimer`) instead of N full render cycles. On the receiver, `pageContentChanged` triggers `BlockEditor.mergeBlocksFromStorage`, which rebuilds the block model. `ImageBlock` components then request `image://attachments/<id>` from `AttachmentAsyncImageProvider`. The async provider decodes in `QThreadPool` so the UI stays responsive.
- Device pairing starts from a LAN-discovered device and sends a metadata-only workspace request. The recipient explicitly accepts, declines, or blocks the requesting device. Acceptance adopts the requester's workspace; no code or passphrase bootstrap is involved.
- Pairing with a different user is separate from device/workspace pairing. User settings lists LAN-discovered usernames and devices and sends a metadata-only direct-share request over the encrypted transport. The recipient explicitly accepts, declines, or blocks the requesting device identity. Acceptance creates a generated direct-share channel and never changes either user's workspace identity. Contact connections are excluded from ordinary workspace snapshots and presence broadcasts; only payloads addressed to the peer device id and matching share-channel id are accepted. Incoming page mirrors retain source owner, notebook, and parent metadata in `incoming_page_shares`; `PageTreeModel` renders them as virtual `Shared Pages -> Username -> notebooks/pages` nodes without persisting those virtual nodes as workspace notebooks.
- Fresh-database startup depends on the seeded default pages not colliding with incoming remote page ids. If starter pages are changed, preserve the reserved-id scheme and update any tests that assume those ids.

### 4) Presence / Remote Cursor

1. `qml/components/Block.qml` emits `cursorMoved(cursorPos)` when its `TextEdit` cursor changes.
2. `BlockEditor` forwards this as `cursorMoved(blockIndex, cursorPos)`.
3. `Main.qml` throttles and calls `SyncController.sendPresence(pageId, blockIndex, cursorPos, autoSyncEnabled)`.
4. `SyncController` stores remote presence and exposes:
   - `remoteAutoSyncEnabled`, `remoteCursor*` properties.
5. `Block.qml` renders the remote cursor indicator using `ThemeManager.remoteCursor`.

Relevant files:

- `qml/components/Block.qml`
- `qml/components/BlockEditor.qml`
- `qml/Main.qml`
- `src/ui/controllers/SyncController.*`
- `src/network/transport.hpp` (`PresenceUpdate`)

### 5) Conflict Detection & Resolution

Conflict logic lives in `DataStore.applyPageUpdates`:

- Tracks a “base” (`last_synced_*`, also recorded when a push is marked sent, so a page's creator has one) and detects when both local and remote diverged since the last sync base. An empty base falls back to the ancestor kept in the page's pending sync row.
- The device whose local version is newer also records the conflict (no auto-merge), so both devices know and one resolution clears both. Same-position pure insertions (both appending) merge cleanly in a content-ordered, device-independent order.
- Stores conflict rows in `page_conflicts`.
- Emits `pageConflictDetected(...)` which shows `qml/dialogs/SyncConflictDialog.qml`.
- Uses `src/core/three_way_merge.*` for markdown merge preview/resolution.
- Title conflicts are resolved alongside markdown:
  - Merge strategy:
    - if local == remote: use that title
    - if one side stayed at base: take the changed side
    - otherwise: combine as `"local | remote"`
  - `previewMergeForPageConflict()` now returns `mergedTitle` in addition to markdown merge fields.

Relevant files:

- `src/ui/DataStore.cpp` (`applyPageUpdates`, conflict table)
- `src/core/three_way_merge.*`
- `qml/dialogs/SyncConflictDialog.qml`

### 6) Page Title Editing vs Sorting

Page title edits are split into two phases to avoid disruptive list reordering while typing:

1. Editor `onTitleEdited` updates `currentPage.title` and calls `Main.qml::previewPageTitleInTrees(...)`.
2. `previewPageTitleInTrees(...)` updates both trees via `PageTree.updatePageTitlePreview(...)` (no persistence, no sort).
3. On focus loss (`onTitleEditingFinished`), `Main.qml::commitPageTitleInTrees(...)` calls `PageTree.updatePageTitle(...)` once, which persists and triggers normal sorted rebuild.

Desktop/mobile guard note:

- `Main.qml` must guard `mobilePageTree` references with `typeof mobilePageTree !== "undefined"` because the mobile component may not be instantiated on desktop.

## Device Pairing

High-level flow:

1. `qml/dialogs/PairingDialog.qml` lists devices discovered by the live `SyncController`, including the advertised username and device name.
2. Selecting **Pair** opens a pairing-only encrypted connection and sends a metadata-only request containing:
   - `workspaceProposal`
   - `deviceName`
   - `userName`
   - no note/notebook/attachment payloads
3. The recipient chooses **Accept**, **Don't Accept**, or **Block Device**.
4. Acceptance persists both device identities, switches the recipient to the requester's workspace, and reconnects through normal workspace sync. The requester's `SyncController` saves the accepted device itself (`rememberAcceptedPairing`), independent of any open dialog, so the reconnect is trusted rather than prompting for approval.

Important pairing invariants:

- A pairing-only connection may cross workspace boundaries only for request/response metadata.
- Ordinary workspace snapshots and presence are never sent over pairing-only connections.
- Pairing-specific repair/approval UI in `Main.qml` is suppressed while `PairingDialog` is active, to avoid overlapping prompts from the normal sync flow.
- The temporary pairing controller must not sync real notes. Pairing bootstrap is only for workspace/device negotiation metadata.
- The real long-lived peer id is not known until the live workspace comes up after pairing. The post-pair promotion step in `Main.qml` is responsible for turning the first matching live discovery result into a trusted paired device.

## Settings & Preferences

QML preference singletons:

- Appearance: `qml/theme/ThemeManager.qml`
- Sync: `qml/sync/SyncPreferences.qml`

Page revision history (desktop UI):

- `src/ui/DataStoreHistory.cpp` owns local history retention, periodic capture, grouping, and reconstruction. The datastore runs capture every 30 seconds and flushes at database close and when opening history. Capture reports transaction/write failures; database close and native workspace replacement retain the existing database when capture fails.
- Schema v24 stores a current checkpoint in `page_history_state`, inverse text patches in `page_history_entries`, and per-page retention overrides in `page_history_settings`. These tables are local and excluded from sync/export. The global default is `QSettings` key `history/default_days` (0/off); a missing page override inherits it.
- Changes within two minutes, or within three lines of the last edit, share a group bounded to ten minutes. Expiry removes old inverse patches without rebasing surviving revisions. A page deletion trigger removes its history even when SQLite foreign-key enforcement is off.
- `qml/components/PageHistoryView.qml` previews grouped versions and text changes. `PageHistoryMenu.qml` exposes the desktop and detached-window menu toggle and retention settings; `PageHistoryRetention.qml` is also used by Settings → Data.

Settings UI:

- `qml/dialogs/SettingsDialog.qml`
- `qml/dialogs/settings/SyncSettingsPage.qml`
- `qml/dialogs/settings/DevicesSettingsPage.qml`

Sync identity settings:

- The device name is edited in the Devices settings page and applied explicitly with a save button. There is no sync workspace setting: devices sync with their paired devices.
- Saving calls `SyncController.saveIdentity(deviceName)`, which persists to `QSettings` immediately and restarts sync if the live identity changed. The hidden legacy sync workspace name is kept as is.

If you’re adding settings:

- Add a persisted property to the appropriate QML singleton (`ThemeManager` or `SyncPreferences`)
- Wire it into `SettingsDialog.qml`
- Use it in `Main.qml` / components to gate behavior

## Debugging & Diagnostics

Runtime flags:

- `--debug-sync`: sets `ZINC_DEBUG_SYNC=1` (C++ sync logging) (`src/main.cpp`)
- `--debug-sync-ui`: enables high-level QML sync logs (used in `qml/Main.qml` and `qml/components/BlockEditor.qml`)
- `--debug-attachments`: enables attachment debug logging

Environment variables:

- `ZINC_DB_PATH`: override SQLite file path (used by `DataStore`)
- `ZINC_ATTACHMENTS_DIR`: override attachment directory
- `ZINC_SYNC_DISABLE_DISCOVERY`: disables discovery (sync server still starts)
- `ZINC_DEBUG_SYNC`: enables verbose sync logs in C++
- `ZINC_PROFILE_SYNC`: enables sync performance profiling (timing logs with `[SYNC_PROFILE]` prefix). Also enabled when `ZINC_DEBUG_SYNC` is set. Use with `--debug-sync-ui` for QML timing. Logs elapsed times for `DataStore::applyPageUpdates`, `getPagesForSyncSince`, `SyncController` parse/dispatch, `SyncManager` pairing parse, `PageTree::loadPagesFromStorage`, and `BlockEditor::mergeBlocksFromStorage`. Also logs `contentBytes` (contentMarkdown length per page) on send and receive to confirm whole-page snapshots.

## Tests (Catch2 + QML)

Test layout:

- `tests/unit/*`: core/unit tests
- `tests/integration/*`: integration tests (including sync)
- `tests/qml/*`: offscreen QML tests (loads the same QML module as the app)

To add a UI behavior regression test, prefer `tests/qml/*` if it can be asserted without full UI automation.

Running QML tests:

- `zinc_qml_tests` supplies `--no-sync` to Qt (without changing Catch arguments), disabling Main's automatic sync/pairing startup and reconnect timer while retaining its queued callbacks. Explicit transport/controller tests still start their own isolated sessions.
- `zinc_qml_tests` loads the same QML module as the app; on headless machines you may need `QT_QPA_PLATFORM=offscreen`.

## “Where do I change X?”

- **Editor behavior / cursor / focus:** `qml/components/BlockEditor.qml`, `qml/components/Block.qml`, `qml/components/blocks/*`
- **Autosave timing / realtime writes:** `qml/components/BlockEditor.qml` (timers + `saveBlocks`), `src/ui/DataStore.cpp` (no-op save, timestamps)
- **Sync payload contents / scheduling:** `qml/Main.qml` (`sendLocalSnapshot`, `scheduleOutgoingSnapshot`, suppression logic)
- **Pairing workspace negotiation / final workspace choice:** `qml/dialogs/PairingDialog.qml`, `src/ui/controllers/SyncController.cpp`
- **Sync transport/protocol:** `src/network/transport.hpp` (message types), `src/network/sync_manager.*`
- **JSON snapshot parsing / signals:** `src/ui/controllers/SyncController.cpp`
- **Persisted sync identity / immediate save behavior:** `src/ui/controllers/SyncController.cpp`, `qml/dialogs/settings/SyncSettingsPage.qml`, `qml/dialogs/settings/DevicesSettingsPage.qml`
- **Conflict behavior:** `src/ui/DataStore.cpp` (conflict detection), `qml/dialogs/SyncConflictDialog.qml`
- **Title preview vs commit-sort behavior:** `qml/Main.qml`, `qml/components/PageTree.qml`
- **Settings UI:** `qml/dialogs/SettingsDialog.qml`, `qml/sync/SyncPreferences.qml`
- **QML registration / exposing C++ to QML:** `src/ui/qml_types.cpp`

Explicit workspace page selection, fixed startup page, cursor, tree expansion, open-tab layout (including detached windows), and sidebar width use `ui-state.ini` in the platform application-local data directory, grouped by stable workspace ID. Tree state no longer depends on the workspace directory path. Legacy stores retain their existing global settings until migration; startup mode and general editor preferences remain global. Window geometry uses the global `WindowGeometry` group in the same dedicated state file, independently of workspace selection. Saving the outgoing workspace layout and restoring tabs/sidebar/navigation during a live switch still require lifecycle integration.

PageTree discards its previous selection, expansion cache, and pending viewport reloads on database changes before restoring the active workspace tree state. Reloads within the same database retain the existing scroll/selection behavior. Main cursor persistence captures the transient datastore session ID and drops delayed writes after a workspace switch, close, or reopen.

Main uses typed datastore methods for tab-layout and sidebar-width persistence. Disabling tab-layout restoration clears only the current workspace layout. Legacy stores continue reading the original `EditorTabs/layout` and `UILayout/pageTreeWidth` settings until migration; explicit workspaces never inherit those global values, and closed-workspace writes are ignored.

Window geometry reads copy the four legacy `WindowGeometry` fields into the dedicated state file without overwriting existing state. Legacy fields are removed only after a successful sync; an unavailable state file leaves them intact and the next read retries migration. Main persists size and, where supported, position through DataStore. Partial saves preserve stored coordinates on Wayland, and the existing remember-position preference and mobile guards remain in place.

Local symbolic links: `DataStoreDocuments.cpp` atomically writes a prepared local record (display name, absolute target and folder flag) to `.zinc/local/link-<uuid>.json` before creating the actual link at `links/<uuid>`, then atomically marks the record ready. These records are separate from SQLite document transfer metadata and note exports. Listing never traverses linked folders; missing/redirected targets remain listed as unavailable. Opening checks the registered target; removal refuses ordinary replacement files/folders and unlinks only the reference. Linux/macOS probe native link creation in the active workspace; Windows/Android/iOS currently return an explicit unsupported reason. Main File menu and both Files panes reuse session-bound native file/folder pickers and show a themed local-only warning before creation. Cancel writes nothing; workspace changes close the dialog and invalidate its pending source/session, so late acceptance cannot create links in the replacement. Files navigation shows an arrow marker, local target and unavailable state; opening linked folders uses the platform browser without indexing them. Flow link controls and menu items are disabled with a visible capability explanation on unsupported platforms. Creation/removal notify both panes; removal remains native-only. Desktop offscreen tests at 480px/1100px cover warning/cancel/stale acceptance, file/folder registration, platform-open interception, broken-target reopen and exclusion from note manifests/exports. This does not establish native Windows/mobile capability. Workspace initialization recovers prepared records: no link means discard only the pending metadata; an actual link with the recorded target means finish registration, including broken targets; replaced or redirected paths remain untouched and unavailable with an error. Recovery failures preserve prepared records for retry and do not block workspace opening. Older records without a state remain registered. POSIX child-process termination tests cover prepared metadata, native-link creation and committed registration, with stable identity on repeated reopen. Existing unregistered links (including interrupted capability probes) are retained for manual inspection because ownership cannot be proven; no filename-based deletion scan is used. Native platform validation, concurrent filesystem tampering and power-loss durability remain acceptance work.
