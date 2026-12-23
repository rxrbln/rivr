// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: conversions instantiate the class whose bases they ask for, others do not
// flags: -std=c++17
#include "tests/c/rt.h"

struct Base {
  int b = 3;
};
template <class T>
struct Der : Base {
  T v;
};
template <class T>
struct Bad {
  typename T::none x;
};
struct Other {};

int ptr(Base*) { return 1; }
int ptr(const void*) { return 2; }
int mem(int Der<char>::*) { return 1; }
int mem(bool) { return 2; }
template <class T>
Der<T>* make() { return nullptr; }
template <class T>
Der<T>& in(Der<T>& d) { return d; }
struct Holder {
  Der<long>* p;
  Base* get() { return p; }
};
template <class T>
struct Out {
  struct In : Base {
    T x;
  };
};

// naming an instance in a declaration defines it no more than a pointer does
template <class T>
struct Wrap {};
template <class T>
struct Expr {
  int v;
  Expr<Wrap<T>> operator+() const { return {v + 1}; }
  Bad<T> never(Bad<T>);
  typedef Bad<T> Name;
};
template <class T>
struct Late;
template <class T>
Late<T> late(T t);
template <class T>
struct Late {
  T v;
  int get() const { return v; }
};
template <class T>
Late<T> late(T t) {
  return {t};
}

int main() {
  I(ptr((Der<int>*)nullptr));
  I(ptr((Other*)nullptr));
  I(ptr((Der<short>*)nullptr));
  I(mem(&Base::b));
  I(ptr((Out<int>::In*)nullptr));
  Base* p = make<double>();
  I(!p);
  I(!Holder{nullptr}.get());
  Der<float>* f = nullptr;
  I((f ? f : p) == nullptr);
  I(static_cast<Der<unsigned>*>(p) == nullptr);
  // of Bad<Other> only pointers: no definition
  Bad<Other>* bad = nullptr;
  Bad<Other>* same = bad;
  I(same == bad);
  Expr<int> e{1};
  I((+(+e)).v + sizeof(Expr<char>));
  I(late(5).get());
  NL;
}
