// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// __builtin_LINE and __builtin_FUNCTION in a default member initializer: the
// place of the constructor, or of the aggregate's initialization
#include "../c/rt.h"

struct Plain {
  int a;
  int line = __builtin_LINE();
  const char *name = __builtin_FUNCTION();
};
struct Made {
  int a;
  int line = __builtin_LINE();
  const char *name = __builtin_FUNCTION();
  Made() {}
};
struct Outer {
  Plain p;
  int z = 1;
};
struct Arg {
  int line;
  const char *name;
  Arg(int l = __builtin_LINE(), const char *n = __builtin_FUNCTION()) : line(l), name(n) {}
};
struct Derived : Arg {
  int k = 1;
};
struct Holder {
  Arg a = Arg();
};
struct Apart {
  int line = __builtin_LINE();
  const char *name = __builtin_FUNCTION();
  Apart();
};
Apart::Apart() {}
struct Dynamic {
  int line = __builtin_LINE();
  const char *name = __builtin_FUNCTION();
  virtual int get() { return line; }
};
// code that the initializer is the first to need has its own lines
template <class T>
struct Tmpl {
  static int line() { return __builtin_LINE(); }
};
struct Calls {
  int line = Tmpl<int>::line();
  int inner = [] { return __builtin_LINE(); }();
};
static int given(int line = Tmpl<long>::line()) { return line; }

static void show(int line, const char *name) {
  I(line), putstr(name), NL;
}

int main() {
  Plain a{1}, b;
  show(a.line, a.name), show(b.line, b.name);
  Made c;
  show(c.line, c.name);
  Outer d{{3}}, e;
  show(d.p.line, d.p.name), show(e.p.line, e.p.name);
  Arg f;
  show(f.line, f.name);
  Derived g;
  show(g.line, g.name);
  Holder h;
  show(h.a.line, h.a.name);
  Apart i;
  show(i.line, i.name);
  Dynamic j{};
  show(j.get(), j.name);
  Calls m{};
  I(m.line), I(m.inner), I(Tmpl<int>::line()), I(given()), I(Tmpl<long>::line()), NL;
  return 0;
}
