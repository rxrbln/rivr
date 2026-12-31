// x86-64 string, vector and x87 operations, text labels and read-only data
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// only: x86-64
// modes: obj jit
#include "tests/c/rt.h"

namespace {
asm(".pushsection .text\n"
    "identity: mov %edi, %eax\n"
    "return_here: ret\n"
    "privileged: rdmsr; wrmsr; mov %cr3, %r8; vmread %rcx, %rax; vmwrite %rax, %rcx; invlpg (%rax)\n"
    ".popsection\n"
    ".section .rodata\n"
    "raw: .byte 0x80, 0, 42\n"
    "message: .incbin \"tests/cxx/asm_x86_64.expect\"\n"
    ".text\n");
extern "C" int identity(int);
extern "C" unsigned char return_here[], privileged[], raw[], message[];
}  // namespace

using Quad = float __attribute__((vector_size(16)));

int main() {
  unsigned long src[] = {41, 42}, dst[3] = {};
  unsigned long *s = src, *d = dst, n = 2;
  asm volatile("rep movsq" : "+D"(d), "+S"(s), "+c"(n) : : "memory");
  n = 1;
  asm volatile("rep stosq" : "+D"(d), "+c"(n) : "a"(43ul) : "memory");
  if (n || d != dst + 3 || dst[0] != 41 || dst[1] != 42 || dst[2] != 43)
    return 1;
  unsigned short cw, after;
  asm volatile("fnstcw %0" : "=m"(cw));
  asm volatile("fldcw %0" : : "m"(cw));
  asm volatile("fnstcw %0" : "=m"(after));
  bool carry;
  int clear;
  asm volatile("stc" : "=@ccc"(carry), "=@ccnc"(clear));
  if (cw != after || !carry || clear)
    return 2;
  Quad a = {-2, -1, 3, 4}, b = {1, -3, -1, 2};
  if (__builtin_ia32_movmskps(__builtin_ia32_maxps(a, b)) != 2 ||
      __builtin_ia32_movmskps(__builtin_ia32_minps(a, b)) != 7)
    return 3;
  if (identity(42) != 42 || *return_here != 0xc3 || raw[0] != 128 || raw[1] || raw[2] != 42 || message[0] != 'O' || message[2] != '\n')
    return 4;
  // Read the encodings, never execute these instructions in userspace.
  const unsigned char expected[] = {0x0f, 0x32, 0x0f, 0x30, 0x41, 0x0f, 0x20, 0xd8, 0x0f, 0x78, 0xc8, 0x0f, 0x79, 0xc8, 0x0f, 0x01, 0x38};
  for (unsigned i = 0; i < sizeof expected; i++)
    if (privileged[i] != expected[i])
      return 5;
  putstr("OK\n");
}
