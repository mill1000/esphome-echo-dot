"""Download/verify/extract the binary artifacts pinned in manifest.yaml."""

import hashlib
import os
from pathlib import Path
import shlex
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


def _ndk_root() -> Path:
    for d in sorted(BUILD.glob("android-ndk-*")):
        if d.joinpath("toolchains").is_dir():
            return d
    fail("NDK not found under build/ — verify the android-ndk artifact first")
    return None  # unreachable


def build_ffmpeg(spec: dict) -> Path:
    """Download/verify the pinned source tarball and build a minimal static
    ffmpeg for the device ABI. Returns the binary (cached under build/)."""
    # armv7a / API 25
    ndk_triple = "armv7a-linux-androideabi25"

    # Minimal audio pipeline for the audio_ffmpeg media source: HTTP transport +
    # the codecs Music Assistant and typical stream URLs actually use, decoded to
    # raw s16le for the drain.
    ffmpeg_components = " ".join(
        f"--enable-{kind}={name}"
        for kind, names in (
            ("protocol", ("file", "http", "pipe")),
            ("decoder", ("flac", "mp3", "aac", "vorbis", "opus", "pcm_s16le")),
            ("encoder", ("pcm_s16le",)),
            ("parser", ("aac", "mpeg4audio", "flac", "vorbis", "opus")),
            ("demuxer", ("flac", "mp3", "aac", "ogg", "wav", "pcm_s16le")),
            ("muxer", ("pcm_s16le",)),
        )
        for name in names
    )

    tar_name = Path(spec["url"]).name  # ffmpeg-9.1.tar.xz
    tar_path = BUILD / tar_name
    prefix = BUILD / "ffmpeg-pkg"
    binary = prefix / "bin" / "ffmpeg"
    stamp = prefix / ".verified"
    if (
        binary.is_file()
        and stamp.is_file()
        and stamp.read_text().strip() == spec["sha256"]
    ):
        return binary

    if not tar_path.is_file():
        download_verified(spec, tar_path)
    else:
        verify(tar_path, spec)

    src = BUILD / tar_name.removesuffix(".tar.xz")
    if not src.is_dir():
        print(f"artifacts: extracting {tar_name}")
        subprocess.run(["tar", "-xf", str(tar_path), "-C", str(BUILD)], check=True)

    tc = _ndk_root() / "toolchains/llvm/prebuilt/linux-x86_64/bin"
    cc, cxx, ar = (
        tc / (ndk_triple + "-clang"),
        tc / (ndk_triple + "-clang++"),
        tc / "llvm-ar",
    )
    strip = tc / "llvm-strip"

    print(f"artifacts: configuring ffmpeg {spec['version']} ({ndk_triple})")
    configure = [
        "./configure",
        f"--prefix={prefix}",
        f"--cc={cc}",
        f"--cxx={cxx}",
        f"--ar={ar}",
        f"--strip={strip}",
        "--disable-everything",
        "--disable-autodetect",
        "--disable-doc",
        "--disable-debug",
        "--enable-cross-compile",
        "--disable-asm",
        "--enable-swresample",
    ]
    configure += shlex.split(ffmpeg_components)
    subprocess.run(configure, cwd=src, check=True)
    print("artifacts: building ffmpeg (static, -j)")
    subprocess.run(["make", f"-j{os.cpu_count() or 4}"], cwd=src, check=True)
    subprocess.run(["make", "install"], cwd=src, check=True)
    stamp.write_text(spec["sha256"] + "\n")
    return binary


def main() -> None:
    os.chdir(REPO)
    BUILD.mkdir(exist_ok=True)
    manifest = yaml.safe_load((REPO / "manifest.yaml").read_text())
    if not isinstance(manifest, dict):
        fail("manifest.yaml must map artifact name -> spec")
    for name, spec in manifest.items():
        kind = spec.get("kind")
        if kind == "unpack-ndk":
            path = unpack_ndk(spec)
            print(f"artifacts: {name} ok at {path}")
        elif kind == "build-ffmpeg":
            path = build_ffmpeg(spec)
            print(f"artifacts: {name} ok at {path}")
        else:
            fail(f"{name}: unknown kind {kind!r}")


if __name__ == "__main__":
    main()
