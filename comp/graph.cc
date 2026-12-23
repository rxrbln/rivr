// rivr - dominators and dominator tree intervals of any directed graph
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "graph.h"

DomScratch domScratch;

template <class T>
static void trimmed(Vec<T>& v) {
  trimVecRaw(v.raw(), sizeof(T), 16384);
}

void DomScratch::trim() {
  trimmed(num);
  trimmed(vertex);
  trimmed(post);
  trimmed(node);
  trimmed(edge);
  trimmed(stack);
}

// the smallest semidominator on the path of linked ancestors, compressed
u32 DomScratch::eval(u32 v) {
  if (node[node[v].anc].anc) {
    stack.clear();
    for (u32 u = v; node[node[u].anc].anc; u = node[u].anc)
      stack.push(Frame{u, 0, 0});
    while (stack.n) {
      Node &x = node[stack.back().v], &a = node[x.anc];
      stack.pop();
      if (a.label < x.label)
        x.label = a.label;
      x.anc = a.anc;
    }
  }
  return node[v].label;
}

void DomScratch::solve(Vec<i32>& idom) {
  for (u32 w = count; w >= 2 && !tree; w--) {
    Node& x = node[w];
    u32 sw = x.parent;
    for (u32 e = x.pred; e; e = edge[e].next) {
      u32 v = edge[e].from, u = v <= w ? v : eval(v);
      sw = u < sw ? u : sw;
    }
    x.semi = x.label = sw;
    x.anc = x.parent;
  }
  idom[vertex[1]] = (i32)vertex[1];
  for (u32 w = 2; w <= count; w++) {
    u32 d = node[w].parent;
    while (!tree && d > node[w].semi)
      d = node[d].parent;
    node[w].parent = d;
    idom[vertex[w]] = (i32)vertex[d];
  }
}

void graphIntervals(const Vec<i32>& idom, u32 root, Vec<u32>& in, Vec<u32>& out) {
  static Vec<i32> kid, sib;
  u32 n = idom.n, t = 0;
  in.assign(n, 0);
  out.assign(n, 0);
  kid.assign(n, -1);
  sib.resize(n);
  for (u32 v = 0; v < n; v++)
    if (idom[v] >= 0 && v != root) {
      sib[v] = kid[idom[v]];
      kid[idom[v]] = (i32)v;
    }
  // down to the next child, or up to the parent once there is none
  for (u32 v = root;;) {
    if (!in[v])
      in[v] = ++t;
    if (i32 c = kid[v]; c >= 0) {
      kid[v] = sib[c];
      v = (u32)c;
      continue;
    }
    out[v] = t + 1;
    if (v == root)
      break;
    v = (u32)idom[v];
  }
  trimmed(kid);
  trimmed(sib);
}
