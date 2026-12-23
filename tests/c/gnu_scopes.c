// GNU C: cleanup, __label__, __auto_type; digraphs, names with \u, comments
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
%:include "rt.h"

#define max(a, b)        \
  ({                     \
    __auto_type _a = (a); \
    __auto_type _b = (b); \
    _a > _b ? _a : _b;   \
  })
#define find(v, n, x)              \
  ({                               \
    __label__ out;                 \
    int _r = -1;                   \
    for (int _i = 0; _i < n; _i++) \
      if (v[_i] == x) {            \
        _r = _i;                   \
        goto out;                  \
      }                            \
  out:                             \
    _r;                            \
  })
#define cat(a, b) a %:%: b
#define str(x) %:x

static int depth;
static void done(int* p) { I(*p); depth--; }
static void freep(void* p) { I(**(int**)p); }

static int early(int k) {
  int a __attribute__((cleanup(done))) = 1;
  depth++;
  if (k == 0)
    return depth + a;
  __attribute__((cleanup(done))) int b = 2;
  for (int i = 0; i < 3; i++) {
    int c __attribute__((__cleanup__(done))) = 10 + i;
    if (i == k)
      continue;
    if (i == 2)
      goto out;
    c += 5;
  }
out:
  b++;
  return depth;
}

int main(void) <%
  int v<:3:> = <%4, 5, 6%>;
  int \u00e9t\u00E9 = 7;
  char dig[] = str(<:);
  I(max(3, max(2, max(5, 4))));
  putd(max(1.5, 1));
  I(find(v, 3, 5) * 10 + find(v, 3, 6));
  I(été);
  I(cat(été, ));
  I(sizeof dig);
  NL;
  I(early(0));
  I(early(1));
  I(early(5));
  I(depth);
  int n = 3;
  int* q __attribute__((cleanup(freep))) = &n;
  __auto_type big = 1ll << 40;
  I(sizeof big);
  _Float32 f = 1.5f;
  _Float64 d = f;
  putd(d);
  __complex double z = 2.5;
  __imag z = 4;
  putd(__real z + __imag z);
  NL;
  return 0;
%>
