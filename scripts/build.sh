#!/usr/bin/env bash
# Configures and builds AURA: scripts/build.sh [preset]   (default: release, on macOS macos-release)
set -euo pipefail
cd "$(dirname "$0")/.."
default=release
[[ "$(uname -s)" == Darwin ]] && default=macos-release
preset="${1:-$default}"
cmake --preset "$preset"
cmake --build --preset "$preset"
echo "Built: build/$preset"
