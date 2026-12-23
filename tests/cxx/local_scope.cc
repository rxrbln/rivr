// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// a member function of a local class finds a file's names by their scope,
// not a nested class of the same name; attributes of lambdas
#include "../c/rt.h"

struct Var {
  int loc;
};
struct Linear {
  struct Var {
    int phi = 3;
  };
  Var v;
};

static int local(Var *p) {
  struct Reader {
    Var *last;
    int get(Var *v) {
      Var *w = v;
      last = w;
      return w->loc + (int)sizeof(Linear::Var);
    }
  };
  Reader r;
  return r.get(p) + r.last->loc;
}

static int lambdas(Var *p, int n) {
  auto get = [&](Var *v, int &x) __attribute__((noinline)) -> bool {
    Var *w = v;
    x = w->loc;
    return x > n;
  };
  auto next = [n]() mutable __attribute__((noinline)) { return ++n; };
  int x = 0;
  bool more = get(p, x);
  next();
  return x * 10 + more + next();
}

int main() {
  Var v = {21};
  Linear l;
  I(local(&v)), I(lambdas(&v, 5)), I(l.v.phi), NL;
  return 0;
}
