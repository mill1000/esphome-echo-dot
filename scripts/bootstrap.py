#!/usr/bin/env python3
"""Setup project build dependencies.

Creates the Python environment with the pinned tools (ESPHome, formatters)
and downloads the Android NDK, verified by hash before use.
"""

import os
from pathlib import Path
import subprocess
import sys

REPO = Path(__file__).resolve().parent.parent


def fail(msg: str) -> None:
    raise SystemExit(f"bootstrap: {msg}")


def check_python() -> None:
    # real guard for older workspaces; noqa: ruff's target-version flags it
    if sys.version_info < (3, 12):  # noqa: UP036
        fail(f"python >= 3.12 required, found {sys.version.split()[0]}")


def ensure_venv() -> Path:
    venv = REPO.joinpath(".venv")
    py = venv.joinpath("bin", "python")
    if py.is_file():
        return py
    print("bootstrap: creating .venv")
    subprocess.run([sys.executable, "-m", "venv", str(venv)], check=True)
    return py


def ensure_tools(py: Path) -> None:
    req = REPO.joinpath("tools-requirements.txt")
    marker = REPO.joinpath(".venv", "tools.stamp")
    stamp = req.read_text()
    if marker.is_file() and marker.read_text() == stamp:
        return
    print("bootstrap: installing pinned tools (esphome + formatters)")
    subprocess.run(
        [
            str(py),
            "-m",
            "pip",
            "install",
            "--quiet",
            "--disable-pip-version-check",
            "-r",
            str(req),
        ],
        check=True,
    )
    marker.write_text(stamp)


def ensure_submodules() -> None:
    # Pinned third-party checkouts under external_components/host_compat/deps/
    status = subprocess.run(
        ["git", "submodule", "status", "--recursive"],
        capture_output=True,
        text=True,
        check=True,
    ).stdout
    if any(line and line[0] != " " for line in status.splitlines()):
        print("bootstrap: initializing git submodules (host_deps/deps/)")
        subprocess.run(
            ["git", "submodule", "update", "--init", "--recursive"], check=True
        )
        status = subprocess.run(
            ["git", "submodule", "status", "--recursive"],
            capture_output=True,
            text=True,
            check=True,
        ).stdout
    for line in status.splitlines():
        if line and line[0] != " ":
            fail(f"submodule not at its pinned commit: {line.strip()}")
    print("bootstrap: submodules at their pinned commits")


def ensure_artifacts(py: Path) -> None:
    print("bootstrap: verifying binary artifacts (manifest.yaml)")
    # artifacts.py prints its own error lines; don't stack a traceback on top
    artifacts = REPO.joinpath("scripts", "artifacts.py")
    result = subprocess.run([str(py), str(artifacts)], check=False)
    if result.returncode != 0:
        fail(f"artifact setup failed (exit {result.returncode})")


def main() -> None:
    os.chdir(REPO)
    check_python()
    py = ensure_venv()
    ensure_submodules()
    ensure_tools(py)
    ensure_artifacts(py)
    print("bootstrap: done")
    print(f"  esphome    {py.parent.joinpath('esphome')}")
    print("  artifacts  see manifest.yaml (under build/)")


if __name__ == "__main__":
    main()
