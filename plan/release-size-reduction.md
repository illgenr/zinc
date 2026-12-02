# Release artifact size reduction

Implementation plan. Reduce the size of Zinc's release packages across Linux (AppImage), macOS (`.app` / `.dmg`), Windows (portable zip and Qt Installer Framework installer), Android (`.aab` / `.apk`), and iOS without dropping features or changing user-visible behavior. Prefer cross-platform fixes in CMake and shared code over per-platform workarounds.

## Baseline measurements

Measured on the current `Release` build (`build/build-release/`, `build/AppDir/`, and `build/appimage/Zinc-2.4.1-x86_64.AppImage`):

- **Linux AppImage (`Zinc-2.4.1-x86_64.AppImage`):** 49 MB compressed (SquashFS `xz`), 184 MB uncompressed in `AppDir/usr/`:
  - `usr/lib/`: 131.07 MB raw — of which **69.79 MB (53%)** is two copies of ICU: Qt 6.10.1's ICU 73 (`libicudata.so.73.2` + `libicuuc` + `libicui18n`, 37.27 MB raw / 9.12 MB xz) and system ICU 76 pulled in by `zinc_nuspell` (`libicudata.so.76` + `libicuuc.so.76`, 32.52 MB raw / 8.03 MB xz).
  - 10 completely unreferenced Qt `.so` files in `usr/lib/`: 8.60 MB raw / 2.50 MB xz (`libQt6ShaderTools`, `libQt6QmlCompiler`, `libQt6QuickTest`, `libQt6EglFS*`, `libQt6Xml`, `libQt6SvgWidgets`, `libQt6Concurrent`).
  - `usr/qml/`: 3.9 MB raw, including 32 `*.qmltypes` tooling files (1.56 MB raw / 0.14 MB xz) and unused QML modules (`QtNetwork`, `QtQml/XmlListModel`, `QtQuick/{Effects,LocalStorage,Particles,Shapes,Timeline,VectorImage,tooling}`).
- **Release executables (`build/build-release/bin/`):**
  - `zinc`: **38.82 MB** unstripped → **19.47 MB** stripped (19.35 MB of `.strtab`/`.symtab`; `qmlcachegen` produces 57.32 MB of `.o` files vs 15.70 MB for C++).
  - `zinc-extension-host`: **0.46 MB** unstripped → **0.41 MB** stripped.
  - `zinc-extension-host-gambit`: **10.80 MB** unstripped → **9.39 MB** stripped (statically links 12.63 MB `libgambit.a`).
  - `gambit/bin/gsi`: **10.83 MB** unstripped → **9.50 MB** stripped (links a **second** static copy of `libgambit.a`).
  - `gambit/lib/`: **16.27 MB** raw / 2.59 MB xz, including 130 precompiled `*.o1` shared objects (12.16 MB) built `with debug_info, not stripped`.
- **Windows & macOS:** Neither `scripts/windows_toolchain.ps1` nor `scripts/build_macos_release.sh` strips release binaries or Gambit `.o1` objects, and both ship ~32 MB of ICU runtime solely for `zinc_nuspell` plus two static copies of `libgambit.a`.
- **Android & iOS:** `CMakeLists.txt` embeds `zinc_dictionaries` (584 KB raw) unconditionally even though `ZINC_DESKTOP_SPELLCHECK` is OFF on mobile.

## 1. Cross-platform compiler, linker and stripping defaults

Status: done.

Apply size-conscious release build flags centrally in `CMakeLists.txt` so Linux, macOS, Windows (MinGW), Android, and iOS all benefit automatically without duplicating logic in packaging scripts.

- **Section garbage collection and symbol visibility (`CMakeLists.txt`):**
  - For GCC/Clang in `Release` / `MinSizeRel` builds, add `-ffunction-sections -fdata-sections` (compile) and `-Wl,--gc-sections` (ELF/COFF: Linux, MinGW, Android) or `-Wl,-dead_strip` (Apple: macOS, iOS).
  - Set `CMAKE_CXX_VISIBILITY_PRESET hidden`, `CMAKE_C_VISIBILITY_PRESET hidden`, and `CMAKE_VISIBILITY_INLINES_HIDDEN ON` for static targets (`zinc_core`, `zinc_application`, `zinc_crypto`, `zinc_network`, `zinc_ui`, `zinc_extensions`, `zinc_nuspell`, `cmark-gfm`).
- **Optimize `qmlcachegen` (and/or Release) for size:**
  - Generated `qmlcache` units account for ~78% of `appzinc` object volume (`Main_qml.cpp.o` alone is 8.14 MB) and gain little from `-O3` loop unrolling/inlining.
  - Evaluate compiling `appzinc` (or specifically its `qmlcache` sources) with `-Os` in Release builds, and measure binary size and startup/scroll latency.
  - Add an opt-in `ZINC_LTO` option (default ON for Release packaging scripts, OFF for fast local iteration) wired to `CMAKE_INTERPROCEDURAL_OPTIMIZATION` (after `CheckIPOSupported`).
- **Strip release binaries on every platform:**
  - **Windows (MinGW):** Pass `-Wl,-s` in Release link flags (or run `strip --strip-unneeded` on `zinc.exe`, `zinc-extension-host.exe`, `zinc-extension-host-gambit.exe`, `gambit/bin/gsi.exe`, and `gambit/lib/**/*.o1` inside `scripts/windows_toolchain.ps1` before `windeployqt` / `binarycreator`).
  - **macOS:** Run `strip -x` on `zinc`, `zinc-extension-host`, `zinc-extension-host-gambit`, `gambit/bin/gsi`, and `gambit/lib/**/*.o1` in `scripts/build_macos_release.sh` **before** `sign_final_bundle` (stripping after signing would invalidate signatures).
  - **Linux:** Strip `gambit/bin/gsi` and `gambit/lib/**/*.o1` alongside the three existing binaries in `install/linux/AppImageBuilder.yml.in`, and add the same stripping step to the `linuxdeploy`/`linuxdeployqt` branch in `scripts/build_appimage.sh`.
- **Gate test-only Qt component:** Move `Test` out of `find_package(Qt6 REQUIRED COMPONENTS ... Test ...)` in `CMakeLists.txt` into `if(ZINC_BUILD_TESTS)`.

**Expected savings:** ~19–22 MB raw on Windows/macOS (stripping alone), ~2 MB raw on Linux (`gsi` + `.o1` stripping), plus ~3–5 MB raw (~1–1.5 MB compressed) across all platforms from `-Os`, section GC, hidden visibility, and LTO.

**Verification:** Build Release on Linux (and Windows/macOS when available), run `zinc_qml_tests` and `zinc_extension_tests`, confirm `file` reports stripped binaries, and compare `size` / file sizes before and after.

## 2. Replace Nuspell's ICU dependency with Qt (eliminates ICU across all desktop platforms)

Status: done.

`third_party/nuspell` is the sole reason Zinc requires an external ICU build on Windows (`icudt*.dll` + `icuuc*.dll`, ~32 MB), Homebrew `icu4c` on macOS (~32 MB), and a duplicate ICU 76 copy on Linux AppImage (32.52 MB raw / 8.03 MB xz alongside Qt's ICU 73).

Audit of `third_party/nuspell/src/` shows ICU is used in a very small, self-contained surface:
- `icu::Locale` (stored on `aff_data`, parsed from `LANG` header in `aff_data.cxx`)
- Single-codepoint checks/casing (`u_isalpha`, `u_islower`, `u_isupper`, `u_tolower`, `u_toupper` in `utils.cxx` and `suggester.cxx`)
- String casing (`to_upper`, `to_lower`, `to_title`, `to_lower_char_at`, `to_title_char_at` in `utils.cxx`)
- UTF-8 validation and UTF-8 ↔ UTF-16 conversion (`u_strFromUTF8` in `utils.cxx`)
- Legacy dictionary encoding conversion (`Encoding_Converter` using `ucnv_open`/`ucnv_toAlgorithmic` in `utils.cxx`)

**Implementation:**
- Add a Qt6::Core-backed compatibility layer (guarded by a CMake option, e.g. `ZINC_NUSPELL_USE_QT`, default ON) in `third_party/nuspell/`:
  - Represent the locale with `QLocale` (plus language-code handling for Turkish/Azeri dotted/dotless I where `QLocale::toUpper`/`toLower` handles locale-specific casing).
  - Map `u_isalpha`/`u_islower`/`u_isupper`/`u_tolower`/`u_toupper` to `QChar::isLetter`/`isLower`/`isUpper`/`toLower`/`toUpper` (using `char32_t` overloads in Qt 6).
  - Implement `to_upper`, `to_lower`, `to_title`, `utf8_to_16`, and `validate_utf8` with `QString` / `QLocale` / `QStringDecoder`.
  - Implement `Encoding_Converter` with `QStringDecoder(enc)` (supporting UTF-8, ISO-8859-1, Windows-125x, etc.; Qt6 Core already handles these natively on Windows/macOS and via Qt's own bundled ICU on Linux).
- Remove `find_package(ICU ...)` from `third_party/nuspell/CMakeLists.txt` when `ZINC_NUSPELL_USE_QT` is ON.
- Remove the Windows ICU DLL copy step in `CMakeLists.txt` (lines 893–911), the `ICU_ROOT` requirement in `scripts/windows_toolchain.ps1` and `cmake/ZincFindMingwIcu.cmake` (keep legacy flag ignored or optional if needed), the Homebrew `icu4c` lookup in `third_party/nuspell/CMakeLists.txt`, and the system `libicu*` copy loop in `install/linux/AppImageBuilder.yml.in` (lines 19–23).
- Update `AGENTS.md` prerequisites to note ICU is no longer required for desktop builds.

**Expected savings:**
- Linux AppImage: **32.52 MB raw / 8.03 MB xz** (eliminates duplicate ICU 76).
- Windows portable & installer: **~32 MB raw / ~8–10 MB compressed** (eliminates `icudt*.dll` and `icuuc*.dll`).
- macOS `.app` & `.dmg`: **~32 MB raw / ~8–10 MB compressed** (eliminates Homebrew `icu4c`).

**Verification:**
- Run `zinc_qml_tests "[spellcheck]"` and add targeted tests for UTF-8 and ISO-8859-1 dictionaries, title-casing, mixed-case suggestions, and non-ASCII words (e.g., accented Latin, German `ß`, Turkish `i`/`İ`).
- Confirm `ldd build/build-release/bin/zinc` (Linux), `otool -L` (macOS), and `objdump -p` (Windows) no longer link external ICU libraries.

## 3. Deduplicate the Gambit Scheme runtime (`libgambit` shared library)

Status: done.

Both `zinc-extension-host-gambit` (9.39 MB stripped) and `gambit/bin/gsi` (9.50 MB stripped, exposed to language services via `ZINC_GAMBIT_GSI`) currently link static `libgambit.a` (12.63 MB) independently.

**Implementation:**
- In `cmake/ZincGambit.cmake`:
  - Switch Gambit's `./configure` from `--disable-shared` to `--enable-shared` (and pass `CFLAGS="-O2"` without `-g` so `libgambit` and all 130 `*.o1` modules are not compiled with debug info).
  - Link `zinc_gambit` against the shared library (`libgambit.so` on Linux, `libgambit.dylib` on macOS, `libgambit.dll` on Windows).
- In `cmake/ZincGambitStage.cmake` and `CMakeLists.txt`:
  - Stage the shared `libgambit` alongside the binaries (Linux: `RPATH=$ORIGIN` or `$ORIGIN/../lib` on both `zinc-extension-host-gambit` and `gambit/bin/gsi`; macOS: `@loader_path/../Frameworks` or `@executable_path` fixed up and signed by `build_macos_release.sh`; Windows: `libgambit.dll` in `bin/` and `gambit/bin/` or `PATH`/manifest resolution — verify `gsi.exe` finds it without duplicating the DLL).
  - Strip `gsi` and all `gambit/lib/**/*.o1` files during staging (or in the Release packaging step).
- **Optional follow-up (measure first):** Evaluate whether `gambit/lib/` (16.27 MB raw / 2.59 MB xz) should exclude non-core optional libraries such as `termite` (1.2 MB), `_geiser` (772 KB), and `_test` (184 KB), or keep the full Gambit stdlib for compatibility with user `init.scm` and `import` statements. Default to keeping the full stdlib unless further savings are needed.

**Fallback if `--enable-shared` has platform issues (e.g., MinGW):** Keep `--disable-shared` on that platform, or add a `--gsi` entrypoint mode to `zinc-extension-host-gambit` and point `ZINC_GAMBIT_GSI` at a tiny wrapper/symlink so `libgambit.a` is still linked only once.

**Expected savings:** **~10–11.5 MB raw / ~1.8–2.2 MB xz** on Linux, macOS, and Windows.

**Verification:**
- Run `ctest -R "zinc_extension_tests|zinc_gambit_relocate"` on Linux, plus clean-machine relocation checks on macOS (hardened runtime + `codesign --verify --deep --strict`) and Windows.
- Verify `ZINC_GAMBIT_GSI` language service tests (`test_language_service.cpp`, `test_language_service_qml.cpp`) pass with the shared-library `gsi`.

## 4. Prune unused Qt libraries, plugins, and QML assets across desktop packages

Status: done.

Replace coarse "copy everything and blocklist" deployment with exact, audited exclusions across Linux, macOS, and Windows.

- **Linux AppImage (`install/linux/AppImageBuilder.yml.in`):**
  - Exclude the 10 unreferenced Qt `.so` files (8.60 MB raw / 2.50 MB xz): `libQt6ShaderTools*`, `libQt6QmlCompiler*`, `libQt6QuickTest*`, `libQt6EglFS*`, `libQt6EglFs*`, `libQt6Xml*`, `libQt6SvgWidgets*`, `libQt6Concurrent*`.
  - Stop copying unused QML trees (`usr/qml/QtNetwork`, `usr/qml/QtQml/XmlListModel`, `usr/qml/QtQuick/{Effects,LocalStorage,Particles,Shapes,Timeline,VectorImage,tooling}`) and exclude their now-unreferenced backing libs (`libQt6QmlNetwork*`, `libQt6QmlXmlListModel*`).
  - Exclude `usr/qml/**/*.qmltypes` (**1.56 MB raw / 0.14 MB xz**).
  - Add a CI/build verification check (a small script invoked by `scripts/build_appimage.sh`) that scans `AppDir/usr/lib` for unreferenced `libQt6*.so*` via `readelf -d` so future Qt upgrades cannot silently re-introduce unused modules.
- **macOS (`scripts/build_macos_release.sh`):**
  - After `macdeployqt`, prune `*.qmltypes` and unused QML directories/plugins inside `Contents/Resources/qml` and `Contents/PlugIns` (extending the existing `sqldrivers` cleanup on lines 271–279) before `sign_final_bundle`.
- **Windows (`scripts/windows_toolchain.ps1`):**
  - Pass `--no-system-d3d-compiler --no-opengl-sw` to `windeployqt.exe` (verify OpenGL/RHI works on standard Windows machines; keep fallback only if needed for VMs/older GPUs).
  - After `windeployqt.exe`, prune non-SQLite `sqldrivers/` DLLs, `*.qmltypes`, and unused QML directories before `binarycreator.exe` packages the installer.
- **Desktop `QtQuick.Controls.Material` audit (cross-platform QML):**
  - `qml/Main.qml` and `qml/dialogs/settings/ThemedDialog.qml` import `QtQuick.Controls.Material` solely to set `Material.theme`/`Material.background`/`Material.foreground`/`Material.accent` on Android. On desktop (`Fusion` style), this forces deploying `libQt6QuickControls2Material` + `StyleImpl` (**2.34 MB raw**).
  - Investigate whether setting those attached properties via a small Android-only helper or `ThemeManager` / style-conditional component (or `qtquickcontrols2.conf`) allows dropping the Material module from desktop packages without regressing Android dark/light theming.

**Expected savings:** **10.5–12.8 MB raw / ~2.7–3.3 MB xz** on Linux AppImage, with comparable reductions on Windows and macOS.

**Verification:**
- Build and launch the packaged AppImage, macOS `.app`, and Windows portable/installer build; smoke-test all editors, dialogs, settings pages, SVG icons, SQLite workspace, TLS sync, and file/folder pickers.
- Run `zinc_qml_tests` and `zinc_qml_tests_material_style`.

## 5. Mobile-specific and archive compression wins

Status: done.

Small, low-risk changes with immediate payoff on macOS, Android, and iOS.

- **Guard desktop spellcheck dictionaries on mobile (`CMakeLists.txt`, `src/ui/SpellChecker.cpp`):**
  - Move `qt_add_resources(zinc_ui zinc_dictionaries ...)` inside `if(NOT ANDROID AND NOT IOS)` and guard `Q_INIT_RESOURCE(zinc_dictionaries)` with `#ifdef ZINC_DESKTOP_SPELLCHECK`.
  - Saves **584 KB raw (~200 KB compressed)** on Android and iOS.
- **macOS DMG compression (`scripts/build_macos_release.sh`):**
  - Change `hdiutil create ... -format UDZO` (zlib) to `-format ULMO` (LZMA, supported since macOS 10.15).
  - Saves **~15–25%** on the final `.dmg` download size.
- **Android R8 shrinking (`android/build.gradle`):**
  - Add a `release` `buildType` with `minifyEnabled true` and `shrinkResources true` (with a minimal `proguard-rules.pro` preserving Qt's JNI classes `org.qtproject.**` and `com.zincnotes.**`) to strip unused Java/AndroidX/Play-Core bytecode and resources.
- **Windows IFW compression (`scripts/windows_toolchain.ps1`):**
  - Verify `binarycreator.exe` uses 7z/LZMA compression at high level (`--compression 5` or default maximum supported by the bundled IFW version) when building `Zinc-v<version>.exe`.

## Summary of expected impact

| Phase | Scope | Est. raw savings | Est. compressed savings |
| --- | --- | ---: | ---: |
| 1. Compiler/linker flags & stripping | All platforms | 3–5 MB (Linux) / 22–27 MB (Win/macOS) | 1.0–1.5 MB (Linux) / 5–7 MB (Win/macOS) |
| 2. Qt-backed Nuspell (remove ICU) | Linux, macOS, Windows | ~32 MB per platform | ~8–10 MB per platform |
| 3. Shared `libgambit` + strip `gsi`/`.o1` | Linux, macOS, Windows | ~10–11.5 MB per platform | ~1.8–2.2 MB per platform |
| 4. Prune unused Qt libs, plugins & QML | Linux, macOS, Windows | ~10.5–12.8 MB per platform | ~2.7–3.3 MB per platform |
| 5. Mobile dictionary guard, `ULMO`, R8 | macOS, Android, iOS | 0.6 MB (mobile) | ~15–25% of macOS DMG; ~0.2+ MB mobile |

Together, Phases 1–4 should reduce the Linux AppImage from **49 MB** to **~33–36 MB** (while absorbing `gsi` without growing), and cut Windows and macOS release packages by **~20–30 MB compressed** (~70+ MB uncompressed).

## Recommended order of execution

1. **Phase 1 + Phase 5** — low risk, immediate cross-platform savings, establishes a clean stripped baseline.
2. **Phase 4** — quick packaging wins and drift guard for Qt libraries/QML.
3. **Phase 2** — biggest single cross-platform win (removes ~32 MB of ICU on all three desktop platforms and simplifies Windows/macOS builds).
4. **Phase 3** — Gambit shared-library deduplication and relocation testing across desktop platforms.

## Docs to update with the implementation

- `AGENTS.md`: remove ICU build/deployment prerequisites once Phase 2 lands; update Gambit staging/shared-library notes after Phase 3; document `ZINC_LTO` if added in Phase 1.
- `third_party/gambit/README.md`: update configure flags (`--enable-shared`), staged files, and license/linking notes after Phase 3.

## Measured results (Linux Release / AppImage)

Verified on Linux (`build/build-release/`, `build/AppDir/`, `build/appimage/Zinc-2.4.1-x86_64.AppImage`):
- **Linux AppImage (`Zinc-2.4.1-x86_64.AppImage`):** **36.72 MiB** (38,503,616 bytes, SquashFS 36.53 MiB) vs **49 MB** baseline (~12.3 MB / ~25% smaller, while also shipping `gsi`).
- **`AppDir/usr/` uncompressed:** **135.7 MiB** (142,241,163 bytes) vs **184 MB** baseline.
- **`AppDir/usr/lib/`:** **97.5 MiB** (102,206,543 bytes, including `libgambit.so`) vs **131.07 MB** baseline; `ldd` confirms zero system ICU (`libicu*.so.76`) dependency.
- **`AppDir/usr/qml/`:** **768 KiB** (786,907 bytes) vs **3.9 MB** baseline; 0 `.qmltypes` files; `scripts/check_appdir_qt_libs.sh` reports 0 unreferenced Qt6/ICU libs across 168 root ELFs.
- **Stripped executables & shared Gambit:**
  - `zinc`: **17.54 MiB** (18,389,104 bytes) vs 19.47 MB stripped / 38.82 MB unstripped baseline.
  - `zinc-extension-host`: **250 KiB** (256,048 bytes) vs 0.41 MB baseline.
  - `zinc-extension-host-gambit` (610 KiB) + `gambit/bin/gsi` (78 KiB) + `libgambitgsi.so` (19 KiB) + single shared `libgambit.so` (10.19 MiB) = **10.90 MiB** combined vs 18.89 MiB baseline for two static binaries.
- Windows, macOS, Android, and iOS packaging changes are implemented and syntax-/wiring-checked (`cmake/check_macos_codesign.cmake`, `bash -n`, `yaml.safe_load`), pending native builds on those toolchains.
