#!/usr/bin/env bash
set -euo pipefail
skill_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
repo_root="$(cd -- "$skill_dir/../../.." && pwd)"
exec python3 "$repo_root/scripts/chillog/validate.py" "$@"
