// rivr C++ test: the right operand of an assignment is evaluated first
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// flags: -std=c++17
#include "tests/c/rt.h"

int ar[4];
int ix() {
  I(1);
  return 1;
}
int val() {
  I(2);
  return 7;
}
int* ptr() {
  I(3);
  return ar;
}
struct M {
  int d[4];
  int& operator[](int k) {
    I(4);
    return d[k & 3];
  }
} m;
struct W {
  int x;
  W& operator=(int k) {
    x = k;
    I(5);
    return *this;
  }
  W& operator+=(int k) {
    x += k;
    return *this;
  }
} w;
W& gw() {
  I(6);
  return w;
}
struct D {
  int v;
  D(int x) : v(x) {}
  D(const D& o) : v(o.v) {}
  ~D() { I(-v); }
  D& operator=(const D& o) {
    v = o.v;
    I(v);
    return *this;
  }
} d(40);
D& gd() {
  I(8);
  return d;
}
D md() {
  I(9);
  return D(41);
}
struct B {
  int x : 4, y : 4;
} b;
B& gb() {
  I(10);
  return b;
}

int set(int& x, int v) {
  x = v;
  return 2;
}
char str[8];

int main() {
  int i = 0;
  ar[i++] = i;
  I(ar[0]);
  I(i);
  ar[i] = i = 2;
  I(ar[2]);
  ar[0] = 0;
  i = 0;
  ar[i] += ++i;
  I(ar[0]);
  I(ar[1]);
  int* q = ar;
  *q++ = *q;
  I(ar[0]);
  NL;
  ar[ix()] = val();
  ar[ix()] += val();
  *ptr() = val();
  NL;
  m[ix()] = val();
  gw() = val();
  gw() += val();
  I(w.x);
  NL;
  gd() = md();
  NL;
  gb().x = ix();
  gb().y -= ix();
  I(b.x);
  I(b.y);
  (i = 3) = 4;
  I(i);
  d.v = 50;
  NL;
  int x = 5;
  x += set(x, 10);
  I(x);
  x -= x++;
  I(x);
  ar[1] = 3;
  ar[1] *= set(ar[1], 7);
  I(ar[1]);
  double f = 2;
  f /= (f = 8);
  I((int)f);
  char* s = str;
  s += (s = str + 2, 1);
  I((int)(s - str));
  w.x = 1;
  w.x |= set(w.x, 4);
  I(w.x);
  NL;
  return 0;
}
