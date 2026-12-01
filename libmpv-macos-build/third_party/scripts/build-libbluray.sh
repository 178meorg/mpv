#!/usr/bin/env bash
set -euo pipefail

# shellcheck disable=SC1091
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/env.sh"
# shellcheck disable=SC1091
source "$SCRIPT_DIR/lib.sh"

src="$(dep_src libbluray)"
build="$(dep_build libbluray)"

reset_build_dir "$build"

meson_setup "$build" "$src" --wrap-mode=nofallback \
  -Ddefault_library=shared \
  -Denable_tools=false \
  -Dbdj_jar=disabled \
  -Dfontconfig=disabled \
  -Dfreetype=enabled \
  -Dlibxml2=enabled
"$MESON" compile -C "$build"
"$MESON" install -C "$build"
