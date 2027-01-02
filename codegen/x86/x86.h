// rivr - x86 targets: x86-64 and 32-bit i386 share the backend
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "codegen/target.h"

namespace x86 {

enum Reg : u32 {
  RAX = 0,
  RCX = 1,
  RDX = 2,
  RBX = 3,
  RSP = 4,
  RBP = 5,
  RSI = 6,
  RDI = 7,
  R8 = 8,
  R9 = 9,
  R10 = 10,
  R11 = 11,
  R12 = 12,
  R13 = 13,
  R14 = 14,
  R15 = 15,
  XMM0 = 64,
  XMM14 = 78,
  XMM15 = 79,   // SSE registers as their own class
  MM0 = 80,     // MMX mm0..mm7, vectors with the MMX unit
  FP0 = 88,     // i386: x87 FP0..FP6, virtual until the stackifier (x87.cc)
  ZMM16 = 112,  // AVX-512 zmm16..zmm31, vectors with that unit
};
const u32 NFP = 7, X87_DEPTH = 8;  // virtual x87 registers, slots of the x87 stack
const u32 NMM = 8;                 // MMX registers
const u32 NOP_MAX = 9;             // bytes of the longest nop the SDM recommends
const u32 NOP32_MAX = 7;           // i386: of the longest lea nop
inline bool isX87(u32 r) { return r >= FP0 && r < FP0 + NFP; }
inline bool isMM(u32 r) { return r >= MM0 && r < MM0 + NMM; }

// vector operations: aux bits X_W (REX.W, EVEX.W), X_VEX (VEX.256, three
// operands d, a, b without the two-address copy; VEX.128 with X_V128),
// X_MMX (mm registers, no prefix), X_EVEX (EVEX.512, three operands),
// X_MASK (under k1, zeroing for loads), X_MEM (the source r[2] the base of a
// memory operand at imm: a spill slot, X86::foldSpill); the log2 lane bytes at X_LANE
enum : u32 { X_W = 1u << 0,
             X_VEX = 1u << 1,
             X_MMX = 1u << 2,
             X_EVEX = 1u << 3,
             X_MASK = 1u << 4,
             X_V128 = 1u << 5,
             X_ALIGN = 1u << 6,
             X_MEM = 1u << 7,
             X_LANE = 8,
             X_FLT = 1u << 10,
             X_BLK = 12,
             X_FMA = 16,
             X_FMA213 = 1u << 18,
             X_V256 = 1u << 19,
             X_KREG = 20,
             X_KMASK = 1u << 22,
             X_POOL = 1u << 23 };
// Op::VMach's instruction: the opcode byte, its prefix (0, 66, F3, F2) << 8 and
// map << 10 as vxB has them, and what the operands are
enum XMach : u32 { XM_W = 1u << 12,
                   XM_256 = 1u << 13,
                   XM_IMM = 1u << 14,     // an immediate byte at bit 16
                   XM_UNARY = 1u << 15,   // no second operand to a result that is another register
                   XM_GROUP = 1u << 24,   // opcode extension at bit 25, the result over the operand (shifts by the immediate)
                   XM_RM = 1u << 28,      // the result is the r/m operand
                   XM_VEX = 1u << 29,     // VEX.128 only (BMI2 on general registers)
                   XM_PCMPSTR = 0xd60 };  // pcmpestrm, pcmpestri, pcmpistrm, pcmpistri: (a, b[, a's length, b's])
// AVX-512's in the upper half, their operands in the order [tied,] a[, b][, the merged one][, the
// mask][, imm8 or an index' scale][, rounding], masks in general registers
enum XMach512 : u64 { XM_EVEX = 1ull << 32,
                      XM_512 = 1ull << 33,
                      XM_KDEF = 1ull << 34,  // the result is a mask
                      XM_KUSE = 1ull << 35,  // a is a mask
                      XM_MASK = 1ull << 36,
                      XM_ZERO = 1ull << 37,   // lanes without the mask become 0
                      XM_MERGE = 1ull << 38,  // and else those of an operand before the mask
                      XM_TIED = 1ull << 39,   // the first operand is the result's register
                      XM_ROUND = 1ull << 40,  // the last constant is _MM_FROUND_*
                      XM_SAE = 1ull << 41,    // of which the instruction has only the suppression of exceptions
                      XM_LOAD = 1ull << 42,
                      XM_STORE = 1ull << 43,
                      XM_VSIB = 1ull << 44,  // b is an index of the address
                      XM_B = 1ull << 45,     // EVEX.b, with it L'L at bit 46 (isel)
                      XM_MEM = XM_LOAD | XM_STORE };
// the targets with it: SSE2's registers or MMX's (not SSE without SSE2)
inline bool vecMachine(const Target& T) {
  return (T.cc == CC_SYSV_X64 || T.cc == CC_MS_X64 || T.cc == CC_I386) && (T.vec.casts || T.vec.bytes == 8);
}
// SSSE3, SSE4.1 and AVX are levels: each includes the ones before, AVX2 all
enum Ext : u32 { EXT_AVX2 = 1u << 0,
                 EXT_MMX = 1u << 1,
                 EXT_3DNOW = 1u << 2,
                 EXT_AVX512 = 1u << 3,
                 EXT_SSSE3 = 1u << 4,
                 EXT_SSE41 = 1u << 5,
                 EXT_AVX = 1u << 6 };
// AMD's extended 3DNow! (K6-2+, K6-III+, Athlon; with EXT_3DNOW)
const u32 EXT_3DNOWEXT = 1u << 14;
// 3DNow!'s f32 lanes (AMD 21928): pi2fd truncates, so it converts integers
// of 25 signed bits (at most 2^24 in magnitude) exactly
const u32 VC_3DNOW = VC_FADD | VC_FMUL | VC_FMIN | VC_CMP | VC_LT | VC_LOGIC | VC_RED | VC_CVT | VC_FAPPROX;
const u8 CVT_3DNOW = 25;
// i386: scalar floats in SSE registers (SSE f32, SSE2 also f64), P6 cmov
enum Ext32 : u32 { EXT_SSE = 1u << 7,
                   EXT_SSE2 = 1u << 8,
                   EXT_CMOV = 1u << 9 };
// i386: SSE3's fisttp, truncating x87 stores to integers (Prescott; with SSE2)
const u32 EXT_SSE3 = 1u << 15;
// F16C half precision conversions (with AVX: Ivy Bridge, Bulldozer)
const u32 EXT_F16C = 1u << 10;
// scalar extensions beside the vector units: BMI1, BMI2, LZCNT (ABM), POPCNT, MOVBE, ERMS, FSRM
const u32 EXT_BMI = 1u << 11, EXT_BMI2 = 1u << 12, EXT_LZCNT = 1u << 13, EXT_POPCNT = 1u << 17, EXT_MOVBE = 1u << 19;
const u32 EXT_ERMS = 1u << 20, EXT_FSRM = 1u << 21;
// FMA4 (AMD Family 15h; with AVX): four operand fused multiply-adds
const u32 EXT_FMA4 = 1u << 22;
const u32 EXT_AVX512VNNI = 1u << 23;
const u32 EXT_SHA = 1u << 24, EXT_AES = 1u << 25;
const u32 EXT_AVX512VPOPCNTDQ = 1u << 26, EXT_AVX512BITALG = 1u << 27;
const u32 EXT_VPCLMULQDQ = 1u << 28, EXT_AVXVNNI = 1u << 29, EXT_AVX512FP16 = 1u << 30;
const u32 EXT_SCALAR = EXT_BMI | EXT_BMI2 | EXT_LZCNT | EXT_POPCNT | EXT_MOVBE | EXT_ERMS | EXT_FSRM | EXT_SHA | EXT_AES;
const u32 EXT_SSE42 = 1u << 16;
const u32 EXT_PCLMUL = 1u << 18;
const u32 FP_F16 = 4;  // scalar float aux bit for AVX-512 FP16 (*sh / vmovsh / vmovw)

// two-address operations have r[0] = def and r[1] = use of the same vreg
enum Op : u16 {
#define OP(op, ...) op,
#include "codegen/x86/ops.def"
  OP_COUNT
};

enum XKind : u32 { XK_F32,
                   XK_F64,
                   XK_I16,
                   XK_I32,
                   XK_I64,
                   XK_F80,
                   XK_POOL = 8,
                   XK_TRUNC = 16 };  // XST of an integer by fisttp (SSE3)
enum XArith : u32 { XA_ADD,
                    XA_MUL,
                    XA_SUB,
                    XA_DIV,
                    XA_REV = 8 };
enum XUnary : u32 { XU_CHS,
                    XU_ABS,
                    XU_SQRT };

// read-modify-write: the r/m opcode (8-bit form one below), the 0x81/0x83 /digit
inline constexpr RmwForm rmwForms[] = {
    {::Op::Add, true, ADDMR, ADDMI, 0x01, 0},
    {::Op::Sub, false, SUBMR, SUBMI, 0x29, 5},
    {::Op::And, true, ANDMR, ANDMI, 0x21, 4},
    {::Op::Or, true, ORMR, ORMI, 0x09, 1},
    {::Op::Xor, true, XORMR, XORMI, 0x31, 6},
};

enum Cond : u8 { CB = 2,
                 CAE = 3,
                 CE = 4,
                 CNE = 5,
                 CBE = 6,
                 CA = 7,
                 CS = 8,
                 CNS = 9,
                 CP = 10,
                 CNP = 11,
                 CL = 12,
                 CGE = 13,
                 CLE = 14,
                 CG = 15 };
// the condition of a compare with its operands swapped, -1 for others
inline i32 swappedCc(u8 cc) {
  switch (cc) {
  case CE:
  case CNE: return cc;
  case CB: return CA;
  case CA: return CB;
  case CAE: return CBE;
  case CBE: return CAE;
  case CL: return CG;
  case CG: return CL;
  case CGE: return CLE;
  case CLE: return CGE;
  default: return -1;
  }
}
inline u32 fprec(u8 ty) { return ty == IT_F64 ? 1 : 0; }  // f16 needs AVX512-FP16, f128 a library
enum RelKind : u16 { REL_PC32,
                     REL_PC32_1,
                     REL_PC32_2,
                     REL_PC32_3,
                     REL_PC32_4,
                     REL_PC32_5,
                     REL_CALL32,
                     REL_ABS32,  // x86-64: sign extended
                     REL_ABS64,
                     REL_TPOFF32,
                     REL_SECREL,
                     REL_GOTTPOFF,
                     REL_GOTPCREL };

inline constexpr u32 argRegs[] = {RDI, RSI, RDX, RCX, R8, R9, RAX};  // RAX: al, of calls of '...'
inline constexpr u32 jitArgRegs[] = {RDI, RSI, RDX, RCX, R8, R9, R10, R11};
const u32 CALL_JIT_CLOBBER = 1u << 20;  // P_CALL/P_CALLR aux: callee uses CC_JIT (clobbers callee-saved regs)
// the registers of integer results 0-6 (several results)
inline constexpr u32 retRegs[] = {RAX, RDX, RDI, RSI, RCX, R8, R9};
// system call arguments: syscall's, i386's int 0x80
inline constexpr u32 sysRegs[] = {RDI, RSI, RDX, R10, R8, R9}, sysRegs32[] = {RBX, RCX, RDX, RSI, RDI, RBP};
// Microsoft x64: the argument registers (xmm0-xmm3 at the same positions),
// those of integer results 0-4
inline constexpr u32 winRegs[] = {RCX, RDX, R8, R9}, winRetRegs[] = {RAX, RDX, RCX, R8, R9};
inline u32 argRegOf(bool win, u32 k) { return win ? winRegs[k] : argRegs[k]; }
inline u32 retRegOf(bool win, u32 k) { return win ? winRetRegs[k] : retRegs[k]; }

inline MInst m2(u16 op, u32 d, u32 b) { return mR(op, d, d, b); }
inline MInst m2i(u16 op, u32 d, i64 imm) { return mI(op, d, d, imm); }
inline MInst mRR(u16 op, u32 d, u32 s) { return mI(op, d, s, 0); }
inline MInst mRRi(u16 op, u32 d, u32 s, i64 imm) { return mI(op, d, s, imm); }
inline MInst mLd(u16 op, u32 d, u32 base, i64 disp) { return mI(op, d, base, disp); }
inline MInst mSt(u16 op, u32 base, u32 val, i64 disp) { return mS(op, base, val, disp); }
inline MInst mRI(u32 d, i64 imm) {
  MInst m;
  m.op = MOVRI;
  m.nd = 1;
  m.r[0] = d;
  m.imm = imm;
  return m;
}
inline MInst mMV(u32 d, u32 s) { return mRR(P_MV, d, s); }

// the bytes of the program's start (emitStart)
struct StartCode {
  Obj& o;
  void put(std::initializer_list<u8> bytes) { appendBytes(o.text, bytes.begin(), (u32)bytes.size()); }
  // a relocated 32-bit field
  void word(Reloc r) {
    r.off = o.text.n;
    o.relocs.push(r);
    put32(o.text, 0);
  }
  void call(u32 fn) {
    put({0xE8});
    word(Reloc{0, REL_PC32, RS_FUNC, fn, -4});
  }
  // register r = main's result, 0 without one
  void result(bool ret, u8 r) { put({(u8)(ret ? 0x89 : 0x31), (u8)(0xC0 | (ret ? 0 : r << 3) | r)}); }
  // the zeroed abi::IoRing at the stack pointer with a kExit SQE
  void exitRing() {
    put({0xC7, 0x44, 0x24, 0x04, 0x01, 0x00, 0x00, 0x00});  // mov dword [sp+4], 1 (sq_tail)
    put({0xC7, 0x44, 0x24, 0x10, 0x10, 0x00, 0x00, 0x00});  // mov dword [sp+16], 16 (capacity)
    put({0xC7, 0x44, 0x24, 0x14, 0x0F, 0x00, 0x00, 0x00});  // mov dword [sp+20], 15 (mask)
    put({0xC6, 0x44, 0x24, 0x40, 0x05});                    // mov byte [sp+64], 5 (kExit)
  }
  void enterRing() {
    put({0xB8, 0x01, 0x00, 0x00, 0x00});  // mov eax, 1 (kRingEnter)
    put({0xCD, 0x80, 0xEB, 0xFE});        // int 0x80; jmp $
  }
};
struct X86 : Target {
  u32 immCost(::Op op, i64 v) const override { return v >= INT32_MIN && v <= INT32_MAX ? 0 : 1; }
  bool m32 = false;   // i386: 32-bit mode, x87 floats (i386.cc, x87.cc)
  bool krnl = false;  // krnl microkernel: int $0x80 IoRing ABI, baseAddr 0x1000000000
  u8 flagsCache[OP_COUNT] = {};
  void initFlagsCache();
  explicit X86(bool i386 = false, bool macos = false, bool krnl = false, bool windows = false, bool ilp32 = false,
               bool dos = false);
  void isel(IRModule& m, IRFunc& f, MFunc& mf) override;
  const char* atomic64() override;
  void operands(const MInst& m, Vec<u32>& uses, Vec<u32>& defs, bool& clobber) override;
  void schedInfo(const MInst& m, SchedInfo& s) override;
  u32 flagsRes() override { return RES0; }
  bool addImm(const MInst& m, u32& r, i64& k) override;
  bool dispFits(const MInst& m, i64 d) override;
  bool earlyDef(const MInst& m) override { return m.op == VMACHM && (m.imm & XM_VSIB); }
  SpillForm spillForm(u32 reg, u8 cls) override;
  bool reloadCopy(u32 d, u32 s, MInst& m) override;
  bool fullCopy(const MInst& m) override;
  bool foldSpill(const MFunc& f, MInst& m, u32 j, u32 slot) override;
  // x87 values spill as 80 bits: intermediates may lie outside the double
  // range; vectors whole, aligned as the ABI's stack (16 bytes) at most,
  // through unaligned moves
  u32 spillSize(u8 cls) override { return cls == RC_VEC ? vec.maxBytes() : m32 && cls == RC_INT ? 4
                                                                       : cls == RC_X87          ? 16
                                                                                                : 8; }
  u32 spillAlign(u8 cls) override { return std::min(spillSize(cls), stackAlign); }  // (moves that need none)
  bool vecSpills() override { return true; }
  // the aux bits of a whole vector move of the unit
  u32 vecAux() const;
  // vector operations d = a op s whose s may be a memory operand (X_MEM)
  static bool vecFold(u16 op) {
    return (op >= PADDB && op <= PUNPCKHDQ) || (op >= PFADD && op <= PFACC) || (op >= PMINSB && op <= PMAXUD) ||
           (op >= ADDPH && op <= MAXPH) || op == PMADDWD;
  }
  bool isCopy(const MInst& m, u32& d, u32& s) override;
  bool onePlace(const MInst& m) override { return m.op == PCBASE || (m.flags & MF_HERE); }
  bool remat(const MInst& m) override {
    if (m.nd == 1 && !m.nu &&
        ((m.op == MOVDQU_LD && (m.flags & MF_DATA) && (m.aux & X_POOL)) || m.op == VZERO || m.op == VONES ||
         m.op == FZERO || m.op == P_LA || m.op == P_LAF || (m.op == LDF && (m.aux & XK_POOL))))
      return true;
    if (m.op == LEA && (m.flags & MF_FRAME) && m.nd == 1 && m.nu == 1 && m.r[1] == RSP)
      return true;
    if ((m.flags & MF_INARG) && m.nd == 1 && m.nu == 1 && m.r[1] == RSP &&
        (m.op == LD64 || m.op == LD32U || m.op == LD32S || m.op == LDF || (m32 && m.op == XLD)))
      return true;
    if (m32 && m.nd == 1 && !m.nu && ((m.op == XLD && (m.aux & XK_POOL)) || m.op == XCONST))
      return true;
    return m.op == MOVRI && m.nd == 1 && m.nu == 0;
  }
  u32 rematCost(const MInst& m) override {
    if (!m32 && m.op == MOVRI && !fits32(m.imm) && (u64)m.imm > 0xffffffffull)
      return 2;
    return 1;
  }
  bool invariant(const MInst& m) override;
  MInst addIndex(u32 d, u32 base, u32 index, u32 shift) override;
  bool enableExt(ExtQuery q) override;
  void sse2Unit();
  bool enableExt64(ExtQuery q);
  bool prefetch = false;  // --cpu +prefetch
  void afterAlloc(MFunc& f) override;
  void flagsLive(const MFunc& f, Vec<u64>& in);
  void keepFlags(MFunc& f);
  void finalize(MFunc& f) override;
  u8 flagsRW(const MInst& m);
  bool writesFlags(const MInst& m) override { return (flagsRW(m) & 2) != 0; }
  bool optCompare(MFunc& f, const Vec<u64>& in);
  bool fromAlu(const MFunc& f, const MBlock& b, u32 k, u32 r);
  void emit(MFunc& f, Obj& o) override;
  void emitStart(Obj& o, u32 mainIdx, u8 mainTy, bool args) override;
  void applyReloc(Obj& o, const Reloc& r, u64 P, u64 S) override;
  void elfRelocs(const Reloc& r, Vec<ElfReloc>& out) override;
  u16 coffReloc(const Reloc& r, i64& addend) override;
  static void importArgs(Obj& o, u32 k, i32 bytes);
  const char* opName(u16 op) override;
  const char* regName(u32 r, char* buf) override;
  u8 symKind(u16 op) override;
  u32 dwarfReg(u32 r) override;
  // emms or femms between MMX code and x87 code, calls and returns (x87.cc)
  void placeEmms(MFunc& f);
  // i386
  void init32();
  bool enableExt32(ExtQuery q);
  // -mieee: x87 results rounded to their type at each operation (else
  // they keep the 80-bit registers' range and precision until stored)
  bool ieee = false;
  bool machineOption(std::string_view name) override;
  void emitStart32(Obj& o, u32 mainIdx, u8 mainTy, bool args);
  // PE start code: the runtime function of main's arguments, the import of ExitProcess
  u32 peExit(Obj& o);
  void finishText(Obj& o) override;
  u32 pcThunk(Obj& o, u32 r);
  void stackify(MFunc& f);
  // read-only constants of the module (floats, control words): size bytes
  // of bits, an 80-bit one's sign and exponent in top
  Vec<u32> pool;
  const IRModule* vecPoolMod = nullptr;
  void resetPool() override {
    Target::resetPool();
    pool.clear();
    vecPoolMod = nullptr;
  }
  u32 poolEntry(IRModule& M, u64 bits, u32 size, u16 top = 0);
  u32 vecPoolEntry(IRModule& M, const u8* d, u32 size);
};

// i386 results: eax, edx (a pair's high word), ecx; P_RET and P_CALL aux
// bits 0-2 for them, bit 3 for st(0); P_RET imm: argument bytes it pops
inline constexpr u32 retRegs32[] = {RAX, RDX, RCX};
const u32 RET_X87 = 1u << 16;  // st(0), the bit above it st(1)

}  // namespace x86
