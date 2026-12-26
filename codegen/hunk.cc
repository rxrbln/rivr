// rivr - AmigaOS load files (m68k-amigaos): one hunk of code, constants and
// data, with the places of its addresses for the loader, which allocates it
// anywhere (AmigaDOS Manual: load files; dos/doshunks.h)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "codegen/link.h"

namespace {
enum : u32 { HUNK_CODE = 1001,
             HUNK_RELOC32 = 1004,
             HUNK_END = 1010,
             HUNK_HEADER = 1011 };

// The loader's long word writes trap on a 68000 at odd places (packed
// pointers): code after the image, on the zeroed data that it leaves for the
// start code to clear, adds the hunk's address there by bytes and goes on to
// start; the places it moves from sites follow it, 0 the last
void oddSites(Vec<u8>& img, Vec<u32>& sites, u32 start) {
  Vec<u32> odd;
  u32 n = 0;
  for (u32 v : sites)
    if (v & 1)
      odd.push(v);
    else
      sites[n++] = v;
  if (!odd.n)
    return;
  sites.n = n;
  static const u16 code[] = {
      0x48E7,
      0x2030,
      0x45F9,
      0,
      0,
      0x43FA,
      44,  // movem.l d2/a2-a3, -(sp); lea 0, a2; lea places(pc), a1
      0x2219,
      0x671C,
      0x47F2,
      0x1800,  // 1: move.l (a1)+, d1; beq.s 4f; lea (a2, d1.l), a3
      0x7203,
      0xE18A,
      0x141B,
      0x51C9,
      0xFFFA,  // moveq #3, d1; 2: lsl.l #8, d2; move.b (a3)+, d2; dbra d1, 2b
      0xD48A,
      0x7203,
      0x1702,
      0xE08A,
      0x51C9,  // add.l a2, d2; moveq #3, d1; 3: move.b d2, -(a3); lsr.l #8, d2
      0xFFFA,
      0x60E0,
      0x4CDF,
      0x0C04,
      0x4EF9,  // dbra d1, 3b; bra.s 1b; 4: movem.l (sp)+, d2/a2-a3; jmp start
  };
  u32 at = img.n;
  setN(&img[2], at, 4, true);
  for (u16 w : code)
    putN(img, w, 2, true);
  sites.push(at + 6);
  sites.push(img.n);
  putN(img, start, 4, true);
  for (u32 v : odd)
    putN(img, v, 4, true);
  putN(img, 0, 4, true);
}

// The loader aligns to 8 bytes. For globals of more, code after the image
// (and the room that this takes) moves it up to the next multiple of align,
// adds its new address at all sites and goes on to start there
void moveAligned(Vec<u8>& img, Vec<u32>& sites, u32 start, u32 align) {
  const u32 n = img.n;
  padTo(img, n + align);
  const u32 at = img.n;
  auto w = [&](std::initializer_list<u32> l) {
    for (u32 v : l)
      putN(img, v, 2, true);
  };
  auto w32 = [&](u32 op, u32 v) { w({op, v >> 16, v & 0xffff}); };
  setN(&img[2], at, 4, true);
  w({0x598F, 0x48E7, 0xFFFE});     // subq.l #4, sp; movem.l d0-d7/a0-a6, -(sp)
  w32(0x41F9, 0);                  // lea 0, a0
  w({0x2008});                     // move.l a0, d0
  w32(0x0680, align - 1);          // addi.l #align - 1, d0
  w32(0x0280, 0u - align);         // andi.l #-align, d0
  w({0x2440});                     // movea.l d0, a2
  w32(0x223C, n);                  // move.l #n, d1
  w({0x41F0, 0x1800});             // lea (a0, d1.l), a0
  w({0x43F2, 0x1800});             // lea (a2, d1.l), a1
  w({0x2320, 0x5981, 0x66FA});     // 1: move.l -(a0), -(a1); subq.l #4, d1; bne.s 1b
  w32(0x0680, start);              // addi.l #start, d0
  w({0x2F40, 60, 0x43FA, 56});     // move.l d0, 60(sp); lea places(pc), a1
  w({0x2219, 0x671C});             // 2: move.l (a1)+, d1; beq.s 5f
  w({0x47F2, 0x1800, 0x7003});     // lea (a2, d1.l), a3; moveq #3, d0
  w({0xE18A, 0x141B});             // 3: lsl.l #8, d2; move.b (a3)+, d2
  w({0x51C8, 0xFFFA});             // dbra d0, 3b
  w({0xD48A, 0x7003});             // add.l a2, d2; moveq #3, d0
  w({0x1702, 0xE08A});             // 4: move.b d2, -(a3); lsr.l #8, d2
  w({0x51C8, 0xFFFA, 0x60E0});     // dbra d0, 4b; bra.s 2b
  w({0x2C78, 4, 0x0C6E, 37, 20});  // 5: movea.l 4.w, a6; cmpi.w #37, 20(a6)
  w({0x6504, 0x4EAE, 0xFD84});     // bcs.s 6f; jsr -636(a6): CacheClearU
  w({0x4CDF, 0x7FFF, 0x4E75});     // 6: movem.l (sp)+, d0-d7/a0-a6; rts
  for (u32 v : sites)
    putN(img, v, 4, true);
  putN(img, 0, 4, true);
  sites.clear();
  sites.push(2);
  sites.push(at + 8);
}
}  // namespace

bool writeHunk(const char* path, Obj& o, ObjTarget& T) {
  checkDefined(o, T);
  u32 align = 8;
  for (u8 sec : {Global::RODATA, Global::RELRO, Global::DATA, Global::BSS})
    align = std::max(align, (u32)sectAlign(o, sec, align));
  // before the text a jump to the start code, which the loader's caller enters at the first byte
  Layout L = layoutAt(o, std::max(align, 16u), std::max<u64>(T.pageSize, align));
  // the names of a backtrace before the zeroed data
  Vec<u8> esyms;
  Vec<u32> sites, values;
  const u64 symsVA = alignUp(L.bssVA, 4);
  if (o.ehSyms >= 0) {
    buildSyms(esyms, o, T, L, &values);
    L.bssVA = alignUp(symsVA + esyms.n, sectAlign(o, Global::BSS));
  }
  L.bssVA = alignUp(L.bssVA, 4);  // the start code clears long words
  link(o, T, L);
  auto defined = [&](u8 skind, u32 sym) {
    return skind == RS_FUNC ? o.funcs[sym].emitted : skind != RS_DATA || o.dataSec[sym] != Global::NONE;
  };
  Vec<ElfReloc> kinds;
  for (const Reloc& r : o.relocs) {
    kinds.clear();
    T.elfRelocs(r, kinds);
    for (const ElfReloc& k : kinds)
      if (k.type == T.elfAbs32 && defined(r.skind, r.sym))
        sites.push((u32)L.textVA + (u32)k.off);
  }
  for (const DataReloc& r : o.dataRelocs)
    if (defined(r.skind, r.sym))
      sites.push((u32)((r.sect == Global::RELRO ? L.relroVA : L.dataVA) + r.off));
  if (o.ehSyms >= 0) {
    setN(&o.relro[(u32)o.ehSyms], symsVA, 4, true);
    sites.push((u32)(L.relroVA + o.ehSyms));
    // the low words of the image's 64-bit addresses
    for (u32 v : values)
      sites.push((u32)symsVA + v + 4);
  }

  Vec<u8> img, ro;
  putN(img, 0x4EF9, 2, true);  // jmp
  sites.push(2);
  putN(img, L.textVA + o.startOff, 4, true);
  auto at = [&](u64 va, const Vec<u8>& b) {
    if (b.n) {
      padTo(img, va);
      appendBytes(img, b);
    }
  };
  at(L.textVA, o.text);
  mergeRodata(o, ro, L.relroVA - L.roVA);
  at(L.roVA, ro);
  at(L.dataVA, o.data);
  at(symsVA, esyms);
  padTo(img, alignUp(img.n, 4));
  const u32 start = (u32)L.textVA + o.startOff;
  u64 size = L.bssVA + o.bss;
  if (align > 8) {
    size += align;
    moveAligned(img, sites, start, align);
  } else {
    oddSites(img, sites, start);
  }

  u64 words = alignUp(std::max<u64>(size, img.n), 4) / 4;
  if (words >= (1ull << 30))
    fatal("amigaos hunk too large");
  Vec<u8> out;
  auto put = [&](u32 v) { putN(out, v, 4, true); };
  // no resident libraries, one hunk, the first and the last one 0
  for (u32 v : {(u32)HUNK_HEADER, 0u, 1u, 0u, 0u, (u32)words, (u32)HUNK_CODE, img.n / 4})
    put(v);
  appendBytes(out, img);
  if (sites.n) {
    put(HUNK_RELOC32);
    // a loader's counts can be 16 bits wide
    const u32 most = 0xffff;
    for (u32 k = 0; k < sites.n; k++) {
      if (k % most == 0) {
        put(std::min(sites.n - k, most));
        put(0);
      }
      put(sites[k]);
    }
    put(0);
  }
  put(HUNK_END);
  return writeFile(path, out, true);
}
