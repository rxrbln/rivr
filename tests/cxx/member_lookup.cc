// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// [class.member.lookup], [class.qual]: members of unrelated bases, hidden ones, those a
// using-declaration names, and members of a named class
#include "tests/c/rt.h"

namespace t_fieldhide {
struct ins {
  int operator()(int a) const { return a + 1; }
};
struct B {
  int add(int a) { return a + 100; }
  template <class T>
  int t(T a) { return a + 200; }
  int g() { return 9; }
};
struct D : B {
  ins add;
  ins t;
  int g = 4;
  int in() { return add(1) + t(2) + g; }
};
struct E : D {
  int go() { return add(1) + this->t(2); }
};
struct V {
  ins x;
};
struct W : V {
  int x(int a) { return a * 10; }
};
int run() {
  D d;
  E e;
  W w;
  return d.add(1) + d.t(2) + d.g + d.B::add(1) + d.B::t(1) + d.B::g() + e.go() + d.in() + w.x(3) + w.V::x(3) - (2 + 3 + 4 + 101 + 201 + 9 + 5 + 9 + 30 + 4);
}

}  // namespace t_fieldhide

namespace t_usehide {
struct B {
  int v;
  B() : v(3) {}
  B(int a) : v(a) {}
  int f() { return 1; }
  int f(int) { return 2; }
  static int s() { return 7; }
  int g() const { return 5; }
  int g() { return 6; }
};
struct D : B {
  using B::B;
  using B::f;
  using B::g;
  using B::s;
  D() = default;
  int f() { return 10; }
  static int s() { return 70; }
  int g() { return 60; }
};
struct E : B {
  int f() { return 20; }
  int f(int a) { return a; }
  using B::B;
  using B::f;
  E(int a) : B(a + 1) {}
};
template <class T>
struct F : T {
  using T::T;
  F() = default;
  using T::f;
  int f() { return 30; }
  F(const F&) = default;
};
int run() {
  B b;
  D d;
  D d4(4);
  E e(5);
  F<B> f;
  F<B> f2(8);
  const D cd;
  int r = b.v == 3 && d.v == 3 && d4.v == 4 && e.v == 6 && f.v == 3 && f2.v == 8;
  r = r && b.f() == 1 && d.f() == 10 && d.f(0) == 2 && D::s() == 70 && B::s() == 7 && b.g() == 6 && d.g() == 60 && cd.g() == 5 && e.f() == 20 && e.f(9) == 9 && f.f() == 30 && f.f(1) == 2;
  return !r;
}

}  // namespace t_usehide

namespace t_qualbase {
struct A {
  int a = 1;
  int g() { return a; }
};
struct B {
  int b = 2;
  int g() { return b; }
};
struct C : A, B {
  int f() { return B::b * 10 + B::g(); }
  int h() { return this->B::b + B::b++; }
};
template <class S>
struct impl {
  int v;
  int parent() { return v; }
  static int st() { return 100; }
};
struct T0 : impl<char> {
  typedef impl<char> t;
};
template <class S>
struct tramp : impl<char> {
  typedef impl<char> it;
};
template <class S>
struct node : S, tramp<S> {
  typedef tramp<S> tr;
  int parent() { return tr::parent(); }
  int fld() { return tr::v; }
  int st() { return tr::st(); }
  int thr() { return this->tr::parent() + this->tr::v; }
  int upv(node& o) { return o.tr::v; }
};
struct E0 {};
int run() {
  C c;
  node<node<E0>> n;
  n.tr::v = 5;
  n.node<E0>::tr::v = 7;
  return c.f() + c.h() + n.parent() + n.fld() + n.st() + n.thr() + n.upv(n) + n.node<E0>::parent() - (22 + 4 + 5 + 5 + 100 + 10 + 5 + 7);
}

}  // namespace t_qualbase

namespace t_ambig2 {
struct V {
  int d = 1;
  int g = 7;
};
struct X : virtual V {
  int d() { return 2; }
};
struct Y : virtual V {};
struct D : X, Y {};
int run() {
  D x;
  return x.d() - 2 + x.g - 7;
}

}  // namespace t_ambig2

namespace t_retname {
namespace n {
template <class T>
struct strand {
  T v;
  int k;
  strand(T a, int b) : v(a), k(b) {}
  strand(const strand& o) : v(o.v), k(o.k + 1) {}
  strand(strand&& o) : v(o.v), k(o.k) {}
  ~strand() {}
};
}  // namespace n
template <class T>
struct pool {
  n::strand<T> strand_;
  T w;
  pool() : strand_(T(3), 4), w(1) {}
  n::strand<T> strand() { return strand_; }
  n::strand<T> get(bool b) {
    if (b)
      return strand();
    return n::strand<T>(w, 9);
  }
  T run();
};
template <class T>
T pool<T>::run() {
  auto s = strand();
  auto r = this->strand();
  return s.v * 10 + r.k + get(true).k * 100 + get(false).k * 1000;
}
int run() {
  pool<int> p;
  return p.run() - (30 + 5 + 500 + 9000);
}

}  // namespace t_retname

namespace t_crtp2 {
struct VT {
  int v;
};
template <class Ar>
struct io {
  Ar* This() { return static_cast<Ar*>(this); }
  template <class T>
  Ar& operator<<(const T& t) {
    this->This()->save_override(t);
    return *This();
  }
};
struct bo {
  virtual void vsave(const VT t) = 0;
  virtual ~bo() {}
};
template <class Ar>
class co : public bo, public io<Ar> {
  friend class io<Ar>;
  void vsave(const VT t) override { *this->This() << t; }

protected:
  template <class T>
  void save_override(T& t) { ((Ar*)this)->n += t.v; }
};
template <class Ix>
class ign : public co<Ix> {
public:
  ign() {}

protected:
  friend class io<Ix>;
  friend class co<Ix>;
  template <class T>
  void save_override(const T& t) { co<Ix>::save_override(t); }
};
class oa : public ign<oa> {
public:
  int n = 0;
  template <class A>
  oa(A& a) { a++; }
  template <class T>
  void save_override(const T& t) { ign<oa>::save_override(t); }
};
namespace M {
template <class T>
struct tt {
  static int f(oa& a) {
    a << VT{1};
    return 0;
  }
};
}  // namespace M
int run() {
  int k;
  oa o(k);
  bo* b = &o;
  b->vsave(VT{5});
  return o.n - 5;
}

}  // namespace t_crtp2

namespace t_latedef {
template <class... B>
struct V {
  V(V const&) = default;
  explicit V(B const&... buffers);
  int n;
  int g(B... xs) const;
  template <class T>
  int h(T (&arr)[3], int (*fp)(int), B... bs, T t) const;
  template <class... C>
  int m(C... cs) const;
  static const V& get();
};
struct K {
  V<int, char> v;
  V<> e{};
  K();
  int use();
};
int id(int a) { return a + 1; }
int early(const V<int, char>& v, const V<>& e) {
  int a[3] = {1, 2, 3};
  return v.g(1, 2) + v.h(a, id, 3, 4, 5) + v.m(1, 2, 3) + e.g() + e.h(a, id, 6) + e.m();
}
template <class... X>
int fr(X... declared);
template <class T>
int fa(T (&declared)[2], int b);
int early2() {
  int a[2] = {5, 6};
  return fr(1, 2, 3) + fr() + fa(a, 1);
}
template <class... Bn>
V<Bn...>::V(Bn const&... bn) : n(sizeof...(bn) + (0 + ... + bn)) {}
template <class... Bn>
int V<Bn...>::g(Bn... bn) const { return (n + ... + bn); }
template <class... Bn>
template <class Ux>
int V<Bn...>::h(Ux (&q)[3], int (*cb)(int), Bn... rest, Ux last) const { return q[2] * 100 + cb(7) * 10 + (0 + ... + rest) + last; }
template <class... Bn>
template <class... Cn>
int V<Bn...>::m(Cn... cn) const { return (1 + ... + cn) * 1000; }
template <class... Y>
int fr(Y... ys) { return (0 + ... + ys) + sizeof...(ys); }
template <class Ux>
int fa(Ux (&arr)[2], int k) { return arr[1] + k; }
K::K() : v(1, 'a') {}
int K::use() { return early(v, e); }
int run() {
  K k;
  return k.use() + early2() - (101 - 2 + 3 + 0 + 0) - (300 + 80 + 7 + 5) - 7000 - 0 - (300 + 80 + 6) - 1000 - 9 - 7;
}

}  // namespace t_latedef

// [basic.lookup.argdep]/3: a member found from a local or nested class keeps the argument's namespace out
namespace t_outerhide {
struct In {
  int v;
};
int pick(In* i) { return i->v + 1; }
struct Outer {
  static int pick(In* i) { return t_outerhide::pick(i) * 10; }
  struct Nested {
    In* p;
    int get() const { return pick(p); }
  };
  int run(In* i) {
    struct Local {
      In* p;
      int get() const { return pick(p); }
    };
    return Local{i}.get() + Nested{i}.get();
  }
  int outside(In* i);
};
int Outer::outside(In* i) {
  struct Local {
    In* p;
    int get() const { return pick(p); }
  };
  return Local{i}.get();
}
int run() {
  In i{4};
  Outer o;
  return o.run(&i) + o.outside(&i) - 150;
}

}  // namespace t_outerhide

// the same of a function that a block declares, which also hides those around it, not of a using-declaration
namespace t_blockfn {
struct In {
  int v;
};
int pick(In* i) { return i->v + 1; }
int size(int) { return 1; }
int both(In*) { return 5; }
}  // namespace t_blockfn
int pick(void*);
int size(double) { return 2; }
int both(int) { return 6; }
namespace t_blockfn {
int over(int) { return 10; }
int over(char) { return 20; }
int run() {
  In i{4};
  int r;
  {
    int pick(void*), size(int);
    r = pick(&i) + size(2.5);
    auto p = pick;
    r += p(&i);
  }
  {
    using ::both;
    r = r * 10 + both(&i);
  }
  {
    int over(int);
    r = r * 100 + over('a');
    {
      int over(char);
      r += over('a');
    }
    int over(char);
    r += over('a');
  }
  return r + pick(&i) - 101555;
}
int pick(void*) { return 50; }
}  // namespace t_blockfn
int outer(t_blockfn::In* x) {
  int pick(void*);
  struct Local {
    static int call(t_blockfn::In* p) { return pick(p); }
  };
  auto lam = [&](t_blockfn::In* p) { return pick(p); };
  int r = pick(x) + Local::call(x) + lam(x) - 21;
  {
    int leak_fn(int);
    r += leak_fn('a') - 100;
    {
      int leak_fn(char);
      r += leak_fn('a') - 200;
    }
    r += leak_fn('a') - 100;
  }
  return r;
}
int pick(void*) { return 7; }
int leak_fn(int) { return 100; }
int leak_fn(char) { return 200; }

int main() {
  I(t_fieldhide::run());
  I(t_usehide::run());
  I(t_qualbase::run());
  I(t_ambig2::run());
  I(t_retname::run());
  I(t_crtp2::run());
  I(t_latedef::run());
  I(t_outerhide::run());
  I(t_blockfn::run());
  I(outer(nullptr));
  NL;
}
