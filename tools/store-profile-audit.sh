#!/usr/bin/env bash
# melopresto-score: audit the MELO_SCORE_STORE_BUILD ("store profile") tree
# for anything that could reach an upstream MuseScore/MuseHub/audio.com host,
# a telemetry/crash endpoint, or any other network destination in the
# background (i.e. without the user clicking a Help/menu link that opens an
# external browser).
#
# This is read-only: it inspects an existing build tree's CMakeCache.txt, the
# repo source, and (if present) the built binary. It does not build anything.
#
# Usage:
#   tools/store-profile-audit.sh [build-dir] [binary-path]
#
#   build-dir    CMake build tree to read CMakeCache.txt from.
#                Default: build.release, falling back to build.debug.
#   binary-path  Built app/binary to run `strings` over.
#                Default: auto-detected under build-dir (macOS .app bundle,
#                or a Linux/Windows mscore binary), if it exists yet.
#
# Exit status is always 0: this is a reporting tool, not a gate. For the
# pass/fail CI gate see tools/check-store-profile.sh.

set -uo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$root"

build_dir="${1:-}"
if [[ -z "$build_dir" ]]; then
    for candidate in build.release build.debug; do
        if [[ -f "$root/$candidate/CMakeCache.txt" ]]; then
            build_dir="$root/$candidate"
            break
        fi
    done
fi
if [[ -n "$build_dir" && "$build_dir" != /* ]]; then
    build_dir="$root/$build_dir"
fi

source "$root/tools/lib/store-profile-checks.sh"

binary_path="${2:-}"
if [[ -z "$binary_path" && -n "$build_dir" ]]; then
    binary_path="$(find_app_binary "$build_dir")"
fi

echo "============================================================"
echo "Store-profile audit"
echo "  repo:   $root"
echo "  build:  ${build_dir:-<not found>}"
echo "  binary: ${binary_path:-<not found>}"
echo "============================================================"

# ------------------------------------------------------------------
# 1. CMake-cache module flags that gate background network behavior.
# ------------------------------------------------------------------
echo
echo "--- 1. Effective module flags (from generated config headers) ---"
# Deliberately avoids bash associative arrays: macOS's /usr/bin/env bash
# resolves to the system /bin/bash (3.2), which predates bash 4 and doesn't
# support them. Plain "key|expected|note" lines keep this script portable
# between that and whatever bash ships in Linux CI.
expect_off_table='
MUSE_MODULE_CLOUD|OFF|compiles out musescore.com/audio.com cloud module entirely (stub substituted)
MUSE_MODULE_UPDATE|OFF|compiles out the app-update-feed module entirely (stub substituted)
MUSE_MODULE_DIAGNOSTICS_CRASHPAD_CLIENT|OFF|compiles out the crashpad crash-upload client
'
# Flags that remain ON in the store profile today and are flagged for review,
# not failure, because turning them off removes a user-visible feature.
review_flags_table='
MUE_BUILD_MUSESOUNDS_MODULE|Muse Sounds online sample library browser (customers-api.musehub.com, updates.musescore.org/feed/musesounds*, support.musehub.com). NOT disabled by the store profile. See section 4.
'

if [[ -f "$build_dir/CMakeCache.txt" ]]; then
    cache="$build_dir/CMakeCache.txt"
    val="$(grep -m1 '^MELO_SCORE_STORE_BUILD:' "$cache" | cut -d= -f2-)"
    printf '  %-42s = %-6s  (expect %s)\n' "MELO_SCORE_STORE_BUILD" "${val:-<unset>}" "ON (the opt-in flag; everything below assumes it is ON)"

    if [[ -z "$framework_config_h$app_config_h" ]]; then
        echo "  NOTE: muse_framework_config.h / app_config.h not found under $build_dir yet;"
        echo "        falling back to CMakeCache.txt, which can show a cached option()"
        echo "        default (e.g. ON) even where MeloScoreStoreProfile.cmake's plain"
        echo "        set(VAR OFF) already overrides it for the actual compile. Re-run"
        echo "        this script after 'cmake --build' has generated those headers for"
        echo "        a trustworthy read."
    fi

    while IFS='|' read -r key expected note; do
        [[ -z "$key" ]] && continue
        if [[ -n "$framework_config_h$app_config_h" ]]; then
            val="$(effective_define "$key" "$framework_config_h" "$app_config_h")"
        else
            val="$(grep -m1 "^${key}:" "$cache" | cut -d= -f2-)"
            val="${val:-UNKNOWN}"
        fi
        status="ok"
        [[ "$val" == "$expected" ]] || status="** NOT $expected (got $val) **"
        printf '  %-42s = %-7s [%s]  %s\n' "$key" "$val" "$status" "$note"
    done <<< "$expect_off_table"
    echo
    echo "  Flags intentionally left ON (feature retained; see section 4):"
    while IFS='|' read -r key note; do
        [[ -z "$key" ]] && continue
        if [[ -n "$framework_config_h$app_config_h" ]]; then
            val="$(effective_define "$key" "$framework_config_h" "$app_config_h")"
        else
            val="$(grep -m1 "^${key}:" "$cache" | cut -d= -f2-)"
            val="${val:-UNKNOWN}"
        fi
        printf '  %-42s = %-7s %s\n' "$key" "$val" "$note"
    done <<< "$review_flags_table"
else
    echo "  (no CMakeCache.txt at $build_dir yet - run cmake configure first)"
fi

echo
echo "  Repo-wide default (buildscripts/melopresto_identity.cmake), applies even"
echo "  without MELO_SCORE_STORE_BUILD: MELO_SCORE_SUPPRESS_UPSTREAM_PROMOTIONS=ON"
echo "  -> muse::productPromotionsEnabled() is compiled to constant-false, which"
echo "     statically disables the startup Muse Sounds auto-update check and the"
echo "     upstream welcome-screen promo carousel, with no runtime toggle to re-enable it."

# ------------------------------------------------------------------
# 2. Source-level inventory of every upstream-pointing string, classified.
# ------------------------------------------------------------------
echo
echo "--- 2. Source-level upstream endpoints and their classification ---"
echo "    (BLOCKED = unreachable in store build; CLICK = user-initiated browser"
echo "     open, never background; LINKED = still compiled+reachable; this is"
echo "     where anything new/unexpected should be triaged)"
echo

print_group() {
    local label="$1" verdict="$2" note="$3"
    shift 3
    echo "  [$verdict] $label"
    echo "         $note"
    for f in "$@"; do
        echo "           - $f"
    done
    echo
}

print_group "musescore.com cloud account / audio.com upload (cloud module)" \
    "BLOCKED" \
    "src/framework/cloud/{musescorecom,audiocom}/* is excluded by the build when MUSE_MODULE_CLOUD=OFF; src/framework/stubs/cloud/* is linked instead." \
    "src/framework/cloud/musescorecom/musescorecomservice.cpp" \
    "src/framework/cloud/audiocom/audiocomservice.cpp"

print_group "App update feed (updates.musescore.org/feed/latest*.xml)" \
    "BLOCKED" \
    "src/framework/update/* is excluded when MUSE_MODULE_UPDATE=OFF; stub used. Also independently hardcoded false in src/framework/update/internal/updateconfiguration.cpp (isAppUpdatable() always returns false, so even a non-store dev build never installs an upstream update). The URL used to additionally leak into the binary as a Qt-resource string (src/app/configs/update.cfg, bundled via src/app/app.qrc) regardless of whether the update module was compiled in; this audit's companion fix moved that file into src/app/update_urls.qrc, which src/app/CMakeLists.txt only adds when MUSE_MODULE_UPDATE is ON, so the string is no longer embedded in store binaries." \
    "src/framework/update/internal/updateconfiguration.cpp" \
    "src/app/configs/update.cfg (now only embedded when MUSE_MODULE_UPDATE=ON)"

print_group "Crash report upload (crashpad client + MUSE_MODULE_DIAGNOSTICS_CRASHREPORT_URL)" \
    "BLOCKED" \
    "src/framework/diagnostics/internal/crashhandler/* and the bundled crashpad_handler binary/thirdparty sources are only built when MUSE_MODULE_DIAGNOSTICS_CRASHPAD_CLIENT=ON (default OFF upstream too; store profile forces it OFF defense-in-depth)." \
    "src/framework/diagnostics/CMakeLists.txt"

print_group "Muse Sounds online marketplace auto-update check (customers-api.musehub.com, updates.musescore.org/feed/musesounds*)" \
    "BLOCKED (background path only)" \
    "src/appshell/internal/startupscenario.cpp calls museSoundsUpdateScenario()->checkForUpdate(false) on every startup, but MuseSoundsCheckUpdateScenario::needCheckForUpdate()/checkForUpdate() both short-circuit on muse::productPromotionsEnabled(), which is compiled to constant-false repo-wide (see section 1). There is no settings UI that can override this at runtime. The module itself (MUE_BUILD_MUSESOUNDS_MODULE) IS still linked in the store profile though - see section 4 for what remains reachable via user action." \
    "src/appshell/internal/startupscenario.cpp" \
    "src/musesounds/internal/musesoundscheckupdatescenario.cpp" \
    "src/framework/global/productpolicy.h"

print_group "Welcome-screen upstream promo carousel (musescore.com, musehub.com, youtube links)" \
    "BLOCKED" \
    "WelcomeDialogModel::init() returns immediately if !productPromotionsEnabled() (constant-false repo-wide), so the carousel is never populated and its destinationUrl strings are never reachable via any button. Strings remain in the binary (dead data)." \
    "src/appshell/qml/MuseScore/AppShell/welcomedialogmodel.cpp"

print_group "Help menu / handbook / forum / contribution links (musescore.org, handbook.musescore.org)" \
    "CLICK (user-initiated, opens external browser) - points upstream, not melopresto.com" \
    "src/appshell/internal/appshellconfiguration.cpp builds these URLs; src/appshell/internal/applicationactioncontroller.cpp opens them via interactive()->openUrl() only in response to a menu click. Per task rules this is allowed as user-initiated, but it still points at musescore.org/handbook.musescore.org rather than melopresto.com -- flagged below as needing Jim's decision." \
    "src/appshell/internal/appshellconfiguration.cpp" \
    "src/appshell/internal/applicationactioncontroller.cpp" \
    "src/framework/global/internal/globalconfiguration.cpp (museScoreUrl)"

print_group "First-launch-setup 'Get free sounds' link (musehub.com)" \
    "CLICK (user-initiated, opens external browser) - points upstream" \
    "FirstLaunchSetupModel only calls interactive()->openUrl() in response to the user pressing a button in the first-run wizard." \
    "src/appshell/qml/MuseScore/AppShell/FirstLaunchSetup/firstlaunchsetupmodel.cpp"

print_group "Muse Sounds marketplace browsing / catalog fetch (customers-api.musehub.com)" \
    "LINKED - reachable via UI, not just background" \
    "Unlike the auto-update check above, actually opening the in-app Muse Sounds browser panel (if the user does so) calls MuseSoundsConfiguration::soundsUri() to query customers-api.musehub.com directly from inside the app (not an external-browser handoff). This is gated only by MUE_BUILD_MUSESOUNDS_MODULE, which the store profile currently leaves at its 'app' build default of ON. Needs Jim's decision - see section 4." \
    "src/musesounds/internal/musesoundsconfiguration.cpp"

print_group "Dev-time code comments linking to musescore.org bug reports" \
    "N/A - source comments only, never compiled into any string" \
    "e.g. '// see https://musescore.org/en/node/174111' explaining a workaround. Not reachable at runtime; excluded from the binary scan below." \
    "(grep -rn 'musescore.org' src --include=*.cpp for the full list)"

print_group "Default (MS Basic) soundfont download from extensions.musescore.org" \
    "N/A - build-time only, not shipped-binary runtime traffic" \
    "buildscripts/cmake/DownloadSoundFont.cmake runs file(DOWNLOAD ...) from https://s3.amazonaws.com/extensions.musescore.org/... during 'cmake configure' (gated by MUE_DOWNLOAD_SOUNDFONT, default ON) to fetch the bundled default playback soundfont (MS Basic.sf3) and bundle it into the install tree. This is the build machine talking to S3 while building, not the shipped app talking to anything at runtime - the .sf3 file itself ships inside the app bundle. Confirms, incidentally, that default/basic playback does NOT depend on the Muse Sounds (musehub.com) module at runtime (see the finding in section 4) - it's served from this bundled soundfont instead." \
    "buildscripts/cmake/DownloadSoundFont.cmake"

# ------------------------------------------------------------------
# 3. Binary string scan.
# ------------------------------------------------------------------
echo "--- 3. Binary string scan for upstream hosts ---"
if [[ -n "$binary_path" && -f "$binary_path" ]]; then
    echo "  scanning: $binary_path"
    echo
    hosts_pattern='musescore\.org|musescore\.com|audio\.com|musehub\.com|sentry|crashpad|breakpad'
    hits="$(strings -a "$binary_path" 2>/dev/null | grep -Ei "$hosts_pattern" | sort -u)"
    if [[ -z "$hits" ]]; then
        echo "  (no matches)"
    else
        echo "$hits" | sed 's/^/  /'
    fi
else
    echo "  (binary not found at '${binary_path:-<none>}' - build may not have finished yet; re-run this script once it has)"
fi

echo
echo "--- 4. Findings that need Jim's decision (user-visible feature impact) ---"
cat <<'EOF'
  1. Muse Sounds online library (MUE_BUILD_MUSESOUNDS_MODULE) is NOT disabled
     by the store profile. Its background auto-update check is already blocked
     (compile-time productPromotionsEnabled()==false, no runtime override), but
     the module is still linked, and if the user opens the in-app Muse Sounds
     browser panel, it queries customers-api.musehub.com and
     support.musehub.com directly (not a Help-link browser handoff - this is
     the app itself making the request). This is outside the three hosts named
     in the COMMON GATE (musescore.org/.com, audio.com, crash-report servers),
     but is the same class of "cloud/marketplace" traffic the store profile is
     meant to eliminate. Confirmed (buildscripts/cmake/DownloadSoundFont.cmake,
     see section 2) that baseline/default playback does NOT depend on this
     module - it uses the separately bundled "MS Basic" soundfont - so turning
     MUE_BUILD_MUSESOUNDS_MODULE off would not break playback in general, only
     remove the optional premium/online sample-library browsing feature. Still
     not disabled here, because it IS a user-visible feature removal and the
     task says no feature is cut without Jim's decision. No code change made
     here; flagging only, with the playback-dependency question now resolved
     for Jim's decision.

  2. Help menu items (Handbook, Ask for Help, Forum) and the first-launch
     "Get free sounds" link still point at musescore.org / handbook.musescore.org
     / musehub.com. These only fire on an explicit user click and open the
     user's external browser (never background traffic), but per the task's
     rule ("user-initiated Help links are allowed only if they point to
     MeloPresto/melopresto.com") they are listed here rather than silently
     left upstream. No code change made here; flagging only.
EOF

echo
echo "============================================================"
echo "Audit complete."
echo "============================================================"
