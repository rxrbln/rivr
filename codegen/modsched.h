// rivr - modulo scheduling core shared by the software pipeliners
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "comp/util.h"

// Iterative modulo scheduling (Rau, "Iterative Modulo Scheduling", MICRO
// 1994) of n nodes at initiation interval II: the earliest times are the
// longest paths over the dependences (fields from, to, lat, dist) with
// weights lat - II * dist; in order of them each node takes the first time
// from its earliest one, within the bounds its scheduled neighbours set,
// whose row (time mod II) the target's resources allow: fits(row, node)
// asks, take(row, node) books it. False for a recurrence beyond II or a
// node without a time; else t holds the times.
template <class Dep, class Fits, class Take>
bool moduloSchedule(u32 n, const Vec<Dep>& deps, u32 II, Fits fits, Take take, Vec<i64>& t) {
  if (!II)
    return false;
  Vec<i64> est;
  est.resize(n);
  est.fill(0);
  for (u32 it = 0;; it++) {
    bool ch = false;
    for (const Dep& d : deps) {
      i64 x = est[d.from] + d.lat - (i64)II * d.dist;
      if (x > est[d.to]) {
        est[d.to] = x;
        ch = true;
      }
    }
    if (!ch)
      break;
    if (it >= n)
      return false;
  }
  Vec<u32> order;
  for (u32 j = 0; j < n; j++)
    order.push(j);
  msort(order, [&](u32 a, u32 b) { return est[a] < est[b] || (est[a] == est[b] && a < b); });
  const i64 NONE = INT64_MIN;
  t.resize(n);
  t.fill(NONE);
  for (u32 u : order) {
    i64 lo = est[u], hi = INT64_MAX;
    for (const Dep& d : deps) {
      if (d.to == u && t[d.from] != NONE) {
        i64 v = t[d.from] + d.lat - (i64)II * d.dist;
        if (v > lo)
          lo = v;
      }
      if (d.from == u && t[d.to] != NONE) {
        i64 v = t[d.to] - d.lat + (i64)II * d.dist;
        if (v < hi)
          hi = v;
      }
    }
    bool placed = false;
    for (i64 x = lo; x < lo + (i64)II && x <= hi && !placed; x++) {
      u32 row = (u32)(((x % (i64)II) + II) % II);
      if (!fits(row, u))
        continue;
      take(row, u);
      t[u] = x;
      placed = true;
    }
    if (!placed)
      return false;
  }
  return true;
}
