// designated initializers in braced arguments, returns and nested lists
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <initializer_list>
#include "tests/c/rt.h"

struct Opt {
  int a = 1, b = 2;
  const char* s = "none";
  bool on = false;
};
struct Pos {
  int x, y;
};
struct Nest {
  Pos p;
  union {
    int i;
    float f;
  };
  int z[2];
};
struct Other {
  int q;
};
struct Ref {
  const int& r;
  int k;
};
struct Text {
  char a[3];
  int n;
};
int read(Ref w) { return w.r * 10 + w.k; }
bool same(const int& i, Ref w) { return &w.r == &i; }
int text(Text t) { return t.a[0] * 1000 + t.a[2] + t.n; }
int text(const char*) { return -5; }
int list(std::initializer_list<Pos> l) {
  int s = 0;
  for (const Pos& p : l)
    s = s * 10 + p.x * 3 + p.y;
  return s;
}
void count(int x) { I(x); }
struct Vec3 {
  Vec3(int x, int y, int z) : sum(x + y + z) {}
  int sum;
};

int show(const char* who, Opt o) {
  putstr(who);
  putstr(o.s);
  I(o.a), I(o.b), I(o.on);
  return o.a;
}
void nest(const Nest& n) { puti(n.p.x), puti(n.p.y), puti(n.i), puti(n.z[0]), puti(n.z[1]), NL; }

// the names choose the function
int pick(Pos p) { return 100 + p.x * 10 + p.y; }
int pick(Opt&& o) { return 200 + o.a * 10 + o.b; }
int pick(const Other& o) { return 300 + o.q; }
int pick(int) { return 400; }
int pick(Vec3 v) { return 500 + v.sum; }

template <class T> int size(T t, Opt o) { return (int)sizeof(t) + o.b; }

struct Dev {
  Dev(int id, const Opt& o) : n(id + o.a + o.b) {}
  explicit Dev(Pos p) : n(p.x - p.y) {}
  int run(Pos p, Opt o = {.b = 5}) const { return n + p.x * p.y + o.b; }
  int operator()(Opt o) const { return n * o.a; }
  int operator[](Pos p) const { return n + p.y; }
  int n;
};

Opt make(int v) { return {.a = v, .on = v > 3}; }
constexpr int area(Pos p) { return p.x * p.y; }
static_assert(area({.x = 3, .y = 4}) == 12);

int main() {
  int k = 7;
  show("some", {.a = 5, .s = "text"});
  show("braces", {.b{9}, .on = true});
  show("all", {.a = k, .b = k + 1, .s = "k", .on = k > 3,});
  show("made", make(4));
  nest({.p = {.x = 1, .y = 2}, .i = 3, .z = {4, 5}});
  nest({.p{6, 7}, .z{8}});
  puti(pick({.x = 1, .y = 2})), puti(pick({.b = 3})), puti(pick({.q = 4})), puti(pick({1, 2, 3})), NL;
  puti(size('c', {.b = 10})), NL;
  Dev d(1, {.a = 2, .b = 3}), e({.x = 9, .y = 4});
  puti(d.n), puti(e.n), puti(d.run({.x = 2, .y = 3})), puti(d.run({.x = 2, .y = 3}, {.b = 1})), puti(e({.a = 3})), NL;
  puti(e[{.x = 0, .y = 8}]), NL;
  Dev* p = new Dev(3, {.b = 4});
  puti(p->n), NL;
  delete p;
  auto f = [](Pos q, const Opt& o) { return q.x + o.b; };
  puti(f({.x = 20, .y = 0}, {})), NL;
  int i = 3;
  Ref w{.r = i, .k = 4};
  puti(&w.r == &i), puti(read(w)), puti(read({.r = i, .k = 5})), puti(same(i, {.r = i, .k = 4})), NL;
  std::initializer_list<Pos> l = {{.x = 1}, {.x = 2, .y = 3}};
  puti(list({{.x = 1}, {.y = 2}})), puti(list({{.x = 1, .y = 1}})), puti(list(l)), NL;
  puti(text({"ab", 1})), puti(text({.a = "cd", .n = 2})), puti(text("ab")), NL;
  void (*fns[])(int) = {[](int x) { count(x + 1); }, count, [](int) {}};
  for (auto g : fns)
    g(1);
  NL;
  return 0;
}
