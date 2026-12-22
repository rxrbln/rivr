// function-try-blocks, throw as an operand of ?:
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
extern "C" int printf(const char*, ...);
struct M {
  int k;
  M(int x) : k(x) {
    if (x < 0)
      throw x;
    printf("+%d ", k);
  }
  M(const M& o) : k(o.k + 50) { printf("c%d ", k); }
  ~M() { printf("-%d ", k); }
};
struct Base {
  M b;
  Base(int x) : b(x) {}
};
template <class T>
struct C : virtual Base {
  M m;
  int plain;
  C(T x, T y)
  try : Base{int(x)}, m(y), plain{int(x)} {
    if (y == 9)
      throw 'a';
    if (y == 8)
      return;
    printf("built ");
  } catch (int e) {
    printf("int%d(%d) ", e, x);
  } catch (char) {
    printf("char ");
    throw 2.5;
  }
  C();
};
template <class T>
C<T>::C() try : Base(1), m(-7) {
} catch (...) {
  int plain = 3;
  printf("all%d ", plain);
}
struct D {
  M m{40};
  bool t;
  D(bool x) : t(x) {}
  ~D() noexcept(false) try {
    if (t)
      throw 3;
  } catch (int e) {
    printf("dtor%d ", e);
  }
};
int f(int x) try {
  if (x)
    throw x;
  return 1;
} catch (int e) {
  return e * x;
}
static void quiet(int x) noexcept try { throw x; } catch (int e) {
  if (e)
    try {
      throw e + 1;
    } catch (int e) {
      printf("q%d\n", e);
    }
}

template <class F>
void run(F g) try {
  g();
  printf("| ok\n");
} catch (int e) {
  printf("| int %d\n", e);
} catch (double d) {
  printf("| double %g\n", d);
}

// a class argument of '...' that is not trivial for calls is the address of a copy
int variadic(int n, ...) {
  __builtin_va_list ap;
  __builtin_va_start(ap, n);
  M* m = __builtin_va_arg(ap, M*);
  n += __builtin_va_arg(ap, int);
  __builtin_va_end(ap);
  return n > 5 ? throw m->k : m->k + n;
}

const M& pick(const M& a, int x) { return x ? a : throw x; }
M make(int x) { return x > 1 ? throw x : M(x); }
int num(int x) { return x > 1 ? throw x : x + 5; }
constexpr int cnum(int x) { return x ? x * 2 : throw 1; }
static_assert(cnum(4) == 8, "");

int main() {
  run([] { C<int> c(1, 2); });
  run([] { C<int> c(1, 8); });
  run([] { C<int> c(1, -2); });
  run([] { C<int> c(-1, 2); });
  run([] { C<long> c(1, 9); });
  run([] { C<int> c; });
  run([] { D d(false); });
  run([] { D d(true); });
  printf("%d %d\n", f(0), f(4));
  quiet(5);
  M m(6);
  run([&] { printf("%d ", &pick(m, 1) == &m), pick(m, 0); });
  run([] { printf("%d ", make(1).k), make(4); });
  run([] { printf("%d ", num(1)), num(2); });
  run([] {
    int a = 1, b = 2;
    (a ? b : throw 1) = 7;
    a ? b : a = 3;
    printf("%d %d ", a, b);
  });
  run([&] {
    int r = variadic(1, m, 2);
    printf("%d ", r);
    variadic(1, m, 5);
  });
}
