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
	# Our Ruby patches (switch/patches/ruby-*.patch) go on top of upstream's,
	# once the Makefile has fetched and patched the Ruby source.
	local ruby_src="$REPO/libretro/build/downloads/ruby"
	local vars=(
		WASI_SDK="$TOOLS/wasi-sdk-30.0-x86_64-linux"
		WASM_OPT="$TOOLS/binaryen-version_134.a/bin/wasm-opt"
		CTAGS=/usr/bin/ctags AUTORECONF=/usr/bin/autoreconf
	)
	make "${vars[@]}" "$ruby_src/configure.ac"
	for p in "$HERE"/patches/ruby-*.patch; do
		if (cd "$ruby_src" && git apply --reverse --check "$p" 2>/dev/null); then
			continue
		fi
		(cd "$ruby_src" && git apply "$p")
		echo "applied $(basename "$p")"
		# Ruby's own Makefile tracks its sources; this makes ours rerun it.
		rm -f "$REPO/libretro/build/lib/Dist/bin/ruby"
	done
	make -j"$JOBS" "${vars[@]}"
}

stage2() {
	cd "$REPO"
	# Our PhysFS patches (switch/patches/physfs-*.patch) go on top of the
	# subproject meson downloaded and patched; build once first if it is missing.
	if [ -d subprojects/physfs/src ]; then
		for p in "$HERE"/patches/physfs-*.patch; do
			if (cd subprojects/physfs && git apply --reverse --check "$p" 2>/dev/null); then
				continue
			fi
			(cd subprojects/physfs && git apply "$p")
			echo "applied $(basename "$p")"
		done
	fi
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
