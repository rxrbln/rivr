// modes: obj jit
/* the preprocessor */
#include "rt.h"
#include "rt.h"
#define CAT_(a, b) a##b
#define CAT(a, b) CAT_(a, b)
#define STR_(x...) #x
#define STR(x...) STR_(x)
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define LIST(X) X(one, 1) X(two, 2) X(three, 3)
#define ENUM(n, v) n = v,
#define PRINT(n, v) putstr(#n), I(n);
#define VAR(f, ...) f(__VA_ARGS__)
#define OPT(f, a, ...) f(a, ##__VA_ARGS__)
static int self = 10;
#define self (self + 1)
#define EMPTY
#define f(x) x *g
#define g(x) f(x)
#if defined(MAX) && !defined NOPE && (1 ? -1 : 2) < 0 && 'A' == 65 && 0x10u == 16
#define GOOD 1
#elif 1
#error wrong branch
#else
#error wrong branch
#endif
#if 0
#if 1
#error skipped 'text
#endif
#elif GOOD + 0
#undef GOOD
#define GOOD 2
#endif
#ifndef GOOD
#error GOOD
#endif
enum { LIST(ENUM) };
static int add(int a, int b) { return a + b; }
static int neg(int a) { return -a; }
int main(void) {
  int CAT(v, __LINE__) = 4;
  I(v42); I(MAX(v42, 7)); I(GOOD); LIST(PRINT) NL;
  I(VAR(add, 3, 4)); I(OPT(neg, 5)); I(OPT(add, 5, 6)); I(CAT(1, 2) + CAT(0x, f)); I(self); NL;
  putstr(STR(a  "q\n" + MAX, 'c')); putstr(STR(f(2)(9))); putstr(STR(EMPTY)); putstr("a" "b"
         "c"); I(\
12); I(__LINE__); NL; // comment \
  I(99);
  return 0 /* x */;
}
#if defined(__GNUC__) && defined(__OPTIMIZE__) == defined(__NO_INLINE__)
#error either __OPTIMIZE__ or __NO_INLINE__
#endif
#if defined(__mips__) && (_MIPS_SIM == _ABIO32) == (_MIPS_SIM == _ABI64)
#error one ABI
#endif
#if 1 << 64 || (-1 >> 64) != -1 || 1u >> 64
#error a shift by the width or more
#endif
