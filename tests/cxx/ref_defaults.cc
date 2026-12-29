// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// [class.temporary]/6: the temporary of a reference member's default initializer lives as long as the aggregate
#include "tests/c/rt.h"

struct Obj {
  int v;
  Obj(int x) : v(x) { putstr("+"), I(v); }
  ~Obj() { putstr("-"), I(v); }
};
struct Ref {
  const Obj& a = Obj(11);
  int k = 2;
};
struct Uses {
  int j = 3;
  const Obj& a = Obj(j + 9);
  int& own = j;
  int k = j + a.v;
};
struct Mixed {
  Obj f;
  int j = 5;
  const Obj& a = Obj(j + 9);
  Obj z = 7;
};
struct Outer {
  Ref r;
  int z = 4;
};
Ref whole{};
static Uses uses{};
Ref named{.k = 8};

static int take(Ref r) { return r.a.v + r.k; }
static int local() {
  static Uses s{};
  return s.k + s.a.v;
}

int main() {
  putstr("main"), NL;
  {
    Ref r{};
    Uses s{}, t{.j = 9};
    I(r.k), I(r.a.v), I(s.k), I(s.own), I(t.k);
    s.own = 5;
    I(s.j), I(t.own);
  }
  NL;
  {
    Mixed m{1};
    I(m.a.v), I(m.z.v);
  }
  NL;
  I(take({})), I(take(Ref{})), NL;
  {
    Outer t{};
    I(t.r.a.v), I(t.z);
  }
  NL;
  Ref* p = new Ref{.k = 4};
  I(p->k);
  delete p;
  NL;
  I(whole.a.v), I(whole.k), I(uses.k), I(named.k), I(named.a.v), NL;
  I(local()), I(local()), NL;
  return 0;
}
