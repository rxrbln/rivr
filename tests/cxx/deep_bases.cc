// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: many levels of virtual bases that two paths reach (2^32 paths), and of single inheritance
#include "tests/c/rt.h"

#ifndef LEVELS
#define LEVELS 32
#endif
int made;

template <int N>
struct Top;
template <int N>
struct Left : virtual Top<N> {
  int l;
  Left() : l(N) {}
};
template <int N>
struct Right : virtual Top<N> {
  int r;
  Right() : r(N) {}
};
template <int N>
struct Top : Left<N - 1>, Right<N - 1> {
  int t;
  Top() : t(N) { made++; }
  virtual int level() { return N; }
};
template <>
struct Top<0> {
  int t;
  Top() : t(0) { made++; }
  virtual int level() { return 0; }
  virtual int base() { return 1000 + level(); }
};

template <int N>
struct Tag {};
template <int N>
struct Chain : Chain<N - 1> {
  virtual int own(Tag<N>) { return N; }
  virtual int last() { return N; }
};
template <>
struct Chain<0> {
  virtual int own(Tag<0>) { return 0; }
  virtual int last() { return 0; }
};

int main() {
  Top<LEVELS> d;
  Top<0>* p = &d;
  Left<3>* l = static_cast<Left<4 - 1>*>(static_cast<Top<4>*>(&d));
  I(made);
  I(p->level());
  I(d.base());
  I(l->l + l->level());
  NL;
  Chain<200> c;
  Chain<100>* m = &c;
  I(m->last());
  I(m->own(Tag<100>()));
  I(static_cast<Chain<0>*>(m)->own(Tag<0>()));
  NL;
}
