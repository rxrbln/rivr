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

struct Last : Diamond {
  Last() : Root(90), Diamond(1) { printf("Z%d ", id()); }
  int id() override { return 50 + d; }
  int right() override { return 11; }
  Last* self() override { return this; }
};
static void inherit() {
  int mine[9], theirs[9];
  Diamond here(2);
  Tight t;
  mine[0] = sizeof(Both), mine[1] = sizeof(ArmA), mine[2] = sizeof(ArmB), mine[3] = sizeof(Diamond), mine[4] = sizeof(Tight);
  mine[5] = (char*)&here.d - (char*)&here, mine[6] = (char*)&here.n - (char*)&here, mine[7] = (char*)&here.k - (char*)&here;
  mine[8] = (char*)&t.t - (char*)&t;
  sizes(theirs);
  for (int i = 0; i < 9; i++)
    if (mine[i] != theirs[i])
      printf("size %d: %d, %d\n", i, mine[i], theirs[i]);
  printf("\n");
  Diamond* d = makeDiamond(3);
  printf("%d %d\n", useParts(*d, *d, *d), d->n);
  Root* r = d;
  delete r;
  printf("\n");
  {
    Last z, c = z;
    printf("| %d %d %d\n", useParts(z, z, z), z.self() == &z, c.n);
    printf("%d %d %d\n", useMember(&z, &Diamond::id, &Right::right, &Diamond::k), (z.*memberOf(0))(), (z.*memberOf(1))());
    printf("%d ", copyOf(z).n);
    try {
      throw z;
    } catch (Right& q) {
      printf("| %d ", q.right());
    }
  }
  printf("\n");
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
  inherit();
  Packed p = makePacked(21);
  Pair2 q = makePair2(22);
  NoData n = makeNoData(23);
  printf("%d %d %d %d %d %d %d\n", p.n, p.c, p.p, (int)p.g, (int)q.a, (int)q.b, (int)(n.d + n.f));
  printf("%.1f\n", byValue(1, FloatInt(), p, n, q, 5));
  LComplex c1 = makeComplex(1e4000L, 1 + 0x1p-63L), c2 = chain(4, makeComplex(1.5L, -4), makeComplex);
  printf("%La %La %La %La\n", __real__ c1, __imag__ c1, __real__ c2, __imag__ c2);
}
