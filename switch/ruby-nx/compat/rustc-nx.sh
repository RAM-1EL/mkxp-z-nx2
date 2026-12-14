#!/bin/sh
# ruby-nx: rustc for YJIT, targeting the Switch 2's CPU. Rust has no Switch
# std; YJIT is built against aarch64 Linux's and the few libc calls it makes
# are provided by compat/ (see README).
# Source paths in panic messages are made relative to ruby-nx/ (no build
# machine paths in the binary).
HERE=$(cd "$(dirname "$0")/.." && pwd)
exec "${CARGO_HOME:-$HOME/.cargo}/bin/rustc" --target aarch64-unknown-linux-gnu -C target-cpu=cortex-a78c \
	--remap-path-prefix="$HERE/=" "$@"
