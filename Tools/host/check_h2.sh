#!/bin/bash
# Host-robustness stage H2 (plans/host-robustness.md): one PASS or FAIL line per item.
#
#   Tools/host/check_h2.sh
#
# Environment (all optional):
#   PETRICHOR_JUCE_DIR    a local JUCE 8.0.9 checkout (passed as FETCHCONTENT_SOURCE_DIR_JUCE; otherwise CMake fetches it)
#   PETRICHOR_PLUGINVAL   path to pluginval; if set, item 6 runs it at strictness 10 (otherwise item 6 is SKIP)
#   BUILD                 Release build directory (default build)
#   DEBUG_BUILD           Debug build directory for item 5 (default build-debug)
#   JOBS                  parallel build jobs (default 2)
#   CPUS                  the cores builds and runs are pinned to with taskset (default 0,1)
#   SKIP_BUILD=1          use the existing builds
#
#   item 0  the plug-in builds (VST3 + Standalone, Release) with PETRICHOR_PLUGIN_TESTS, and the scripts exist
#   item 1  state versioning       (PetrichorPluginTests state)
#   item 2  processor hygiene      (PetrichorPluginTests hygiene)
#   item 3  MIDI through the processor (PetrichorPluginTests midi)
#   item 4  automation smoothness  (PetrichorPluginTests automation)
#   item 5  editor lifecycle       (PetrichorPluginTests lifecycle, Debug build: JUCE's leak detector)
#   item 6  pluginval strictness 10 on the VST3
set -u
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$ROOT" || exit 2
BUILD="${BUILD:-build}"
DEBUG_BUILD="${DEBUG_BUILD:-build-debug}"
JOBS="${JOBS:-2}"
PIN=(taskset -c "${CPUS:-0,1}")
OUT="$ROOT/out/h2"
mkdir -p "$OUT"
FAILED=0

report() { # item, ok(0/1), text
    if [ "$2" = 0 ]; then echo "PASS item $1: $3"; else echo "FAIL item $1: $3"; FAILED=1; fi
}

configure() { # build dir, build type, log
    local config=(-S . -B "$1" -DCMAKE_BUILD_TYPE="$2" -DPETRICHOR_PLUGIN_TESTS=ON)
    [ -n "${PETRICHOR_JUCE_DIR:-}" ] && config+=("-DFETCHCONTENT_SOURCE_DIR_JUCE=$PETRICHOR_JUCE_DIR")
    "${PIN[@]}" cmake "${config[@]}" > "$3" 2>&1   # pinned too: configuring builds juceaide
}

# Item 0: configure, build, artefacts, scripts.
BUILD_OK=1
if [ "${SKIP_BUILD:-0}" != 1 ]; then
    if configure "$BUILD" Release "$OUT/configure.log" && "${PIN[@]}" cmake --build "$BUILD" --parallel "$JOBS" > "$OUT/build.log" 2>&1; then
        BUILD_OK=0
    fi
else
    BUILD_OK=0
fi
TESTS="$BUILD/PetrichorPluginTests_artefacts/Release/PetrichorPluginTests"
VST3="$BUILD/PetrichorPiano_artefacts/Release/VST3/Petrichor Piano.vst3"
STANDALONE="$BUILD/PetrichorPiano_artefacts/Release/Standalone/Petrichor Piano"
WARN=$(grep -E "warning:" "$OUT/build.log" 2>/dev/null | grep -E "/(Source|Tests)/" | wc -l)
OK=$BUILD_OK
[ -e "$VST3" ] || OK=1
[ -x "$STANDALONE" ] || OK=1
[ -x "$TESTS" ] || OK=1
[ -x Tools/host/run_pluginval.sh ] || OK=1
[ "$WARN" = 0 ] || OK=1
report 0 $OK "VST3 + Standalone + PetrichorPluginTests built (Release), $WARN warnings in Source/ and Tests/"

# Items 1 to 4: the sections of PetrichorPluginTests (Release).
section() { # item, section, text
    local log="$OUT/$2.log" ok=1
    if [ -x "$TESTS" ] && "${PIN[@]}" xvfb-run -a "$TESTS" "$2" > "$log" 2>&1; then
        grep -q " 0 failures" "$log" && ok=0
    fi
    report "$1" $ok "$3 ($(grep -E '[0-9]+ checks' "$log" | tail -1))"
}
section 1 state      "state versioning (v0, v1 and v2 fixtures, v99, missing, NaN, range, bad data, 28-parameter round trip)"
section 2 hygiene    "processor hygiene (latency, reset, tail, 0 / 8192 samples, mono, no allocation, counter self-check)"
section 3 midi       "MIDI through the processor (channels, V0, CC64/67/120/121/123, 1000 events, UI note queue, editor)"
section 4 automation "automation (28 parameters min <-> max from the message thread at blocks 32 / 4096, click metric + negative control; slider relays, gestures)"

# Item 5: the editor's lifecycle in a Debug build (JUCE's leak detector), 20 open / resize / close cycles.
DEBUG_TESTS="$DEBUG_BUILD/PetrichorPluginTests_artefacts/Debug/PetrichorPluginTests"
DEBUG_OK=1
if [ "${SKIP_BUILD:-0}" != 1 ]; then
    if configure "$DEBUG_BUILD" Debug "$OUT/configure-debug.log" \
       && "${PIN[@]}" cmake --build "$DEBUG_BUILD" --target PetrichorPluginTests --parallel "$JOBS" > "$OUT/build-debug.log" 2>&1; then
        DEBUG_OK=0
    fi
else
    DEBUG_OK=0
fi
LOG5="$OUT/lifecycle-debug.log"
OK=1
BEFORE=$(pgrep -f WebKitWebProcess | sort)
if [ "$DEBUG_OK" = 0 ] && [ -x "$DEBUG_TESTS" ]; then
    "${PIN[@]}" xvfb-run -a -s "-screen 0 2560x1600x24" "$DEBUG_TESTS" lifecycle > "$LOG5" 2>&1
    STATUS=$?
    sleep 2
    LEFT=$(comm -13 <(echo "$BEFORE") <(pgrep -f WebKitWebProcess | sort) | grep -c .)
    LEAKS=$(grep -c "Leaked objects" "$LOG5")
    ASSERTS=$(grep -c "JUCE Assertion failure" "$LOG5")
    # Positive control: the same binary, leaking one processor on purpose, must make the leak detector report it.
    "${PIN[@]}" xvfb-run -a "$DEBUG_TESTS" leakcontrol > "$OUT/leakcontrol-debug.log" 2>&1
    CONTROL=$(grep -c "Leaked objects" "$OUT/leakcontrol-debug.log")
    [ "$STATUS" = 0 ] && grep -q " 0 failures" "$LOG5" && [ "$LEAKS" = 0 ] && [ "$ASSERTS" = 0 ] && [ "$LEFT" = 0 ] \
        && [ "$CONTROL" -gt 0 ] && OK=0
    GROWTH=$(grep -oE "growth over 18 cycles [-0-9.]+ MB" "$LOG5" | tail -1)
    report 5 $OK "editor lifecycle, Debug, 20 cycles (exit $STATUS, $LEAKS leak lines (control: $CONTROL), $ASSERTS assertions, $LEFT WebKitWebProcess left, RSS ${GROWTH:-growth ?}; $(grep -E '[0-9]+ checks' "$LOG5" | tail -1))"
else
    report 5 1 "editor lifecycle: the Debug build failed (log $OUT/build-debug.log)"
fi

# Item 6: pluginval at strictness 10 (never lower).
if [ -n "${PETRICHOR_PLUGINVAL:-}" ]; then
    PLUGINVAL_STRICTNESS=10 "${PIN[@]}" Tools/host/run_pluginval.sh "$PETRICHOR_PLUGINVAL" "$ROOT/$BUILD/PetrichorPiano_artefacts/Release/VST3/Petrichor Piano.vst3" > "$OUT/pluginval.txt" 2>&1
    STATUS=$?
    PVLOG="$ROOT/out/pluginval/pluginval-strictness-10.log"
    OK=1
    [ "$STATUS" = 0 ] && grep -q "SUCCESS" "$PVLOG" 2>/dev/null && grep -q "Strictness level: 10$" "$PVLOG" && OK=0
    RESULT=$(grep -m1 -oE '^\s*(SUCCESS|FAILED)' "$PVLOG" 2>/dev/null | tr -d '[:space:]')
    report 6 $OK "pluginval strictness $(grep -m1 -oE 'Strictness level: [0-9]+' "$PVLOG" | grep -oE '[0-9]+$') on the VST3: exit $STATUS, ${RESULT:-no result} (log out/pluginval/)"
else
    echo "SKIP item 6: pluginval strictness 10 (set PETRICHOR_PLUGINVAL to a pluginval binary)"
fi

exit $FAILED
