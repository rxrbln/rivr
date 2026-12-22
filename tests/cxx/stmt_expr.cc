// GNU statement expressions: every statement ends its temporaries, a loop's
// body each time; an exception leaves none of the block's objects behind twice
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

int trace;
struct H {
  int id;
  H(int x) : id(x) { trace = trace * 10 + x; }
  ~H() { trace = trace * 10 + id; }
  int get() { return id; }
};

int loop(int n) {
  int x = ({
    int i = 0;
    while (i < n) {
      H(i + 1).get();
      i++;
    }
    5;
  });
  return x;
}
int statements() {
  return ({
    H(1).get();
    H l(2);
    int a = H(3).get();
    a + l.get();
  });
}
int tail() {
  return ({
           H l(1);
           H(2).get();
         }) +
         H(3).get();
}
int arm(int k) {
  return ({
    int r = 0;
    switch (k) {
    case 1: H(1).get(); break;
    case 2: r = H(2).get(); break;
    }
    r;
  });
}

static void show(int (*f)(int), int a) {
  trace = 0;
  int r = f(a);
  I(trace);
  putstr(" ");
  I(r);
  NL;
}

int main() {
  show(loop, 3);
  show(loop, 0);
  show([](int) { return statements(); }, 0);
  show([](int) { return tail(); }, 0);
  show(arm, 1);
  show(arm, 2);
  show(arm, 3);
  return 0;
}
