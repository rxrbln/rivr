// rivr - shared PE/COFF fields and loader fixups
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "comp/util.h"

namespace pe {

enum : u32 {
  SCN_CODE = 0x20,
  SCN_DATA = 0x40,
  SCN_BSS = 0x80,
  SCN_INFO = 0x200,
  SCN_REMOVE = 0x800,
  SCN_COMDAT = 0x1000,
  SCN_ALIGN = 1 << 20,  // times 1 + log2 of the bytes
  SCN_MANY_RELOCS = 0x01000000,
  SCN_DISCARDABLE = 0x02000000,
  SCN_EXEC = 0x20000000,
  SCN_READ = 0x40000000,
  SCN_WRITE = 0x80000000,
};
// file header characteristics: not movable, executable, a DLL; PE32+:
// addresses above 2 GiB, PE32: a 32-bit machine
const u32 FILE_FIXED = 0x0001, FILE_EXEC = 0x0002, FILE_DLL = 0x2000, FILE_LARGE = 0x0020, FILE_32BIT = 0x0100;
// DLL characteristics: any 64-bit address, movable, no execution of data pages, no SEH
const u32 DLL_HIGH_VA = 0x20, DLL_MOVABLE = 0x40, DLL_NX = 0x100, DLL_NO_SEH = 0x400;
// the optional header of PE32, PE32+'s wider fields; the headers before it
const u32 OPT_HEADER = 224, OPT_WIDE = 16, DOS_PE_FILE = 64 + 4 + 20;
const u32 FILE_ALIGN = 512, SECT_HEADER = 40, NAME_BYTES = 8, DIRS = 16;
const u32 DIR_EXPORT = 0, DIR_IMPORT = 1, DIR_RESOURCE = 2, DIR_EXCEPTION = 3, DIR_RELOC = 5, DIR_TLS = 9, DIR_IAT = 12, DIR_ENTRY = 20;
// an object's relocation types: an address word (IMAGE_REL_AMD64_ADDR64,
// IMAGE_REL_I386_DIR32), x86-64's 32-bit address without the image base, the
// offset in the symbol's section; a relocation's bytes; the most relocations
// a section header counts
const u16 REL_ADDR64 = 1, REL_ADDR32 = 2, REL_DIR32 = 6, REL_ADDR32NB = 3, REL_SECREL = 11;
const u32 RELOC_BYTES = 10, RELOCS_MAX = 0xFFFF;
// base relocations: of a 32-bit and a 64-bit address word; their blocks' page
const u32 BASED_HIGHLOW = 3, BASED_DIR64 = 10, BASED_PAGE = 4096;

struct BaseReloc {
  u32 rva, type;
};

// the base relocations of the address words at sites (RVAs): a block for
// each page with them, its address, its bytes and an entry of type and
// offset for each word, the block padded to four bytes by an entry of
// type 0
inline void buildBaseRelocs(Vec<u8>& out, Vec<BaseReloc>& sites) {
  msort(sites, [](BaseReloc a, BaseReloc b) { return a.rva < b.rva; });
  for (u32 k = 0; k < sites.n;) {
    u32 at = out.n, page = sites[k].rva & ~(BASED_PAGE - 1);
    put32(out, page);
    put32(out, 0);
    for (; k < sites.n && (sites[k].rva & ~(BASED_PAGE - 1)) == page; k++)
      put16(out, sites[k].type << 12 | (sites[k].rva - page));
    padTo(out, alignUp(out.n, 4));
    setN(&out[at + 4], out.n - at, 4, false);
  }
}

}  // namespace pe
