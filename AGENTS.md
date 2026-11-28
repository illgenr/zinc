# AGENTS.md

This repository uses CMake + Ninja for native builds and CMake (Android toolchain) for Android builds (Qt 6.10.1).

## Prerequisites

### Common
- Nuspell 5.1.6 and the English (US) dictionary are vendored; no system Nuspell executable is required. Dictionary resources are embedded in the app.
- Desktop builds require ICU 60+ development libraries (`libicu-dev` on Debian; `brew install icu4c` on macOS; an ICU build matching the Qt compiler/architecture on Windows). Set `ICU_ROOT` when CMake cannot find it, e.g. `-DICU_ROOT=/path/to/icu`. Mobile builds do not require ICU for spellcheck.
- Desktop distribution packages must include the ICU runtime libraries used by the build. Linux AppImage deployment tools collect these linked dependencies; Windows portable/installer packages need the corresponding ICU DLLs copied beside `zinc.exe`, and macOS bundles need ICU libraries deployed with their install names updated.
- CMake
- Ninja
- Qt 6.10.1 installed under `~/Qt/6.10.1/`
- Git (if contributing)
- PowerShell (used to generate the Windows `.ico` from `src/assets/icon.png` at build time)
- ImageMagick (`magick`) for regenerating Android launcher icons

### Android
- Android SDK installed at: `~/Android/Sdk`
- Android NDK installed at: `~/Android/Sdk/ndk/28.2.13676358`
- `adb` on PATH (usually via Android SDK platform-tools)
- Qt Android kit installed at: `~/Qt/6.10.1/android_arm64_v8a`
- Qt host tools installed at: `~/Qt/6.10.1/gcc_64`
- Android OpenSSL 3 libraries installed under `~/Android/Sdk/android_openssl/ssl_3/<ABI>/` for HTTPS support (`libcrypto_3.so`, `libssl_3.so`)

## Repository Layout Conventions

- Native debug build output: `./build/build-debug/`
- Native debug release output: `./build/build-release/`
- Native test build output: `./build-tests/`
- Android build directory: `./build-android/` (debug)
- Android release (AAB) build directory: `./build-android-release/`
- Android Gradle output APK (expected): `./android-build/build/outputs/apk/debug/android-build-debug.apk`

If your tree differs, update the commands below to match the repo.

---

## Native (Linux) Debug Build (Qt Desktop)

### Configure
```bash
cmake -S . -B ./build/build-debug -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_PREFIX_PATH=~/Qt/6.10.1/gcc_64/lib/cmake -DZINC_BUILD_TESTS=OFF
```

Build
ninja -C ./build/build-debug

Run
`./build/build-debug/bin/zinc`

Test
The default `./build/build-debug/` configure uses `-DZINC_BUILD_TESTS=OFF`, so tests are built in a separate build dir:

```bash
cmake -S . -B ./build-tests -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_PREFIX_PATH=~/Qt/6.10.1/gcc_64/lib/cmake -DZINC_BUILD_TESTS=ON
ninja -C ./build-tests zinc_qml_tests
ctest --test-dir ./build-tests -R zinc_qml_tests --output-on-failure
```

## Translations

UI strings use Qt Linguist (`qsTr()` in QML, `tr()` in C++). Source files live in `i18n/zinc_<lang>.ts`; `i18n/zinc_en.ts` holds English plural forms only. The `.qm` files are built automatically and embedded under `:/i18n` (in `zinc_ui`, so the app and the tests share them). The language setting is stored in `QSettings` key `General/uiLanguage` (`system` or a code) and applied by `src/ui/LocaleManager.cpp`. Plan and status: `docs/localization-spec.md`.

Refresh the `.ts` files after adding or changing strings (any configured build dir works):
```bash
ninja -C ./build/build-debug update_translations
```

Check that the `.ts` files are up to date (ctest `zinc_i18n_ts_fresh`; runs lupdate on temporary copies, never edits `i18n/`):
```bash
ctest --test-dir ./build-tests -R zinc_i18n_ts_fresh --output-on-failure
```

Pseudo-locale for finding untranslated strings and truncated layouts (development only; adds "Pseudo (en-XA)" to the Language setting; needs `perl`):
```bash
cmake -S . -B ./build/build-pseudo -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_PREFIX_PATH=~/Qt/6.10.1/gcc_64/lib/cmake -DZINC_BUILD_TESTS=OFF -DZINC_PSEUDO_LOCALE=ON
ninja -C ./build/build-pseudo
```

Qt's own `qtbase`/`qtdeclarative` translations for each language are embedded under `:/i18n/qt` at build time, so packages need no Qt `translations/` folder.

Build the `.qm` files only:
```bash
ninja -C ./build/build-debug release_translations
```

Untranslated-string lint (needs `bash` and `perl`; registered as ctest `zinc_i18n_lint`, with `zinc_i18n_lint_selftest` for the script itself):
```bash
scripts/check_untranslated_qml.sh            # fails if any QML file has more or fewer bare literals than scripts/i18n_untranslated_baseline.txt allows
scripts/check_untranslated_qml.sh --report   # list every finding as path:line: "literal"
scripts/check_untranslated_qml.sh --update-baseline   # after wrapping strings; commit the shrunken baseline
```
Mark a deliberate literal (product name, test-only text) with `// i18n-ignore` on its line.

C++ lint for user-facing messages in `src/ui` and `src/network` (ctest `zinc_i18n_cpp_lint`, with `zinc_i18n_cpp_lint_selftest`; no baseline, any finding fails):
```bash
scripts/check_untranslated_cpp.sh            # fails on a sentence-like literal outside tr()
scripts/check_untranslated_cpp.sh --report   # list every finding as path:line: "literal"
```
Stored data, protocol text and file names stay English: mark them `// i18n-ignore: <reason>`.

To add a language: add its code to `I18N_TRANSLATED_LANGUAGES` in `CMakeLists.txt`, run `update_translations`, translate the new `.ts`, and add its native name in `LocaleManager.cpp` (`nativeLanguageName`). Then add the platform metadata: `Comment[<lang>]`/`GenericName[<lang>]` in `install/linux/zinc.desktop.in` and `xml:lang` entries in `install/linux/zinc.metainfo.xml.in`, the code in `android/res/xml/locales_config.xml`, and `install/apple/<lang>.lproj/InfoPlist.strings`. Optional: default pages in `src/assets/default_pages/<lang>/My_Notebook/` and the template variable reference in `src/assets/default_pages/<lang>/Templates/`, with the English file names (list them in `ZINC_DEFAULT_PAGE_FILES`). The reference page (`default-template-variables`, in the `Templates` notebook) is built in: read-only, never synced, and refreshed from these files at startup, so keep it listing every macro in `src/ui/TemplateMacros.cpp` (a test checks this). Checks (any host):
```bash
ninja -C ./build/build-debug zinc_android_locales_check zinc_apple_localizations_check
cmake --build ./build/build-release --target zinc_linux_metadata_check
```

## Desktop extensions (preview)

Plan: `plan/desktop-extensions.md`; engine findings and measurements: `src/extensions/RUNTIME_FINDINGS.md`. Extension commands run in `zinc-extension-host`, a helper process started per command (`src/extensions/`): the app sends one length-prefixed JSON request on its stdin and reads one response on its stdout (`ExtensionProtocol.hpp`). The helper evaluates `main.scm` with the vendored BiwaScheme core (`third_party/biwascheme/`, regenerate only with `scripts/vendor_biwascheme.sh`) in a fresh `QJSEngine`, after `src/extensions/runtime/zinc_scheme_bootstrap.js` removes every procedure not on its allowlist. The app never links the Scheme runtime. Menus run extension commands (below).
- `ZINC_EXTENSIONS` (default ON on desktop, always OFF on Android and iOS) adds Settings › Extensions (🧩, the last tab) and builds and installs the helper beside `zinc` (`zinc.app/Contents/MacOS` on macOS). With it OFF the tab is left out. Test builds (`-DZINC_BUILD_TESTS=ON`) build the helper either way. A build dir configured before the default changed keeps `ZINC_EXTENSIONS=OFF` in its cache: pass `-DZINC_EXTENSIONS=ON` once.
- Installed packages are folders (each with `manifest.json` and its entry `.scm`) in `<AppLocalDataLocation>/extensions/` (Linux: `~/.local/share/Zinc/Zinc/extensions/`), or `ZINC_EXTENSIONS_DIR`. `src/ui/ExtensionRegistry.cpp` (QML singleton `ExtensionRegistry`) lists them from their manifests via `src/extensions/ExtensionScan.cpp`, never running their code; links, missing or oversized files and repeated IDs are listed with their problem. Settings › Extensions switches a package off; the off list is `extensions/disabled` in `extensions.ini` in that folder, on this device only (it never syncs). Packages are on until switched off. `ZINC_DISABLE_EXTENSIONS=1` skips discovery (recovery switch).
- Running commands from menus (plan phases 2 and 3): the Zinc menu (Z button) and the right-click menus of the Markdown editor and the block editor carry an "Extensions" submenu (`qml/components/ExtensionsMenu.qml`, one shared component; present only when `ExtensionRegistry.available`) listing every command of every enabled, valid package grouped by package name, a disabled "No extension commands" item when empty, and "Manage Extensions…" (opens Settings › Extensions). It is built from `ExtensionRegistry.commandGroups` (metadata only, never runs code) and follows `extensionsChanged`. Choosing a command calls the editor's `runExtensionCommand(packageId, commandId, target)` (`MarkdownEditor.qml`, `BlockEditor.qml`; Main's `runExtensionMenuCommand` uses the target captured in the Zinc menu's `onAboutToShow`, a context menu uses the one captured when it opened). The target (`captureExtensionTarget()`) is `{pageId, anchorId (block ID), text, start, end, editable, generation}`: the selection of the Markdown editor, or of the current block (cross-block selections are not sent). `src/ui/ExtensionCommandController.{hpp,cpp}` (QML type `ExtensionCommandController`, one per editor, `registry:` property) is the one place that looks the command up (`ExtensionRegistry::commandSpec`, enabled and valid only), reads its entry, builds the request with only the inputs its capabilities allow (`buildCommandRequest`), and runs it through `ExtensionHostClient` on the package's runtime helper (Biwa 5 s deadline, Gambit 10 s plus `init.scm`); other entry points (toolbar buttons, panels) should call `run()` too. The pure logic is in `src/extensions/CommandRun.{hpp,cpp}` (`CommandSpec`, `CommandTarget`/`LiveTarget`, `checkTarget` staleness, `decideOutcome`). API: `run(packageId, commandId, target)`, `cancelAll()`, `verifyTarget(captured, live)` (empty string when fresh, else a reason id), `rejectReplace(command, reason)`, `replaceRange(textDocument, start, end, expected, text)`, properties `available`, `busy`, `busyTitle`; signals `notice({kind: message|error|stale|info, text, packageId, commandId})` and `replaceReady(target, text, command)`. `ExtensionCommandNotice.qml` (one per editor) shows the busy line with Cancel, then the plain-text message or error, and for a stale result a "Run again" button. Results: `message` is shown as plain text; `replaceSelection` is applied only for commands with `selection.replace`, a writable page (not read-only, not a file page) and a target that is not stale (same page, editor content generation, block and selected text at the captured range; a caret must not have moved), in the editor's own edit path (one undo step, normal dirty/autosave; never `DataStore` by page ID); anything else (timeout, crash, `scheme-error`, malformed or unauthorized result) is a plain-text error with no effect. One run per editor at a time; disabling or removing a package, changing the editor's page, or destroying the editor cancels the run and drops its result. Not yet: a preview/approval step, cross-block selections, dirty-competing-window checks. Tests: `zinc_extension_tests "[command-run]"` (pure helpers, reference packages) and `QT_QPA_PLATFORM=offscreen scripts/run_capped.sh ./build-tests/zinc_qml_tests "[extension-commands]"` (registry, controller, menus, Markdown and block editors; `[controller]`, `[menu]`, `[markdown]`, `[block]` subsets).
- Packaging: `scripts/build_appimage.sh` (all three backends), `scripts/build_macos_release.sh` (`macdeployqt -executable=` for the helper, which the bundle signing loop signs with the hardened runtime and `verify_final_bundle` checks) and the Windows scripts (`Invoke-ZincWindowsBuild` runs `windeployqt` on `zinc.exe` and `zinc-extension-host.exe`; the installer payload and portable zip require both) build with `-DZINC_EXTENSIONS=ON` and fail when the helper is missing. Manual Windows deploy: `windeployqt ... .\build\build-release\bin\zinc.exe .\build\build-release\bin\zinc-extension-host.exe`.
- Helper OS hardening (`src/extensions/HostSandbox.*`): the helper moves its frame channels to private duplicates of stdin/stdout and points fd 0 at the null device and fd 1 at stderr, so runtime or stray console output cannot corrupt a frame. On Linux it then applies a Landlock ruleset with no allow rules (all filesystem access, TCP bind/connect and, on newer kernels, abstract UNIX sockets and signals denied) after reading the request (one-shot) or starting the REPL; kernels without Landlock continue unrestricted (`ZINC_EXTENSION_HOST_STATS=1` prints the outcome). `ZINC_EXTENSION_NO_SANDBOX=1` turns the Landlock step off for debugging. macOS and Windows have no OS sandbox yet. Test-only helper flags: `--selftest-sandbox`, `--selftest-stray-stdout`; tests in `tests/extensions/test_host_sandbox.cpp` (`"[sandbox]"`).
- Runtime: `manifest.json` takes an optional `"runtime"` (`"biwa"`, the default when absent, or `"gambit"`; anything else is an `unsupported-runtime` issue), exposed as `runtime` in `ExtensionRegistry` entries (`src/extensions/ExtensionRuntime.*`).
- Overrides: `ZINC_EXTENSION_HOST` (Biwa helper path), `ZINC_EXTENSION_HOST_GAMBIT` (Gambit helper path), `ZINC_EXTENSIONS_DIR` (packages folder), `ZINC_EXTENSION_MEMORY_MB` (Linux address-space cap, default 1024; the Gambit helper also limits its heap to half of it, so exhaustion is a `Heap overflow` scheme-error and a REPL session ends), `ZINC_EXTENSION_HOST_STATS=1` (helper prints timings to stderr).
- Scheme REPL cells (plan: `plan/scheme-repl.md`): `/repl` in the block editor turns a block into a code block with the reserved language `zinc-repl` (stored and synced as a ```` ```zinc-repl ```` fence, so older clients and other builds keep it as an ordinary code block). Where the helper is present, `qml/components/blocks/ReplBlock.qml` shows it with Run/Stop (Ctrl+Return runs) and an output pane placed Beside (the default; resizable split), Below or in a Pop Out window. Each cell runs in its own `zinc-extension-host --repl` process (`src/extensions/SchemeReplSession.*`, wire format in `ReplProtocol.hpp`), started on the first Run and kept alive so definitions persist; the Biwa helper keeps the one-shot sandbox and allowlist but has no command library (the Gambit helper is different, see below). It adds `(help)` (overview and the allowed names, grouped as in `ZINC_CORE_GROUPS` in the bootstrap) and `(help 'name)`; `print` (display each argument, then a newline) replaces the core's console-only one in both REPL and extension runs. `src/ui/SchemeReplController.cpp` (QML type `SchemeReplController`, one per `BlockEditor`) allows one evaluation per cell and 4 helpers per process. Sessions and transcripts live in a process-wide store keyed by owner key `<tabId>|<pageId>` plus block ID, so they survive an editor rebuild or tab switch (background output still reaches its cell); they are released when the cell is deleted, its tab closes, the page is navigated away from, its window closes, or the app quits. A Biwa timeout (10 s), Stop or crash ends the session and the transcript says definitions were lost. Opening or syncing a page never runs anything. `zinc-repl` always means Biwa; `/repl` with "Scheme REPL (Gambit)" (shown only when `zinc-extension-host-gambit` is beside `zinc`) makes a `zinc-repl-gambit` cell that runs on the Gambit helper (labelled "Gambit"; older clients show it as an ordinary code block; mapping in `src/extensions/ExtensionRuntime.hpp`).
- Gambit helper (`plan/gambit-scheme.md`; preview, full access): the Gambit runtime is NOT contained, by design. Code in `zinc-repl-gambit` cells and in `"runtime": "gambit"` extensions runs with the user's privileges through Gambit's real `eval` in the interaction environment, so it can read and write files, `shell-command`, open TCP connections, use `##` names, `load` and `import` (bundled libraries such as `(srfi 1)` and `(scheme base)`; hosted modules install into `~/.gambit_userlib` with `git` on `PATH`, after `module-whitelist-add!`). Opening, syncing or rendering a page still runs nothing; Run executes any Gambit cell directly, with no per-cell prompt. The restricted evaluator and `CONTAINMENT.md` are gone. Biwa remains the contained default (allowlist, Landlock, caps). In the Gambit helper only the Landlock step is skipped (`--selftest-sandbox` reports `full-access runtime`); stdio isolation (frames on private descriptors, fd 1 to stderr) and the address-space cap and Gambit heap limit (`ZINC_EXTENSION_MEMORY_MB`) stay. Zinc adds `print`, `help`, `string-split` and `string-join` everywhere, and `define-command`, `selection`, `replace-selection`, `message` and `command-name` in one-shot extension runs only. Language differences from Biwa (not hygienic top-level `syntax-rules` in 4.9.8, `define-library` evaluates but is not importable in the same session, Gambit's own error text with the form's line; errors inside a command report the `define-command` line) are in `src/extensions/RUNTIME_FINDINGS.md`. See the header of `src/extensions/gambit/zinc_gambit_runtime.scm`.
  - Using the Gambit REPL: any desktop build includes it (`ZINC_GAMBIT_HELPER` and `ZINC_EXTENSIONS` default ON; a build dir configured before the default changed keeps `OFF` in its cache, so pass `-DZINC_GAMBIT_HELPER=ON -DZINC_EXTENSIONS=ON` once). The first build downloads and builds Gambit (about 3 minutes; offline: `-DZINC_GAMBIT_SOURCE_TARBALL=...`), and `ninja -C ./build/build-debug` builds `appzinc`, `zinc-extension-host-gambit` and stages `<bin>/gambit/lib` beside `zinc`. Run `./build/build-debug/bin/zinc`, type `/repl` in a block and pick "Scheme REPL (Gambit)" (the item appears only when the helper is beside `zinc`). Run or Ctrl+Return evaluates; Stop ends the session.
  - Gambit sessions: one helper process per cell, in its own process group (Unix `setpgid`; teardown SIGTERMs the group, then SIGKILLs after 1 s, reaping asynchronously) or, on Windows, a kill-on-close Job Object (`src/extensions/ProcessGroup.*`; written but never compiled or run on Windows), so `shell-command` children die with the session. The helper sends a `ready` frame first (REPL mode then takes an `init` op; one-shot requests with `"init"` get an `initDone` frame; `timeoutMs` 0 means unlimited; codes `init-error` and `unsupported`, see `ReplProtocol.hpp` and `ExtensionProtocol.hpp`). Parent-side watchdogs: startup 10 s, init 120 s, evaluation. Gambit cells default to no evaluation deadline; Settings › Extensions › Gambit Scheme sets one (`QSettings` key `extensions/gambitTimeoutMs`, 0 = unlimited). Gambit extension commands always have a 10 s deadline. A loss (timeout, Stop, crash) reports the phase it happened in and that definitions were lost.
  - `init.scm`: loaded by every Gambit session before the cell's first Run (or before a command), never at app startup. Path: `init.scm` in `QStandardPaths::AppConfigLocation` (Linux `~/.config/Zinc/Zinc/init.scm`), overridden by `ZINC_GAMBIT_INIT`; `ZINC_GAMBIT_NO_INIT=1` skips it (recovery). Device-local, never synced; a missing file is fine. An error in it reports the path and line, a cell keeps what was defined before the error and runs, a command stops with `init-error`. Settings › Extensions › Gambit Scheme (`ExtensionRegistry`, `src/extensions/GambitInit.*`) shows the path, "Open init file" and "Show folder", whether `git` is on `PATH`, the time limit and a full-access note.
- Declarative UI (plan: "Declarative UI" in `plan/desktop-extensions.md`): extensions contribute UI only as data that Zinc validates and draws itself (plain text, Zinc's own components and theme); no extension code becomes QML or JavaScript, and opening or syncing a page never runs extension code. Rendered in `qml/components/Extension{Toolbar,StatusBar,Panel,Dialog,ContextItems}.qml`, wired in `Main.qml` and both editors; state in `ExtensionRegistry`, glue in `ExtensionCommandController`.
  - Manifest `"contributes"` (all optional, metadata only, enabled and valid packages): `toolbar: [{command, icon?, tooltip?}]` (max 8), `contextMenu: [{command, when?: "selection"|"always"}]` (max 8, top level of the editor context menus), `statusBar: [{id, text, command?}]` (max 4, `text` is the initial text), `panels: [{id, title, icon?}]` (max 4; open from Zinc > Extensions, one side pane at a time). `icon` is a short glyph or a fixed name (`knownIconNames()` in `ExtensionManifest.hpp`: extension, run, edit, list, table, search, info, star, tag, code, settings, check, sort, calc), never a path or URL. `command` must be a command of the same package that declares the matching capability. Invalid contributions make the package invalid (nothing contributes).
  - UI capabilities, declared per command: `ui.toolbar`, `ui.contextMenu`, `ui.statusBar`, `ui.panel`, `ui.dialog` (the last three also gate the result kinds). Status items and panels need at least one command declaring `ui.statusBar` / `ui.panel`.
  - Result kinds (`UiSchema.*`, `ExtensionProtocol.*`; strict, zero effect on any violation): `showDialog {title, elements:[text|input|choice|checkbox], buttons:[{id,label}]}`, `updatePanel {panel, content:[heading|text|list|table|code|button]}`, `setStatus {item, text}`, `effects {effects:[...]}` (up to 8 results applied all or nothing; no dialog inside). Limits are `limits::kMax*` in `ExtensionProtocol.hpp`. A dialog button reruns the same command with `input.dialog = {button, values}`; the result may be `replaceSelection` on the original captured target (staleness checks apply). Panel and status state is in memory only (never synced or saved), cleared when the package is disabled.
  - Scheme names, both runtimes: `(show-dialog title element ...)`, `(update-panel 'panel element ...)`, `(set-status 'item "text")`, `(effects result ...)`; elements `(ui-text s) (ui-heading s) (ui-code s) (ui-list '("a")) (ui-table '("col") '(("cell"))) (ui-button "Label" 'command) (ui-input 'id "Label" [default]) (ui-textarea 'id "Label" [default]) (ui-choice 'id "Label" '("a" "b") [default]) (ui-checkbox 'id "Label" [#t]) (ui-submit "Label" 'id)`; answers `(dialog-button)`, `(dialog-input)` (alist), `(dialog-value 'id)`. Element arguments may be given one by one or as lists. Reference package: `tests/extensions/fixtures/packages/ui-demo`. Details: `src/extensions/RUNTIME_FINDINGS.md`.
  - Tests: `scripts/run_capped.sh ./build-tests/zinc_extension_tests "[contributes],[ui-results],[ui]"` and `QT_QPA_PLATFORM=offscreen scripts/run_capped.sh ./build-tests/zinc_qml_tests "[extension-ui]"`.
- Tests (reference extensions and protocol fixtures in `tests/extensions/fixtures/`):
  ```bash
  ninja -C ./build-tests zinc_extension_tests zinc_qml_tests
  scripts/run_capped.sh ctest --test-dir ./build-tests -R zinc_extension_tests --output-on-failure
  QT_QPA_PLATFORM=offscreen scripts/run_capped.sh ./build-tests/zinc_qml_tests -# "[#test_extensions_settings_qml]"
  scripts/run_capped.sh ./build-tests/zinc_extension_tests "[repl]"
  scripts/run_capped.sh ./build-tests/zinc_extension_tests "[parity]"   # same cases on Biwa and, in a Gambit build (the default), Gambit
  scripts/run_capped.sh ./build-tests/zinc_extension_tests "[gambit]"   # Gambit-only tests (full access, init, lifecycle, control frames); built unless -DZINC_GAMBIT_HELPER=OFF
  scripts/run_capped.sh ./build-tests/zinc_extension_tests "[relocate]"   # also ctest zinc_gambit_relocate
  scripts/run_capped.sh ./build-tests/zinc_extension_tests "[session]"    # session lifecycle, watchdog and process-group tests (Biwa and Gambit)
  QT_QPA_PLATFORM=offscreen scripts/run_capped.sh ./build-tests/zinc_qml_tests "[gambit-settings]"   # Settings › Extensions › Gambit Scheme
  QT_QPA_PLATFORM=offscreen scripts/run_capped.sh ./build-tests/zinc_qml_tests -# "[#test_scheme_repl_qml]"
  ```
  The `[repl][layout]` QML test opens the Pop Out window; run it once without `QT_QPA_PLATFORM=offscreen` on a desktop session to exercise a real window.

- Gambit runtime build (plan: `plan/gambit-scheme.md`, notes: `third_party/gambit/README.md`): `ZINC_GAMBIT_HELPER` (default ON on desktop, always OFF on Android and iOS; Biwa stays the default `/repl` runtime; `-DZINC_GAMBIT_HELPER=OFF` skips Gambit and its download) downloads Gambit 4.9.8 (SHA-256 pinned), builds `libgambit.a` and the host-only `gsc` into `<build dir>/gambit/` (about 3 minutes, in-tree under the build dir; Gambit is not needed on the system), and exposes the `zinc_gambit` CMake target plus `cmake/ZincGambit.cmake`'s `zinc_gambit_add_scheme()`. Offline: `-DZINC_GAMBIT_SOURCE_TARBALL=/path/to/gambit-v4_9_8.tgz`. Smoke test (embeds the interpreter, evaluates Scheme from C++; needs `-DZINC_BUILD_TESTS=ON` too):
  ```bash
  cmake -S . -B ./build/build-gambit -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=~/Qt/6.10.1/gcc_64/lib/cmake -DZINC_BUILD_TESTS=ON -DZINC_GAMBIT_HELPER=ON
  ninja -C ./build/build-gambit zinc_gambit_embed_smoke
  scripts/run_capped.sh ctest --test-dir ./build/build-gambit -R zinc_gambit_embed_smoke --output-on-failure
  ```
- Gambit packaging and relocation (`third_party/gambit/README.md`, "Run-time resources and relocation"): `import` loads Gambit's `lib/` (module sources plus the precompiled `*.o1` objects Gambit 4.9.8 needs; about 20 MB, no `*.c`/`*.js`/`*.a`). `cmake/ZincGambitStage.cmake` (target `zinc_gambit_resources`) stages it at build time into `<bin>/gambit/lib` (macOS `zinc.app/Contents/Resources/gambit/lib`), and `cmake --install` puts `zinc-extension-host-gambit` and `gambit/` beside `zinc` (`ZINC_GAMBIT_HELPER=ON` with `ZINC_EXTENSIONS`; never on Android or iOS, where the option is forced OFF). The helper's library directory (`src/extensions/GambitDir.hpp`) is `ZINC_GAMBIT_DIR`, else `<helper dir>/gambit` (macOS `../Resources/gambit`), else the build tree's install dir; `ZINC_GAMBIT_NO_BUILD_FALLBACK=1` turns the last off (relocation tests); without a found folder `import` fails and the session survives. `~~userlib` stays `~/.gambit_userlib`; whitelisted hosted modules install there with `git` on `PATH`. Packaging scripts (`build_appimage.sh`, `build_macos_release.sh`, `Invoke-ZincWindowsBuild` and the installer payload check) build with `-DZINC_GAMBIT_HELPER=ON` and fail when the helper or `gambit/lib` is missing; `ZINC_PACKAGE_GAMBIT=OFF` leaves it out. The AppImage is verified on Linux; the macOS and Windows script wiring is unverified, as is a clean-machine package check on both. macOS signs the helper and every `*.o1` with the hardened runtime and `verify_final_bundle` checks them; Windows has no Gambit build verified yet (MinGW/MSYS2). Tests: `zinc_extension_tests "[gambit-dir]"` (resolver) and ctest `zinc_gambit_relocate` (`"[relocate]"`: copies the helper and `gambit/` to a temp folder with the build tree hidden and a fresh `HOME`, imports `(srfi 1)`, and installs and re-imports a module from a local bare git repository).
- Benchmark Biwa vs Gambit (cold and REPL timings, peak RSS, results checked; table in `src/extensions/RUNTIME_FINDINGS.md`): `scripts/run_capped.sh python3 -I scripts/bench_extension_hosts.py --host build/build-gambit/bin/zinc-extension-host --host build/build-gambit/bin/zinc-extension-host-gambit` (about 5 minutes; Biwa's slow workloads run to their timeouts).

## Linux AppImage

Prerequisites:
- `appimage-builder` on `PATH`, or `/home/raleigh/Applications/appimage-builder-x86_64.AppImage`
- `linuxdeploy` and `linuxdeploy-plugin-qt` on `PATH`, or `linuxdeployqt` on `PATH`
- `desktop-file-validate`
- `appstreamcli`

Build:
```bash
bash scripts/build_appimage.sh
```

Output:
- AppDir staging area: `./build/AppDir/`
- AppImage output directory: `./build/appimage/`

Notes:
- Backend selection defaults to: `appimage-builder`, then `linuxdeploy`, then `linuxdeployqt`
- The script configures a fresh release build in `./build/build-release/`.
- Override backend with `APPIMAGE_BACKEND=appimage-builder`, `APPIMAGE_BACKEND=linuxdeploy`, or `APPIMAGE_BACKEND=linuxdeployqt`
- Override Qt with `CMAKE_PREFIX_PATH=/path/to/Qt/.../lib/cmake bash scripts/build_appimage.sh`
- Override Qt root copied into the AppDir for `appimage-builder` with `QT_ROOT=/path/to/Qt/...`
- Override tool paths with `APPIMAGE_BUILDER=...`, `LINUXDEPLOY=...`, `LINUXDEPLOY_PLUGIN_QT=...`, or `LINUXDEPLOYQT=...`
- `appimage-builder` may download AppRun runtime helper assets on its first run, so network access may be required
- Validate Linux desktop metadata only:
  - `cmake -S . -B ./build/build-release -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=~/Qt/6.10.1/gcc_64/lib/cmake -DZINC_BUILD_TESTS=OFF`
  - `cmake --build ./build/build-release --target zinc_linux_metadata_check`

## Native (Windows) Debug Build (Qt Desktop)
cmd.exe:
set PATH=%PATH%;C:\Qt\Tools\mingw1310_64\bin

PowerShell:
$env:Path = "C:\\Qt\\Tools\\mingw1310_64\\bin;" + $env:Path

### One-time setup
- Initialize the cmark-gfm submodule: `git submodule update --init third_party/cmark-gfm`
- Nuspell uses ICU's C++ API, so ICU must be built with the same MinGW (prebuilt MSVC ICU will not link). From Git Bash, in an ICU 77 source tree's build dir:
  ```bash
  export PATH="/c/Qt/Tools/mingw1310_64/bin:$PATH"
  PYTHON= CC=gcc CXX=g++ ../icu/source/configure --host=x86_64-w64-mingw32 --build=x86_64-w64-mingw32 --prefix=/c/code/icu-mingw64 --enable-shared --disable-static --disable-tests --disable-samples --disable-extras --disable-icuio --disable-layoutex
  mingw32-make SHELL=C:/PROGRA~1/Git/usr/bin/sh.exe -j8 && mingw32-make SHELL=C:/PROGRA~1/Git/usr/bin/sh.exe install
  ```
  (`SHELL` must be a path without spaces.) Any drive works for `--prefix` (e.g. `/f/code/icu-mingw64`). The build copies the matching `icuuc<N>.dll` and `icudt<N>.dll` from `<ICU_ROOT>/bin` beside `zinc.exe`.

### Toolchain auto-detection
- CMake (MinGW, no `ICU_ROOT` given or set in the environment) finds a MinGW ICU at `<drive>:/code/icu-mingw64` or `<drive>:/icu-mingw64` on any drive, after any prefixes listed in `-DZINC_ICU_SEARCH_PATHS=...`. An MSVC ICU build (no `lib/libicuuc.dll.a`) is skipped. `-DICU_ROOT=...` still overrides it. Logic: `cmake/ZincFindMingwIcu.cmake`.
- `scripts/windows_toolchain.ps1` (used by the build scripts) finds the newest `<drive>:\Qt\6.*\mingw_64` kit, the newest `<QtRoot>\Tools\mingw*_64`, Qt's bundled CMake and Ninja (`<QtRoot>\Tools\CMake_64`, `<QtRoot>\Tools\Ninja`; an older `cmake` on PATH may predate `-S`/`-B`), the MinGW ICU above, and the newest Installer Framework.
- Self-tests: ctest `zinc_find_mingw_icu_selftest` (`cmake -P tests/cmake/test_find_mingw_icu.cmake`, any host) and `zinc_windows_toolchain_selftest` (`powershell -ExecutionPolicy Bypass -File tests/scripts/test_windows_toolchain.ps1`).

### Scripted build
`powershell -ExecutionPolicy Bypass -File scripts/build_windows_debug.ps1` configures, builds and deploys `./build/build-debug/bin/zinc.exe` with the detected toolchain (optional `-Run`, `-QtDir`, `-MingwDir`, `-IcuRoot`, `-BuildDir`).

### Configure (manual)
Adjust the Qt version and paths to your install; use Qt's `C:\Qt\Tools\CMake_64\bin\cmake.exe` if the `cmake` on PATH is older than 3.16.
```bash
cmake -S . -B ./build/build-debug -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_PREFIX_PATH=C:\Qt\6.10.1\mingw_64\bin -DQt6_DIR=C:/Qt/6.10.1/mingw_64/lib/cmake/Qt6 -DZINC_BUILD_TESTS=OFF "-DQT_QMAKE_EXECUTABLE:FILEPATH=C:/Qt/6.10.1/mingw_64/bin/qmake.exe" "-DCMAKE_C_COMPILER:FILEPATH=C:/Qt/Tools/mingw1310_64/bin/gcc.exe" "-DCMAKE_CXX_COMPILER:FILEPATH=C:/Qt/Tools/mingw1310_64/bin/g++.exe"
```

Build note:
- The Windows executable icon is generated from `src/assets/icon.png` into a build-local `.ico` and embedded into `zinc.exe` automatically during the build.

Build
```bash
ninja -C ./build/build-debug
"C:\Qt\6.10.1\mingw_64\bin\windeployqt.exe" --qmldir=.\qml .\build\build-debug\bin\zinc.exe

Run
.\build\build-debug\bin\zinc.exe


Memory cap for test runs:

- Run test binaries and `ctest` through `scripts/run_capped.sh`, which kills the run (exit 137) if it goes over `ZINC_MEM_MAX` (default `4G`) instead of letting a leak push the machine into swap. On Linux it uses a systemd user scope (cgroup `MemoryMax`, swap disabled) that covers child processes; elsewhere it falls back to `ulimit -v`.
  - `QT_QPA_PLATFORM=offscreen scripts/run_capped.sh ./build-tests/zinc_qml_tests -# "[#test_page_tree_model]"`
  - `QT_QPA_PLATFORM=offscreen scripts/run_capped.sh ctest --test-dir ./build-tests -R zinc_qml_tests --output-on-failure`

Network ports in tests:

- Each `zinc_qml_tests` run picks a free UDP port for peer discovery (`ZINC_DISCOVERY_PORT`) and listens for sync on an ephemeral TCP port (`ZINC_SYNC_PORT=0`), so a running Zinc or another test run in the background neither blocks it nor hears its traffic. Child test processes inherit the parent's ports. Set either variable yourself to override.
- Outside tests the defaults are UDP 47777 (discovery; every device must use the same port) and TCP 47888 (sync, falling back to an ephemeral port when taken), in `src/network/network_ports.hpp`. Tests: `zinc_qml_tests "[network-ports]"`.

Headless / CI note:

- If there is no display server available, run QML tests with `QT_QPA_PLATFORM=offscreen`, e.g.
  - `QT_QPA_PLATFORM=offscreen ctest --test-dir ./build-tests -R zinc_qml_tests --output-on-failure`

Notes

If CMake cache gets into a bad state, delete ./build/build-debug/ and re-configure.

If Qt is not found, verify CMAKE_PREFIX_PATH points to the Qt Desktop kit CMake directory.

To verify the Windows icon wiring without a full Qt build:

```bash
cmake -S . -B ./build/build-debug -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_PREFIX_PATH=C:\Qt\6.10.1\mingw_64\bin -DQt6_DIR=C:/Qt/6.10.1/mingw_64/lib/cmake/Qt6 -DZINC_BUILD_TESTS=OFF "-DQT_QMAKE_EXECUTABLE:FILEPATH=C:/Qt/6.10.1/mingw_64/bin/qmake.exe" "-DCMAKE_C_COMPILER:FILEPATH=C:/Qt/Tools/mingw1310_64/bin/gcc.exe" "-DCMAKE_CXX_COMPILER:FILEPATH=C:/Qt/Tools/mingw1310_64/bin/g++.exe"
ninja -C ./build/build-debug zinc_windows_icon_check
```

Android Debug Build (arm64-v8a)

From repo root:

Configure (in build-android/)
```bash
cd build-android

cmake \
  -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_PREFIX_PATH="/home/raleigh/Qt/6.10.1/android_arm64_v8a" \
  -DCMAKE_FIND_ROOT_PATH="/home/raleigh/Qt/6.10.1/android_arm64_v8a" \
  -DQT_HOST_PATH=/home/raleigh/Qt/6.10.1/gcc_64 \
  -DANDROID_SDK_ROOT=/home/raleigh/Android/Sdk \
  -DANDROID_NDK=/home/raleigh/Android/Sdk/ndk/28.2.13676358 \
  -DQT_ANDROID_ABIS="arm64-v8a" \
  -DCMAKE_TOOLCHAIN_FILE=/home/raleigh/Android/Sdk/ndk/28.2.13676358/build/cmake/android.toolchain.cmake \
  -DANDROID_ABI=arm64-v8a \
  -DANDROID_PLATFORM=android-24 \
  ..
```

Build
```bash
ninja
```

Install APK (Debug)
```bash
adb install -r ./android-build/build/outputs/apk/debug/android-build-debug.apk
adb shell monkey -p com.zincnotes.zinc 1
```

Read app log
```bash
adb shell run-as com.zincnotes.zinc cat files/logs/zinc.log
```

Notes / Troubleshooting

If adb install fails because adb cannot find a device:

Ensure a device or emulator is running: adb devices

If Qt host tools aren’t found, confirm:

-DQT_HOST_PATH=/home/raleigh/Qt/6.10.1/gcc_64

If Android NDK mismatch errors appear, verify the toolchain file path and NDK version.

If HTTPS requests fail on device with TLS initialization errors, verify Android OpenSSL is present at:

```bash
ls ~/Android/Sdk/android_openssl/ssl_3/arm64-v8a/libcrypto_3.so \
   ~/Android/Sdk/android_openssl/ssl_3/arm64-v8a/libssl_3.so
```

Android Launcher Icon Assets

- Desktop icon source: `src/assets/icon.png`
- Android icon source: `src/assets/androidIcon.png`
- To regenerate Android launcher icons (writes legacy fallback icons in `android/res/mipmap-*/ic_launcher*.png` and adaptive foreground assets in `android/res/drawable-*/ic_launcher_foreground.png`):

```bash
bash scripts/regenerate_android_launcher_icons.sh
```

- Verify the manifest + icon dimensions:

```bash
ninja -C ./build/build-debug zinc_android_icon_check
```

Clean Builds
Native
rm -rf ./build/build-debug

Android
rm -rf ./build-android ./build-android-release


Re-run the configure + build steps after cleaning.

---

## Android (Windows) Debug Build (arm64-v8a)

From repo root (PowerShell):

Notes:
- CMake defaults to the `NMake Makefiles` generator on some Windows setups; if you see `Running 'nmake' '-?' failed`, add `-G Ninja` (or install VS Build Tools + `nmake`).
- Avoid in-source builds: if `CMakeCache.txt` or `CMakeFiles/` exist in the repo root, delete them and re-configure in `./build-android/`.

Configure (in `build-android/`):

```powershell
cd build-android
cmake -S .. -B . -G Ninja `
  -DCMAKE_BUILD_TYPE=Debug `
  -DCMAKE_PREFIX_PATH="C:\Qt\6.10.1\android_arm64_v8a" `
  -DCMAKE_FIND_ROOT_PATH="C:\Qt\6.10.1\android_arm64_v8a" `
  -DQT_HOST_PATH="C:\Qt\6.10.1\mingw_64" `
  -DANDROID_SDK_ROOT="$env:LOCALAPPDATA\Android\Sdk" `
  -DANDROID_NDK="$env:LOCALAPPDATA\Android\Sdk\ndk\<YOUR_NDK_VERSION>" `
  -DQT_ANDROID_ABIS="arm64-v8a" `
  -DCMAKE_TOOLCHAIN_FILE="$env:LOCALAPPDATA\Android\Sdk\ndk\<YOUR_NDK_VERSION>\build\cmake\android.toolchain.cmake" `
  -DANDROID_ABI=arm64-v8a `
  -DANDROID_PLATFORM=android-24
```

If CMake says it cannot find the toolchain file, list your installed NDK versions:

```powershell
Get-ChildItem "$env:LOCALAPPDATA\Android\Sdk\ndk"
```

If CMake says it cannot find Ninja (CMAKE_MAKE_PROGRAM not set), ensure `ninja.exe` is on `PATH` or pass:

```powershell
-DCMAKE_MAKE_PROGRAM="C:\path\to\ninja.exe"
```

Build:

```powershell
cmake --build . --parallel
```

## Mac OS

Configure
```bash
cmake -S . -B ./build/build-debug -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_PREFIX_PATH=~/Qt/6.10.2/macos/lib/cmake -DZINC_BUILD_TESTS=OFF
```

Build
```bash
ninja -C ./build/build-debug
```

Note: Homebrew's `icu4c` is keg-only. CMake auto-detects it via `brew --prefix icu4c`; otherwise pass `-DICU_ROOT=$(brew --prefix icu4c)`. If an existing build dir already cached the macOS SDK's ICU headers (`ICU_INCLUDE_DIR` under `MacOSX.sdk`), delete the `ICU_*` cache entries or the build dir and re-configure.

## iOS (Device)

Configure
```bash
~/Qt/6.10.2/ios/bin/qt-cmake -S . -B ./build/build-ios-device \
  -DQT_HOST_PATH=~/Qt/6.10.2/macos \
  -DCMAKE_OSX_SYSROOT=iphoneos \
  -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DZINC_BUILD_TESTS=OFF
```

Build
```bash
cmake --build ./build/build-ios-device --config Debug --parallel
```

Release (App Store Connect)

The device build dir uses the Xcode generator, so Release is a build config of the same dir. Archive, then export a signed `.ipa` with `ios/ExportOptions-AppStore.plist` (method `app-store-connect`, automatic signing, team `H3Z44NY47C`):
```bash
xcodebuild archive -project ./build/build-ios-device/zinc.xcodeproj -scheme appzinc \
  -configuration Release -destination 'generic/platform=iOS' \
  -archivePath ./build/ios/zinc.xcarchive -allowProvisioningUpdates
xcodebuild -exportArchive -archivePath ./build/ios/zinc.xcarchive \
  -exportPath ./build/ios/export -exportOptionsPlist ios/ExportOptions-AppStore.plist \
  -allowProvisioningUpdates
```
- Output: `./build/ios/export/zinc.ipa`. A Release `.app` alone (`cmake --build ./build/build-ios-device --config Release`) is development-signed and cannot be uploaded.
- No local Apple Distribution certificate is needed: with `-allowProvisioningUpdates`, Xcode uses cloud-managed distribution signing from the Apple account signed in under Xcode → Settings → Accounts.
- Check the export: the app's entitlements should show `get-task-allow` false and `com.apple.developer.networking.multicast` true (`codesign -d --entitlements - --xml <unzipped Payload/zinc.app>`).
- Upload with Transporter, or `xcrun altool --upload-app -f ./build/ios/export/zinc.ipa -t ios --apiKey <KEY_ID> --apiIssuer <ISSUER_ID>`. The key must be a Team key (App Manager or Developer role; Individual keys fail with a 401), saved as `~/.appstoreconnect/private_keys/AuthKey_<KEY_ID>.p8`, the name `altool` looks for. App Store Connect rejects a build number it has already seen, so bump the version with `scripts/update_version.sh` before re-uploading.

The iOS and macOS bundle ID is `com.zincnotes.zinc` (`ZINC_APPLE_BUNDLE_ID` in `CMakeLists.txt`, matching the Android package). The first build after a bundle ID change needs Xcode to register the App ID and create a profile: `cmake --build ./build/build-ios-device --config Debug --parallel -- -allowProvisioningUpdates`.

Device discovery (pairing/sync) on iOS:
- Discovery uses UDP multicast/broadcast, which iOS 14+ blocks unless the app has the `com.apple.developer.networking.multicast` entitlement. Without it, the device never appears in the pairing list on either side.
- Apple has approved the entitlement for the `com.zincnotes.zinc` App ID, and it is enabled there (Certificates, Identifiers & Profiles → Identifiers → the app → Additional Capabilities → Multicast Networking). Another team or App ID must request it at https://developer.apple.com/contact/request/networking-multicast and enable it the same way.
- `-DZINC_IOS_MULTICAST_ENTITLEMENT=ON` (the default) signs with `ios/zinc-multicast.entitlements`. Pass `OFF` when signing with a team or App ID that lacks the entitlement, since signing fails otherwise. An existing build dir keeps its cached value, so pass `-DZINC_IOS_MULTICAST_ENTITLEMENT=ON` once when re-configuring one made before the default changed. The first build after the profile gains the entitlement needs `-- -allowProvisioningUpdates`.
- `ios/Info.plist.in` (Qt's default template plus `NSLocalNetworkUsageDescription`) is the app's Info.plist. The prompt text is translated in `install/apple/<lang>.lproj/InfoPlist.strings`. Check the wiring with `ninja -C ./build/build-debug zinc_ios_local_network_check`.
- On the device, the first launch asks "Find devices on local networks"; allow it. If it was denied, re-enable it in Settings → Privacy & Security → Local Network → Zinc.

## iOS (Simulator)

Configure
```bash
~/Qt/6.10.2/ios/bin/qt-cmake -S . -B ./build/build-ios-simulator \
  -DQT_HOST_PATH=~/Qt/6.10.2/macos \
  -DZINC_IOS_SIMULATOR=ON \
  -DZINC_BUILD_TESTS=OFF
```

Build
```bash
cmake --build ./build/build-ios-simulator --config Debug --parallel
```

Notes
- If you switch an existing build directory between device and simulator, clean and re-configure (`rm -rf ./build/build-ios-simulator`).
- If link fails with `built for 'iOS'` while targeting `iOS-simulator`, install Qt iOS simulator binaries (or a Qt iOS kit that includes simulator slices).


## Packaging

### Linux
Appimage instruction

### Windows

`scripts/build_windows_release.ps1` configures, builds, and deploys `./build/build-release/bin/` in one step (`powershell -ExecutionPolicy Bypass -File scripts/build_windows_release.ps1`, optional `-Run`, `-QtDir`, `-MingwDir`, `-IcuRoot`, `-IfwDir`, `-BuildDir`; anything not passed is auto-detected as described under "Toolchain auto-detection"). Add `-Installer` to also run the installer steps below and write `install/wininstaller/Zinc-v<version>.exe` (version from `CMakeLists.txt`). `scripts/build_windows_installer.ps1` does the same build plus installer in one step (`powershell -ExecutionPolicy Bypass -File scripts/build_windows_installer.ps1`, same overrides, `-Run` launches the installer); with `-SkipBuild` it only packages the existing `./build/build-release/bin/` and needs nothing but the Installer Framework. Both use `New-ZincWindowsInstaller` in `scripts/windows_toolchain.ps1`, covered by ctest `zinc_windows_toolchain_selftest`. Manually: after a release build, run `& C:\Qt\6.10.1\mingw_64\bin\windeployqt.exe --release --no-translations --qmldir=.\qml .\build\build-release\bin\zinc.exe`; the build-release/bin directory can then be zipped and deployed as a portable program. The build copies the ICU DLLs beside `zinc.exe`, and Qt's Japanese (and other UI language) translations are embedded in `zinc.exe`, so no `translations/` folder from `windeployqt` is required.

The Windows installer uses the QT Installer Framework. Its component script (`install/wininstaller/packages/Zinc/meta/installscript.qs`) finds existing installs through the Windows Uninstall registry keys (`DisplayName` `Zinc`, `Publisher` `Zinc Notes`). After the user confirms, it purges an older or same-version install with `maintenancetool.exe purge -c` and reinstalls to the same location. If a newer version is installed, it stops and asks for a manual uninstall. The version it compares against is `<Version>` in `packages/Zinc/meta/package.xml`, which `scripts/update_version.sh` keeps in sync.
cd .\install\wininstaller
robocopy ..\..\build\build-release\bin .\packages\Zinc\data /MIR
Copy-Item ..\..\LICENSES\GPL-3.0.txt .\packages\Zinc\meta\GPL-3.0.txt -Force
C:\Qt\Tools\QtInstallerFramework\4.10\bin\binarycreator.exe --offline-only -c .\config\config.xml -t C:\Qt\Tools\QtInstallerFramework\4.10\bin\installerbase.exe -p .\packages .\ZincInstaller.exe

### MacOS
`scripts/build_macos_release.sh` does a fresh release build in `./build/build-macos-release/`, runs `macdeployqt`, signs every binary with the hardened runtime, and writes the app to `./build/macos/zinc.app`. Signing needs a `Developer ID Application` certificate in the keychain (`security find-identity -v -p codesigning`).

```bash
export ZINC_MACOS_CODESIGN_IDENTITY="Developer ID Application: <Name> (<TEAMID>)"
export ZINC_MACOS_NOTARIZE=ON              # notarize and staple the app (needed for distribution)
export ZINC_MACOS_NOTARY_PROFILE=<profile> # or ZINC_MACOS_NOTARY_APPLE_ID / _TEAM_ID / _PASSWORD
export ZINC_MACOS_DMG=ON                   # also build, sign, notarize and staple ./build/macos/Zinc-<version>.dmg
bash scripts/build_macos_release.sh
```

- Create a notary profile once with `xcrun notarytool store-credentials <profile> --apple-id <email> --team-id <TEAMID>` (needs an app-specific password).
- Other overrides: `QT_ROOT`, `MACDEPLOYQT`, `ZINC_MACOS_BUILD_DIR`, `ZINC_MACOS_OUTPUT_DIR`, `ZINC_MACOS_DMG_PATH`, `ZINC_MACOS_DMG_VOLUME_NAME`.
- Notarization failures save Apple's log to `./build/macos/zinc-notarization-log.json` (app) or `zinc-dmg-notarization-log.json` (DMG). An HTTP 403 "required agreement is missing or has expired" means the updated agreement must be accepted at developer.apple.com/account.
- The version comes from `project(zinc VERSION ...)` in `CMakeLists.txt`; change it on every platform with `scripts/update_version.sh X.Y.Z [YYYY-MM-DD]`, which also sets the release date (default: today) in the Windows installer `<ReleaseDate>` and the Linux metainfo `<release>` entry.
- Check the script wiring: `ninja -C ./build/build-debug zinc_macos_codesign_check`

### Windows and instances
Desktop Zinc runs one process per profile. Zinc › New Window (`Ctrl+Shift+N`, configurable) opens another main window on the same workspace, and launching `zinc` again while it runs asks the running process (over a local socket, `src/ui/SingleInstance.cpp`) to open a new window, then exits. `src/ui/WindowManager.cpp` opens the windows. They share one `SyncController`, and the first open window *hosts* app-wide work: starting sync and reconnecting, peer prompts, conflict dialogs, update checks, and saving the window geometry and editor tab layout. When it closes, the next window takes over. Changing workspace closes the other windows first. While several windows are open, the last one closed saves the layout.
- Launches with separate storage (`--db`, `ZINC_DB_PATH`, `ZINC_ATTACHMENTS_DIR`), `--workspace-preview`, and launches with `ZINC_ALLOW_MULTIPLE_INSTANCES` set run as their own process. A second process cannot open a workspace that another one has open (workspace lock).
- Tests: `zinc_qml_tests "[windows]"`.

### Version numbers and sync compatibility
Devices exchange their Zinc version (`project(zinc VERSION ...)`) in the sync Hello, and `client_version_compatibility` in `src/network/hello_policy.hpp` compares them as `MAJOR.MINOR.PATCH`:
- **Patch** difference (2.4.1 ↔ 2.4.3): fully compatible; sync with no warning.
- **Minor** difference (2.4.x ↔ 2.5.x): compatible; sync continues, but each side shows the "Sync Warning" dialog (`peerClientVersionMismatch`). A version that cannot be read (missing or not `X.Y[.Z]`) is treated the same way.
- **Major** difference (2.x ↔ 3.x): incompatible; the Hello is refused, the connection dropped, and the "Sync Blocked" dialog shown (`peerClientVersionIncompatible`). Pairing still works, as it does across schema versions.

The database schema check (`DataStore::kCurrentSchemaVersion`) is separate and blocks sync on any difference, whatever the version numbers say.

Bump the version with `scripts/update_version.sh X.Y.Z` according to what the release changes between two devices:
- **Patch** (Z): bug fixes and changes that do not affect what a peer sends or expects. A patch release must sync with every other release of the same `X.Y` with no change in behavior, so it must not change the sync protocol, message formats or the database schema.
- **Minor** (Y, reset Z): additive or tolerant changes. Older and newer clients of the same major can still sync, though one side may ignore or lack a feature (new optional message fields, new optional message types old clients skip, UI features).
- **Major** (X, reset Y and Z): breaking changes, where a peer of the previous major could corrupt or lose data or fail to sync (removed or changed message fields, incompatible protocol or conflict-resolution rules).
- A database schema change never goes in a patch release: the schema check blocks sync between the old and new schema whatever the version numbers say, so it needs at least a minor bump.

Tests: `zinc_qml_tests "[hello-policy]"` (policy) and `"[sync]"` (handshake behavior).

### Uploading releases
`scripts/upload_release.sh` (Linux/macOS, `scp`; the server needs no rsync) and `scripts/upload_release.ps1` (Windows, the built-in OpenSSH `scp`) upload the built artifacts to `<dir>/v<version>/` on the download server, where `<dir>` is the site's `releases/` folder (served at `https://zincnotes.com/release/v<version>/<file>`). Never upload into the site's `_site/` folder: it is build output and gets wiped, and the scripts refuse such a path.
- Files go first into the hidden staging folder `<dir>/.v<version>.partial/` (not served, skipped by the site scripts), which is then renamed to `v<version>`; if that folder already exists (another platform's build), each file replaces its namesake by rename. A published file is never edited in place.
- Everything is written with umask 002 (files 664, folders 2775) so the site maintainer's group can overwrite files such as `SHA256SUMS`.
- The version must be plain `X.Y.Z` (no `-rc1` suffixes), and only file names the site lists are accepted: `*x86_64.AppImage`, `*aarch64.AppImage`, `*mac.zip`, `*.dmg`, `*.exe`, `*win.7z`, `*windows-x64.zip`.
- Each artifact's checksum is merged into the version folder's `SHA256SUMS` (`sha256sum -c` format). The site regenerates that file anyway.
- After uploading, tell the site maintainer the version; they publish it with `npm run release:update -- --build`.

Server details never go in the repo. Set them once per build machine:

```
# ~/.ssh/config
Host zinc-release
    HostName <server>
    User <user>
    IdentityFile ~/.ssh/<key>

# ~/.config/Zinc/release-upload.env (Windows: %USERPROFILE%\.config\Zinc\release-upload.env)
ZINC_UPLOAD_HOST=zinc-release
ZINC_UPLOAD_DIR=/path/to/site/releases
```

Environment variables with the same names override the file, and `ZINC_UPLOAD_CONFIG` points to a different file.

```bash
bash scripts/upload_release.sh --dry-run          # print the commands only
bash scripts/upload_release.sh                    # linux: build/appimage/Zinc-<version>-x86_64.AppImage; macos: build/macos/Zinc-<version>.dmg
bash scripts/upload_release.sh path/to/other.zip  # any file with a recognised name
```

```powershell
powershell -ExecutionPolicy Bypass -File scripts/upload_release.ps1            # installer + portable zip (build/windows/Zinc-<version>-windows-x64.zip)
powershell -ExecutionPolicy Bypass -File scripts/upload_release.ps1 -Zip -DryRun
```

The version comes from `CMakeLists.txt`, so run `scripts/update_version.sh` and build before uploading. Script test (stub scp/ssh, no network; also replays the generated remote commands against a local directory, for both a new and an existing version folder): ctest `zinc_upload_release_selftest`, or `bash tests/scripts/test_upload_release.sh`.

### Desktop auto-update
`src/ui/AutoUpdater.cpp` (logic in `src/ui/UpdateInstall.cpp`) checks `https://zincnotes.com/download/desktop/` at startup for links of the form `.../release/v<version>/<file>` (`.AppImage` on Linux, `.exe` installer on Windows, `.dmg` on macOS). It then downloads `SHA256SUMS` from the same directory, downloads the file and discards it unless its SHA-256 matches, so every release must be uploaded with `scripts/upload_release.*` and published by the site (both write `SHA256SUMS`). A verified update is installed after Zinc exits by a detached helper extracted from `:/zinc/updater/` (`src/ui/updater/apply_update.sh` for the AppImage and macOS, `apply_update.ps1` for Windows), which relaunches Zinc after "Restart now". Its log is `update.log` in the cache `updates/` folder.
- Self-install works for: the running AppImage (`$APPIMAGE`, replaced in place); a Windows install made by the installer (`maintenancetool.exe` beside `zinc.exe`; the installer runs unattended with `--auto-answer zinc.purge.existing=Yes`, with UAC when the folder is not writable); the macOS `.app` in a writable folder (the new app must pass `codesign --verify` and match the installed app's Team ID). Other copies (portable zip, dev builds, distro packages) open the download page instead.
- Setting `updates/install_mode` (Settings › About › Install updates): `ask` (default; asks once per new version, Yes/No with "Don't ask again"), `automatic`, or `manual` (no startup check). Android uses Play in-app updates; iOS uses the App Store.
- Try it against another page: `ZINC_UPDATE_PAGE_URL=https://staging.example/download/ ./zinc` (a `file://` URL works too).
- Helper script test (stub `hdiutil`/`codesign`/`ditto`/`open`, runs on Linux): ctest `zinc_apply_update_selftest`, or `bash tests/scripts/test_apply_update.sh`. C++/QML tests: `zinc_qml_tests "[updates]"`.

### Android
Create a release AAB bundle in its own build directory, `./build-android-release/`. Do not reuse `./build-android/`: switching it to Release leaves the debug APK at `./build-android/android-build/build/outputs/apk/debug/` stale, and `adb install` then installs an old version.

Configure and build (from repo root):
```bash
cmake -S . -B ./build-android-release -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="/home/raleigh/Qt/6.10.1/android_arm64_v8a" \
  -DCMAKE_FIND_ROOT_PATH="/home/raleigh/Qt/6.10.1/android_arm64_v8a" \
  -DQT_HOST_PATH=/home/raleigh/Qt/6.10.1/gcc_64 \
  -DANDROID_SDK_ROOT=/home/raleigh/Android/Sdk \
  -DANDROID_NDK=/home/raleigh/Android/Sdk/ndk/28.2.13676358 \
  -DQT_ANDROID_ABIS="arm64-v8a" \
  -DCMAKE_TOOLCHAIN_FILE=/home/raleigh/Android/Sdk/ndk/28.2.13676358/build/cmake/android.toolchain.cmake \
  -DANDROID_ABI=arm64-v8a \
  -DANDROID_PLATFORM=android-24
cmake --build ./build-android-release --target aab --parallel
```

Sign (signs the newest release `.aab`, or `android-build-release-unsigned.apk`, in `./build-android-release/` or `./build-android/` with `~/.android/upload.keystore`, alias `upload`, verifies the signature, and fails if the `versionName` differs from `CMakeLists.txt`):
```bash
bash scripts/sign_android_bundle.sh                 # newest release output
bash scripts/sign_android_bundle.sh path/to/app.aab # or a given .aab / .apk
```
- `.aab` → `…-signed.aab` with `jarsigner` (upload this to Play). `.apk` → `…-signed.apk`, zipaligned and signed with `apksigner` from the newest SDK build-tools (v2+ signatures, needed for installs on Android 11+; for sideloading, e.g. `adb install`).
- The signing tool prompts for the keystore password. To skip the prompt, set `ZINC_ANDROID_KEYSTORE_PASS` (and `ZINC_ANDROID_KEY_PASS` if the key password differs); the script passes them by environment variable name, so they never appear on the command line.
- Other overrides: `ZINC_ANDROID_KEYSTORE`, `ZINC_ANDROID_KEY_ALIAS`, `ZINC_ANDROID_BUILD_DIR`, `ZINC_ANDROID_BUILD_TOOLS`, `--dry-run`, `--skip-version-check`.
- Script test (stub jarsigner/zipalign/apksigner): ctest `zinc_sign_android_bundle_selftest`, or `bash tests/scripts/test_sign_android_bundle.sh`.

Before uploading, check that the bundle has the expected version (from `scripts/update_version.sh`):
```bash
grep -n 'android:version' ./build-android-release/android-build/AndroidManifest.xml
```

# Agent Expectations

Use functional programming principles when possible.

Follow a test driven development pattern, implementing small changes and testing immediately to verify functionality performs as expected.

When changing build files or dependencies:

Keep the commands in this file accurate.

Prefer minimal, reproducible changes (avoid local-only hacks).

If modifying Qt/Android paths, either:

keep /home/raleigh/... as-is (current dev machine), or

parameterize via env vars and update this doc accordingly.
