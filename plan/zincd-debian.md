# Headless Zinc package for Debian arm64

Ship `zincd_<version>_arm64.deb` for Raspberry Pi OS and Debian Trixie arm64. It installs `zincd`, `zincctl`, and a systemd user unit. The existing `zinc` package continues to provide the desktop application. The two packages should coexist.

## Target setup

```sh
sudo apt install ./zincd_<version>_arm64.deb
systemctl --user enable --now zincd.service
zincctl status
```

Package installation places files on disk. The user starts the service under the account that will own the workspace. For an always-on Pi, document `sudo loginctl enable-linger "$USER"` to start the user manager at boot and keep it running after logout. Include `journalctl --user -u zincd.service` for troubleshooting.

## 1. Default workspace and CLI

- Add a shared default workspace resolver for `DaemonConfig.cpp` and `zincctl_main.cpp`. Use `$XDG_DATA_HOME/zincd/workspace`, falling back to `$HOME/.local/share/zincd/workspace` when XDG data home is unset or empty. Use a daemon-specific path rather than the desktop profile. Preserve existing explicit CLI, config, and environment precedence.
- Record whether the daemon selected the implicit default. First startup creates that workspace and SQLite schema. Explicit workspace paths keep the existing requirement for an initialized workspace. Preserve `zincd --init-workspace <path>` for provisioning custom instances.
- In `DaemonApplication::start`, create the implicit directory with private permissions, canonicalize it, and acquire the existing API ownership claim before initializing storage. Reuse DataStore's workspace initialization and locking path. Check how that path behaves with partial or invalid workspace data before selecting it. Reopen an existing default through the existing-workspace path, preserve stored data on errors, and make retry after interrupted initialization safe. Keep the workspace lock for the daemon lifetime and use the existing teardown on startup failure.
- Have `zincctl` use the same canonical workspace and runtime directory as the default daemon. Check both socket lookups, since `status` uses the control socket and `api` uses the application socket. The default user unit and a normal shell must agree without additional environment exports. Keep `zincctl api` as a client of the running daemon and retain existing API methods and `ui-required` responses. See `src/main.cpp` for the existing `zinc api` startup path, which already enters `QCoreApplication` before GUI setup.

## 2. Default user service

- Add `install/linux/systemd/zincd.service` and install it in the systemd user unit directory. Use the existing user template for restart, timeout, and journal settings. Use `UMask=0077` and start `/usr/bin/zincd --sync` with no required INI file. Use the existing per-user runtime resolution so `zincctl` works from SSH.
- Keep sync off for bare `zincd` and retain explicit peer approval. Keep LAN discovery at its current default and document how to pair by host and port. Preserve the existing templated units for custom source installations.

## 3. Debian artifact

- Add a sibling to `scripts/build_arm64deb.sh`. Build against the Trixie arm64 toolchain or environment with `ZINC_BUILD_DESKTOP=OFF` and `ZINC_BUILD_DAEMON=ON`. Stage the two executables in `/usr/bin`, the default unit in the Trixie systemd user unit directory, and the license under `/usr/share/doc/zincd`. Keep desktop artifacts and custom system-account provisioning files out of this package.
- Derive shared-library dependencies from both staged executables in the target environment, using `dpkg-shlibdeps` or equivalent. Add `libqt6sql6-sqlite` explicitly because Qt loads it at runtime. Inspect `NEEDED` and `RUNPATH` on both binaries and check the resulting package dependency closure. Expect Qt Core, Network, and SQL, plus non-Qt dependencies selected by the build. The package should require no Qt GUI, QML, Quick, or display plugins.
- Follow the desktop builder's version and output conventions. Keep package installation free of service activation, account creation, and workspace initialization. Update `docs/linux-headless-daemon.md` with the short package workflow and document the explicit-workspace workflow for custom deployments.

## Acceptance checks

- Cover default path selection, explicit path precedence, startup from an empty data home, restart with data intact, concurrent first startup, invalid workspace handling, and matching default endpoints for both `zincctl status` and `zincctl api`. Run the daemon tests through `scripts/run_capped.sh` with a desktop-disabled build.
- On clean Trixie arm64, inspect `dpkg-deb -I`, run an APT install simulation, and install over SSH without `DISPLAY` or `WAYLAND_DISPLAY`. Verify the three-command setup, confirm SQLite initialization and an API round trip, then pair with a desktop client and sync a test page. Restart the user service and verify that the workspace and pairing survive. With lingering enabled, verify service startup after reboot before login. Record the clean-image download and installed size.
- Verify that both packages can be installed together and that stopping or removing the headless service package preserves per-user workspace data.
