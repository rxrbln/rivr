// rivr - Alpha frame layout, trap shadows, branch relaxation and binary encoding
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Addresses come from gp, which a function that needs one computes at its
// entry: br gets the PC, ldah and lda add gp - PC (R_ALPHA_GPDISP), then
// each address is an ldah and an lda, or the access itself, of S - gp
// (GPRELHIGH, GPRELLOW). In rivr's own executables and the JIT, gp is the
// start of the text; the system linker places its own.
#include "alpha.h"
#include "codegen/emit.h"
#include "codegen/frame.h"

namespace alpha {

static constexpr char opNames[] =
#define OP(op, name, ...) name "\0"
#include "codegen/alpha/ops.def"
    ;

// an opcode and its function code
static constexpr u32 code(u32 opc, u32 fn = 0) { return opc << 16 | fn; }
static constexpr OpRow<u32> ops[OP_COUNT + 1] = {
#define OP(op, name, ...) {__VA_ARGS__},
#include "codegen/alpha/ops.def"
};
// a row past the opcodes (OP_ASM, OP_TABLE, markers): zeros
static const OpRow<u32>& row(u32 op) { return ops[std::min<u32>(op, OP_COUNT)]; }

static constexpr char intNames[] =
    "v0\0t0\0t1\0t2\0t3\0t4\0t5\0t6\0"
    "t7\0s0\0s1\0s2\0s3\0s4\0s5\0fp\0"
    "a0\0a1\0a2\0a3\0a4\0a5\0t8\0t9\0"
    "t10\0t11\0ra\0pv\0at\0gp\0sp\0zero\0";
static_assert(countStrs(intNames) == 32, "intNames");

bool Alpha::enableExt(ExtQuery q) {
  // FIX: square root, moves between the register files; CIX: ctlz, cttz, ctpop;
  // MVI: byte/halfword vector min/max/usat; prefetch: loads to $31/$f31
  static const ExtEntry exts[] = {
      {"fix", EXT_FIX, FT_FSQRT | FT_FMOVE},
      {"cix", EXT_CIX, FT_CLZ | FT_CTZ | FT_POPCNT},
      {"mvi", EXT_MVI, FT_VEC},
      {"prefetch", 0, FT_PREFETCH},
  };
  if (!enableExtTable(q, exts, countof(exts)))
    return false;
  if (ext & EXT_MVI) {
    vec.bytes = vec.align = 8;
    vec.realign = true;
    vec.regs = 16;
    // byte compares and search loops by the base ISA's cmpbge (and cttz with CIX)
    vec.caps[0] = VC_LOGIC | VC_SMIN | VC_UMIN | VC_USAT | VC_CMP;
    vec.alignSearch = true;
    vec.cmpCost = 4;
    vec.caps[1] = VC_LOGIC | VC_SMIN | VC_UMIN | VC_USAT;
    vec.caps[2] = VC_LOGIC;
    // PERR (Alpha Architecture Reference Manual 4.13.2): a sum of absolute differences
    vec.accw = 8;
    vec.sad = true;
  }
  return true;
}

bool Alpha::machineOption(std::string_view name) {
  if (name == "ieee")
    ieee = true;
  else if (name == "no-ieee")
    ieee = false;
  else
    return false;
  return true;
}

// R_ALPHA_BRADDR of bsr; LITERAL, an address in the GOT; GPDISP from the ldah to
// its lda 4 bytes on; GPRELHIGH, GPRELLOW of ldah and lda (or the access)
static const RelocRow relocRows[] = {
    {REL_BRADDR, 0, 7, 0x1fffff, 2},
    {REL_LITERAL, 0, 4},
    {REL_GPDISP, 0, 6, 0xffff, 16, 0x8000, 4},
    {REL_GPDISP, 4, 0, 0xffff},
    {REL_GPREL_PAIR, 0, 17, 0xffff, 16, 0x8000},
    {REL_GPREL_PAIR, 4, 18, 0xffff},
    {REL_TPREL_PAIR, 0, 39, 0xffff, 16, 0x8000},
    {REL_TPREL_PAIR, 4, 40, 0xffff},
};

Alpha::Alpha(bool krnl) : krnl(krnl) {
  setRelocs(relocRows);
  trap = 0x00000081;  // call_pal bugchk
  trapBytes = 4;
  name = krnl ? "alpha-krnl" : "alpha";
  frameEdges = saveApart = true;
  elfMachine = 0x9026;  // EM_ALPHA
  dwarfSP = SP;
  dwarfRA = RA;
  abiExt = ABI_EXT_SEXT32;
  cc = CC_ALPHA;
  if (!krnl)  // call_pal wruniq, rduniq
    tls = {"asm volatile(0x9f as u32 : : \"a0\"(tp));", 71, 16, 0, 18, "asm volatile(0x9e as u32 : \"v0\"(tp));"};
  longDouble = RF_QUAD;
  shAdd = shSub = 0xc;                                                                          // s4addq, s8addq, s4subq, s8subq
  features = FT_PREFETCH_OP | FT_ATOMIC | FT_MUL | FT_SELECT | FT_FMINMAX | FT_FDIV | FT_ANDN;  // EV56: no division, FIX adds sqrt and register moves
  elfAbs32 = 1;                                                                                 // R_ALPHA_REFLONG
  elfAbsWord = 2;                                                                               // R_ALPHA_REFQUAD
  elfRelative = 27;                                                                             // R_ALPHA_RELATIVE (glibc adds the base to the word, the addend unused)
  hashEnt = 8;                                                                                  // BFD's alpha_elf_size_info, glibc's Elf_Symndx of Linux/Alpha
  // without a vector unit: lanes in integer words, byte masks by cmpbge
  wordLanes = 12;
  features |= FT_ZBYTES | FT_UFTOI;
  pageSize = 8192;
  // the 21164's 32-byte Dcache blocks (21164 Hardware Reference Manual 2.1.6.1)
  prefetchAhead = 256;
  prefetchLine = 32;
  baseAddr = krnl ? 0x1000000000ULL : 0x120000000ULL;
  schedModel = "ev5";
  // temporaries, v0, the arguments last first, then the callee saved
  static constexpr u8 order[] = {1, 2, 3, 4, 5, 6, 7, 8, 24, 25, 27, 0, 21, 20, 19, 18, 17, 16,
                                 9, 10, 11, 12, 13, 14, 15};
  initRegs(RC_INT, order, countof(order), 0, T8, T9, 3);
  setRange(ri.callerSaved, 0, 8);
  setRange(ri.callerSaved, 16, 25);
  ri.callerSaved.set(27);
  ri.ra = RA;
  setRange(ri.calleeSaved, S0, S6);
  // $f28 is the emitter's, $f29 and $f30 the spill scratch, $f31 zero
  static constexpr u8 forder[] = {10, 11, 12, 13, 14, 15, 22, 23, 24, 25, 26, 27, 1, 0, 21, 20, 19, 18, 17, 16,
                                  2, 3, 4, 5, 6, 7, 8, 9};
  // not the float ones: finalize drops their frame loads before P_KEEP as spill reloads
  initRegs(RC_FP, forder, countof(forder), F0, FS0, FS1, 0);
  addRange(RC_FP, F0, F0 + 1, false, false, 1);
  addRange(RC_FP, F0 + 2, F0 + 9, false, false, -1);
  addRange(RC_FP, F0 + 10, F0 + 30, false, false, 1);
  ri.cls[F0 + 31] = RC_FP;
  // t8-t9 and fs0-fs1 are ri.scratch; at and f28 are emitter scratch; pv is procedure value
  setRange(ri.localRegs, 0, 8);
  setRange(ri.localRegs, 16, 21);
  setRange(ri.localRegs, 24, 25);
  setRange(ri.localRegs, F0, F0 + 1);
  setRange(ri.localRegs, F0 + 10, F0 + 27);
  ri.directCall = P_CALL;
  ri.tailCall = P_TAIL;
  ri.entry = P_ENTRY;
  static constexpr ImpOpBits imp = ops;
  impOpBits = imp.w;
}

void Alpha::operands(const MInst& m, Vec<u32>& uses, Vec<u32>& defs, bool& clobber) {
  static constexpr u8 regs[] = {A0, A0 + 1, A0 + 2, A0 + 3, A0 + 4, A0 + 5, V0, 0,
                                FA0, FA0 + 1, FA0 + 2, FA0 + 3, FA0 + 4, FA0 + 5, F0, F1};
  static constexpr CallOps co = {P_ENTRY, P_CALL, P_CALLR, P_TAIL, P_RET, countof(regs), regs, 0xff7fu};
  if (stdOperands(m, co, uses, defs, clobber))
    return;
  // the kernel keeps the saved registers, gp and ra, not the temporaries
  if (m.op == P_SYS) {
    uses.push(V0);
    for (u32 k = 0; k < m.aux; k++)
      uses.push(A0 + k);
    for (u32 r = V0; r <= 8; r++)
      defs.push(r);
    for (u32 r = A0; r <= 25; r++)
      defs.push(r);
    defs.push(PV);
  }
  if (m.op == ATOMIC_CAS || (m.op == ATOMIC_RMW && m.imm != AO_FENCE)) {
    for (u32 k = 0; k < (m.op == ATOMIC_CAS ? 3u : 2u); k++)
      uses.push(A0 + k);
    defs.push(V0);
    defs.push(T0);
  }
}

// the classes of the 21164's pipes (its Hardware Reference Manual, table
// 2-8): shifts, byte operations, stores and the multiplier E0, adds, logic,
// compares, cmov and loads either integer pipe; pseudo operations with
// branches and calls are barriers
void Alpha::schedInfo(const MInst& m, SchedInfo& s) {
  if (applySched(m, s, row(m.op).sched))
    return;
  if (m.op == PREFETCH) {
    s.cls = OC_LOAD;
    s.addr = 1;
  }
}

// li sequences, addresses, constants (aux 1: a load from the pool)
bool Alpha::invariant(const MInst& m) {
  return row(m.op).flags & OF_INV || ((m.op == LDQ || m.op == LDS || m.op == LDT) && m.aux == 1);
}

SpillForm Alpha::spillForm(u32, u8 cls) { return cls == RC_FP ? SpillForm{LDT, STT, SP} : SpillForm{LDQ, STQ, SP}; }
bool Alpha::isCopy(const MInst& m, u32& d, u32& s) { return isCopyOp(m, d, s, P_MV, P_FMV); }

static bool isStore(u16 op) { return op >= STB && op <= STT; }
static bool isLoad(u16 op) { return op >= LDBU && op <= LDT; }
// a memory access whose high part goes through $at: stores and float
// loads of globals or beyond 16-bit displacements
static bool usesAt(const MInst& m) {
  if (m.op == PREFETCH)
    return (m.flags & MF_DATA) || !fits16(m.imm);
  if (row(m.op).fmt != F_MEM || m.op == LDA || m.op == LDAH)
    return false;
  if (!(m.flags & MF_DATA) && fits16(m.imm))
    return false;
  return isStore(m.op) || m.op == LDS || m.op == LDT;
}
// instructions that transfer control or contain a branch, and inline
// assembly, whose contents the shadows cannot see
static bool control(u16 op) {
  return op == OP_ASM || row(op).fmt == F_BR || op == P_J || op == P_CALL || op == P_CALLR || op == P_TAIL || op == P_RET || op == P_JR ||
         op == P_SYS || op == ATOMIC_RMW || op == ATOMIC_CAS || op == P_FSET || op == P_GP || op == P_LAB;
}

// Software completion of IEEE exceptions (Alpha Architecture Handbook,
// 4.7.7.3): the shadow of a trapping
// operation, up to a trapb, holds no branch and writes no register twice
// nor one read in it; an operation that overwrites its own operand
// computes into $f28 and is closed at once.
void Alpha::trapShadows(MFunc& f) {
  Vec<u32> uses, defs;
  for (MBlock& b : f.blocks) {
    Vec<MInst> out;
    out.reserve(b.insts.n);
    bool open = false, memUsed = false;
    RegSet used, defd;
    auto close = [&](const MInst& at) {
      MInst& t = pushP(out, TRAPB);
      t.line = at.line;
      t.file = at.file;
      t.site = at.site;
      open = false;
    };
    for (MInst m : b.insts) {
      if ((m.flags & MF_DBG) || m.op == OP_TABLE) {
        out.push(m);
        continue;
      }
      bool clob = false;
      uses.clear();
      defs.clear();
      instOperands(*this, f, m, uses, defs, clob);
      if (usesAt(m))
        defs.push(AT);
      if (open) {
        bool conflict = clob || control(m.op);
        for (u32 d : defs)
          conflict |= defd.has(d);
        if (!conflict) {
          for (u32 u : uses)
            used.set(u);
          for (u32 d : defs)
            defd.set(d);
          memUsed |= isLoad(m.op);
          for (u32 d : defs)
            conflict |= used.has(d);
          conflict |= isStore(m.op) && memUsed;
          if (!conflict) {
            out.push(m);
            continue;
          }
        }
        close(m);
      }
      if (!traps(m.op)) {
        out.push(m);
        continue;
      }
      if (m.r[0] == m.r[1] || m.r[0] == m.r[2]) {
        MInst c = mMV(m.r[0], FTMP);
        c.op = P_FMV;
        c.line = m.line;
        c.file = m.file;
        c.site = m.site;
        m.r[0] = FTMP;
        out.push(m);
        close(m);
        out.push(c);
        continue;
      }
      out.push(m);
      open = true;
      used = RegSet();
      defd = RegSet();
      for (u32 u : uses)
        used.set(u);
      for (u32 d : defs)
        defd.set(d);
      memUsed = false;
    }
    if (open)
      close(out.back());
    b.insts = std::move(out);
  }
}

void Alpha::finalize(MFunc& f) {
  // P_KEEP goes, with the reloads of its spilled operands into the scratch
  // registers right before it, unless a later instruction reads the reload
  Vec<u32> uses, defs;
  auto readLater = [&](const MBlock& b, u32 from, u32 r) {
    for (u32 j = from; j < b.insts.n; j++) {
      bool clob;
      uses.clear();
      defs.clear();
      instOperands(*this, f, b.insts[j], uses, defs, clob);
      for (u32 u : uses)
        if (u == r)
          return true;
      for (u32 d : defs)
        if (d == r)
          return false;
    }
    return false;  // scratch registers do not live across blocks
  };
  for (MBlock& b : f.blocks) {
    u32 k = 0;
    for (u32 j = 0; j < b.insts.n; j++) {
      const MInst& m = b.insts[j];
      if (m.op != P_KEEP) {
        b.insts[k++] = m;
        continue;
      }
      while (k && b.insts[k - 1].op == LDT && (b.insts[k - 1].flags & MF_FRAME) &&
             (b.insts[k - 1].r[0] == FS0 || b.insts[k - 1].r[0] == FS1) && !readLater(b, j + 1, b.insts[k - 1].r[0]))
        k--;
    }
    b.insts.resize(k);
  }
  // outgoing arguments, the return address and saved registers near sp,
  // then the slots
  FrameSpec spec;
  spec.sp = SP;
  spec.nPhys = NPHYS;
  spec.maxFrame = 0x7fff0000;
  spec.order = FO_RA_SAVED_SLOTS;
  FrameResult fr;
  layoutFrame(f, spec, fr);
  emitStandardFrame(f, fr, StdFrameOps{LDA, STQ, LDQ, STT, LDT, STQ, LDQ, P_RET, P_TAIL, SP, RA, false, P_J});
  if (ieee)
    trapShadows(f);
}

// --- encoding ---

static u32 mem(u32 opc, u32 ra, u32 rb, i64 disp) { return opc << 26 | (ra & 31) << 21 | (rb & 31) << 16 | ((u32)disp & 0xffff); }
static u32 bra(u32 opc, u32 ra, i64 words) { return opc << 26 | (ra & 31) << 21 | ((u32)words & 0x1fffff); }
static u32 opr(u32 opc, u32 fn, u32 ra, u32 rb, u32 rc) { return opc << 26 | (ra & 31) << 21 | (rb & 31) << 16 | fn << 5 | (rc & 31); }
static u32 opl(u32 opc, u32 fn, u32 ra, i64 lit, u32 rc) {
  return opc << 26 | (ra & 31) << 21 | ((u32)lit & 255) << 13 | 1u << 12 | fn << 5 | (rc & 31);
}
static u32 jmp(u32 fn, u32 ra, u32 rb, u32 hint) { return 0x1Au << 26 | (ra & 31) << 21 | (rb & 31) << 16 | fn << 14 | hint; }
static bool reach21(i64 words) { return words >= -(1 << 20) && words < (1 << 20); }
static const u32 OP_LDA = 0x08, OP_LDAH = 0x09, OP_BR = 0x30, OP_BSR = 0x34;

namespace {
struct AlphaEmitter : Emitter {
  bool ieee, krnl;
  AlphaEmitter(MFunc& fn, Obj& ob, bool i, bool k) : Emitter(fn, ob), ieee(i), krnl(k) {}
  u32 funcAlign() override { return 16; }

  bool isJump(const MInst& m) override { return m.op == P_J; }
  bool isCondBr(const MInst& m) override { return row(m.op).fmt == F_BR; }
  void invert(MInst& m) override { m.op = (u16)(BEQ + ((m.op - BEQ) ^ 1)); }
  // 0: the direct branch (+-4 MB); 1: through $at (the inverted branch over it)
  u8 relax(const MInst& m, i64 d) override { return reach21((d - 4) >> 2) ? 0 : 1; }

  // d from the start of the sequence: br $at, ldah and lda of the rest, jmp
  RIVR_NOINLINE void longJump(i64 d) {
    i64 hi, lo;
    if (!hiLo(d - 4, hi, lo))
      fatal("branch out of range");
    b32(bra(OP_BR, AT, 0));
    b32(mem(OP_LDAH, AT, AT, hi));
    b32(mem(OP_LDA, AT, AT, lo));
    b32(jmp(0, ZERO, AT, 0));
  }
  // d = PC-relative address of block sym: br, ldah, lda
  RIVR_NOINLINE void blockAddr(u32 d, i64 dist) {
    i64 hi, lo;
    if (!hiLo(dist - 4, hi, lo))
      fatal("branch out of range");
    b32(bra(OP_BR, d, 0));
    b32(mem(OP_LDAH, d, d, hi));
    b32(mem(OP_LDA, d, d, lo));
  }

  void encode(const MInst& m, u8 reach, i64 here) override {
    const OpRow<u32>& in = row(m.op);
    u32 opc = in.base >> 16, fn = in.base & 0xffff;
    switch (in.fmt) {
    case F_MEM: {
      bool s = isStore(m.op);
      u32 ra = s ? m.r[1] : m.r[0], rb = s ? m.r[0] : m.r[1];
      // the high part in an integer load's (or lda's) destination, else $at
      u32 t = usesAt(m) ? (u32)AT : ra;
      if (m.flags & MF_DATA) {
        reloc(REL_GPREL_PAIR, RS_DATA, m.sym, m.imm);
        b32(mem(OP_LDAH, t, rb, 0));
        b32(mem(opc, ra, t, 0));
        break;
      }
      if (fits16(m.imm)) {
        b32(mem(opc, ra, rb, m.imm));
        break;
      }
      i64 hi, lo;
      if (m.op == LDAH || !hiLo(m.imm, hi, lo))
        fatal("internal: displacement %lld out of range", (long long)m.imm);
      b32(mem(OP_LDAH, t, rb, hi));
      b32(mem(opc, ra, t, lo));
      break;
    }
    case F_OPR:
      if (m.nu == 1)
        b32(opl(opc, fn, m.r[1], m.imm, m.r[0]));
      else
        b32(opr(opc, fn, m.r[1], m.r[2], m.r[0]));
      break;
    case F_CMOV:
      if (m.r[0] != m.r[m.nu])
        fatal("internal: conditional move operands differ");
      if (m.nu == 2)
        b32(opl(opc, fn, m.r[1], m.imm, m.r[0]));
      else
        b32(opr(opc, fn, m.r[1], m.r[2], m.r[0]));
      break;
    // without -mieee no /S, /U or /V qualifiers (cvttq/svc becomes cvttq/c)
    case F_FOP: b32(opr(opc, ieee || !traps(m.op) ? fn : fn & ~0x500u, m.r[1], m.r[2], m.r[0])); break;
    case F_BR: {
      i64 d = dest(m) - here;
      if (reach == 0) {
        b32(bra(opc, m.r[0], (d - 4) >> 2));
        break;
      }
      b32(bra(ops[BEQ + ((m.op - BEQ) ^ 1)].base >> 16, m.r[0], 4));
      longJump(d - 4);
      break;
    }
    case F_MISC: b32(opc << 26 | ZERO << 21 | ZERO << 16 | fn); break;
    default:
      switch (m.op) {
      case P_MV: b32(opr(0x11, 0x20, ZERO, m.r[1], m.r[0])); break;
      case P_FMV: b32(opr(0x17, 0x020, m.r[1], m.r[1], m.r[0])); break;
      case P_ENTRY: break;
      case P_RET: b32(jmp(2, ZERO, RA, 1)); break;
      // loads to $31 and $f31 signal no exceptions (Alpha Architecture
      // Handbook v4, 3.1.2, 3.1.3); the high part of an address in $at
      case PREFETCH: {
        u32 opc = m.aux ? 0x22 : 0x28, ra = m.aux ? FZERO : ZERO;
        i64 hi, lo;
        if (m.flags & MF_DATA) {
          reloc(REL_GPREL_PAIR, RS_DATA, m.sym, m.imm);
          b32(mem(OP_LDAH, AT, m.r[0], 0));
          b32(mem(opc, ra, AT, 0));
        } else if (fits16(m.imm)) {
          b32(mem(opc, ra, m.r[0], m.imm));
        } else {
          if (!hiLo(m.imm, hi, lo))
            fatal("internal: displacement %lld out of range", (long long)m.imm);
          b32(mem(OP_LDAH, AT, m.r[0], hi));
          b32(mem(opc, ra, AT, lo));
        }
        break;
      }
      case P_J: {
        i64 d = dest(m) - here;
        if (reach == 0)
          b32(bra(OP_BR, ZERO, (d - 4) >> 2));
        else
          longJump(d);
        break;
      }
      case P_CALL:
        reloc(REL_BRADDR, RS_FUNC, m.sym);
        b32(bra(OP_BSR, RA, 0));
        break;
      case P_CALLR: b32(jmp(1, RA, m.r[0], 0)); break;
      case P_TAIL:
        if (m.nu) {
          b32(jmp(0, ZERO, m.r[0], 0));
          break;
        }
        reloc(REL_BRADDR, RS_FUNC, m.sym);
        b32(bra(OP_BR, ZERO, 0));
        break;
      case P_JR: b32(jmp(0, ZERO, m.r[0], 0)); break;
      case P_LA:
      case P_LAF:
        reloc(REL_GPREL_PAIR, m.op == P_LAF ? RS_FUNC : RS_DATA, m.sym);
        b32(mem(OP_LDAH, m.r[0], m.r[1], 0));
        b32(mem(OP_LDA, m.r[0], m.r[0], 0));
        break;
      case P_TLS:  // the offset
        reloc(REL_TPREL_PAIR, RS_DATA, m.sym);
        b32(mem(OP_LDAH, m.r[0], ZERO, 0));
        b32(mem(OP_LDA, m.r[0], m.r[0], 0));
        break;
      case P_LIT:
        reloc(REL_LITERAL, RS_FUNC, m.sym);
        b32(mem(0x29, m.r[0], m.r[1], 0));
        break;
      // the br's PC is the ldah's address, which GPDISP refers to
      case P_GP:
        b32(bra(OP_BR, m.r[0], 0));
        reloc(REL_GPDISP, RS_FUNC, f.index);
        b32(mem(OP_LDAH, m.r[0], m.r[0], 0));
        b32(mem(OP_LDA, m.r[0], m.r[0], 0));
        break;
      case P_LAB: blockAddr(m.r[0], dest(m) - here); break;
      // a3 set: v0 holds the positive errno (Linux/Alpha); krnl returns signed result in v0 directly
      case P_SYS:
        b32(0x00000083);
        if (!krnl) {
          b32(opr(0x10, 0x29, ZERO, V0, AT));
          b32(opr(0x11, 0x26, A3, AT, V0));
        }
        break;
      // load-locked/store-conditional loops between mb (Alpha Architecture Handbook 4.2.4, 5.5)
      case ATOMIC_RMW:
      case ATOMIC_CAS: {
        b32(0x63FF4000);  // mb
        if (m.op == ATOMIC_RMW && m.imm == AO_FENCE)
          break;
        bool q = m.aux == 8;
        u32 cmp = A0 + 1;
        if (m.op == ATOMIC_CAS && !q) {
          b32(opr(0x10, 0x00, A0 + 1, ZERO, AT));  // addl a1, zero, at
          cmp = AT;
        }
        b32(mem(q ? 0x2B : 0x2A, V0, A0, 0));  // ldq_l/ldl_l v0, 0(a0)
        if (m.op == ATOMIC_RMW) {
          u32 opc = m.imm == AO_ADD ? 0x10u : 0x11u;
          u32 fn = m.imm == AO_ADD ? (q ? 0x20u : 0x00u) : m.imm == AO_AND ? 0x00u
                                                       : m.imm == AO_XOR   ? 0x40u
                                                                           : 0x20u;
          b32(opr(opc, fn, m.imm == AO_XCHG ? ZERO : V0, A0 + 1, T0));  // addq/addl/and/xor/bis t0, v0, a1; bis t0, zero, a1
          b32(mem(q ? 0x2F : 0x2E, T0, A0, 0));                         // stq_c/stl_c t0, 0(a0)
          b32(bra(0x39, T0, -4));                                       // beq t0, the ldx_l
        } else {
          b32(opr(0x10, 0x2D, V0, cmp, T0));       // cmpeq v0, cmp, t0
          b32(bra(0x39, T0, 3));                   // beq t0, past the loop
          b32(opr(0x11, 0x20, ZERO, A0 + 2, T0));  // bis zero, a2, t0
          b32(mem(q ? 0x2F : 0x2E, T0, A0, 0));    // stq_c/stl_c t0, 0(a0)
          b32(bra(0x39, T0, -6));                  // beq t0, the ldx_l
        }
        b32(0x63FF4000);  // mb
        if (!q)
          b32(opl(0x12, 0x31, V0, 0x0f, V0));  // zapnot v0, 0x0f, v0
        break;
      }
      case P_FSET:
        b32(opl(0x11, 0x20, ZERO, 1, m.r[0]));
        b32(bra(m.imm ? 0x35 : 0x31, m.r[1], 1));
        b32(opr(0x11, 0x20, ZERO, ZERO, m.r[0]));
        break;
      }
      break;
    }
  }
};
}  // namespace

void Alpha::emit(MFunc& f, Obj& o) {
  AlphaEmitter e(f, o, ieee, krnl);
  e.run();
}

// main (with argc and argv: the words at sp and above), its result to exit(2)
void Alpha::emitStart(Obj& o, u32 mainIdx, u8 mainTy, bool args) {
  if (args) {
    put32(o.text, mem(0x29, A0, SP, 0));        // ldq a0, 0(sp): argc
    put32(o.text, mem(OP_LDA, A0 + 1, SP, 8));  // lda a1, 8(sp): argv
  }
  o.relocs.push(Reloc{o.text.n, REL_BRADDR, RS_FUNC, mainIdx, 0});
  put32(o.text, bra(OP_BSR, RA, 0));
  if (krnl) {
    // Save main's return code in t0 ($1); allocate 64-byte-aligned 1344-byte abi::IoRing on stack.
    put32(o.text, opr(0x11, 0x20, ZERO, mainTy != IT_VOID ? V0 : ZERO, 1));  // mov v0/zero, $1
    put32(o.text, mem(OP_LDA, A0, SP, -1344));                               // lda a0, -1344(sp)
    put32(o.text, opl(0x11, 0x08, A0, 63, A0));                              // bic a0, 63, a0 (64-byte aligned)
    put32(o.text, mem(OP_LDA, 2, A0, 0));                                    // $2 = cursor
    put32(o.text, mem(OP_LDA, 3, A0, 1344));                                 // $3 = end
    // Zero loop: stq zero, 0($2); lda $2, 8($2); cmpult $2, $3, $4; bne $4, -4
    put32(o.text, mem(0x2D, ZERO, 2, 0));     // stq zero, 0($2)
    put32(o.text, mem(OP_LDA, 2, 2, 8));      // lda $2, 8($2)
    put32(o.text, opr(0x10, 0x1D, 2, 3, 4));  // cmpult $2, $3, $4
    put32(o.text, bra(0x3D, 4, -4));          // bne $4, -4
    // Populate abi::IoRing: [a0+4]=1 (sq_tail), [a0+16]=16 (cap), [a0+20]=15 (mask),
    // [a0+64]=5 (kExit byte), [a0+92]=$1 (exit code u32)
    put32(o.text, mem(OP_LDA, 2, ZERO, 1));
    put32(o.text, mem(0x2C, 2, A0, 4));  // stl $2, 4(a0)
    put32(o.text, mem(OP_LDA, 2, ZERO, 16));
    put32(o.text, mem(0x2C, 2, A0, 16));  // stl $2, 16(a0)
    put32(o.text, mem(OP_LDA, 2, ZERO, 15));
    put32(o.text, mem(0x2C, 2, A0, 20));  // stl $2, 20(a0)
    put32(o.text, mem(OP_LDA, 2, ZERO, 5));
    put32(o.text, mem(0x0E, 2, A0, 64));          // stb $2, 64(a0)
    put32(o.text, mem(0x2C, 1, A0, 92));          // stl $1, 92(a0)
    put32(o.text, mem(OP_LDA, A0 + 1, ZERO, 0));  // a1 = 0 (flags)
    put32(o.text, mem(OP_LDA, V0, ZERO, 1));      // v0 = 1 (kRingEnter)
    put32(o.text, 0x00000083);                    // callsys
    put32(o.text, bra(OP_BR, ZERO, -1));          // spin if exit returns
    return;
  }
  put32(o.text, opr(0x11, 0x20, ZERO, mainTy != IT_VOID ? V0 : ZERO, A0));
  put32(o.text, mem(OP_LDA, V0, ZERO, 1));
  put32(o.text, 0x00000083);
}

u64 Alpha::relocValue(const Obj&, const Reloc& r, u64 P, u64 S) {
  if (r.kind == REL_BRADDR) {
    i64 d = (i64)(S - (P + 4));
    if (!reach21(d >> 2))
      fatal("call relocation out of range");
    return (u64)d;
  }
  if (r.kind == REL_TPREL_PAIR)
    return S;
  // gp is the start of the text
  u64 gp = P - r.off;
  i64 v = r.kind == REL_GPDISP ? (i64)(gp - P) : (i64)(S - gp), hi, lo;
  if (!hiLo(v, hi, lo))
    fatal("data relocation out of range");
  return (u64)v;
}

const char* Alpha::opName(u16 op) { return nthStr(opNames, op); }

const char* Alpha::regName(u32 r, char* buf) {
  if (r < 32)
    return nthStr(intNames, r);
  if (r < 64) {
    snprintf(buf, REG_NAME_SIZE, "$f%u", r - F0);
    return buf;
  }
  snprintf(buf, REG_NAME_SIZE, "v%u", r - VREG0);
  return buf;
}

u8 Alpha::symKind(u16 op) {
  if (op == P_LIT)
    return SYM_FUNC;
  return stdSymKind(op, op == P_J || op == P_LAB || row(op).fmt == F_BR, P_CALL, P_TAIL, P_LAF, P_LA, op == P_TLS);
}

}  // namespace alpha

Target* targetAlpha() { return new alpha::Alpha(false); }
Target* targetAlphaKrnl() { return new alpha::Alpha(true); }
