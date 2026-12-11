#!/usr/bin/env bash
# Build the project: compile, copy the ELF to build/dot/dot

set -euo pipefail

# Switch to project root
cd "$(dirname "$0")/.."

# Check if the project was setup
command -v esphome >/dev/null || { echo "Project not setup. Run: ./scripts/bootstrap.py, then: source scripts/env.sh" >&2; exit 1; }

# Check if the environment was sourced
[ -x "${NDK_TOOLCHAIN:-}/armv7a-linux-androideabi25-clang" ] || { echo "Environment not sourced. Run: source scripts/env.sh" >&2; exit 1; }

# Compile
esphome compile dot.yaml "$@"

# Copy the artifact
ELF=".esphome/build/dot/.pioenvs/dot/program"
[ -f "$ELF" ] || { echo "Compile failed, no ELF at $ELF" >&2; exit 1; }
mkdir -p build/dot
cp -f "$ELF" build/dot/dot

# Print artifact info
echo "Build complete."
echo "artifact: build/dot/dot"
"$NDK_TOOLCHAIN/llvm-readelf" -h build/dot/dot | grep -E "Class|Machine|Type"
"$NDK_TOOLCHAIN/llvm-readelf" -d build/dot/dot | grep NEEDED || true
