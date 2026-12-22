/* values after a nested designator go on behind the part it names (C11 6.7.9 p17)
   Copyright (C) 2026 René Rebe <rene@exactco.de>
   SPDX-License-Identifier: GPL-2.0-only */
#include "rt.h"

struct point {
  int x, y;
  int z[3];
};
struct line {
  struct point a, b;
  int color;
};
typedef struct {
  union {
    struct {
      unsigned char x, y, z, w;
    };
    unsigned char in[4];
    unsigned mask;
  };
  int last;
} swizzle;

static struct line fixed[3] = {[0].b.y = 1, 2, 3, 4, 5, 6, 7, [2].a.z[1] = 8, 9, 10};
static swizzle table[] = {{.y = 1, 2, 3, 9}, {.in[2] = 5, 6, 7}, {.mask = 0x04040404, 5}};

static void show(const struct line* l) {
  int i;
  const int* p = (const int*)l;
  for (i = 0; i < (int)(sizeof *l / sizeof(int)); i++)
    I(p[i]);
  NL;
}

static swizzle inverse(int a, int b) {
  return (swizzle){{.x = a, b, a + b}, a - b};
}

int main(void) {
  int i, n = 3;
  struct line l = {.a.x = n, n + 1, {n + 2}, .b = {1}, .b.z[1] = n * n, n * 4, n * 5};
  struct point p[] = {[1].y = n, {7, 8}, 9, [0].z[2] = 6};
  swizzle s = inverse(9, 4);
  for (i = 0; i < 3; i++)
    show(&fixed[i]);
  show(&l);
  for (i = 0; i < (int)(sizeof p / sizeof *p); i++) {
    I(p[i].x);
    I(p[i].y);
    I(p[i].z[0]);
    I(p[i].z[1]);
    I(p[i].z[2]);
  }
  NL;
  for (i = 0; i < 3; i++) {
    I(table[i].in[0]);
    I(table[i].in[1]);
    I(table[i].in[2]);
    I(table[i].in[3]);
    I(table[i].last);
  }
  I(s.x);
  I(s.y);
  I(s.z);
  I(s.w);
  I(s.last);
  NL;
  return 0;
}
