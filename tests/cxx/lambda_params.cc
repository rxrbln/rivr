// rivr C++ test: lambda parameters: an enum class keeps its type in the calls of the body,
// and auto parameters beside typed ones take their own arguments
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

enum class Op : unsigned char { A, B };
struct Val {
  int v;
};
struct Gen {
  int emit(int d, Op op, const Val& l) { return d * 100 + (int)op * 10 + l.v; }
  int emit(int d, Op op, const Val& l, int more) { return emit(d, op, l) + more; }
  virtual int cost(Op op, long long v) const { return (int)op + (int)v; }
};

template <class Fn> int each(Fn&& preds) {
  int s = 0;
  preds(3, [&](int p) { s += p; });
  return s;
}

int main() {
  Gen g;
  const Gen* c = &g;
  int d = 1;
  auto make = [&](Op op, Val l) { return g.emit(d, op, l); };
  auto cost = [&](Op op, unsigned v) { return c ? c->cost(op, v) : 1; };
  auto any = [&](int more, auto op, Op last) { return g.emit(2, op, Val{4}, more) + c->cost(last, 0); };
  puti(make(Op::B, Val{3}));
  puti(cost(Op::B, 5));
  puti(any(5, Op::B, Op::B));

  int next[4] = {0, 0, 0, 0}, prev[4] = {0, 2, 0, 0}, head = -1;
  next[1] = 3;
  auto unlink = [](int& head, int s, auto prev, auto next) {
    int p = prev(s), n = next(s);
    (p >= 0 ? next(p) : head) = n;
  };
  unlink(head, 1, [&](int s) -> int& { return prev[s]; }, [&](int s) -> int& { return next[s]; });
  puti(next[2]);

  int v[3] = {1, 2, 3};
  puti(each([&](int b, auto&& fn) {
    for (int k = 0; k < b; k++)
      fn(v[k]);
  }));
  putstr("\n");
  return 0;
}
