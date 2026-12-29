// only: x86-64-windows i386-windows
// modes: base jit
// not-modes: obj
// with: tests/c/wintls.rv
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* thread-local variables of the system's threads: each one's own values, addresses and alignment */
#include "rt.h"
enum { THREADS = 8 };
static int shared = 3;
_Thread_local int* ptr = &shared;
static _Thread_local char text[5] = "abcd";
static _Thread_local long long sums[1000];
#ifdef _WIN32
__declspec(thread)
#else
_Thread_local
#endif
char line[3] __attribute__((aligned(64))) = {1, 2, 3};
static _Thread_local int id;
static int* seen[THREADS];
int bad;
__attribute__((noinline)) static void add(int n) {
  for (int k = 0; k < 1000; k++)
    sums[k] += n + k;
}
__attribute__((noinline)) static int* where(void) { return &id; }
static unsigned step(void* arg) {
  int me = (int)(long long)arg;
  int b = id != 0 || ptr != &shared || text[3] != 'd' || line[2] != 3 || ((unsigned long long)line & 63);
  for (int k = 0; k < 1000; k++)
    b += sums[k] != 0;
  id = me + 1;
  text[0] = 'A' + me;
  seen[me] = where();
  for (int k = 0; k < 100; k++)
    add(me);
  b += sums[999] != 100ll * (me + 999) || text[0] != 'A' + me || id != me + 1;
  if (b)
    bad = 1;
  return 0;
}
long long start(unsigned (*f)(void*), long long arg);
void join(long long t);
int main(void) {
  id = 42;
  for (int r = 0; r < 50; r++) {
    long long t[THREADS];
    for (int k = 0; k < THREADS; k++)
      t[k] = start(step, k);
    for (int k = 0; k < THREADS; k++)
      join(t[k]);
  }
  I(bad), I(id), I(text[0]), I(sums[5]), NL;
  return 0;
}
