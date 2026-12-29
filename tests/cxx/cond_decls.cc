// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* declarations as conditions of for and switch; objects of a base and a derived class in ?: */
#include "tests/c/rt.h"

namespace conditions {
struct Base {
  int a = 1;
};
struct Tex : Base {
  int b = 2;
};
struct Smp : Base {
  bool on = false;
};
const Base& pick(const Smp& s, const Tex& t, int c) { return c && s.on ? static_cast<const Base&>(s) : t; }
const Base& pick2(const Smp& s, const Tex& t, int c) { return c ? t : static_cast<const Base&>(s); }
const char* name(unsigned i) {
  static const char* n[] = {"a", "b", "c"};
  return i < 3 ? n[i] : nullptr;
}
int digits(int v) {
  int n = 0;
  for (; const int p = v; v /= 10)
    n += p % 10;
  return n;
}
struct Step {
  int v;
  Step(int x) : v(x) { putstr("+"); }
  ~Step() { putstr("-"); }
  explicit operator bool() const { return v < 3; }
};
// the step uses what the condition declares, also behind continue
int steps(int m) {
  int r = 0;
  for (int i = 0; Step t = i; r += t.v + 1, i++) {
    if (i == m)
      continue;
    if (m == 9 && i == 1)
      break;
    if (m == 10 && i == 1)
      return r + 100;
    for (int j = 0; j < 3; j++) {
      if (j == 1)
        break;
      I(j);
    }
    int both[] = {1, 2};
    for (int j : both) {
      if (j == 2)
        break;
      putstr("r");
    }
    switch (int k = i * 2; int l = k + 1) {
    case 1: putstr("z"); break;
    case 3: continue;
    default: I(k + l);
    }
    putstr("b");
  }
  return r;
}
int zeroed() {
  int n = 0;
  for (int i = 3; int* p = i ? &i : nullptr; --*p)
    n += *p;
  return n;
}
void run() {
  Smp s;
  Tex t;
  t.a = 5;
  s.on = true;
  s.a = 9;
  I(pick(s, t, 1).a), I(pick(s, t, 0).a), I(pick2(s, t, 1).a), I(pick2(s, t, 0).a), NL;
  I(&pick(s, t, 0) == &t), NL;
  for (unsigned i = 0; const char* n = name(i); ++i) {
    if (i == 1)
      continue;
    putstr(n), NL;
  }
  for (int i = 3; auto k = i; i--)
    I(k);
  I(digits(1234)), NL;
  int rounds[] = {0, 5, 9, 10};
  for (int m : rounds)
    I(steps(m)), NL;
  I(zeroed()), NL;
}
}  // namespace conditions

int main() { conditions::run(); }
