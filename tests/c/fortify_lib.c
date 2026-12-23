// the library of fortify.c
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
int checks;

int puts(const char *s) {
  int n = 0;
  while (s[n])
    n++;
  return n;
}

void *memcpy(void *d, const void *s, __SIZE_TYPE__ n) {
  char *p = d;
  for (const char *q = s; n--;)
    *p++ = *q++;
  return d;
}

void *memset(void *d, int c, __SIZE_TYPE__ n) {
  for (char *p = d; n--;)
    *p++ = c;
  return d;
}

void *__memcpy_chk(void *d, const void *s, __SIZE_TYPE__ n, __SIZE_TYPE__ size) {
  checks += n <= size;
  return memcpy(d, s, n);
}

void *__memset_chk(void *d, int c, __SIZE_TYPE__ n, __SIZE_TYPE__ size) {
  checks += n <= size;
  return memset(d, c, n);
}
