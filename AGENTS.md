# AGENTS.md

This repository uses CMake + Ninja for native builds and CMake (Android toolchain) for Android builds (Qt 6.10.1).

## Prerequisites

### Common
- Nuspell 5.1.6 and the English (US) dictionary are vendored; no system Nuspell executable is required. Dictionary resources are embedded in the app (desktop only; mobile builds omit `zinc_dictionaries`).
- Vendored Nuspell uses `Qt6::Core` by default (`-DZINC_NUSPELL_USE_QT=ON`), so external ICU development libraries and runtime ICU DLLs/packages are no longer required for desktop builds. Pass `-DZINC_NUSPELL_USE_QT=OFF` only if building against legacy system/Homebrew/MinGW ICU 60+.
- Release packaging scripts enable `-DZINC_LTO=ON` (link-time optimization, default `OFF` for fast local iteration), section garbage collection, `-Os` on `appzinc`, and binary stripping. Exception: the Windows scripts leave LTO off unless `ZINC_LTO=ON` is set in the environment, because MinGW GCC 13.1 crashes (internal compiler error in `binds_to_current_def_p`) in the LTO link of `zinc.exe`; with LTO on, MinGW objects are compiled without `-Wa,-mbig-obj` (the LTO plugin cannot read big-obj IR objects) and big-obj is passed at link time.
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
- REPL provider registry (`plan/language-providers.md`, milestone 1): `src/extensions/ReplProviders.{hpp,cpp}` holds immutable `ReplProvider` descriptors (stable `id`, persisted `fence`, source label/description/keywords/badge, helper runtime, init-file and timeout policy) for the built-ins `biwa` (`zinc-repl`) and `gambit` (`zinc-repl-gambit`); these fences never change. Pure functions: `findReplProviderByFence/ById`, `replProviderOrDefault` (unknown fence runs on Biwa), `makeReplSessionSpec` (the session factory: helper path, init path, timeout), `isProviderAvailable` (helper beside `zinc`). `SchemeReplController` exposes it to QML (`providers`, `providerForFence()`, `isReplFence()`, `anyProviderAvailable()`, `cellProviderId()`, `reconcileProviders()`); the `/repl` slash choices (`SlashMenu.replProviders`), the cell renderer (`Block.isReplCell`), session retention and the cell badge ("Gambit") all follow it. A session is bound to its provider ID and ends (like Stop, transcript notes the loss) when its block's language moves to another provider or to a non-REPL language. Tests: `zinc_extension_tests "[repl-providers]"`, `zinc_qml_tests "[repl-providers]"`. `ExtensionRuntime` (`manifest.json` "runtime") is unchanged.
- External REPL providers (`plan/language-providers.md`, milestone 2; spec `docs/repl-provider-protocol.md`): manifest `apiVersion` 2 adds `contributes.repls` (`[{id, label, description?, language?, protocol: 1, entry: {linux|macos|windows: {command, args}}}]`, at most 4 per package; `ExtensionManifest.*`, scan in `ExtensionScan`, listed by `ExtensionRegistry` and exposed as `ExtensionRegistry::replProviders()`). A version 2 package may be provider-only (no `entry`/`commands`); version 1 parses exactly as before and cannot declare `repls`. IDs are validated strictly (`biwa` and `gambit` reserved; duplicate package IDs list both folders as problems and register neither provider). A launch is a bare program on `PATH` or a package-relative path plus literal flags or package-relative paths, run as an argument vector (never a shell) with the package folder as working directory; `resolveReplLaunch` (in `ReplProviders.cpp`) checks every path resolves inside the package. The cell's fence is `zinc-repl:<packageId>/<providerId>` (provider ID `<packageId>/<providerId>`), proven to round-trip through `MarkdownBlocks`, Markdown editor mode merge and cmark; a fence whose package is missing or disabled is an ordinary code block that survives edits and sync. `ReplProvider::backend` is `std::variant<BuiltinBackend, ExternalBackend>`; `SchemeReplController` gets external providers from its `registry` property (`BlockEditor` passes `extensionRegistry`) and ends the sessions of cells whose provider disappears. External providers appear in the `/repl` menu with their label; one that cannot run (untrusted, no adapter for this platform, interpreter or file missing) is greyed out with the reason (`providerForFence().unavailableReason`) and Run explains instead of starting anything. An external provider runs only when the user trusted it (next bullet); `ZINC_REPL_TRUST_EXTERNAL=1` skips the trust check and exists for development and tests only (never set it for real use). Discovery, opening a page and building the menu start no process; an adapter starts on the first Run of its cell. Protocol (`src/extensions/ProviderProtocol.*`): the adapter's `hello` (`protocol` 1, `provider`, `operations` incl. `eval`, optional `limits.maxCodeBytes`), then `eval {id, code}` answered by `result {id, output?, value?, error?{message, line?}, truncated?}`; output and value are truncated at 16 KiB, a frame over 1 MiB, a malformed or mismatched frame, a crash or a timeout end the session. `SchemeReplSession::setAdapterLaunch` puts the session in adapter mode (same one-process-per-cell lifecycle, phases, watchdogs and process-group teardown; stderr drained and capped at 64 KiB, its tail quoted when the adapter dies; external evaluation limit 30 s). Reference adapter: `tests/extensions/fixtures/packages/python-repl/` (Python 3, stdlib only; persistent globals, last-expression value, tracebacks with a line). Tests: `zinc_extension_tests "[provider-protocol],[external-repl],[manifest],[scan]"` (conformance suite; needs `python3`, skips without; misbehaving adapter `tests/extensions/fixtures/adapters/fake_adapter.py`), `QT_QPA_PLATFORM=offscreen zinc_qml_tests "[external-repl]"` (menu, cell, run, disable and re-enable; Markdown round trips). New strings for the provider text live in `zinc_ui` (`SchemeReplController.cpp`), so `update_translations` sees them.
- Editor assistance in REPL cells (`plan/language-providers.md`, milestone 4): completion, hover and token colouring in the shared code editor, for every REPL language. Typing and hovering never start a session or evaluate anything.
  - Pure types, `src/extensions/EditorAssist.{hpp,cpp}`: `CompletionItem {label, detail, documentation, insertText, replaceStart, replaceEnd}`, `HoverInfo {contents, rangeStart, rangeEnd}`; positions are UTF-16 offsets into the exact snapshot a query was made for. `validateCompletion/validateHover` enforce `0 <= start <= cursor <= end <= length` and no split surrogate pairs and bound the fields (`limits::kMaxCompletionItems` 200, label 128, insert 1024, detail 200, documentation 2000). `AssistTicket {id, ownerKey, blockId, documentRevision, cursor, sessionGeneration, kind}` + `ticketMatches()`: a reply applies only when all still match (a hover ignores the caret). `AssistSource` is the seam for producers: `id()`, `priority()` (`kAssistPriorityStatic` 100 < `Service` 200 < `Live` 300), `handles(AssistRequest)`, `complete/hover(request, done)` (answers synchronously or later, never after `cancel()`); `mergeCompletions` keeps the highest priority per label (filling missing detail/doc from lower ones), live first. Milestone 5's language service adds a source with `SchemeReplController::addAssistSource()` and returns the same types; nothing else changes.
  - Static Scheme catalogue (`SchemeCatalogue.{hpp,cpp}`, resources under `:/zinc/assist`): Biwa's names are parsed from `ZINC_CORE_GROUPS` in the runtime's own `zinc_scheme_bootstrap.js` (embedded again for the app), so the list cannot drift from the REPL allowlist; signatures and one-line docs come from `src/extensions/assist/scheme_signatures.txt` (curated R7RS). Gambit's list is `src/extensions/assist/gambit_catalogue.txt`, generated from Gambit's manual by `python3 -I scripts/gen_gambit_catalogue.py <gambit install>/doc/gambit.txt > ...` (about 1200 names with signatures) plus the same R7RS file. Works before the first Run and while a run is busy.
  - Live bindings: optional REPL-protocol ops `complete` and `hover` (`ReplProtocol.hpp`, "Assist"), advertised in the helper's ready frame as `"assist":["complete","hover"]`. Both helpers list only what the session itself defined, without calling or printing anything. Biwa: `Object.keys(TopEnv)` (user definitions live there; built-ins are in `CoreEnv`) plus `instanceof` checks for the kind and arity. Gambit: `##global-var-table-foldl` over the global variable table (reads each symbol's variable and whether it is unbound; no procedure called, no promise forced) minus a baseline snapshot of bound names taken when the prelude is made (before `init.scm` and user code), `##procedure?`/`##promise?` for the kind. Not listed: Gambit macros (`define-syntax` names live in the macro environment), Biwa macros are listed as "macro". Tests define procedures, promises and parameters whose bodies set a flag and assert the flag stays unset. Older helpers simply do not advertise the ops.
  - External providers: protocol v1 optional ops `complete`/`hover` in `hello.operations`, `completions`/`hover` replies (`docs/repl-provider-protocol.md`, "Assist"); the Python reference adapter implements them without running user code.
  - Session rules (`SchemeReplSession::assist`, `generation()`, `assistOps()`): only a started session between evaluations (never starts a process); one query in flight, a newer one or a Run cancels it (its late reply is recognised by id and dropped), 5 s timeout drops it without ending the session; a malformed assist reply costs the answer, not the session; Stop clears the live state (the generation changes on the next start).
  - Controller (`SchemeReplController`, one API for all providers): `assistInfo(fence)` -> `{language, highlighter, completion, hover}`; `requestCompletions(cellId, fence, text, cursor, revision, explicit)` and `requestHover(...)` return `{ticket, items|hover, pending}` (static answers inline) and later answers arrive as `assistCompletions`/`assistHover` signals with the merged list; `noteDocumentState(cellId, revision, cursor)` (the editor reports every edit and caret move, which makes older tickets stale), `cancelAssist(cellId)`, `replaceRange(textDocument, start, end, expected, text)` (one undo step), `addAssistSource/removeAssistSource` (static), `liveAssistQueryCount()` (tests). A busy built-in session is answered from its cached name list (refreshed after every Run); an adapter gets nothing while busy. Run, release and rename drop the cell's query. Extensions OFF: the API returns empty results.
  - Colouring: `CodeHighlighter` (QML, `src/ui/CodeHighlighter.{hpp,cpp}`, a `QSyntaxHighlighter` on the TextEdit's document) driven by the pure `CodeTokenizer` (`scheme`: `;`, nested `#| |#`, `#;` plus the datum within the line, strings, numbers, booleans/chars, quote punctuation, special forms; `python`: comments, strings incl. triple-quoted and prefixes, numbers, keywords, True/False/None). Colours are `ThemeManager.codeSyntaxColors`. Built-ins use `scheme`; an extension's manifest `language` selects `python` or none. Works with no session.
  - Editor UI: `qml/components/blocks/CodeAssist.qml` (used by `CodeBlock.qml`, wired by `ReplBlock.qml` through `assistController/assistCellId/assistFence/highlightLanguage`; plain code blocks have no controller and are unaffected). Keys: Ctrl+Space opens the list (also for an empty prefix); typing an identifier character opens it after a 140 ms pause (`assistAutomatic`); Up/Down/PageUp/PageDown move; Return, Enter or Tab accept (never Ctrl+Return, which stays Run); Escape closes. Focus loss, a Run, leaving the word or an edit that outdates the list close or refresh it, and an accepted suggestion is applied with `replaceRange` (the editor's own document path, one undo step). Hovering an identifier for 450 ms shows its signature in a tip (not on touch platforms).
  - Measured (debug build, 2000 definitions, 48 KB cell): static answer 0.2 ms, live round trip about 12 ms median (Biwa and Gambit; the whole snapshot is sent each time), Ctrl+Space to an open popup 0.3 ms, assigning and colouring the cell 105 ms. As-you-type requests are on.
  - Tests: `zinc_extension_tests "[assist]"` (pure types, catalogue, both built-in helpers `[repl][assist]`, `[external-repl][assist]`) and `QT_QPA_PLATFORM=offscreen scripts/run_capped.sh ./build-tests/zinc_qml_tests "[repl-assist]"` (controller, seam, tokenizer and highlighter, editor popup, hover, stale replies; `[measure]` prints the timings above to stderr).
- Installing and trusting external REPL packages (`plan/language-providers.md`, milestone 3; desktop only, the whole feature is part of `ZINC_EXTENSIONS`). Settings › Extensions has **Install from Folder…**, a per-package **Remove…** and **Trust and Enable…**, and per REPL provider an interpreter picker; the logic is in `ExtensionRegistry` (QML-callable, plain Qt types) over pure C++ in `src/extensions/PackageInstall.{hpp,cpp}` and `PackageTrust.{hpp,cpp}`; none of it runs package code.
  - Install is two steps. `registry.prepareInstall(folder)` (path or `file://` URL) copies only regular files and folders (symlinks, devices and pipes are rejected; at most 512 entries, 8 MiB per file, 32 MiB in all, `package_limits` in `PackageTrust.hpp`; `__pycache__` and `.DS_Store` are skipped) into the hidden `<extensions>/.staging-<random>/` (the scan ignores dot folders), validates the *staged copy* (`scanExtensionFolder`: manifest, entry file, every package-relative file a launch names, a launch for this OS or commands) and returns `{ok, error, errorCode, preview}` with the package name/id/version, whether it replaces a version, and per provider the label, the command line that will run, whether an interpreter is needed and whether one was found. `confirmInstall()` activates exactly that staged copy (`activateStaged`): the existing folder(s) of the same package ID are renamed to `.old-<id>~<random>`, the staging folder is renamed to `<extensions>/<packageId>` (the folder name is the package ID), the old ones are deleted; any failing step renames the old version back, so a failed install leaves the working version in place. It then enables the package, drops its old trust records (not its interpreter choices), records trust for the new files and returns `{ok, id, trusted}`. `cancelInstall()` discards the staging folder. `ExtensionRegistry`'s constructor runs `cleanupInstallLeftovers` before the first scan: stale `.staging-*` and `.removing-*` folders are deleted, and a `.old-<id>~*` whose package folder is missing (crash between the two renames) is renamed back. Two Zinc processes sharing one extensions folder (`ZINC_ALLOW_MULTIPLE_INSTANCES`) could delete each other's in-flight staging folder. `removeExtension(folderName)` renames the folder to `.removing-*` and deletes it, clears the package's trust records and interpreter choices, and reloads.
  - Trust is device-local, never synced, kept in `extensions.ini` in the extensions folder (`[trust]` and `[interpreters]` groups next to `extensions/disabled`). Per provider the record is a hex SHA-256 `trustKey(packageId, contentHash, {providerId, command, args, interpreter})`: the content hash covers every file below the package folder (sorted relative paths, folders, file sizes and contents, executable bits, link targets; `__pycache__` and `.DS_Store` ignored) and `interpreter` is the program a bare command resolved to (the user's choice or PATH; empty for a package-relative command, whose bytes the hash covers). So any file change, any launch change and any change of the interpreter choice or of PATH resolution makes `evaluateTrust` report `Changed` ("Package changed since you trusted it") instead of `Trusted`; `Untrusted` is "Not trusted yet"; a package that cannot be hashed (over the limits) is "Package is too large to verify". Records are written by Install and Trust (confirmInstall, `trustExtension(id)`, the "Trust and Enable…" review dialog); trust cannot be recorded for a provider whose launch does not resolve. `ExtensionRegistry` hashes each package with REPLs at every `reload()` (bounded by `package_limits`, reads files only, synchronous) and lists `contentHash` and per provider `launch` (`commandLine`, `needsInterpreter`, `interpreterFound`, `interpreterChosen`, `trust`: trusted|untrusted|changed|unverifiable|unresolved) in `extensions`; menus and bindings use that cached hash, while `SchemeReplController::run()` hashes the files again before every launch (`hostSettingsOf(c, fresh=true)`), so a file edited since the last scan is still refused. `ReplHostSettings::externalTrust` and `::interpreterFor` are the hooks (`ExtensionRegistry::applyExternalHostSettings`); `trustExternal` is the env override.
  - Interpreter: a provider whose command is a bare program (`python3`) uses the interpreter the user chose in Settings (`setInterpreter(packageId, providerId, pathOrUrl)`, an existing executable file only; empty = PATH, stored per package and provider in `extensions.ini`), else PATH. `resolveExternalLaunch` passes that program and the validated package files as separate argv entries (never a shell). A missing or unusable interpreter leaves the cell editable: the provider is greyed out in `/repl`, the cell shows a notice ("<language> cannot run yet: ...", with Open Settings) and Run only writes the explanation to the transcript and starts no process.
  - Lifecycle: `ExtensionRegistry::extensionsChanged` (enable/disable, remove, install/update, trust, interpreter, any file change seen at a reload) calls `SchemeReplController::retireExternalSessions`, for every owner, even with no editor open: a session ends (a pending evaluation is cancelled, its late reply dropped with the process, the transcript says the extension was changed, disabled or removed) when its provider is gone or unavailable, or when the trust key (files and launch) it started with differs from the current one. Recovery mode (`ZINC_DISABLE_EXTENSIONS=1`) lists nothing, so no provider exists; install and remove are refused. `run()` on a `zinc-repl:` fence without a registered provider is refused with an explanation (it never falls back to Biwa). Opening or syncing a page, discovery, hashing and the `/repl` menu start no process.
  - Tests: `zinc_extension_tests "[install],[trust]"` (staging, limits, links and pipes, atomic switch and its failure injection, interrupted installs and crash recovery, removal, content hash, trust key, records, interpreter hooks); `QT_QPA_PLATFORM=offscreen zinc_qml_tests "[extension-install]"` (install via the registry API instead of the folder dialog, trust, run `x = 41` / `x + 1`, Stop, disable/enable, edited files, update during an evaluation, remove, recovery mode, interpreter choice, leftovers at startup, the Settings page dialogs, and a page with an external cell round-tripping through a peer that lacks the package in `test_datastore_sync.cpp`).
- Scheme REPL cells (plan: `plan/scheme-repl.md`): `/repl` in the block editor turns a block into a code block with the reserved language `zinc-repl` (stored and synced as a ```` ```zinc-repl ```` fence, so older clients and other builds keep it as an ordinary code block). Where the helper is present, `qml/components/blocks/ReplBlock.qml` shows it with Run/Stop (Ctrl+Return runs) and an output pane placed Beside (the default; resizable split), Below or in a Pop Out window. Each cell runs in its own `zinc-extension-host --repl` process (`src/extensions/SchemeReplSession.*`, wire format in `ReplProtocol.hpp`), started on the first Run and kept alive so definitions persist; the Biwa helper keeps the one-shot sandbox and allowlist but has no command library (the Gambit helper is different, see below). It adds `(help)` (overview and the allowed names, grouped as in `ZINC_CORE_GROUPS` in the bootstrap) and `(help 'name)`; `print` (display each argument, then a newline) replaces the core's console-only one in both REPL and extension runs. `src/ui/SchemeReplController.cpp` (QML type `SchemeReplController`, one per `BlockEditor`) allows one evaluation per cell and 4 helpers per process. Sessions and transcripts live in a process-wide store keyed by owner key `<tabId>|<pageId>` plus block ID, so they survive an editor rebuild or tab switch (background output still reaches its cell); they are released when the cell is deleted, its tab closes, the page is navigated away from, its window closes, or the app quits. A Biwa timeout (10 s), Stop or crash ends the session and the transcript says definitions were lost. The cell toolbar's Script menu (`ReplBlock.qml`; header with the current target or "Not saved", Save Script, Save Script As…, Save Script to File…, Load Script…, Load Script from File…, Delete Script…) saves the input as a *script* in the database or to a UTF-8 file. Scripts are ordinary pages of a built-in "Scripts" notebook (`DataStore::ensureScriptsNotebook()`, created on the first database save, never at startup; same scheme as Templates: fixed ID `00000000-0000-0000-0000-000000000003`, found by the English name first so a synced one is reused, name not translated, no schema change; shown in the page tree like any notebook and synced like one). A script page's title is the script name and its Markdown is exactly one fenced block whose info string is the cell's fence (`zinc-repl`, `zinc-repl-gambit`, `zinc-repl:<pkg>/<id>`), so opening the page shows a runnable cell (pure build/parse in `src/ui/ReplScriptMarkdown.*`, fence longer than any backtick run in the text; DataStore-backed list/save/load/delete in `src/ui/ReplScriptStore.*`, exposed as `SchemeReplController::listDatabaseScripts/saveDatabaseScript/loadDatabaseScript/deleteDatabaseScript(store, ...)` with the `DataStore` singleton as first argument). Saving goes through `createPage` and `savePageContentMarkdown` (so open editors refresh, history and sync apply) and deleting through `deletePage` (to the trash); only pages of the Scripts notebook are touched. A name already in use is not overwritten until the caller passes `replacePageId` (the UI asks first). Save Script writes to the cell's target (last saved-to or loaded-from; no target, or a script that was deleted, opens the naming dialog), Load Script and Delete Script open `ReplScriptPicker.qml` (filter field, the cell's own language first, "No saved scripts" when empty), Delete asks for confirmation. Loading only replaces the text (one undo step through `replaceRange`; disabled in read-only editors) and never changes the cell's language. The target is `scriptTarget` `{kind: "file"|"database", path | pageId, name}` in the editor's per-cell layout: device-local, never in the block, Markdown or sync. Files: at most 1 MiB, CRLF normalised, regular files only (`SchemeReplController::saveScript/loadScript/defaultScriptSuffix` over `src/ui/ReplScriptFile.*`). Tests: `[repl-script]` (`test_repl_script_store.cpp`, `test_repl_script_file.cpp`, `test_scheme_repl_qml.cpp`). Opening or syncing a page never runs anything. `zinc-repl` always means Biwa; `/repl` with "Scheme REPL (Gambit)" (shown only when `zinc-extension-host-gambit` is beside `zinc`) makes a `zinc-repl-gambit` cell that runs on the Gambit helper (labelled "Gambit"; older clients show it as an ordinary code block; mapping in `src/extensions/ExtensionRuntime.hpp`).
- Gambit helper (`plan/gambit-scheme.md`; preview, full access): the Gambit runtime is NOT contained, by design. Code in `zinc-repl-gambit` cells and in `"runtime": "gambit"` extensions runs with the user's privileges through Gambit's real `eval` in the interaction environment, so it can read and write files, `shell-command`, open TCP connections, use `##` names, `load` and `import` (bundled libraries such as `(srfi 1)` and `(scheme base)`; hosted modules install into `~/.gambit_userlib` with `git` on `PATH`, after `module-whitelist-add!`). Opening, syncing or rendering a page still runs nothing; Run executes any Gambit cell directly, with no per-cell prompt. The restricted evaluator and `CONTAINMENT.md` are gone. Biwa remains the contained default (allowlist, Landlock, caps). In the Gambit helper only the Landlock step is skipped (`--selftest-sandbox` reports `full-access runtime`); stdio isolation (frames on private descriptors, fd 1 to stderr) and the address-space cap and Gambit heap limit (`ZINC_EXTENSION_MEMORY_MB`) stay. Zinc adds `print`, `help`, `string-split` and `string-join` everywhere, and `define-command`, `selection`, `replace-selection`, `message` and `command-name` in one-shot extension runs only. Language differences from Biwa (not hygienic top-level `syntax-rules` in 4.9.8, `define-library` evaluates but is not importable in the same session, Gambit's own error text with the form's line; errors inside a command report the `define-command` line) are in `src/extensions/RUNTIME_FINDINGS.md`. See the header of `src/extensions/gambit/zinc_gambit_runtime.scm`.
  - Using the Gambit REPL: any desktop build includes it (`ZINC_GAMBIT_HELPER` and `ZINC_EXTENSIONS` default ON; a build dir configured before the default changed keeps `OFF` in its cache, so pass `-DZINC_GAMBIT_HELPER=ON -DZINC_EXTENSIONS=ON` once). The first build downloads and builds Gambit (about 3 minutes; offline: `-DZINC_GAMBIT_SOURCE_TARBALL=...`), and `ninja -C ./build/build-debug` builds `appzinc`, `zinc-extension-host-gambit` and stages `<bin>/gambit/lib` beside `zinc`. Run `./build/build-debug/bin/zinc`, type `/repl` in a block and pick "Scheme REPL (Gambit)" (the item appears only when the helper is beside `zinc`). Run or Ctrl+Return evaluates; Stop ends the session.
  - Gambit sessions: one helper process per cell, in its own process group (Unix `setpgid`; teardown SIGTERMs the group, then SIGKILLs after 1 s, reaping asynchronously) or, on Windows, a kill-on-close Job Object (`src/extensions/ProcessGroup.*`; compiled and tested on Windows, see "Gambit on Windows"), so `shell-command` children die with the session. The helper sends a `ready` frame first (REPL mode then takes an `init` op; one-shot requests with `"init"` get an `initDone` frame; `timeoutMs` 0 means unlimited; codes `init-error` and `unsupported`, see `ReplProtocol.hpp` and `ExtensionProtocol.hpp`). Parent-side watchdogs: startup 10 s, init 120 s, evaluation. Gambit cells default to no evaluation deadline; Settings › Extensions › Gambit Scheme sets one (`QSettings` key `extensions/gambitTimeoutMs`, 0 = unlimited). Gambit extension commands always have a 10 s deadline. A loss (timeout, Stop, crash) reports the phase it happened in and that definitions were lost.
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

- Gambit runtime build (plan: `plan/gambit-scheme.md`, notes: `third_party/gambit/README.md`): `ZINC_GAMBIT_HELPER` (default ON on desktop, always OFF on Android and iOS; Biwa stays the default `/repl` runtime; `-DZINC_GAMBIT_HELPER=OFF` skips Gambit and its download) downloads Gambit 4.9.8 (SHA-256 pinned), builds Gambit (`libgambit.so`/`libgambit.dylib` when `ZINC_GAMBIT_SHARED=ON`, the default on Linux/macOS; static `libgambit.a` when `OFF`, the default on Windows/MinGW) and the host-only `gsc` into `<build dir>/gambit/` (about 3 minutes, in-tree under the build dir; Gambit is not needed on the system), and exposes the `zinc_gambit` CMake target plus `cmake/ZincGambit.cmake`'s `zinc_gambit_add_scheme()`. Offline: `-DZINC_GAMBIT_SOURCE_TARBALL=/path/to/gambit-v4_9_8.tgz`. Smoke test (embeds the interpreter, evaluates Scheme from C++; needs `-DZINC_BUILD_TESTS=ON` too):
  ```bash
  cmake -S . -B ./build/build-gambit -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=~/Qt/6.10.1/gcc_64/lib/cmake -DZINC_BUILD_TESTS=ON -DZINC_GAMBIT_HELPER=ON
  ninja -C ./build/build-gambit zinc_gambit_embed_smoke
  scripts/run_capped.sh ctest --test-dir ./build/build-gambit -R zinc_gambit_embed_smoke --output-on-failure
  ```
- Language services (plan: `plan/language-providers.md` milestone 5; protocol: `docs/language-service-protocol.md`): a manifest v2 `contributes.languageServices` (at most 2 per package; `fences`, `protocol`, `entry` like a repl; a package may contain only services) declares a long-lived helper that answers completion and hover for the cells of the REPL fences it lists. `src/extensions/LanguageServiceHost.*` is one process (lazy start on the first query, 15 s hello, 10 min idle stop, 3 starts per 5 minutes then `failed`, `shutdown` frame then process-group teardown), `LanguageServiceManager.*` decides whether a service may run (enabled valid package, trusted exactly as installed with key SHA-256(package, content hash, `service:<id>`, command, args, interpreter), recovery mode off, Settings › Extensions › "Language services" switch, QSettings `extensions/languageServicesEnabled`) and exposes an `AssistSource` of priority 200 that `ExtensionRegistry` registers app-wide; it reconciles on `extensionsChanged`. Services get `ZINC_GAMBIT_GSI`, `ZINC_GAMBIT_DIR`, `ZINC_SERVICE_STATE_DIR` (`<AppLocalData>/extension-state/<package>/<service>/`, outside the package so trust is unaffected; `ZINC_EXTENSION_STATE_DIR` overrides the root) and `ZINC_SERVICE_PROTOCOL=1`. Settings › Extensions lists each service (fences, launch, trust, interpreter, state, stderr tail, Try Again); problem texts there are selectable and "Copy Details" copies a package's problems. Tests: `zinc_extension_tests "[language-service]"`, `QT_QPA_PLATFORM=offscreen scripts/run_capped.sh ./build-tests/zinc_qml_tests "[language-service]"`. The Gambit language server extension lives in a separate local repo (`~/Code/zinc-gambit-lsp`).
- Zinc's own `gsi`: with `ZINC_GAMBIT_HELPER` ON, `cmake/ZincGambitStage.cmake` also stages the Gambit interpreter as `<bin>/gambit/bin/gsi` (macOS `Resources/gambit/bin/gsi`, Windows `gsi.exe`; `cmake --install` keeps it executable) and, when `ZINC_GAMBIT_SHARED=ON`, stages a single shared `libgambit` (`<bin>/libgambit.so` in build trees, `usr/lib/libgambit.so` on Linux install, `Contents/Frameworks/libgambit.dylib` on macOS) with relative RPATHs/`@rpath` shared by `zinc-extension-host-gambit` and `gsi`. A relocated gsi must be started with `-:~~=<gambit dir>` as its first argument (`ZINC_GAMBIT_DIR`); `GambitDir.hpp` `resolveGambitGsi` finds it. `build_appimage.sh`, `build_macos_release.sh` (signing loop signs it, `verify_final_bundle` checks it) and the Windows payload check require it; macOS and Windows wiring is unverified. Test: `"[relocate][gsi]"` (also in ctest `zinc_gambit_relocate`).
- Gambit packaging and relocation (`third_party/gambit/README.md`, "Run-time resources and relocation"): `import` loads Gambit's `lib/` (module sources plus the precompiled `*.o1` objects Gambit 4.9.8 needs; about 16 MB stripped, no `*.c`/`*.js`/`*.a`/`libgambitgsc*`). `cmake/ZincGambitStage.cmake` (target `zinc_gambit_resources`) stages it at build time into `<bin>/gambit/lib` (macOS `zinc.app/Contents/Resources/gambit/lib`), strips `gsi`/`*.o1`/shared libs in Release/MinSizeRel, and `cmake --install` puts `zinc-extension-host-gambit`, `gambit/`, and `lib/libgambit.so` beside `zinc` (`ZINC_GAMBIT_HELPER=ON` with `ZINC_EXTENSIONS`; never on Android or iOS, where the option is forced OFF). The helper's library directory (`src/extensions/GambitDir.hpp`) is `ZINC_GAMBIT_DIR`, else `<helper dir>/gambit` (macOS `../Resources/gambit`), else the build tree's install dir; `ZINC_GAMBIT_NO_BUILD_FALLBACK=1` turns the last off (relocation tests); without a found folder `import` fails and the session survives. `~~userlib` stays `~/.gambit_userlib`; whitelisted hosted modules install there with `git` on `PATH`. Packaging scripts (`build_appimage.sh`, `build_macos_release.sh`, `Invoke-ZincWindowsBuild` and the installer payload check) build with `-DZINC_GAMBIT_HELPER=ON` and fail when the helper or `gambit/lib` is missing; `ZINC_PACKAGE_GAMBIT=OFF` leaves it out. The AppImage is verified on Linux (including `scripts/check_appdir_qt_libs.sh` to guard against unreferenced Qt/ICU libs or `.qmltypes`); the macOS and Windows script wiring is unverified, as is a clean-machine package check on both. macOS signs the helper, `libgambit.dylib` (if shared), and every `*.o1` with the hardened runtime and `verify_final_bundle` checks them; Windows has no Gambit build verified yet (MinGW/MSYS2). Tests: `zinc_extension_tests "[gambit-dir]"` (resolver) and ctest `zinc_gambit_relocate` (`"[relocate]"`: copies the helper, `libgambit.so` if shared, and `gambit/` to a temp folder with the build tree hidden and a fresh `HOME`, imports `(srfi 1)`, and installs and re-imports a module from a local bare git repository).
- Benchmark Biwa vs Gambit (cold and REPL timings, peak RSS, results checked; table in `src/extensions/RUNTIME_FINDINGS.md`): `scripts/run_capped.sh python3 -I scripts/bench_extension_hosts.py --host build/build-gambit/bin/zinc-extension-host --host build/build-gambit/bin/zinc-extension-host-gambit` (about 5 minutes; Biwa's slow workloads run to their timeouts).

## Application API

Plan `plan/application-api.md`, contract `docs/application-api.md`, legacy CLI baseline `docs/application-api-inventory.md`, live-document design `docs/application-api-ownership.md`. The service core is `src/application/` (library `zinc_application`, Qt Core only: typed operations, schema-driven validation, dispatcher, JSON envelope); DataStore-backed seams and `zinc api` are in `src/ui/application/`. `zinc api [--db <path>] [--pretty]` reads one JSON request on stdin and writes one response on stdout (needs no display); the legacy CLI commands and the developer console call the same typed operations. Since milestone 2 the GUI process serves the API on a per-user, per-storage-instance local socket (`src/application/{Frame,Endpoint}.*`, `src/ui/application/{ApiServer,ApiClient,ApiRouting,OwnershipClaim,ApplicationApiHost,LegacyRemote}.*`, started in `main.cpp` before the workspace opens; contract section 8a). `zinc api` and the six legacy commands run in the owning GUI instance when there is one (live editor text, same bytes and exit statuses), else headlessly under an exclusive ownership claim (a lock file taken before any store is opened, so a GUI start and a headless write cannot both own the storage), and answer `workspace-unavailable` instead of opening a second writer when an owner exists but does not answer. Environment: `ZINC_API_RUNTIME_DIR` (folder for the socket and claim; tests and scratch profiles must set it; the `zinc_qml_tests` and `zinc_extension_tests` mains already set a per-run folder, so no test reaches a real Zinc), `ZINC_API_DISABLE=1` (no endpoint, no claim, no routing), `ZINC_API_CLAIM_TIMEOUT_MS` (default 5000), `ZINC_API_CLIENT_TIMEOUT_MS` (default 35000). The endpoint is private to the OS user on Linux (verified by file modes); macOS and Windows are unverified (release blocker for enabling the transport there, see the contract). Tests (`ninja -C ./build-tests zinc_qml_tests`; the real `zinc` binary is a build dependency; every test uses its own runtime folder, database and HOME, never the user's running Zinc):
```bash
QT_QPA_PLATFORM=offscreen scripts/run_capped.sh ./build-tests/zinc_qml_tests "[cli-process],[application],[cli],[developer-console]"
QT_QPA_PLATFORM=offscreen scripts/run_capped.sh ./build-tests/zinc_qml_tests "[api-ipc]"   # frame codec, endpoint, server, races, process and GUI-binary tests
```

Scheme cells & extension commands (milestone 3 + Biwa/extensions parity, contract section 13): Gambit REPL cells, Biwa REPL cells (inside Linux Landlock), and one-shot extension commands (Biwa & Gambit, gated by declared manifest API capabilities `workspace.read`, `workspace.write`, `document.read`, `document.write`, `context.read`, `ui.navigate`) call the same dispatcher in process with `(zinc-call method params)` / `(zinc-context)` (errors are `zinc-api-error` conditions: `zinc-api-error?`, `-code`, `-message`, `-details`; encoding: object = alist, array = vector, null = the symbol `null`). `init.scm` and external REPL providers get a structured error instead. Pieces: REPL protocol frames `apiRequest`/`apiReply` (`src/extensions/ReplProtocol.*`, `ExtensionProtocol.*`); `SchemeReplSession::setApiHandler` and `ExtensionHostClient::run(..., apiHandler)` (one outstanding call, deferred to the next event-loop turn, late answers after Stop/timeout dropped; `ApiCall::cancelled()`); the helper side (`HostApiHooks` in `SchemeRuntime.hpp`, installed in `host_main.cpp`, `BiwaApiBridge` in `SchemeRuntime.cpp` + `zinc_scheme_bootstrap.js`, `zinc_host_api_*` in `SchemeRuntimeGambit.cpp` + `src/extensions/gambit/zinc_gambit_runtime.scm`); the app side `src/ui/application/ScriptApi.*` (`ScriptApi::setContextProvider`, `gambitCellCapabilities`, `biwaCellCapabilities`, `extensionCapabilitiesFor`), `SchemeReplController::run`, and `ExtensionCommandController`. Milestone 5 Slices 1-4 bring the advertised set to 33 operations (clearing all originally reserved names): `blocks.{list,update,delete,move}`, `documents.edit` (single-document atomic batch), rich block types (`heading`, `todo`, `quote`, `divider`), `pages.{setMarkdown,rename,move,list,search,open,createFromTemplate}`, `notebooks.{list,rename}`, `selection.{get,replace}`, `trash.{list,restore}`, `journal.{daily,ensureDaily}`, `templates.list`, and `pages.history.{list,get}`. The runnable "capture a command's output" example is in `docs/application-api.md` section 15; the QML test extracts it from there. Tests:
```bash
scripts/run_capped.sh ./build-tests/zinc_extension_tests "[repl-api]"   # frames, session rules with the fake helper, Biwa & Gambit encoding/errors/negotiation/commands
QT_QPA_PLATFORM=offscreen scripts/run_capped.sh ./build-tests/zinc_qml_tests "[script-api],[m5]"   # Biwa/Gambit cells, extension commands, Milestone 5 slice 1 operations
```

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
- Vendored Nuspell uses `Qt6::Core` by default (`-DZINC_NUSPELL_USE_QT=ON`), so no MinGW ICU build is needed. (If building with `-DZINC_NUSPELL_USE_QT=OFF` for legacy ICU, build ICU with MinGW into `<drive>:/code/icu-mingw64` or pass `-DICU_ROOT=...`.)
- Gambit Scheme helper (`ZINC_GAMBIT_HELPER`, default ON): Gambit's `configure` and makefiles need a POSIX `sh` and GNU `make`. Install MSYS2 (default `C:\msys64`; only `sh` and `make`, plus `diffutils`, are used; no MSYS2 compiler) or pass `-DZINC_GAMBIT_MSYS_ROOT=<dir>`. `cmake/ZincGambit.cmake` finds `usr/bin/sh.exe` and `usr/bin/make.exe` there and runs every Gambit command through a generated wrapper (`<build>/gambit/msys_run.sh`) that puts Qt's MinGW `bin` and MSYS `/usr/bin` on `PATH` and uses the same MinGW GCC as the app (`CC` is the Windows-form path; an MSYS-form `/c/...` path would be baked into `gsc.exe` and break compiling the library `.o1` objects). Without MSYS2, configure prints a warning and sets `ZINC_GAMBIT_HELPER=OFF` (no Gambit option in the app). Static `libgambit.a` (`ZINC_GAMBIT_SHARED=OFF`); the build takes about 15 minutes (MSYS2 process start is slow) and downloads Gambit unless `-DZINC_GAMBIT_SOURCE_TARBALL=...`. See "Gambit on Windows" below.

### Toolchain auto-detection
- `scripts/windows_toolchain.ps1` (used by the build scripts) finds the newest `<drive>:\Qt\6.*\mingw_64` kit, the newest `<QtRoot>\Tools\mingw*_64`, Qt's bundled CMake and Ninja (`<QtRoot>\Tools\CMake_64`, `<QtRoot>\Tools\Ninja`; an older `cmake` on PATH may predate `-S`/`-B`), and the newest Installer Framework. (Legacy MinGW ICU detection via `-IcuRoot` / `cmake/ZincFindMingwIcu.cmake` remains optional for `-DZINC_NUSPELL_USE_QT=OFF`.)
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

### Gambit on Windows (MinGW)
The Gambit REPL helper (`zinc-extension-host-gambit.exe`, "Scheme REPL (Gambit)" in `/repl`) builds with Qt's MinGW and works on Windows. Prerequisite: MSYS2 at `C:\msys64` for `sh` and `make` only (see "One-time setup"). Verified with Qt 6.10.3, MinGW 13.1, MSYS2 `make` 4.4.1 (adjust the Qt version in the paths below to the installed kit). Scheme source read by the helpers (entry files, REPL text) has CRLF and lone CR normalized to LF (`SchemeRuntime.cpp`), so Windows line endings work in Biwa too.
```powershell
$env:Path = "C:\Qt\Tools\mingw1310_64\bin;C:\Qt\Tools\Ninja;C:\Qt\Tools\CMake_64\bin;" + $env:Path
cmake -S . -B ./build/build-gambit-win -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_PREFIX_PATH=C:/Qt/6.10.3/mingw_64 -DQt6_DIR=C:/Qt/6.10.3/mingw_64/lib/cmake/Qt6 -DZINC_BUILD_TESTS=ON -DZINC_GAMBIT_HELPER=ON -DZINC_EXTENSIONS=ON "-DCMAKE_C_COMPILER:FILEPATH=C:/Qt/Tools/mingw1310_64/bin/gcc.exe" "-DCMAKE_CXX_COMPILER:FILEPATH=C:/Qt/Tools/mingw1310_64/bin/g++.exe"
ninja -C ./build/build-gambit-win zinc_gambit_build       # Gambit alone, about 15 minutes
ninja -C ./build/build-gambit-win                         # app, helper, staged bin/gambit/{bin/gsi.exe,lib}
```
- The staged `<bin>/gambit/` holds `lib/` (module sources and the precompiled `*.o1` DLLs `import` needs) and `bin/gsi.exe` plus `libwinpthread-1.dll` (copied from the MinGW `bin`; `gsi.exe` imports it). The helper itself needs the Qt and MinGW runtime DLLs on `PATH` or beside it (`windeployqt`).
- Tests (run the binaries directly; `scripts/run_capped.sh` is bash-only; put `C:\Qt\6.10.3\mingw_64\bin` and the MinGW `bin` on `PATH`): `$env:QT_QPA_PLATFORM='offscreen'; .\build\build-gambit-win\zinc_extension_tests.exe "[gambit]"` and the tags in "Tests" above; `.\build\build-gambit-win\tests\zinc_gambit_embed_smoke.exe`.
- Windows differences in the helper: the application API bridge (`apiWait`) polls `PeekNamedPipe` instead of `poll`; `isolateStdio` also repoints the OS standard handles (`SetStdHandle`) and makes the private frame handles non-inheritable, so a `shell-command` child cannot write into the frame pipe; there is no OS sandbox (full-access runtime anyway), and no `RLIMIT_AS` memory cap (the Gambit heap limit still applies). Sessions run in a kill-on-close Job Object (`ProcessGroup`), verified by `"stopping a Gambit session kills a background process ... (Job Object)"`.
- Gambit bug worked around: on MinGW Gambit's `##process-status` never returns when called from a non-primordial thread (reproduced with plain `gsi`), which hung `shell-command`, `process-status` on non-captured processes and the git module installer. `src/extensions/gambit/zinc_gambit_runtime.scm` replaces `##process-status` on Windows by a loop polling `##os-device-process-status` every 10 ms.
- Known gaps: `shell-command` output goes through `cmd.exe` (CRLF line endings); `sleep` is not a Windows command; the git-hosted module test needs git 2.31 or newer (`GIT_CONFIG_COUNT`) and is skipped otherwise (installing from a local bare repository was verified by hand with an older git via `~/.gitconfig` `insteadOf`); tests needing `python3` (external REPL adapters) are skipped when it is missing; `ZINC_GAMBIT_SHARED=ON` is unverified on Windows; the Windows release/installer scripts have not been run end to end with Gambit.

Android Debug Build (arm64-v8a)

From repo root:

Use the installed OpenJDK 21 for both configure and build (including release/AAB
builds). The current Gradle 8.14.3 wrapper fails with Java 25 with
`Unsupported class file major version 69`.

```bash
export JAVA_HOME=/usr/lib/jvm/java-21-openjdk-amd64
export PATH="$JAVA_HOME/bin:$PATH"
```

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

Note: Vendored Nuspell uses `Qt6::Core` by default (`ZINC_NUSPELL_USE_QT=ON`), so Homebrew `icu4c` is not needed. (If configuring with `-DZINC_NUSPELL_USE_QT=OFF`, Homebrew's keg-only `icu4c` is auto-detected via `brew --prefix icu4c` or `-DICU_ROOT=...`.)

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

`scripts/build_windows_release.ps1` configures, builds, strips Release binaries/Gambit `.o1` objects, and deploys `./build/build-release/bin/` in one step (`powershell -ExecutionPolicy Bypass -File scripts/build_windows_release.ps1`, optional `-Run`, `-QtDir`, `-MingwDir`, `-IcuRoot`, `-IfwDir`, `-BuildDir`; anything not passed is auto-detected as described under "Toolchain auto-detection"). Add `-Installer` to also run the installer steps below and write `install/wininstaller/Zinc-v<version>.exe` (version from `CMakeLists.txt`). `scripts/build_windows_installer.ps1` does the same build plus installer in one step (`powershell -ExecutionPolicy Bypass -File scripts/build_windows_installer.ps1`, same overrides, `-Run` launches the installer); with `-SkipBuild` it only packages the existing `./build/build-release/bin/` and needs nothing but the Installer Framework. Both use `New-ZincWindowsInstaller` in `scripts/windows_toolchain.ps1`, covered by ctest `zinc_windows_toolchain_selftest`. Manually: after a release build, run `& C:\Qt\6.10.1\mingw_64\bin\windeployqt.exe --release --no-translations --no-system-d3d-compiler --no-opengl-sw --qmldir=.\qml .\build\build-release\bin\zinc.exe` (and prune non-SQLite `sqldrivers/`, `*.qmltypes`, and unused QML directories); the build-release/bin directory can then be zipped and deployed as a portable program. Qt's Japanese (and other UI language) translations are embedded in `zinc.exe`, so no `translations/` folder from `windeployqt` is required, and with `ZINC_NUSPELL_USE_QT=ON` (default) no external ICU DLLs are required.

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
