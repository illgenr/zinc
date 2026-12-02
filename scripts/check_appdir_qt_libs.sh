#!/usr/bin/env bash
# Verifies that a Linux AppDir contains no unreferenced Qt6/ICU shared libraries
# and no *.qmltypes files under usr/qml/.
# Usage: scripts/check_appdir_qt_libs.sh [appdir]
set -euo pipefail

appdir="${1:-build/AppDir}"

if [[ ! -d "${appdir}" ]]; then
  echo "check_appdir_qt_libs: AppDir not found: ${appdir}" >&2
  exit 1
fi

for cmd in readelf python3; do
  if ! command -v "${cmd}" >/dev/null 2>&1; then
    echo "check_appdir_qt_libs: required command not found: ${cmd}" >&2
    exit 1
  fi
done

python3 - "${appdir}" <<'PY'
from collections import deque
from fnmatch import fnmatch
import os
from pathlib import Path
import re
import subprocess
import sys

NEEDED_RE = re.compile(r"\(NEEDED\)\s+Shared library:\s+\[([^\]]+)\]")


def is_elf(path: Path) -> bool:
    try:
        with path.open("rb") as f:
            return f.read(4) == b"\x7fELF"
    except OSError:
        return False


def read_dt_needed(path: Path) -> list[str]:
    env = dict(os.environ, LC_ALL="C")
    res = subprocess.run(
        ["readelf", "-d", str(path)],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        env=env,
        check=False,
    )
    if res.returncode != 0:
        raise RuntimeError(f"readelf -d failed on {path}: {res.stderr.strip()}")
    return NEEDED_RE.findall(res.stdout)


def format_size(num_bytes: int) -> str:
    if num_bytes >= 1024 * 1024:
        return f"{num_bytes / (1024 * 1024):.2f} MiB"
    if num_bytes >= 1024:
        return f"{num_bytes / 1024:.1f} KiB"
    return f"{num_bytes} B"


def collect_root_elfs(appdir: Path) -> list[Path]:
    roots: list[Path] = []
    bin_dir = appdir / "usr/bin"
    if bin_dir.is_dir():
        for root, _, files in os.walk(bin_dir):
            for name in files:
                candidate = Path(root) / name
                resolved = candidate.resolve()
                if resolved.is_file() and is_elf(resolved):
                    roots.append(resolved)

    for rel in ("usr/plugins", "usr/qml"):
        base = appdir / rel
        if not base.is_dir():
            continue
        for root, _, files in os.walk(base):
            for name in files:
                if name.endswith(".so") or ".so." in name:
                    candidate = Path(root) / name
                    resolved = candidate.resolve()
                    if resolved.is_file() and is_elf(resolved):
                        roots.append(resolved)

    # Preserve deterministic order while deduplicating resolved paths.
    seen: set[Path] = set()
    unique: list[Path] = []
    for p in sorted(roots):
        if p not in seen:
            seen.add(p)
            unique.append(p)
    return unique


def build_lib_search_dirs(appdir: Path) -> list[Path]:
    dirs: list[Path] = []
    usr_lib = appdir / "usr/lib"
    if usr_lib.is_dir():
        dirs.append(usr_lib)
        for child in sorted(usr_lib.iterdir()):
            if child.is_dir() and child.name.endswith("-linux-gnu"):
                dirs.append(child)
    gambit_lib = appdir / "usr/bin/gambit/lib"
    if gambit_lib.is_dir():
        dirs.append(gambit_lib)
    return dirs


def resolve_library(soname: str, search_dirs: list[Path], appdir: Path) -> Path | None:
    for d in search_dirs:
        candidate = d / soname
        if candidate.exists():
            resolved = candidate.resolve()
            if resolved.is_file():
                try:
                    resolved.relative_to(appdir)
                except ValueError:
                    return None
                return resolved
    return None


def main() -> int:
    appdir = Path(sys.argv[1]).resolve()
    root_elfs = collect_root_elfs(appdir)
    if not root_elfs:
        print(f"check_appdir_qt_libs: no ELF binaries found in {appdir}/usr/bin", file=sys.stderr)
        return 1

    search_dirs = build_lib_search_dirs(appdir)
    visited: set[Path] = set(root_elfs)
    referenced_libs: set[Path] = set()
    queue: deque[Path] = deque(root_elfs)

    while queue:
        elf = queue.popleft()
        for soname in read_dt_needed(elf):
            resolved = resolve_library(soname, search_dirs, appdir)
            if resolved is None:
                continue
            referenced_libs.add(resolved)
            if resolved not in visited:
                visited.add(resolved)
                queue.append(resolved)

    unreferenced_qt: list[Path] = []
    unreferenced_icu: list[Path] = []
    lib_check_dirs = [appdir / "usr/lib"]
    if (appdir / "usr/lib").is_dir():
        for child in sorted((appdir / "usr/lib").iterdir()):
            if child.is_dir() and child.name.endswith("-linux-gnu"):
                lib_check_dirs.append(child)

    for lib_dir in lib_check_dirs:
        if not lib_dir.is_dir():
            continue
        for entry in sorted(lib_dir.iterdir()):
            if entry.is_symlink() or not entry.is_file():
                continue
            resolved = entry.resolve()
            if resolved in referenced_libs:
                continue
            if fnmatch(entry.name, "libQt6*.so*"):
                unreferenced_qt.append(entry)
            elif fnmatch(entry.name, "libicu*.so*"):
                unreferenced_icu.append(entry)

    qmltypes_files: list[Path] = []
    qml_dir = appdir / "usr/qml"
    if qml_dir.is_dir():
        for root, _, files in os.walk(qml_dir):
            for name in sorted(files):
                if name.endswith(".qmltypes"):
                    qmltypes_files.append(Path(root) / name)

    if unreferenced_qt or unreferenced_icu or qmltypes_files:
        total_bytes = 0

        def report_group(title: str, paths: list[Path]) -> None:
            nonlocal total_bytes
            if not paths:
                return
            print(f"{title} ({len(paths)}):", file=sys.stderr)
            for p in paths:
                size = p.stat().st_size if p.exists() and not p.is_symlink() else 0
                total_bytes += size
                print(f"  {p.relative_to(appdir)} ({format_size(size)})", file=sys.stderr)

        report_group("Unreferenced Qt6 libraries", unreferenced_qt)
        report_group("Unreferenced ICU libraries", unreferenced_icu)
        report_group("Unexpected .qmltypes files", qmltypes_files)
        print(f"Total removable size: {format_size(total_bytes)}", file=sys.stderr)
        return 1

    print(
        f"check_appdir_qt_libs: OK ({len(root_elfs)} root ELFs, "
        f"{len(referenced_libs)} referenced libs, 0 unreferenced Qt6/ICU libs, "
        f"0 .qmltypes in {appdir})"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
PY
