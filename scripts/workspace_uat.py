#!/usr/bin/env python3
"""Prepare and launch isolated Linux workspace acceptance sessions."""

import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


MARKER = ".zinc-uat-session.json"


def prepare():
    root = Path(tempfile.mkdtemp(prefix="zinc-workspace-uat-"))
    for device in ("a", "b"):
        for directory in ("workspace", "config", "data", "cache"):
            (root / device / directory).mkdir(parents=True)
    samples = root / "samples"
    (samples / "folder" / "nested").mkdir(parents=True)
    (samples / "folder" / "empty").mkdir()
    (samples / "folder" / ".hidden").write_bytes(b"Hidden content must survive transfer.\n")
    (samples / "folder" / "nested" / "notes.txt").write_text(
        "Original folder content. Edit the managed copy to test Send changes.\n"
    )
    (samples / "small.txt").write_text("Original small document.\n")
    (samples / "binary-2MiB.bin").write_bytes(bytes(range(256)) * 8192)
    (root / MARKER).write_text(json.dumps({"version": 1}) + "\n")
    return root


def session_root(value):
    root = Path(value).expanduser().resolve()
    try:
        if json.loads((root / MARKER).read_text()) != {"version": 1}:
            raise ValueError("unsupported session version")
        for device in ("a", "b"):
            for name in ("workspace", "config", "data", "cache"):
                path = root / device / name
                if not path.is_dir() or path.resolve() != path:
                    raise ValueError(f"missing or redirected session directory: {path}")
    except (OSError, ValueError) as error:
        raise argparse.ArgumentTypeError(f"Not an intact UAT session: {error}") from error
    return root


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    actions = parser.add_subparsers(dest="action", required=True)
    actions.add_parser("prepare", help="create a new disposable session; print its path")
    launch = actions.add_parser("launch", help="launch one profile; reuse it for restart tests")
    launch.add_argument("session", type=session_root)
    launch.add_argument("device", choices=("a", "b"))
    launch.add_argument("--binary", type=Path,
                        default=Path(__file__).resolve().parents[1] / "build/build-debug/bin/zinc")
    args = parser.parse_args()
    if args.action == "prepare":
        print(prepare())
        return 0
    if not sys.platform.startswith("linux"):
        parser.error("This launcher isolates Linux XDG profiles; native-platform UAT remains separate.")
    binary = args.binary.expanduser().resolve()
    if not binary.is_file() or not os.access(binary, os.X_OK):
        parser.error(f"Build the desktop debug application first: {binary}")
    profile = args.session / args.device
    environment = os.environ.copy()
    # Environment-controlled compatibility stores must never bypass the UAT profile.
    for key in ("ZINC_DB_PATH", "ZINC_ATTACHMENTS_DIR"):
        environment.pop(key, None)
    for key, directory in (("XDG_CONFIG_HOME", "config"), ("XDG_DATA_HOME", "data"),
                           ("XDG_CACHE_HOME", "cache")):
        environment[key] = str(profile / directory)
    print(f"Device {args.device.upper()}: Workspace → Open Workspace → {profile / 'workspace'}")
    print(f"Import samples from {args.session / 'samples'}")
    print("Automatic sync is disabled. Pair/start sync explicitly for two-device checks.")
    print(f"Console log: {profile / 'console.log'}", flush=True)
    with (profile / "console.log").open("ab") as log:
        return subprocess.call([str(binary), "--no-sync"], env=environment, stdout=log, stderr=log)


if __name__ == "__main__":
    sys.exit(main())
