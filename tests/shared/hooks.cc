// a library's constructors run when it is loaded, its destructors when it is closed
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
extern "C" int puts(const char* s);

struct Object {
  Object() { puts("constructed"); }
  ~Object() { puts("destroyed"); }
};
static Object object;

__attribute__((constructor(200))) static void early() { puts("early"); }
