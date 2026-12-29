// constructors, destructors and objects with a priority: lower ones first, those
// without last, destructors the other way round
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"
struct Object {
  int n;
  Object(int x) : n(x) { I(n), NL; }
};
static Object last(6);
__attribute__((init_priority(300))) Object third(3);
Object second [[gnu::init_priority(201)]] = Object(2);
static Object lastToo(7);
__attribute__((constructor)) static void none() { I(8), NL; }
__attribute__((constructor(400))) static void fourth() { I(4), NL; }
__attribute__((constructor(101))) static void first() { I(1), NL; }
__attribute__((constructor(65534), destructor(101))) static void both() { I(5), NL; }
__attribute__((destructor)) static void soon() { I(10), NL; }
__attribute__((destructor(300))) static void later() { I(11), NL; }

int main() {
  I(9), NL;
  return 0;
}
