// the same names in both files of internal_names.cc, VALUE differs
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
template <class T>
[[gnu::noinline]] int apply(T t) {
  static int calls = VALUE;
  return t(1) + calls++;
}
template <class T>
struct Box {
  T t;
  static int count;
  [[gnu::noinline]] int get() { return t.get() + count; }
};
template <class T>
int Box<T>::count = VALUE * 2;

namespace {
struct Err {
  int v[VALUE];
  virtual int id() { return VALUE; }
  [[gnu::noinline]] int get() { return sizeof(*this) + VALUE; }
};
}  // namespace

[[gnu::noinline]] int take(Err& e) { return e.id(); }

static auto fn = [](int x) { return x + VALUE; };
static auto fn2 = [](auto x) { return x * VALUE; };

struct Base {
  virtual int name() = 0;
};
[[gnu::noinline]] static int local(Base** out) {
  struct S : Base {
    int name() { return VALUE; }
    [[gnu::noinline]] int more(int k) { return VALUE + k; }
  };
  static S s;
  *out = &s;
  return s.more(1);
}

// declared twice, one entity
template <class T, class U>
int both(T a, U b);
template <class T, class U>
int both(T a, U b) {
  return a(0) - b.id();
}

static int all() {
  Err e;
  Base* b;
  int r = local(&b) + both(fn, e);
  return apply(fn) + apply(fn2) * 10 + Box<Err>().get() * 100 + take(e) * 10000 + r * 100000 + b->name() * 1000000;
}
