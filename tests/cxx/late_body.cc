// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: a member's body is instantiated when the classes it uses are complete
// flags: -std=c++17
#include "tests/c/rt.h"

template <class T>
struct Whole;
template <class T>
struct Store {
  int k;
  Store() : k(3) {}
  ~Store() { reset(); }
  void reset() { I(((Whole<T>&)*this).x); }
};
template <class T>
struct Mid : Store<T> {
  using Store<T>::Store;
};
template <class T>
struct Whole : Mid<T> {
  int x = 5;
};

template <class T>
struct Size {
  static constexpr int of() { return sizeof(T); }
  int a[of()];
};

// The implicit destructor of Tree uses Owner<Node> before Node is complete.
struct Node;
static int destroyed;
template <class T>
struct Owner {
  ~Owner() { destroyed += sizeof(T); }
};
struct Tree {
  Owner<Node> root;
};
struct Node {
  int data[3];
};

int main() {
  {
    Whole<int> w;
    I(w.k);
  }
  I(sizeof(Size<long long>) == 8 * sizeof(int));
  {
    Tree t;
  }
  NL;
  return destroyed != sizeof(Node);
}
