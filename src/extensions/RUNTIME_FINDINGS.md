# Desktop extensions: runtime feasibility (phase 1)

Plan: `plan/desktop-extensions.md`. This records what the first implementation PR measured
before an engine is chosen. Measured 2026-11-26 on Linux x86_64 (Debian 13), Qt 6.10.1
`gcc_64`, Debug and Release builds of `zinc-extension-host` (the JavaScript engine is Qt's
prebuilt library, so the two build types time the same).

## What exists

| Piece | Where |
| --- | --- |
| Wire contract: length-prefixed frames, request/response, limits, error codes | `src/extensions/ExtensionProtocol.*` |
| `manifest.json` validation (codes + JSON paths) | `src/extensions/ExtensionManifest.*` |
| App-side runner: one helper process per run, timeout, kill, cancel, crash/oversize/malformed handling, capped stderr, concurrency cap, children killed on destruction | `src/extensions/ExtensionHostClient.*` |
| Helper executable `zinc-extension-host` | `src/extensions/host_main.cpp` |
| Scheme runtime: fresh `QJSEngine` per run, sandbox allowlist, Zinc library | `src/extensions/SchemeRuntime.*`, `src/extensions/runtime/*.js` |
| Interpreter | `third_party/biwascheme/` (BiwaScheme 0.8.3 core, see its README) |
| REPL mode (`--repl`): one long-lived engine per helper, successive eval frames, per-evaluation watchdog and CPU limit; app-side session with Stop, timeout and crash handling | `src/extensions/ReplProtocol.*`, `src/extensions/SchemeReplSession.*`, `SchemeRepl` in `SchemeRuntime.*` |
| Reference extensions and protocol fixtures | `tests/extensions/fixtures/` |
| Tests (ctest `zinc_extension_tests`) | `tests/extensions/` |

Settings › Extensions lists installed packages from their manifests (`ExtensionScan`,
`src/ui/ExtensionRegistry.cpp`) and switches them off; nothing in the app starts the helper
yet (no Extensions menu, no installer). `-DZINC_EXTENSIONS` (default ON on desktop, forced OFF
on Android and iOS) adds the settings tab and ships the helper; the AppImage, macOS and
Windows packaging scripts build with it and include the helper.

## Scheme API v1 (as prototyped)

`main.scm` is evaluated top to bottom, then the requested command runs:

```scheme
(define-command "sort"                 ; ID from manifest.json
  (lambda ()
    (replace-selection (sort-lines (selection)))))
```

- `(selection)` → string; needs `selection.read`, else error `capability-denied`.
- `(message text)` → result shown as plain text.
- `(replace-selection text)` → result; needs `selection.replace`.
- `(command-name)`, `(error msg irritant ...)`, `(zinc-result? x)`.
- `display`/`write` go to a log capped at 16 KiB, returned beside the result, never to the note.
- The command must return a result; anything else is `invalid-result`.

## Adoption gate (BiwaScheme on QJSEngine)

| Check | Result |
| --- | --- |
| License | MIT. Vendored with `LICENSE`; `scripts/vendor_biwascheme.sh` reproduces the file from the pinned npm tarball (SHA-256 checked). |
| Size | 244 KiB of JavaScript (Node build minus its platform layer); the helper binary with resources is 170 KB (Release). No jQuery or browser code. |
| Runs without browser/Node globals | Yes, after two adjustments: (1) the vendor script drops the core's only two `async` methods (`Pair.eachAsync`/`mapAsync`, unused), because V4 cannot parse `async`; (2) `String.prototype.replaceAll` is polyfilled (`zinc_es_polyfills.js`). V4 also logs a `qt.qml.usedbeforedeclared` warning per forward reference, filtered in the helper. No other changes to the interpreter: no ongoing fork. |
| Sandbox | The engine has no Qt extensions installed (no `console`, `Qt`, timers). The bootstrap deletes every core procedure not on an explicit allowlist, removing `js-*`, `..`, `load`, `js-load`, `node-require`, `eval`, `exit`, file/env/command-line access, timers, `sleep`, console, `read` and input ports. Tests try each of them. Source and input reach the interpreter only as string arguments; the only JavaScript evaluated is the trusted bootstrap. |
| Error locations | Not provided by BiwaScheme. The bootstrap splits the source into top-level forms and reports `main.scm` plus the line of the form that failed (parse or run). Errors inside a command report the procedure call trace instead of a line. |
| Tail calls | Proper (heap-allocated VM stack): 100 000 iterations of a tail-recursive loop run in constant stack. |
| Unicode | Text passes through unchanged (CRLF, NUL, CJK, emoji). Strings are UTF-16 code units: `(string-length "😀")` is 2. Sorting is code-unit order, not locale collation. Must be stated in the SDK reference (phase 4). |
| Startup | ~30 ms per run end to end through `ExtensionHostClient` (fresh process + engine + 20 ms bootstrap), 26 MB RSS. |
| Timeout | `QJSEngine::setInterrupted` from a watchdog thread stops an infinite loop at the request's timeout (default 5 s), including a loop at top level. The app kills the helper `timeout + 1 s` later regardless, and the UI event loop keeps running throughout (test). |

**Verdict: the gate passes for v1's scope**, with the performance limits below.

## Performance and memory

| Workload | Time (run) | Peak RSS |
| --- | --- | --- |
| Trivial command | 1 ms (+ 20 ms bootstrap) | 26 MB |
| Sort ~1 MiB selection (44 000 lines) | 210–250 ms | 140 MB |
| Word count, Scheme char loop, 44 KiB | 1.3 s | ~100 MB |
| Word count, Scheme char loop, 64 KiB | 2.4 s | ~105 MB |
| Tail-recursive loop | ~22 µs per iteration (100 000 in 2.2 s) | — |
| `(iota 10000000)` | 2.3 s | 900 MB |

- The BiwaScheme VM is slow on V4: about 45 000 loop iterations per second, against ~10 ns
  per iteration for plain V4 JavaScript. JIT settings (`QV4_JIT_CALL_THRESHOLD=0`,
  `QV4_FORCE_INTERPRETER`) change little.
- Built-in procedures written in JavaScript (`string-split`, `string-join`, `regexp-*`,
  `string-append`) are fast; per-character Scheme loops are not. A 1 MiB selection is fine
  for library-based commands, but a char loop over it would take ~40 s (extrapolated), far past the timeout.
- `list-sort`/`vector-sort` with the core's own merge sort cost ~30 KB and 0.15 ms per
  element (20 000 lines: 3.3 s, 580 MB; 44 000 lines exhausted the 1 GiB cap). The bootstrap
  now sorts natively (stable merge) when the comparator is a built-in procedure, and compares
  `string<?`, `string>?`, `string-ci<?`, `string-ci>?`, `<`, `>` directly: 20 000 lines in
  89 ms. Scheme closures as comparators still go through the VM.

## Resource limits per OS

- **Linux:** the helper caps its address space (`RLIMIT_AS`, 1 GiB, override with
  `ZINC_EXTENSION_MEMORY_MB`) and CPU time (`RLIMIT_CPU`, timeout + 2 s). Exceeding the memory
  cap kills the helper (`std::bad_alloc` abort or SIGSEGV in V4); the app reports
  `helper-failed` and applies nothing (test).
- **Windows, macOS:** only the timeout and kill apply. A command can allocate until the OS
  refuses. Either add a Job Object memory limit (Windows) and accept the timeout as the only
  bound on macOS, or release extensions there as a trusted preview with that limitation.

## Packaging

- AppImage (appimage-builder): the helper is installed to `usr/bin/zinc-extension-host`
  beside `zinc`; the linuxdeploy and linuxdeployqt backends pass it as an extra executable so
  its Qt libraries are deployed and its RPATH set.
- macOS: the helper is built into `zinc.app/Contents/MacOS`, deployed with
  `macdeployqt -executable=`, signed by the bundle-signing loop with the hardened runtime,
  and its Developer ID signature is checked before notarization.
- Windows: `windeployqt` runs on both executables, and the installer payload and portable zip
  refuse a `bin/` without the helper.

## Not yet exercised (phase 1 exit items still open)

- Running a command from inside a packaged app (no UI starts the helper yet). For the
  AppImage this means the helper must start through appimage-builder's exec hooks.
- Windows and macOS builds and runs of `zinc_extension_tests`, and the Windows script
  self-test (`tests/scripts/test_windows_toolchain.ps1`) after the helper changes.
- Whether the hardened runtime without `com.apple.security.cs.allow-jit` costs the helper
  speed (V4 then interprets; the app itself already runs that way).
- Large-selection limits for the UI: with the numbers above, a 1 MiB selection cap is
  reasonable for library-based commands; the SDK guide should steer authors away from
  per-character loops, or a later API could add `string-words`/`string-lines` helpers.

## Recommendation

Adopt BiwaScheme 0.8.3 for the v1 preview. Keep the native-sort shim and polyfill small and
tested, and re-run `zinc_extension_tests` (sandbox allowlist and fixtures) on every
interpreter upgrade. Revisit a native embedded Scheme only if real extensions need
per-character processing of large selections.
