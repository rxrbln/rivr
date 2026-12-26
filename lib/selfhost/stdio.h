// rivr - C library of a rivr compiled by rivr (libc.cc): <stdio.h>
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <stdarg.h>
#include <stddef.h>
extern "C" {
struct FILE;
extern FILE *__stdin, *__stdout, *__stderr;
#define stdin __stdin
#define stdout __stdout
#define stderr __stderr
#define EOF (-1)
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
FILE* fopen(const char* path, const char* mode);
FILE* fdopen(int fd, const char* mode);
int fclose(FILE* f);
int fflush(FILE* f);
int ferror(FILE* f);
int fileno(FILE* f);
size_t fread(void* p, size_t size, size_t n, FILE* f);
size_t fwrite(const void* p, size_t size, size_t n, FILE* f);
// declared only, for <cstdio>
int fseek(FILE* f, long at, int how);
long ftell(FILE* f);
int fgetc(FILE* f);
int ungetc(int c, FILE* f);
int fputc(int c, FILE* f);
int fputs(const char* s, FILE* f);
int puts(const char* s);
int printf(const char* fmt, ...);
int fprintf(FILE* f, const char* fmt, ...);
int snprintf(char* p, size_t n, const char* fmt, ...);
int vfprintf(FILE* f, const char* fmt, va_list ap);
int vsnprintf(char* p, size_t n, const char* fmt, va_list ap);
int rename(const char* from, const char* to);
}
