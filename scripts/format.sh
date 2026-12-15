#!/usr/bin/env bash
# Format project per ESPHome's rules: ruff, clang-format, shfmt, shellcheck, yamllint

set -euo pipefail

# Switch to project root
cd "$(dirname "$0")/.."

# Check if tools are available
for tool in ruff clang-format shfmt shellcheck yamllint; do
  command -v "$tool" >/dev/null || {
    echo "format: $tool not on PATH — source scripts/env.sh first" >&2
    exit 1
  }
done

# Run ruff
ruff check --fix .
ruff format .

# Run yamllint
yml_rules='line-length: disable, truthy: disable, document-start: disable'
yamllint_opts="{extends: default, rules: {$yml_rules}}"
yaml_files="dot.yaml manifest.yaml device-*.yaml $(find ./devices -type f -name '*.yaml' 2>/dev/null)"
# shellcheck disable=SC2086  # intentional word splitting: file list
yamllint -d "$yamllint_opts" $yaml_files

# Run clang-format
# Exclude vendored deps: they are third-party checkouts and must not be reformatted
cc_files="$(find ./external_components -path './external_components/host_compat/deps' -prune -o -type f \( -name '*.c' -o -name '*.cc' -o -name '*.cpp' -o -name '*.h' -o -name '*.hpp' \) -print 2>/dev/null || true)"
if [ -n "$cc_files" ]; then
  # shellcheck disable=SC2086  # intentional word splitting: file list
  clang-format -i $cc_files
fi

# Run shfmt and shellcheck on shell scripts. The on-device scripts run under
# busybox ash, so they are held to the posix dialect; host scripts are bash.
sh_files="$(find ./scripts ./devices -type f -name '*.sh' -print 2>/dev/null || true)"
# shellcheck disable=SC2086  # intentional word splitting: file list
for f in $sh_files; do
  if head -1 "$f" | grep -q '^#!/system/bin/sh'; then
    shfmt -i 2 -ci -ln posix -w "$f"
    shellcheck -S warning -s sh "$f"
  else
    shfmt -i 2 -ci -ln bash -w "$f"
    shellcheck -S warning -s bash "$f"
  fi
done

echo "Format done."
