#!/usr/bin/env bash
set -u

script_dir="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
if "$script_dir/check-store-profile.sh" >"${TMPDIR:-/tmp}/score-store-profile.out" 2>&1; then
  echo "expected fail-closed store-profile stub to fail" >&2
  exit 1
fi
grep -q 'TODO(row 3)' "${TMPDIR:-/tmp}/score-store-profile.out"
echo "check-store-profile fail-closed test passed"
