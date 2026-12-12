#!/bin/bash
# Host-robustness stage H2 (plans/host-robustness.md): one PASS or FAIL line per item.
#
#   Tools/host/check_h2.sh
#
# Environment (all optional):
#   PETRICHOR_JUCE_DIR    a local JUCE 8.0.9 checkout (passed as FETCHCONTENT_SOURCE_DIR_JUCE; otherwise CMake fetches it)
#   PETRICHOR_PLUGINVAL   path to pluginval; if set, runs Tools/host/run_pluginval.sh and prints an INFO line (not a PASS/FAIL)
#   BUILD                 build directory (default build)
#   JOBS                  parallel build jobs (default 2)
#   SKIP_BUILD=1          use the existing build
#
#   item 0  the plug-in builds (VST3 + Standalone, Release) with PETRICHOR_PLUGIN_TESTS, and the scripts exist
#   item 1  state versioning       (PetrichorPluginTests state)
#   item 2  processor hygiene      (PetrichorPluginTests hygiene)
#   item 3  MIDI through the processor (PetrichorPluginTests midi)
set -u
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$ROOT" || exit 2
BUILD="${BUILD:-build}"
JOBS="${JOBS:-2}"
OUT="$ROOT/out/h2"
mkdir -p "$OUT"
FAILED=0

report() { # item, ok(0/1), text
    if [ "$2" = 0 ]; then echo "PASS item $1: $3"; else echo "FAIL item $1: $3"; FAILED=1; fi
}

# Item 0: configure, build, artefacts, scripts.
BUILD_OK=1
if [ "${SKIP_BUILD:-0}" != 1 ]; then
    CONFIG=(-S . -B "$BUILD" -DCMAKE_BUILD_TYPE=Release -DPETRICHOR_PLUGIN_TESTS=ON)
    [ -n "${PETRICHOR_JUCE_DIR:-}" ] && CONFIG+=("-DFETCHCONTENT_SOURCE_DIR_JUCE=$PETRICHOR_JUCE_DIR")
    if cmake "${CONFIG[@]}" > "$OUT/configure.log" 2>&1 && cmake --build "$BUILD" --parallel "$JOBS" > "$OUT/build.log" 2>&1; then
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

# Items 1 to 3: the sections of PetrichorPluginTests.
section() { # item, section, text
    local log="$OUT/$2.log" ok=1
    if [ -x "$TESTS" ] && xvfb-run -a "$TESTS" "$2" > "$log" 2>&1; then
        grep -q " 0 failures" "$log" && ok=0
    fi
    report "$1" $ok "$3 ($(grep -E '[0-9]+ checks' "$log" | tail -1))"
}
section 1 state   "state versioning (v0 fixture, v99, missing, NaN, range, bad data, 27-parameter round trip)"
section 2 hygiene "processor hygiene (latency, reset, tail, 0 / 8192 samples, mono, no allocation)"
section 3 midi    "MIDI through the processor (channels, V0, CC64/67/120/121/123, same-sample pairs, 1000 events, keyboard, editor)"

if [ -n "${PETRICHOR_PLUGINVAL:-}" ]; then
    Tools/host/run_pluginval.sh "$PETRICHOR_PLUGINVAL" > "$OUT/pluginval.txt" 2>&1
    echo "INFO pluginval strictness 10: exit $? (log out/pluginval/, summary $OUT/pluginval.txt)"
fi

exit $FAILED
