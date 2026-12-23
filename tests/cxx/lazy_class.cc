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
  NL;
}
