// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: which namespaces a call finds its function in ([basic.lookup.argdep])
#include "tests/c/rt.h"

namespace A {
int inner(int) { return 0; }
namespace B {
struct X {};
enum class E { a };
struct Outer {
  struct In {};
  friend int hidden(const In&) { return 5; }
};
inline namespace v1 {
struct V {};
int byInline(V) { return 6; }
}  // namespace v1
int around(v1::V) { return 7; }
int ofArg(...);
}  // namespace B
int f(B::X) { return 1; }
int g(B::E) { return 1; }
}  // namespace A
namespace M {
template <class T>
int f(T) { return 2; }
template <class T>
int g(T) { return 2; }
template <class T>
struct Box {};
int k() { return f(A::B::X{}) * 10 + g(A::B::E::a); }
}  // namespace M
namespace A::B {
int boxed(M::Box<X>) { return 3; }
struct Base {};
int based(const Base&) { return 4; }
}  // namespace A::B
namespace D {
struct Der : A::B::Base {};
}  // namespace D

namespace P {
int two(int) { return 1; }
}  // namespace P
namespace Q {
int two(long) { return 2; }
template <class T>
int two(T*) { return 3; }
}  // namespace Q
using namespace P;
using namespace Q;

int shadow(int) { return 1; }
namespace S {
int shadow(double) { return 2; }
int k() {
  using namespace P;
  return shadow(1) * 10 + two(1L);
}
struct N {};
int operator+(N, int) { return 1; }
}  // namespace S

int main() {
  I(M::k());
  I(boxed(M::Box<A::B::X>()));
  I(based(D::Der()));
  I(hidden(A::B::Outer::In()));
  I(byInline(A::B::V()));
  I(around(A::B::V()));
  NL;
  I(two(1));
  I(two(1L));
  I(two("x"));
  I(S::k());
  I(S::N() + 1);
  NL;
}
