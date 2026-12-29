// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// a type of a using-declaration in a block hides the class's and the
// namespace's of its name, also before `::`
#include "../c/rt.h"

namespace a {
struct S {
  static int f() { return 1; }
  int g() { return 1; }
  enum E { X = 1 };
};
enum class C { V = 1 };
template <class T>
struct P {
  static int f() { return 1; }
};
union U {
  int i;
  static int f() { return 1; }
};
}  // namespace a

namespace b {
struct S {
  static int f() { return 2; }
  int g() { return 2; }
  enum E { X = 2 };
};
enum class C { V = 2 };
template <class T>
struct P {
  static int f() { return 2; }
};
union U {
  int i;
  static int f() { return 2; }
};

int types() {
  using a::C;
  using a::P;
  using a::S;
  using a::U;
  S s;
  struct S t;
  P<int> q;
  enum C c = C::V;
  auto l = [] {
    S s;
    return S::f() * 10 + s.g();
  };
  I(S::f()), I(s.g()), I(t.g()), I(S::X), I((int)C::V), I((int)c), I(P<int>::f()), I(q.f()), I(U::f()), I(l()), NL;
  {
    using b::S;
    S u;
    I(S::f()), I(u.g());
    {
      struct S {
        int g() { return 3; }
      };
      S v;
      I(v.g());
    }
    S w;
    I(w.g()), NL;
  }
  return S::f();
}

struct M {
  struct S {
    static int f() { return 4; }
    int g() { return 4; }
  };
  int used() {
    using a::S;
    S s;
    return S::f() * 10 + s.g();
  }
  int own() {
    S s;
    return S::f() * 10 + s.g();
  }
};

template <class T>
int generic() {
  using a::S;
  S s;
  T t;
  return S::f() * 100 + s.g() * 10 + t.g();
}

int plain() {
  S s;
  return S::f() * 10 + s.g();
}
}  // namespace b

struct S {
  static int f() { return 5; }
  int g() { return 5; }
};

static int used() {
  using a::S;
  S s;
  return S::f() * 10 + s.g();
}

// the inner of two blocks, whatever the outer one has
static void nested() {
  using S = a::S;
  {
    using b::S;
    S s;
    I(S::f()), I(s.g());
  }
  {
    struct S {
      static int f() { return 6; }
    };
    I(S::f());
  }
  I(S::f()), NL;
}

static int file() {
  S s;
  return S::f() * 10 + s.g();
}

int main() {
  I(b::types()), I(b::plain()), I(b::M().used()), I(b::M().own()), I(b::generic<b::S>()), I(used()), I(file()), NL;
  nested();
  return 0;
}
