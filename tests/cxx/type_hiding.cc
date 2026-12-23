// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: template parameters and types of a function hide those of the namespaces and classes around
// flags: -std=c++17
#include "tests/c/rt.h"

namespace n {
struct T {
  int a[4];
};
typedef long U[5];
class V {
  int a[7];
};
template <class T>
int t(int) { return sizeof(T); }
template <class U>
int u(U) { return sizeof(U); }
template <class T>
struct C {
  T v;
  static T s;
  int f() {
    T x;
    return sizeof x;
  }
  template <class U>
  int g() {
    U y;
    return sizeof y;
  }
};
template <class T>
T C<T>::s = 3;
int local() {
  typedef char T;
  T x[2];
  {
    typedef short T;
    T y;
    {
      struct T {
        char c[9];
      };
      T z;
      return sizeof x * 100 + sizeof y * 10 + sizeof z;
    }
  }
}
int alias() {
  using V = char;
  return sizeof(V) + sizeof(n::V);
}
struct stat {
  char a[11];
};
int stat(int x) { return x + 1; }
int both() {
  struct stat s;
  return stat(3) + sizeof s;
}
}  // namespace n
struct K {
  struct V {
    int q[3];
  };
  template <class V>
  int g(V) {
    V v;
    return sizeof v;
  }
  int h() {
    typedef long long V;
    V v;
    return sizeof v;
  }
  int i() {
    V v;
    return sizeof v;
  }
};

int main() {
  I(n::t<char>(1));
  I(n::u('a'));
  I(n::u(2.0));
  n::C<short> c;
  I(c.f());
  I(c.g<char>());
  I(sizeof c.s);
  NL;
  I(n::local());
  I(n::alias());
  I(n::both());
  K k;
  I(k.g((short)1));
  I(k.h());
  I(k.i());
  NL;
  int n = 4;
  {
    struct n {
      char x[5];
    };
    struct n y;
    I(sizeof y * 10 + sizeof(n));
  }
  I(n);
  NL;
}
