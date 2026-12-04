#!/bin/bash
# Builds mkxp-z NX native: the engine as a static library (meson, into
# build-switch2-native/), then the NRO (switch/native/Makefile).
#   switch/native/build.sh [lib|nro|all] [reconf]
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$(dirname "$(dirname "$HERE")")"
TOOLS="$HOME/kaihen-ports/tools"
RUBY_NX="$HOME/kaihen-ports/ruby-nx/prefix"
export PATH="$TOOLS/venv/bin:/opt/devkitpro/tools/bin:/opt/devkitpro/devkitA64/bin:/usr/local/bin:/usr/bin:/bin"
export DEVKITPRO=/opt/devkitpro
OUT="$REPO/build-switch2-native"

lib() {
	cd "$REPO"
	if [ ! -f "$OUT/build.ninja" ] || [ "${1:-}" = reconf ]; then
		meson setup --wipe "$OUT" --cross-file "$HERE/meson-switch2-native.txt" \
			--buildtype=release -Doptimization=3 -Ddefault_library=static \
			-Dgfx_backend=gles -Duse_miniffi=false -Denable-https=false -Dshared_fluid=false \
			-Dmri_includes="$RUBY_NX/include" -Dmri_libpath="$RUBY_NX/lib" -Dmri_library=ruby-nx \
			2>&1 | tail -40
	fi
	# main.cpp holds the build stamp written to the log.
	touch "$HERE/../../src/main.cpp"
	ninja -C "$OUT" -j"$(nproc)"
}

nro() {
	make -C "$HERE" -j"$(nproc)"
}

case "${1:-all}" in
	lib) lib "${2:-}" ;;
	nro) nro ;;
	all) lib "${2:-}"; nro ;;
esac
