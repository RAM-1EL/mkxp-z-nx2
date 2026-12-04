#!/bin/bash
# Builds mkxp-z NX: stage 1 (Ruby to WebAssembly to C, platform-agnostic),
# stage 2 (the libretro core for the Switch 2), then the NRO.
#   switch/build.sh          all three
#   switch/build.sh nro      only the frontend and the NRO
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$(dirname "$HERE")"
TOOLS="$HOME/kaihen-ports/tools"

# Windows' PATH (msys2 autoreconf etc.) must not leak into the build.
export PATH="$TOOLS/venv/bin:/opt/devkitpro/tools/bin:/opt/devkitpro/devkitA64/bin:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin"
export DEVKITPRO=/opt/devkitpro
JOBS="$(nproc)"

stage1() {
	cd "$REPO/libretro"
	make -j"$JOBS" \
		WASI_SDK="$TOOLS/wasi-sdk-30.0-x86_64-linux" \
		WASM_OPT="$TOOLS/binaryen-version_134.a/bin/wasm-opt" \
		CTAGS=/usr/bin/ctags AUTORECONF=/usr/bin/autoreconf
}

stage2() {
	cd "$REPO"
	if [ ! -f build-switch2/build.ninja ]; then
		meson setup build-switch2 --cross-file switch/meson-switch2.txt \
			-Dlibretro=true -Dlibretro_save_states=true -Demscripten_threaded=false \
			-Db_lto=false -Dbuildtype=release
	fi
	ninja -C build-switch2 -j"$JOBS"
}

nro() {
	cd "$HERE"
	make -j"$JOBS"
}

case "${1:-all}" in
	stage1) stage1 ;;
	stage2) stage2 ;;
	nro) nro ;;
	all) stage1; stage2; nro ;;
	*) echo "usage: $0 [all|stage1|stage2|nro]" >&2; exit 1 ;;
esac
