// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// [class.friend]/7: names in friends defined in their class and outside of it
#include "tests/c/rt.h"

struct Mem {
  int n;
};
inline Mem part(const Mem& m, int n) { return Mem{n < m.n ? n : m.n}; }
int size = 7;

class Reg {
public:
  Reg(const Mem& m) : mem(m) {}
  const Mem& part() const { return mem; }
  static int size() { return 9; }

private:
  friend Reg part(const Reg& r, int n);
  friend int global(const Reg& r);
  friend int own(const Reg& r) { return size() + r.mem.n; }
  Mem mem;
};
inline Reg part(const Reg& r, int n) { return Reg(part(r.mem, n)); }
int global(const Reg& r) { return size + r.mem.n; }

class Two {
  int v = 1;
  friend int both(const Two&, const class Three&);
};
class Three {
  int w = 2;
  friend int both(const Two&, const Three&);
};
int both(const Two& a, const Three& b) { return a.v * 10 + b.w; }

int main() {
  Reg r(Mem{5});
  I(part(r, 3).part().n);
  I(global(r));
  I(own(r));
  I(both(Two(), Three()));
  NL;
}
