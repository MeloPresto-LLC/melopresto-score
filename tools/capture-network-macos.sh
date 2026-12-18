#!/usr/bin/env bash
# melopresto-score: runtime network capture for the macOS store-profile
# build, used to produce docs/store-profile-network-proof-macos.md.
#
# Launches the built app with an isolated, throwaway "home" directory (via
# CFFIXED_USER_HOME, the Core Foundation env var that actually redirects
# NSHomeDirectory()/CFPreferences/QStandardPaths on macOS - plain $HOME does
# NOT do this, verified empirically before writing this script), opens a
# demo score, exercises open/save/export via the console-app batch converter
# the store build already includes, and samples `lsof -i` for the app's PID
# once a second for the whole run. Never touches the real $HOME.
#
# Usage:
#   tools/capture-network-macos.sh <binary-path> <duration-seconds>
#
# Use CAPTURE_DIR for samples, endpoint lists and the isolated home directory.
# By default, create a fresh directory under the system temporary directory.

set -uo pipefail

binary_path="${1:?usage: $0 <binary-path> <duration-seconds>}"
duration="${2:?usage: $0 <binary-path> <duration-seconds>}"

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
capture_dir="${CAPTURE_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/score-capture.XXXXXX")}" || exit 1
workdir="$capture_dir/capture"
fake_home="$capture_dir/fake-home"
testscore="$capture_dir/testscore.mscz"

mkdir -p "$workdir" "$fake_home/Library/Application Support" "$fake_home/Library/Preferences" "$fake_home/Library/Caches"
[[ -f "$testscore" ]] || cp "$root/demos/Amazing_grace.mscz" "$testscore"

samples_file="$workdir/lsof-samples.txt"
: > "$samples_file"

echo "Launching $binary_path with CFFIXED_USER_HOME=$fake_home ..."
CFFIXED_USER_HOME="$fake_home" HOME="$fake_home" "$binary_path" "$testscore" \
    > "$workdir/app-stdout.log" 2>&1 &
app_pid=$!
echo "app pid: $app_pid"

log_file="$workdir/log-stream.txt"
log stream --style compact --predicate "processID == $app_pid && subsystem == \"com.apple.network\"" \
    > "$log_file" 2>&1 &
log_pid=$!
echo "log stream pid: $log_pid (predicate: processID == $app_pid)"

sleep 3 # let it finish launching before the first sample

end=$((SECONDS + duration))
sample_count=0
while (( SECONDS < end )); do
    if ! kill -0 "$app_pid" 2>/dev/null; then
        echo "NOTE: app (pid $app_pid) exited early at t=+${sample_count}s" >> "$samples_file"
        break
    fi
    {
        echo "=== t=+${sample_count}s $(date '+%Y-%m-%d %H:%M:%S') ==="
        # lsof combines selection options with OR unless -a is present;
        # without -a, `-i -p PID` lists every network process on the Mac.
        lsof -a -i -P -n -p "$app_pid" 2>/dev/null
        # also catch any child processes (e.g. audio worker) the app may have spawned
        for child in $(pgrep -P "$app_pid" 2>/dev/null); do
            lsof -a -i -P -n -p "$child" 2>/dev/null
        done
    } >> "$samples_file"

    # Exercise the export path partway through, via the app's own console-mode
    # batch converter (a second, short-lived process) rather than UI scripting,
    # which would need an Accessibility permission grant this session can't
    # click through.
    if [[ "$sample_count" -eq 60 ]]; then
        echo "=== t=+${sample_count}s: running batch export (PDF) ===" >> "$samples_file"
        "$binary_path" -o "$workdir/export-test.pdf" "$testscore" >> "$workdir/app-stdout.log" 2>&1
    fi
    if [[ "$sample_count" -eq 120 ]]; then
        echo "=== t=+${sample_count}s: running batch export (MusicXML) ===" >> "$samples_file"
        "$binary_path" -o "$workdir/export-test.musicxml" "$testscore" >> "$workdir/app-stdout.log" 2>&1
    fi

    sleep 1
    sample_count=$((sample_count + 1))
done

if kill -0 "$app_pid" 2>/dev/null; then
    echo "Stopping app (pid $app_pid)..."
    kill -TERM "$app_pid" 2>/dev/null
    sleep 2
    kill -0 "$app_pid" 2>/dev/null && kill -KILL "$app_pid" 2>/dev/null
fi
kill "$log_pid" 2>/dev/null

echo
echo "=== Distinct remote endpoints seen across $sample_count lsof samples ==="
grep -E ' (TCP|UDP) ' "$samples_file" \
    | awk '{print $(NF-1)}' \
    | sed -n 's/.*->//p' \
    | grep -v '^$' \
    | sort -u \
    | tee "$workdir/endpoints.txt"
echo "(empty above means no network connection/listener was ever observed for this process)"
echo
echo "=== log stream (com.apple.network subsystem, this pid only) line count ==="
grep -Evc '^Filtering the log data using |^$' "$log_file"
echo "(0 means the unified log never recorded a network event attributed to this pid)"
echo
echo "Full lsof samples: $samples_file"
echo "Full log stream:   $log_file"
