/* old-style definitions that knr.c calls
   Copyright (C) 2026 René Rebe <rene@exactco.de>
   SPDX-License-Identifier: GPL-2.0-only */
int other(c, f, n) char c; float f; long n; { return c * 100 + (int)(f * 10) + (int)n; }
int narrow(char, short, float);
int narrow(c, s, f) char c; short s; float f; { return c * s + (int)(f * 4); }
