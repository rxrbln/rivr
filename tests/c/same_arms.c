// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// flags: --verify-mir
/* a loop unswitched on anchor: in its copy for one step both ways of the
   test of the end lead to the call behind the loop */
#include "rt.h"

struct state {
  const char *init, *end, *pend;
  void* l;
  int calls, level;
};

int fails;
__attribute__((noinline)) static void fail(void* l) {
  __asm__ volatile("" : : "r"(l) : "memory");
  fails++;
}

__attribute__((noinline)) static const char* match(struct state* s, const char* p, const char* q) {
  s->level++;
  __asm__ volatile("" : : : "memory");
  return *p == *q ? p + 1 : 0;
}

__attribute__((noinline)) static int find(void* l, const char* s, unsigned long n, const char* p, unsigned long lp, unsigned long init) {
  if (init > n) {
    fail(l);
    return 1;
  }
  if (lp == 7) {
    if (match((struct state*)l, s, p))
      return 2;
  } else {
    struct state ms;
    const char* s1 = s + init;
    int anchor = *p == '^';
    if (anchor)
      p++, lp--;
    ms.l = l;
    ms.calls = 200;
    ms.init = s;
    ms.end = s + n;
    ms.pend = p + lp;
    do {
      const char* e;
      ms.level = 0;
      if ((e = match(&ms, s1, p)) != 0)
        return (int)(e - s) * 10 + ms.level;
    } while (s1++ < ms.end && !anchor);
  }
  fail(l);
  return 1;
}

int main(void) {
  struct state s;
  s.level = 0;
  I(find(&s, "hello", 5, "l", 1, 0));
  I(find(&s, "hello", 5, "^l", 2, 0));
  I(find(&s, "hello", 5, "^h", 2, 0));
  I(find(&s, "hello", 5, "z", 1, 1));
  I(find(&s, "hello", 5, "z", 1, 6));
  I(fails);
  NL;
  return 0;
}
