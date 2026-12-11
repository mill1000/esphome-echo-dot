#!/usr/bin/env bash
# Format project per ESPHome's rules: ruff, clang-format, yamllint

set -euo pipefail

# Switch to project root
cd "$(dirname "$0")/.."

# Check if tools are available
for tool in ruff clang-format yamllint; do
  command -v "$tool" >/dev/null || { echo "format: $tool not on PATH — source scripts/env.sh first" >&2; exit 1; }
done

# Run ruff
ruff check --fix .
ruff format .

# Run yamllint
yml_rules='line-length: disable, truthy: disable, document-start: disable'
yamllint_opts="{extends: default, rules: {$yml_rules}}"
yamllint -d "$yamllint_opts" dot.yaml manifest.yaml

# Run clang-fromat
# Exclude vendored deps: they are third-party checkouts and must not be reformatted
cc_files="$(find ./external_components ./biscuit -path './external_components/host_compat/deps' -prune -o -type f \( -name '*.c' -o -name '*.cc' -o -name '*.cpp' -o -name '*.h' -o -name '*.hpp' \) -print 2>/dev/null || true)"
if [ -n "$cc_files" ]; then
  clang-format -i $cc_files
fi

echo "Format done."