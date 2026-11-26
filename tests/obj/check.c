// rivr - freestanding C caller of tests/obj/lib.rv for every target:
// exits with the number of the first failing check, 0 when all pass
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

long long add3(long long a, long long b, long long c);
long long widen(int k);
long long widenu(unsigned k);
int lowbyte(unsigned char c, short s);
long long pick(_Bool b, long long x, long long y);
double scale(double x, float y, int k);
long long sum(const long long* p, long long n);
unsigned char nth(long long k);
struct Rec { unsigned char a; unsigned long long b; unsigned short c; unsigned char d[3]; int e; };
long long rec(struct Rec* r);
extern long long total;
long long addTotal(long long v);

// a value the compiler cannot see, so arguments really pass in registers
static volatile int opaque = 1;

int check(void) {
  long long a[5] = {1, 2, 3, 4, 5};
  int k = opaque;
  if (add3(1, -2, 40 * k) != 39) return 1;
  if (widen(-5 * k) != -5) return 2;
  if (widenu(0xfffffffbu * k) != 4294967291ll) return 3;
  if (lowbyte(200 * k, -300 * k) != -100) return 4;
  if (pick(k, 7, 8) != 7 || pick(!k, 7, 8) != 8) return 5;
  if (scale(1.5, 2.0f, -3 * k) != 0.0) return 6;
  if (sum(a, 5) != 15) return 7;
  if (nth(2 * k) != 'v') return 8;
  // fields one by one: an aggregate initializer may call memset
  struct Rec r;
  r.a = 3 * k; r.b = 40; r.c = 5; r.d[2] = 7; r.e = 0;
  if (rec(&r) != 3 + 40 + 5000 + 700000 || r.e != 6) return 9;
  if (total != 5 || addTotal(10 * k) != 15) return 10;
  total = 100;
  if (addTotal(1) != 101) return 11;
  return 0;
}

// process entry: call check, exit with its result
#if defined(__x86_64__)
__asm__(".globl _start\n_start:\n call check\n mov %eax, %edi\n mov $60, %eax\n syscall\n");
#elif defined(__aarch64__)
__asm__(".globl _start\n_start:\n bl check\n mov x8, #93\n svc #0\n");
#elif defined(__riscv)
__asm__(".globl _start\n_start:\n call check\n li a7, 93\n ecall\n");
#elif defined(__powerpc64__)
// C code addresses data through the TOC pointer r2
__asm__(".globl _start\n_start:\n bl 1f\n1: mflr 12\n addis 2, 12, .TOC.-1b@ha\n addi 2, 2, .TOC.-1b@l\n"
        " stdu 1, -32(1)\n bl check\n nop\n li 0, 1\n sc\n");
#elif defined(__powerpc__)
__asm__(".globl _start\n_start:\n stwu 1, -16(1)\n bl check\n li 0, 1\n sc\n");
#endif
