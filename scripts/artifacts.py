"""Download/verify/extract the binary artifacts pinned in manifest.yaml."""

import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import urllib.request

import yaml

REPO = Path(__file__).resolve().parent.parent
BUILD = REPO.joinpath("build")
CHUNK = 1 << 20  # 1 MiB


def fail(msg: str) -> None:
    raise SystemExit(f"artifacts: {msg}")


def sha256_of(path: Path) -> str:
    h = hashlib.sha256()
    with Path(path).open("rb") as f:
        for chunk in iter(lambda: f.read(CHUNK), b""):
            h.update(chunk)
    return h.hexdigest()


def sha1_of(path: Path) -> str:
    h = hashlib.sha1()
    with Path(path).open("rb") as f:
        for chunk in iter(lambda: f.read(CHUNK), b""):
            h.update(chunk)
    return h.hexdigest()


def verify(path: Path, spec: dict) -> None:
    if path.stat().st_size != spec["size"]:
        fail(f"{path}: size {path.stat().st_size} != manifest {spec['size']}")
    digest = sha256_of(path)
    if digest != spec["sha256"]:
        fail(f"{path}: sha256 {digest} != manifest {spec['sha256']}")
    if "sha1" in spec and sha1_of(path) != spec["sha1"]:
        fail(f"{path}: sha1 does not match the publisher's official value")


def download_verified(spec: dict, dest: Path) -> None:
    tmp = dest.with_suffix(dest.suffix + ".tmp")
    if tmp.exists():
        tmp.unlink()
    print(f"artifacts: downloading {spec['url']} ({spec['size']} bytes)")
    with (
        urllib.request.urlopen(spec["url"], timeout=60) as resp,
        Path(tmp).open("wb") as f,
    ):
        shutil.copyfileobj(resp, f, CHUNK)
    verify(tmp, spec)
    tmp.rename(dest)


def unpack_ndk(spec: dict) -> Path:
    """Fetch the NDK zip and unpack it. Returns the dir."""
    zip_name = Path(spec["url"]).name
    zip_path = BUILD.joinpath(zip_name)
    # android-ndk-r30-linux.zip -> android-ndk-r30 (strip .zip + platform). The
    # zip's entries already carry that top-level directory, so the entries
    # unpack directly under BUILD.
    root = BUILD.joinpath(zip_name.removesuffix(".zip").removesuffix("-linux"))
    stamp = root.joinpath(".verified")
    marker_ok = (
        stamp.is_file()
        and stamp.read_text().strip() == spec["sha256"]
        and root.joinpath("toolchains").is_dir()
    )
    if marker_ok:
        return root

    if zip_path.is_file():
        verify(zip_path, spec)
    else:
        download_verified(spec, zip_path)

    if not shutil.which("unzip"):
        fail("unzip not found. Install unzip and re-run.")
    if root.exists():
        shutil.rmtree(root)
    print(f"artifacts: unpacking {zip_name} -> {root.name}/")
    # unzip restores the symlinks that make up the NDK's toolchain shims
    subprocess.run(["unzip", "-q", "-o", str(zip_path), "-d", str(BUILD)], check=True)
    stamp.write_text(spec["sha256"] + "\n")
    return root


def main() -> None:
    os.chdir(REPO)
    BUILD.mkdir(exist_ok=True)
    manifest = yaml.safe_load((REPO / "manifest.yaml").read_text())
    if not isinstance(manifest, dict):
        fail("manifest.yaml must map artifact name -> spec")
    for name, spec in manifest.items():
        if spec.get("kind") == "unpack-ndk":
            path = unpack_ndk(spec)
            print(f"artifacts: {name} ok at {path}")
        else:
            fail(f"{name}: unknown kind {spec.get('kind')!r}")


if __name__ == "__main__":
    main()
