# Linux headless daemon

Status: implemented (milestones 1–4 locally verified; live Linux VM systemd boot validation pending).

## Outcome

Ship `zincd`, a foreground Linux service that owns one workspace, serves the existing application API, and optionally acts as an always-on sync peer. It must run without a display, Qt platform plugin, QML engine, or desktop session. Provide a small CLI client and a systemd unit so a server installation does not need the desktop application.

Deliver persistent local API service first, then sync and unattended operation. A server is another Zinc device with its own identity and workspace copy, using the existing sync protocol. It is not a new central sync authority or relay.

## Current implementation and gaps

- `src/main.cpp` already dispatches `zinc api` through `QCoreApplication` before GUI initialization. `src/ui/application/ApiCommand.cpp` reads one request, routes it to an existing owner or opens storage headlessly, writes one response, and exits.
- `ApplicationApiHost` already combines an ownership claim, local socket server, dispatcher contexts and storage attachment. It currently supplies a live-document registry and installs the in-process script API context. Separate those GUI concerns from reusable hosting.
- `DataStoreServices(store)` without a registry already uses the headless document adapter. Reuse its persistence, revisions, history and sync bookkeeping. Do not introduce a second storage implementation.
- `Endpoint.cpp` currently identifies workspace storage by profile, and compatibility storage by database path. A new explicit workspace option must participate in ownership and routing consistently across daemon, CLI and GUI.
- `DataStore` exposes workspace directory opening, but several implementation files and dependencies live in `zinc_ui`. A core application at runtime does not establish that a build can omit Qt GUI/Quick.
- `SyncController` exposes startup, peer connections, pairing and shutdown in C++. `qml/Main.qml` still supplies startup policy, reconnect timers, preferences and interactive approval flows. Those responsibilities need a C++ service policy for a daemon.
- CMake currently defines the desktop application and helper/test executables, with no dedicated daemon target or server-only configuration.

Inspect these boundaries against the implementation as each milestone starts; some existing comments and API documentation describe earlier delivery stages.

## Product contract

Proposed commands and options below are new interfaces, not commands available today:

```text
zincd --workspace /srv/zinc/workspace [--sync] [--config /etc/zinc/server.ini]
zincctl --workspace /srv/zinc/workspace api [--pretty]
zincctl --workspace /srv/zinc/workspace status
zincctl --workspace /srv/zinc/workspace stop
```

- Require an explicit existing workspace. A missing or invalid path fails startup; do not silently create a database, switch to a remembered workspace, or initialize an empty notebook. Define an explicit offline initialization command separately if deployment needs it.
- Run in the foreground; systemd owns backgrounding and restart. One daemon owns one workspace. Multiple workspaces require separate instances with separate profile/identity directories.
- CLI arguments override configuration; configuration overrides documented defaults. Reject unknown keys and contradictory storage/profile options. Keep identity and paired-device state stable across restarts.
- Default to local API only, with sync disabled. `--sync` enables the existing encrypted peer protocol. No HTTP listener or remotely exposed application API in this delivery. Administrators can invoke the local client over SSH under the service account.
- `zincctl api` uses the existing JSON envelopes, schemas, limits and exit semantics. Unlike `zinc api`, it requires a running owner and never falls back to opening storage; service downtime must remain observable. Preserve existing `zinc api` fallback behavior.
- Headless document operations report persisted results only after successful storage writes. UI operations return `ui-required`; origin-dependent operations cannot acquire a fabricated editor context. Capability discovery must report actual availability.
- Run no REPL, extension command, adapter or package startup code. A workspace containing executable cells remains data. Server automation can use the application API externally.
- Do not support hot workspace switching, socket activation, multi-user API access, or a web administration interface initially.

## Architecture and invariants

### Reusable host and services

Extract a non-GUI `ApplicationApiServiceHost` from `ApplicationApiHost`: ownership acquisition, endpoint listening, bounded dispatch and lifecycle state. Supply context and workspace token through explicit hooks. The GUI wrapper retains live-document routing, navigation and script integration; the daemon supplies `DataStoreServices` without `LiveDocumentRegistry`.

Create `src/daemon/DaemonApplication.*` to own configuration, storage, the API host, optional sync and shutdown. Keep storage operations and request dispatch on the owning Qt thread. Do not run concurrent SQL mutations from socket handlers or sync workers. Continue using existing asynchronous parsing/transfer machinery where it already marshals results back correctly.

### Ownership and endpoint identity

Resolve and canonicalize the workspace before opening it. Define one storage identity shared by all entry points; handle symlink aliases and reject ambiguous or incompatible selectors. Retain the profile scope where needed for backward compatibility, but make the actual workspace lock the final exclusion between profiles and accounts.

Take the API ownership claim before opening storage and retain both that claim and the workspace lock for the service lifetime. A daemon treats claim, lock and listener failures as fatal, including `ZINC_API_DISABLE=1`; it cannot continue as an unserved writer. Startup may expose a bounded `starting` response while opening storage, but readiness is false until the workspace and required services are ready.

Preserve the existing GUI/CLI routing contract. Test an old profile route and a new explicit workspace route against the same storage, including different runtime directories: both must never become writers. If multiple endpoint aliases are needed for compatibility, acquire them in deterministic order and keep one authoritative storage owner. Document the compatibility behavior before changing scope keys.

Local socket access remains restricted to the service UID with private directories. `ZINC_API_RUNTIME_DIR` currently has `/zinc-api` appended; account for that in units and clients. A system service and a desktop user have different identities and profiles: their interoperability is through peer sync, not concurrent access to one workspace.

### Build boundaries

Add Linux options `ZINC_BUILD_DAEMON` and `ZINC_BUILD_DESKTOP`, preserving existing desktop defaults. Extract the necessary DataStore, workspace, Markdown and API adapters into a shared service library. Separate live editor, script, clipboard, image-provider and QML registration dependencies from that library.

Build `zincd` and `zincctl` against Qt Core, Network and Sql plus the existing core, crypto, application and storage dependencies as required. Audit DataStore's transitive use of text documents, images, template expansion and translation resources. Move or replace GUI-only paths without changing persisted Markdown semantics. Do not claim a server-only build until configuring, linking and running succeeds without Qt Gui/Qml/Quick packages installed.

Keep that dependency extraction incremental: first prove a persistent `QCoreApplication` host using current libraries, then remove GUI link dependencies before shipping the server package. Keep desktop resource and translation ownership intact throughout the split.

### Sync policy

Add a reusable C++ `SyncServicePolicy` over the existing controller/coordinators. Move startup guards, saved-peer reconnect, auto-sync preferences, local mutation notifications and required presence signaling from QML into testable policy. Audit `SnapshotBuilder.js`, `ConflictQueue.js`, `PairingLogic.js` and associated connections to identify any remaining nonvisual behavior needed for correct headless sync. Avoid running a hidden QML engine.

Reuse the protocol, device identity, trust records, blocklist, merge/history handling, attachment transfers and relay support already present. Configure bind address, port, discovery and reconnect policy explicitly. Discovery should be independently switchable for servers using static hosts or a private network.

Only approved devices may sync. Unknown peers and incoming shares wait for explicit administrative decisions or are rejected according to documented policy; never automatically approve them. Persist enough pending state to inspect after reconnect, with expiry and bounded queues. Preserve existing conflict versions; if a decision requires a person, expose it through CLI status and resolution operations rather than dropping a version or waiting on a nonexistent dialog.

Add explicit local administration commands for identity inspection, pairing request/list/approve/reject, unpairing and sync status. Reuse protocol/controller methods and add descriptors to the shared operation registry where appropriate. Pairing approval must identify the peer and verification information supported by the current protocol. Do not accept secrets in process arguments or log them.

## Implementation milestones

### 1. Establish ownership and the persistent service

- Add configuration parsing and an explicit workspace selector with shared endpoint identity rules. Document profile and compatibility behavior first.
- Extract the host boundary, start `QCoreApplication`, initialize crypto as required, acquire ownership, open the selected workspace and attach headless services.
- Add `zincctl api` without fallback. Add bounded service status and stop controls; keep their transport separate from document operations if they do not belong in the application registry.
- Add lifecycle states `starting`, `ready`, `stopping`, `failed`. Status includes version, workspace identity, uptime and sync state without document content or credentials.
- Wire SIGTERM/SIGINT through an async-signal-safe notification mechanism into the Qt loop. Stop accepting work, complete or reject admitted requests, stop storage activity, close storage, then release ownership. Use a bounded shutdown deadline and nonzero exit on failure.

Acceptance: daemon starts without display environment variables or a platform plugin; repeated CLI calls use the same owner; reads and mutations survive restart; duplicate startup and GUI/CLI races cannot create another writer; UI-only calls fail correctly.

### 2. Produce a server-only build

- Extract the shared storage/service target and remove GUI dependencies from both executables, including indirect resources and static initialization.
- Make Qt package discovery conditional, so desktop-off configuration does not require Gui/Qml/Quick. Keep server tests separately selectable from QML tests.
- Install executables and necessary runtime resources without desktop icons, QML modules, extension runtimes or dictionaries that the daemon does not use.

Acceptance: build and run in a minimal Linux environment with only declared server dependencies. Exercise Markdown export, template expansion, search and block edits to catch hidden GUI assumptions. Existing desktop API and ownership tests still pass.

### 3. Add unattended sync

- Implement the shared C++ policy, then connect storage changes and inbound/outbound coordinators. Migrate desktop callers to the policy where needed to prevent drift or duplicate timers.
- Add explicit sync/discovery/listener configuration, bounded reconnect backoff and local administrative pairing commands.
- Provide observable transfer, pending approval and conflict state. Define readiness with sync enabled: local API/storage readiness does not depend on a peer being online; a required listener/configuration failure fails startup.
- Stop network intake before storage teardown; finish or cancel transfers using existing consistency rules. Never report unacknowledged remote delivery as durable replication.

Acceptance: two approved devices synchronize edits, deletion, history and attachments through the daemon; restart and network loss recover without losing identity; unknown/blocked peers cannot sync; API writes propagate without a QML engine; conflicts retain recoverable data.

### 4. Package and operate on Linux

- Add a systemd system-service template and an optional user-service example. The system unit runs under a dedicated unprivileged account with explicit workspace, state, configuration and runtime directories; instance names select configuration files rather than embedding arbitrary paths.
- Keep foreground execution, restrictive umask, journal logging, restart-on-failure and a bounded stop timeout. Use simple startup initially; add readiness notification before advertising `Type=notify`. Do not configure watchdog supervision without an actual heartbeat implementation.
- Apply filesystem and process restrictions compatible with the selected workspace and sync transports. Verify writable paths and networking in the packaged unit rather than assuming hardening directives are harmless.
- Document install, workspace provisioning and ownership, service-account CLI invocation, SSH administration, pairing, backup/restore, upgrades, migration compatibility and removal. Backups must use a consistent storage procedure or a stopped service, including attachments and required state.
- Document exit codes for invalid configuration, ownership/storage failure and runtime failure, plus which failures merit restart. Set restart rate limits to avoid persistent failure loops.

Acceptance: install on a clean Linux VM, enable at boot, operate without login, restart after a crash, stop cleanly through systemd and restore a backup. Demonstrate local administration under the service UID and peer sync to a desktop device.

## Verification matrix

| Area | Required checks |
|---|---|
| Ownership | Same path, symlink alias, different profile/runtime directories, daemon/GUI/CLI startup races, stale claim and process death |
| API | Existing schema/behavior tests, no-owner client failure, headless availability, stale revision, atomic batch failure, malformed/oversized frames, slow/disconnected clients |
| Lifecycle | Missing workspace, unreadable directory, locked database, listener failure, disk full, startup interruption, shutdown during requests and transfers |
| Isolation | No display or GUI packages, no QML engine, no extension execution, private socket permissions, separate workspace identities |
| Sync | Trusted/untrusted peers, pairing expiry/rejection, reconnect, blocked devices, concurrent edits, attachments, conflict retention, mutation notifications |
| Operations | Boot without login, service UID/config/runtime consistency, bounded logs and queues, restart limits, backup/restore, upgrade failure recovery |

Use isolated temporary profiles/workspaces and real child processes for ownership, signals and transport tests. Reuse existing application API and sync fixtures for data semantics. Run existing desktop/QML regression subsets after host, storage and sync-policy extraction. Record exact commands and observed results as milestones are implemented; no runtime validation is claimed by this plan.

## Delivery order and remaining decisions

Implement milestones 1–2 as a local daemon preview. Ship an always-on sync-server release only after milestones 3–4 pass. Keep each extraction and behavior change separately reviewable.

Resolve during milestone 1: explicit-workspace scope compatibility, profile layout, service control transport and the exact status schema. Resolve before milestone 3: headless pairing verification UX, conflict administration, listener/discovery defaults and any QML-only transfer behavior. These are design tasks within the plan, not reasons to defer the reusable local service.

## Verification log (local)

- Server-only configure/build (`cmake -S . -B ./build-server -G Ninja -DCMAKE_BUILD_TYPE=Debug -DZINC_BUILD_DESKTOP=OFF -DZINC_BUILD_DAEMON=ON -DZINC_BUILD_TESTS=ON` against system Qt6 Core/Sql/Network, zero Gui/Qml/Quick/Widgets/Svg packages) + `ninja -C ./build-server zincd zincctl zinc_daemon_tests`: succeeded.
- `ldd ./build-server/bin/zincd ./build-server/bin/zincctl | grep -E 'Qt6(Gui|Qml|Quick|Widgets|Svg)'`: empty (`CLEAN: no GUI/QML libs linked`).
- `env -u DISPLAY -u WAYLAND_DISPLAY -u QT_QPA_PLATFORM ./build-server/zinc_daemon_tests`: passed (`683 assertions in 16 test cases`).
- Desktop + daemon build (`./build-tests`, `-DZINC_BUILD_DESKTOP=ON -DZINC_BUILD_DAEMON=ON -DZINC_BUILD_TESTS=ON`): `appzinc`, `zincd`, `zincctl`, `zinc_daemon_tests`, `zinc_qml_tests`, `zinc_tests`, `zinc_integration_tests` built cleanly.
- `ctest --test-dir ./build-tests -R "^(zinc_daemon_tests|zinc_i18n_cpp_lint|zinc_i18n_ts_fresh)$" --output-on-failure`: all passed (`zinc_daemon_tests`, `zinc_i18n_cpp_lint`, `zinc_i18n_ts_fresh`).
- `./build-tests/zinc_tests` (`286 assertions in 49 test cases`), `./build-tests/zinc_integration_tests` (`11 assertions in 3 test cases`), `QT_QPA_PLATFORM=offscreen ./build-tests/zinc_qml_tests "[qml][sync]"` (`2587 assertions in 220 test cases`), `QT_QPA_PLATFORM=offscreen ./build-tests/zinc_qml_tests "[qml][application][m5]"` (`786 assertions in 23 test cases`): all passed.
- `ctest --test-dir ./build-tests -R "^zinc_qml_tests$"`: `1411 passed | 5 failed | 5 skipped` out of `1421` (`37071 passed | 5 failed` assertions); the 5 failures were pre-existing `test_milestone5_api.cpp:162` calls (`openWorkspaceDirectory` while CTest's outer `ZINC_DB_PATH` is set), which pass `23/23` (`786 assertions`) when run without outer `ZINC_DB_PATH`.
- `systemd-analyze verify install/linux/systemd/zincd@.service`: exited `0` (sandbox noted read-only `/run/systemd/`); live Linux VM boot, dedicated `zinc` service account, and upgrade/backup drills remain for VM verification.
