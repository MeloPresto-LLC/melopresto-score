#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
LOG="${FLATPAK_GUI_LOG:-flatpak-gui.log}"
POLL_SECS="${FLATPAK_GUI_POLL_SECS:-90}"

: >"$LOG"

flatpak run --user \
  --env=MU_QT_QPA_PLATFORM=offscreen \
  --env=QT_QPA_PLATFORM=offscreen \
  --env=QT_QUICK_BACKEND=software \
  com.melopresto.score >>"$LOG" 2>&1 &
app_pid=$!

status=0
ready=0
deadline=$((SECONDS + POLL_SECS))
while ((SECONDS < deadline)); do
  probe_rc=0
  python3 "$ROOT/.github/scripts/flatpak_gui_smoke_check.py" --log "$LOG" --probe || probe_rc=$?
  if ((probe_rc == 0)); then
    ready=1
    break
  fi
  if ((probe_rc == 2)); then
    break
  fi
  if ! kill -0 "$app_pid" 2>/dev/null; then
    wait "$app_pid" || status=$?
    break
  fi
  sleep 2
done

if ((ready == 1)); then
  kill "$app_pid" 2>/dev/null || true
  wait "$app_pid" 2>/dev/null || status=$?
fi

if ((ready == 0)) && kill -0 "$app_pid" 2>/dev/null; then
  kill "$app_pid" 2>/dev/null || true
  wait "$app_pid" 2>/dev/null || status=$?
fi

cat "$LOG"
python3 "$ROOT/.github/scripts/flatpak_gui_smoke_check.py" --log "$LOG" --exit-code "${status:-0}"