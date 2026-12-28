// constant expressions with addresses, __int128 and compound literals (C11 6.6)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"
typedef unsigned long size_t_;
struct P {
  int x, y;
};
struct R {
  struct P p;
  int z;
  int* q;
};
struct P a = (struct P){1, 2};
struct R r = {(struct P){3, 4}, 5, (int[]){7, 8, 9}};
struct P* pp = &(struct P){11, 12};
int arr[] = (int[]){1, 2, 3};
int* ap = (int[]){4, 5, 6} + 1;
struct R rr[2] = {[1] = (struct R){.p = {1, 1}, .z = 2}};
char* s[] = (char*[]){"a", "b"};
char buf[4] = "abc";
int tab[10];
struct R g;
_Static_assert((size_t_) & ((struct R*)0)->z == 8, "offsetof");
_Static_assert((size_t_)((char*)&((struct R*)0)->p.y - (char*)0) == 4, "offsetof");
_Static_assert((size_t_) & ((struct R*)16)->z == 24, "at");
_Static_assert(__builtin_offsetof(struct R, p.y) == 4, "");
int d1 = &tab[7] - &tab[2];
long d2 = (char*)&g.z - (char*)&g;
char* mid = &"hello"[2];
int cmp = &tab[1] < &tab[3], eq = &tab[1] == &tab[1], ne = (void*)&tab[0] != &buf[0], nz = &g != 0, nz2 = !&g;
int* sel = &tab[0] ? &tab[3] : 0;
int* sel2 = 0 ? 0 : &tab[2];
int log = &g && 1, log2 = "abc" || 0;
enum { OFF = (int)(size_t_) & ((struct R*)0)->z };
#if defined __LP64__ || defined _WIN64
__int128 w = (__int128)1 << 100;
unsigned __int128 w2 = ((unsigned __int128)0xffffffffffffffffull << 64 | 5) + 7, w3 = -(__int128)3 * 5;
int w4 = ((__int128)1 << 70) > 5;
_Static_assert((((__int128)1 << 100) >> 98) == 4, "");
#endif
int main(void) {
  static struct P la = (struct P){21, 22};
  I(a.x);
  I(a.y);
  I(r.p.x);
  I(r.p.y);
  I(r.z);
  I(r.q[2]);
  I(pp->y);
  I(sizeof arr);
  I(arr[2]);
  I(*ap);
  I(rr[1].z);
  putstr(s[1]);
  NL;
  I(d1);
  I(d2);
  I(cmp);
  I(eq);
  I(ne);
  I(nz);
  I(nz2);
  I(sel - tab);
  I(sel2 - tab);
  I(log);
  I(log2);
  I(OFF);
  NL;
  putstr(mid), I(la.y);
#if defined __LP64__ || defined _WIN64
  I(w >> 90);
  I(w2 >> 64);
  I(w2);
  I(w3 + 20);
  I(w4);
#else
  I(1024);
  I(-1);
  I(12);
  I(5);
  I(1);
#endif
  switch (3) {
  case (int)(size_t_) & ((struct P*)0)->y - 1: I(1);
  }
  int va[(int)(size_t_) & ((struct R*)0)->z];
  I(sizeof va);
  NL;
  return 0;
}
