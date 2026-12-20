// rivr C++ Tier 1 test: classes, two-pass methods, ctors, dtors, RAII, static members, out-of-line
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

class Point {
public:
  // Two-pass: references fields and method declared later in the class
  int dist2() const { return sq(x) + sq(y); }
  Point() : x(0), y(0) {}
  Point(int a, int b) : x(a), y(b) {}
  Point(const Point& o) : x(o.x + 1), y(o.y + 1) {}
  int getX() const { return x; }
  int getY() const { return y; }

  enum Axis { AX = 1, AY = 2 };
  typedef int Coord;

private:
  int sq(int v) const { return v * v; }
  int x;
  int y;
};

class Counter {
public:
  static int alive;
  static int getAlive() { return alive; }

  Counter(int id);
  ~Counter();
  int getId() const;

private:
  int id_;
};

int Counter::alive = 0;

Counter::Counter(int id) : id_(id) {
  alive++;
  I(id_);
}

Counter::~Counter() {
  alive--;
  I(-id_);
}

int Counter::getId() const { return id_; }

struct Holder {
  Counter a;
  Counter b;
  Holder(int x, int y) : a(x), b(y) {}
};

struct RefBox {
  int& ref;
  RefBox(int& r) : ref(r) {}
  void bump(int d) { ref += d; }
};

int early_return_test(int flag) {
  Counter c1(10);
  Counter c2(20);
  if (flag)
    return c1.getId() + c2.getId();
  Counter c3(30);
  return c3.getId();
}

int main() {
  Point p0;
  Point p1(3, 4);
  Point p2(p1);
  I(p0.dist2());
  I(p1.dist2());
  I(p2.getX());
  I(p2.getY());
  I(Point(5, 12).dist2());
  Point::Coord c = Point::AX + Point::AY;
  I(c);

  // RAII order & static members
  I(Counter::getAlive());
  {
    Counter a(1);
    Counter b(2);
    I(Counter::alive);
  }
  I(Counter::getAlive());

  // Early return RAII
  I(early_return_test(1));
  I(Counter::getAlive());

  // Member subobject construction & reverse destruction
  {
    Holder h(4, 5);
    I(Counter::getAlive());
  }
  I(Counter::getAlive());

  // Reference member in class
  int v = 100;
  RefBox rb(v);
  rb.bump(23);
  I(v);
  NL;
  return 0;
}
