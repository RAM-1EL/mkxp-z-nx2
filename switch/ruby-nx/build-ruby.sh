#!/bin/bash
# Cross-compiles Ruby (ruby/, tag v3_3_10) for the Switch 2 (devkitA64 +
# libounce) as a static library, libruby-static.a, into build/ and out/.
set -e
export DEVKITPRO=${DEVKITPRO:-/opt/devkitpro}
export PATH=$DEVKITPRO/devkitA64/bin:$DEVKITPRO/tools/bin:$PATH
HERE=$(cd "$(dirname "$0")" && pwd)
LIBNX=$DEVKITPRO/libounce
PORTLIBS=$DEVKITPRO/portlibs/switch
PORTLIBS2=$DEVKITPRO/portlibs/switch2
ARCH="-mcpu=cortex-a78c+crypto -mtp=soft -fPIE"

cd "$HERE/ruby"
for p in "$HERE"/patches/*.patch; do
	[ -e "$p" ] || continue
	git apply --reverse --check "$p" 2>/dev/null || git apply "$p"
done

mkdir -p "$HERE/build"
cd "$HERE/build"
RECONF=
[ "$1" = reconf ] && { RECONF=1; shift; }
if [ ! -f Makefile ] || [ -n "$RECONF" ]; then
	"$HERE/ruby/configure" \
		--host=aarch64-none-elf \
		--build=x86_64-pc-linux-gnu \
		--prefix=/ruby \
		--disable-shared --enable-static \
		--with-static-linked-ext \
		--with-ext=etc,stringio,strscan,zlib,date,digest,digest/md5,digest/sha1,monitor,io/console,pathname,ripper,objspace,fiber,cont,coverage \
		--disable-rubygems --disable-install-doc --disable-jit-support --disable-dln \
		--without-gmp --with-baseruby=$(command -v ruby) \
		--with-coroutine=arm64 --with-thread=none \
		--enable-yjit RUSTC="$HERE/compat/rustc-nx.sh" LD=aarch64-none-elf-ld OBJCOPY=aarch64-none-elf-objcopy \
		--with-zlib-dir=$PORTLIBS \
		CC=aarch64-none-elf-gcc CXX=aarch64-none-elf-g++ AR=aarch64-none-elf-gcc-ar RANLIB=aarch64-none-elf-gcc-ranlib \
		CPPFLAGS="-D__SWITCH__ -D__SWITCH2__ -I$HERE/compat -include $HERE/compat/nx_ruby_compat.h -I$LIBNX/include -I$PORTLIBS2/include -I$PORTLIBS/include" \
		CFLAGS="$ARCH -O3 -ffunction-sections -fdata-sections -g -ffile-prefix-map=$HERE/=" \
		LDFLAGS="-specs=$LIBNX/switch.specs $ARCH -L$LIBNX/lib -L$PORTLIBS2/lib -L$PORTLIBS/lib" \
		LIBS="-lnx" \
		optflags="-O3" debugflags="-g" \
		ac_cv_func_fork=no ac_cv_func_vfork=no ac_cv_func_dlopen=no ac_cv_func_realpath=no \
		ac_cv_func_mmap=no ac_cv_func_mprotect=no ac_cv_func_getrlimit=no ac_cv_func_setrlimit=no \
		ac_cv_func_sigaltstack=no ac_cv_func_pthread_get_stackaddr_np=yes ac_cv_func_pthread_get_stacksize_np=yes ac_cv_header_elf_h=no ac_cv_header_link_h=no ac_cv_func_dladdr=no ac_cv_header_dlfcn_h=no ac_cv_lib_dl_dlopen=no ac_cv_func_getpgrp=no ac_cv_func_setpgid=no
fi
make -j"$(nproc)" libruby-static.a "$@"
# Encodings and the static extensions. The last step, linking a ruby
# executable, fails (not needed here): -k goes on past it.
make -k -j"$(nproc)" encs build-ext || true
for f in enc/libenc.a ext/extinit.o ext/zlib/zlib.a ext/date/date_core.a; do
	[ -f "$f" ] || { echo "missing build/$f" >&2; exit 1; }
done
# YJIT's Rust part, partially linked into one object (yjit/target/release/libyjit.o).
grep -q '^YJIT_SUPPORT=yes' Makefile && make yjit-libobj
