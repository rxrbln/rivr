// rivr - <stdlib.h>
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <stddef.h>
extern "C" {
void* malloc(size_t n);
void* calloc(size_t n, size_t size);
void* realloc(void* p, size_t n);
void free(void* p);
void abort() __attribute__((noreturn));
void exit(int code) __attribute__((noreturn));
int abs(int x);
char* getenv(const char* name);
char* realpath(const char* path, char* out);
double strtod(const char* s, char** end);
float strtof(const char* s, char** end);
long strtol(const char* s, char** end, int base);
unsigned long strtoul(const char* s, char** end, int base);
long long strtoll(const char* s, char** end, int base);
unsigned long long strtoull(const char* s, char** end, int base);
// declared only, for <cstdlib>
void qsort(void* p, size_t n, size_t size, int (*less)(const void*, const void*));
}
