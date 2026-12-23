// flags: -std=c++20
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: members others may not use, in valid uses and as failed substitutions
#include "tests/c/rt.h"

class A {
  int priv = 1;
  static int count;
  void set() { priv = 1; }
  static int hidden() { return 2; }
  class In {
    int z = 5;
    friend class A;
  };
  template <class T>
  T same(T x) { return x; }
  A(long);

protected:
  int prot = 3;
  int three() { return prot; }
  static int shared;
  A(int, int) {}

public:
  int pub = 9;
  A() {}
  friend struct Vis;
  friend int inside(const A& a) { return a.priv; }
  friend int outside(A&);
  template <class T>
  friend struct TmplVis;
  template <class T>
  friend int tmplFn(T&);
  int nested() {
    In i;
    return i.z;
  }
  int lambda() {
    return [this] { set(); return priv; }();
  }
  int local() {
    struct L {
      int get(A& a) { return a.priv; }
    } l;
    return l.get(*this);
  }
  struct Nest {
    int get(A& a) { return a.priv + a.three(); }
  };
};
int A::count = 7;
int A::shared = 8;
int outside(A& a) { return a.priv + a.prot + A::count + A::hidden(); }
struct Vis {
  int get(A& a) { return a.priv + A::count; }
  struct In {
    int get(A& a) { return a.priv; }
  };
};
template <class T>
struct TmplVis {
  int get(T& a) { return a.priv; }
};
template <class T>
int tmplFn(T& a) { return a.priv + a.same(5); }

class D : public A {
public:
  D() : A(1, 2) {}
  int get(D& o) { return prot + three() + shared + o.prot; }
  using A::three;
};
class E : public D {
  friend int ofBase(E&);
};
int ofBase(E& e) { return e.prot; }

template <class T>
concept HasPriv = requires(T t) { t.priv; };
template <class T>
concept HasProt = requires(T t) { t.prot; };
template <class T>
concept HasPub = requires(T t) { t.pub; };
template <class T>
concept HasSet = requires(T t) { t.set(); };
template <class T>
concept HasThree = requires(T t) { t.three(); };
template <class T>
concept HasHidden = requires { T::hidden(); };
template <class T>
concept HasCount = requires { T::count; };
static_assert(HasPub<A> && !HasPriv<A> && !HasProt<A> && !HasProt<D>);
static_assert(!HasSet<A> && !HasHidden<A> && !HasCount<A> && !HasThree<A> && HasThree<D>);

class Pinned {
  Pinned(const Pinned&);
  Pinned& operator=(const Pinned&);

public:
  Pinned() {}
};
class Protected {
protected:
  Protected(const Protected&) = default;
  Protected& operator=(const Protected&) = default;

public:
  Protected() = default;
};
struct Open : Protected {};
static_assert(__is_constructible(Pinned) && !__is_constructible(Pinned, const Pinned&) && !__is_assignable(Pinned&, const Pinned&));
static_assert(!__is_constructible(Protected, const Protected&) && __is_constructible(Open, const Open&));
static_assert(!__is_assignable(Protected&, const Protected&) && __is_assignable(Open&, const Open&));
static_assert(!__is_constructible(A, long) && !__is_constructible(A, int, int));

int main() {
  A a;
  D d;
  E e;
  I(inside(a));
  I(outside(a));
  I(Vis().get(a));
  I(Vis::In().get(a));
  I(TmplVis<A>().get(a));
  I(tmplFn(a));
  NL;
  I(a.nested());
  I(a.lambda());
  I(a.local());
  I(A::Nest().get(a));
  I(d.get(d));
  I(d.three());
  I(ofBase(e));
  NL;
  Open o, p(o);
  p = o;
}
