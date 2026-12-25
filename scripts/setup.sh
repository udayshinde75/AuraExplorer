#!/usr/bin/env bash
# Installs what AURA needs. Safe to run again.
#   scripts/setup.sh            system packages and the backend's Python environment in backend/.venv
#   scripts/setup.sh --python   only the Python environment (no administrator rights needed)
#   scripts/setup.sh --app      only the Python environment of an installed app, in the user's data folder
#   scripts/setup.sh --dev      as the first, with the tools for tests and formatting
# Add --embeddings for Sentence Transformers (large; Ollama can provide embeddings too).
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
if [[ -d "$here/../backend/app" ]]; then
    backend="$(cd "$here/../backend" && pwd)"
else
    backend="$here/backend" # inside AURA.app/Contents/Resources
fi

system=1 target="$backend/.venv" dev=0 embeddings=0 profile=default
while [[ $# -gt 0 ]]; do
    case "$1" in
        --python) system=0 ;;
        --app) system=0; target="" ;;
        --dev) dev=1 ;;
        --embeddings) embeddings=1 ;;
        --profile) profile="$2"; shift ;;
        -h | --help) sed -n '2,8s/^# \{0,1\}//p' "$0"; exit 0 ;;
        *) echo "Unknown option: $1" >&2; exit 2 ;;
    esac
    shift
done

if [[ -z "$target" ]]; then
    case "$(uname -s)" in
        Darwin) data="$HOME/Library/Application Support/AURA" ;;
        *) data="${XDG_DATA_HOME:-$HOME/.local/share}/AURA" ;;
    esac
    target="$data/profiles/$profile/venv"
    mkdir -p "$data"
    chmod 700 "$data"
fi

if [[ $system == 1 ]]; then
    case "$(uname -s)" in
        Darwin)
            command -v brew >/dev/null || { echo "Install Homebrew first: https://brew.sh" >&2; exit 1; }
            xcode-select -p >/dev/null 2>&1 || { echo "Install the command line tools first: xcode-select --install" >&2; exit 1; }
            brew install cmake ninja python@3.12 qt qtwebengine googletest
            [[ $dev == 1 ]] && brew install clang-format
            ;;
        Linux)
            command -v apt-get >/dev/null || { echo "Only Debian and Ubuntu are automated. See docs/DEPENDENCIES.md." >&2; exit 1; }
            sudo=""; [[ $EUID -ne 0 ]] && sudo=sudo
            packages=(build-essential cmake ninja-build pkg-config python3 python3-venv
                qt6-base-dev qt6-webengine-dev qt6-webengine-dev-tools libqt6svg6-dev libqt6sql6-sqlite
                libsecret-1-dev libgtest-dev libgmock-dev)
            [[ $dev == 1 ]] && packages+=(clang-format clang-tidy xvfb)
            $sudo apt-get update
            $sudo apt-get install -y --no-install-recommends "${packages[@]}"
            ;;
        *) echo "Only macOS and Linux are supported." >&2; exit 1 ;;
    esac
fi

python=""
for candidate in ${AURA_BASE_PYTHON:-} python3.13 python3.12 python3.11 python3; do
    if command -v "$candidate" >/dev/null && "$candidate" -c 'import sys; sys.exit(sys.version_info < (3, 11))'; then
        python="$candidate"
        break
    fi
done
[[ -n "$python" ]] || { echo "Python 3.11 or newer is required." >&2; exit 1; }

requirements="$backend/requirements.txt"
[[ $dev == 1 ]] && requirements="$backend/requirements-dev.txt"
[[ -x "$target/bin/python3" ]] || "$python" -m venv "$target"
"$target/bin/python3" -m pip install --quiet --disable-pip-version-check -r "$requirements"
[[ $embeddings == 1 ]] && "$target/bin/python3" -m pip install --quiet --disable-pip-version-check -r "$backend/requirements-embeddings.txt"
echo "Python environment ready: $target"
