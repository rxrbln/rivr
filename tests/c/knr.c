// old-style function definitions: parameters named in the list, declared behind it
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// flags: -std=gnu17
// with: tests/c/knr2.c
#include "rt.h"

struct P {
  int x, y;
};
typedef unsigned char byte;

__attribute__((noinline)) int add(a, b) int a, b; { return a + b; }

// passed as int and double, narrow inside
__attribute__((noinline)) long mix(c, s, f, d, u) char c; short s; float f; double d; byte u;
{
  c++, u++;
  return c * 1000000L + s * 10000L + (long)(f * 100) + (long)d + u + sizeof c + sizeof f;
}

__attribute__((noinline)) static int ptrs(v, n, p, cb) register int v[], n; struct P p, *cb(); {
  int s = 0;
  while (n-- > 0)
    s += v[n];
  return s + p.x * cb()->y;
}

// the prototype's types are the ones passed, also narrow
int proto(char c, float f, const char* s);
__attribute__((noinline)) int proto(c, f, s) char c; float f; const char* s; { return c + (int)(f * 2) + s[1]; }
int wide(int c, double f);
int wide(c, f) char c; float f; { return c + (int)(f * 2); }

int (*pick(n))(int, int) int n; { return n ? (int (*)(int, int))add : 0; }

int sum(n, m, a) int n, m; int a[n][m];
{
  int s = 0, i, j;
  for (i = 0; i < n; i++)
    for (j = 0; j < m; j++)
      s += a[i][j];
  return s + (int)sizeof a[0];
}

inline int twice(n) int n; { return n * 2; }
int none() { return 7; }
static struct P one = {3, 4};
static struct P* get() { return &one; }

int other();
int narrow(char, short, float);

int main(argc, argv) int argc; char** argv;
{
  int v[] = {1, 2, 3}, a[2][3] = {{1, 2, 3}, {4, 5, 6}};
  int (*fp)() = add;
  I(add(2, 3)), I(fp(4, 5)), I(mix('a' + 256, -3, 1.5f, 9.0, 255)), I(mix(1, 70000, 2.25, 1.0, 1)), NL;
  I(ptrs(v, 3, one, get)), I(proto('b', 2.5f, "xyz")), I(wide(300, 1.25)), NL;
  I(pick(1)(6, 7)), I(pick(0) == 0), I(sum(2, 3, a)), I(twice(8)), I(none()), NL;
  I(other('c', 1.5f, 5L)), I(narrow('d', (short)-2, 0.5f)), I(argc), I(argv[argc] == 0), NL;
  return 0;
}
