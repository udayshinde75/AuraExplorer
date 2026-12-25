#!/usr/bin/env bash
# Starts the newest build: scripts/run.sh [options and addresses for aura]
# AURA_PRESET=<name> picks a build. The browser starts and stops the backend itself.
set -euo pipefail
cd "$(dirname "$0")/.."
newest=""
for binary in build/${AURA_PRESET:-*}/aura build/${AURA_PRESET:-*}/AURA.app/Contents/MacOS/AURA build/aura; do
    if [[ -x "$binary" && -f "$binary" && (-z "$newest" || "$binary" -nt "$newest") ]]; then newest="$binary"; fi
done
[[ -n "$newest" ]] || { echo "Nothing is built yet. Run scripts/build.sh first." >&2; exit 1; }
if [[ ! -x backend/.venv/bin/python3 && -z "${AURA_PYTHON:-}" ]]; then
    echo "Note: backend/.venv is missing, so AURA starts without AI features. Run scripts/setup.sh --python." >&2
fi
exec "$newest" "$@"
