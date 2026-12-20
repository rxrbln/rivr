// rivr C++ Tier 1 test: operator overloading (member & free) and new/delete/new[]/delete[]/placement new
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <new>
#include "tests/c/rt.h"

struct Vec2 {
  int x, y;
  Vec2(int a = 0, int b = 0) : x(a), y(b) {}

  Vec2 operator+(const Vec2& o) const { return Vec2(x + o.x, y + o.y); }
  Vec2 operator-(const Vec2& o) const { return Vec2(x - o.x, y - o.y); }
  Vec2 operator*(int s) const { return Vec2(x * s, y * s); }
  Vec2 operator/(int s) const { return Vec2(x / s, y / s); }
  Vec2 operator%(int s) const { return Vec2(x % s, y % s); }

  bool operator==(const Vec2& o) const { return x == o.x && y == o.y; }
  bool operator!=(const Vec2& o) const { return !(*this == o); }
  bool operator<(const Vec2& o) const { return x < o.x || (x == o.x && y < o.y); }
  bool operator<=(const Vec2& o) const { return *this < o || *this == o; }
  bool operator>(const Vec2& o) const { return o < *this; }
  bool operator>=(const Vec2& o) const { return o <= *this; }

  Vec2& operator=(const Vec2& o) {
    x = o.x;
    y = o.y;
    return *this;
  }
  Vec2& operator+=(const Vec2& o) {
    x += o.x;
    y += o.y;
    return *this;
  }
  Vec2& operator-=(const Vec2& o) {
    x -= o.x;
    y -= o.y;
    return *this;
  }
  Vec2& operator*=(int s) {
    x *= s;
    y *= s;
    return *this;
  }
  Vec2& operator/=(int s) {
    x /= s;
    y /= s;
    return *this;
  }

  Vec2 operator-() const { return Vec2(-x, -y); }
  bool operator!() const { return x == 0 && y == 0; }

  Vec2& operator++() {
    x++;
    y++;
    return *this;
  }
  Vec2 operator++(int) {
    Vec2 old = *this;
    x++;
    y++;
    return old;
  }
  Vec2& operator--() {
    x--;
    y--;
    return *this;
  }
  Vec2 operator--(int) {
    Vec2 old = *this;
    x--;
    y--;
    return old;
  }

  int& operator[](int i) { return i == 0 ? x : y; }
  int operator()(int a, int b) const { return x * a + y * b; }
};

// Free operators
Vec2 operator<<(const Vec2& v, int sh) { return Vec2(v.x << sh, v.y << sh); }
Vec2 operator>>(const Vec2& v, int sh) { return Vec2(v.x >> sh, v.y >> sh); }
Vec2 operator&(const Vec2& a, const Vec2& b) { return Vec2(a.x & b.x, a.y & b.y); }
Vec2 operator|(const Vec2& a, const Vec2& b) { return Vec2(a.x | b.x, a.y | b.y); }
Vec2 operator^(const Vec2& a, const Vec2& b) { return Vec2(a.x ^ b.x, a.y ^ b.y); }

struct SmartPtr {
  Vec2* p;
  SmartPtr(Vec2* ptr) : p(ptr) {}
  Vec2& operator*() { return *p; }
  Vec2* operator->() { return p; }
};

struct Tracked {
  static int seq;
  int id;
  Tracked() : id(++seq) { I(id); }
  Tracked(int v) : id(v) { I(id); }
  ~Tracked() { I(-id); }
};
int Tracked::seq = 0;

int main() {
  Vec2 a(3, 4), b(1, 2);
  Vec2 c = a + b;
  I(c.x);
  I(c.y);
  c = a - b;
  I(c.x);
  I(c.y);
  c = a * 3;
  I(c.x);
  I(c.y);
  c = c / 3;
  I(c.x);
  I(c.y);
  c = Vec2(10, 11) % 4;
  I(c.x);
  I(c.y);

  // Comparisons
  I(a == Vec2(3, 4));
  I(a != b);
  I(b < a);
  I(b <= a);
  I(a > b);
  I(a >= b);

  // Compound assignment
  c = a;
  c += b;
  I(c.x);
  I(c.y);
  c -= b;
  I(c.x);
  I(c.y);
  c *= 2;
  I(c.x);
  I(c.y);
  c /= 2;
  I(c.x);
  I(c.y);

  // Unary -, !, ++, --
  Vec2 neg = -a;
  I(neg.x);
  I(neg.y);
  I(!Vec2(0, 0));
  I(!a);
  Vec2 p = ++a;
  I(p.x);
  I(a.x);
  Vec2 q = a++;
  I(q.x);
  I(a.x);
  --a;
  Vec2 r = a--;
  I(r.x);
  I(a.x);

  // [] and ()
  a[0] = 7;
  a[1] = 8;
  I(a[0]);
  I(a[1]);
  I(a(2, 3));

  // Free bitwise / shift operators
  Vec2 s = Vec2(1, 2) << 3;
  I(s.x);
  I(s.y);
  s = s >> 1;
  I(s.x);
  I(s.y);
  Vec2 m = Vec2(6, 5) & Vec2(3, 3);
  I(m.x);
  I(m.y);
  m = Vec2(4, 1) | Vec2(2, 8);
  I(m.x);
  I(m.y);
  m = Vec2(5, 3) ^ Vec2(3, 6);
  I(m.x);
  I(m.y);

  // operator* and operator->
  SmartPtr sp(&a);
  I((*sp).x);
  I(sp->y);

  // new / delete scalar
  int* ip = new int(42);
  I(*ip);
  delete ip;
  int* np = nullptr;
  delete np;

  // new / delete class
  Tracked* tp = new Tracked(50);
  I(tp->id);
  delete tp;

  // new[] / delete[] class (default ctors + reverse dtors)
  Tracked* arr = new Tracked[3];
  I(arr[0].id);
  I(arr[2].id);
  delete[] arr;

  // Placement new + explicit dtor
  unsigned long long buf[4];
  Tracked* pp = new (buf) Tracked(99);
  I(pp->id);
  pp->~Tracked();

  NL;
  return 0;
}
