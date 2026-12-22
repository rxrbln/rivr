// values clamped to k bits by their sign, as codecs write it, are minima and
// maxima (vector lanes in loops); not where the compare or the shift sees another value
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// codegen: x86-64 - bytes packuswb !pcmpgtd
// codegen: x86-64 - shorts packssdw !pcmpgtd
// codegen: x86-64 - plain packuswb !pcmpgtd
// codegen: x86-64 - plain2 packsswb !pcmpgtd
// codegen: x86-64 - toInts cvttps2dq
// codegen: arm64 - shorts smax.v
#include "rt.h"

typedef unsigned char u8;
static u8 u8of(int a) { return a & ~255 ? ~a >> 31 : a; }
static short s16of(int a) { return (a + 0x8000u) & ~65535 ? a >> 31 ^ 32767 : a; }
static int bitsOf(int a) { return a & ~1023 ? ~a >> 31 & 1023 : a; }
static int sbitsOf(int a) { return (a + 512u) & ~1023 ? a >> 31 ^ 511 : a; }
void bytes(u8* restrict d, const short* restrict s, int n) {
  for (int i = 0; i < n; i++)
    d[i] = u8of((s[i] + 32) >> 6);
}
void shorts(short* restrict d, const int* restrict s, int n) {
  for (int i = 0; i < n; i++)
    d[i] = s16of((s[i] + 32) >> 6);
}
void tens(unsigned short* restrict d, const int* restrict s, int n) {
  for (int i = 0; i < n; i++)
    d[i] = bitsOf((s[i] + 32) >> 6);
}
void plain(u8* restrict d, const short* restrict s, int n) {
  for (int i = 0; i < n; i++) {
    int v = (s[i] + 32) >> 6;
    d[i] = v < 0 ? 0 : v > 255 ? 255 : v;
  }
}
void plain2(signed char* restrict d, const int* restrict s, int n) {
  for (int i = 0; i < n; i++)
    d[i] = s[i] > 127 ? 127 : s[i] < -128 ? -128 : s[i];
}
// other values: of 64 bits seen in 32, of 32 seen in 16, an int's bits outside the clamp
long long wide(long long a) { return (unsigned)a > 255 ? ~(int)a >> 31 & 255 : a; }
int narrow(int a) { return (short)a & ~255 ? ~a >> 31 & 255 : (short)a; }
int whole(int a) { return a & ~255 ? ~a >> 31 : a; }
int sign8(int a) { return a & ~255 ? ~a >> 31 & 255 : (signed char)a; }
int shift(int a) { return a & ~255 ? ~a >> 8 & 255 : a; }
void toInts(int* restrict d, const float* restrict s, int n) {
  for (int i = 0; i < n; i++)
    d[i] = (int)(s[i] * 1.5f);
}

int main(void) {
  static const int v[] = {0, 1, -1, 127, 128, 255, 256, 257, -255, -256, 511, 512, -512, -513, 1023, 1024, 32767, 32768, -32768, -32769, 65535, 65536, 65792, 2147483647, -2147483647 - 1};
  enum { N = sizeof v / sizeof *v };
  int big[N * 3];
  short half[N * 3], sh[N * 3];
  u8 by[N * 3], pl[N * 3];
  signed char sc[N * 3];
  unsigned short te[N * 3];
  float f[N * 3];
  int in[N * 3];
  for (int i = 0; i < N; i++) {
    I(u8of(v[i])); I(s16of(v[i])); I(bitsOf(v[i])); I(sbitsOf(v[i]));
    I(wide(v[i])); I(wide(v[i] + (3ll << 32))); I(narrow(v[i])); I(whole(v[i])); I(sign8(v[i])); I(shift(v[i])); NL;
  }
  for (int i = 0; i < N * 3; i++) {
    big[i] = (int)((unsigned)v[i % N] * (1u + 63u * (i / N)));
    half[i] = (short)big[i];
    f[i] = (float)(i - N) * 1234.7f;
  }
  bytes(by, half, N * 3);
  shorts(sh, big, N * 3);
  tens(te, big, N * 3);
  toInts(in, f, N * 3);
  plain(pl, half, N * 3);
  plain2(sc, big, N * 3);
  for (int i = 0; i < N * 3; i++) {
    I(by[i]); I(sh[i]); I(te[i]); I(in[i]); I(pl[i]); I(sc[i]); NL;
  }
  return 0;
}
