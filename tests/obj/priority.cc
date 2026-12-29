// constructors, destructors and objects with a priority, of two object files
// (-DSECOND the other): in the order of the numbers, before those without;
// main returns 3
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
extern char order[32];
extern int n;
struct Object {
  char c;
  Object(char name) : c(name) { order[n++] = name; }
};
static int same(const char* want) {
  int i = 0;
  while (want[i] && order[i] == want[i])
    i++;
  return i == n && !want[i];
}
#ifndef SECOND
char order[32];
int n = 0;
static Object last('z');
__attribute__((init_priority(300))) Object c('c');
__attribute__((constructor(400))) static void d() { order[n++] = 'd'; }
__attribute__((constructor(101))) static void a() { order[n++] = 'a'; }
int main() { return same("abcdez") ? 3 : 4; }
#else
__attribute__((constructor(500))) static void e() { order[n++] = 'e'; }
Object b __attribute__((init_priority(200))) = Object('b');
#endif
