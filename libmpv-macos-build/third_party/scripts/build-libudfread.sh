#!/usr/bin/env bash
set -euo pipefail

# shellcheck disable=SC1091
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/env.sh"
# shellcheck disable=SC1091
source "$SCRIPT_DIR/lib.sh"

src="$(dep_src libudfread)"
build="$(dep_build libudfread)"

reset_build_dir "$build"

meson_setup "$build" "$src" --wrap-mode=nofallback \
  -Ddefault_library=shared
"$MESON" compile -C "$build"
"$MESON" install -C "$build"
