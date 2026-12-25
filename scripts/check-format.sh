#!/usr/bin/env bash
# Checks the formatting of all sources. With --fix it changes them.
set -euo pipefail
cd "$(dirname "$0")/.."
clang_mode=(--dry-run --Werror) ruff_mode=(--check)
if [[ "${1:-}" == --fix ]]; then clang_mode=(-i) ruff_mode=(); fi
find app include tests \( -name '*.cpp' -o -name '*.h' \) -print0 | xargs -0 "${CLANG_FORMAT:-clang-format}" "${clang_mode[@]}"
cd backend
.venv/bin/ruff check app tests ../scripts ../tests
.venv/bin/ruff format "${ruff_mode[@]}" app tests ../scripts ../tests
