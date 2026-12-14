# ruby-nx

Ruby 3.3 (tag v3_3_10) compiled natively for the Switch 2 (devkitA64 + libounce), with
YJIT on kaiHEN's JIT: the Ruby that mkxp-z NX2 links (`switch/native/Makefile`,
`RUBY_NX`, default `switch/ruby-nx/prefix`). It began as a separate experiment, to
measure whether a native mkxp-z would beat the libretro core, where Ruby runs as
WebAssembly translated to C; the numbers are below.

Build, from this folder (devkitPro with libounce and portlibs/switch2, a host Ruby,
autoconf, and Rust from rustup for YJIT):

    git clone --depth 1 --branch v3_3_10 https://github.com/ruby/ruby.git ruby
    (cd ruby && ./autogen.sh)
    ./build-ruby.sh
    ./install-prefix.sh

- `ruby/`: Ruby's source at v3_3_10, not tracked here.
- `build-ruby.sh [reconf]`: applies `patches/`, configures for `aarch64-none-elf`
  into `build/` and builds `libruby-static.a`, the encodings and the extensions (the
  final `ruby` executable link fails; not needed).
- `compat/`: what libounce lacks. `sys/mman.h` + `nx_compat.c` (anonymous mmap from
  memalign, POSIX stubs: no processes, users, pipes, signals), stack of the current
  thread from libounce's Thread (`pthread_get_stackaddr_np`), and
  `nx_ruby_compat.h`, force-included in every Ruby file.
- `patches/ruby-switch.patch`: Ruby built `--with-thread=none` (no pipes for the
  timer thread), as the WebAssembly build, and thread_none on aarch64; YJIT on
  kaiHEN's JIT (yjit.c `__SWITCH__`, virtualmem.rs): code addresses are in the
  executable view, writes go to the staging copy at `rb_yjit_write_delta`, and
  the pages written since the last publish are published (kaihenJitPublishRanges)
  when YJIT makes its code executable.
- YJIT: Rust from rustup (`~/.cargo`, `rustup target add aarch64-unknown-linux-gnu`);
  `compat/rustc-nx.sh` builds it against aarch64 Linux's std. `compat/nx_glibc.c`
  supplies the glibc calls that std links (files refused, getrandom from randomGet).
  Rust's thread locals are read from `tpidr_el0` (TLSDESC relaxed to local exec),
  libnx's from `__aarch64_read_tp`: the Ruby thread copies the latter into
  `tpidr_el0` before Ruby starts. Link `kaihen-jit.o` (portlibs/switch2/lib).
- The numbers below come from a benchmark NRO (not included here) that ran the
  same script with the interpreter, then with `RubyVM::YJIT.enable`.

Reference numbers (us per iteration): WebAssembly Ruby in mkxp-z NX on Switch 2:
loop 0.08, ruby call 0.21, array[] 0.11. Native Ruby 3.2 on the PC (x86-64): loop
0.005, ruby call 0.017, array[] 0.010, bush_depth-like 0.61, fib(25) 4.4 ms.

Console result (2026-12-08, Switch 2, no CPU boost): loop 0.039, ruby call 0.079,
array[] 0.060, bush_depth-like 2.35, string interp 0.188, hash[] 0.064 us; fib(25)
18.1 ms; GC.start 0.9 ms. That is 2-2.7x the WebAssembly Ruby, which was measured
with the FastLoad boost on (39% faster CPU), so about 3-3.7x at equal clocks. Engine
calls (Table#[] 1.14 us in the sandbox) would also become plain C++ calls.

YJIT on console (2026-12-08, no CPU boost): works on kaiHEN's JIT memory. fib(25)
19.6 ms with the interpreter, 3.5 ms with YJIT (5.6x); bush_depth-like 2.53 -> 1.41 us
(1.8x). The loop/call/array lines did not change: each runs inside a lambda called
only 4 times, under YJIT's 30-call threshold, so they stayed interpreted.
