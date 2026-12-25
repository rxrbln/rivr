// GNU C++ vectors: lane-wise conditions, overloads, templates, classes with them
#include "tests/c/rt.h"
typedef int V __attribute__((vector_size(16)));
typedef unsigned UV __attribute__((vector_size(16)));
typedef float F __attribute__((vector_size(16)));
template <class T>
struct Simd {
  typedef T type [[gnu::vector_size(16)]];
  type v;
  static constexpr int lanes = 16 / sizeof(T);
  void add(const Simd& o) { v += o.v; }
  T sum() const {
    T s = 0;
    for (int i = 0; i < lanes; i++)
      s += v[i];
    return s;
  }
};
template <class T>
struct IsV {
  static constexpr int value = 0;
};
template <>
struct IsV<V> {
  static constexpr int value = 1;
};
template <>
struct IsV<F> {
  static constexpr int value = 2;
};
int kind(const V&) { return 1; }
int kind(const F&) { return 2; }
int kind(const UV&) { return 3; }
int kind(int) { return 4; }
template <class T>
void show(const T& v) {
  for (unsigned i = 0; i < sizeof(v) / sizeof(v[0]); i++)
    I((long long)(v[i] * 4));
  NL;
}
static V twice(V v) { return v + v; }
namespace {
F half(F f) { return f / 2; }
}  // namespace
template <class T>
static T pick(T c, T a, T b) { return c ? a : b; }
struct Holder {
  V v{1, 2, 3, 4};
  F f = {1.5f};
  int k = 7;
  Holder() {}
  Holder(const V& x) : v(x), k(8) {}
};
V dyn = twice(V{1, 2, 3, 4});
static V init = V{1, 2, 3, 4} + 1;
inline void scale(V& v, int by) { v *= by; }
int calls;
V store_[2];
V& slot() {
  calls = calls * 10 + 1;
  return store_[1];
}
int val() {
  calls = calls * 10 + 2;
  return 5;
}
int main() {
  V a = {1, -2, 3, 0}, b{5, 6, 7, 0};
  F f = {1, 2, 3, 4}, g = {4, 3, 2, 1};
  show(!a);
  show(a && b);
  show(a || b);
  show(a ? a : b);
  show(a < b ? 1 : 2);
  show(f < g ? f : g);
  show(f < g ? f : 9.0f);
  show(calls ? a : b);
  show(pick(a, b, a));
  show(twice(a));
  show(half(f));
  scale(a, 3);
  show(a);
  Simd<short> s{{1, 2, 3, 4, 5, 6, 7, 8}};
  s.add(s);
  I(s.sum());
  Simd<double> d{{1.5, 2.5}};
  d.add(d);
  I(d.sum());
  NL;
  I(IsV<V>::value);
  I(IsV<F>::value);
  I(IsV<UV>::value);
  I(IsV<decltype(a < b)>::value);
  I((IsV<Simd<int>::type>::value));
  NL;
  I(kind(a));
  I(kind(f));
  I(kind((UV)a));
  I(kind(a[0]));
  I(kind(f < g));
  NL;
  Holder h, k(b);
  show(h.v);
  show(h.f);
  show(k.v);
  I(h.k + k.k);
  NL;
  show(dyn);
  show(init);
  slot() += val() + a;
  show(store_[1]);
  I(calls);
  NL;
  auto lam = [&](int i) { return (a + b)[i]; };
  I(lam(1));
  NL;
  auto x = a + b;
  x[0]++;
  show(x);
  V& r = x;
  r -= 1;
  show(x);
  const V& cr = a + 1;
  show(cr);
  Simd<char>::type c = {1, 2, 3};
  c = c + (char)1;
  show(c);
  I(sizeof(c));
  I(alignof(V));
  I(__is_class(V));
  NL;
  V* p = new V;
  *p = V{4, 5, 6, 7};
  show(*p);
  show(p[0] * *p);
  delete p;
  a = b = V{} + 3;
  show(a);
  for (int i = 0; i < 2; i++)
    a[i] = i;
  show(a);
  return 0;
}
