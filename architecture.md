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

Controllers:

- `src/ui/controllers/SyncController.*`: QML-facing sync façade; wraps `network::SyncManager`, parses snapshots, emits QML-friendly signals; handles presence/cursor state.
  - Sync identity is persisted in `QSettings` (`sync/workspace_name`, `sync/device_name`, `sync/device_id`), not in the notes database.
  - Noise static keys are derived from `device_id` via `crypto::hash` + `keypair_from_seed` for stable identity across restarts; ephemeral configs use fresh keys.
  - `configureTransient(...)` applies a runtime-only workspace/device identity for pairing flows without overwriting persisted settings.
  - `saveIdentity(...)` persists workspace/device changes immediately and restarts sync if required.
- `src/ui/controllers/PairingController.*`: pairing logic (used by pairing dialogs).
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

- Tracks a “base” (`last_synced_*`) and detects when both local and remote diverged since the last sync base.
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
   - no note/notebook/attachment payloads
3. The recipient chooses **Accept**, **Don't Accept**, or **Block Device**.
4. Acceptance persists both device identities, switches the recipient to the requester's workspace, and reconnects through normal workspace sync.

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

- `src/ui/DataStoreHistory.cpp` owns local history retention, periodic capture, grouping, and reconstruction. The datastore runs capture every 30 seconds and flushes at database close and when opening history.
- Schema v24 stores a current checkpoint in `page_history_state`, inverse text patches in `page_history_entries`, and per-page retention overrides in `page_history_settings`. These tables are local and excluded from sync/export. The global default is `QSettings` key `history/default_days` (0/off); a missing page override inherits it.
- Changes within two minutes, or within three lines of the last edit, share a group bounded to ten minutes. Expiry removes old inverse patches without rebasing surviving revisions. A page deletion trigger removes its history even when SQLite foreign-key enforcement is off.
- `qml/components/PageHistoryView.qml` previews grouped versions and text changes. `PageHistoryMenu.qml` exposes the desktop and detached-window menu toggle and retention settings; `PageHistoryRetention.qml` is also used by Settings → Data.

Settings UI:

- `qml/dialogs/SettingsDialog.qml`
- `qml/dialogs/settings/SyncSettingsPage.qml`
- `qml/dialogs/settings/DevicesSettingsPage.qml`

Sync identity settings:

- Workspace name and device name are edited in the settings pages and applied explicitly with save buttons.
- Saving calls `SyncController.saveIdentity(...)`, which persists to `QSettings` immediately and restarts sync if the live identity changed.
- This is intentionally different from transient pairing reconfiguration, which uses `configureTransient(...)` and should not write settings.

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
