// initializers given in any order: the last one of each subobject counts, what
// another one gave it stays (C11 6.7.9p19); flexible arrays of zeros; sparse arrays
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"
struct P {
  int x, y;
};
struct Q {
  struct P a, b;
  int c[3];
  char n[4];
};
struct F {
  int n;
  int a[];
};

int c[2][2] = {[1][1] = 9, [1] = 4}, d[2][2] = {[1][1] = 9, [1] = {4}};
struct Q q = {.a.y = 5, .a = 7, .c[2] = 3, .c = 1, .b = {1, 2}, .b = 3, 4, 5};
struct F f = {0, {0, 0, 0, 0}};
int after[4] = {5, 6, 7, 8};
static struct F s = {0, {[3] = 0}};
static int after2[4];
struct F sparse = {1, {[1000] = 7, [3] = 2}};
int after3 = 5;
struct P ps[1000] = {[999].y = 1, [3] = {2, 3}, 4, [998 ... 999].x = 6};

int calls;
int call(void) { return ++calls; }
void show(const struct Q* q) {
  I(q->a.x), I(q->a.y), I(q->b.x), I(q->b.y);
  for (int i = 0; i < 3; i++)
    I(q->c[i]);
  I(q->n[0]), I(q->n[1]), NL;
}

struct S0 {
  int a, b;
};
#define S(n, m)  \
  struct S##n {  \
    struct S##m s; \
    int x;       \
  }
S(1, 0);
S(2, 1);
S(3, 2);
S(4, 3);
S(5, 4);
S(6, 5);
S(7, 6);
S(8, 7);
S(9, 8);
#define L(n, ...) (struct S##n){__VA_ARGS__, n}
#define NEST(...) L(9, L(8, L(7, L(6, L(5, L(4, L(3, L(2, L(1, __VA_ARGS__)))))))))

int main(void) {
  for (int i = 0; i < 4; i++)
    I(c[i / 2][i % 2]), I(d[i / 2][i % 2]);
  NL;
  show(&q);
  struct P p = {1, 2};
  struct Q v = {{1, 2}, {3, 4}, {5, 6, 7}, "ab"};
  struct {
    struct Q q;
    int z;
  } r = {.q = v, .q.a.y = 9, .q.c = {[1] = 8}, .z = 3}, t = {v, 5, .q.n = "z", .q.a = 6}, u = {p, 6, 7, 8, 9, 10, "uv", 11};
  show(&r.q), show(&t.q), show(&u.q);
  I(r.z), I(t.z), I(u.z);
  struct P k[4] = {[0 ... 2] = {call(), 5}, [1].y = 6, [2 ... 3].x = 9, 10, [0] = p, [0].x = 3};
  for (int i = 0; i < 4; i++)
    I(k[i].x), I(k[i].y);
  I(calls), NL;
  for (int i = 0; i < 4; i++)
    f.a[i] = s.a[i] = 9;
  for (int i = 0; i < 4; i++)
    I(after[i]), I(after2[i]);
  I(sparse.a[1000]), I(sparse.a[3]), I(sparse.a[999]), I(after3);
  int l[5000] = {[4999] = 1, [7] = 2, 3}, sum = 0;
  for (int i = 0; i < 1000; i++)
    sum += ps[i].x * i + ps[i].y * 3 * i;
  I(sum), sum = 0;
  for (int i = 0; i < 5000; i++)
    sum += l[i] * i;
  I(sum), NL;
  // (each level's literal is read once)
  struct S9 deep = NEST(NEST(1, 2).s.s.s.s.s.s.s.s.s);
  I(deep.x), I(deep.s.s.s.x), I(deep.s.s.s.s.s.s.s.s.s.b), NL;
  return 0;
}
