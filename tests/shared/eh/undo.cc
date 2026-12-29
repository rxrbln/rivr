// what an exception destroys of objects constructed in part: the n-th constructor throws, for every n
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
extern "C" int printf(const char*, ...);

static int left, live, made;
static unsigned long sum;
static void note(char c, int v) {
  sum = sum * 131 + (unsigned char)c * 7 + (unsigned)v;
  sum &= 0xFFFFFFFF;
}
struct Boom {
  int at;
};
struct S {
  int v;
  S(int a = 0) : v(a) { begin('c'); }
  S(const S& o) : v(o.v + 1) { begin('C'); }
  ~S() {
    live--;
    note('d', v);
  }
  void begin(char c) {
    note(c, v);
    if (!--left)
      throw Boom{v};
    live++;
  }
};

struct Two {
  S a, b;
  int n;
  Two(int x) : a(x), b(x + 1), n(x) {
    if (x == 7)
      return;
    for (int i = 0; i < 2; i++) {
      S c(x + 2 + i);
      if (x == 9 && i)
        return;
      n += c.v;
    }
  }
  Two() : Two(20) { S last(21); }
};
struct Implicit {
  S a{30};
  int k = 5;
  Two t{7};
  S b{31};
};
struct Virt {
  S v{40};
};
struct L : virtual Virt {
  S l{41};
};
struct R : virtual Virt {
  S r{42};
  R() { S in(43); }
};
struct Diamond : L, R {
  S d{44};
  virtual ~Diamond() {}
};
struct Agg {
  S a;
  int n;
  S b;
  S c[3];
};
struct Ref {
  const S& r;
  S own;
};
struct Placed {
  S s;
  Placed(const S& x, int y) : s(x) { S t(y); }
  static void* operator new(decltype(sizeof 0), void* p, int) { return p; }
  static void operator delete(void*, void*, int k) { note('p', k); }
};

static int use(const S* p, const S& q) {
  int r = p->v * 3 + q.v;
  delete p;
  return r;
}
static int sizes(const Ref* p) {
  int r = p->r.v + p->own.v;
  delete p;
  return r;
}
static S pick(bool b) { return b ? S(60) : S(61); }

static int run(int k) {
  alignas(Placed) static char room[sizeof(Placed)];
  switch (k) {
  case 0: return Two(1).n;
  case 1: return Two(7).n;
  case 2: return Two(9).n;
  case 3: return Two().n;
  case 4: return Implicit().k;
  case 5: return Diamond().d.v;
  case 6: {
    Agg a = {S(50), 3, {51}, {52, S(53)}};
    Agg b = a;
    return b.c[1].v;
  }
  case 7: {
    S q(56);
    const S* p = new S(S(54).v * (left > 0 ? S(55).v : 2));
    return use(p, q);
  }
  case 8: {
    Two* p = new Two(S(57).v);
    int r = p->n;
    delete p;
    return r;
  }
  case 9: {
    S* p = new S[4]{1, S(2)};
    int r = p[1].v + p[3].v;
    delete[] p;
    return r;
  }
  case 10: return sizes(new Ref{S(58), S(59)});
  case 11: {
    Placed* p = new (room, 5) Placed(S(62), 63);
    int r = p->s.v;
    p->~Placed();
    return r;
  }
  case 12: {
    S a[2][2] = {{1, 2}, {3}};
    return a[0][1].v + pick(a[1][0].v == 3).v;
  }
  case 13: {
    Agg* p = left & 1 ? new Agg{S(64), 1, S(65)} : new Agg();
    int r = p->a.v;
    delete p;
    return r;
  }
  case 14: {
    int r = 0;
    for (int i = 0; i < 3; i++) {
      S a(i);
      try {
        Two t(i ? 7 : 3);
        if (i == 1)
          continue;
        r += t.n;
      } catch (Boom& b) {
        r += 1000 + b.at;
        S again(b.at);
      }
    }
    return r;
  }
  case 15: {
    static int fresh;
    struct Local {
      static int get(int k) {
        static Two t(k);
        return t.n;
      }
    };
    return fresh++ ? 0 : Local::get(70);
  }
  }
  return -1;
}

int main() {
  for (int k = 0; k < 16; k++) {
    int n = 1, last = 0;
    for (; n < 60; n++) {
      left = n;
      made = live;
      sum = 0;
      try {
        last = run(k);
        if (left > 0)
          break;
      } catch (Boom& b) {
        last = 100000 + b.at;
      }
      printf("%d.%d: %d %08lx %d\n", k, n, last, sum, live - made);
    }
    printf("%d: %d after %d, %08lx, left %d\n", k, last, n, sum, live - made);
  }
}
