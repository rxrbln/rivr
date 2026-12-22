#include "abi.h"

Shape::Shape(int a) : v(a) { printf("+%d ", v); }
int Shape::area() { return v + 1; }
Shape::~Shape() { printf("-%d ", v); }
Plain::Plain(int a) : q(a) {}
Plain::~Plain() { printf("~%d ", q); }
Defaulted::Defaulted() = default;
Defaulted::~Defaulted() = default;

int pairs(const Pair<int>& a, Pair<char>& b, Pair<Pair<int>, Pair<char>>* c, const Pair<int>& d) {
  return a.a + b.a + d.b + c->b.a;
}
int boxes(space::Box<int>& a, space::Box<char>& b, space::Box<int>::Inner c, space::Box<space::Point> d, space::Point* e,
          space::Box<char>::Inner& f) {
  return a.v + b.v + c.k + d.v.a + e->a + f.k;
}
int nested(Pair<space::Box<int>>* a, Pair<space::Box<Pair<int>>>* b) { return a->a.v + b->a.v.b; }
int vsum(int n, va_list a, va_list* b) { return n + va_arg(a, int) * 10 + va_arg(*b, int) * 100; }
