# Setup build environment
# shellcheck shell=bash  # sourced, not executed — no shebang

# Ensure file is sourced, not executed.
if [ -z "${BASH_SOURCE:-}" ] || [ "${BASH_SOURCE:-$0}" = "$0" ]; then
  echo "Source this file to setup the environment: source scripts/env.sh" >&2
  exit 1
fi

# Setup project root
PROJ_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
readonly PROJ_ROOT

# Check if project was setup
readonly ndk_stamp="$PROJ_ROOT/build/android-ndk-r30/.verified"
if [ ! -x "$PROJ_ROOT/.venv/bin/esphome" ] || [ ! -f "$ndk_stamp" ]; then
  echo "Project not setup. Run: $PROJ_ROOT/scripts/bootstrap.py" >&2
  return 1 2>/dev/null || exit 1
fi

# Activate venv
. "$PROJ_ROOT/.venv/bin/activate"

# Setup environment for NDK cross compile
NDK_TOOLCHAIN="$PROJ_ROOT/build/android-ndk-r30/toolchains/llvm/prebuilt/linux-x86_64/bin"
export NDK_TOOLCHAIN
export CC="$NDK_TOOLCHAIN/armv7a-linux-androideabi25-clang"
export CXX="$NDK_TOOLCHAIN/armv7a-linux-androideabi25-clang++"
export AR="$NDK_TOOLCHAIN/llvm-ar"
export OBJDUMP="$NDK_TOOLCHAIN/llvm-objdump"
export READELF="$NDK_TOOLCHAIN/llvm-readelf"

echo "Ready."
echo "venv: $VIRTUAL_ENV"
echo "ndktoolchain: $NDK_TOOLCHAIN"
