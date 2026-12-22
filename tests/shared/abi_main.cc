#include "abi.h"

struct Square : Shape {
  Square() : Shape(7) {}
  int area() override { return Shape::area() * 10; }
};
struct Part : Plain {
  Part() : Plain(5) {}
};
struct More : Defaulted {
  int k = 1;
};

static int sum(int n, ...) {
  va_list a, b;
  va_start(a, n);
  va_copy(b, a);
  int r = vsum(n, a, &b);
  va_end(a);
  va_end(b);
  return r;
}

int main() {
  {
    Square s;
    Shape t(3), *p = &s;
    Part part;
    More more;
    printf("%d %d %d %d %d\n", p->area(), t.area(), p->twice(), part.q, more.p.q);
  }
  Pair<int> i{1, 2};
  Pair<char> c{3, 4};
  Pair<Pair<int>, Pair<char>> both{i, c};
  space::Box<int> a{1};
  space::Box<char> b{2};
  space::Box<char>::Inner in{4};
  space::Point pt{3};
  Pair<space::Box<int>> x{{5}, 6};
  Pair<space::Box<Pair<int>>> y{{{7, 8}}, 9};
  printf("\n%d %d %d\n", pairs(i, c, &both, i), boxes(a, b, {5}, {{6}}, &pt, in), nested(&x, &y));
  printf("%d\n", sum(3, 4));
}
