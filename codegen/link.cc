// rivr - placement and relocation of compiled code
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "codegen/link.h"
#include <algorithm>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

void layoutTls(const Obj& o, Layout& L, u64 bssAl) {
  L.tdataVA = alignUp(L.dataVA + o.data.n, std::max(o.tlsAlign, 16u));
  L.tbssVA = L.tdataVA + alignUp(o.tdata.n, o.tlsAlign);
  L.bssVA = alignUp(o.tdata.n ? L.tdataVA + o.tdata.n : L.dataVA + o.data.n, bssAl);
  L.tlsMemsz = L.tbssVA - L.tdataVA + o.tbss;
}

const OwnSpan* OwnSections::find(u8 kind, u64 off) const {
  const OwnSpan* x = std::upper_bound(spans.begin(), spans.end(), off, [&](u64 v, const OwnSpan& s) {
    return kind != s.kind ? kind < s.kind : v < s.from;
  });
  return x != spans.begin() && x[-1].kind == kind && off < x[-1].end ? x - 1 : nullptr;
}

void ownSections(const Obj& o, bool comdat, OwnSections& own) {
  Vec<u32> byName[2];  // data, code: 1 + the section of a name
  auto add = [&](::Sym name, bool weak, u8 kind, u32 idx, u64 off, u64 size, u32 align) {
    const bool code = kind == Global::NONE;
    u32 single = 0;
    if (!weak && byName[code].n <= name)
      byName[code].resize(name + 1);
    u32& sect = weak ? single : byName[code][name];
    if (!sect) {
      OwnSection& x = own.secs.add();
      x.name = name;
      x.kind = kind;
      x.comdat = weak;
      x.align = code ? o.textAlign : 1;
      sect = own.secs.n;
    }
    OwnSection& x = own.secs[sect - 1];
    x.align = std::max(x.align, align);
    x.written |= kind != Global::NONE && kind != Global::RODATA && kind != Global::RELRO;
    // the loops of a function are placed by its offset
    const u64 at = x.size + (((code ? off : 0) - x.size) & (align - 1));
    own.spans.push(OwnSpan{off, off + size, at, sect - 1, idx, kind});
    x.size = at + size;
    if (x.size >> 32)
      fatal("section '%s' is too large", S(name));
    const Vec<u8>* src = code ? &o.text : kind == Global::RODATA ? &o.rodata
                                      : kind == Global::DATA     ? &o.data
                                      : kind == Global::RELRO    ? &o.relro
                                      : kind == Global::TDATA    ? &o.tdata
                                                                 : nullptr;
    if (src || name)
      padTo(x.bytes, src ? at : x.size);
    if (src && size)
      appendBytes(x.bytes, &(*src)[(u32)off], (u32)size);
  };
  for (u32 i = 0; i < o.funcs.n; i++) {
    const ObjFunc& f = o.funcs[i];
    const bool weak = comdat && f.weak && !f.local && f.name;
    if (f.emitted && (f.section || weak))
      add(f.section, weak, Global::NONE, i, f.off, f.size, f.align ? f.align : std::max(o.usedAlign, SECT_ALIGN));
  }
  for (u32 g = 0; g < o.dataOff.n; g++) {
    const u8 kind = o.dataSec[g];
    if (kind == Global::NONE || kind == Global::TLV)
      continue;
    const bool tls = kind == Global::TDATA || kind == Global::TBSS;
    const bool weak = comdat && g < o.dataExport.n && o.dataExport[g] == 2 && o.dataName[g];
    const ::Sym name = tls ? 0 : o.dataSection[g];
    if (name || weak)
      add(name, weak, kind, g, o.dataOff[g], o.dataSize[g], o.ir ? std::max(o.ir->globals[g].align, 1u) : 1);
  }
  std::sort(own.spans.begin(), own.spans.end(), [](const OwnSpan& a, const OwnSpan& b) {
    return a.kind != b.kind ? a.kind < b.kind : a.from != b.from ? a.from < b.from
                                                                 : a.end < b.end;
  });
  own.funcs.assign(o.funcs.n, 0);
  own.globals.assign(o.dataOff.n, 0);
  for (u32 k = 0; k < own.spans.n; k++)
    (own.spans[k].kind == Global::NONE ? own.funcs : own.globals)[own.spans[k].idx] = k + 1;
}

Layout layoutAt(const Obj& o, u64 textVA, u64 page) {
  Layout L;
  u64 relroAl = sectAlign(o, Global::RELRO);
  u64 bssAl = sectAlign(o, Global::BSS, SECT_ALIGN);
  L.textVA = textVA;
  L.roVA = textVA + alignUp(o.text.n, page);
  L.relroVA = L.roVA + alignUp(o.rodata.n, relroAl);
  L.dataVA = L.roVA + alignUp(roBytes(o), page);
  layoutTls(o, L, bssAl);
  L.loadVA = L.roVA;
  return L;
}

Layout harvardLayout(const Obj& o, u64 textVA, u64 dataVA, u32 align) {
  Layout L;
  L.textVA = textVA;
  L.loadVA = textVA + alignUp(o.text.n, align);
  L.roVA = alignUp(dataVA, sectAlign(o, Global::RODATA, align));
  L.relroVA = alignUp(L.roVA + o.rodata.n, sectAlign(o, Global::RELRO, align));
  L.dataVA = alignUp(L.relroVA + o.relro.n, sectAlign(o, Global::DATA, align));
  L.bssVA = alignUp(L.dataVA + o.data.n, sectAlign(o, Global::BSS, align));
  return L;
}

void checkDefined(const Obj& o, const ObjTarget& T) {
  auto check = [&](u8 skind, u32 sym) {
    if ((skind == RS_FUNC || skind == RS_FDESC) && !o.funcs[sym].emitted)
      fatal("undefined external function '%s' (%s)", S(o.funcs[sym].name), T.name);
    if (skind == RS_DATA && o.dataSec[sym] == Global::NONE && o.dataExport[sym] != 2)
      fatal("undefined external data '%s' (%s)", S(o.dataName[sym]), T.name);
  };
  for (const Reloc& r : o.relocs)
    check(r.skind, r.sym);
  for (const DataReloc& r : o.dataRelocs)
    check(r.skind, r.sym);
}

void ObjTarget::applyReloc(Obj& o, const Reloc& r, u64 P, u64 S) {
  u64 v = relocValue(o, r, P, S);
  for (u32 k = 0; k < nRelocs; k++) {
    const RelocRow& f = relocs[k];
    if (f.kind != (u8)r.kind || !f.mask)
      continue;
    u64 round = f.round * 0x100010001ull & ((1ull << f.shift) - 1);
    u8* p = &o.text[r.off + f.at];
    u32 x = (u32)((v + round) >> f.shift) << __builtin_ctz(f.mask);
    setN(p, ((u32)getN(p, 4, bigEndian) & ~f.mask) | (x & f.mask), 4, bigEndian);
  }
}

void ObjTarget::elfRelocs(const Reloc& r, Vec<ElfReloc>& out) {
  for (u32 k = 0; k < nRelocs; k++) {
    const RelocRow& f = relocs[k];
    bool relax = f.flags & RR_RELAX;
    if (f.kind != (u8)r.kind || !f.elf || (relax && !(r.kind >> 8)))
      continue;
    i64 h = (f.flags & RR_HALF) && bigEndian ? 2 : 0;
    out.push(ElfReloc{r.off + f.at + (u32)h, f.elf, f.addend ? f.addend + h : 0, (f.flags & RR_LABEL) != 0, relax});
  }
}

void link(Obj& o, ObjTarget& T, const Layout& L) {
  // a 32-bit target's addresses wrap: a displacement may point below its
  // symbol (an induction variable's bias) and is still an address
  u64 wrap = T.ptrBits() == 32 ? 0xffffffffull : ~0ull;
  o.gpVA = layoutAddr(o, L, LS_GP);
  o.tdataVA = L.tdataVA;
  o.tlsMemsz = L.tlsMemsz;
  for (const Reloc& r : o.relocs) {
    u64 P = L.textVA + r.off;
    u64 S = symAddr(o, L, r.skind, r.sym) + r.addend;
    if (r.skind == RS_DATA && o.dataTls[r.sym])
      S = tpOffset(o, T.tls, S);
    S &= wrap;
    T.applyReloc(o, r, P, S);
  }
  for (const DataReloc& r : o.dataRelocs) {
    u64 S = symAddr(o, L, r.skind, r.sym) + r.addend;
    Vec<u8>& sec = r.sect == Global::RELRO ? o.relro : r.sect == Global::TDATA ? o.tdata
                                                                               : o.data;
    setN(sec.p + r.off, T.addrWord(S, r.skind), T.ptrBits() / 8, T.bigEndian);
  }
}

u32 pltRelocType(const ObjTarget& T) {
  switch (T.elfMachine) {
  case EM_X86_64: return 7;      // R_X86_64_JUMP_SLOT
  case EM_AARCH64: return 1026;  // R_AARCH64_JUMP_SLOT
  case EM_RISCV: return 5;       // R_RISCV_JUMP_SLOT
  default: return 0;
  }
}

u32 pltStubSize(const ObjTarget& T) {
  switch (T.elfMachine) {
  case EM_X86_64:
  case EM_386:
  case EM_AARCH64:
  case EM_RISCV:
  case EM_PPC:
  case EM_ARM:
  case EM_SPARC:
  case EM_SPARC32PLUS:
  case EM_SH:
  case EM_68K:
    return 16;
  case EM_PARISC:
    return 32;
  case EM_MIPS:
    return T.is64 ? 32 : 16;
  case EM_PPC64:
  case EM_SPARCV9:
  case EM_ALPHA:
    return 32;
  case EM_IA_64:
    return 48;
  default: return 0;
  }
}

bool emitPltStub(Vec<u8>& plt, const ObjTarget& T, u64 pltVA, u64 gotSlotVA) {
  auto w32 = [&](u32 v) { putN(plt, v, 4, T.bigEndian); };
  switch (T.elfMachine) {
  case EM_X86_64: {  // x86-64: jmp *[rip + disp32]
    i64 disp = (i64)gotSlotVA - (i64)(pltVA + 6);
    if (disp < INT32_MIN || disp > INT32_MAX)
      fatal("PLT relocation out of range");
    plt.push(0xff);
    plt.push(0x25);
    putN(plt, (u32)disp, 4, false);
    for (u32 k = 0; k < 10; k++)
      plt.push(0x90);
    return true;
  }
  case EM_386: {  // i386: jmp *[abs32]
    plt.push(0xff);
    plt.push(0x25);
    putN(plt, (u32)gotSlotVA, 4, false);
    for (u32 k = 0; k < 10; k++)
      plt.push(0x90);
    return true;
  }
  case EM_AARCH64: {  // arm64: adrp x16; ldr x17, [x16, lo]; add x16, x16, lo; br x17
    if (gotSlotVA & 7)
      fatal("internal: unaligned AArch64 PLT GOT slot");
    i64 pg = (i64)(gotSlotVA >> 12) - (i64)(pltVA >> 12);
    if (pg < -(1 << 20) || pg >= (1 << 20))
      fatal("PLT relocation out of range");
    u32 lo = (u32)(gotSlotVA & 0xfff);
    w32(0x90000010u | ((u32)(pg & 3) << 29) | ((u32)((pg >> 2) & 0x7ffff) << 5));
    w32(0xf9400211u | ((lo >> 3) << 10));
    w32(0x91000210u | (lo << 10));
    w32(0xd61f0220u);
    return true;
  }
  case EM_RISCV: {  // auipc t3; ld or lw t3, lo(t3); jr t3; nop
    i64 d = (i64)gotSlotVA - (i64)pltVA;
    if (T.is64 && (d < INT32_MIN || d > INT32_MAX - 0x800))
      fatal("PLT relocation out of range");
    i64 hi = (d + 0x800) >> 12, lo = d - (hi << 12);
    w32(0x00000e17u | ((u32)(hi & 0xfffff) << 12));
    w32((T.is64 ? 0x000e3e03u : 0x000e2e03u) | ((u32)(lo & 0xfff) << 20));
    w32(0x000e0067u);
    w32(0x00000013u);
    return true;
  }
  case EM_PPC: {  // ppc (32-bit): lis r12, ha; lwz r12, lo(r12); mtctr r12; bctr
    u32 lo = (u32)(gotSlotVA & 0xffff), hi = (u32)(((gotSlotVA + 0x8000) >> 16) & 0xffff);
    w32(0x3d800000u | hi);
    w32(0x818c0000u | lo);
    w32(0x7d8903a6u);
    w32(0x4e800420u);
    return true;
  }
  case EM_PARISC: {
    if (T.is64) {  // hppa64: PC-relative load of OPD from gotSlotVA, jump to entry with target %dp
      i64 off = (i64)gotSlotVA - (i64)pltVA;
      if (off != (i32)off)
        fatal("PLT relocation out of range");
      u32 hi = (u32)off >> 11, lo = (u32)off & 0x7ff;
      u32 a21 = (hi >> 20 & 1) | (hi >> 9 & 0x7ff) << 1 | (hi >> 7 & 3) << 14 | (hi >> 2 & 0x1f) << 16 | (hi & 3) << 12;
      w32(0x000014a1u);                                          // mfia %r1
      w32(0x28000000u | (1u << 21) | a21);                       // addil L'(gotSlotVA - pltVA), %r1
      w32(0x34000000u | (1u << 21) | (1u << 16) | (lo << 1));    // ldo R'(gotSlotVA - pltVA)(%r1), %r1
      w32(0x50000000u | (1u << 21) | (31u << 16));               // ldd 0(%r1), %r31
      w32(0x50000000u | (31u << 21) | (1u << 16) | (2u << 4));   // ldd 16(%r31), %r1
      w32(0xe800d000u | (1u << 21));                             // bve (%r1)
      w32(0x50000000u | (31u << 21) | (27u << 16) | (3u << 4));  // ldd 24(%r31), %r27
      w32(0x08000240u);                                          // nop
      return true;
    }
    // hppa (32-bit): load target from gotSlotVA, deref plabel if bit 30 (0x2) set, jump
    u32 hi = (u32)gotSlotVA >> 11, lo = (u32)gotSlotVA & 0x7ff;
    u32 a21 = (hi >> 20 & 1) | (hi >> 9 & 0x7ff) << 1 | (hi >> 7 & 3) << 14 | (hi >> 2 & 0x1f) << 16 | (hi & 3) << 12;
    w32(0x20000000u | (1u << 21) | a21);                                        // ldil L'gotSlotVA, %r1
    w32(0x48000000u | (1u << 21) | (1u << 16) | lo << 1);                       // ldw R'gotSlotVA(%r1), %r1
    w32(0xc4004000u | (30u << 21) | (1u << 16) | (1u << 15) | (2u << 3) | 2u);  // bb,>=,n %r1, 30, .+16
    w32(0xd4001800u | (1u << 21) | (1u << 10) | 30u);                           // depi 0, 31, 2, %r1
    w32(0x48000000u | (1u << 21) | (19u << 16) | 8u);                           // ldw 4(%r1), %r19
    w32(0x48000000u | (1u << 21) | (1u << 16));                                 // ldw 0(%r1), %r1
    w32(0xe8000000u | (1u << 21) | (6u << 13) | 2u);                            // bv,n %r0(%r1)
    w32(0x08000240u);                                                           // nop
    return true;
  }
  case EM_PPC64: {  // ppc64 / ppc64be (ELFv2): save r2, load 64-bit gotSlotVA -> r12; ld r12, lo(r12); mtctr r12; bctr
    u64 g = gotSlotVA + (gotSlotVA & 0x8000 ? 0x10000ull : 0);
    w32(0xf8410018u);  // std r2, 24(r1)
    w32(0x3d800000u | (u32)((g >> 48) & 0xffff));
    w32(0x618c0000u | (u32)((g >> 32) & 0xffff));
    w32(0x798c07c6u);  // sldi r12, r12, 32
    w32(0x658c0000u | (u32)((g >> 16) & 0xffff));
    w32(0xe98c0000u | (u32)(gotSlotVA & 0xfffc));
    w32(0x7d8903a6u);  // mtctr r12
    w32(0x4e800420u);  // bctr
    return true;
  }
  case EM_ARM: {       // arm (A32) PC-relative: ldr ip, [pc, #4]; ldr pc, [pc, ip]; nop; .word (gotSlotVA - (pltVA + 12))
    w32(0xe59fc004u);  // ldr ip, [pc, #4]  (loads offset at pltVA+12)
    w32(0xe79ff00cu);  // ldr pc, [pc, ip]  (pc = pltVA+12, loads *(pltVA+12+ip) = *gotSlotVA)
    w32(0xe1a00000u);  // nop
    w32((u32)((i64)gotSlotVA - (i64)(pltVA + 12)));
    return true;
  }
  case EM_MIPS: {  // mips o32 / n64: load gotSlotVA -> $t9; lw/ld $t9; jr $t9; nop
    if (!T.is64) {
      u32 lo = (u32)(gotSlotVA & 0xffff), hi = (u32)(((gotSlotVA + 0x8000) >> 16) & 0xffff);
      w32(0x3c190000u | hi);
      w32(0x8f390000u | lo);
      w32(0x03200008u);
      w32(0);
    } else {
      u64 g = gotSlotVA;
      u32 lo0 = (u32)(g & 0xffff);
      g = (g >> 16) + (lo0 >> 15);
      u32 lo1 = (u32)(g & 0xffff);
      g = (g >> 16) + (lo1 >> 15);
      u32 lo2 = (u32)(g & 0xffff);
      g = (g >> 16) + (lo2 >> 15);
      w32(0x3c190000u | (u32)(g & 0xffff));
      w32(0x67390000u | lo2);
      w32(0x0019cc38u);  // dsll $t9, $t9, 16
      w32(0x67390000u | lo1);
      w32(0x0019cc38u);  // dsll $t9, $t9, 16
      w32(0xdf390000u | lo0);
      w32(0x03200008u);  // jr $t9
      w32(0);
    }
    return true;
  }
  case EM_ALPHA: {     // alpha PC-relative: bsr $27,.+4; ldq $28,12($27); addq $27,$28,$27; ldq $27,0($27); jmp ($27); .quad off
    w32(0xd3600000u);  // bsr $27, .+4  ($27 = pltVA + 4)
    w32(0xa79b0014u);  // ldq $28, 20($27)  (loads offset at pltVA + 24)
    w32(0x437c041bu);  // addq $27, $28, $27  ($27 = gotSlotVA)
    w32(0xa77b0000u);  // ldq $27, 0($27)
    w32(0x6bfb0000u);  // jmp ($27)
    w32(0x47ff041fu);  // nop
    putN(plt, (u64)((i64)gotSlotVA - (i64)(pltVA + 4)), 8, false);
    return true;
  }
  case EM_SPARC:
  case EM_SPARC32PLUS: {  // sparc (32-bit): sethi %hi, %g1; ld [%g1 + %lo], %g1; jmpl %g1, %g0; nop
    w32(0x03000000u | (u32)((gotSlotVA >> 10) & 0x3fffff));
    w32(0xc2006000u | (u32)(gotSlotVA & 0x3ff));
    w32(0x81c04000u);
    w32(0x01000000u);
    return true;
  }
  case EM_SPARCV9: {  // sparc64: 64-bit gotSlotVA -> %g1; ldx [%g1 + %lo], %g1; jmpl %g1, %g0; nop
    w32(0x03000000u | (u32)((gotSlotVA >> 42) & 0x3fffff));
    w32(0x82106000u | (u32)((gotSlotVA >> 32) & 0x3ff));
    w32(0x83287020u);  // sllx %g1, 32, %g1
    w32(0x09000000u | (u32)((gotSlotVA >> 10) & 0x3fffff));
    w32(0x82104004u);  // or %g1, %g4, %g1
    w32(0xc2586000u | (u32)(gotSlotVA & 0x3ff));
    w32(0x81c04000u);
    w32(0x01000000u);
    return true;
  }
  case EM_SH: {                    // sh4 PC-relative: mova @(4,pc),r0; mov.l @(8,pc),r1; mov.l @(r0,r1),r0; jmp @r0; nop; nop; .long off
    putN(plt, 0xc701u, 2, false);  // mova @(4,pc), r0  (r0 = pltVA + 8)
    putN(plt, 0xd102u, 2, false);  // mov.l @(8,pc), r1 (loads offset at pltVA + 12)
    putN(plt, 0x001eu, 2, false);  // mov.l @(r0, r1), r0
    putN(plt, 0x402bu, 2, false);  // jmp @r0
    putN(plt, 0x0009u, 2, false);  // nop
    putN(plt, 0x0009u, 2, false);  // nop (align to +12)
    putN(plt, (u32)((i64)gotSlotVA - (i64)(pltVA + 8)), 4, false);
    return true;
  }
  case EM_68K: {  // m68k PC-relative: movea.l (disp32, pc), %a0; jmp (%a0) (or abs if needed)
    putN(plt, 0x2079u, 2, true);
    putN(plt, (u32)gotSlotVA, 4, true);
    putN(plt, 0x4ed0u, 2, true);
    for (u32 k = 0; k < 4; k++)
      putN(plt, 0x4e71u, 2, true);
    return true;
  }
  case EM_IA_64: {  // ia64: movl r15=gotSlotVA;; ld8 r15=[r15];; ld8 r16=[r15],8; nop.i;; ld8 gp=[r15]; mov b6=r16; br b6;;
    auto bundle = [&](u8 tmpl, u64 s0, u64 s1, u64 s2) {
      putN(plt, (u64)tmpl | (s0 << 5) | (s1 << 46), 8, false);
      putN(plt, (s1 >> 18) | (s2 << 23), 8, false);
    };
    const u64 nop = 1ull << 27;
    const u64 l = (gotSlotVA >> 22) & ((1ull << 41) - 1);
    const u64 x = (6ull << 37) | (15ull << 6) | ((gotSlotVA & 0x7full) << 13) | (((gotSlotVA >> 7) & 0x1ffull) << 27) |
                  (((gotSlotVA >> 16) & 0x1full) << 22) | (((gotSlotVA >> 21) & 1ull) << 21) | (((gotSlotVA >> 63) & 1ull) << 36);
    bundle(0x05, nop, l, x);                                                                     // MLX;;  nop.m; movl r15 = gotSlotVA;;
    const u64 ldDesc = (4ull << 37) | (3ull << 30) | (15ull << 20) | (15ull << 6);               // ld8 r15 = [r15]
    const u64 ldIp = (5ull << 37) | (3ull << 30) | (15ull << 20) | (8ull << 13) | (16ull << 6);  // ld8 r16 = [r15], 8
    bundle(0x0b, ldDesc, ldIp, nop);                                                             // M;MI;;
    const u64 ldGp = (4ull << 37) | (3ull << 30) | (15ull << 20) | (1ull << 6);                  // ld8 r1 = [r15]
    const u64 mvB6 = (7ull << 33) | (1ull << 20) | (16ull << 13) | (6ull << 6);                  // mov b6 = r16
    const u64 brB6 = (0x20ull << 27) | (6ull << 13);                                             // br.cond b6
    bundle(0x11, ldGp, mvB6, brB6);                                                              // MIB;;
    return true;
  }
  default: return false;
  }
}

bool writeFile(const char* path, const Vec<u8>& img, bool exec) {
  int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, exec ? 0777 : 0666);
  if (fd < 0)
    return false;
  // a file that was there keeps its mode: who reads it may run it
  struct stat st;
  if (exec && !stat(path, &st) && S_ISREG(st.st_mode) && (~st.st_mode & (st.st_mode & 0444) >> 2))
    fchmod(fd, (st.st_mode & 07777) | (st.st_mode & 0444) >> 2);
  FILE* fp = fdopen(fd, "wb");
  if (!fp) {
    close(fd);
    unlink(path);
    return false;
  }
  bool ok = fwrite(img.p, 1, img.n, fp) == img.n;
  ok &= fclose(fp) == 0;
  if (!ok)
    unlink(path);
  return ok;
}

void putWords(Vec<u8>& buf, const u32* w, u32 n, bool be) {
  for (u32 i = 0; i < n; i++)
    putN(buf, w[i], 4, be);
}

void putULEB(Vec<u8>& b, u64 v) {
  do {
    u8 x = (u8)(v & 0x7f);
    v >>= 7;
    if (v)
      x |= 0x80;
    b.push(x);
  } while (v);
}

void putSLEB(Vec<u8>& b, i64 v) {
  for (;;) {
    u8 c = v & 0x7f;
    v >>= 7;
    bool done = (v == 0 && !(c & 0x40)) || (v == -1 && (c & 0x40));
    b.push((u8)(c | (done ? 0 : 0x80)));
    if (done)
      return;
  }
}

void mergeRodata(const Obj& o, Vec<u8>& ro, u64 relroOff) {
  appendBytes(ro, o.rodata);
  if (o.relro.n)
    padTo(ro, relroOff);
  appendBytes(ro, o.relro);
}

u32 putSymName(Vec<u8>& tab, const ObjTarget& T, const char* s) {
  u32 o = tab.n;
  if (*s == 1)
    s++;
  else if (*s != '.' && *T.symPrefix)
    putStr(tab, T.symPrefix);
  else if (*s == '.' && T.macho)  // ld64 leaves out the names with l
    putStr(tab, "l");
  putZStr(tab, s);
  return o;
}
