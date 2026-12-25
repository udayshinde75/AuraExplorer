#!/usr/bin/env bash
# Runs the tests. No key, model or internet connection is needed.
#   scripts/test.sh [preset] [python|cpp|all]
set -euo pipefail
cd "$(dirname "$0")/.."
default=release
[[ "$(uname -s)" == Darwin ]] && default=macos-release
preset="${1:-$default}" what="${2:-all}"
jobs="${AURA_TEST_JOBS:-4}"

if [[ $what != cpp ]]; then
    backend/.venv/bin/python -c 'import pytest' 2>/dev/null || {
        echo "The test tools are missing. Run: scripts/setup.sh --dev" >&2
        exit 1
    }
    (cd backend && .venv/bin/python -m pytest -q -n "$jobs")
fi
if [[ $what != python ]]; then
    # Chromium refuses its sandbox to root, as in most containers. Only the tests turn it off, never the app.
    if [[ $EUID -eq 0 ]]; then export QTWEBENGINE_DISABLE_SANDBOX=1; fi
    ctest --test-dir "build/$preset" --output-on-failure -j "$jobs"
fi
