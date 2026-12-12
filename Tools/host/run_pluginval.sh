#!/bin/bash
# Runs pluginval on the built VST3, headless (xvfb-run), and keeps the log in out/pluginval/ (git-ignored).
#
#   Tools/host/run_pluginval.sh [path/to/pluginval] [path/to/Petrichor Piano.vst3]
#
# The pluginval binary comes from the first argument or $PETRICHOR_PLUGINVAL (nothing is downloaded: get v1.0.4 from
# github.com/Tracktion/pluginval/releases). The plug-in defaults to build/PetrichorPiano_artefacts/Release/VST3.
# Strictness 10 (override with $PLUGINVAL_STRICTNESS). Exit code: pluginval's.
set -u
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PV="${1:-${PETRICHOR_PLUGINVAL:-}}"
PLUGIN="${2:-$ROOT/build/PetrichorPiano_artefacts/Release/VST3/Petrichor Piano.vst3}"
LEVEL="${PLUGINVAL_STRICTNESS:-10}"
OUT="$ROOT/out/pluginval"

if [ -z "$PV" ] || [ ! -x "$PV" ]; then
    echo "pluginval not found: pass its path as the first argument or set PETRICHOR_PLUGINVAL" >&2
    exit 2
fi
if [ ! -e "$PLUGIN" ]; then
    echo "plug-in not found: $PLUGIN (build the VST3 first)" >&2
    exit 2
fi
mkdir -p "$OUT"
LOG="$OUT/pluginval-strictness-$LEVEL.log"

echo "pluginval strictness $LEVEL on: $PLUGIN"
xvfb-run -a "$PV" --strictness-level "$LEVEL" --verbose --timeout-ms 1800000 \
    --output-dir "$OUT" --validate "$PLUGIN" > "$LOG" 2>&1
STATUS=$?
echo "exit $STATUS, log: $LOG"
tail -n 5 "$LOG"
exit $STATUS
