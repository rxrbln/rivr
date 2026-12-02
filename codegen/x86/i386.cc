// rivr - i386 target: the x86 backend in 32-bit mode, System V i386 ABI
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "x86.h"

namespace x86 {

const u32 retRegs32[3] = {RAX, RDX, RCX};

// The i486 baseline: bswap, xadd, cmpxchg, no cmov. Seven registers: two of
// them (esi, edi) are the allocator's spill scratch registers, five are
// allocated, eax-ebx first (they have byte forms). x87 floats in FP0-FP6,
// FP5 and FP6 the scratch ones.
void X86::init32() {
  m32 = true;
  name = "i386";
  is64 = false;
  dwarfSP = 4;
  dwarfRA = 8;
  cfaEntry = 4;
  raOnStack = true;
  elfMachine = 3;  // EM_386
  features = FT_MUL | FT_DIV | FT_ROT32 | FT_BSWAP | FT_MISALIGNED | FT_FSQRT | FT_FDIV | FT_INDEXED;
  cc = CC_I386;
  abiExt = ABI_EXT_NONE;
  elfAbs32 = elfAbsWord = 1;  // R_386_32
  baseAddr = 0x8048000;
  maxAlign = 4;  // i386 psABI: doubles and long longs 4-byte aligned

  static const u32 order[] = {RCX, RDX, RAX, RBX, RBP};
  for (u32 r : order) { ri.order[RC_INT].push(r); ri.allocatable.set(r); }
  for (u32 r : {RAX, RCX, RDX}) ri.callerSaved.set(r);
  for (u32 r : {RBX, RSI, RDI, RBP}) ri.calleeSaved.set(r);
  ri.scratch[RC_INT][0] = RSI;
  ri.scratch[RC_INT][1] = RDI;
  for (u32 r = 0; r < NFP; r++) {
    ri.cls[FP0 + r] = RC_X87;
    ri.callerSaved.set(FP0 + r);
    if (r < 5) ri.allocatable.set(FP0 + r);
  }
  for (u32 r = 1; r < 5; r++) ri.order[RC_X87].push(FP0 + r);
  ri.order[RC_X87].push(FP0);
  ri.scratch[RC_X87][0] = FP0 + 5;
  ri.scratch[RC_X87][1] = FP0 + 6;
  for (u32 r = 0; r < 8; r++) {
    ri.cls[XMM0 + r] = RC_FP;
    ri.callerSaved.set(XMM0 + r);
    if (r < 6) { ri.allocatable.set(XMM0 + r); ri.order[RC_FP].push(XMM0 + r); }
    ri.cls[MM0 + r] = RC_VEC;
    ri.callerSaved.set(MM0 + r);
    ri.allocatable.set(MM0 + r);
  }
  ri.scratch[RC_FP][0] = XMM0 + 6;
  ri.scratch[RC_FP][1] = XMM0 + 7;
}

void X86::operands32(const MInst& m, Vec<u32>& uses, Vec<u32>& defs, bool& clobber) {
  clobber = false;
  for (u32 j = 0; j < m.nd; j++) defs.push(m.r[j]);
  for (u32 j = m.nd; j < (u32)m.nd + m.nu; j++) uses.push(m.r[j]);
  switch (m.op) {
  case P_CALL: case P_CALLR:
    for (u32 r : retRegs32) defs.push(r);
    if (m.aux & RET_X87) defs.push(FP0);
    clobber = true;
    break;
  case P_RET:
    for (u32 k = 0; k < 3; k++)
      if (m.aux >> k & 1) uses.push(retRegs32[k]);
    if (m.aux & RET_X87) uses.push(FP0);
    break;
  case INT80: {
    static const u32 sysRegs[6] = {RBX, RCX, RDX, RSI, RDI, RBP};
    uses.push(RAX);
    for (u32 k = 0; k < m.aux; k++) uses.push(sysRegs[k]);
    defs.push(RAX);
    break;
  }
  case SHL: case SHR: case SAR: case ROL: case ROR: uses.push(RCX); break;
  case CQO: uses.push(RAX); defs.push(RDX); break;
  case IDIV: case DIV:
    uses.push(RAX); uses.push(RDX);
    defs.push(RAX); defs.push(RDX);
    break;
  case MULW:
    uses.push(RAX);
    defs.push(RAX); defs.push(RDX);
    break;
  // fnstsw ax
  case XCMP: if (!m.aux) defs.push(RAX); break;
  default: break;
  }
}

bool X86::enableExt32(std::string_view name) {
  if (name == "cmov" || name == "all") {
    ext |= EXT_CMOV;
    features |= FT_SELECT;
    return true;
  }
  return false;
}

u32 X86::poolEntry(IRModule& M, u64 bits, u32 size, u16 top) {
  u8 d[10];
  for (u32 k = 0; k < 8; k++) d[k] = (u8)(bits >> (8 * k));
  d[8] = (u8)top;
  d[9] = (u8)(top >> 8);
  for (u32 g : pool) {
    const Vec<u8>& x = M.globals[g].data;
    bool same = x.n == size;
    for (u32 k = 0; k < size && same; k++) same = x.p[k] == d[k];
    if (same) return g;
  }
  Global& g = M.globals.add();
  char nm[32];
  snprintf(nm, sizeof nm, ".Lfp%u", M.globals.n - 1);
  g.name = strtab.intern(nm);
  g.align = size > 8 ? 16 : size;
  for (u32 k = 0; k < size; k++) g.data.push(d[k]);
  pool.push(M.globals.n - 1);
  return M.globals.n - 1;
}

// call main, exit(eax) by int 0x80
void X86::emitStart32(Obj& o, u32 mainIdx, u8 mainTy) {
  o.startOff = o.text.n;
  put8(o.text, 0xE8);
  o.relocs.push(Reloc{o.text.n, REL_PC32, RS_FUNC, mainIdx, -4});
  put32(o.text, 0);
  if (mainTy != IT_VOID) { put8(o.text, 0x89); put8(o.text, 0xC3); }  // mov ebx, eax
  else { put8(o.text, 0x31); put8(o.text, 0xDB); }                   // xor ebx, ebx
  put8(o.text, 0xB8); put32(o.text, 1);                              // mov eax, exit
  put8(o.text, 0xCD); put8(o.text, 0x80);
  o.startSize = o.text.n - o.startOff;
}

} // namespace x86

Target* targetI386() { return new x86::X86(true); }
