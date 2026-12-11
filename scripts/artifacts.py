"""Download/verify/process the binary artifacts pinned in manifest.yaml."""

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

# Manifest entry keys the script understands (anything else is a typo).
ENTRY_KEYS = {
    "version",
    "url",
    "size",
    "sha256",
    "sha1",
    "dest",
    "base-url",
    "files",
    "post",
}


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


def fetch_verified(spec: dict, dest: Path) -> Path:
    """Verify the file at dest against the spec; download it if missing."""
    if dest.is_file():
        verify(dest, spec)
    else:
        dest.parent.mkdir(parents=True, exist_ok=True)
        download_verified(spec, dest)
    return dest


def stamp_ok(path: Path, spec: dict) -> bool:
    """True when path holds the pin's sha256 stamp (processed for this pin)."""
    return path.is_file() and path.read_text(encoding="utf-8").strip() == spec["sha256"]


def unpack_task(archive: Path, spec: dict) -> Path:
    """Extract a fetched archive under build/; return the unpacked root dir.

    The archive's entries carry their own top-level directory (which becomes
    the root). Unpacking is skipped when the root's sha256 stamp matches the
    pin — a changed archive re-unpacks from the (already verified) file.
    """
    if archive.suffix == ".zip":
        listing = ["unzip", "-Z", "-1", str(archive)]
        extract = ["unzip", "-q", "-o", str(archive), "-d", str(BUILD)]
    elif archive.suffixes[-2:] == [".tar", ".xz"]:
        listing = ["tar", "-tf", str(archive)]
        extract = ["tar", "-xf", str(archive), "-C", str(BUILD)]
    else:
        fail(f"{archive.name}: unsupported archive format")
    if not shutil.which(extract[0]):
        fail(f"{extract[0]} not found. Install it and re-run.")
    first_entry = subprocess.run(
        listing, capture_output=True, text=True, check=True
    ).stdout.splitlines()
    if not first_entry:
        fail(f"{archive.name}: empty archive")
    root = BUILD / first_entry[0].partition("/")[0]

    if root.is_dir() and stamp_ok(root / ".verified", spec):
        return root

    if root.exists():
        shutil.rmtree(root)
    print(f"artifacts: unpacking {archive.name} -> {root.name}/")
    # unzip/tar restore the symlinks (NDK toolchain shims, etc.) faithfully
    subprocess.run(extract, check=True)
    (root / ".verified").write_text(spec["sha256"] + "\n")
    return root


def _ndk_root() -> Path:
    for d in sorted(BUILD.glob("android-ndk-*")):
        if d.joinpath("toolchains").is_dir():
            return d
    fail("NDK not found under build/ — verify the android-ndk artifact first")
    return None  # unreachable


def build_task(options: dict, spec: dict) -> Path:
    """Cross-build an autotools project with the pinned NDK; return the
    output binary (cached under build/).

    Options (manifest): source (extracted dir under build/), prefix (install
    prefix under build/), triple (NDK target triple), configure (raw
    ./configure flags), output (result path under prefix). Rebuilds when the
    pin's stamp does not match.
    """
    prefix = BUILD / options["prefix"]
    binary = prefix / options["output"]
    stamp = prefix / ".verified"
    if binary.is_file() and stamp_ok(stamp, spec):
        return binary

    source = BUILD / options["source"]
    if not source.is_dir():
        fail(f"{source}: source dir missing — the unpack step must run first")

    tc = _ndk_root() / "toolchains/llvm/prebuilt/linux-x86_64/bin"
    triple = options["triple"]
    configure = [
        "./configure",
        f"--prefix={prefix}",
        f"--cc={tc / (triple + '-clang')}",
        f"--cxx={tc / (triple + '-clang++')}",
        f"--ar={tc / 'llvm-ar'}",
        f"--strip={tc / 'llvm-strip'}",
    ]
    configure += options.get("configure", [])
    print(f"artifacts: configuring {source.name} ({triple})")
    subprocess.run(configure, cwd=source, check=True)
    print("artifacts: building (static, -j)")
    subprocess.run(["make", f"-j{os.cpu_count() or 4}"], cwd=source, check=True)
    subprocess.run(["make", "install"], cwd=source, check=True)
    stamp.write_text(spec["sha256"] + "\n")
    return binary


def process(name: str, spec: dict) -> Path:
    """Fetch a manifest entry's files, then run its post steps in order.

    Single-file entries fetch under build/ and may declare post steps
    (unpack, build). Multi-file entries (models) fetch their files into the
    dest dir and declare none. Returns the entry's result path.
    """
    if "files" in spec:
        if spec.get("post"):
            fail(f"{name}: post steps require a single-file entry")
        root = REPO / spec["dest"]
        for file_spec in spec["files"]:
            file_spec = dict(file_spec)
            suffix = file_spec["dest"].rsplit(".", 1)[-1]
            file_spec["url"] = f"{spec['base-url']}.{suffix}"
            fetch_verified(file_spec, root / file_spec.pop("dest"))
        return root

    archive = fetch_verified(spec, BUILD / Path(spec["url"]).name)
    result = archive
    for task in spec.get("post", []):
        if task == "unpack":
            result = unpack_task(archive, spec)
        elif isinstance(task, dict) and list(task) == ["build"]:
            result = build_task(task["build"], spec)
        else:
            fail(f"{name}: unknown post step {task!r}")
    return result


def main() -> None:
    os.chdir(REPO)
    BUILD.mkdir(exist_ok=True)
    manifest = yaml.safe_load((REPO / "manifest.yaml").read_text())
    if not isinstance(manifest, dict):
        fail("manifest.yaml must map artifact name -> spec")
    for name, spec in manifest.items():
        unknown = set(spec) - ENTRY_KEYS
        if unknown:
            fail(f"{name}: unknown manifest key(s) {sorted(unknown)}")
        path = process(name, spec)
        print(f"artifacts: {name} ok at {path}")


if __name__ == "__main__":
    main()
