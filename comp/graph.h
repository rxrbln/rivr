// rivr - dominators and dominator tree intervals of any directed graph
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "util.h"

// The IR's and the machine code's blocks and the reversed graph of the
// postdominators share this: nodes are 0 .. n-1, next(v, k) the k-th
// successor of v, GRAPH_END after the last, GRAPH_SKIP for none at k.
constexpr u32 GRAPH_END = ~0u, GRAPH_SKIP = ~1u;

// what one computation leaves for the queries
struct DomScratch {
  struct Node {
    u32 semi, anc, label, parent, pred;  // pred: head of the list of edges into it
  };
  struct Edge {
    u32 from, next;
  };
  struct Frame {
    u32 v, k, d;
  };
  Vec<u32> num, vertex, post;  // by node: DFS number (0: unreached); by number: node; postorder
  Vec<Node> node;
  Vec<Edge> edge;
  Vec<Frame> stack;
  u32 count = 0;  // reached nodes
  bool tree = false;
  u32 eval(u32 v);
  void solve(Vec<i32>& idom);
  void trim();
};
extern thread_local DomScratch domScratch;

// Immediate dominators by Semi-NCA (Georgiadis, Tarjan and Werneck, "Finding
// Dominators in Practice", ACM JEA 10, 2006): idom of the root is itself, -1 for
// unreached nodes. top(v): v is entered from the root as well (landing pads).
// domScratch keeps the postorder until the next call.
template <class Next, class Top>
void graphDominators(u32 n, u32 root, Next&& next, Top&& top, Vec<i32>& idom) {
  DomScratch& s = domScratch;
  s.num.assign(n, 0);
  s.vertex.resize(n + 1);
  s.node.resize(n + 1);
  s.post.clear();
  s.post.reserve(n);
  s.edge.clear();
  s.edge.push(DomScratch::Edge{0, 0});
  s.stack.clear();
  s.stack.reserve(n);
  s.tree = true;
  u32 N = 1, v = root, k = 0, d = 1;
  s.num[root] = 1;
  s.vertex[1] = root;
  s.node[0] = {};
  s.node[1] = DomScratch::Node{1, 0, 1, 0, 0};
  for (;;) {
    u32 w = next(v, k++);
    if (w == GRAPH_END) {
      s.post.push(v);
      if (!s.stack.n)
        break;
      DomScratch::Frame f = s.stack.back();
      s.stack.pop();
      v = f.v, k = f.k, d = f.d;
      continue;
    }
    if (w == GRAPH_SKIP)
      continue;
    if (u32 e = s.num[w]) {
      s.tree = false;
      s.edge.push(DomScratch::Edge{d, s.node[e].pred});
      s.node[e].pred = s.edge.n - 1;
      continue;
    }
    s.num[w] = ++N;
    s.vertex[N] = w;
    s.node[N] = DomScratch::Node{N, 0, N, d, 0};
    if (top(w)) {
      s.tree = false;
      s.edge.push(DomScratch::Edge{1, 0});
      s.node[N].pred = s.edge.n - 1;
    }
    s.stack.push(DomScratch::Frame{v, k, d});
    v = w, k = 0, d = N;
  }
  s.count = N;
  idom.assign(n, -1);
  s.solve(idom);
}

// Intervals of the tree of idom rooted at root: a dominates b where
// in[a] <= in[b] < out[a]; 0 for unreached nodes
void graphIntervals(const Vec<i32>& idom, u32 root, Vec<u32>& in, Vec<u32>& out);
