// rivr - ELF64 little-endian x86-64 linker inputs (System V ABI)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "codegen/ldelf.h"

namespace ldelf {
namespace {
enum : u32 {
  ET_REL = 1,
  ET_DYN = 3,
  EM_X86_64 = 62,
  SHT_SYMTAB = 2,
  SHT_STRTAB = 3,
  SHT_RELA = 4,
  SHT_DYNAMIC = 6,
  SHT_NOTE = 7,
  SHT_NOBITS = 8,
  SHT_REL = 9,
  SHT_DYNSYM = 11,
  SHT_GROUP = 17,
  SHT_SYMTAB_SHNDX = 18,
  SHF_ALLOC = 2,
  SHF_COMPRESSED = 0x800,
  SHF_EXCLUDE = 0x80000000,
  SHN_LORESERVE = 0xff00,
  SHN_ABS = 0xfff1,
  SHN_COMMON = 0xfff2,
  SHN_XINDEX = 0xffff,
  GRP_COMDAT = 1,
  DT_SONAME = 14,
  EHDR = 64,
  SHDR = 64,
  SYM = 24,
  RELA = 24,
  DYN = 16
};

u16 half(const u8* p) { return (u16)getN(p, 2, false); }
u32 word(const u8* p) { return (u32)getN(p, 4, false); }
u64 wide(const u8* p) { return getN(p, 8, false); }

void object(const ld::Reader& f, Object& o) {
  o.name = f.path;
  o.archive = f.archive;
  const u8* h = f.at(0, EHDR);
  o.shared = half(h + 16) == ET_DYN;
  if (Name(f.bytes.data(), 7) != "\177ELF\2\1\1" || half(h + 18) != EM_X86_64 || (!o.shared && half(h + 16) != ET_REL) || word(h + 20) != 1 || half(h + 52) != EHDR || half(h + 58) != SHDR)
    f.error("expected an x86-64 ELF object or shared library");
  u64 off = wide(h + 40), n = half(h + 60);
  u32 names = half(h + 62);
  const u8* table = f.at(off, SHDR);
  if (!n)
    n = wide(table + 32);
  if (names == SHN_XINDEX)
    names = word(table + 40);
  if (off < EHDR || !n || n > UINT32_MAX || !names || names >= n || word(table + 4))
    f.error("invalid ELF section table");
  f.at(off, n * SHDR);
  auto header = [&](u32 i) { return table + (u64)i * SHDR; };
  auto entries = [&](u32 i, u32 size) {
    u64 len = o.sections[i].size;
    if (wide(header(i) + 56) != size || len % size || len / size > UINT32_MAX)
      f.error("invalid ELF table size");
    return (u32)(len / size);
  };
  auto string = [&](u32 i, u64 pos) {
    if (i >= n || o.sections[i].type != SHT_STRTAB || pos >= o.sections[i].size)
      f.error("invalid ELF string offset");
    const Section& s = o.sections[i];
    Name str((const char*)s.data + pos, (size_t)(s.size - pos));
    size_t end = str.find('\0');
    if (end == Name::npos)
      f.error("unterminated ELF string");
    return svSub(str, 0, end);
  };

  u32 symbols = 0, xindex = 0, versym = 0;
  o.sections.resize((u32)n);
  o.sections[0].discarded = true;
  for (u32 i = 1; i < n; i++) {
    const u8* p = header(i);
    Section& s = o.sections[i];
    s.type = word(p + 4);
    s.flags = wide(p + 8);
    s.size = wide(p + 32);
    s.align = wide(p + 48);
    if (!s.align)
      s.align = 1;
    if (!isPow2(s.align))
      f.error("invalid ELF section alignment");
    if (s.type != SHT_NOBITS)
      s.data = f.at(wide(p + 24), s.size);
    if (s.type == (o.shared ? SHT_DYNSYM : SHT_SYMTAB)) {
      if (symbols)
        f.error("multiple ELF symbol tables");
      symbols = i;
    }
    if (s.type == SHT_SYMTAB_SHNDX)
      xindex = i;
  }
  if (o.shared)
    o.soname = svSub(o.name, o.name.rfind('/') + 1);
  for (u32 i = 1; i < n; i++) {
    Section& s = o.sections[i];
    s.name = string(names, word(header(i)));
    s.discarded = o.shared || !(s.flags & SHF_ALLOC) || (s.flags & SHF_EXCLUDE) || s.type == SHT_NOTE || s.name == ".eh_frame" || svSub(s.name, 0, 6) == ".note.";
    if (!s.discarded && (s.flags & SHF_COMPRESSED))
      f.error("compressed ELF loadable section");
    if (o.shared && s.type == 0x6fffffff)  // SHT_GNU_versym
      versym = i;
    if (o.shared && s.type == 0x6ffffffd) {  // SHT_GNU_verdef
      for (u64 pos = 0;;) {
        if (s.size - pos < 20)
          f.error("truncated version definition");
        const u8* p = s.data + pos;
        u32 idx = half(p + 4), aux = word(p + 12), next = word(p + 16);
        if (half(p) != 1 || idx >= 0x8000 || aux < 20 || aux > s.size - pos - 8)
          f.error("invalid version definition");
        if (idx >= o.versions.n)
          o.versions.resize(idx + 1);
        o.versions[idx] = string(word(header(i) + 40), word(p + aux));
        if (!next)
          break;
        if (next < 20 || next > s.size - pos)
          f.error("invalid version offset");
        pos += next;
      }
    }
    if (o.shared && s.type == SHT_DYNAMIC) {
      u32 count = entries(i, DYN);
      for (u32 j = 0; j < count; j++) {
        const u8* p = s.data + (u64)j * DYN;
        if (!wide(p))
          break;
        if (wide(p) == DT_SONAME)
          o.soname = string(word(header(i) + 40), wide(p + 8));
      }
    }
  }

  if (o.shared && !symbols)
    f.error("missing dynamic symbol table");
  if (symbols) {
    u32 count = entries(symbols, SYM), strtab = word(header(symbols) + 40);
    if (!count || strtab >= n || o.sections[strtab].type != SHT_STRTAB)
      f.error("invalid ELF symbol table");
    if (xindex && (word(header(xindex) + 40) != symbols || entries(xindex, 4) != count))
      f.error("invalid ELF extended section indices");
    if (versym && (word(header(versym) + 40) != symbols || entries(versym, 2) != count))
      f.error("invalid ELF symbol versions");
    o.symbols.resize(count);
    for (u32 j = 0; j < count; j++) {
      const u8* p = o.sections[symbols].data + (u64)j * SYM;
      Symbol& s = o.symbols[j];
      s.name = string(strtab, word(p));
      s.bind = p[4] >> 4;
      s.type = p[4] & 15;
      s.visibility = p[5] & 3;
      s.value = wide(p + 8);
      s.size = wide(p + 16);
      u32 sec = half(p + 6);
      if (!j) {
        if (wide(p) || s.value || s.size)
          f.error("invalid ELF null symbol");
        s.absolute = true;
      } else if (o.shared) {
        s.imported = sec && s.bind && (s.visibility == 0 || s.visibility == 3);
        if (s.imported && versym) {
          u16 id = half(o.sections[versym].data + 2ull * j);
          // Unqualified references select only the default version.
          if (!id || (id & 0x8000))
            s.imported = false;
          else if (id > 1) {
            if (id >= o.versions.n || o.versions[id].empty())
              f.error("missing symbol version definition");
            s.version = id;
          }
        }
      } else if (sec == SHN_ABS)
        s.absolute = true;
      else if (sec == SHN_COMMON) {
        if (!isPow2(s.value))
          f.error("invalid ELF common alignment");
        s.common = true;
      } else if (sec) {
        if (sec == SHN_XINDEX && xindex)
          sec = word(o.sections[xindex].data + (u64)j * 4);
        else if (sec >= SHN_LORESERVE)
          f.error("invalid reserved ELF section index");
        if (!sec || sec >= n)
          f.error("invalid ELF symbol section");
        s.sec = &o.sections[sec];
      }
    }
  }
  if (o.shared)
    return;

  for (u32 i = 1; i < n; i++) {
    const Section& s = o.sections[i];
    if (s.type != SHT_GROUP && s.type != SHT_RELA && s.type != SHT_REL)
      continue;
    const u8* p = header(i);
    u32 info = word(p + 44);
    if (!symbols || word(p + 40) != symbols)
      f.error("invalid ELF symbol table reference");
    if (s.type == SHT_GROUP) {
      u32 count = entries(i, 4);
      if (!count || info >= o.symbols.n)
        f.error("invalid ELF section group");
      if (!(word(s.data) & GRP_COMDAT))
        continue;
      Name signature = o.symbols[info].name;
      for (u32 j = 1; j < count; j++) {
        u32 k = word(s.data + (u64)j * 4);
        if (!k || k >= n || signature.empty() || !o.sections[k].group.empty())
          f.error("invalid COMDAT member");
        o.sections[k].group = signature;
      }
      continue;
    }
    if (!info || info >= n)
      f.error("invalid ELF relocation section");
    Section& dst = o.sections[info];
    if (dst.discarded)
      continue;
    if (s.type != SHT_RELA)
      f.error("expected ELF64 RELA relocations");
    u32 count = entries(i, RELA);
    if (!dst.rels.n)
      dst.rels.reserve(count);
    for (u32 j = 0; j < count; j++) {
      const u8* r = s.data + (u64)j * RELA;
      u32 type = word(r + 8), sym = word(r + 12);
      if (!type)
        continue;
      if (sym >= o.symbols.n || wide(r) >= dst.size)
        f.error("invalid ELF relocation");
      dst.rels.push(Rel{wide(r), (i64)wide(r + 16), type, &o.symbols[sym]});
    }
  }
}
}  // namespace

void readInput(Name path, Name bytes, Vec<Object>& objects) {
  ld::Reader{path, bytes}.each(&objects, [](const ld::Reader& file, void* ctx) {
    object(file, static_cast<Vec<Object>*>(ctx)->add());
  });
}
}  // namespace ldelf
