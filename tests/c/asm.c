// only: x86-64 x32
// modes: obj jit
/* GNU extended inline assembly: barriers, symbolic names, constraints, clobbers, x86-64 ops */
#include <stdint.h>
#include "rt.h"

static uint64_t barrier(uint64_t x) {
  asm volatile("" : "+r"(x) : : "memory");
  return x;
}

static uint32_t bswap32_asm(uint32_t x) {
  asm("bswapl %0" : "+r"(x));
  return x;
}

static uint64_t bswap64_asm(uint64_t x) {
  __asm__("bswapq %[v]" : [v] "+r"(x));
  return x;
}

static uint64_t add_mul_asm(uint64_t a, uint64_t b) {
  uint64_t r;
  asm("movq %[a], %[r]\n\t"
      "addq %[b], %[r]\n\t"
      "addq $7, %[r]"
      : [r] "=&r"(r)
      : [a] "r"(a), [b] "r"(b)
      : "cc");
  return r;
}

static uint32_t rol32_asm(uint32_t x) {
  asm("roll $8, %0" : "+r"(x) : : "cc");
  return x;
}

static uint32_t bsf32_asm(uint32_t x) {
  uint32_t r;
  asm("bsfl %1, %0" : "=r"(r) : "r"(x) : "cc");
  return r;
}

static uint32_t bsr32_asm(uint32_t x) {
  uint32_t r;
  asm("bsrl %1, %0" : "=r"(r) : "r"(x) : "cc");
  return r;
}

static uint32_t xchg32_asm(uint32_t *p, uint32_t v) {
  asm volatile("xchgl %0, %1" : "+r"(v), "+m"(*p) : : "memory");
  return v;
}

static uint64_t rdtsc_asm(void) {
  uint32_t lo = 0, hi = 0;
  asm volatile("rdtsc" : "=a"(lo), "=d"(hi));
  return ((uint64_t)hi << 32) | lo;
}

static uint32_t cpuid_maxleaf(void) {
  uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;
  asm volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "0"(0));
  return eax;
}

static uint64_t mov_mem_asm(uint64_t *dst, const uint64_t *src) {
  uint64_t tmp;
  asm("movq %2, %0\n\t"
      "movq %0, %1"
      : "=&r"(tmp), "=m"(*dst)
      : "m"(*src));
  return tmp;
}

static uint64_t tied_free_asm(uint64_t a, uint64_t b) {
  uint64_t out;
  asm("addq %1, %0" : "=r"(out) : "r"(b), "0"(a) : "cc");
  return out;
}

int main(void) {
  asm volatile("nop; pause; mfence; lfence; sfence" ::: "memory");
  uint64_t s = 0x123456789abcdef0ull, d = 0;
  if (mov_mem_asm(&d, &s) != s || d != s)
    return 1;
  if (tied_free_asm(100, 23) != 123)
    return 2;
  I(barrier(42));
  I(bswap32_asm(0x12345678u));
  I(bswap64_asm(0x0102030405060708ull) == 0x0807060504030201ull);
  I(add_mul_asm(10, 25));
  I(rol32_asm(0x12345678u));
  I(bsf32_asm(0x00100000u));
  I(bsr32_asm(0x00100000u));
  uint32_t cell = 11;
  uint32_t old = xchg32_asm(&cell, 99);
  I(old * 100 + cell);
  uint64_t t1 = rdtsc_asm();
  uint64_t t2 = rdtsc_asm();
  I(t1 > 0 && t2 >= t1);
  I(cpuid_maxleaf() >= 1);
  NL;
  return 0;
}
