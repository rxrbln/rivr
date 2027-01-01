// rivr - place x86-64 COFF sections, apply relocations and emit a freestanding PE32+ image
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "codegen/ld.h"
#include "codegen/link.h"
#include "codegen/peformat.h"

namespace ld {
using namespace pe;
namespace {
const u16 REL_REL32 = 4, REL_REL32_5 = 9, REL_SECTION = 10;
const u32 PAGE = 4096, OPT_SIZE = OPT_HEADER + OPT_WIDE;

struct Piece {
  Object* obj;
  Section* sec;
  Name group;
};
struct Output {
  Name name;
  u32 flags, size = 0, rva = 0, raw = 0, off = 0;
};

u32 checked(u64 n) {
  if (n > UINT32_MAX)
    fatal("PE image exceeds 32-bit offsets");
  return (u32)n;
}

void relocate(const Options& opts, const Piece& piece, u8* bytes, Vec<BaseReloc>& sites) {
  Section& s = *piece.sec;
  for (const Rel& r : s.rels) {
    if (!r.type)
      continue;
    u32 width = r.type == REL_ADDR64 ? 8 : r.type == REL_SECTION ? 2
                                                                 : 4;
    if (!s.data || (u64)r.off + width > s.size)
      fatal("relocation outside section %.*s", (int)s.name.size(), s.name.data());
    Target t = resolve(*piece.obj, r.sym);
    u32 site = s.rva + r.off;
    u8* p = bytes + r.off;
    u64 add = getN(p, width, false), value;
    if (r.type >= REL_REL32 && r.type <= REL_REL32_5) {
      value = t.va + (i32)add - (opts.base + site + 4 + (r.type - REL_REL32));
      if ((u64)(i64)(i32)value != value)
        fatal("REL32 target out of range at RVA 0x%x", site);
    } else if (r.type == REL_ADDR64 || r.type == REL_ADDR32) {
      value = t.va + (width == 8 ? add : (i32)add);
      if (t.out)
        sites.push(BaseReloc{site, width == 8 ? BASED_DIR64 : BASED_HIGHLOW});
    } else if (r.type == REL_ADDR32NB)
      value = t.va - opts.base + (i32)add;
    else if (r.type == REL_SECTION || r.type == REL_SECREL) {
      if (!t.out || t.out == ~0u)
        fatal("section relocation without a target section at RVA 0x%x", site);
      value = r.type == REL_SECTION ? t.out + add : (u64)t.offset + (i32)add;
    } else
      fatal("unsupported x86-64 COFF relocation 0x%x", r.type);
    if (r.type < REL_REL32 || r.type > REL_REL32_5)
      if (value > lowMask(8 * width))
        fatal("relocation 0x%x out of range at RVA 0x%x", r.type, site);
    setN(p, value, width, false);
  }
}

// RUNTIME_FUNCTION entries in the exception directory must be ordered by start RVA.
void sortPdata(u8* data, u32 bytes) {
  const u32 record = 3 * sizeof(u32);
  if (bytes % record)
    fatal("invalid .pdata size");
  msortBytes(data, bytes / record, record, [](const void* a, const void* b, void*) { return getN((const u8*)a, 4, false) < getN((const u8*)b, 4, false); }, nullptr);
}
}  // namespace

void writeImage(const Options& opts, Vec<Object>& objects, Object& entryObj, u32 entrySym) {
  Vec<Piece> pieces;
  for (Object& obj : objects)
    for (Section& s : obj.sections)
      if (s.live && !s.discarded) {
        Name group = svSub(s.name, 0, s.name.find('$'));
        if (group.empty() || group.size() > NAME_BYTES || group == ".reloc" || group == ".tls")
          fatal("unsupported PE section %.*s", (int)s.name.size(), s.name.data());
        pieces.push(Piece{&obj, &s, group});
      }
  // The dollar suffix orders contributions to one output section, ties retain input order.
  msort(pieces, [](const Piece& a, const Piece& b) {
    if (a.group == b.group)
      return a.sec->name < b.sec->name;
    if (a.group == ".text" || b.group == ".text")
      return a.group == ".text";
    return a.group < b.group;
  });
  Vec<Output> out;
  for (const Piece& item : pieces) {
    Section& s = *item.sec;
    u32 flags = s.flags & (SCN_CODE | SCN_DATA | SCN_BSS | SCN_EXEC | SCN_WRITE | SCN_READ | SCN_DISCARDABLE);
    if (!out.n || out.back().name != item.group)
      out.push(Output{item.group, flags});
    Output& dest = out.back();
    if (flags != dest.flags)
      fatal("conflicting flags for PE section %.*s", (int)item.group.size(), item.group.data());
    s.out = out.n;
    s.offset = checked(alignUp(dest.size, s.align));
    dest.size = checked((u64)s.offset + s.size);
  }
  // Reserve a directory entry for .reloc before fixing any addresses.
  if (out.n >= UINT16_MAX)
    fatal("too many PE sections");
  u32 hdr = alignUp(DOS_PE_FILE + OPT_SIZE + SECT_HEADER * (out.n + 1), FILE_ALIGN);
  u32 end = alignUp(hdr, PAGE), off = hdr, code = 0, data = 0, bss = 0, first = 0;
  auto layout = [&](Output& d) {
    d.rva = end;
    end = checked(alignUp((u64)end + (d.size ? d.size : 1), PAGE));
    if (d.flags & SCN_BSS)
      bss += d.size;
    else if (d.size) {
      d.raw = checked(alignUp(d.size, FILE_ALIGN));
      d.off = off;
      off = checked((u64)off + d.raw);
      if (d.flags & SCN_CODE) {
        if (!first)
          first = d.rva;
        code += d.raw;
      } else
        data += d.raw;
    }
  };
  for (Output& d : out)
    layout(d);
  for (const Piece& item : pieces) {
    Section& s = *item.sec;
    s.rva = out[s.out - 1].rva + s.offset;
    if (s.rva % s.align)
      fatal("PE section alignment exceeds page size");
  }
  Target entry = resolve(entryObj, entrySym);
  if (!entry.out || entry.out > out.n || !(out[entry.out - 1].flags & SCN_EXEC) || entry.offset >= out[entry.out - 1].size)
    fatal("entry point outside executable code");

  Vec<u8> image, moves;
  padTo(image, off);
  Vec<BaseReloc> sites;
  for (const Piece& item : pieces) {
    Section& s = *item.sec;
    if (!s.data) {
      if (s.rels.n)
        fatal("relocations in uninitialized section");
      continue;
    }
    u8* bytes = image.p + out[s.out - 1].off + s.offset;
    memcpy(bytes, s.data, s.size);
    relocate(opts, item, bytes, sites);
  }
  u32 dirs[DIRS][2] = {};
  for (const Output& d : out)
    if (d.name == ".pdata" && d.size) {
      if (!d.raw)
        fatal("uninitialized .pdata");
      sortPdata(image.p + d.off, d.size);
      dirs[DIR_EXCEPTION][0] = d.rva;
      dirs[DIR_EXCEPTION][1] = d.size;
    }
  if (sites.n) {
    buildBaseRelocs(moves, sites);
    dirs[DIR_RELOC][0] = end;
    dirs[DIR_RELOC][1] = moves.n;
    out.push(Output{".reloc", SCN_DATA | SCN_READ | SCN_DISCARDABLE, moves.n});
    layout(out.back());
    appendBytes(image, moves);
    padTo(image, off);
  }
  if (opts.base > UINT64_MAX - end)
    fatal("PE image overflows address space");
  Vec<u8> h;
  put16(h, 0x5a4d);
  padTo(h, 0x3c);
  const u32 header[] = {0x40, 0x4550, 0x8664 | (out.n << 16), 0, 0, 0,
                        OPT_SIZE | ((FILE_EXEC | FILE_LARGE) << 16), 0x20b, code, data, bss, checked(entry.va - opts.base), first};
  putWords(h, header);
  put64(h, opts.base);
  const u32 opt[] = {PAGE, FILE_ALIGN, 6, 0, 6, 0, end, hdr, 0,
                     opts.subsystem | ((DLL_NX | DLL_MOVABLE | DLL_HIGH_VA) << 16)};
  putWords(h, opt);
  for (int k = 0; k < 2; k++) {
    put64(h, 1 << 20);
    put64(h, PAGE);
  }
  put32(h, 0);
  put32(h, DIRS);
  for (auto& d : dirs)
    putWords(h, d);
  for (const Output& d : out) {
    putStr(h, d.name);
    putPad(h, NAME_BYTES - d.name.size());
    const u32 fields[] = {d.size, d.rva, d.raw, d.off, 0, 0, 0, d.flags};
    putWords(h, fields);
  }
  memcpy(image.p, h.p, h.n);
  if (!writeFile(opts.output, image, true))
    fatal("cannot write %s", opts.output);
}
}  // namespace ld
