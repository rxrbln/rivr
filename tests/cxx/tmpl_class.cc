// rivr C++ Tier 2 test: class templates, out-of-line defs, nested >>, defaults, non-type, specializations, inheritance
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

static int vec_dtors = 0;

template <typename T>
class Vec {
public:
  typedef T value_type;
  Vec();
  ~Vec();
  Vec& operator=(const Vec& o);
  void push(const T& x);
  int size() const;
  T& operator[](int i) { return data[i]; }
  const T& operator[](int i) const { return data[i]; }

private:
  T* data;
  int len;
  int cap;
};

template <typename T>
Vec<T>::Vec() : data(0), len(0), cap(0) {}

template <typename T>
Vec<T>::~Vec() {
  if (data)
    delete[] data;
  vec_dtors++;
}

template <typename T>
Vec<T>& Vec<T>::operator=(const Vec<T>& o) {
  if (this == &o)
    return *this;
  if (data)
    delete[] data;
  len = o.len;
  cap = o.len;
  data = cap ? new T[cap] : 0;
  for (int i = 0; i < len; i++)
    data[i] = o.data[i];
  return *this;
}

template <typename T>
void Vec<T>::push(const T& x) {
  if (len == cap) {
    int ncap = cap ? cap * 2 : 4;
    T* nd = new T[ncap];
    for (int i = 0; i < len; i++)
      nd[i] = data[i];
    if (data)
      delete[] data;
    data = nd;
    cap = ncap;
  }
  data[len++] = x;
}

template <typename T>
int Vec<T>::size() const {
  return len;
}

template <typename A, typename B = A>
struct Pair {
  A first;
  B second;
  Pair() : first(0), second(0) {}
  Pair(A a, B b) : first(a), second(b) {}
};

template <typename T, int N = 4>
struct FixedArr {
  T elems[N];
  int length() const { return N; }
  T& operator[](int i) { return elems[i]; }
  const T& operator[](int i) const { return elems[i]; }
};

template <typename T, int N>
T sum_fixed(const FixedArr<T, N>& a) {
  T s = 0;
  for (int i = 0; i < N; i++)
    s += a[i];
  return s;
}

// Primary class template + full specialization + partial specialization
template <typename T>
struct Box {
  T val;
  Box(T v) : val(v) {}
  int kind() const { return 1; }
  T get() const { return val; }
};

template <>
struct Box<bool> {
  unsigned char bits;
  Box(bool v) : bits(v ? 1 : 0) {}
  int kind() const { return 2; }
  int get() const { return bits ? 99 : 0; }
};

template <typename T>
struct Box<T*> {
  T* ptr;
  Box(T* p) : ptr(p) {}
  int kind() const { return 3; }
  T get() const { return *ptr; }
};

// Inheritance with class templates
template <typename T>
class Base {
public:
  T base_val;
  Base(T v) : base_val(v) {}
  virtual int eval() const { return static_cast<int>(base_val); }
  virtual ~Base() {}
};

template <typename T>
class Derived : public Base<T> {
public:
  T extra;
  Derived(T v, T e) : Base<T>(v), extra(e) {}
  int eval() const { return static_cast<int>(this->base_val + extra); }
};

class ConcreteDerived : public Base<int> {
public:
  ConcreteDerived(int v) : Base<int>(v) {}
  int eval() const { return base_val * 3; }
};

struct PlainBase {
  int tag;
  PlainBase(int t) : tag(t) {}
};

template <class T, bool Flag = true>
class TmplDerived : public PlainBase {
public:
  T payload;
  TmplDerived(int t, T p) : PlainBase(t), payload(p) {}
  int score() const { return Flag ? tag + static_cast<int>(payload) : tag; }
};

// Dependent nested type: typename C::value_type
template <typename C>
typename C::value_type first_elem(const C& c) {
  return c[0];
}

// Namespace-scoped class template & static member per instantiation
namespace ns {
template <typename T>
struct Counter {
  static int count;
  T val;
  Counter(T v) : val(v) { count++; }
};
template <typename T>
int Counter<T>::count = 0;
}  // namespace ns

int main() {
  // Vec<int> with out-of-line defs, dynamic growth, RAII dtor, typename C::value_type
  {
    Vec<int> v;
    for (int i = 1; i <= 5; i++)
      v.push(i * 10);
    Vec<int>* vp = &v;  // verify identical cached type
    I(vp->size());
    I((*vp)[0]);
    I((*vp)[4]);
    I(first_elem(v));
    Vec<int> v2;
    v2 = v;
    I(v2.size());
    I(v2[3]);
  }
  I(vec_dtors);

  // Nested Vec<Pair<int, int>> with >> and shift operator x >> 1
  {
    Vec<Pair<int, int>> vp;
    vp.push(Pair<int, int>(3, 4));
    vp.push(Pair<int, int>(10, 20));
    I(vp.size());
    I(vp[0].first + vp[0].second);
    I(vp[1].first + vp[1].second);
    int shift_check = 32 >> 2;
    I(shift_check);
  }
  I(vec_dtors);

  // Default template args & non-type params (including expression with >>)
  Pair<int> dp(7, 8);
  I(dp.first + dp.second);

  FixedArr<int> fa;
  I(fa.length());
  for (int i = 0; i < 4; i++)
    fa[i] = i + 1;
  I(sum_fixed(fa));

  FixedArr<int, (16 >> 2) + 1> fb;
  I(fb.length());

  // Primary, explicit specialization Box<bool>, partial specialization Box<T*>
  Box<int> bi(42);
  Box<bool> bb(true);
  int target = 77;
  Box<int*> bp(&target);
  I(bi.kind());
  I(bi.get());
  I(bb.kind());
  I(bb.get());
  I(bp.kind());
  I(bp.get());

  // Template inheritance & virtual dispatch
  Derived<int> d(10, 5);
  Base<int>* bptr = &d;
  I(bptr->eval());
  ConcreteDerived cd(7);
  Base<int>* bptr2 = &cd;
  I(bptr2->eval());
  TmplDerived<int> td1(5, 8);
  TmplDerived<int, false> td2(5, 8);
  I(td1.score());
  I(td2.score());

  // Namespace-scoped class template & per-instantiation static member
  ns::Counter<int> c1(1);
  ns::Counter<int> c2(2);
  ns::Counter<double> c3(3.0);
  I(ns::Counter<int>::count);
  I(ns::Counter<double>::count);
  I(c1.val + c2.val + static_cast<int>(c3.val));

  NL;
  return 0;
}
