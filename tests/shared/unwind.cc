// C++ exceptions with the host's libstdc++: what an exception passes is destroyed,
// also the parts of an object under construction; run is called by its own main or another
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
extern "C" int printf(const char* format, ...);

static int budget;
struct Part {
  int v;
  Part() : Part(budget) {}
  Part(int a) : v(a) {
    if (!budget--)
      throw a;
    printf("+%d ", v);
  }
  Part(const Part& o) : Part(o.v + 100) {}
  ~Part() { printf("-%d ", v); }
};
struct Base {
  Part b;
  Base(int k) : b(k) {}
};
struct Derived : Base {
  Part x, y[2];
  Derived() : Base(1), x(2), y{3} { Part local(4); }
};
struct Aggregate {
  Part x;
  int k;
  Part y[2], z;
};
struct Error {
  Part p;
};

static void byValue(Part p) { throw Error{p}; }
static int fails(int x) {
  if (x)
    throw 2;
  return 0;
}

// each step of f fails once
template <class F> static void steps(F f) {
  bool done = false;
  for (int k = 0; !done; k++) {
    budget = k;
    try {
      f();
      done = true;
    } catch (int e) {
      printf("caught %d", e);
    } catch (const Error& e) {
      printf("error %d ", e.p.v);
      done = true;
    }
    printf("\n");
  }
}

extern "C" void run() {
  steps([] { Derived d; });
  steps([] { Aggregate a = {1, 2, {3, 4}, 5}; });
  steps([] { Part a[4] = {7, 8}; });
  steps([] { delete new Derived; });
  steps([] { delete[] new Part[3]; });
  steps([] { static Part s[2] = {1, 2}; });
  steps([] { byValue(6); });
  budget = 9;
  try {
    int k = Part(4).v + fails(1);
  } catch (...) {
    printf("any\n");
  }
}

int main() { run(); }
