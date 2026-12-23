// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// Sign tests, character sets, selections, bit fields, remainders and shifts in
// the short forms the optimizer and the expansions give them, at boundary values.
#include "rt.h"
typedef unsigned u;
typedef long long ll;
typedef unsigned long long ull;

#define N(a) (int)(sizeof(a) / sizeof *(a))
static const u v[] = {0, 1, 2, 3, 5, 7, 8, 9, 10, 13, 15, 16, 31, 32, 33, 48, 57, 63, 64, 97, 100, 111, 117, 127, 128, 255, 256,
                      1023, 1024, 2047, 2048, 32767, 32768, 65535, 65536, 0x7ffffffe, 0x7fffffff, 0x80000000, 0x80000001,
                      0xaaaaaaab, 0xffff8000, 0xfffffc00, 0xffffff80, 0xfffffff0, 0xfffffff8, 0xfffffffd, 0xfffffffe, 0xffffffff};
static u h;
static void mix(u x) { h = (h ^ x) * 16777619u; }

#define F static __attribute__((noinline))
#define ONE(X) \
	X(both_neg, (int)x < 0 && (int)y < 0) X(any_neg, (int)x < 0 || (int)y < 0) X(none_neg, (int)x >= 0 && (int)y >= 0) \
	X(not_both, (int)x >= 0 || (int)y >= 0) X(mixed, (int)x < 0 && (int)y >= 0) X(bit_both, (x & 8) && (y & 8)) \
	X(bit_any, (x & 8) || (y & 8)) X(bit_mixed, (x & 8) && !(y & 8)) X(sign_low, (int)x < 0 && (x & 1)) \
	X(space, x == ' ' || x == '\t' || x == '\n' || x == '\r') X(vowel, x == 'a' || x == 'e' || x == 'i' || x == 'o' || x == 'u') \
	X(digit, x - '0' <= 9 || x == 'a' || x == 63) X(ends, x == 0 || x == ~0u || x == 0x80000000u) X(either0, x == 0 || y == 0) \
	X(is_neg, (int)x < 0) X(nonneg, (int)x >= 0) X(bit_mask, -((x >> 5) & 1)) X(top_mask, -(x >> 31 & 1)) \
	X(sext11, (int)((x & 0x7ff) ^ 0x400) - 0x400) X(sext1, (int)((x & 1) ^ 1) - 1) X(sext31, (int)((x & 0x7fffffff) ^ 0x40000000) - 0x40000000) \
	X(clear, x - (x & y)) X(clear15, x - (x & 15)) X(floor16, x - x % 16 + y % 16) X(fields, (x & ~0xff0u) + (y & 0xff0)) \
	X(rem2, (int)x % 2 == 1) X(rem2m, (int)x % 2 == -1) X(rem8, (int)x % 8 == 5) X(rem8m, (int)x % 8 != -3) X(rem_out, (int)x % 8 == 8) \
	X(rem_top, (int)x % (int)0x80000000 == 5) X(rem3, (int)x % 3 == 0) X(rem10, x % 10 == 0) X(rem100, (int)x % 100 != 0) \
	X(minus, y ? -x : x) X(pick, (int)x < (int)y ? x : y) X(pick_max, x > y ? x : y) X(absolute, (int)x < 0 ? -x : x) \
	X(negabs, (int)x < 0 ? x : -x) X(diff, x > y ? x - y : y - x) X(sat, x > y ? x - y : 0) X(clip, (int)x < 0 ? 0 : (int)x > 255 ? 255 : x) \
	X(clip_to, (int)x < -(int)(y & 255) ? -(y & 255) : (int)x > (int)(y & 255) ? (y & 255) : x) X(step, (int)x < (int)y ? x + 1 : x) \
	X(sign_of, ((int)x > 0) - ((int)x < 0)) X(order, (x > y) - (x < y)) X(parity, __builtin_parity(x)) X(parityll, __builtin_parityll((ull)x << 32 | y)) \
	X(ones, __builtin_popcount(x)) X(ctz, __builtin_ctz(x | 256)) X(clz, __builtin_clz(x | 1)) X(ffs, __builtin_ffs(x))
#define DEF(name, e) F u name(u x, u y) { return e; }
ONE(DEF)

F int mul_uu(u x, u y, u* r) { return __builtin_mul_overflow(x, y, r); }
F int mul_us(u x, u y, int* r) { return __builtin_mul_overflow(x, y, r); }
F int mul_ul(u x, u y, ll* r) { return __builtin_mul_overflow(x, y, r); }
F int mul_uh(u x, u y, short* r) { return __builtin_mul_overflow(x, y, r); }
F int mul_ss(int x, int y, u* r) { return __builtin_mul_overflow(x, y, r); }
F int mul_64(ull x, ull y, ull* r) { return __builtin_mul_overflow(x, y, r); }
F ull shl64(ull x, int n) { return x << n; }
F ull shr64(ull x, int n) { return x >> n; }
F ll sar64(ll x, int n) { return x >> n; }
F int neg64(ll x, ll y) { return x < 0 && y < 0; }
F int lt64(ll x, ll y) { return x < y; }
F ll abs64(ll x) { return x < 0 ? -x : x; }
F int rem64(ll x) { return (x % 16 == 3) + 2 * (x % 16 == -3) + 4 * (x % 6 == 0); }
F int bit64(ull x) { return (x & 1ull << 40) && (x & 1ull << 3); }

// the same class of characters by returns, a switch and a loop
F int by_returns(int c) {
	if (c == ' ')
		return 1;
	if (c >= 9 && c <= 13 && c != 11)
		return 1;
	return 0;
}
F int by_switch(int c) {
	switch (c) {
	case ' ': case '\t': case '\n': case '\f': case '\r': return 1;
	}
	return 0;
}
F int words(const char* s) {
	int n = 0, in = 0;
	for (; *s; s++) {
		int sp = *s == ' ' || *s == '\t' || *s == '\n' || *s == '\r';
		n += !sp && !in;
		in = !sp;
	}
	return n;
}

int main(void) {
#define RUN(name, e) \
	h = 2166136261u; \
	for (int i = 0; i < N(v); i++) \
		for (int j = 0; j < N(v); j++) \
			mix(name(v[i], v[j])); \
	U(h);
	ONE(RUN)
	NL;
	h = 2166136261u;
	for (int i = 0; i < N(v); i++)
		for (int j = 0; j < N(v); j++) {
			u r;
			int s;
			ll l;
			short t;
			ull q, a = (ull)v[i] << 32 | v[j], b = (ull)v[j] << 32 | v[i];
			mix(mul_uu(v[i], v[j], &r)), mix(r);
			mix(mul_us(v[i], v[j], &s)), mix(s);
			mix(mul_ul(v[i], v[j], &l)), mix(l), mix(l >> 32);
			mix(mul_uh(v[i], v[j], &t)), mix(t);
			mix(mul_ss(v[i], v[j], &r)), mix(r);
			mix(mul_64(a, v[j], &q)), mix(q), mix(q >> 32);
			mix(neg64(a, b)), mix(lt64(a, b)), mix(bit64(a)), mix(rem64(a));
			l = abs64(a == 1ull << 63 ? 1 : a);
			mix(l), mix(l >> 32);
		}
	U(h);
	for (int n = 0; n < 64; n++) {
		ull x = shl64(0x123456789abcdefull, n), y = shr64(0xfedcba9876543210ull, n), z = sar64(0xfedcba9876543210ull, n);
		mix(x), mix(x >> 32), mix(y), mix(y >> 32), mix(z), mix(z >> 32);
	}
	U(h);
	int c, a = 0, b = 0;
	for (c = -70; c < 300; c++)
		a += by_returns(c) * (c + 100), b += by_switch(c) * (c + 100);
	I(a); I(b); I(words(" one two\tthree\r\nfour  "));
	NL;
	return 0;
}
