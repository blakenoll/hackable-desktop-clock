#!/bin/sh
# Run the same checks CI runs, plus the rule checks and face render comparison. Exits non-zero on the first failure.
# Prints one line per passing step (to save agent tokens) and the end of the log for a failing one.
# Usage: sh docs/tools/verify.sh [--base <ref>]   (base defaults to origin/main; used to decide which checks apply)
set -e
cd "$(dirname "$0")/../.."
export PATH="$PATH:$HOME/.platformio/penv/bin"

BASE=origin/main
[ "$1" = "--base" ] && BASE=$2
CHANGED=$( (git diff --name-only "$BASE"...HEAD; git diff --name-only HEAD; git ls-files --others --exclude-standard) 2>/dev/null | sort -u)
LOG=$(mktemp)
trap 'rm -f "$LOG"' EXIT

step() {  # step <name> <command...>
  name=$1; shift
  if "$@" >"$LOG" 2>&1; then
    echo "ok    $name"
  else
    echo "FAIL  $name: $*"
    tail -n 60 "$LOG"
    exit 1
  fi
}
touched() { echo "$CHANGED" | grep -v '^include/secrets\.h$' | grep -qE "$1"; }

step "docs consistency" python3 docs/tools/check.py

step "rules" python3 docs/tools/rules.py --base "$BASE"
grep '^REVIEW' "$LOG" || true

if touched '^(src/|include/|platformio\.ini|fix_tft\.py|git_version\.py|lib/)'; then
  step "firmware build" pio run
else
  echo "skip  firmware build (no compiled files changed)"
fi

if touched '^(custom_components/|tests/home_assistant/|src/api/)'; then
  step "Home Assistant tests" python3 -m pytest tests/home_assistant -q
else
  echo "skip  Home Assistant tests (no API or integration changes)"
fi

rm -rf .pio/eval  # never leave an older report behind
if touched '^(src/ui/|src/data/weather_format|src/data/aircraft\.h|include/lv_conf\.h|docs/tools/sim/)'; then
  step "face renders" python3 docs/tools/sim/compare.py --base "$BASE"
  cat .pio/eval/report.txt
else
  echo "skip  face renders (no UI changes)"
fi

echo "VERIFY PASSED"
