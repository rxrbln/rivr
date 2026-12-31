// rivr - <math.h>, the functions lib/math.rv's
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
extern "C" {
double fabs(double x);
float fabsf(float x);
double sqrt(double x);
float sqrtf(float x);
double floor(double x);
double ceil(double x);
double round(double x);
double trunc(double x);
double nearbyint(double x);
double rint(double x);
double fma(double x, double y, double z);
float fmaf(float x, float y, float z);
double fmod(double x, double y);
double ldexp(double x, int n);
double frexp(double x, int* e);
double nextafter(double x, double y);
}
#define HUGE_VAL __builtin_inf()
#define INFINITY __builtin_inff()
#define NAN __builtin_nanf("")
