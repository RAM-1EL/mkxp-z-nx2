/* ruby-nx: included before every Ruby source file (-include). */
#ifndef NX_RUBY_COMPAT_H
#define NX_RUBY_COMPAT_H
/* newlib's dev_t is a short; Ruby has NUM2SHORT but no SHORT2NUM. */
#define SHORT2NUM(v) INT2FIX((int)(short)(v))
/* No sigaction: thread_pthread.c's one call goes to plain signal(). */
#define ruby_posix_signal(sig, func) signal(sig, func)
/* thread_none.c sleeps with clock_nanosleep, which newlib lacks. */
#define clock_nanosleep(clk, flags, req, rem) nanosleep(req, rem)
/* GC compaction needs SIGSEGV handlers with siginfo (read barrier). */
#define GC_CAN_COMPILE_COMPACTION 0
/* newlib has O_BINARY but no setmode(); there is no text mode anyway. */
#define setmode(fd, mode) 0
/* strscan: its configure check links a test program, which fails when
 * cross-compiling; Ruby 3.3 has rb_reg_onig_match. */
#define HAVE_RB_REG_ONIG_MATCH 1
#endif
