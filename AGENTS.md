# AGENTS.md

CMake + Ninja for native desktop builds (Qt 6.10.1); CMake with the Android/iOS toolchains for mobile.

## Prerequisites & Build Defaults

- **Common:** CMake, Ninja, Qt 6.10.1 (`~/Qt/6.10.1/`), Git, PowerShell (Windows `.ico` generation from `src/assets/icon.png`), ImageMagick `magick` (Android launcher icon regeneration).
- **Vendored Nuspell:** Nuspell 5.1.6 + en_US dictionary are vendored (desktop only; mobile omits `zinc_dictionaries`). Uses `Qt6::Core` by default (`-DZINC_NUSPELL_USE_QT=ON`), so no external ICU is needed. Pass `-DZINC_NUSPELL_USE_QT=OFF` only for legacy ICU 60+.
- **LTO & Release flags:** Packaging scripts enable `-DZINC_LTO=ON` (default `OFF` for fast local builds), section GC, `-Os` on `appzinc`, and stripping. **Windows gotcha:** Windows scripts leave LTO off unless `ZINC_LTO=ON` is set, because MinGW GCC 13.1 hits an ICE (`binds_to_current_def_p`) linking `zinc.exe` with LTO; with LTO on, MinGW omits `-Wa,-mbig-obj` at compile time and passes big-obj at link time.
- **Stale CMake cache gotcha:** `ZINC_EXTENSIONS`, `ZINC_GAMBIT_HELPER`, and `ZINC_IOS_MULTICAST_ENTITLEMENT` default `ON` (desktop / iOS respectively). Build dirs configured before a default changed keep `OFF` in cache—pass `-D<OPT>=ON` once or delete the build dir.
- **Android:** SDK `~/Android/Sdk`, NDK `~/Android/Sdk/ndk/28.2.13676358`, `adb` on `PATH`, Qt Android kit `~/Qt/6.10.1/android_arm64_v8a`, Qt host `~/Qt/6.10.1/gcc_64`, OpenSSL 3 under `~/Android/Sdk/android_openssl/ssl_3/<ABI>/` (`libcrypto_3.so`, `libssl_3.so`). **Java 21 required:** Gradle 8.14.3 fails on Java 25 (`Unsupported class file major version 69`).

## Repository Layout Conventions

| Purpose | Path |
| --- | --- |
| Native debug / release | `./build/build-debug/` / `./build/build-release/` |
| Native tests | `./build-tests/` |
| Android debug / release (AAB) | `./build-android/` / `./build-android-release/` |
| Android debug APK output | `./android-build/build/outputs/apk/debug/android-build-debug.apk` |

## Building & Testing

### Linux (Desktop)

```bash
# Configure, build, run (debug)
cmake -S . -B ./build/build-debug -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_PREFIX_PATH=~/Qt/6.10.1/gcc_64/lib/cmake -DZINC_BUILD_TESTS=OFF
ninja -C ./build/build-debug
./build/build-debug/bin/zinc

# Tests (separate build dir with ZINC_BUILD_TESTS=ON)
cmake -S . -B ./build-tests -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_PREFIX_PATH=~/Qt/6.10.1/gcc_64/lib/cmake -DZINC_BUILD_TESTS=ON
ninja -C ./build-tests zinc_qml_tests
QT_QPA_PLATFORM=offscreen scripts/run_capped.sh ctest --test-dir ./build-tests -R zinc_qml_tests --output-on-failure
```

- **Memory cap:** Always run test binaries and `ctest` through `scripts/run_capped.sh` (kills at `ZINC_MEM_MAX`, default `4G`, via systemd user cgroup on Linux or `ulimit -v` elsewhere).
- **Headless:** Use `QT_QPA_PLATFORM=offscreen` when no display server is present.
- **Test port isolation:** `zinc_qml_tests` picks a free UDP discovery port (`ZINC_DISCOVERY_PORT`) and ephemeral TCP sync port (`ZINC_SYNC_PORT=0`) so it won't collide with a running Zinc. Production defaults are UDP 47777 / TCP 47888 (`src/network/network_ports.hpp`; tests: `"[network-ports]"`).

### Windows (Desktop, MinGW)

- **Submodule:** `git submodule update --init third_party/cmark-gfm`
- **Scripted build (recommended):** `powershell -ExecutionPolicy Bypass -File scripts/build_windows_debug.ps1` (auto-detects Qt, MinGW, CMake, Ninja, IFW via `scripts/windows_toolchain.ps1`; flags: `-Run`, `-QtDir`, `-MingwDir`, `-IcuRoot`, `-BuildDir`). Selftests: `zinc_windows_toolchain_selftest`, `zinc_find_mingw_icu_selftest`.
- **Manual configure:** Put `C:\Qt\Tools\mingw1310_64\bin` (and Qt's CMake/Ninja if `cmake` on PATH < 3.16) on `PATH`, pass `-G Ninja -DCMAKE_PREFIX_PATH=C:\Qt\6.10.1\mingw_64\bin -DQt6_DIR=C:/Qt/6.10.1/mingw_64/lib/cmake/Qt6 -DQT_QMAKE_EXECUTABLE=... -DCMAKE_C_COMPILER=... -DCMAKE_CXX_COMPILER=...`. Deploy with `windeployqt.exe --qmldir=.\qml .\build\build-debug\bin\zinc.exe` (plus `zinc-extension-host.exe` when extensions are on). Icon wiring check: `ninja -C ./build/build-debug zinc_windows_icon_check`.
- **Gambit on Windows:** Requires MSYS2 at `C:\msys64` (`sh`, `make`, `diffutils` only; or `-DZINC_GAMBIT_MSYS_ROOT=<dir>`). Without MSYS2, configure warns and sets `ZINC_GAMBIT_HELPER=OFF`. Builds static `libgambit.a` (`ZINC_GAMBIT_SHARED=OFF`, ~15 min). `zinc-extension-host-gambit.exe` stages `<bin>/gambit/{bin/gsi.exe,lib}` plus `libwinpthread-1.dll`.
  - **MinGW Gambit bug workaround:** `##process-status` hangs from non-primordial threads on MinGW; `src/extensions/gambit/zinc_gambit_runtime.scm` replaces it on Windows with a 10 ms poll of `##os-device-process-status`.
  - **Windows helper differences:** Uses `PeekNamedPipe`, `SetStdHandle` + non-inheritable frame handles, and kill-on-close Job Objects (`ProcessGroup`). Run Windows tests directly (no `run_capped.sh`): `$env:QT_QPA_PLATFORM='offscreen'; .\build\...\zinc_extension_tests.exe "[gambit]"`.

### macOS

```bash
cmake -S . -B ./build/build-debug -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_PREFIX_PATH=~/Qt/6.10.2/macos/lib/cmake -DZINC_BUILD_TESTS=OFF
ninja -C ./build/build-debug
```

### Android (arm64-v8a)

Set Java 21 before configure and build:
```bash
export JAVA_HOME=/usr/lib/jvm/java-21-openjdk-amd64
export PATH="$JAVA_HOME/bin:$PATH"
```

```bash
# Debug (from repo root)
cmake -S . -B ./build-android -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_PREFIX_PATH=~/Qt/6.10.1/android_arm64_v8a \
  -DCMAKE_FIND_ROOT_PATH=~/Qt/6.10.1/android_arm64_v8a \
  -DQT_HOST_PATH=~/Qt/6.10.1/gcc_64 \
  -DANDROID_SDK_ROOT=~/Android/Sdk \
  -DANDROID_NDK=~/Android/Sdk/ndk/28.2.13676358 \
  -DQT_ANDROID_ABIS=arm64-v8a -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-24 \
  -DCMAKE_TOOLCHAIN_FILE=~/Android/Sdk/ndk/28.2.13676358/build/cmake/android.toolchain.cmake
ninja -C ./build-android

# Install, launch, read log
adb install -r ./android-build/build/outputs/apk/debug/android-build-debug.apk
adb shell monkey -p com.zincnotes.zinc 1
adb shell run-as com.zincnotes.zinc cat files/logs/zinc.log
```

- **Windows host:** Same flags with `C:\Qt\6.10.1\android_arm64_v8a`, `-DQT_HOST_PATH=C:\Qt\6.10.1\mingw_64`, `$env:LOCALAPPDATA\Android\Sdk`, and explicit `-G Ninja` (avoids NMake default). Avoid in-source builds.
- **Release AAB:** Always use `./build-android-release/` (never reuse `./build-android/`, or the debug APK becomes stale). Configure with `-DCMAKE_BUILD_TYPE=Release`, then `cmake --build ./build-android-release --target aab --parallel`.
- **Signing:** `bash scripts/sign_android_bundle.sh [path/to/app.aab|.apk]` (uses `~/.android/upload.keystore`, alias `upload`; verifies `versionName` against `CMakeLists.txt`; overrides: `ZINC_ANDROID_KEYSTORE*`, `--dry-run`, `--skip-version-check`; selftest: `zinc_sign_android_bundle_selftest`).
- **Launcher icons:** Regenerate from `src/assets/androidIcon.png` via `bash scripts/regenerate_android_launcher_icons.sh`; verify with `ninja -C ./build/build-debug zinc_android_icon_check`.

### iOS (Device & Simulator)

```bash
# Device (Xcode generator)
~/Qt/6.10.2/ios/bin/qt-cmake -S . -B ./build/build-ios-device \
  -DQT_HOST_PATH=~/Qt/6.10.2/macos -DCMAKE_OSX_SYSROOT=iphoneos \
  -DCMAKE_OSX_ARCHITECTURES=arm64 -DZINC_BUILD_TESTS=OFF
cmake --build ./build/build-ios-device --config Debug --parallel

# Simulator (separate build dir; clean if switching device/simulator)
~/Qt/6.10.2/ios/bin/qt-cmake -S . -B ./build/build-ios-simulator \
  -DQT_HOST_PATH=~/Qt/6.10.2/macos -DZINC_IOS_SIMULATOR=ON -DZINC_BUILD_TESTS=OFF
cmake --build ./build/build-ios-simulator --config Debug --parallel
```

- **Bundle ID:** `com.zincnotes.zinc` (`ZINC_APPLE_BUNDLE_ID`). First build after a bundle ID or entitlement change needs `-- -allowProvisioningUpdates`.
- **Multicast entitlement:** `-DZINC_IOS_MULTICAST_ENTITLEMENT=ON` (default) signs with `ios/zinc-multicast.entitlements` (required for local network pairing/sync on iOS 14+). Pass `OFF` if signing with a team/App ID lacking it. Check `Info.plist` wiring: `ninja -C ./build/build-debug zinc_ios_local_network_check`.
- **App Store release:** Archive with `xcodebuild archive -project ./build/build-ios-device/zinc.xcodeproj -scheme appzinc -configuration Release -destination 'generic/platform=iOS' -archivePath ./build/ios/zinc.xcarchive -allowProvisioningUpdates`, then `xcodebuild -exportArchive ... -exportOptionsPlist ios/ExportOptions-AppStore.plist -allowProvisioningUpdates` → `./build/ios/export/zinc.ipa`. Upload via Transporter or `xcrun altool --upload-app` (requires Team API key in `~/.appstoreconnect/private_keys/AuthKey_<KEY_ID>.p8`; bump version first).

## Translations (i18n)

Plan/status: `docs/localization-spec.md`. Strings use `qsTr()` (QML) / `tr()` (C++); sources live in `i18n/zinc_<lang>.ts` (`zinc_en.ts` is plurals only). `.qm` files and Qt's own translations are embedded under `:/i18n` and `:/i18n/qt`. Setting: `General/uiLanguage` (`src/ui/LocaleManager.cpp`).

```bash
ninja -C ./build/build-debug update_translations            # refresh .ts after string changes
ninja -C ./build/build-debug release_translations           # build .qm only
ctest --test-dir ./build-tests -R zinc_i18n_ts_fresh --output-on-failure
scripts/check_untranslated_qml.sh [--report|--update-baseline]   # ctest zinc_i18n_lint
scripts/check_untranslated_cpp.sh [--report]                     # ctest zinc_i18n_cpp_lint (no baseline)
```

- Mark deliberate literals with `// i18n-ignore` (QML) or `// i18n-ignore: <reason>` (C++).
- Pseudo-locale dev build: configure with `-DZINC_PSEUDO_LOCALE=ON` (needs `perl`).
- **Adding a language:** Add code to `I18N_TRANSLATED_LANGUAGES` in `CMakeLists.txt`, run `update_translations`, translate `.ts`, add native name in `LocaleManager.cpp`, update `install/linux/zinc.{desktop,metainfo.xml}.in`, `android/res/xml/locales_config.xml`, `install/apple/<lang>.lproj/InfoPlist.strings`, and optional `src/assets/default_pages/<lang>/` (list in `ZINC_DEFAULT_PAGE_FILES`; `default-template-variables` must list every macro in `src/ui/TemplateMacros.cpp`). Verify: `ninja -C ./build/build-debug zinc_android_locales_check zinc_apple_localizations_check` and `cmake --build ./build/build-release --target zinc_linux_metadata_check`.

## Desktop Extensions, REPLs & Language Services

**Design & protocol docs (read these for implementation details):**
- Extensions & declarative UI: `plan/desktop-extensions.md`, `src/extensions/RUNTIME_FINDINGS.md`
- Scheme REPL & scripts: `plan/scheme-repl.md`
- Gambit runtime & relocation: `plan/gambit-scheme.md`, `third_party/gambit/README.md`
- External REPLs, trust, assist & language services: `plan/language-providers.md`, `docs/repl-provider-protocol.md`, `docs/language-service-protocol.md`
- Pure headers as source of truth: `ExtensionProtocol.hpp`, `ReplProtocol.hpp`, `ProviderProtocol.hpp`, `EditorAssist.hpp`, `PackageTrust.hpp`, `CommandRun.hpp`

**Non-negotiable invariants:**
- **Never run package code** during discovery, opening/syncing a page, building menus, typing, or hovering. Helpers/adapters start only on explicit Run (or first assist query for trusted language services).
- **Device-local, never synced:** Extension enable/disable, trust records, interpreter choices (`extensions.ini` in `<AppLocalDataLocation>/extensions/`), Gambit `init.scm` (`<AppConfigLocation>/init.scm`), and REPL script targets stay local.
- **Runtimes:** BiwaScheme (`zinc-extension-host`, vendored in `third_party/biwascheme/`, regenerate only via `scripts/vendor_biwascheme.sh`) is the contained default (allowlist + Linux Landlock + memory cap). Gambit (`zinc-extension-host-gambit`, `ZINC_GAMBIT_HELPER=ON`, ~3 min first build; offline `-DZINC_GAMBIT_SOURCE_TARBALL=...`) is full-access by design (no Landlock; keeps stdio isolation, memory/heap caps, and process-group teardown).
- **External REPLs & trust:** Manifest v2 `contributes.repls` (`zinc-repl:<pkg>/<id>` fences) and `contributes.languageServices` (Gambit LSP lives in `~/Code/zinc-gambit-lsp`) run as argv (never a shell) only when content-hash trusted (`PackageTrust.*`). Missing/disabled fences stay ordinary code blocks and never fall back to Biwa.
- **REPL scripts:** Saved as ordinary pages in the built-in `Scripts` notebook (`ReplScriptStore.*`, `ReplScriptMarkdown.*`) or UTF-8 files (`ReplScriptFile.*`).
- **Key env overrides:** `ZINC_EXTENSIONS_DIR`, `ZINC_DISABLE_EXTENSIONS=1` (recovery), `ZINC_EXTENSION_HOST`, `ZINC_EXTENSION_HOST_GAMBIT`, `ZINC_EXTENSION_MEMORY_MB` (default 1024), `ZINC_EXTENSION_NO_SANDBOX=1`, `ZINC_EXTENSION_HOST_STATS=1`, `ZINC_GAMBIT_DIR`, `ZINC_GAMBIT_INIT`, `ZINC_GAMBIT_NO_INIT=1`, `ZINC_GAMBIT_NO_BUILD_FALLBACK=1`, `ZINC_REPL_TRUST_EXTERNAL=1` (dev/tests only), `ZINC_EXTENSION_STATE_DIR`.

**Extension & REPL tests:**
```bash
ninja -C ./build-tests zinc_extension_tests zinc_qml_tests
scripts/run_capped.sh ctest --test-dir ./build-tests -R zinc_extension_tests --output-on-failure
# Focused tags:
scripts/run_capped.sh ./build-tests/zinc_extension_tests "[command-run]"
scripts/run_capped.sh ./build-tests/zinc_extension_tests "[repl],[parity],[gambit],[session],[relocate]"
scripts/run_capped.sh ./build-tests/zinc_extension_tests "[repl-providers],[provider-protocol],[external-repl],[install],[trust],[assist],[language-service]"
scripts/run_capped.sh ./build-tests/zinc_extension_tests "[contributes],[ui-results],[ui],[sandbox]"
QT_QPA_PLATFORM=offscreen scripts/run_capped.sh ./build-tests/zinc_qml_tests "[extension-commands],[extension-ui],[extension-install],[repl-providers],[external-repl],[repl-assist],[repl-script],[gambit-settings],[language-service]"
QT_QPA_PLATFORM=offscreen scripts/run_capped.sh ./build-tests/zinc_qml_tests -# "[#test_extensions_settings_qml]"
QT_QPA_PLATFORM=offscreen scripts/run_capped.sh ./build-tests/zinc_qml_tests -# "[#test_scheme_repl_qml]"
```
(Run `[repl][layout]` once without `offscreen` on desktop to test the Pop Out window. Gambit embed smoke test: `zinc_gambit_embed_smoke`. Benchmark: `scripts/run_capped.sh python3 -I scripts/bench_extension_hosts.py ...`.)

## Application API

Plan/contract: `plan/application-api.md`, `docs/application-api.md`, `docs/application-api-ownership.md`. Core service lives in `src/application/` (`zinc_application`, Qt Core only); DataStore seams, IPC server/client, `zinc api`, and Scheme `ScriptApi` bridge live in `src/ui/application/`.
- `zinc api` and legacy CLI commands route to the owning GUI instance over a per-user local socket when running, else execute headlessly under an exclusive ownership claim.
- Scheme REPL cells and extension commands call the same dispatcher via `(zinc-call method params)` / `(zinc-context)` (gated by manifest capabilities for extensions).
- **Env overrides:** `ZINC_API_RUNTIME_DIR` (tests already isolate this per run), `ZINC_API_DISABLE=1`, `ZINC_API_CLAIM_TIMEOUT_MS` (5000), `ZINC_API_CLIENT_TIMEOUT_MS` (35000).
- **Tests:**
```bash
scripts/run_capped.sh ./build-tests/zinc_extension_tests "[repl-api]"
QT_QPA_PLATFORM=offscreen scripts/run_capped.sh ./build-tests/zinc_qml_tests "[cli-process],[application],[cli],[developer-console],[api-ipc],[script-api],[m5]"
```

## MCP Server (zinc-mcp)

Plan/docs: `plan/zinc-mcp.md`, `docs/zinc-mcp.md`. `zinc-mcp` (`src/mcp/`, C++20 + Qt Core only) is a stdio MCP (`2025-11-25`) bridge over `zinc api` (exposes 4 read tools and 6 non-destructive write tools; pass `--read-only` to disable writes).
- **Build & install:** Disabled by default (`-DZINC_MCP=OFF`); enable with `-DZINC_MCP=ON` (independent of `ZINC_EXTENSIONS` and `ZINC_GAMBIT_HELPER`) and install with `cmake --install <build> --prefix <prefix> --component mcp`.
- **Tests:**
```bash
ninja -C ./build-tests zinc-mcp zinc_mcp_fake_zinc zinc_mcp_tests zinc_qml_tests
scripts/run_capped.sh ctest --test-dir ./build-tests -R zinc_mcp_tests --output-on-failure
QT_QPA_PLATFORM=offscreen scripts/run_capped.sh ./build-tests/zinc_qml_tests "[mcp]"
```

## Single Instance & Windows

Desktop Zinc runs one process per profile (`src/ui/SingleInstance.cpp`, `WindowManager.cpp`); a second launch opens a new window in the running process unless separate storage (`--db`, `ZINC_DB_PATH`, `ZINC_ATTACHMENTS_DIR`), `--workspace-preview`, or `ZINC_ALLOW_MULTIPLE_INSTANCES` is set. Tests: `zinc_qml_tests "[windows]"`.

## Packaging, Releases & Auto-Update

- **Version bump:** `scripts/update_version.sh X.Y.Z [YYYY-MM-DD]` updates `CMakeLists.txt`, Windows installer `package.xml`, and Linux metainfo.
- **Linux AppImage:** `bash scripts/build_appimage.sh` → `./build/appimage/`. Backends: `appimage-builder` (default), `linuxdeploy`, `linuxdeployqt` (`APPIMAGE_BACKEND=...`, `QT_ROOT=...`, `ZINC_PACKAGE_GAMBIT=OFF`). Runs `scripts/check_appdir_qt_libs.sh`.
- **Debian (.deb):** `scripts/build_arm64deb.sh` (desktop `zinc_<version>_arm64.deb`) and headless `zincd_<version>_<arch>.deb` via `scripts/build_zincd_arm64deb.sh` / `scripts/build_zincd_amd64deb.sh` (wrappers around `scripts/build_zincd_deb.sh <arch>`; selftest: `zinc_build_zincd_deb_selftest`) → `./build/deb/`. Both need a Debian 13 Qt 6.8.2 Release build with `-DZINC_BUILD_DESKTOP=OFF -DZINC_BUILD_DAEMON=ON` in `./build/build-zincd-<arch>-release/`; on an amd64 Debian 13 host: `cmake -S . -B ./build/build-zincd-amd64-release -G Ninja -DCMAKE_BUILD_TYPE=Release -DZINC_BUILD_DESKTOP=OFF -DZINC_BUILD_DAEMON=ON -DZINC_BUILD_TESTS=OFF -DCMAKE_PREFIX_PATH=/usr/lib/x86_64-linux-gnu/cmake` (needs `qt6-base-dev`, `libqt6sql6-sqlite`, `patchelf`, `dpkg-dev`).
- **Windows:** `scripts/build_windows_release.ps1` (add `-Installer` for IFW installer) or `scripts/build_windows_installer.ps1` (`-SkipBuild` to repackage `./build/build-release/bin/`).
- **macOS:** `bash scripts/build_macos_release.sh` → `./build/macos/zinc.app` (and `.dmg` with `ZINC_MACOS_DMG=ON`). Set `ZINC_MACOS_CODESIGN_IDENTITY`, `ZINC_MACOS_NOTARIZE=ON`, `ZINC_MACOS_NOTARY_PROFILE`. Check wiring: `ninja -C ./build/build-debug zinc_macos_codesign_check`.
- **Upload:** `bash scripts/upload_release.sh [--dry-run]` (Linux/macOS) or `powershell -ExecutionPolicy Bypass -File scripts/upload_release.ps1 [-DryRun]`. Configured via `~/.config/Zinc/release-upload.env` (`ZINC_UPLOAD_HOST`, `ZINC_UPLOAD_DIR`). **Never upload into `_site/`** (build output, wiped). Selftest: `zinc_upload_release_selftest`.
- **Desktop auto-update:** `src/ui/AutoUpdater.cpp`, `UpdateInstall.cpp`, `src/ui/updater/apply_update.{sh,ps1}`. Verifies `SHA256SUMS` from the release folder. Test against staging with `ZINC_UPDATE_PAGE_URL=...`. Tests: `zinc_apply_update_selftest`, `zinc_qml_tests "[updates]"`.

## Version Numbers & Sync Compatibility

`client_version_compatibility` (`src/network/hello_policy.hpp`) compares `MAJOR.MINOR.PATCH` in the sync Hello:
- **Patch (`Z`):** Compatible, no warning. Must not change sync protocol, message formats, or DB schema.
- **Minor (`Y`, reset `Z`):** Compatible with "Sync Warning" dialog. Use for additive/tolerant changes and DB schema bumps.
- **Major (`X`, reset `Y, Z`):** Incompatible ("Sync Blocked", connection dropped; pairing still works). Use for breaking protocol/conflict changes.
- `DataStore::kCurrentSchemaVersion` is checked separately and blocks sync on any difference, so a schema change never goes in a patch release.
- Tests: `zinc_qml_tests "[hello-policy]"` and `"[sync]"`.

## Agent Expectations

- Use functional programming principles when possible.
- Follow a test-driven development pattern: implement small changes and test immediately to verify behavior.
- When changing build files or dependencies, keep the commands in this file accurate and prefer minimal, reproducible changes (no local-only hacks).
- If modifying Qt/Android paths, either keep `/home/raleigh/...` as-is (current dev machine) or parameterize via env vars and update this doc accordingly.
