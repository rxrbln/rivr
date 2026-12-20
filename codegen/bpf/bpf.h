// rivr - eBPF target (RFC 9669 / Linux eBPF, little- and big-endian)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "codegen/target.h"

namespace bpf {

// r0: return value, r1..r5: arguments (caller-saved), r6..r9: callee-saved
// (saved/restored automatically by the eBPF VM across local calls),
// r10: read-only frame pointer (negative offsets into the function's frame).
enum Reg : u32 {
  R0 = 0,
  R1 = 1,
  R2 = 2,
  R3 = 3,
  R4 = 4,
  R5 = 5,
  R6 = 6,
  R7 = 7,
  R8 = 8,
  R9 = 9,
  R10 = 10,
  NPHYS_BPF = 11,
};

// Optional ISA extensions
enum Ext : u32 {
  EXT_V4 = 1u << 0,      // ISA v4 (RFC 9669): sdiv/smod, movsx, ldxs*, gotol
  EXT_KERNEL = 1u << 1,  // Linux kernel verifier limits (512B stack, <=5 args, no callx)
};

// Two-address ALU ops: r[0] = def, r[1] = use (same vreg), r[2] = src (for _X).
// Memory ops: loads r[0] = dst, r[1] = base (imm = disp);
//             stores r[0] = base, r[1] = val (imm = disp).
enum Op : u16 {
  // 64-bit ALU (register and 32-bit signed immediate)
  ADD64,
  ADD64I,
  SUB64,
  SUB64I,
  MUL64,
  MUL64I,
  DIV64,
  DIV64I,
  SDIV64,
  SDIV64I,
  MOD64,
  MOD64I,
  SMOD64,
  SMOD64I,
  OR64,
  OR64I,
  AND64,
  AND64I,
  XOR64,
  XOR64I,
  LSH64,
  LSH64I,
  RSH64,
  RSH64I,
  ARSH64,
  ARSH64I,
  NEG64,
  // 32-bit ALU (zero-extends result to 64 bits)
  MOV32,
  MOV32I,
  ADD32,
  ADD32I,
  SUB32,
  SUB32I,
  MUL32,
  MUL32I,
  DIV32,
  DIV32I,
  SDIV32,
  SDIV32I,
  MOD32,
  MOD32I,
  SMOD32,
  SMOD32I,
  OR32,
  OR32I,
  AND32,
  AND32I,
  XOR32,
  XOR32I,
  LSH32,
  LSH32I,
  RSH32,
  RSH32I,
  ARSH32,
  ARSH32I,
  NEG32,
  // ISA v4 sign-extending moves (d, s; imm = 8, 16, or 32)
  MOVSX,
  // Byte swaps (d, d; imm = 16, 32, or 64)
  BSWAP,
  // Constants and addresses
  MOV64I,  // 32-bit signed immediate into 64-bit reg
  LDDW,    // 64-bit immediate (16-byte instruction)
  LA,      // d = address of global sym + imm (LDDW + REL_ABS64)
  LAF,     // d = address of function sym (LDDW + REL_ABS64)
  LASLOT,  // d = R10 + imm (MF_FRAME, expanded to mov d, r10; add64i d, imm)
  // Loads (zero-extending; ISA v4 sign-extending LDXSB/H/W)
  LDXB,
  LDXH,
  LDXW,
  LDXDW,
  LDXSB,
  LDXSH,
  LDXSW,
  // Stores (register and 32-bit immediate)
  STXB,
  STXH,
  STXW,
  STXDW,
  STB,
  STH,
  STW,
  STDW,
  // Conditional branches: r[0] = lhs, r[1] = rhs (for _X) or imm (for _K);
  // aux = Cond (JEQ..JSLE), sym = target block
  JCC,
  JCCI,
  // Materialized compare: d = (lhs cc rhs/imm) ? 1 : 0 (aux = Cond)
  SETCC,
  SETCCI,
  // Select: d = cond ? a : b (r[0] = d, r[1] = cond, r[2] = a, r[3] = b)
  SELECT,
  // Folded compare + select: d = (a cc b/imm) ? tv : fv
  // SELECTCC: r[0]=d, r[1]=a, r[2]=b, r[3]=tv, r[4]=fv, aux=Cond
  // SELECTCCI: r[0]=d, r[1]=a, r[2]=tv, r[3]=fv, imm=imm32, aux=Cond
  SELECTCC,
  SELECTCCI,
  // Helper / syscall call: imm = helper id, aux = arg mask
  CALL_HELPER,
  // RFC 9669 BPF_ATOMIC (0xc3 / 0xdb): coff = subOp (ADD/OR/AND/XOR/XCHG [| FETCH])
  ATOMIC32,
  ATOMIC64,
  ATOMIC_CMPXCHG32,
  ATOMIC_CMPXCHG64,
  // Pseudo instructions
  P_MV,
  P_J,
  P_CALL,
  P_CALLR,
  P_TAIL,
  P_RET,
  P_ENTRY,
  P_FENCE,  // atomic_fence: RFC 9669 defines no memory ordering, so it only orders the compiler (MF_SIDE), no code
  OP_COUNT,
};

// Branch conditions (encoded directly in BPF_JMP opcode bits 7..4; bit 0 = 32-bit compare)
enum Cond : u8 {
  CW32 = 0x01,
  CEQ = 0x10,
  CGTU = 0x20,
  CGEU = 0x30,
  CSET = 0x40,   // (a & b) != 0 (native BPF_JSET)
  CNSET = 0x42,  // (a & b) == 0 (synthetic inverse of CSET: jset +1; ja)
  CNE = 0x50,
  CGTS = 0x60,
  CGES = 0x70,
  CLTU = 0xa0,
  CLEU = 0xb0,
  CLTS = 0xc0,
  CLES = 0xd0,
};

inline u8 invCond(u8 c) {
  u8 w = c & CW32;
  switch (c & ~CW32) {
  case CEQ: return CNE | w;
  case CNE: return CEQ | w;
  case CSET: return CNSET | w;
  case CNSET: return CSET | w;
  case CLTU: return CGEU | w;
  case CGEU: return CLTU | w;
  case CLEU: return CGTU | w;
  case CGTU: return CLEU | w;
  case CLTS: return CGES | w;
  case CGES: return CLTS | w;
  case CLES: return CGTS | w;
  case CGTS: return CLES | w;
  default: return CNE | w;
  }
}

enum RelKind : u16 {
  REL_ABS64 = 1,  // R_BPF_64_64: 64-bit address in LDDW
  REL_CALL = 2,   // R_BPF_64_32: 32-bit PC-relative call/jal offset in insns
  REL_JA = 3,     // 16-bit PC-relative ja offset in insns (baseline tail call)
};

inline bool fits16(i64 v) { return v >= -32768 && v <= 32767; }
inline bool fits32(i64 v) { return v >= INT32_MIN && v <= INT32_MAX; }
inline bool fits32w(i64 v, bool w32) { return w32 ? (fits32(v) || (u64)v <= UINT32_MAX) : fits32(v); }

struct BPF : Target {
  explicit BPF(bool be = false);
  bool enableExt(ExtQuery q) override;
  u32 spillSize(u8) override { return 8; }
  void isel(IRModule& m, IRFunc& f, MFunc& mf) override;
  void operands(const MInst& m, Vec<u32>& uses, Vec<u32>& defs, bool& clobber) override;
  MInst spillLoad(u32 reg, u32 slot, u8 cls) override;
  MInst spillStore(u32 reg, u32 slot, u8 cls) override;
  bool isCopy(const MInst& m, u32& d, u32& s) override;
  bool remat(const MInst& m) override {
    return (m.op == MOV64I || m.op == MOV32I || m.op == LDDW || m.op == LA || m.op == LAF) && m.nd == 1 && m.nu == 0;
  }
  u32 rematCost(const MInst& m) override {
    return (m.op == LDDW || m.op == LA || m.op == LAF || m.op == LASLOT) ? 2 : 1;
  }
  bool invariant(const MInst& m) override { return remat(m) || m.op == LASLOT; }
  void finalize(MFunc& f) override;
  void emit(MFunc& f, Obj& o) override;
  void emitStart(Obj& o, u32 mainIdx, u8 mainTy, bool args) override;
  void applyReloc(Obj& o, const Reloc& r, u64 P, u64 S) override;
  void elfRelocs(const Reloc& r, Vec<ElfReloc>& out) override;
  const char* opName(u16 op) override;
  const char* regName(u32 r, char* buf) override;
  u8 symKind(u16 op) override;
  u32 dwarfReg(u32 r) override { return r; }
};

}  // namespace bpf
