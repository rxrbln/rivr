// arrays that end the loop over them: its first steps, copied ahead of a vector
// loop, give no warning about elements the program never reads
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// modes: ext
#include "rt.h"

static const char *names[] = { "a", 0 };
static const char *const fixed[] = { "a", "b", "c", 0 };
static int counts[3] = { 1, 1, 0 };

static int len(const char *const *l) {
  int n = 0;
  while (l[n])
    n++;
  return n;
}
static int ones(const int *l) {
  int n = 0;
  while (l[n])
    n++;
  return n;
}

int main(int argc, char **argv) {
  names[0] = argv[0];
  counts[0] = argc;
  I(len(names));
  I(len(fixed));
  I(ones(counts));
  NL;
  return 0;
}
