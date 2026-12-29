// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
/* a function's own types hide those of its class and namespace, also before :: */
#include "tests/c/rt.h"

namespace aliases {
namespace abi {
enum class Prim : unsigned { kPoints = 3,
                             kLines };
enum class EnvSrc : unsigned { kPrevious = 7,
                               kPrimary };
}  // namespace abi
namespace out {
struct P {
  struct Draw {
    abi::Prim prim;
  };
};
struct Src {
  int a;
};
enum class Stage { kNone };
namespace sh {
enum class Stage : unsigned char { kVertex = 1,
                                   kFragment };
}
struct S {
  enum class GsPrim { kPoints,
                      kLines };
  static constexpr int x = 1;
};
int prim(const P::Draw& dr) {
  using P = abi::Prim;
  S::GsPrim want = S::GsPrim::kLines;
  switch (dr.prim) {
  case P::kPoints: want = S::GsPrim::kPoints; break;
  default: break;
  }
  return (int)want;
}
int env(unsigned v) {
  using Src = abi::EnvSrc;
  auto src = [](unsigned s) { return static_cast<Src>(s); };
  auto prev = [&](unsigned s) { return src(s) == Src::kPrevious || src(s) == Src::kPrimary; };
  return prev(v);
}
struct D {
  int (*f)(int);
};
int stage(int v) {
  D d;
  d.f = [](int x) -> int { using Stage = sh::Stage; Stage s = (Stage)x; if (s != Stage::kVertex && s != Stage::kFragment) return 0; return 1; };
  return d.f(v);
}
struct R {
  static constexpr unsigned kLength = 4;
  int v;
  void pack(unsigned* p) const { p[0] = v; }
};
struct B {
  unsigned buf[64];
  unsigned n = 0;
  template <class F>
  unsigned states_of(unsigned c, F&& get) {
    using S = decltype(get(0u));
    unsigned* p = buf;
    for (unsigned i = 0; p && i < c; ++i)
      get(i).pack(p + S::kLength * i);
    return S::kLength * c;
  }
};
}  // namespace out
void run() {
  I(out::prim({abi::Prim::kPoints})), I(out::prim({abi::Prim::kLines})), NL;
  I(out::env(7)), I(out::env(8)), I(out::env(9)), NL;
  I(out::stage(1)), I(out::stage(5)), NL;
  out::B b;
  unsigned r = b.states_of(3, [&](unsigned i) { out::R s{}; s.v = i * 5; return s; });
  U(r), U(b.buf[4]), U(b.buf[8]), NL;
}
}  // namespace aliases

namespace lambdas {
enum class Kind : unsigned { a = 4,
                             b };
namespace out {
struct Src {
  int x = 1;
};
template <class T>
struct Box {
  T v;
};
struct Cls {
  struct Kind {
    int q = 2;
  };
  int run(unsigned v) {
    using Src = lambdas::Kind;
    using Box = Src;
    auto f = [](unsigned s) { Src t = static_cast<Src>(s); return t == Src::b ? 10 : (int)t; };
    auto g = [&](unsigned s) { auto h = [&] { return Src(s) == Src::a; }; return h() ? 1 : 0; };
    struct Loc {
      Src k;
      int get() {
        Src c = Src::b;
        return k == c;
      }
      struct Kind {
        int z = 9;
      };
      int kz() {
        Kind k2;
        return k2.z;
      }
    } l{Src(v)};
    Box b = Box::b;
    Kind own;
    return f(v) * 1000 + g(v) * 100 + l.get() * 10 + (b == Src::b) + own.q + l.kz() * 10000;
  }
};
int other() {
  Src s;
  return s.x;
}
}  // namespace out
void run() {
  out::Cls c;
  I(c.run(4)), I(c.run(5)), I(out::other()), NL;
}
}  // namespace lambdas

namespace nested {
struct Kind {
  int q = 2;
};
int f() {
  struct Loc {
    struct Kind {
      int z = 9;
    };
    Kind k;
    enum Mode { on = 3 };
    Mode m = on;
  } l;
  Kind own;
  return own.q * 10 + l.k.z;
}
struct A {
  struct In {
    int a = 5;
  };
  int g() {
    struct L {
      struct In {
        int b = 6;
      };
      In i;
    } l;
    In o;
    return o.a * 10 + l.i.b;
  }
};
void run() {
  A a;
  I(f()), I(a.g()), NL;
}
}  // namespace nested

int main() {
  aliases::run();
  lambdas::run();
  nested::run();
}
