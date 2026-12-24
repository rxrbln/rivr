// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// overloaded && and || ([over.oper]): both operands are evaluated; a function hides the
// struct of its name in qualified lookup
#include "tests/c/rt.h"

struct Tri {
  int v;
  Tri(int x) : v(x) {}
  explicit operator bool() const { return v == 2; }
};
Tri operator&&(Tri a, Tri b) { return a.v < b.v ? a : b; }
Tri operator||(Tri a, Tri b) { return a.v > b.v ? a : b; }
Tri operator!(Tri a) { return 2 - a.v; }

struct Expr {
  int n;
  Expr operator&&(const Expr& o) const { return Expr{n * 10 + o.n}; }
  template <class T>
  Expr operator||(const T& o) const {
    return Expr{n * 100 + (int)o};
  }
};
int calls;
Tri count(int v) {
  calls++;
  return v;
}

struct Both {
  explicit operator bool() const { return true; }
};

struct sig {
  int n;
};
int sig(int s, const struct sig* p) { return s + p->n; }
int use(int s) {
  struct sig a = {4};
  return ::sig(s, &a);
}

int main() {
  I((Tri(2) && Tri(1)).v);
  I((Tri(0) || Tri(1) && Tri(2)).v);
  I((!Tri(0) && count(1)).v * 10 + calls);
  I((count(0) && count(2)).v * 10 + calls);
  I((Expr{1} && Expr{2} && Expr{3}).n);
  I((Expr{1} || 5L).n);
  I(Both() && !(Both() && false));
  I(count(2) && count(2) ? 7 : 8);
  I(use(3));
  NL;
}
