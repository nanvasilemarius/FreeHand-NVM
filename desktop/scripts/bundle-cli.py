"""
File: desktop/scripts/bundle-cli.py
Created: 2026-12-10 | Modified: 2026-12-10
License: MIT (FreeHand contributors)

Summary:
  Cross-platform Python bundler that packages FreeHand's CLI into desktop/runtime/freehand/ using
  PyInstaller on the active global Python interpreter (no POSIX /bin/sh or local .venv required).

Role:        desktop-build-tooling
Invariants:  zero local venv creation | supports Windows (.exe), macOS, and Linux
Connects:    desktop/bundle_entry.py -> this -> desktop/runtime/freehand/
Depends:
  - sys, pathlib, subprocess: stdlib invocation of PyInstaller on the global Python interpreter.
VerifiedBy:  python desktop/scripts/bundle-cli.py --check
"""
from __future__ import annotations

import argparse
import os
import subprocess
import sys
from pathlib import Path

REPOSITORY_ROOT = Path(__file__).resolve().parents[2]


def build_command(python_executable: str) -> list[str]:
    separator = ";" if os.name == "nt" else ":"
    return [
        python_executable, "-m", "PyInstaller",
        "--noconfirm", "--clean", "--onedir", "--name", "freehand",
        "--distpath", str(REPOSITORY_ROOT / "desktop" / "runtime"),
        "--workpath", str(REPOSITORY_ROOT / "desktop" / ".pyinstaller"),
        "--specpath", str(REPOSITORY_ROOT / "desktop" / ".pyinstaller"),
        "--paths", str(REPOSITORY_ROOT / "src"),
        "--collect-data", "freehand",
        "--hidden-import", "freehand.terminal_child",
        "--hidden-import", "freehand.acp_mcp",
        "--hidden-import", "freehand.filelock",
        "--add-data", f"{REPOSITORY_ROOT / 'src' / 'freehand' / 'web'}{separator}freehand/web",
        str(REPOSITORY_ROOT / "desktop" / "bundle_entry.py"),
    ]


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Bundle the FreeHand CLI with PyInstaller.")
    parser.add_argument("--check", action="store_true", help="Print the PyInstaller command without running it.")
    args = parser.parse_args(argv)
    command = build_command(sys.executable)
    if args.check:
        print(" ".join(command))
        return 0
    return subprocess.run(command, cwd=REPOSITORY_ROOT, check=False).returncode


if __name__ == "__main__":
    raise SystemExit(main())
