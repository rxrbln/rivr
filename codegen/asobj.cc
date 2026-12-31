// rivr - x86 assembler output, Microsoft PE/COFF and System V ELF
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "codegen/asm.h"
#include "codegen/peformat.h"

namespace asx {
namespace {
void coffObject(Assembly& a, Vec<u8>& file) {
  using namespace pe;
  if (a.sections.n > 0x7fff)
    fatal("as: too many COFF sections");
  const u32 SYMBOL_BYTES = 18;
  Vec<u8> strings, syms;
  put32(strings, 0);
  for (auto& s : a.symbols)
    if (!s.name.empty() && !s.constant) {
      s.idx = syms.n / SYMBOL_BYTES;
      if (s.name.size() <= NAME_BYTES) {
        putStr(syms, s.name);
        putPad(syms, NAME_BYTES - s.name.size());
      } else {
        put32(syms, 0);
        put32(syms, putZStr(strings, s.name));
      }
      put32(syms, s.value);
      put16(syms, s.section);
      put16(syms, s.fn ? 32 : 0);
      syms.push((u8)(s.global || !s.section ? 2 : 3));
      syms.push((u8)0);
    }
  const u32 header = 20;
  put16(file, 0x8664);
  put16(file, a.sections.n - 1);
  put32(file, 0);
  put32(file, 0);
  put32(file, syms.n / SYMBOL_BYTES);
  put32(file, 0);
  padTo(file, header + SECT_HEADER * (a.sections.n - 1));
  for (u32 i = 1; i < a.sections.n; i++) {
    auto& s = a.sections[i];
    if (s.name.size() > NAME_BYTES || s.align > 8192 || s.rel.n >= RELOCS_MAX)
      fatal("as: COFF section exceeds supported limits");
    u8* h = file.p + header + SECT_HEADER * (i - 1);
    memcpy(h, s.name.data(), s.name.size());
    setN(h + 16, s.data.n, 4, false);
    u32 flags = SCN_READ | (s.exec ? SCN_EXEC | SCN_CODE : s.bss ? SCN_BSS
                                                                 : SCN_DATA);
    if (s.write)
      flags |= SCN_WRITE;
    u32 align = 1;
    for (u32 n = s.align; n > 1; n >>= 1)
      align++;
    setN(h + 36, flags | align * SCN_ALIGN, 4, false);
    if (s.data.n && !s.bss)
      setN(h + 20, file.n, 4, false);
    if (s.rel.n) {
      setN(h + 24, file.n + s.data.n, 4, false);
      setN(h + 32, s.rel.n, 2, false);
    }
    if (!s.bss)
      appendBytes(file, s.data);
    for (auto& r : s.rel) {
      if (r.width != 4 && (r.width != 8 || r.pc))
        fatal("as: unsupported COFF relocation width");
      put32(file, r.at);
      put32(file, a.symbols[r.sym].idx);
      put16(file, r.pc ? 4 : r.width == 8 ? REL_ADDR64
                                          : REL_ADDR32);
    }
  }
  setN(file.p + 8, file.n, 4, false);
  setN(strings.p, strings.n, 4, false);
  appendBytes(file, syms);
  appendBytes(file, strings);
}

void elfObject(Assembly& a, Vec<u8>& file) {
  Vec<u8> names, str, syms, headers;
  names.push((u8)0);
  str.push((u8)0);
  u32 word = a.small ? 4 : 8, head = a.small ? 52 : 64, sh = a.small ? 40 : 64, sz = a.small ? 16 : 24;
  padTo(file, head);
  padTo(headers, sh);
  padTo(syms, sz);
  auto num = [&](Vec<u8>& out, u64 v) { putN(out, v, word, false); };
  u32 first = 1;
  for (bool global : {false, true})
    for (auto& s : a.symbols) {
      if (s.name.empty() || s.constant || global != (s.global || !s.section))
        continue;
      if (!global)
        first++;
      s.idx = syms.n / sz;
      put32(syms, putZStr(str, s.name));
      if (a.small) {
        num(syms, s.value);
        num(syms, s.size);
      }
      put16(syms, (global ? 16 : 0) | (s.fn ? 2 : 0));
      put16(syms, s.section);
      if (!a.small) {
        num(syms, s.value);
        num(syms, s.size);
      }
    }
  auto section = [&](Text name, u32 type, u32 flags, u32 align, const Vec<u8>& bytes, u32 link = 0, u32 info = 0, u32 ent = 0) {
    padTo(file, alignUp(file.n, align));
    put32(headers, putZStr(names, name));
    put32(headers, type);
    num(headers, flags);
    num(headers, 0);
    num(headers, file.n);
    num(headers, bytes.n);
    put32(headers, link);
    put32(headers, info);
    num(headers, align);
    num(headers, ent);
    if (type != 8)
      appendBytes(file, bytes);
  };
  u32 symtab = a.sections.n;
  for (u32 i = 1; i < a.sections.n; i++) {
    auto& s = a.sections[i];
    if (s.rel.n)
      symtab++;
    section(s.name, s.bss ? 8 : 1, 2 | (s.exec ? 4 : 0) | (s.write ? 1 : 0), s.align, s.data);
  }
  for (u32 i = 1; i < a.sections.n; i++) {
    auto& s = a.sections[i];
    if (!s.rel.n)
      continue;
    Vec<u8> rel;
    for (const auto& r : s.rel) {
      u32 index = a.symbols[r.sym].idx;
      num(rel, r.at);
      if (a.small) {
        if (r.width > 4)
          fatal("as: unsupported ELF32 relocation");
        put32(rel, (index << 8) + (r.width == 1 ? 22 : r.width == 2 ? 20
                                                                    : 1) +
                       r.pc);
      } else {
        put32(rel, r.width == 8 ? (r.pc ? 24 : 1) : r.width == 4 ? (r.pc ? 2 : 10)
                                                                 : (r.width == 2 ? 12 : 14) + r.pc);
        put32(rel, index);
        put64(rel, r.add);
      }
    }
    section(StrBuf().put(a.small ? ".rel" : ".rela").put(s.name).sv(), a.small ? 9 : 4, 0x40, word, rel, symtab, i, a.small ? 8 : 24);
  }
  section(".symtab", 2, 0, word, syms, symtab + 1, first, sz);
  section(".strtab", 3, 0, 1, str);
  section(".shstrtab", 3, 0, 1, names);
  padTo(file, alignUp(file.n, word));
  if (headers.n / sh >= 0xff00)
    fatal("as: too many ELF sections");
  u8* h = file.p;
  setN(h, 0x464c457f, 4, false);
  h[4] = a.small ? 1 : 2;
  h[5] = h[6] = 1;
  h[16] = 1;
  h[18] = a.small ? 3 : 62;
  h[20] = 1;
  setN(h + 24 + word * 2, file.n, word, false);
  h[head - 12] = head;
  h[head - 6] = sh;
  setN(h + head - 4, headers.n / sh, 2, false);
  setN(h + head - 2, headers.n / sh - 1, 2, false);
  appendBytes(file, headers);
}
}  // namespace
void Assembly::object(Vec<u8>& file) {
  if (coff)
    coffObject(*this, file);
  else
    elfObject(*this, file);
}
}  // namespace asx
