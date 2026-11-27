# Gambit Scheme for Zinc desktop

Proposed implementation plan. Extend [desktop extensions](desktop-extensions.md) and [Scheme REPL cells](scheme-repl.md) with a bundled Gambit runtime and reproducible library imports. Scope the first release to the Linux AppImage, Windows portable and installer packages, and the signed macOS bundle. Mobile clients continue to display the stored code fence.

## 1. Prove the runtime choice

Pin a Gambit release and source checksum, record redistribution notices, and build an experimental helper selectable at build time. Keep Biwa available through the trial. Embed the interpreter in zinc-extension-host and use the existing framed JSON protocols. Run one command per process and keep one interpreter alive per active cell. Reserve stdout for frames and route Scheme output to capped buffers.

Run the existing sort-lines and word-count fixtures and a persistent cell with two evaluations. Compare cold startup, warm evaluation, peak memory, and character-loop performance against [the recorded baseline](../src/extensions/RUNTIME_FINDINGS.md). Measure interpreted source as users will run it. Verify a relocated Windows helper and a signed macOS helper early. Record the results and bundle-size increase before committing to a default switch.

## 2. Establish the restricted execution environment

Treat cell source, extensions, and their dependencies as equally untrusted. Prototype a restricted evaluator with explicit permitted bindings. Cover the reader, macro expansion, module initialization, and evaluation. Disable ambient initialization files, user module paths, automatic downloads, native loading, and access to files, processes, networking, and Gambit internals from user code. An import resolver alone cannot enforce these restrictions. A separate process running as the user can still access their files.

Make containment a release gate. Review the evaluator against Gambit's documented semantics and test denied operations at each evaluation stage. Preserve the parent deadline, Stop, output limits, concurrency limits, and Linux resource caps. Confirm that termination discards the session and applies no edits. If the evaluator cannot enforce the intended restrictions, retain Biwa as the default while evaluating OS isolation on each supported desktop.

## 3. Port Zinc behavior

Implement the adapter behind SchemeRuntime. Reuse app-side capability checks and result validation. Port define-command, selection, replace-selection, message, printing, errors, and help. Keep command bindings out of cells. Preserve source locations and distinguish evaluation errors from session loss.

Run the protocol, runtime, REPL, and QML suites with both helpers. Add cases for repeated definitions, output before errors, string splitting and sorting, numeric results, and emoji indexing. Biwa counts UTF-16 units. Document any intentional language differences and introduce an explicit runtime version for incompatible cells or extensions before enabling them. Keep legacy fences and manifests on their existing semantics until compatibility is demonstrated or migration is explicit.

## 4. Ship one library end to end

Start with a pure Scheme text-processing library used by both a cell and an extension. An extension author declares the library and bundles its resolved sources. A cell author explicitly adds the library to a named environment and imports it on Run. Use the same resolver for both. Library code gets only the bindings available to its caller.

Use Gambit's Git module conventions as an authoring input. Its interpreter provides package install, update, and removal commands. Evaluate those commands in a separate authoring tool with a private package directory. Record every transitive dependency's module name, exact revision, source digest, and license in a lockfile. Validate the complete graph and reject unsupported build hooks, native components, conflicting module names, and unresolved imports. See the [Gambit manual, Modules](https://gambitscheme.org/4.9.7/manual/).

Version the manifest and helper request to carry a validated module table or immutable bundle identifier alongside the entry source. Enforce total byte and file-count limits before evaluation. Stage and verify a new bundle before switching the installed version. A failed update leaves the prior version usable. Keep pinned versions available to environments that reference them.

Persist the cell environment's dependency identities with the note so another desktop can report exactly which libraries are missing. Keep installation and approval local to each device. Opening or syncing a page performs no downloads or evaluation. Explicit installation prepares the environment for subsequent offline runs. Verify two extensions can use different library versions and a synced cell reproduces its result after installing the locked dependencies.

## 5. Package and roll out

Build the interpreter and required Scheme resources with the helper in CMake. Exercise the installed AppImage, Windows portable zip and installer, and notarized macOS bundle on clean machines without Gambit, Git, or a compiler. Verify startup, offline imports, Stop, crash recovery, upgrade, and rollback. Confirm mobile builds omit the runtime.

Ship an opt-in desktop preview first. Switch the default only after all three platforms pass the containment and compatibility gates, the fixtures demonstrate acceptable startup and memory use, and the library workflow works offline. Decide separately whether demand justifies a public catalog or native dependencies. The first milestone delivers a measured runtime decision, the second a compatible restricted helper, and the third reproducible packages.
