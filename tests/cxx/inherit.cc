// rivr C++ Tier 1 test: single inheritance, virtual dispatch, pure virtual, virtual dtor, Base::method
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

class Shape {
public:
  int tag;
  Shape(int t) : tag(t) { I(100 + tag); }
  virtual ~Shape() { I(-(100 + tag)); }
  virtual int area() const = 0;
  virtual int kind() const { return 1; }
  int getTag() const { return tag; }
};

class Rect : public Shape {
public:
  int w, h;
  Rect(int ww, int hh) : Shape(1), w(ww), h(hh) { I(201); }
  ~Rect() override { I(-201); }
  int area() const override { return w * h; }
  int kind() const override { return 2; }
  int baseKind() const { return Shape::kind(); }
};

class Square final : public Rect {
public:
  Square(int s) : Rect(s, s) { I(301); }
  ~Square() override { I(-301); }
  int kind() const override { return 3; }
};

class Circle : public Shape {
public:
  int r;
  Circle(int rr) : Shape(2), r(rr) { I(202); }
  ~Circle() override { I(-202); }
  int area() const override { return 3 * r * r; }
};

int evalPtr(const Shape* s) { return s->area() * 10 + s->kind(); }
int evalRef(const Shape& s) { return s.area() * 10 + s.kind(); }

int main() {
  {
    Rect r(4, 5);
    Circle c(3);
    Square sq(6);

    // Virtual dispatch through Base* and Base&
    I(evalPtr(&r));
    I(evalRef(r));
    I(evalPtr(&c));
    I(evalRef(c));
    I(evalPtr(&sq));
    I(evalRef(sq));

    // Qualified Base::method() calls & inherited field/method
    I(r.baseKind());
    I(r.Shape::kind());
    I(sq.Rect::kind());
    I(sq.Shape::kind());
    I(sq.getTag());

    // Derived* -> Base* -> static_cast<Derived*>
    Shape* sp = &r;
    Rect* rp = static_cast<Rect*>(sp);
    I(rp->w + rp->h);
  }

  // Virtual destructor through delete basePtr
  Shape* p1 = new Rect(2, 3);
  Shape* p2 = new Circle(4);
  Shape* p3 = new Square(5);
  I(p1->area());
  I(p2->area());
  I(p3->area());
  delete p1;
  delete p2;
  delete p3;
  NL;
  return 0;
}
