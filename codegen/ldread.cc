// rivr - x86-64 COFF objects and regular archives (Microsoft PE/COFF specification)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "codegen/ld.h"
#include "codegen/peformat.h"

namespace ld {
namespace {
using namespace pe;
enum : u32 {
  HEADER = 20,
  SYMBOL = 18,
  STATIC = 3,
  WEAK = 105,
  ASSOCIATIVE = 5
};

u32 word(const u8* p) { return (u32)getN(p, 4, false); }
u16 half(const u8* p) { return (u16)getN(p, 2, false); }
Name shortName(const u8* p) {
  Name s((const char*)p, NAME_BYTES);
  return svSub(s, 0, s.find('\0'));
}

}  // namespace

void readCoffObject(const Reader& file, Object& o) {
  o.name = file.path;
  o.archive = file.archive;
  const u8* h = file.at(0, HEADER);
  if (half(h) != 0x8664 || half(h + 16))
    file.error("expected an x86-64 COFF object");
  u32 ns = half(h + 2), off = word(h + 8), n = word(h + 12);
  const u8* sections = file.at(HEADER, ns * SECT_HEADER);
  u64 symBytes = (u64)n * SYMBOL;
  const u8* syms = file.at(off, symBytes);
  Name strings;
  if (off) {
    u64 pos = off + symBytes;
    u32 size = word(file.at(pos, 4));
    if (size < 4)
      file.error("invalid COFF string table");
    strings = Name((const char*)file.at(pos, size), size);
  } else if (n)
    file.error("missing COFF symbols");
  auto longName = [&](u32 pos) {
    if (pos < 4 || pos >= strings.size())
      file.error("invalid COFF name offset");
    Name s = svSub(strings, pos);
    size_t end = s.find('\0');
    if (end == Name::npos)
      file.error("unterminated COFF name");
    return svSub(s, 0, end);
  };

  o.sections.resize(ns);
  o.symbols.resize(n);
  for (u32 i = 0; i < n;) {
    const u8* p = syms + (u64)i * SYMBOL;
    Symbol& s = o.symbols[i++];
    s.name = word(p) ? shortName(p) : longName(word(p + 4));
    s.value = word(p + 8);
    u32 sec = half(p + 12);
    s.sec = sec >= 0xfffe ? (i32)sec - 65536 : (i32)sec;
    s.storage = p[16];
    u32 aux = p[17];
    if (aux > n - i || s.sec > (i32)ns)
      file.error("invalid COFF symbol");
    const u8* a = p + SYMBOL;
    if (s.storage == WEAK) {
      if (aux != 1 || word(a) >= n)
        file.error("invalid weak external");
      s.fallback = word(a);
    } else if (s.storage == STATIC && s.sec > 0 && aux && !s.value && !half(p + 14)) {
      Section& t = o.sections[sec - 1];
      if (t.selection)
        file.error("duplicate COMDAT section definition");
      t.selection = a[14];
      if (t.selection == ASSOCIATIVE) {
        t.parent = half(a + 12);
        if (!t.parent || t.parent > ns || t.parent == sec)
          file.error("invalid associative COMDAT parent");
      }
    }
    i += aux;
  }
  for (const Symbol& s : o.symbols)
    if (s.fallback != ~0u && !o.symbols[s.fallback].storage)
      file.error("invalid weak external fallback");

  // Mark each chain by its first traversal to reject cycles in linear time.
  Vec<u32> seen;
  seen.resize(ns + 1);
  for (u32 i = 1; i <= ns; i++) {
    u32 j = i;
    while (j && !seen[j]) {
      seen[j] = i;
      j = o.sections[j - 1].parent;
    }
    if (seen[j] == i)
      file.error("cyclic associative COMDAT");
  }

  for (u32 i = 0; i < ns; i++) {
    const u8* p = sections + i * SECT_HEADER;
    Section& s = o.sections[i];
    s.name = shortName(p);
    if (*p == '/')
      s.name = longName(file.decimal(svSub(s.name, 1)));
    s.size = word(p + 16);
    s.flags = word(p + 36);
    s.discarded = (s.flags & (SCN_INFO | SCN_REMOVE)) || svSub(s.name, 0, 6) == ".debug";
    u32 a = (s.flags >> 20) & 15;
    if (a == 15)
      file.error("invalid COFF section alignment");
    s.align = a ? 1u << (a - 1) : 16;
    if (bool(s.flags & SCN_COMDAT) != bool(s.selection) || s.selection > 7 || (s.parent && !o.sections[s.parent - 1].selection))
      file.error("invalid COFF COMDAT selection");
    if (s.size && !(s.flags & SCN_BSS)) {
      if (!word(p + 20))
        file.error("missing COFF section data");
      s.data = file.at(word(p + 20), s.size);
    }

    u32 count = half(p + 32), pos = word(p + 24);
    bool overflow = s.flags & SCN_MANY_RELOCS;
    if (count && (!pos || !s.data))
      file.error("missing COFF relocation data");
    if (overflow && (count != RELOCS_MAX || (count = word(file.at(pos, RELOC_BYTES))) <= RELOCS_MAX))
      file.error("invalid extended COFF relocation count");
    const u8* r = file.at(pos, (u64)count * RELOC_BYTES);
    s.rels.reserve(count - overflow);
    for (u32 j = overflow; j < count; j++) {
      const u8* q = r + (u64)j * RELOC_BYTES;
      Rel rel{word(q), word(q + 4), half(q + 8)};
      if (!rel.type)
        continue;
      if (rel.sym >= n || !o.symbols[rel.sym].storage || rel.off >= s.size)
        file.error("invalid COFF relocation");
      s.rels.push(rel);
    }
  }
}

void readInput(Name path, Name bytes, Vec<Object>& objects) {
  Reader{path, bytes}.each(&objects, [](const Reader& file, void* ctx) {
    readCoffObject(file, static_cast<Vec<Object>*>(ctx)->add());
  });
}
}  // namespace ld
