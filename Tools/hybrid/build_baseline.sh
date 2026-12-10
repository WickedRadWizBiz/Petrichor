#!/usr/bin/env bash
# Builds the engine-only targets (PetrichorRender, PetrichorTests) of the baseline commit into build-baseline/,
# without touching the working tree or creating git tags/worktrees.
#
#   Tools/hybrid/build_baseline.sh            # build (or confirm) build-baseline/PetrichorRender and PetrichorTests
#
# The baseline is commit 38186b9 (by hash). Its sources are extracted with `git archive` into
# build-baseline/src; the build is idempotent (a stamp file records the extracted hash; a re-run only rebuilds
# what is out of date). build-*/ is git-ignored.
set -euo pipefail

BASELINE=38186b9
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT="$ROOT/build-baseline"
SRC="$OUT/src"
FULL="$(git -C "$ROOT" rev-parse --verify "$BASELINE^{commit}")"

mkdir -p "$OUT"
if [ "$(cat "$OUT/.baseline-commit" 2>/dev/null || true)" != "$FULL" ]; then
  rm -rf "$SRC"
  mkdir -p "$SRC"
  git -C "$ROOT" archive "$FULL" | tar -x -C "$SRC"
  echo "$FULL" > "$OUT/.baseline-commit"
fi

GEN=()
if command -v ninja >/dev/null 2>&1; then GEN=(-G Ninja); fi
cmake -S "$SRC" -B "$OUT" "${GEN[@]}" -DCMAKE_BUILD_TYPE=Release -DPETRICHOR_ENGINE_ONLY=ON >/dev/null
cmake --build "$OUT" --parallel 4 --target PetrichorRender PetrichorTests
echo "baseline $FULL built: $OUT/PetrichorRender $OUT/PetrichorTests"
