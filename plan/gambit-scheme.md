# Gambit Scheme for Zinc desktop

Implementation plan. Extend [desktop extensions](desktop-extensions.md) and [Scheme REPL cells](scheme-repl.md) with a bundled Gambit runtime that exposes the full Gambit environment: files, processes, networking, `##` primitives and Gambit's own module system. Biwa stays the contained runtime and the default. Scope the first release to the Linux AppImage, Windows portable and installer packages, and the signed macOS bundle. Mobile clients continue to display the stored code fence.

## Trust model

The two runtimes serve different purposes and the fence or manifest names which one runs.

- **Biwa** (`zinc-repl` fences, manifests without `"runtime"` or with `"biwa"`): contained, unchanged. The allowlist bootstrap, Landlock and resource caps all stay.
- **Gambit** (`zinc-repl-gambit` fences, manifests with `"runtime": "gambit"`): full access. Code runs with the user's privileges, through Gambit's real `eval`, and can read and write files, run shell commands, open network connections and import packages.

Full access never means automatic execution. Opening, syncing or rendering a page runs nothing. The Gambit slash command discloses full access. Run and Ctrl+Return execute any Gambit cell directly with that access, including existing and synced cells. There is no first-use prompt or per-device enablement step. A Gambit extension command runs only with the approval described in phase 5. The init file is local to the device and never synced.

The restricted evaluator from phase 2 is deleted (`src/extensions/gambit/zinc_gambit_runtime.scm`'s reader checks, expander, closure compiler and allowlist, and `CONTAINMENT.md`). It stays in git history. There is no flag to bring it back: a second Gambit mode would double the testing for no user who asked for it.

## 1. Prove the runtime choice

Status: done on Linux; relocation verified on Linux only (AppImage layout, fresh `HOME`, no build tree, git-module install in process with `git` on `PATH`; ctest `zinc_gambit_relocate`). Windows and macOS relocation are not verified. Gambit 4.9.8 is pinned by SHA-256 and built by `cmake/ZincGambit.cmake` with `-DZINC_GAMBIT_HELPER=ON`. The helper `zinc-extension-host-gambit` embeds `libgambit.a` and uses the same framed JSON protocols as Biwa. Measurements, bundle size and redistribution notes are in [RUNTIME_FINDINGS.md](../src/extensions/RUNTIME_FINDINGS.md) and `third_party/gambit/README.md`.

Before replacing the evaluator, use a small embedding harness to stage the helper and its Scheme resources in a relocated Linux AppImage, Windows deployment directory and signed macOS bundle. With the build tree unavailable, a fresh userlib, Git on PATH and no system Gambit or compiler, install a source-only module from a local Git fixture and import it again in a second helper. Record the resource paths, userlib location and result per platform. Prefer embedded installation. If it requires a driver, stage a matching bundled driver and repeat the same test. Resolve a failed platform test or explicitly defer that platform before promising package support there.

## 2. Replace the restricted evaluator with Gambit's `eval`

Status: done. Gambit's real `eval` runs in the interaction environment, the restricted evaluator and `CONTAINMENT.md` are deleted, Landlock is skipped for Gambit only (`--selftest-sandbox` reports `full-access runtime`), and stdio isolation and the memory caps stay. Sessions are owned by `<tabId>|<pageId>` plus block ID; process groups (Unix) end children, a Job Object does on Windows (written, never compiled or run). Startup 10 s, init 120 s and evaluation watchdogs; Gambit cells default to unlimited with a Settings limit (`extensions/gambitTimeoutMs`), commands 10 s. Language differences differ from the list below: see the correction there.

Evaluate cell and extension source with Gambit's `eval` in the interaction environment. Read source with Gambit's reader on a port that tracks positions, so each form and each error carries a source line (see phase 3). Keep the run machinery that already works: each run in a Scheme thread, output captured into a capped buffer, results returned to C++ as string fields, `___setup` called directly so that `GAMBOPT` and command-line `-:` options are never read.

Change the helper's OS restrictions for Gambit only:

- Skip the Landlock ruleset in the Gambit helper. Biwa keeps it.
- Keep the stdout redirection (`HostSandbox` moves the frame channels to private descriptors, fd 1 points at stderr). It protects the protocol, not the user, so `shell-command` and stray output cannot corrupt a frame.
- Keep the Linux address-space cap and Gambit heap limit (`ZINC_EXTENSION_MEMORY_MB`, default 1024) so a runaway allocation ends the session instead of swapping the machine. A setting may raise it later.
### Session lifetime and deadlines

- Own each cell session by its open page instance and block ID. Switching tabs or recreating an editor delegate preserves the helper, pending evaluation, definitions and transcript. Deliver background output to its originating cell. Hidden sessions count toward the existing helper limit.
- Stop ends that cell's session. Deleting its block, closing its page or tab, or navigating away so the page is no longer open ends the affected sessions and cancels pending launches. Closing a window cleans up its pages, and quitting cleans up all sessions. Reopening starts fresh on the next Run.
- Place each helper and its ordinary subprocesses in a dedicated process group on Unix or a kill-on-close Job Object on Windows before user or init code can spawn children. Retain the group or job until cleanup, including after helper crashes and one-shot command completion. On cancellation terminate the group, allow at most one second for graceful exit where supported, then force termination and reap the helper asynchronously. Full-access code can deliberately detach on Unix, so process groups provide ordinary child cleanup, not containment.
- Use separate parent-side watchdogs for helper startup (10 s), init (120 s), and evaluation. Have the helper signal readiness and init completion over the framed protocol. Start the evaluation deadline only on dispatch after init. Gambit cells default to unlimited evaluation, with an optional positive timeout in Settings. Gambit commands default to 10 s and always have a finite deadline. Represent unlimited explicitly in the REPL protocol and disable both the helper deadline and the parent evaluation watchdog in that mode. Preserve Biwa's existing deadlines.
- Stop and closure apply during startup, init and evaluation. On cancellation, timeout or helper loss, discard late replies, finish the invocation once, and report the phase and loss of definitions to any still-open cell. The next Run creates a fresh helper.

Acceptance tests should switch tabs during evaluation and verify output and definitions on return, then close the page while hidden and verify the helper and a long-running child exit. Exercise Stop during init, helper crash with a live child, an unlimited cell, and a command whose successful init takes longer than its evaluation deadline. Use short injected deadlines in tests.

Remove the parity cases that pinned restricted-evaluator behavior and record the new differences: Gambit 4.9.8's top-level `syntax-rules` is NOT hygienic (corrected after implementation), `import` of bundled libraries works, `define-library` evaluates but the library is not importable in the same session, `##` names and file and process procedures are reachable. Error output now comes from Gambit's own exception objects and should read as Gambit reports them, prefixed with the source line.

Tests: run the existing protocol, runtime, REPL and QML suites on both helpers. Add Gambit cases that confirm full access works (write and read a temp file, run `shell-command`, open a TCP connection to a local test server) and that the Biwa helper still denies the same operations.

## 3. Port Zinc behavior and fix error locations

Status: done. `print`, `help`, `string-split` and `string-join` everywhere; `define-command`, `selection`, `replace-selection`, `message` and `command-name` in one-shot runs only. Errors inside commands report the `define-command` line on Gambit and, on Biwa, the innermost named top-level procedure's definition line (else the `define-command` line). The flaky heap-exhaustion test (F2) was reworked.

Expose `define-command`, `selection`, `replace-selection`, `message`, `print` and `help` to Gambit code as ordinary definitions loaded before user code. Keep command bindings out of REPL cells, as today. `(help)` lists Zinc's additions and points to the Gambit manual rather than an allowlist.

Fix the open error-location issue on both runtimes: an error raised inside a command procedure currently reports line 0. On Gambit, use the source positions the reader attaches to code and the location in the exception's continuation. On Biwa, track the line of the form that defined the procedure being run, so a command error reports at least the line of its definition. Add tests for errors at top level, inside a command, inside a nested helper procedure, and after earlier output.

Fix the flaky heap-exhaustion test (finding F2): it once returned a timeout instead of `Heap overflow` while another build was running. Give the test a deadline well beyond the time allocation takes under load, or make it assert on heap exhaustion without racing the deadline. Remove the test if the containment it checks is gone.

## 4. Packages through `init.scm` and the Gambit userlib

Status: done. Init loads at session start (REPL `init` op; one-shot `init` plus `initDone` frame), with the 120 s deadline. Git-module install works in process with `git` on `PATH` and `module-whitelist-add!` (the helper sets Gambit's `module_install_mode` to 1, which `___setup` otherwise leaves uninitialised). Settings › Extensions has a "Gambit Scheme" section (path, Open init file, Show folder, git check, time limit, full-access note).

Use Gambit's standard module system and its ambient user library (`~/.gambit_userlib`, Gambit's `~~userlib`), so packages installed with `gsi -install` on the command line work in Zinc and the other way round.

- **Init file:** `init.scm` in Zinc's config folder (Linux: `~/.config/Zinc/Zinc/init.scm`, because the app sets both organization and application name to Zinc; the macOS and Windows equivalents from `QStandardPaths::AppConfigLocation`), overridable with `ZINC_GAMBIT_INIT`. It is local to the device and never synced. Settings › Extensions shows its path with an "Open init file" button. `ZINC_GAMBIT_NO_INIT=1` skips it (recovery switch).
- **What it holds:** ordinary Gambit code, typically `(import (github.com/user/lib))` lines, module whitelist settings and helper definitions shared by every Gambit cell.
- **When it runs:** at the start of each Gambit session, in the helper, before the cell's first Run (REPL) or before the command (extension). Never at app startup and never because a page opened or synced. Its definitions are visible to the cell.
- **Installing packages:** importing a module that is not yet in the userlib installs it through Gambit's own mechanism (git, into the ambient userlib), within Gambit's whitelist of allowed hosts. The init file can extend the whitelist. `git` must be on `PATH`, and the Settings tab reports when it is not. The first run after adding a package can take a long time, so init gets its own deadline (default 120 s) separate from the cell's.
- **Errors:** A recoverable init exception reports the file path and source line. An interactive cell keeps definitions established before the exception and proceeds with its input. A command returns an init error and exits before evaluating the extension entry source. An init timeout or helper crash ends either invocation under the phase 2 cleanup rules. An unresolved module during cell evaluation reports the module name and leaves the REPL available for correction.
- **Out of scope for now:** native compilation of packages (`.o1` dynamic loading needs exported runtime symbols and, on macOS, unsigned-library entitlements), lockfiles, and reproducing a synced cell's exact package versions on another device.

Tests: an init file that defines a procedure used by a cell; an init error that still lets the cell run but prevents a command entry point from running; a local git repository used as a module source (no network in tests), installed through the same path; a missing module error.

## 5. Approve Gambit extension commands

Status: deferred. No menu dispatches extension commands yet, so there is no dispatch point to put the approval dialog at. Until then nothing runs a Gambit extension command from the UI, and Gambit REPL cells run on Run with no prompt. Build this together with menu invocation.

Implement this at the common command dispatch point once the desktop extensions plan supplies menu invocation and editor-target validation. Capture the originating editor target at invocation. Validate the enabled package and selected command, compute the package digest and retain the exact entry bytes from that snapshot. After the dialog, revalidate the package, enablement and target. A changed package requires fresh approval. Dispatch the retained entry bytes only after authorization, then apply the usual capability and editor-target checks before accepting a result.

Gambit extensions get full access, so ask before a command runs. The first time a Gambit extension's command is invoked, show a dialog naming the extension, its author and folder, and stating that it can access files, run programs and use the network as the user. Choices:

- **Yes:** run this time and ask again next time.
- **No:** do not run.
- **Yes, and don't ask again:** run, and remember the approval.

Remember approvals on this device only (never synced), in `extensions.ini` beside the disabled list, keyed by extension ID and a digest of the package's files, so an updated or replaced package asks again. Approval identifies the installed package. The device’s init file and ambient modules can change independently of that digest. Settings › Extensions shows which Gambit extensions are approved, with a control to revoke each approval. Biwa extensions keep running without a prompt. `ZINC_DISABLE_EXTENSIONS=1` still skips discovery.

Tests: the dialog appears for a Gambit command and not for a Biwa command; No runs nothing; Yes asks again next time; "don't ask again" persists across a restart; changing a file between runs or while the dialog is open brings the prompt back before launch; disabling the package or closing its target during approval cancels dispatch; revoking in Settings brings it back.

## 6. Package and roll out

Status: partly done. The helper and `<bin>/gambit/lib` (about 20 MB, the `.o1` objects are needed) are staged and installed beside `zinc`; resolver `ZINC_GAMBIT_DIR`, then beside the helper, then the build tree (`ZINC_GAMBIT_NO_BUILD_FALLBACK=1` turns that off); `ZINC_PACKAGE_GAMBIT=OFF` opts out. The Linux AppImage is verified. The macOS and Windows scripts are wired but unverified, and clean-machine package checks (startup, Stop, crash, `init.scm`, package import, missing-`git` message) are still to do on macOS and Windows. The bundle is about 20 MB of resources plus the 9.3 MB helper, not 9.3 MB alone.

Build the interpreter and required Scheme resources with the helper in CMake. Install and package `zinc-extension-host-gambit` beside `zinc` (AppImage, Windows portable and installer, macOS bundle signed with the hardened runtime). Exercise each package on a clean machine without Gambit or a compiler: startup, a full-access cell, Stop, crash recovery, `init.scm`, a package import with `git` installed, and the missing-`git` message. Confirm mobile builds omit the runtime.

Ship Gambit as a desktop preview selected by its fence or manifest runtime. Biwa remains the default for `/repl` and for manifests without `"runtime"`. Decide separately whether to make Gambit the default, whether to download the helper on demand instead of bundling its 9.3 MB, and when to add native compilation.

## Docs to update with the implementation

`AGENTS.md` (Gambit helper description, sandbox notes, `init.scm` and the new environment variables), `src/extensions/RUNTIME_FINDINGS.md` (language differences and the trust model), `third_party/gambit/README.md` (startup behavior: `load`, `shell-command` and `##` names are now intentionally reachable), `plan/scheme-repl.md` (Gambit cells have no default deadline). Delete `src/extensions/gambit/CONTAINMENT.md`.
