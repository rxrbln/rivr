// modes: base soft cpu ext obj
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* addresses of the pointer's width: indices below zero and around its end, address arithmetic in
   integers, pointers in one word with other data, copies of near and overlapping ranges */
#include "rt.h"
#include <stddef.h>
#include <stdint.h>

#define N __attribute__((noinline))
int data[64];
char bytes[256];

N int at(int* p, int i) { return p[i]; }
N int atSize(int* p, size_t i) { return p[i]; }
N int atInt(uintptr_t a, uintptr_t b) { return *(int*)(a + b); }
N int atFar(int* p, uint32_t i, uint32_t j) { return p[i - j]; }
// a loop whose index wraps around
N unsigned around(const int* p, size_t from, size_t to) {
  unsigned s = 0;
  for (size_t i = from; i != to; i++)
    s = s * 3 + p[i];
  return s;
}
N unsigned down(const int* p, int n) {
  unsigned s = 0;
  for (int i = -1; i >= -n; i--)
    s = s * 3 + p[i];
  return s;
}
N void addTo(int* a, const int* b, size_t n) {
  for (size_t i = 0; i < n; i++)
    a[i] = b[i] + 1;
}
N void copy(char* a, const char* b, int n) {
  while (n-- > 0)
    *a++ = *b++;
}
struct Text {
  const char* p;
  unsigned n;
};
N unsigned sum(struct Text t) {
  unsigned s = 0;
  while (t.n)
    s = s * 2 + (unsigned char)t.p[--t.n];
  return s;
}
N struct Text tail(struct Text t, int k) {
  t.p += k;
  t.n -= k;
  return t;
}
typedef int Fn(int*, int);
N int second(int* p, int i) { return p[i + 1]; }
Fn* const table[] = {at, second};
N Fn* pick(int k) { return table[k & 1]; }
N int order(char* p, char* q) { return (p < q) + (p == q) * 2 + (q - p > 0) * 4 + (p != 0) * 8; }

static unsigned hash(const int* p) {
  unsigned s = 0;
  for (int i = 0; i < 64; i++)
    s = s * 7 + p[i];
  return s;
}

int main(void) {
  int local[64];
  for (int i = 0; i < 64; i++)
    data[i] = i * i, local[i] = 100 - i;
  I(at(data + 9, -4)), I(at(local + 60, -60)), NL;
  I(atSize(data + 9, (size_t)-4)), I(atSize(local + 9, (size_t)-4)), NL;
  I(atInt((uintptr_t)(data + 9), (uintptr_t)-8)), I(atInt((uintptr_t)-8, (uintptr_t)(local + 9))), NL;
  I(atFar(data, 7, 3)), NL;
  I(around(data + 8, (size_t)-8, 5)), I(around(local + 8, (size_t)-8, 9)), I(down(data + 20, 15)), NL;
  for (int k = -2; k <= 2; k++) {
    for (int i = 0; i < 64; i++)
      data[i] = i;
    addTo(data + 8 + k, data + 8, 40);
    I(hash(data));
    for (int i = 0; i < 256; i++)
      bytes[i] = (char)(i & 127);
    copy(bytes + 32 + k, bytes + 32, 100);
    for (int i = 0; i < 64; i++)
      data[i] = bytes[i + 100];
    I(hash(data));
  }
  NL;
  struct Text t = {"pointer", 7};
  I(sum(t)), I(sum(tail(t, 3))), NL;
  I(pick(0)(local, 2)), I(pick(1)(local, 2)), I(order((char*)local, (char*)(local + 1))), I(order((char*)data, (char*)data)), NL;
  I(((unsigned long long)(uintptr_t)local >> (sizeof(void*) * 8 - 1) >> 1) == 0), NL;
  return 0;
}
