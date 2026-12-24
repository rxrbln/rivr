// calls through pointers in tail position: many arguments, results of
// every kind, saved registers, a long chain (BPF has no indirect jump)
// not-on: bpf bpfel bpfeb
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"

typedef unsigned int u32;
typedef unsigned long long u64;

struct obj {
  const struct ops* ops;
  u32 n;
  u64 total;
};
struct ops {
  void (*add)(struct obj*, u32);
  u64 (*wide)(struct obj*, u64, u64);
  double (*scale)(double, double, struct obj*);
  int (*many)(int, int, int, int, int, int, int, int, int, int);
  int (*small)(struct obj*, signed char);
};

static void add(struct obj* o, u32 x) { o->total += x; }
static u64 wide(struct obj* o, u64 a, u64 b) { return a * 3 + (b ^ o->total); }
static double scale(double a, double b, struct obj* o) { return a * b + o->n; }
static int many(int a, int b, int c, int d, int e, int f, int g, int h, int i, int j) {
  return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h + 9 * i + 10 * j;
}
static int small(struct obj* o, signed char c) { return c - (int)o->n; }
const struct ops ops = {add, wide, scale, many, small};

__attribute__((noinline)) void call_add(struct obj* o, u32 x) {
  o->n++;
  o->ops->add(o, x + o->n);
}
__attribute__((noinline)) u64 call_wide(struct obj* o, u64 a, u64 b) {
  call_add(o, (u32)a);
  return o->ops->wide(o, b, a);
}
__attribute__((noinline)) double call_scale(struct obj* o, double a, double b) { return o->ops->scale(b, a, o); }
__attribute__((noinline)) int call_many(int a, int b, int c, int d, int e, int f, int g, int h, int i, int j, const struct ops* p) {
  return p->many(j, i, h, g, f, e, d, c, b, a);
}
__attribute__((noinline)) int call_small(struct obj* o, int c) {
  if (o->n & 1)
    call_add(o, 5);
  return o->ops->small(o, (signed char)c);
}
// not one: the callee reads a local
__attribute__((noinline)) static int sum(const int* p, int n) {
  int s = 0;
  while (n--)
    s += p[n];
  return s;
}
int (*volatile reader)(const int*, int) = sum;
__attribute__((noinline)) int local(int a) {
  int t[4] = {a, a + 1, a * 2, 7};
  return reader(t, 4);
}

typedef int step(int, int, void*);
__attribute__((noinline)) int down(int n, int s, void* next) { return n ? ((step*)next)(n - 1, s + (n & 3), next) : s; }

int main(void) {
  struct obj o = {&ops, 0, 9};
  for (u32 i = 0; i < 4; i++) {
    call_add(&o, i);
    U(call_wide(&o, i * 0x100000001ull, 77 - i));
    U((u64)(call_scale(&o, i + 0.5, 4) * 8));
    I(call_small(&o, (int)i * 100));
    I(call_many(1, 2, 3, 4, 5, 6, 7, 8, 9, (int)i, &ops));
    I(local((int)i));
  }
  U(o.total);
  I(down(20000, 0, (void*)down));
  NL;
  return 0;
}
