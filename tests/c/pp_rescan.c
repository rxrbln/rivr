// macros that are expanded again, white space, directives in arguments, omitted
// arguments (C11 6.10.3)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"
#define S_(...) #__VA_ARGS__
#define S(...) S_(__VA_ARGS__)
#define P(...) (putstr(S(__VA_ARGS__)), putstr("|"))

// deferred calls: each scan of EVAL makes one more step
#define EMPTY()
#define DEFER(m) m EMPTY EMPTY()()
#define EVAL(...) EVAL1(EVAL1(EVAL1(__VA_ARGS__)))
#define EVAL1(...) EVAL2(EVAL2(EVAL2(__VA_ARGS__)))
#define EVAL2(...) EVAL3(EVAL3(EVAL3(__VA_ARGS__)))
#define EVAL3(...) __VA_ARGS__
#define FOR_EACH(m, ...) __VA_OPT__(EVAL(EACH(m, __VA_ARGS__)))
#define EACH(m, a, ...) m(a) __VA_OPT__(DEFER(EACH_AGAIN)()(m, __VA_ARGS__))
#define EACH_AGAIN() EACH
#define SQUARE(x) +(x) * (x)

// no macro within its own expansion (6.10.3.4p2)
#define f(a) a *g
#define g(a) f(a)
#define x x + y
#define y x - 1
#define NIL(z) z
#define q NIL(q r) q
#define h(t) t h

#define E
#define NONE()
#define C(a, ...) c(a, ##__VA_ARGS__)
#define V(...) c(1, ##__VA_ARGS__)
#define A1(n) [n NONE()n]
#define J(a, b) a##b
#define add1(v) ((v) + 1)
#define M 1

int add(int a, int b, int c) { return a * 100 + b * 10 + c; }

int main(void) {
  I(FOR_EACH(SQUARE, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10)), NL;
  P(FOR_EACH(SQUARE)), P(f(2)(9)), P(x, y), P(q), P(NIL(NIL)(3)), P(h(h)(1)), P(NIL(h)(4)), NL;
  P(a E b), P(E a), P(a E), P(-E-), P(a E+b), P(a NONE()+b), P(a E E, E b), P((E)a), P(-NIL()-), P(A1(+)), NL;
  P(C(1, )), P(C(1)), P(C(1, 2)), P(C(1, E)), P(V()), P(V(2)), P(V(, )), P(J(, )), P(J(a, )), P(J(, b)), NL;
  I(add(1,
#ifdef M
        2,
#else
        3,
#endif
#define THREE 3
        THREE)),
      I(add1(
#if M == 2
          5
#elif 1
          6
#endif
          ));
  I(add1
#undef M
    (7)),
      NL;
#ifdef M
#error M
#endif
#define K 1
#pragma push_macro("K")
#undef K
#define K 2
#pragma push_macro("K")
#undef K
  P(K);
#pragma pop_macro("K")
  P(K);
#pragma pop_macro("K")
  P(K);
#pragma push_macro("NEW")
#define NEW 1
#pragma pop_macro("NEW")
  P(NEW), NL;
  return 0;
}
