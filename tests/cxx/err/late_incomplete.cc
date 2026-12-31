// error: the type Node is incomplete here
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
struct Node;
template <class T>
struct Owner {
  ~Owner() { static_assert(sizeof(T) > 0, "incomplete object"); }
};
int main() {
  Owner<Node> owner;
  return 0;
}
