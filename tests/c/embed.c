// #embed (C23 6.10.4): its parameters, places and __has_embed
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// flags: -std=gnu23 -I tests/c
#include "rt.h"
#define DATA "embed.dat"
#define SOME(n) limit(n)

static const unsigned char all[] = {
#embed "embed.dat"
};
char text[] = {
#embed DATA SOME(2 + 2) suffix(, 'd', 0) prefix('=', )
};
short wide[24] = {
#embed "embed.dat" limit(20)
    ,
    [2] = -1,
    [18] = 500,
    7,
    -8,
};
int empty[] = {
#embed "embed0.dat" prefix(1, ) __if_empty__(3, 4, 5) suffix(, 2)
};
struct {
  short n;
  char c[2][3];
  struct {
    int a : 5;
    float f;
  } p[2];
  _Bool b[3];
} nest = {
#embed <embed.dat> limit(14)
};
int over[] = {[5] = 1, [1] = 2,
#embed "embed.dat" limit(5)
};
double fl[] = {
#embed "embed.dat" limit(2)
    , 1.5};
int one = {
#embed "embed.dat" limit(1)
};
enum {
  A =
#embed "embed.dat" limit(1)
  ,
  B
};
#if __has_embed("embed.dat") == __STDC_EMBED_FOUND__ && __has_embed("embed0.dat") == __STDC_EMBED_EMPTY__ && \
    __has_embed("embed.dat" limit(0)) == 2 && !__has_embed("none.dat") && !__has_embed("embed.dat" other::p(1)) && defined __has_embed
int has = 1;
#endif

__attribute__((noinline)) long sum(const void* p, long n) {
  long s = 0;
  for (long i = 0; i < n; i++)
    s = s * 31 % 1000003 + ((const unsigned char*)p)[i];
  return s;
}
__attribute__((noinline)) int add(int a, int b, int c) { return a * 10000 + b * 100 + c; }

int main() {
  I(sizeof all), I(sum(all, sizeof all)), putstr(text), I(sizeof text), NL;
  for (int i = 0; i < 24; i++)
    I(wide[i]);
  NL;
  I(sizeof empty / sizeof *empty), I(empty[0]), I(empty[2]), NL;
  I(nest.n), I(nest.c[0][0]), I(nest.c[1][2]), I(nest.p[0].a), I(nest.p[0].f), I(nest.p[1].f), I(nest.b[0]), I(nest.b[2]), NL;
  I(sizeof over / sizeof *over);
  for (int i = 0; i < 7; i++)
    I(over[i]);
  NL, I(fl[1]), I(fl[2] * 2), I(one), I(A), I(B), I(has), NL;
  int x = 40;
  int local[] = {x,
#embed "embed.dat"
      , x + 1};
  I(sizeof local / sizeof *local), I(local[0]), I(local[1]), I(local[17]), I(local[18]), I(local[19]), NL;
  unsigned char lc[600] = {
#embed "embed.dat"
  };
  lc[599] = 1;
  I(sum(lc, sizeof lc)), NL;
  int called = add(
#embed "embed.dat" limit(3)
  );
  int last = (x,
#embed "embed.dat" limit(3)
  );
  I(called), I(last), NL;
  struct S {
    int k;
    char c[8];
  } whole = {9, "abcdefg"}, part[] = {[0] = whole, [0].c[1] = 'X',
#embed "embed.dat" limit(3)
  };
  I(part[0].k), I(part[0].c[0]), I(part[0].c[1]), I(part[0].c[3]), I(part[0].c[5]), I(sizeof part), NL;
  return 0;
}
