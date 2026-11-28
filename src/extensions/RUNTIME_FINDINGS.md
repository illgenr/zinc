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
- Declarative UI (both runtimes, same names and same wire data; see "Declarative UI" in
  `plan/desktop-extensions.md`): `(show-dialog title element ...)`, `(update-panel 'panel element ...)`,
  `(set-status 'item text)`, `(effects result ...)`; elements `ui-text ui-heading ui-code ui-list
  ui-table ui-button ui-input ui-textarea ui-choice ui-checkbox ui-submit`; answers
  `(dialog-button)`, `(dialog-input)`, `(dialog-value 'id)`. They only build data: the host
  validates every result again and draws it. Procedures that make a result check the matching
  `ui.*` capability (`capability-denied`). Differences: Biwa builds the wire object in
  JavaScript; Gambit builds it in Scheme (`zinc-obj` records, a small JSON writer) and returns
  its JSON text as a `wire` result, which the helper parses back; dialog answers reach Gambit as
  `button;id|s|hex(value);id|b|1` (text hex-encoded so any character survives). Parity tests:
  `zinc_extension_tests "[ui]"`.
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
- **Linux sandbox (phase 2):** after the request is read (one-shot) or the REPL is constructed,
  the helper sets `PR_SET_NO_NEW_PRIVS` and applies a Landlock ruleset that handles every
  filesystem right of the running ABI (plus TCP bind/connect at ABI 4, abstract UNIX sockets and
  signals at ABI 6) with no allow rules. Measured on kernel 6.12 (ABI 6): open, create and
  loopback connect all fail; Qt/QJSEngine needed nothing from the filesystem after startup.
  Kernels without Landlock run unrestricted. `ZINC_EXTENSION_NO_SANDBOX=1` disables it. No
  seccomp filter yet (it would additionally cut `socket`, `ptrace`, `execve`). Independently on
  all platforms, frames travel on private dups of stdin/stdout and fd 0/1 point at null/stderr.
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

## Gambit 4.9.8 trial (plan/gambit-scheme.md, phase 1)

Measured 2026-11-27 on Linux x86_64 (Debian 13, AMD Ryzen AI 7 350, 16 threads, 30 GB), Qt
6.10.1 `gcc_64`, Release build (`build/build-gambit`, `-DZINC_BUILD_TESTS=ON
-DZINC_GAMBIT_HELPER=ON`). Biwa = `zinc-extension-host`, Gambit = `zinc-extension-host-gambit`
(interpreted source via `eval`, as users will run it; not compiled; at the time of this trial the helper was not yet full access, see the trust model below). Both helpers
run the same `host_main.cpp` and wire protocol. Default 1 GiB `RLIMIT_AS` for every run
(`ZINC_EXTENSION_MEMORY_MB` unset).

Reproduce (driver speaks the frame protocol directly; inputs from a fixed seed, every result
checked; peak RSS is the child's own `ru_maxrss` from `os.wait4`):

```bash
scripts/run_capped.sh python3 -I scripts/bench_extension_hosts.py \
  --host build/build-gambit/bin/zinc-extension-host \
  --host build/build-gambit/bin/zinc-extension-host-gambit
```

Cold one-shot (spawn to response, median of up to 5; a run over 5 s is not repeated):

| Workload | Biwa time | Biwa RSS | Gambit time | Gambit RSS |
| --- | --- | --- | --- | --- |
| Trivial command | 35 ms | 31 MB | 7 ms | 31 MB |
| Sort, 44 000 lines (946 KiB) | 363 ms | 152 MB | 105 ms | 85 MB |
| Word count, char loop, 44 KiB | 2.0 s | 106 MB | 27 ms | 31 MB |
| Word count, char loop, 64 KiB | 3.0 s | 114 MB | 27 ms | 31 MB |
| Word count, char loop, ~1 MB | killed (SIGSEGV at the 1 GiB cap) | 950 MB | 330 ms | 129 MB |
| Tail-recursive loop, 100 000 | 1.9 s | 45 MB | 18 ms | 31 MB |
| Tail-recursive loop, 10 000 000 | timeout (60 s) | 45 MB | 1.2 s | 31 MB |
| `(length (iota 10000000))` | 2.7 s | 901 MB | 191 ms | 362 MB |

REPL (`--repl`; startup = spawn to first reply; eval 1 and eval 2 are the same expression in the
same process):

| Workload | Biwa startup / eval 1 / eval 2 / RSS | Gambit startup / eval 1 / eval 2 / RSS |
| --- | --- | --- |
| Tail loop 100 000 | 36 ms / 1893 ms / 1705 ms / 43 MB | 8 ms / 11 ms / 12 ms / 31 MB |
| Char loop 44 KiB | 35 ms / 1926 ms / 1927 ms / 95 MB | 7 ms / 14 ms / 14 ms / 31 MB |
| `(define x 41)` then `(+ x 1)` | "42" | "42" |

- Biwa's numbers match the baseline above (the sort row, 363 ms, includes the 20 ms bootstrap and
  spawn; the baseline timed only the run). No warm-up effect on either engine: the second
  evaluation costs the same as the first.
- Gambit's char loop is 75 to 135 times faster than Biwa's (10 M tail-call iterations in 1.2 s, about
  8 M/s; a 1 MB selection takes 0.33 s, where Biwa dies). The sort speedup is smaller (3.5
  times) because both sort natively or in C.
- Gambit's memory floor (31 MB) equals Biwa's trivial run (probably Qt's own footprint; not broken down).
- The sort workload is capped at 1 MiB by the protocol (`kMaxSelectionBytes`), so 44 000 lines
  need lines shorter than the baseline's.

### Sizes

| | Biwa helper | Gambit helper |
| --- | --- | --- |
| Unstripped | 209 752 B | 10 727 128 B |
| Stripped | 187 800 B | 9 304 224 B |
| Links | Qt6Core, Qt6Qml, Qt6Network (+ krb5, brotli via Network) | Qt6Core only; `libgambit.a` is static |

- Gambit sits beside Biwa: +9.3 MB per platform (stripped Linux). Replacing Biwa would remove
  its 188 KB but nothing else, since the app already ships Qt6Qml and Qt6Network. Gambit alone
  would not need them for the helper.
- Not measured: Windows (MinGW) and macOS sizes, compressed installer size.

### Language differences (Biwa to Gambit, phase 3)

Trust model: Gambit is the FULL-ACCESS runtime and Biwa the contained one. The Gambit helper
runs source through Gambit's real `eval` in the interaction environment (phase 2 of the plan
replaced the earlier restricted evaluator and deleted `CONTAINMENT.md` and its containment
tests; they remain in git history). Code can read and write files, run `shell-command`, open
TCP connections, use `##` names, `load` and `import`. Landlock is skipped for Gambit only
(`--selftest-sandbox` reports `full-access runtime`); stdio isolation, the address-space cap
and the Gambit heap limit stay. Nothing runs when a page opens or syncs. Zinc adds `print`,
`help`, `string-split` and `string-join` everywhere and the command API (`define-command`,
`selection`, `replace-selection`, `message`, `command-name`) in one-shot runs only. The
"contained" and "restricted evaluator" claims elsewhere in this file describe the phase 1
trial or the superseded phase 2 prototype and no longer apply to Gambit. Differences from
Biwa that are not in the table: Gambit 4.9.8 top-level `syntax-rules` is NOT hygienic;
`define-library` evaluates but the library is not importable in the same session; `import` of
bundled libraries (`(srfi 1)`, `(scheme base)`) works. Errors are Gambit's own
display-exception text with the line of the failing form; an error inside a command
procedure reports the `define-command` line (Biwa: the line of the innermost named top-level
procedure's definition, else the `define-command` line).
The parity suite (`tests/extensions/test_runtime_parity.cpp`) runs the same cases on
both helpers; the differences below are intentional or inherent, and all are tested.

| Case | Biwa | Gambit |
| --- | --- | --- |
| `(expt 2 100)` | `1.2676506002282294e+30` (doubles only) | `1267650600228229401496703205376` (bignums) |
| `(/ 1 3)` | `0.3333333333333333` | `1/3` (exact rationals) |
| `(/ 1. 3)` | `0.3333333333333333` | `.3333333333333333` (no leading 0) |
| `(* 1.5 2)` | `3` | `3.` |
| `(sqrt -4)` | `+nan.0` | `+2i` |
| `exact->inexact`, `exact` | unbound | available |
| `(string-split "b,a,c" #\,)` | error (separator must be a string) | `("b" "a" "c")` |
| `(string-length "😀")`, `"a😀b"` | 2, 4 (UTF-16 units) | 1, 3 (code points) |
| `(string-ref "a😀b" 1)` | a lone surrogate | `#\😀` |
| `substring` indices | UTF-16 units | code points |
| Error wording | `unbound symbol`, `bad 42 [error]` | `Unbound variable`, `bad 42` |
| Heap exhaustion | helper killed at the address-space cap (`helper-failed`) | catchable `scheme-error` "Heap overflow"; a REPL session ends |
| `format`, `string-concat`, `vector-push!` | bound | unbound |
| `let1`, `dotimes`, `inc!`, `dec!`, `map-with-index`, `intersperse`, `hashtable-*` | bound | bound |

- `string-split` with a string separator, `string-join`, `list-sort` and list round trips agree.
- R7RS `sort` is unbound on both; use `list-sort`.
- `replace-selection` round-trips an emoji selection unchanged on both.

Same on both: a repeated `define` replaces the earlier one; defining a command twice is an
error; output printed before an error is kept; a `scheme-error` keeps a REPL session, a
timeout ends it (definitions lost, next evaluation starts fresh); the command bindings
(`define-command`, `selection`, `replace-selection`, `message`) are unbound in cells; `(help)`
and `print` (display each argument, then a newline) work; error codes agree and load-time
errors and REPL forms report the line of the failing top-level form.

Error lines inside command procedures are no longer 0 (see above).

Because the dialects differ, the runtime is explicit. Manifests carry an optional
`"runtime": "biwa" | "gambit"` (absent means Biwa), and REPL cells use the fence language
`zinc-repl` (Biwa, the legacy fence, unchanged) or `zinc-repl-gambit` (Gambit). Legacy
fences and manifests keep Biwa semantics; nothing is migrated automatically.

### Not yet verified

- Relocated Windows helper and signed/hardened macOS helper (static `libgambit.a` builds,
  notarization); sizes there.
- The memory cap in place of `RLIMIT_AS` behaviour on Windows and macOS, and per-OS timeout
  behaviour (Linux is covered by the session lifecycle tests).
- Compiled (rather than interpreted) extension code: out of scope.

### Phase 1 status

On Linux the Gambit helper passes the sort-lines and word-count fixtures and a persistent REPL
cell, starts in 7 ms against 35 ms and runs per-character Scheme 75 to 135 times faster,
which removes the char-loop limit recorded above (a 1 MB selection runs in 0.33 s). It
costs about 9.3 MB of binary per platform and its Scheme dialect differs from Biwa's (list
above). It is not contained and is no longer meant to be: it is the full-access runtime (trust
model above), and Biwa stays the default.

### Phase 3 status

The Gambit adapter is behind `SchemeRuntime` and selected per manifest or per cell (above).
The parity suite, `zinc_extension_tests "[parity]"` (19 cases), runs the same cases against
both helpers and pins the intentional differences; the protocol, runtime, REPL and QML suites
run with both. Open: the relocated Windows and signed macOS helpers (still unverified), Gambit extension
command approval (plan phase 5, deferred until a menu dispatches extension commands), and
the default, which stays Biwa.
