// rivr - basic containers, arena, string interning, diagnostics
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "util.h"
#include <cstdarg>

StrTab strtab;
Vec<SrcFile> srcFiles;

void fatal(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  fprintf(stderr, "rivr: ");
  vfprintf(stderr, fmt, ap);
  fputc('\n', stderr);
  va_end(ap);
  exit(1);
}

void errorAt(Loc l, const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  if (l.file < srcFiles.n) {
    SrcFile& f = srcFiles[l.file];
    fprintf(stderr, "%s:%u:%u: error: ", f.name, l.line, l.col);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    const char* p = f.text, *end = f.text + f.len;
    for (u32 line = 1; line < l.line && p < end; p++)
      if (*p == '\n') line++;
    const char* e = p;
    while (e < end && *e != '\n') e++;
    fprintf(stderr, "  %.*s\n  %*s^\n", (int)(e - p), p, (int)(l.col ? l.col - 1 : 0), "");
  } else {
    fprintf(stderr, "error: ");
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
  }
  va_end(ap);
  exit(1);
}

Arena::~Arena() {
  for (u32 i = dtors.n; i-- > 0;) dtors[i].fn(dtors[i].obj);
  while (head) { Chunk* n = head->next; free(head); head = n; }
}

void* Arena::alloc(size_t sz, size_t align) {
  if (head) {
    uintptr_t base = (uintptr_t)(head + 1);
    uintptr_t p = (base + head->used + align - 1) & ~(uintptr_t)(align - 1);
    if (p + sz <= base + head->size) { head->used = p + sz - base; return (void*)p; }
  }
  size_t csz = sz + align > 64 * 1024 ? sz + align : 64 * 1024;
  Chunk* c = (Chunk*)malloc(sizeof(Chunk) + csz);
  if (!c) fatal("out of memory");
  c->next = head; c->size = csz; c->used = 0;
  head = c;
  return alloc(sz, align);
}

static u32 fnv(const char* s, u32 len) {
  u32 h = 2166136261u;
  for (u32 i = 0; i < len; i++) h = (h ^ (u8)s[i]) * 16777619u;
  return h;
}

void StrTab::place(u32 id) {
  u32 mask = table.n - 1;
  for (u32 i = ents[id].hash & mask;; i = (i + 1) & mask)
    if (!table[i]) { table[i] = id + 1; return; }
}

Sym StrTab::intern(const char* s, u32 len) {
  if (!table.n) table.resize(1024);
  u32 h = fnv(s, len), mask = table.n - 1;
  for (u32 i = h & mask;; i = (i + 1) & mask) {
    u32 id = table[i];
    if (!id) break;
    Ent& e = ents[id - 1];
    if (e.hash == h && std::string_view(e.s, e.len) == std::string_view(s, len)) return id - 1;
  }
  char* c = (char*)mem.alloc(len + 1, 1);
  memcpy(c, s, len);
  c[len] = 0;
  ents.push(Ent{c, len, h});
  u32 id = ents.n - 1;
  if (ents.n * 2 > table.n) {
    u32 nt = table.n * 2;
    table.clear();
    table.resize(nt);
    for (u32 k = 0; k < ents.n; k++) place(k);
  } else {
    place(id);
  }
  return id;
}
