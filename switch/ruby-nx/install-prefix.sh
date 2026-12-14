#!/bin/bash
# Gathers the Ruby built by build-ruby.sh into prefix/: headers in
# prefix/include (config.h included) and one static library,
# prefix/lib/libruby-nx.a (Ruby, YJIT, encodings, extensions and compat/).
set -e
export DEVKITPRO=${DEVKITPRO:-/opt/devkitpro}
export PATH=$DEVKITPRO/devkitA64/bin:$PATH
HERE=$(cd "$(dirname "$0")" && pwd)
B=$HERE/build
P=$HERE/prefix
LIBNX=$DEVKITPRO/libounce
CFLAGS="-mcpu=cortex-a78c+crypto -mtp=soft -fPIE -O2 -g -ffunction-sections -fdata-sections -D__SWITCH__ -D__SWITCH2__ -I$HERE/compat -I$LIBNX/include -ffile-prefix-map=$HERE/="

rm -rf "$P"
mkdir -p "$P/include" "$P/lib" "$P/obj"
cp -r "$HERE/ruby/include/." "$P/include/"
cp "$B/.ext/include/aarch64-elf/ruby/config.h" "$P/include/ruby/config.h"
cp "$HERE/compat/nx_ruby_compat.h" "$P/include/"
mkdir -p "$P/include/sys" && cp "$HERE/compat/sys/mman.h" "$P/include/sys/"

aarch64-none-elf-gcc $CFLAGS -c "$HERE/compat/nx_compat.c" -o "$P/obj/nx_compat.o"
aarch64-none-elf-gcc $CFLAGS -c "$HERE/compat/nx_glibc.c" -o "$P/obj/nx_glibc.o"

{
	echo "CREATE $P/lib/libruby-nx.a"
	echo "ADDLIB $B/libruby-static.a"
	for a in "$B"/ext/*/*.a "$B"/ext/*/*/*.a "$B/enc/libenc.a" "$B/enc/libtrans.a"; do
		[ -f "$a" ] && echo "ADDLIB $a"
	done
	echo "ADDMOD $B/ext/extinit.o"
	echo "ADDMOD $B/enc/encinit.o"
	echo "ADDMOD $P/obj/nx_compat.o"
	echo "ADDMOD $P/obj/nx_glibc.o"
	echo "SAVE"
	echo "END"
} | aarch64-none-elf-ar -M
aarch64-none-elf-ranlib "$P/lib/libruby-nx.a"
ls -la "$P/lib/libruby-nx.a"
