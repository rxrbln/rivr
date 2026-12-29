// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// pointers to functions from lambdas and by auto*, volatile void*, char array members, arrays from
// braces, the place of a call
#include "tests/c/rt.h"

struct Radio {
  unsigned short (*rate)(void* c) = nullptr;
  int (*step)(int) = [](int x) { return x + 1; };
  const char& (*first)(const char*) = [](const char* s) -> const char& { return *s; };
};
int probe(int a, const int* b) { return a + *b; }
unsigned long mapped(volatile void* p, unsigned long n) { return p ? n : 0; }
int seen(const volatile void* p) { return p != nullptr; }

class Pin {
  char pin[8] = "0000";
  unsigned char key[4] = {1, 2};

 public:
  const char* text() const { return pin; }
  int sum() const { return key[0] + key[1] + key[3]; }
};
struct Paired {
  Pin p;
  char tag[3] = "ab";
  int n = 2;
};
struct Regs {
  template <unsigned long N>
  unsigned set(unsigned r, const unsigned (&v)[N]) { return r * 100 + (unsigned)N * 10 + v[N - 1]; }
  unsigned set(unsigned r, unsigned v) { return r + v; }
  unsigned go(unsigned m) { return set(1, {m, 5}) + set(2, 3u) + set(3, {m, 1, 2}); }
};

void at(int e, const char* fn = __builtin_FUNCTION(), int line = __builtin_LINE(), const char* file = __builtin_FILE()) {
  while (const char* s = file) {
    while (*s && *s != '/')
      s++;
    if (!*s)
      break;
    file = s + 1;
  }
  I(e), putstr(fn), I(line), putstr(file), NL;
}
struct S {
  S(const char* fn = __builtin_FUNCTION()) { putstr(fn), NL; }
  void method() { at(3); }
};
void outer() {
  at(1);
  S s;
  s.method();
}

int main(int argc, char**) {
  Radio r;
  int k = 5;
  r.rate = [](void* c) -> unsigned short { return *(int*)c + 70000; };
  short (*narrow)(int) = [](int x) -> short { return x; };
  I(r.rate(&k)), I(r.step(1)), I(r.first("xy")), I(narrow(65537)), NL;
  r.step = +[](int x) { return x * 2; };
  if (auto* p = argc > 0 ? &probe : nullptr)
    I(p(1, &k)), I(r.step(4)), NL;
  auto* q = probe;
  volatile unsigned regs[2] = {};
  volatile unsigned* v = regs;
  I(q(2, &k)), I(mapped(v, 9)), I(seen(v)), I(seen(&k)), NL;
  Pin pin;
  Paired d;
  Paired e{.n = 4};
  putstr(pin.text()), I(pin.sum()), putstr(d.p.text()), putstr(d.tag), I(d.n), putstr(e.tag), I(e.n), NL;
  I(Regs().go(4)), NL;
  outer();
  at(4);
}
