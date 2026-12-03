# Gambit Scheme runtime (preview, not vendored)

Gambit is the full-access alternative to the BiwaScheme runtime (`plan/gambit-scheme.md`); Biwa stays the contained default. It is
**not** checked in: `cmake/ZincGambit.cmake` downloads the pinned release and builds it into the
build tree when `ZINC_GAMBIT_HELPER` is ON (the desktop default; always OFF on Android and iOS). Biwa
(`third_party/biwascheme/`) stays the default and is unaffected.

- Version: Gambit v4.9.8 (Marc Feeley et al.), `https://gambitscheme.org/latest/gambit-v4_9_8.tgz`
- Tarball SHA-256: `15738206b4d3b313bb395a8620feabd357d50d6539e825e18e6f9b25998ed373` (17 MB;
  checked by CMake `URL_HASH`, also when `ZINC_GAMBIT_SOURCE_TARBALL` is used)
- License: dual Apache-2.0 / LGPL-2.1, at the user's choice. The tarball ships both texts
  (`LICENSE-2.0.txt`, `LGPL.txt`); copies are here as `LICENSE-APACHE-2.0` and
  `LICENSE-LGPL-2.1`. Binaries that link `libgambit.a` must ship these two files (and Gambit's
  copyright notice, "Copyright (c) 1994-2023 by Marc Feeley, All Rights Reserved"). If the
  LGPL option were chosen, static linking would also require offering the relinkable objects;
  Apache-2.0 has no such requirement, so choose Apache-2.0.

## What is built

Configure (run inside the extracted sources, which sit under `<build>/gambit/src/`; the release
tarball does not support out-of-tree builds):

```
CC=<CMAKE_C_COMPILER> CFLAGS=-O2 ./configure --prefix=<build>/gambit/install --enable-shared --disable-absolute-shared-libs --enable-pic
make -j<cores> && make install
```

- `--enable-shared --disable-absolute-shared-libs` (when `ZINC_GAMBIT_SHARED=ON`, default on Linux/macOS): builds `libgambit.so`/`libgambit.dylib` and `libgambitgsi.so`/`libgambitgsi.dylib` so `zinc-extension-host-gambit` and `gsi` share one copy of the Gambit runtime instead of linking static `libgambit.a` twice. On Windows/MinGW (where `ZINC_GAMBIT_SHARED` defaults to `OFF`), `--disable-shared` builds static `libgambit.a`.
- `--enable-pic`: position-independent objects (PIE-safe).
- Everything else is default: interpreter with `eval`, bignums/ratnums/flonums, Unicode strings
  (4-byte chars), `syntax-case`/R7RS libraries, C target only. `--enable-single-host` was not used
  (slower build, no need). `--enable-default-runtime-options` was tried and rejected: the
  build's own `gsc` runs inherit it and the build fails.

Used downstream: `<build>/gambit/install/include/gambit.h`, `.../lib/libgambit.{so,dylib}` (about 11 MB stripped; or `libgambit.a` when `ZINC_GAMBIT_SHARED=OFF`), `.../bin/gsi` + `.../lib/libgambitgsi.{so,dylib}`, and the
host tool `.../bin/gsc` (build time only, never shipped). System libs: `-lm -ldl -lpthread
-lutil`. `libgambitgsc` (the compiler library) is built but never staged or shipped. Note: if Apache-2.0 is chosen from Gambit's dual Apache-2.0 / LGPL-2.1 license, shipping the shared `libgambit` (and `LICENSE-APACHE-2.0` / `LICENSE-LGPL-2.1` alongside `gambit/`) satisfies both license options cleanly.

Recipe for a Scheme glue file (`zinc_gambit_add_scheme()`): `gsc -f -c x.scm` gives `x.c`;
`gsc -f -link -o x_.c x.c` gives the link file whose entry point (`___LNK_<name>__`, each `_`
doubled, e.g. `___LNK_zinc__gambit__glue__`) is passed as `setup_params.linker`. C++ then calls
`___setup_params_reset`, `___setup`, `c-define`d functions, `___cleanup`. The generated C is
compiled with `-D___LIBRARY`.

## Startup behaviour (what reads the environment)

- `GAMBOPT` and the `-:` options are parsed only by `___main` (`lib/main.c`). An embedder that
  calls `___setup` directly never reads them.
- `~/.gambini` is the REPL/`gsi` initialization file; it is not read by an embedded `___setup`.
  `strace -e trace=file` of the smoke test shows no file access beyond the loader. Build-time
  `gsc` runs use `-f` (skips `~/.gambini`) and unset `GAMBOPT` (CMake 3.24+).
- Intentionally reachable (full access, no containment): `load`, `include`, `open-*-file`,
  `shell-command`, `##` primitives, `~~` path expansion, `import` and TCP. The helper uses
  Gambit's real `eval`, and the Gambit helper applies no Landlock ruleset (stdio isolation and
  the memory caps stay). Per-session `init.scm` (`~/.config/Zinc/Zinc/init.scm` on Linux,
  `ZINC_GAMBIT_INIT`, `ZINC_GAMBIT_NO_INIT=1`) is loaded by the helper, not by Gambit's
  `~/.gambini`.

## Build offline

```
cmake -S . -B build/build-gambit -G Ninja -DZINC_GAMBIT_HELPER=ON \
    -DZINC_GAMBIT_SOURCE_TARBALL=/path/to/gambit-v4_9_8.tgz
```

Needs a C compiler, `make`/`gmake` and a POSIX shell (Linux, macOS). On Windows the C compiler is Qt's MinGW GCC and
MSYS2 (`C:\msys64`, override `-DZINC_GAMBIT_MSYS_ROOT=...`) supplies only `sh` and `make`; see "Windows
(MinGW)" below. Smoke test: `ninja zinc_gambit_embed_smoke` then `ctest -R zinc_gambit_embed_smoke`
(also needs `-DZINC_BUILD_TESTS=ON`).

## Run-time resources and relocation (phase 1 and 6 of `plan/gambit-scheme.md`)

`import` of a bundled library (`(srfi 1)`, `(scheme base)`, ...) loads files from Gambit's
`~~lib` = `<gambitdir>/lib`. Gambit 4.9.8 needs the **precompiled objects** too: with only the
`.scm`/`.sld` sources, `(import (srfi 1))` succeeds but using it fails with
`Unbound variable: srfi/1#map`. `libgambit.a` holds only the core runtime; the libraries are
loaded from `<name>@gambit409008@C/*.o1` (dlopen'ed shared objects, also on Windows and macOS).

- **Staged set** (`cmake/ZincGambitStage.cmake`, run by the `zinc_gambit_resources` target):
  `<install>/lib` without `*.c`, `*.js`, `*@js` folders, `*.a`, `*.txt`, `libgambitgsc*`, and (when `ZINC_GAMBIT_SHARED=ON`) without a duplicate `libgambit.{so,dylib}` in `gambit/lib/`: about 16 MB in Release (stripped `gsi`, `libgambitgsi`, and `*.o1`). The two license files are copied next to `lib/`.
  The static libraries, `libgambitgsc`, `gsc`, headers and docs are not needed.
- **Location**: `<bin>/gambit/lib` beside `zinc-extension-host-gambit` (with `libgambit.so` in `<bin>/` on Linux dev builds and `<prefix>/lib/` on install), `zinc.app/Contents/Resources/gambit/lib` (with `libgambit.dylib` in `zinc.app/Contents/Frameworks/`) on macOS. Relative `$ORIGIN` / `@rpath` RPATHs let `zinc-extension-host-gambit` and `gsi` find `libgambit` in build trees, packages, and relocation tests.
- **Resolution** (`src/extensions/GambitDir.hpp`, tested in `tests/extensions/test_gambit_dir.cpp`):
  1. `ZINC_GAMBIT_DIR` when set;
  2. `<helper dir>/gambit` (macOS `<helper dir>/../Resources/gambit`) when it has a `lib/` folder;
  3. the build tree's install dir (compile-time `ZINC_GAMBIT_DEFAULT_DIR`), unless
     `ZINC_GAMBIT_NO_BUILD_FALLBACK=1`. With the fallback off and nothing found, the helper points
     Gambit at a folder that does not exist: Gambit's own compiled-in default is the build tree's
     install prefix, so leaving the parameter unset would still reach it.
  `~~userlib` stays Gambit's ambient default, `~/.gambit_userlib`.
- **Install mode**: `___setup_params_reset` does not initialise `module_install_mode` (only
  `___main` sets it), so the value was random per process: `0` (ask never) refuses every
  install. The helper sets it to `1` (ask when a REPL channel exists). Whitelisted hosted modules
  install; anything else is refused, because eval threads have no REPL channel.
- **Relocation test** (ctest `zinc_gambit_relocate`, `zinc_extension_tests "[relocate]"`): copies
  the helper and the staged `gambit/` to a temp folder, unsets `ZINC_GAMBIT_DIR`, sets
  `ZINC_GAMBIT_NO_BUILD_FALLBACK=1` and a fresh `HOME`, and runs `(import (srfi 1))`,
  `(import (scheme base))`; without the `gambit/` folder it checks that `import` fails and the
  session survives.

### Installing a module from git

Gambit installs a hosted module with its own code (`lib/_module.scm`, `lib/_pkg/_pkg.scm`), in
process, so no `gsi`, compiler or driver is needed. It does run the **`git` executable**
(`git clone <url> ~/.gambit_userlib/<host>/<user>/<name>/...`, then `git archive` unpacked by Gambit's
own tar code); `git` must be on `PATH` (without it the import raises
`No such file or directory (call-with-input-process '(path: "git" ...))`). The URL is
`https://<host>/<user>/<name>` (Gambit's `module-default-proto`, replaceable from Scheme with `_pkg#module-default-proto-set!` after `(##demand-module _pkg)`).
Only whitelisted prefixes install without asking: `(module-whitelist-add! "host/user")` (the
`init.scm` holds these lines). The module is a normal library file
(`<name>.sld`, or `<name>.scm` holding a `define-library`).

Tested (Linux, relocated helper, fresh `HOME`, no network): a local bare repository containing
`mymod.scm` with `(define-library (zinc.test/fix/mymod) ...)`, reached by git's own URL rewriting
(`GIT_CONFIG_COUNT=1`, `GIT_CONFIG_KEY_0=url.file:///.../mymod.git.insteadOf`,
`GIT_CONFIG_VALUE_0=https://zinc.test/fix/mymod`). The first helper whitelists `zinc.test/fix`,
imports and calls it; `~/.gambit_userlib/zinc.test/fix/mymod/@/mymod.scm` appears; a second
helper, with the repository deleted, imports it from the userlib. So an embedded installer works
and the bundled-driver fallback is not needed on Linux. Windows: see "Windows (MinGW)" below. Not yet tested: macOS and
a source-only
module's compile time (the fixture is loaded from source).

## Windows (MinGW)

Verified on Windows 10 with Qt 6.10.3's MinGW 13.1, the same compiler as the app. `cmake/ZincGambit.cmake`
runs Gambit's `configure` and `make` through MSYS2's `sh` (default `C:\msys64`, `-DZINC_GAMBIT_MSYS_ROOT=...`)
via a generated wrapper `<build>/gambit/msys_run.sh` that sets `PATH` to Qt's MinGW `bin` followed by MSYS
`/usr/bin`; only `sh`, `make` and the usual coreutils are taken from MSYS2, never its compiler.

- `CC` is passed as a Windows path (`C:/Qt/Tools/mingw1310_64/bin/gcc.exe`) and the prefix too
  (`--prefix=C:/.../gambit/install`). An MSYS `/c/...` compiler path is baked into the native `gsc.exe`,
  which then cannot start `gcc`: the build "succeeds" but every library module stops at its `.c` file and
  no `*.o1` is produced (`import` then fails with `Unbound variable: srfi/1#map`).
- Gambit detects the host as `x86_64-pc-msys` and takes `-lws2_32 -lnetapi32` as its libraries; static
  `libgambit.a` (`--disable-shared`). `zinc_gambit` adds those two libraries. The Gambit build runs in about
  15 minutes here (configure alone about 2.5 minutes; MSYS2 starts processes slowly).
- `gsi.exe` imports `libwinpthread-1.dll`; `ZincGambitStage.cmake` copies it from the MinGW `bin` (`-DMINGW_BIN`)
  next to the staged `gsi.exe`.
- On MinGW Gambit's `##process-status` never returns when called outside the primordial thread (plain
  `gsi` with `(thread-start! (make-thread (lambda () (shell-command "exit 3"))))` reproduces it). Zinc runs
  every evaluation in a Scheme thread, so `zinc_gambit_runtime.scm` replaces it on Windows with a loop polling
  `##os-device-process-status` (10 ms). That fixes `shell-command`, `process-status` and the module
  installer (`git clone`), checked with a local bare repository and a `~/.gitconfig` `insteadOf` rewrite.
- Not verified: `ZINC_GAMBIT_SHARED=ON`, the release/installer scripts end to end, Windows `gsc` use
  by users, a clean machine without MinGW DLLs on `PATH`.
