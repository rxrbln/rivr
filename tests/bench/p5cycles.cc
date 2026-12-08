// rivr - qemu TCG plugin: an in-order model of the Pentium (P54C) for
// executed i386 code, by Agner Fog's microarchitecture manual (chapter 4,
// P1 and PMMX) and instruction tables (Pentium and Pentium MMX): U and V
// pipe pairing (rules 1-8, imperfect pairs of memory operands by table
// 4.1), AGI stalls, 0FH prefix decoding with overshadowing, a 2-bit
// branch predictor with 3/4 clocks per misprediction; x87 operations on
// the FPU pipeline (clocks, overlap with integer and FP code, FMUL every
// second clock, FST needing its value a clock early, FXCH free in the V
// pipe after FLD, FADD, FMUL... unless the next instruction is no FP one,
// FDIV by the precision control). No caches, bank conflicts or write
// buffers: for comparing builds, not a clock. profile=FILE writes the
// cycles per translation block as insns.cc does its instructions.
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <utility>
#include <vector>
#include <capstone/capstone.h>
extern "C" {
#include <qemu-plugin.h>
}

extern "C" {
QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;
}

namespace {

// integer registers eax..edi as bits 0-7, the flags bit 8
const unsigned FLAGS = 1u << 8;
enum Kind : uint8_t { INT,
                      JCC,
                      FP };
enum Pair : uint8_t { NP = 0,
                      PU = 1,
                      PV = 2,
                      UV = 3 };
// x87 forms
enum FpKind : uint8_t { F_NONE,
                        F_PUSH,    // load from memory or constant
                        F_DUP,     // fld st(i)
                        F_OP0,     // st0 = st0 op st(i) or memory
                        F_OPI,     // st(i) = st(i) op st0, pops
                        F_STM,     // store st0 to memory, pops
                        F_STR,     // st(i) = st0, pops
                        F_CMP,     // st0 against st(i) or memory, pops
                        F_UN,      // st0 = f(st0)
                        F_XCH,     // fxch st(i)
                        F_SW,      // fnstsw: the condition codes
                        F_LDCW };  // fldcw: the precision of fdiv

struct Ins {
  uint64_t va, next;
  Kind kind = INT;
  Pair pair = NP;
  uint8_t cyc = 1;     // integer: clocks; x87: clocks of the table
  uint8_t mem = 0;     // 0 none, 1 read or store, 2 read/modify, 3 read/modify/write (table 4.1)
  uint8_t prefix = 0;  // decoding delays (0FH and other prefixes)
  uint16_t rd = 0, wr = 0, addr = 0;
  // x87
  FpKind fk = F_NONE;
  uint8_t st = 0, pops = 0, fpov = 0, iov = 0;
  bool plus = false, fmul = false, fdiv = false, early = false;
  bool stk = false;         // push, pop, call
  uint64_t clk = 0, n = 0;  // clocks charged to it, executions (detail=FILE)
};

csh cs;

unsigned regBit(unsigned r) {
  switch (r) {
  case X86_REG_AL:
  case X86_REG_AH:
  case X86_REG_AX:
  case X86_REG_EAX: return 1u << 0;
  case X86_REG_CL:
  case X86_REG_CH:
  case X86_REG_CX:
  case X86_REG_ECX: return 1u << 1;
  case X86_REG_DL:
  case X86_REG_DH:
  case X86_REG_DX:
  case X86_REG_EDX: return 1u << 2;
  case X86_REG_BL:
  case X86_REG_BH:
  case X86_REG_BX:
  case X86_REG_EBX: return 1u << 3;
  case X86_REG_SP:
  case X86_REG_ESP: return 1u << 4;
  case X86_REG_BP:
  case X86_REG_EBP: return 1u << 5;
  case X86_REG_SI:
  case X86_REG_ESI: return 1u << 6;
  case X86_REG_DI:
  case X86_REG_EDI: return 1u << 7;
  case X86_REG_EFLAGS: return FLAGS;
  default: return 0;
  }
}

// the x87 instruction at p (after prefixes): its form and costs
void decodeFp(const uint8_t* p, Ins& x) {
  unsigned op = p[0], m = p[1], reg = (m >> 3) & 7, i = m & 7;
  bool r = (m >> 6) == 3;
  x.kind = FP;
  x.cyc = 1;
  x.st = (uint8_t)i;
  auto set = [&](FpKind k, unsigned c, unsigned fov, unsigned iov, bool plus) {
    x.fk = k;
    x.cyc = (uint8_t)c;
    x.fpov = (uint8_t)fov;
    x.iov = (uint8_t)iov;
    x.plus = plus;
  };
  auto arith = [&](FpKind k, unsigned o) {
    if (o == 2 || o == 3) {
      set(F_CMP, 1, 0, 0, true);
      x.pops = o == 3;
      return;
    }
    set(k, 3, 2, 2, true);
    x.fmul = o == 1;
    x.fdiv = o >= 6;
  };
  switch (op) {
  case 0xD8:
    arith(F_OP0, reg);
    if (!r)
      x.st = 0;
    return;
  case 0xDC:
    if (r) {
      arith(F_OPI, reg);
      return;
    }
    arith(F_OP0, reg);
    x.st = 0;
    return;
  case 0xDE:
    if (r && m == 0xD9) {
      set(F_CMP, 1, 0, 0, true);
      x.pops = 2;
      return;
    }
    if (r) {
      arith(F_OPI, reg);
      x.pops = 1;
      return;
    }
    set(F_OP0, 6, 2, 2, false);  // fiadd m16 and others
    x.st = 0;
    return;
  case 0xDA:
    if (r && m == 0xE9) {
      set(F_CMP, 1, 0, 0, true);
      x.pops = 2;
      return;
    }
    set(F_OP0, r ? 2 : 6, r ? 0 : 2, r ? 0 : 2, false);  // fcmov (not P5), fiadd m32 and others
    x.st = r ? (uint8_t)i : 0;
    return;
  case 0xD9:
    if (!r) {
      if (reg == 0)
        set(F_PUSH, 1, 0, 0, true);
      else if (reg == 2 || reg == 3) {
        set(F_STM, 2, 0, 0, false);
        x.pops = reg == 3;
        x.early = true;
      } else if (reg == 5)
        set(F_LDCW, 8, 0, 0, false);
      else if (reg == 7)
        set(F_NONE, 2, 0, 0, false);
      else
        set(F_NONE, 30, 0, 0, false);
      return;
    }
    if (m >= 0xC0 && m < 0xC8)
      set(F_DUP, 1, 0, 0, true);
    else if (m >= 0xC8 && m < 0xD0)
      set(F_XCH, 1, 0, 0, false);
    else if (m == 0xE0 || m == 0xE1)
      set(F_UN, 1, 0, 0, true);
    else if (m == 0xE4 || m == 0xE5)
      set(F_CMP, m == 0xE4 ? 1 : 17, 0, 0, false);
    else if (m == 0xE8 || m == 0xEE)
      set(F_PUSH, 2, 0, 0, false);
    else if (m >= 0xE9 && m <= 0xED)
      set(F_PUSH, 5, 2, 2, false);
    else if (m == 0xFA)
      set(F_UN, 70, 2, 69, false);
    else if (m == 0xFC)
      set(F_UN, 20, 0, 0, false);
    else
      set(F_UN, 100, 2, 2, false);
    x.st = 0;
    return;
  case 0xDD:
    if (!r) {
      if (reg == 0)
        set(F_PUSH, 1, 0, 0, true);
      else if (reg == 2 || reg == 3) {
        set(F_STM, 2, 0, 0, false);
        x.pops = reg == 3;
        x.early = true;
      } else if (reg == 7)
        set(F_SW, 6, 0, 0, false);
      else
        set(F_NONE, 100, 0, 0, false);
      return;
    }
    if (reg == 2 || reg == 3) {
      set(F_STR, 1, 0, 0, false);
      x.pops = reg == 3;
    } else if (reg == 4 || reg == 5) {
      set(F_CMP, 1, 0, 0, true);
      x.pops = reg == 5;
    } else
      set(F_NONE, 2, 0, 0, false);  // ffree
    return;
  case 0xDB:
    if (r) {
      set(reg >= 5 && reg <= 6 ? F_CMP : F_OP0, reg >= 5 ? 1 : 2, 0, 0, false);  // fucomi, fcmov (not P5)
      return;
    }
    if (reg == 0)
      set(F_PUSH, 3, 2, 2, false);  // fild m32
    else if (reg == 5)
      set(F_PUSH, 3, 0, 0, false);  // fld m80
    else if (reg == 7) {
      set(F_STM, 3, 0, 0, false);  // fstp m80
      x.pops = 1;
      x.early = true;
    } else {
      set(F_STM, 6, 0, 0, false);  // fist(p) m32
      x.pops = reg == 3;
    }
    x.st = 0;
    return;
  case 0xDF:
    if (r) {
      if (m == 0xE0)
        set(F_SW, 6, 0, 0, false);
      else {
        set(F_CMP, 1, 0, 0, false);  // fucomip (not P5)
        x.pops = 1;
      }
      return;
    }
    if (reg == 0 || reg == 5)
      set(F_PUSH, 3, 2, 2, false);  // fild m16, m64
    else {
      set(F_STM, 6, 0, 0, false);  // fist(p) m16, fistp m64
      x.pops = reg == 3 || reg == 7;
    }
    x.st = 0;
    return;
  }
}

Ins* decode(const uint8_t* b, size_t n, uint64_t va) {
  Ins* x = new Ins;
  x->va = va;
  x->next = va + n;
  cs_insn* in = nullptr;
  if (cs_disasm(cs, b, n, va, 1, &in) != 1)
    return x;
  const cs_x86& d = in->detail->x86;
  // register reads and writes, address registers
  cs_regs rr, ww;
  uint8_t nr = 0, nw = 0;
  if (cs_regs_access(cs, in, rr, &nr, ww, &nw) == CS_ERR_OK) {
    for (unsigned k = 0; k < nr; k++)
      x->rd |= (uint16_t)regBit(rr[k]);
    for (unsigned k = 0; k < nw; k++)
      x->wr |= (uint16_t)regBit(ww[k]);
  }
  bool memRd = false, memWr = false, imm = false;
  for (unsigned k = 0; k < d.op_count; k++) {
    const cs_x86_op& o = d.operands[k];
    if (o.type == X86_OP_MEM) {
      x->addr |= (uint16_t)(regBit(o.mem.base) | regBit(o.mem.index));
      // lea computes an address, it reads no memory (capstone says it does)
      if (in->id == X86_INS_LEA)
        continue;
      memRd |= (o.access & CS_AC_READ) != 0;
      memWr |= (o.access & CS_AC_WRITE) != 0;
    } else if (o.type == X86_OP_IMM)
      imm = true;
  }
  bool disp = d.disp != 0 || (d.modrm >> 6) == 1 || (d.modrm >> 6) == 2;
  // prefixes: 0FH (but conditional near jumps), operand size, segments
  unsigned skip = 0;
  while (skip < n && (b[skip] == 0x66 || b[skip] == 0x67 || b[skip] == 0xF2 || b[skip] == 0xF3 || b[skip] == 0x26 ||
                      b[skip] == 0x2E || b[skip] == 0x36 || b[skip] == 0x3E || b[skip] == 0x64 || b[skip] == 0x65 ||
                      b[skip] == 0xF0 || b[skip] == 0x9B))
    skip++;
  x->prefix = (uint8_t)skip;
  if (skip < n && b[skip] >= 0xD8 && b[skip] <= 0xDF && skip + 1 < n) {
    decodeFp(b + skip, *x);
    if (x->fk == F_SW && b[skip] == 0xDF)
      x->wr |= 1;
    cs_free(in, 1);
    return x;
  }
  if (skip < n && b[skip] == 0x0F && !(skip + 1 < n && b[skip + 1] >= 0x80 && b[skip + 1] <= 0x8F))
    x->prefix++;
  bool mem = memRd || memWr;
  x->mem = !mem ? 0 : memWr && memRd               ? 3
                  : memRd && in->id != X86_INS_MOV ? 2
                                                   : 1;
  unsigned c = x->mem == 3 ? 3 : x->mem == 2 ? 2
                                             : 1;
  Pair p = UV;
  switch (in->id) {
  case X86_INS_MOV:
  case X86_INS_LEA:
  case X86_INS_NOP:
  case X86_INS_ADD:
  case X86_INS_SUB:
  case X86_INS_AND:
  case X86_INS_OR:
  case X86_INS_XOR:
  case X86_INS_INC:
  case X86_INS_DEC: break;
  case X86_INS_CMP:
    if (memRd)
      c = 2;
    break;
  case X86_INS_PUSH:
    x->stk = true;
    if (mem) {
      c = 2;
      p = NP;
    }
    break;
  case X86_INS_POP:
    x->stk = true;
    if (mem) {
      c = 3;
      p = NP;
    }
    break;
  case X86_INS_TEST:
    if (mem && imm) {
      c = 2;
      p = NP;
    } else if (mem)
      c = 2;
    else if (imm && !(x->rd & 1))
      p = NP;
    break;
  case X86_INS_ADC:
  case X86_INS_SBB: p = PU; break;
  case X86_INS_SHL:
  case X86_INS_SAL:
  case X86_INS_SHR:
  case X86_INS_SAR:
  case X86_INS_ROL:
  case X86_INS_ROR:
    if (x->rd & (1u << 1) && b[skip] >= 0xD2 && b[skip] <= 0xD3) {
      c = mem ? 5 : 4;
      p = NP;
    } else if ((in->id == X86_INS_ROL || in->id == X86_INS_ROR) && b[skip] != 0xD1 && b[skip] != 0xD0)
      p = NP;
    else
      p = PU;
    break;
  case X86_INS_JMP:
  case X86_INS_CALL:
    x->stk = in->id == X86_INS_CALL;
    p = mem || !imm ? NP : PV;
    c = mem || !imm ? 2 : 1;
    break;
  case X86_INS_RET:
    c = d.op_count ? 3 : 2;
    p = NP;
    break;
  case X86_INS_MOVZX:
  case X86_INS_MOVSX:
    c = 3;
    p = NP;
    break;
  case X86_INS_IMUL:
  case X86_INS_MUL:
    c = 9;
    p = NP;
    break;
  case X86_INS_DIV:
    c = 41;
    p = NP;
    break;
  case X86_INS_IDIV:
    c = 46;
    p = NP;
    break;
  case X86_INS_CDQ:
    c = 2;
    p = NP;
    break;
  case X86_INS_NEG:
  case X86_INS_NOT:
    c = mem ? 3 : 1;
    p = NP;
    break;
  case X86_INS_XCHG:
    c = mem ? 15 : 3;
    p = NP;
    break;
  case X86_INS_BSF:
  case X86_INS_BSR:
    c = 7;
    p = NP;
    break;
  case X86_INS_BT:
    c = 4;
    p = NP;
    break;
  case X86_INS_SHLD:
  case X86_INS_SHRD:
    c = 4;
    p = NP;
    break;
  case X86_INS_SAHF:
  case X86_INS_LAHF:
    c = 2;
    p = NP;
    break;
  case X86_INS_MOVSD:
  case X86_INS_MOVSB:
  case X86_INS_STOSD:
  case X86_INS_STOSB:
    c = 12;
    p = NP;
    break;
  default:
    if (in->id >= X86_INS_JAE && in->id <= X86_INS_JS && in->id != X86_INS_JMP && in->id != X86_INS_JCXZ &&
        in->id != X86_INS_JECXZ && in->id != X86_INS_JRCXZ) {
      x->kind = JCC;
      p = PV;
      break;
    }
    if (in->id >= X86_INS_SETAE && in->id <= X86_INS_SETS) {
      c = mem ? 2 : 1;
      p = NP;
      break;
    }
    p = NP;
    break;
  }
  // rule 8: displacement and immediate together do not pair on the P1
  if (mem && imm && disp && x->kind == INT && in->id != X86_INS_JMP && in->id != X86_INS_CALL)
    p = NP;
  if (skip)
    p = (Pair)(p & PU);
  x->pair = p;
  x->cyc = (uint8_t)c;
  cs_free(in, 1);
  return x;
}

// the machine
uint64_t now;         // the next clock an instruction may issue in the U pipe
uint64_t fpNext;      // the next FP instruction's earliest clock
uint64_t fmulNext;    // the next FMUL's
uint64_t intEnd[9];   // per integer register: the last clock of its writer
uint64_t fpReady[8];  // per physical x87 register: its value's clock
uint64_t swReady;     // fcom's condition codes
unsigned top;         // the x87 stack top (physical register of st0)
unsigned fdivClk = 39;
const Ins* uIns;  // the instruction issued alone in the U pipe at uAt (pairable)
uint64_t uAt;
const Ins* fxPrev;  // an FP instruction fxch may pair with, issued at fxAt
uint64_t fxAt;
bool fxPend;      // a paired fxch: the next instruction must be FP
unsigned shadow;  // clocks that overshadow prefix decoding
const Ins* br;    // a conditional branch to resolve at the next instruction
bool brV;
uint64_t total, insns, mispred, fxch, fxchClk;
std::map<uint64_t, uint8_t> bht;
std::string profile;
std::string detail;
std::map<uint64_t, uint64_t> prof;
uint64_t* tbCyc;  // the current translation block's counter

unsigned phys(unsigned i) { return (top + i) & 7; }

// table 4.1: clocks of a pair by its instructions' memory operand forms
unsigned pairClk(const Ins& a, const Ins& b) {
  static const uint8_t t[3][3] = {{1, 2, 3}, {2, 2, 3}, {3, 4, 5}};
  unsigned ka = a.mem <= 1 ? 0 : a.mem - 1, kb = b.mem <= 1 ? 0 : b.mem - 1;
  unsigned c = t[ka][kb];
  return c > a.cyc && c > b.cyc ? c : a.cyc > b.cyc ? a.cyc
                                                    : b.cyc;
}

bool agi(const Ins& x, uint64_t t) {
  for (unsigned r = 0; r < 8; r++)
    if ((x.addr >> r & 1) && intEnd[r] + 1 == t)
      return true;
  return false;
}

void retire(const Ins& x, uint64_t lastClk) {
  for (unsigned r = 0; r < 9; r++)
    if (x.wr >> r & 1)
      intEnd[r] = lastClk;
}

void execFp(const Ins& x) {
  uint64_t t = now;
  if (x.fk == F_XCH) {
    // free in the V pipe after a pairable FP instruction of this clock
    fxch++;
    if (fxPrev && fxAt + 1 == now)
      fxPend = true;
    else {
      now = t + 1;
      fxchClk++;
    }
    fxPrev = nullptr;
    unsigned a = phys(0), b = phys(x.st);
    std::swap(fpReady[a], fpReady[b]);
    return;
  }
  if (t < fpNext)
    t = fpNext;
  if (x.fmul && t < fmulNext)
    t = fmulNext;
  if (agi(x, t))
    t++;
  uint64_t need = 0;
  auto src = [&](unsigned i, unsigned early) {
    uint64_t r = fpReady[phys(i)] + early;
    if (r > need)
      need = r;
  };
  unsigned c = x.fdiv ? fdivClk : x.cyc;
  switch (x.fk) {
  case F_DUP: src(x.st, 0); break;
  case F_OP0:
  case F_OPI:
  case F_CMP:
    src(0, 0);
    src(x.st, 0);
    break;
  case F_STM: src(0, x.early ? 1 : 0); break;
  case F_STR:
  case F_UN: src(0, 0); break;
  case F_SW:
    if (swReady > need)
      need = swReady;
    break;
  default: break;
  }
  if (need > t)
    t = need;
  // results
  switch (x.fk) {
  case F_PUSH:
  case F_DUP:
    top = (top - 1) & 7;
    fpReady[phys(0)] = t + c;
    break;
  case F_OP0:
  case F_UN: fpReady[phys(0)] = t + c; break;
  case F_OPI: fpReady[phys(x.st)] = t + c; break;
  case F_STR: fpReady[phys(x.st)] = t + 1; break;
  case F_CMP: swReady = t + c; break;
  default: break;
  }
  top = (top + x.pops) & 7;
  fpNext = t + c - x.fpov;
  if (x.fmul)
    fmulNext = t + 2;
  unsigned iss = c - x.iov;
  now = t + (iss ? iss : 1);
  if (x.fk == F_SW)
    intEnd[0] = now - 1;
  fxPrev = x.plus ? &x : nullptr;
  fxAt = t;
}

void onExec(unsigned, void* p) {
  Ins& x = *(Ins*)p;
  uint64_t before = now;
  insns++;
  // the branch before: taken if we did not fall through
  if (br) {
    bool taken = x.va != br->next;
    uint8_t& s = bht.emplace(br->va, 1).first->second;
    if ((s >= 2) != taken) {
      now += brV ? 4 : 3;
      mispred++;
      uIns = nullptr;
    }
    s = taken ? (s < 3 ? s + 1 : 3) : (s ? s - 1 : 0);
    br = nullptr;
  }
  if (fxPend) {
    fxPend = false;
    if (x.kind != FP) {
      now++;
      fxchClk++;
    }
  }
  // prefix decoding, overshadowed by earlier multi-clock instructions
  if (x.prefix) {
    unsigned k = x.prefix;
    unsigned s = shadow < k ? shadow : k;
    shadow -= s;
    now += k - s;
  }
  if (x.kind == FP) {
    uIns = nullptr;
    execFp(x);
  } else {
    fxPrev = nullptr;
    // V pipe beside the U instruction of the last clock: rules 1-5
    const Ins* u = uIns;
    bool v = false;
    if (u && (x.pair & PV) && !x.prefix) {
      unsigned w = u->wr & ~FLAGS;
      // rule 6: push, pop and call pairs both change esp
      if (u->stk && x.stk)
        w &= ~(1u << 4);
      bool conflict = (x.rd & w) || (x.wr & w);
      if ((u->wr & FLAGS) && (x.rd & FLAGS) && x.kind != JCC)
        conflict = true;
      v = !conflict && !agi(x, uAt);
    }
    if (v) {
      now = uAt + pairClk(*u, x);
      retire(x, now - 1);
      retire(*u, now - 1);
      uIns = nullptr;
    } else {
      uint64_t t = now;
      if (agi(x, t))
        t++;
      now = t + x.cyc;
      retire(x, now - 1);
      uIns = (x.pair & PU) ? &x : nullptr;
      uAt = t;
    }
    shadow = x.cyc > 1 ? x.cyc - 1 : 0;
    if (x.kind == JCC) {
      br = &x;
      brV = v;
    }
  }
  if (x.kind == FP)
    shadow = x.cyc > 1 ? x.cyc - 1 : 0;
  uint64_t d = now - before;
  total += d;
  *tbCyc += d;
  x.clk += d;
  x.n++;
}

void onExecTb(unsigned, void* p) { tbCyc = (uint64_t*)p; }

void onLdcw(unsigned, qemu_plugin_meminfo_t info, uint64_t, void*) {
  qemu_plugin_mem_value v = qemu_plugin_mem_get_value(info);
  static const unsigned clk[] = {19, 19, 33, 39};
  fdivClk = clk[(v.data.u16 >> 8) & 3];
}

std::map<std::pair<uint64_t, size_t>, std::pair<std::vector<Ins*>, uint64_t*>> cache;

#if QEMU_PLUGIN_VERSION >= 7
void tbTrans(qemu_plugin_tb* tb, void*) {
#else
void tbTrans(qemu_plugin_id_t, qemu_plugin_tb* tb) {
#endif
  uint64_t va = qemu_plugin_tb_vaddr(tb);
  size_t n = qemu_plugin_tb_n_insns(tb);
  auto& e = cache[std::make_pair(va, n)];
  if (!e.second) {
    e.second = &prof[va];
    for (size_t k = 0; k < n; k++) {
      qemu_plugin_insn* in = qemu_plugin_tb_get_insn(tb, k);
      uint8_t buf[16] = {};
      size_t len = qemu_plugin_insn_data(in, buf, sizeof buf);
      e.first.push_back(decode(buf, len, qemu_plugin_insn_vaddr(in)));
    }
  }
  qemu_plugin_register_vcpu_tb_exec_cb(tb, onExecTb, QEMU_PLUGIN_CB_NO_REGS, e.second);
  for (size_t k = 0; k < n; k++) {
    qemu_plugin_insn* in = qemu_plugin_tb_get_insn(tb, k);
    Ins* x = e.first[k];
    qemu_plugin_register_vcpu_insn_exec_cb(in, onExec, QEMU_PLUGIN_CB_NO_REGS, x);
    if (x->fk == F_LDCW)
      qemu_plugin_register_vcpu_mem_cb(in, onLdcw, QEMU_PLUGIN_CB_NO_REGS, QEMU_PLUGIN_MEM_R, nullptr);
  }
}

#if QEMU_PLUGIN_VERSION >= 7
void atExit(void*) {
#else
void atExit(qemu_plugin_id_t, void*) {
#endif
  char line[192];
  snprintf(line, sizeof line, "p5cycles: cycles %" PRIu64 " insns %" PRIu64 " mispredicted %" PRIu64 " fxch %" PRIu64 " (%" PRIu64 " clocks)\n", total, insns, mispred, fxch, fxchClk);
  qemu_plugin_outs(line);
  if (!detail.empty()) {
    if (FILE* f = fopen(detail.c_str(), "w")) {
      for (auto& e : cache)
        for (Ins* x : e.second.first)
          if (x->n)
            fprintf(f, "%" PRIx64 " %" PRIu64 " %" PRIu64 "\n", x->va, x->clk, x->n);
      fclose(f);
    }
  }
  if (profile.empty())
    return;
  FILE* f = fopen(profile.c_str(), "w");
  if (!f)
    return;
  for (auto& e : cache)
    if (*e.second.second)
      fprintf(f, "%016" PRIx64 " %" PRIu64 " %zu\n", e.first.first, *e.second.second, e.first.second);
  fclose(f);
}

}  // namespace

extern "C" QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id, const qemu_info_t*, int argc, char** argv) {
  for (int k = 0; k < argc; k++) {
    std::string a = argv[k];
    if (a.rfind("profile=", 0) == 0)
      profile = a.substr(8);
    if (a.rfind("detail=", 0) == 0)
      detail = a.substr(7);
  }
  if (cs_open(CS_ARCH_X86, CS_MODE_32, &cs) != CS_ERR_OK)
    return 1;
  cs_option(cs, CS_OPT_DETAIL, CS_OPT_ON);
  fxPrev = uIns = br = nullptr;
#if QEMU_PLUGIN_VERSION >= 7
  qemu_plugin_register_vcpu_tb_trans_cb(id, tbTrans, nullptr);
#else
  qemu_plugin_register_vcpu_tb_trans_cb(id, tbTrans);
#endif
  qemu_plugin_register_atexit_cb(id, atExit, nullptr);
  return 0;
}
