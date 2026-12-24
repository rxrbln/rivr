// only: i386 i386-dos i386-windows i386-krnl
/* va_arg on i386: values of 4 and 8 bytes and structs, from a copy too */
#include <stdarg.h>
#include "rt.h"

struct S { short a; char b[5]; };
struct P { double d; int i; };

static long long sum(const char *f, ...) {
  va_list ap, bp;
  long long s = 0;
  va_start(ap, f);
  va_copy(bp, ap);
  for (int k = 0; k < 2; k++)
    for (const char *p = f; *p; p++) {
      va_list *q = k ? &bp : &ap;
      s *= 3;
      switch (*p) {
      case 'i': s += va_arg(*q, int); break;
      case 'l': s += va_arg(*q, long long); break;
      case 'd': s += (long long)(va_arg(*q, double) * 4); break;
      case 'p': s += *va_arg(*q, int *); break;
      case 's': { struct S x = va_arg(*q, struct S); s += x.a + x.b[4]; break; }
      case 't': { struct P x = va_arg(*q, struct P); s += x.i + (int)x.d; break; }
      }
    }
  va_end(ap);
  va_end(bp);
  return s;
}

static int vsum(int n, va_list ap) {
  int s = 0;
  while (n--)
    s += va_arg(ap, int);
  return s;
}

int fwd(int n, ...) {
  va_list ap;
  va_start(ap, n);
  int s = vsum(n, ap);
  va_end(ap);
  return s;
}

int main(void) {
  int v = 9;
  struct S s = {5, {1, 2, 3, 4, 6}};
  struct P p = {2.5, 8};
  puti(sum("ildpi", 1, 1LL << 40, 2.25, &v, -4));
  puti(fwd(4, 1, 2, 3, 4));
  puti(sum("sitl", s, 7, p, 5LL));
  putstr("\n");
  return 0;
}
