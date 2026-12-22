// sizes and offsets of class parts: tail padding, empty bases, [[no_unique_address]]
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

struct E {};
struct E1 : E {};
struct E2 : E {};
struct NP {
  NP() {}
  int a;
  char b;
};
struct Pod {
  int a;
  char b;
};
struct Tail : NP { char c; };
struct NoTail : Pod { char c; };
struct Member { NP n; char c; };
struct Nua { [[no_unique_address]] NP n; char c; };
struct TwoSame : E1, E2 { char c; };
struct FirstEmpty : E1 { E1 a; };
struct Empties {
  [[no_unique_address]] E a;
  [[no_unique_address]] E b;
  int i;
};
struct Bits {
  Bits() {}
  int a : 10;
};
struct BitsMore : Bits { char c; };
struct Copied { Copied() {} int x; char y; };
struct Deep : Tail { char d; };
struct alignas(16) Wide {
  Wide() {}
  char c;
};
struct WideMore : Wide { int i; };
struct Arr : E { E e[2]; char c; };

// bit-fields of a part that is not at 0
struct BitP { int p; };
struct BitQ { int a : 3, b : 7; };
struct BitR : BitP, BitQ {
  int z;
  struct { int s, t : 5; };
};
struct BitS : virtual BitQ, BitP {
  union { int u : 6; char c; };
};

#define S(t) I(sizeof(t)), putstr(" ")
#define O(t, m) I((char*)&((t*)buf)->m - buf), putstr(" ")

int main() {
  alignas(16) static char buf[64];
  S(Tail), S(NoTail), S(Member), S(Nua), S(TwoSame), S(FirstEmpty), S(Empties), S(BitsMore), S(Deep), S(Wide), S(WideMore), S(Arr), NL;
  O(Tail, c), O(NoTail, c), O(Member, c), O(Nua, c), O(TwoSame, c), O(FirstEmpty, a), O(Empties, i), O(BitsMore, c), O(Deep, d), O(WideMore, i), O(Arr, e), O(Arr, c), NL;
  // a copy of a base class part leaves the members in its padding alone
  Tail t;
  t.a = 1, t.b = 2, t.c = 3;
  NP n;
  n.a = 4, n.b = 5;
  (NP&)t = n;
  I(t.a), I(t.b), I(t.c), NL;
  Deep d, e;
  d.a = 6, d.b = 7, d.c = 8, d.d = 9;
  e = d;
  (Tail&)e = t;
  I(e.a), I(e.b), I(e.c), I(e.d), NL;
  BitR r{{1}, {2, 3}, 4, {5, 6}};
  I(r.a), I(r.b), I(r.z), I(r.t);
  r.b = 33, r.t = 7;
  I(((BitQ&)r).b), I(r.b), I(r.t), I(r.s);
  BitS bs;
  bs.b = 9, bs.u = 17;
  I(((BitQ&)bs).b), I(bs.b), I(bs.u), NL;
}
