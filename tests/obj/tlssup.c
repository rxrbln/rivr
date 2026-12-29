/* what Microsoft's C runtime has for the thread-local variables of objects (PE format, 6.7)
   Copyright (C) 2026 René Rebe <rene@exactco.de>
   SPDX-License-Identifier: GPL-2.0-only */
unsigned _tls_index;
__attribute__((section(".tls"))) char _tls_start = 0;
__attribute__((section(".tls$ZZZ"))) char _tls_end = 0;
const struct {
  void *start, *end;
  unsigned* index;
  void* callbacks;
  unsigned zeroed, flags;
} _tls_used = {&_tls_start, &_tls_end, &_tls_index, 0, 0, 0};
