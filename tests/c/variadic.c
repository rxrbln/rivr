// only: x86-64 x32 arm64 i386 ppc m68k rv64 rv32 ppc64 ppc64be arm mips mipsel mips64 mips64el sparc sparc64 sh4 alpha ia64 hppa hppa64 i860 bfin x86-64-windows i386-windows i386-dos ppc-macos m68k-amigaos
// modes: obj jit
/* variadic C definitions (stdarg.h), const-ptr array param, braced concat string, long double alignment */
#include <float.h>
#include <stdarg.h>
#include "rt.h"

union MaxAlign {
  long double ld;
  void *p;
  long long ll;
};

static char braced[] = { "lu" "a" };

static int count_opts(const char *const lst[]) {
  int n = 0;
  while (lst[n])
    n++;
  return n;
}

static long long vsum_i(int n, va_list ap) {
  long long s = 0;
  for (int i = 0; i < n; i++)
    s += va_arg(ap, int);
  return s;
}

static long long sum_i(int n, ...) {
  va_list ap, cp;
  va_start(ap, n);
  va_copy(cp, ap);
  long long a = vsum_i(n, ap);
  long long b = vsum_i(n, cp);
  va_end(cp);
  va_end(ap);
  return a == b ? a : -1;
}

static double sum_d(int n, ...) {
  va_list ap;
  va_start(ap, n);
  double s = 0.0;
  for (int i = 0; i < n; i++)
    s += va_arg(ap, double);
  va_end(ap);
  return s;
}

static long long mixed(const char *tag, ...) {
  va_list ap;
  va_start(ap, tag);
  long long a = va_arg(ap, long long);
  double d = va_arg(ap, double);
  const char *s = va_arg(ap, const char *);
  va_end(ap);
  return a + (long long)d + (long long)s[0] + (long long)tag[0];
}

static long long fwd_sum(int n, ...);

static __attribute__((noinline)) int ignore_va(int value, ...) {
  return value + 7;
}

int main(void) {
  static const char *const opts[] = { "a", "b", "c", 0 };
  /* 9 ints (>6 GP regs -> exercises overflow_arg_area) */
  I(sum_i(9, 1, 2, 3, 4, 5, 6, 7, 8, 9));
  /* 10 doubles (>8 XMM regs -> exercises overflow_arg_area) */
  I((long long)sum_d(10, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, 10.0));
  I(mixed("A", 100LL, 23.0, braced));
  I(count_opts(opts));
  I((int)sizeof(union MaxAlign));
  I(DBL_MAX_10_EXP);
  I(fwd_sum(4, 10, 20, 30, 40));
  NL;
  int (*volatile fn)(int, ...) = ignore_va;
  I(fn(35, 1.0, 2));
  putstr("without va_start");
  NL;
  return 0;
}

static long long fwd_sum(int n, ...) {
  va_list ap;
  va_start(ap, n);
  long long s = vsum_i(n, ap);
  va_end(ap);
  return s;
}
