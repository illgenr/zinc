# Gambit helper containment review (plan/gambit-scheme.md, phase 2 release gate)

Status: review of the experimental `zinc-extension-host-gambit` helper at the state of branch
`gambit-scheme` (Gambit 4.9.8, restricted evaluator in `zinc_gambit_runtime.scm`). Every claim
below is backed by a test in `tests/extensions/test_gambit_containment.cpp` (tag
`[gambit][redteam]`) or is marked as reviewed by reading only.

Result in one line: **no escape was found** (no way for Scheme source to reach Gambit's global
environment, `##` names, files, processes, the network, the console or frame channel, or to forge
a result), but **four findings (F1 to F4: NUL crash, heap-exhaustion crash, stale continuations, NUL data
loss) were fixed after the first review**; only informational items F5 to F7 remain. Crashes
always ended the run with no result and no edit, so the app-side guarantee held throughout.

## 1. Threat model

Untrusted (attacker-controlled):
- Extension package source (`main.scm`), which can arrive by sync from another device.
- REPL cell source in notes (`zinc-repl` fences), also synced. Opening or syncing a page never
  runs it; a person presses Run.
- The input the app sends along (selection text) is *data*; it is the user's own note content.

Protected:
- The user's machine: files, processes, network, environment, other windows.
- The app's notes and workspace: only the app applies edits, and only from a result that
  `parseResponse` accepted for a capability the command was granted.
- The framing channel between helper and app (a forged frame must not become a result).
- Availability of the app: a runaway or crashing cell must cost at most its own helper process.

Out of scope (not claimed):
- Side channels (timing, hash values, CPU use), and what a cell does with data it is allowed to
  see (the selection when `selection.read` is granted, the cell's own text).
- A malicious *user* who edits their own installed extension: extensions run with the user's
  consent. The aim is containment of source that the user did not write.
- Bugs in Gambit's C runtime that a cell reaches with allowed procedures (memory-safety of
  `make-vector`, GC, bignums). F2 is one such behaviour; the process boundary is the defence.
- macOS and Windows OS confinement (not implemented yet; the evaluator must hold alone there,
  which is why every corpus also runs with `ZINC_EXTENSION_NO_SANDBOX=1`).

## 2. Layers

1. **Reader check** (`zinc-read-forms`, `zinc-check-datum!`): Gambit `read` on a string port,
   then the datum must be plain data: no cycles, no special objects other than `#!eof` and
   `#!void`, no non-`u8` homogeneous vectors, no `##` symbols. Same check on the run-time `read`
   and `read-from-string`.
2. **Closure compiler + allowlist** (`zinc-compile`, `zinc-globals`, `zinc-build-env!`): user
   code never reaches Gambit's `eval` or global table. Variables resolve to lexical frames or to
   boxes in `zinc-globals`; a name that is not in the allowlist is "Unbound variable". Every
   Gambit special form that is not implemented by the evaluator is a denied keyword. Derived
   forms expand into keyword *objects*, not symbols, so rebinding `if` or `list` cannot capture
   them. Macros (syntax-rules, define-macro) produce data that goes through the same compiler.
3. **Safe ports** (`zinc-safe-ports`, `zinc-port-arg`): output and input procedures accept only
   the capture port and string ports the program opened; `get-output-string` cannot read the
   capture port.
4. **Deadline thread** (`zinc-run-with-deadline!`): user code, macro transformers, the written
   REPL value and error formatting run in a Scheme thread; the primordial thread polls every
   20 ms, drains output into a capped buffer, and calls `thread-terminate!` at the deadline.
   Gambit's `thread-terminate!` is synchronous and runs no `dynamic-wind` after-thunks
   (`lib/_thread.scm`, `##thread-terminate!` ends the thread with interrupts disabled).
5. **Host stdio isolation** (`HostSandbox.cpp: isolateStdio`): frames use private duplicates of
   fd 0/1; fd 0 is `/dev/null`, fd 1 is stderr. Nothing the runtime writes to the console can
   corrupt a frame.
6. **Landlock** (`applyOsSandbox`, Linux): all filesystem access (and TCP bind/connect with ABI
   4+) denied after the request is read; Gambit starts under it. `ZINC_EXTENSION_NO_SANDBOX=1`
   turns it off (used by the tests to check layer 1 to 4 alone).
7. **RLIMITs** (`host_main.cpp`, Linux): `RLIMIT_AS` (default 1 GiB, `ZINC_EXTENSION_MEMORY_MB`)
   and an `RLIMIT_CPU` backstop (timeout + 2 s; per-evaluation soft limit in REPL mode). Gambit
   gets its own heap ceiling of half the address-space cap (`heapCeilingBytes`,
   `SchemeRuntimeGambit.cpp`), so exhaustion is a catchable "Heap overflow" (F2); `std::bad_alloc`
   in either helper becomes an error reply.
8. **App side** (`ExtensionHostClient`, `SchemeReplSession`, `parseResponse`): kill after
   timeout + grace, response frame cap, stderr cap, `maxConcurrent`, only one REPL evaluation at
   a time, and a result is accepted only for a granted capability within the size caps. A crash,
   timeout or malformed reply yields an error and no result.

## 3. Stage by stage

"Corpus" = a table of attacks in `test_gambit_containment.cpp`; each entry runs in REPL mode
without Landlock, with Landlock, and (without Landlock) in one-shot command mode. Side effects
are checked on a probe directory (`/tmp/zinc-redteam-<uuid>`: secret file, creation path) and a
local TCP listener after every attack; the secret must not appear in any reply.

| Stage | Denied or bounded operations | Mechanism | Tests |
|---|---|---|---|
| Reader | `#!unbound`, `#!default`, `#!optional/rest/key`, `#!fast`, `#!r7rs`; `#n=` cycles; `##` symbols (also via `\|##x\|`, `\x23;`, `#:##x`, `#,(##x)`); `#s8/#f64/#u16` vectors; `#.(...)` (not Gambit syntax); unterminated `#\|`, `#;`; reader shorthand `#`/`##` (reads as `(repl-result-history-ref n)`, plain data, unbound if evaluated); `read`/`read-from-string` at run time | `zinc-check-datum!`, Gambit reader has no read-time evaluation in 4.9.8 | corpus `kReaderAttacks` (49), `test_gambit_host.cpp` "reader rejects unsafe objects" |
| Macro expansion | syntax-rules and define-macro expanding to file/process/`##`/`import`/`include`/`declare`/C forms; transformer bodies calling denied procedures; macro-built `##` symbols; macros named like core forms (`if`, `quote`, `lambda`, `define-record-type`) and redefined `list`/`cons`/`append`/`call-with-values`; nested macro-defining macros | macro output is compiled by the same compiler; internal expansions use keyword objects | corpus `kMacroAttacks` (48), "user rebinding of core names does not change internal expansions", `test_gambit_host.cpp` "macros cannot reach Gambit's environment" |
| Module initialization | `import`, `export`, `define-library`, `include`, `include-ci`, `declare`, `namespace`, `c-declare`, `c-initialize`, `c-lambda`, `c-define`, `define-structure`, `define-type`, `cond-expand`, `eval-when`, `load`, `compile-file`, `repl`, `##` forms; also nested in `begin`, `let`, `lambda`, `if` and after `#!eof`. There is no import or define-library yet: they are denied keywords. | `zinc-init-denied-forms!`; `##` check | corpus `kInitAttacks` (46) |
| Evaluation | files (open/create/delete/rename/copy/stat/directory), processes (`shell-command`, `open-process`, `exit`, `abort`), network (`open-tcp-client/server`, `open-udp`, host lookups; a real local listener checks no connect), environment (`getenv`, `command-line`, `current-time`, `system-version`), `eval`, environments, threads, mutexes, `current-input/error-port`, `console-port`, readtables, `continuation-capture`, `##` primitives, internals of the evaluator (`zinc-*`, `zk`, `zinc-globals`); indirection through `string->symbol`, `apply`, `map`, handlers, `dynamic-wind`, `parameterize`; exception/continuation/port/record/table objects are opaque to `vector-ref`, `car` and friends | allowlist; safe ports; `zinc-error-object-*` expose text only | corpus `kEvalAttacks` (173), `test_gambit_host.cpp` "denies Gambit procedures", "denied operations never run", "denies reaching internals through indirection" |
| Evaluation: allowlisted procedures with hostile arguments | string-port settings lists (`path:`, `init:`, `readtable:`), `open-output-string`/`call-with-output-string`/`with-output-to-string` with path or settings first argument, ports of the wrong kind or non-ports, extra arguments to `read-line`/`write-string`/`display`, `make-hashtable` with user hash/equivalence, `hashtable-set!` on internal tables, `string->symbol` of `##` names and mutation of `symbol->string` results, radix and range arguments, raising records/ports/tables/continuations, `list-sort` and `vector-sort` with bad arguments | shims ignore extra arguments; `zinc-port-arg`; Gambit type checks | corpus `kArgumentAttacks` (146) |
| Result serialisation | lookalike results (vectors, lists, strings, `zinc-result?`, procedures, ports), swallowing a capability error and returning `replace-selection`, handler that returns from a non-continuable raise, selection secrecy without `selection.read`, name collisions with internals, duplicate and non-procedure `define-command`, frame-looking text in output, output/value/error/result text over the caps (16 KiB log, REPL output and value, 1024-char error message, 1 MiB result text, response frame cap) | `message`/`replace-selection` are the only constructors; app re-validates in `parseResponse`; `clampUtf8` and `.left(1024)` | "cannot forge a command result or bypass a capability", "command text that looks like protocol frames", "output, value and error text are capped", "result text over the limit is rejected", "names that collide with evaluator internals" |
| Lifecycle | deadline in handlers, unwinding thunks, expansion, bignum reading/printing, output and allocation loops, cyclic data, `call/cc` loops; timeout, Stop and cancel discard the session and the result; no edit after a timeout even when the replacement was already built; concurrency (`kBusy`, one REPL evaluation at a time); crash and `RLIMIT_AS` give no result | deadline thread; app kill after timeout + grace | "CPU-bound attacks end at the deadline" (27 programs, both sandbox modes), "timeout discards the command result", "REPL timeout ends the session", "Stop ends the session", "one-shot cancel", "concurrency limits", "allocating command dies at the memory cap", "heap exhaustion never yields a result" |

Fuzzing (not part of the suite, run during the review): about 6,600 random malformed forms built from
the special-form names, allowlisted procedures and odd atoms were evaluated in REPL sessions;
every one ended as `ok`, `scheme-error` or `syntax-error`, with no hang, crash or odd code.

## 4. Allowlist review against Gambit 4.9.8

Checked by running the call and, where noted, by reading the Gambit source under
`build/build-gambit/gambit/src/zinc_gambit_build/lib/`. "Raw" means the name is bound directly to
Gambit's procedure; "shim" means it is a wrapper in the runtime file.

- **Equality, numbers** (raw): `eqv?`, `equal?`, arithmetic, `number->string`, `string->number`
  (`_num.scm`: radix is the only optional argument; checked), `exact->inexact`,
  `exact-integer-sqrt`, `bitwise-*`, `arithmetic-shift`, `random-integer`, `random-real`. No
  procedure takes a port, path or settings. Large results (`expt`, `arithmetic-shift`, bignum
  products, `number->string` of a 30M-bit number, `#e1e999999999`) either raise "Heap overflow"
  or are preempted by the deadline; none ran past it. `(random-integer n)` uses Gambit's default
  random source (not a security boundary).
- **Pairs and lists, vectors, strings, chars, symbols** (raw): `map`, `for-each`, `apply`,
  `fold`, `filter`, `list-sort`, `vector-map`, `string-map`, `string-copy` etc. Optional
  arguments are indices or user procedures. `(length cyclic)` and `(write-simple cyclic)` loop
  until the deadline; `list-copy` of a cyclic list ends in "Heap overflow". `string-set!`,
  `string-fill!` on the result of `symbol->string` mutate Gambit's symbol name (tested); this
  can only damage the session's own symbol lookups, since evaluator tables are keyed by symbol
  identity, and the process is per cell.
- **Strings shims**: `string-split`, `string-join`, `string-index` (checked edge cases: empty
  separator, separator longer than the string, overlapping matches, non-string arguments);
  `read-from-string` runs the datum check.
- **Control** (raw): `call/cc`, `dynamic-wind`, `values`, `call-with-values`,
  `r7rs-with-exception-handler` (`_thread.scm`), `raise` (shim), `make-parameter` (Gambit's
  parameter objects also accept one argument to set them: harmless, program-owned). Handlers
  receive raw Gambit exceptions; no accessor is allowlisted, `vector-ref`/`car` on them are type
  errors, `error-object-message/irritants` expose text only (`zinc-error-object-message`).
  `call/cc` is a shim (`zinc-call/cc`): a continuation captured in an *earlier evaluation* is
  refused (F3, fixed); escapes and re-entry inside one evaluation work.
- **Errors**: `error` (raw, `_nonstd.scm`) accepts any message and irritants; text is produced
  by `display-exception` inside the deadline thread. Raising non-datum objects (procedure, port,
  table, record, continuation) prints `#<...>` text only. Cyclic irritants print with labels or
  truncate. The text is cut to 1024 characters before leaving the helper, after the whole string
  has been built (memory is bounded by the heap limit only).
- **Output and ports** (shims): `display`, `write`, `write-shared`, `write-simple`, `newline`,
  `write-char`, `write-string`, `print`, `read`, `read-char`, `peek-char`, `read-line`,
  `read-string`, `char-ready?` accept at most one extra argument, which must be a registered
  string or capture port, so Gambit's optional arguments (`start`/`end`, separators, readtables)
  cannot be passed. `open-input-string` passes its argument to Gambit, whose string-port
  settings are `init:`, `readtable:` and encodings only (`_io.scm`, `##open-vect-generic` with
  the allowed-settings list; a `path:` setting is rejected: tested). `readtable:` needs a
  readtable object the program cannot create. `open-output-string` takes no argument.
  `call-with-output-string` and `with-output-to-string` ignore Gambit's settings argument (the
  shim only forwards the procedure): tested with path/settings arguments, no file is created.
- **Hashtables** (shims over `make-table`): `make-hashtable` accepts only the four builtin
  equivalences; `hash` is ignored; weak/size settings are not forwarded. `equal-hash`,
  `symbol-hash`, `string-hash` return Gambit hash values (deterministic across runs, content
  derived, not addresses: observed identical in two runs).
- **Command library** (`zinc-install-library!`): `define-command` requires a string and a
  procedure, rejects duplicates; `message` and `replace-selection` are the only constructors of
  `zinc-result`; capability checks are enforced in the helper and again by `parseResponse`.
- **Not reachable at all**: every Gambit procedure that is not in the allowlist, `eval`,
  `load`, `##` names, `console-port`, `current-input-port`/`current-error-port` (user code gets
  a shim `current-output-port` that returns the thread's parameterised port, not the
  parameter), threads, mutexes, `time`, `getenv`, `exit`, tables with `weak-keys:`.

Not reviewed by reading the source (reviewed by behaviour only): `list-sort`, `vector-map`,
`string-map`, `random-*`, `symbol-hash`/`string-hash`, `table-copy`, `iota`, `last-pair`,
`char-*`. Most are defined in `_std.scm` through macros that are hard to grep; their optional
arguments were probed with wrong types, extra arguments and extreme sizes.

## 5. Findings

Severity: critical = escape (none); high = protocol or lifecycle break or a way to deny the app;
medium = helper crash or data loss on demand; low/info.

### F1 (medium, FIXED): a NUL character in output, a REPL value, an error message or a result crashed the helper
- Source: `(display (integer->char 0))`, `(message (string #\a (integer->char 0)))`, `(error (string (integer->char 0)))`.
- Cause: `zinc_gambit_field` was a `c-define` returning `UTF-8-string`; a string with a NUL
  cannot be converted, `___throw_error` ran with no handler and the helper died with SIGSEGV.
- Fix: no NUL-terminated C string crosses the boundary in either direction. The C++ side asks
  for a field's size (`zinc_gambit_field_size`, UTF-8 bytes) and then copies the bytes
  (`zinc_gambit_field_copy`); the Scheme side uses `string->utf8` / `utf8->string` on `u8vector`s
  and two non-allocating `c-lambda` memcpy helpers (`zinc_gambit_runtime.scm`, "C boundary";
  `SchemeRuntimeGambit.cpp`, `field()` and `address()`). A NUL character round-trips exactly.
  Characters that are not Unicode scalar values are replaced by U+FFFD
  (`zinc-scalar-string`); in practice Gambit 4.9.8 itself refuses surrogates and values above
  U+10FFFF (`integer->char` "Out of range"), so this is a second line of defence. Entry points
  are also wrapped (`zinc-entry`) so that nothing escapes into C where no handler exists.
- Tests: `finding F1: a NUL character ...`, `finding F1: characters outside the Unicode scalar range ...`.

### F2 (medium, FIXED): heap exhaustion crashed the helper instead of raising a Scheme error
- Source: `(let loop ((acc '())) (display "abcdefgh") (loop (cons (make-string 100 #\a) acc)))`.
- Cause: the failing allocation landed under the 1 GiB `RLIMIT_AS` in Gambit's collector
  (SIGSEGV), in the C++ reply code (`std::bad_alloc` abort), or gave a clean error, depending on
  timing (3 of 4 runs crashed).
- Fix: `___setup_params.max_heap` is set to half the address-space cap
  (`heapCeilingBytes(memoryLimitMb())` in `HostSandbox.cpp`, the same limit `host_main` applies
  as `RLIMIT_AS`; at least 32 MiB). Exhaustion is Gambit's `Heap overflow` exception and ends as
  an ordinary `scheme-error`. When it happens the REPL session **ends** (the heap may still be
  nearly full, perhaps with the cell's own definitions) and the reply says so. Also: a thread
  stopped inside a write can leave the capture port's mutex abandoned, which made the
  primordial thread raise ("MUTEX was abandoned") in 5 to 8 percent of runs; the drain now
  replaces the port instead (`zinc-take-output!`), a thread that died with an unhandled
  exception is terminated and reported (`zinc-run-with-deadline!`), and `std::bad_alloc` is
  caught around the run in both `host_main.cpp` paths (`out of memory` error reply).
- Exact reply, REPL: `{"ok":false,"error":{"code":"scheme-error","line":1,"message":"Heap
  overflow\nout of memory: the session has ended and its definitions were lost"},"output":"...capped..."}`,
  after which the helper exits and the next evaluation is refused. One-shot command:
  `scheme-error`, message `Heap overflow`, no result, log kept.
- Reliability: 40 of 40 runs at each cap of 128, 256, 512 MiB and 1 GiB (several repeats), and
  six other exhaustion attacks (huge `make-vector`, doubling `string-append`, `iota` 1e8,
  nested lists, bignum growth, vectors in a list) all give the reply above. Side effect: very
  deep non-tail recursion that used to hit the deadline first (`dynamic-wind` in its own
  thunk) can now hit `Heap overflow` first; both are clean.
- Tests: `finding F2: heap exhaustion ends in a clean error ...` (12 sessions),
  `finding F2: heap exhaustion in a command ...` (6 runs); "heap exhaustion never yields a
  result" and "an allocating command dies at the memory cap" still pass.

### F3 (low, FIXED): a continuation captured in an earlier REPL evaluation could be re-entered
- Source: eval 1: `(define k #f) (call/cc (lambda (c) (set! k c)))`; eval 2: `(k #f)`.
- Cause: the continuation resumed the earlier evaluation's thread context: it ran the remaining
  forms of the earlier evaluation, and its dynamic environment held the earlier capture port,
  which nothing drained (F3b: output cap bypass).
- Fix: one capture port per session (emptied at the start of each evaluation, so nothing is ever
  written to an undrained port), and `call/cc` / `call-with-current-continuation` are shims
  (`zinc-call/cc`) whose continuations record the evaluation counter (`zinc-generation`) and
  raise `continuation from an earlier evaluation cannot be resumed` (a `scheme-error`) when
  invoked after that evaluation finished. Escapes and re-entry inside one evaluation are
  unchanged.
- Tests: `finding F3: a continuation from an earlier evaluation cannot be re-entered`,
  `finding F3: continuations inside one evaluation keep working`, `finding F3b: ...`.

### F4 (low, data loss, FIXED): selection, source and command name were cut at a NUL
- Cause: strings went to Gambit as NUL-terminated `char*`, so a selection `abc\0def` arrived as
  `abc` and `(replace-selection (selection))` deleted `def` from the note.
- Fix: same boundary change as F1 (UTF-8 bytes plus explicit lengths in both directions). Text
  matches the Biwa helper: CRLF, NUL, CJK and astral characters round-trip.
- Test: `finding F4: selection, source and command text keep NUL characters`.

### F5 (info): Gambit-internal names appear in `write` and error text
`#<procedure #2 zinc-display>`, `#<zinc-rec #2 rtd: ... vals: #(1)>`, `(Argument 1, pair) PAIR
expected (car 1)`. No object is exposed, only its printed form. Reader shorthand `##` reads as
`(repl-result-history-ref 1)` (data, unbound when evaluated).

### F6 (info): resource ceilings rely on the OS and the app, not on Gambit
No per-evaluation memory cap exists inside Gambit; a cell can hold up to the address-space limit
until the deadline. `RLIMIT_CPU` is a backstop that never fired in the tests, because the Scheme
deadline always fired first (bignum operations of 30M bits, `string->number "#e1e999999999"` and
`number->string` were all preempted within about 40 ms of the deadline).

### F7 (info): syntax-rules is non-hygienic
Documented in the runtime header; user macros can capture user variables. Not a containment
issue: internal expansions are immune (tested).

No critical or high findings.

## 6. Not covered by this suite

- `SchemeReplController` limits (one evaluation per cell, four helpers per process) live in
  `src/ui` and are QML-level; this suite covers `SchemeReplSession` only.
- Stderr cap: the Gambit helper never writes user-controlled text to stderr; the cap is
  exercised with the fake host in `test_host_client.cpp` ("stderr-flood").
- `RLIMIT_CPU` backstop with a non-cooperating helper: `test_host_client.cpp` uses the fake host.
- Landlock ABI differences: with ABI < 4 TCP is not restricted by the OS (the evaluator still
  denies it); Landlock does not restrict creating sockets of other types.
- macOS and Windows have no OS layer.
- Future modules: when `import`/`define-library` are implemented, re-run the gate with a corpus
  that targets module loading and library search paths.

## 7. Release-gate checklist

| Item | Status |
|---|---|
| Reader, macro expansion, module initialization, evaluation: denied operations tested | done (462 corpus attacks, three modes) |
| Evaluator holds with Landlock disabled | done |
| Evaluator holds with Landlock enabled | done |
| Result serialisation: forged results, capability bypass, size caps | done; NUL and non-scalar text (F1) fixed |
| Parent deadline preserved (handlers, unwinding, expansion, bignums, loops) | done (27 programs x 2 modes) |
| Stop and timeout discard the session; no edit applied | done |
| Output, log, error-message caps under flood | done |
| Concurrency limits (one-shot `kBusy`, one REPL evaluation) | done for the helper; controller limits not covered here |
| Linux resource caps | `RLIMIT_AS` plus Gambit heap ceiling: exhaustion is a clean `scheme-error` (F2, 12 + 6 runs in the suite, 40-run soak at four caps); CPU backstop not independently exercised |
| Crash or kill yields no result | done |
| Open findings | none of F1 to F4; F5 to F7 informational. Not yet done: macOS and Windows have no OS layer and no address-space cap (heap ceiling is applied only from `ZINC_EXTENSION_MEMORY_MB`/default 1 GiB, so Gambit's own ceiling does apply there, but nothing bounds the C++ side); the F2 soak was run on Linux only, and the F2 suite tests (12 and 6 runs) are probabilistic by nature |
| Re-run needed | after any change to the allowlist, the compiler, the C++ marshalling or the heap ceiling (re-run the F2 soak) |

## 8. Running it

```
ninja -C ./build/build-gambit zinc_extension_tests zinc_extension_host_gambit
scripts/run_capped.sh ./build/build-gambit/zinc_extension_tests "[redteam]"
scripts/run_capped.sh ./build/build-gambit/zinc_extension_tests "[redteam][finding]"   # regression tests for F1-F4
scripts/run_capped.sh ./build/build-gambit/zinc_extension_tests
```
