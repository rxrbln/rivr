// equal landing pads and handler ends are one after tail merging
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
extern "C" int printf(const char*, ...);
struct M {
  int k;
  M(int x) : k(x) {
    if (x < 0)
      throw x;
    printf("+%d ", k);
  }
  ~M() { printf("-%d ", k); }
};
// two handlers with the same cleanup, one throws again
void twoHandlers(int x, int y) {
  try {
    M a(x), b(y);
    if (y == 9)
      throw 'a';
    printf("built ");
  } catch (int e) {
    printf("int%d ", e);
    throw;
  } catch (char) {
    printf("char ");
    throw 2.5;
  }
}
// the same tails under different landing pads stay apart
int apart(int x) {
  int r = 0;
  try {
    M a(x);
    r += 3;
    printf("one ");
  } catch (int e) {
    r = e;
  }
  try {
    M a(x + 1);
    r += 3;
    printf("one ");
  } catch (int e) {
    r = e * 100;
  }
  return r;
}
// equal cleanups of three ways out
int ways(int x) {
  M a(1);
  if (x == 0) {
    M b(2);
    printf("zero ");
    return M(-x + 4).k;
  }
  if (x == 1) {
    M b(2);
    printf("one ");
    return M(-x).k;
  }
  M b(2);
  printf("more ");
  return M(x).k;
}
template <class F>
void run(F f) {
  try {
    f();
    printf("| ok\n");
  } catch (int e) {
    printf("| int %d\n", e);
  } catch (double d) {
    printf("| double %g\n", d);
  }
}
int main() {
  run([] { twoHandlers(1, 2); });
  run([] { twoHandlers(1, -2); });
  run([] { twoHandlers(-1, 2); });
  run([] { twoHandlers(1, 9); });
  run([] { printf("%d ", apart(1)); });
  run([] { printf("%d ", apart(-1)); });
  run([] { printf("%d ", apart(-3)); });
  for (int i = 0; i < 4; i++)
    run([=] { printf("%d ", ways(i)); });
  run([] { ways(-5); });
}
