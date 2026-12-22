// members of nested classes use the enclosing class, complete only after them; the names of
// templates and constructors in objects of their own
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

template <class T> struct List {
  T* p;
  unsigned n;
  void resize(unsigned k) { n = k; }
};

struct Parser {
  int init = 3;
  struct Guard {
    Parser& p;
    int init;
    unsigned n;
    ~Guard() {
      p.init = init;
      p.list.resize(n);
    }
  };
  struct Holder {
    Guard g;
    int k;
  };
  struct Item {
    int a;
  };
  List<Item> list = {nullptr, 1};
  int guarded(int k);
  int held(int k) {
    Holder h{{*this, init, 7}, k};
    init = k;
    return init + h.k;
  }
};
int Parser::guarded(int k) {
  Guard g{*this, init, list.n};
  init = k;
  list.resize(9);
  return init + (int)list.n;
}

int main() {
  Parser p;
  puti(p.guarded(5));
  puti(p.init);
  puti(p.list.n);
  puti(p.held(4));
  puti(p.init);
  puti(p.list.n);
  return 0;
}
