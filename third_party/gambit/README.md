# Gambit Scheme runtime (experimental, not vendored)

Gambit is the candidate replacement for the BiwaScheme runtime (`plan/gambit-scheme.md`). It is
**not** checked in: `cmake/ZincGambit.cmake` downloads the pinned release and builds it into the
build tree when `-DZINC_GAMBIT_HELPER=ON` (default OFF; always OFF on Android and iOS). Biwa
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
CC=<CMAKE_C_COMPILER> ./configure --prefix=<build>/gambit/install --disable-shared --enable-pic
make -j<cores> && make install
```

- `--disable-shared`: static `libgambit.a` only, linked into the helper.
- `--enable-pic`: position-independent objects (PIE-safe).
- Everything else is default: interpreter with `eval`, bignums/ratnums/flonums, Unicode strings
  (4-byte chars), `syntax-case`/R7RS libraries, C target only. `--enable-single-host` was not used
  (slower build, no need). `--enable-default-runtime-options` was tried and rejected: the
  build's own `gsc` runs inherit it and the build fails.

Used downstream: `<build>/gambit/install/include/gambit.h`, `.../lib/libgambit.a` (about 13 MB;
contains the compiled runtime modules, `_gambit` link file, the interpreter and `eval`), and the
host tool `.../bin/gsc` (build time only, never shipped). System libs: `-lm -ldl -lpthread
-lutil`. `libgambitgsc.a`, `libgambitgsi.a` and the installed `gsi` are built but unused.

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
- Still to contain in later work: `load`, `include`, `open-*-file`, `shell-command`, `##` primitives
  and `~~` path expansion are all reachable from `eval`.

## Build offline

```
cmake -S . -B build/build-gambit -G Ninja -DZINC_GAMBIT_HELPER=ON \
    -DZINC_GAMBIT_SOURCE_TARBALL=/path/to/gambit-v4_9_8.tgz
```

Needs a C compiler, `make`/`gmake` and a POSIX shell (Linux, macOS; Windows needs MSYS2 and is
untested). Smoke test: `ninja zinc_gambit_embed_smoke` then `ctest -R zinc_gambit_embed_smoke`
(also needs `-DZINC_BUILD_TESTS=ON`).
