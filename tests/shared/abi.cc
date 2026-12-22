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

int Left::left() { return l + 100; }
Left::~Left() { printf("~L "); }
Both* Both::self() { return this; }
int Both::right() { return r + b * 10; }
Root::Root(int x) : n(x) { printf("R%d ", id()); }
int Root::id() { return 10; }
Root::~Root() { printf("~R%d ", id()); }
ArmA::ArmA() : Root(60) { printf("A%d ", id()); }
int ArmA::id() { return 20 + a; }
Diamond::Diamond(int x) : Root(x) { printf("D%d ", id()); }
Diamond::~Diamond() { printf("~D%d ", id()); }
int Diamond::id() { return 40 + d; }
Diamond* Diamond::self() { return this; }
Diamond* makeDiamond(int x) { return new Diamond(x); }
int useParts(Left& a, Right& b, Root& c) {
  Both* t = dynamic_cast<Both*>(&c);
  return a.left() + b.self()->right() + c.id() * 1000 + (t == dynamic_cast<Both*>(&a) ? 0 : 7) + (b.self() == &b ? 0 : 5);
}
int useMember(Diamond* d, int (Diamond::*f)(), int (Right::*g)(), char Diamond::*m) { return (d->*f)() + (d->*g)() * 100 + d->*m * 10000; }
int (Diamond::*memberOf(int i))() { return i ? (int (Diamond::*)()) & Diamond::right : &Diamond::id; }
Diamond copyOf(const Diamond& d) { return d; }
void sizes(int* out) {
  *out++ = sizeof(Both), *out++ = sizeof(ArmA), *out++ = sizeof(ArmB), *out++ = sizeof(Diamond), *out++ = sizeof(Tight);
  static Diamond d(1);
  static Tight t;
  *out++ = (char*)&d.d - (char*)&d, *out++ = (char*)&d.n - (char*)&d, *out++ = (char*)&d.k - (char*)&d, *out++ = (char*)&t.t - (char*)&t;
}
double byValue(int k, FloatInt a, Packed b, NoData c, Pair2 d, int z) {
  return k + a.d + a.f * 10 + a.n * 100 + a.c + b.n * 1000 + b.c + b.p * 10 + b.g * 1e4 + c.d * 1e5 + c.f + d.a * 1e6 + d.b * 1e7 + z;
}
Packed makePacked(int x) {
  Packed p(x);
  p.p = 11;
  return p;
}
Pair2 makePair2(float x) {
  Pair2 p;
  p.b = x;
  return p;
}
NoData makeNoData(double x) { return NoData(x); }
LComplex makeComplex(long double r, long double i) {
  LComplex c;
  __real__ c = r;
  __imag__ c = i;
  return c;
}
LComplex chain(int n, LComplex c, LComplex (*make)(long double, long double)) {
  return n ? c + chain(n - 1, make(__imag__ c, __real__ c), make) : c;
}
