// objects with constant initializers have their values before any dynamic initialization ([basic.start.static])
// flags: -std=c++20
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

struct Sum {
  int x, y;
  constexpr Sum(int n) : x(0), y(n * 2) {
    for (int i = 1; i <= n; i++)
      x += i;
  }
  constexpr Sum(const Sum& o) : x(o.x + 1), y(o.y) {}
};
struct Small {
  char* p;
  unsigned n;
  char buf[16];
  constexpr Small(const char* s) : p(buf), n(0), buf{} {
    while (s[n]) {
      buf[n] = s[n];
      n++;
    }
  }
  constexpr Small(const Small& a, const Small& b) : p(buf), n(a.n + b.n), buf{} {
    for (unsigned i = 0; i < a.n; i++)
      buf[i] = a.p[i];
    for (unsigned i = 0; i < b.n; i++)
      buf[a.n + i] = b.p[i];
  }
  constexpr ~Small() {}
};
struct Shape {
  int k;
  constexpr Shape(int a) : k(a) {}
  constexpr virtual int area() const { return k; }
};
struct Square : Shape {
  double d;
  constexpr Square(int a) : Shape(a), d(a * 0.5) {}
  constexpr int area() const override { return k * k; }
};
int inc(int a) {
  return a + 1;
}
struct Refs {
  const char* s;
  const Refs* self;
  const Sum* sum;
  int (*fn)(int);
  constexpr Refs(const char* t, const Sum* q) : s(t + 2), self(this), sum(q), fn(inc) {}
};
struct Bits {
  unsigned a : 3, b : 13;
  short s;
  float f;
  long long l;
  constexpr Bits() : a(5), b(4097), s(-2), f(1.5f), l(-3000000000ll) {}
};

// dynamic: changed before the objects that read it are initialized
int count = 0;
struct Counted {
  int v;
  Counted() : v(++count) {}
};
Counted c1;
struct Seen {
  int v;
  Seen(int a) : v(a) {}
};

extern const Sum late;
extern const Small joined;
extern Square square;
extern const Refs refs;
extern Bits bits;
Seen early(late.x * 1000 + joined.n);
Seen area(square.area() * 100 + refs.fn(refs.sum->y));
Seen seen(count);
Seen text(joined.p[3] * 256 + refs.self->s[0]);
Seen bit(bits.b + bits.s);

const Sum first(4);
const Sum late = first;
const Small one("abc"), two("de");
const Small joined(one, two);
Square square(7);
const Refs refs("literal", &late);
Bits bits;
Counted c2;

int main() {
  I(early.v);
  I(area.v);
  I(seen.v);
  I(text.v);
  I(bit.v);
  NL;
  I(late.x);
  I(late.y);
  I(joined.buf[4]);
  I(c1.v);
  I(c2.v);
  square.k++;
  I(square.area());
  I((int)(square.d * 10));
  I(bits.a);
  I((int)(bits.l / 1000));
  NL;
}
