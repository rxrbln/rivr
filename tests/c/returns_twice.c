// only: i386 i386-windows i386-krnl
/* a function that returns twice (setjmp's kind): the values its second
   return needs keep their stack slots while the first one's code runs */
#include <stdarg.h>
#include "rt.h"

typedef unsigned Regs[6];

// ebx, esi, edi, ebp, the return address and esp behind it. Variadic: its
// arguments' address is known
__attribute__((returns_twice, noinline)) int save(unsigned *r, ...) {
  va_list ap;
  __asm__ volatile("movl %%ebx, (%0)\n\tmovl %%esi, 4(%0)\n\tmovl %%edi, 8(%0)\n\tmovl %%ebp, 12(%0)" : : "a"(r) : "memory");
  va_start(ap, r);
  r[4] = ((unsigned *)ap)[-2];
  r[5] = (unsigned)ap - 4;
  return 0;
}

__attribute__((noinline)) void restore(unsigned *r, int v) {
  __asm__ volatile("movl (%0), %%ebx\n\tmovl 4(%0), %%esi\n\tmovl 8(%0), %%edi\n\tmovl 12(%0), %%ebp\n\t"
                   "movl 20(%0), %%esp\n\tpushl 16(%0)\n\tret" : : "d"(r), "a"(v) : "memory");
}

static Regs regs;
__attribute__((noinline)) int id(int x) { return x; }
__attribute__((noinline)) void again(int n) {
  if (n)
    restore(regs, 5);
}

#define EACH(X) X(1) X(2) X(3) X(4) X(5) X(6) X(7) X(8) X(9) X(10) X(11) X(12) X(13) X(14) X(15) X(16) X(17) X(18) \
  X(19) X(20) X(21) X(22) X(23) X(24)

int main(void) {
  int a = id(1);
#define V(n) int v##n = id(a + n);
  EACH(V)
  int r = save(regs);
  if (r == 0) {
#define W(n) int w##n = id(1000 + n);
#define S(n) w##n += id(w1);
#define O(n) | w##n
    EACH(W)
    for (int i = 0; i < 2; i++) {
      EACH(S)
    }
    again(1 EACH(O));
    return 1;
  }
  unsigned s = r;
#define A(n) s = s * 3 + v##n;
  EACH(A)
  puti(s);
  putstr("\n");
  return 0;
}
