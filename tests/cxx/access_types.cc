// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// [class.access]: what may name private and protected types, enumerators and bases
#include "tests/c/rt.h"

struct Base {
  int x = 1;
  int get() const { return x; }
};

class Shape {
  typedef int Num;
  enum Kind { Round = 3, Flat };
  struct Node {
    Num v;
    Node* next;
  };
  static const Num limit = 9;
  Num area(Num n);
  static Kind kindOf(Num n);
  Node* head = nullptr;
  friend int peek(Shape& s);
  friend class Reader;
  template <class T>
  friend T twice(T v);

 public:
  using Public = Node;
  Num run() { return area(kindOf(2)); }
  Public make() { return Node{Flat, nullptr}; }

 protected:
  typedef long Wide;
  enum { Deep = 11 };
};
Shape::Num Shape::area(Num n) { return n * limit; }
Shape::Kind Shape::kindOf(Num n) { return n > 1 ? Flat : Round; }
int peek(Shape& s) {
  Shape::Node n{Shape::Round, nullptr};
  s.head = &n;
  Shape::Num r = s.head->v;
  s.head = nullptr;
  return r;
}
template <class T>
T twice(T v) {
  Shape::Num n = v;
  return n * 2;
}
class Reader {
 public:
  Shape::Num a = Shape::Flat;
};

class Circle : public Shape {
 public:
  Wide w = Deep;
  Circle::Wide more() { return w + Shape::Deep; }
};

class Owner : Base {
  friend int through(Owner& o);

 public:
  using Base::get;
  Base* up() { return this; }
  static int of(Owner& o) {
    Base& b = o;
    return b.x;
  }
};
int through(Owner& o) {
  Base* b = &o;
  return b->x + 1;
}
struct Mixed : protected Base {
  int sum(Mixed& m) {
    const Base& b = m;
    return b.get() + x;
  }
};
struct Last : Mixed {
  int far() { return static_cast<Base*>(this)->x; }
};

template <class T>
class Tree {
  struct Leaf {
    T v;
  };
  Leaf* leaf(T v);

 public:
  T val(T v) { return leaf(v)->v; }
};
template <class T>
typename Tree<T>::Leaf* Tree<T>::leaf(T v) {
  static Leaf l;
  l.v = v;
  return &l;
}

template <class T, class = void>
struct HasNum {
  static constexpr bool value = false;
};
template <class T>
struct HasNum<T, decltype(void(typename T::Num()))> {
  static constexpr bool value = true;
};
struct Open {
  typedef int Num;
};
static_assert(HasNum<Open>::value && !HasNum<Shape>::value);

int main() {
  Circle c;
  I(c.run()), I(c.make().v), I(peek(c)), I(twice(4)), I(Reader().a), I((int)c.more());
  Owner o;
  I(o.get()), I(o.up()->x), I(Owner::of(o)), I(through(o)), I(((Base*)&o)->x);
  Mixed m;
  I(m.sum(m)), I(Last().far()), I(Tree<int>().val(5)), NL;
}
