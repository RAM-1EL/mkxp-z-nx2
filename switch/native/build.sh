#!/bin/bash
# Builds mkxp-z NX native: the engine as a static library (meson, into
# build-switch2-native/), then the NRO (switch/native/Makefile).
#   switch/native/build.sh [lib|nro|all] [reconf]
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$(dirname "$(dirname "$HERE")")"
# Ruby + YJIT from switch/ruby-nx (see its README); meson from $MESON_VENV
# (a Python venv) when meson is not on the PATH.
RUBY_NX="${RUBY_NX:-$REPO/switch/ruby-nx/prefix}"
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
export PATH="$DEVKITPRO/tools/bin:$DEVKITPRO/devkitA64/bin:/usr/local/bin:/usr/bin:/bin"
VENV="${MESON_VENV:-$HOME/kaihen-ports/tools/venv}"
[ -d "$VENV/bin" ] && export PATH="$VENV/bin:$PATH"
OUT="$REPO/build-switch2-native"

lib() {
	cd "$REPO"
	# Our PhysFS patches (switch/patches/physfs-*.patch), as switch/build.sh
	# applies them for the libretro build.
	if [ -d subprojects/physfs/src ]; then
		for p in "$REPO"/switch/patches/physfs-*.patch; do
			if (cd subprojects/physfs && git apply --reverse --check "$p" 2>/dev/null); then
				continue
			fi
			(cd subprojects/physfs && git apply "$p")
			echo "applied $(basename "$p")"
		done
	fi
	if [ -d subprojects/openal-soft/alc ]; then
		for p in "$REPO"/switch/patches/openal-*.patch; do
			[ -e "$p" ] || continue
			if (cd subprojects/openal-soft && git apply --reverse --check "$p" 2>/dev/null); then
				continue
			fi
			(cd subprojects/openal-soft && git apply "$p")
			echo "applied $(basename "$p")"
		done
	fi
	if [ -d subprojects/libsndfile/src ]; then
		for p in "$REPO"/switch/patches/libsndfile-*.patch; do
			[ -e "$p" ] || continue
			if (cd subprojects/libsndfile && git apply --reverse --check "$p" 2>/dev/null); then
				continue
			fi
			(cd subprojects/libsndfile && git apply "$p")
			echo "applied $(basename "$p")"
		done
	fi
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
