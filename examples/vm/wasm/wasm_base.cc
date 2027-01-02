// rivr - First compiler of WebAssembly: one pass from the instructions of a function to x86-64 code
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Values of the operand stack stay where they are (a register, a local, a constant) until something needs them, and have a
// place in the frame of their own. Where control flow meets, all of them are there, apart from a single result of a block,
// which is in rax or xmm0. The locals that are used most have a register for the whole function.

#include "wasm_base.h"

#if defined(__x86_64__) && !defined(__ILP32__) && !defined(_WIN32)

#include "wasm_code.h"
#include "wasm_gc.h"
#include <algorithm>
#include <cpuid.h>
#include <csetjmp>
#include <cstring>

namespace rivr_wasm {

namespace {

enum Reg : uint8_t { RAX,
                     RCX,
                     RDX,
                     RBX,
                     RSP,
                     RBP,
                     RSI,
                     RDI,
                     R8,
                     R9,
                     R10,
                     R11,
                     R12,
                     R13,
                     R14,
                     R15,
                     XMM0,
                     XMM8 = XMM0 + 8,
                     XMM14 = XMM0 + 14,
                     XMM15,
                     NO_REG = 0xFF };
constexpr uint32_t bit(uint32_t r) { return 1u << r; }
constexpr bool isXmm(uint32_t r) { return r >= XMM0; }

constexpr uint8_t CTX = RBX, MEM = R15, TMP = R11, FTMP = XMM15, FTMP2 = XMM14;
constexpr uint32_t kIntArgs[] = {RDI, RSI, RDX, RCX, R8, R9};
constexpr uint32_t kSavedLocals[] = {R12, R13, R14, R15};  // kept over calls; the last one only without guarded memory
constexpr uint32_t kOtherLocals[] = {R8, R9, R10};
constexpr uint32_t kInts = bit(RAX) | bit(RCX) | bit(RDX) | bit(RSI) | bit(RDI) | bit(R8) | bit(R9) | bit(R10);
constexpr uint32_t kFirstInts = bit(RSI) | bit(RDI) | bit(R8) | bit(R9) | bit(R10);  // the others have uses of their own
constexpr uint32_t kFloats = 0x3FFFu << XMM0;

// Condition codes of the instruction set, and equality of floats, where NaN sets the parity flag as well
enum Cond : uint8_t { CC_O,
                      CC_NO,
                      CC_B,
                      CC_AE,
                      CC_E,
                      CC_NE,
                      CC_BE,
                      CC_A,
                      CC_S,
                      CC_NS,
                      CC_P,
                      CC_NP,
                      CC_L,
                      CC_GE,
                      CC_LE,
                      CC_G,
                      CC_FEQ,
                      CC_FNE };
constexpr Cond inverse(Cond c) { return (Cond)(c ^ 1); }
constexpr Cond swapped(Cond c) {  // for exchanged operands
  switch (c) {
  case CC_B: return CC_A;
  case CC_A: return CC_B;
  case CC_AE: return CC_BE;
  case CC_BE: return CC_AE;
  case CC_L: return CC_G;
  case CC_G: return CC_L;
  case CC_GE: return CC_LE;
  case CC_LE: return CC_GE;
  default: return c;
  }
}

enum Alu : uint8_t { ADD = 0,
                     OR = 1,
                     AND = 4,
                     SUB = 5,
                     XOR = 6,
                     CMP = 7 };
enum Shift : uint8_t { ROL = 0,
                       ROR = 1,
                       SHL = 4,
                       SHR = 5,
                       SAR = 7 };

struct Mem {
  uint8_t base = RBP, index = NO_REG, scale = 0;
  int32_t disp = 0;
};

struct Label {
  int32_t pos = -1, last = -1;  // the last jump to it: each has the place of the one before until the label is known
  bool isUsed() const { return last >= 0; }
};

constexpr bool isInt8(int64_t v) { return v == (int8_t)v; }
constexpr bool isInt32(int64_t v) { return v == (int32_t)v; }

struct Features {
  bool sse41 = false, popcnt = false, lzcnt = false, bmi1 = false, bmi2 = false;
  Features() {
    unsigned a = 0, b = 0, c = 0, d = 0;
    if (__get_cpuid(1, &a, &b, &c, &d)) {
      sse41 = c >> 19 & 1;
      popcnt = c >> 23 & 1;
    }
    if (__get_cpuid_count(7, 0, &a, &b, &c, &d)) {
      bmi1 = b >> 3 & 1;
      bmi2 = b >> 8 & 1;
    }
    if (__get_cpuid(0x80000001u, &a, &b, &c, &d))
      lzcnt = c >> 5 & 1;
  }
};
const Features& features() {
  static const Features f;
  return f;
}

class Asm {
public:
  std::vector<uint8_t>& out;
  size_t n = 0;

  explicit Asm(std::vector<uint8_t>& o) : out(o) { out.resize(std::max<size_t>(out.capacity(), 256)); }

  void need(size_t bytes) {
    if (out.size() - n < bytes)
      out.resize(std::max(out.size() * 2, n + bytes));
  }
  void byte(uint32_t v) { out[n++] = (uint8_t)v; }
  void word(uint32_t v) { std::memcpy(&out[n], &v, 4), n += 4; }
  void quad(uint64_t v) { std::memcpy(&out[n], &v, 8), n += 8; }
  void setWord(size_t at, uint32_t v) { std::memcpy(&out[at], &v, 4); }

  // Opcodes of up to three bytes: 0x0FA2, 0x0F38F7. w: 64 bits; isByte: registers 4 to 7 are spl to dil only with a prefix
  void op(int w, uint32_t prefix, uint32_t opc, uint32_t reg, uint32_t rm, bool isByte = false) {
    need(32);
    start(w, prefix, opc, reg, 0, rm, isByte);
    byte(0xC0 | (reg & 7) << 3 | (rm & 7));
  }
  void op(int w, uint32_t prefix, uint32_t opc, uint32_t reg, const Mem& m, bool isByte = false) {
    need(32);
    start(w, prefix, opc, reg, m.index == NO_REG ? 0u : m.index, m.base, isByte);
    address(reg, m);
  }
  void alu(int w, Alu a, uint32_t d, uint32_t s) { op(w, 0, a * 8u + 3, d, s); }
  void alu(int w, Alu a, uint32_t d, const Mem& m) { op(w, 0, a * 8u + 3, d, m); }
  template <class RM>
  void aluImm(int w, Alu a, const RM& d, int32_t v) {
    op(w, 0, isInt8(v) ? 0x83 : 0x81, a, d);
    isInt8(v) ? byte((uint32_t)v) : word((uint32_t)v);
  }
  void mov(int w, uint32_t d, uint32_t s) { op(w, 0, 0x8B, d, s); }
  void load(int w, uint32_t d, const Mem& m) { op(w, 0, 0x8B, d, m); }
  void store(int w, const Mem& m, uint32_t s) { op(w, 0, 0x89, s, m); }
  void storeImm(int w, const Mem& m, int32_t v) {
    op(w, 0, 0xC7, 0, m);
    word((uint32_t)v);
  }
  void lea(int w, uint32_t d, const Mem& m) { op(w, 0, 0x8D, d, m); }
  void imm(uint32_t d, uint64_t v) {  // leaves the flags as they are
    need(32);
    if (v <= UINT32_MAX) {
      if (d >= 8)
        byte(0x41);
      byte(0xB8 | (d & 7));
      word((uint32_t)v);
    } else if (isInt32((int64_t)v)) {
      op(1, 0, 0xC7, 0, d);
      word((uint32_t)v);
    } else {
      byte(0x48 | d >> 3);
      byte(0xB8 | (d & 7));
      quad(v);
    }
  }
  void test(int w, uint32_t a, uint32_t b) { op(w, 0, 0x85, a, b); }
  void shiftImm(int w, Shift s, uint32_t d, uint32_t v) {
    op(w, 0, 0xC1, s, d);
    byte(v);
  }
  void push(uint32_t r) {
    need(32);
    if (r >= 8)
      byte(0x41);
    byte(0x50 | (r & 7));
  }
  // Scalar floats; `r` are numbers of Reg
  void fmov(uint32_t d, uint32_t s) { op(0, 0, 0x0F28, d - XMM0, s - XMM0); }
  void fload(bool is64, uint32_t d, const Mem& m) { op(0, is64 ? 0xF2 : 0xF3, 0x0F10, d - XMM0, m); }
  void fstore(bool is64, const Mem& m, uint32_t s) { op(0, is64 ? 0xF2 : 0xF3, 0x0F11, s - XMM0, m); }
  template <class RM>
  void fop(bool is64, uint32_t opc, uint32_t d, const RM& s) { op(0, is64 ? 0xF2 : 0xF3, opc, d - XMM0, s); }
  void toXmm(int w, uint32_t d, uint32_t s) { op(w, 0x66, 0x0F6E, d - XMM0, s); }
  void fromXmm(int w, uint32_t d, uint32_t s) { op(w, 0x66, 0x0F7E, s - XMM0, d); }
  // shlx, shrx, sarx: d = s shifted by `by`
  void shiftx(int w, uint32_t prefix, uint32_t d, uint32_t s, uint32_t by) {
    need(32);
    const uint32_t pp = prefix == 0x66 ? 1 : prefix == 0xF3 ? 2 : 3;
    byte(0xC4);
    byte((d < 8) << 7 | 1 << 6 | (s < 8) << 5 | 2);
    byte((uint32_t)w << 7 | (~by & 15) << 3 | pp);
    byte(0xF7);
    byte(0xC0 | (d & 7) << 3 | (s & 7));
  }

  void jump(Label& l) { branch(0xEB, 0xE9, l); }
  void jump(Cond c, Label& l) {
    if (c == CC_FNE) {
      jump(CC_NE, l);
      jump(CC_P, l);
    } else if (c == CC_FEQ) {
      Label no;
      jump(CC_P, no);
      jump(CC_E, l);
      bind(no);
    } else {
      branch(0x70u | c, 0x0F80u | c, l);
    }
  }
  void bind(Label& l) {
    l.pos = (int32_t)n;
    for (int32_t at = l.last; at >= 0;) {
      int32_t next;
      std::memcpy(&next, &out[(size_t)at], 4);
      setWord((size_t)at, (uint32_t)(l.pos - at - 4));
      at = next;
    }
  }

private:
  void start(int w, uint32_t prefix, uint32_t opc, uint32_t reg, uint32_t index, uint32_t rm, bool isByte) {
    if (prefix)
      byte(prefix);
    const uint32_t rex = 0x40u | (uint32_t)w << 3 | (reg >> 3 & 1) << 2 | (index >> 3 & 1) << 1 | (rm >> 3 & 1);
    if (rex != 0x40 || isByte)
      byte(rex);
    if (opc > 0xFFFF)
      byte(opc >> 16);
    if (opc > 0xFF)
      byte(opc >> 8);
    byte(opc);
  }
  void address(uint32_t reg, const Mem& m) {
    const uint32_t mod = m.disp == 0 && (m.base & 7) != RBP ? 0 : isInt8(m.disp) ? 1 : 2;
    const uint32_t r = (reg & 7) << 3;
    if (m.index != NO_REG || (m.base & 7) == RSP) {
      byte(mod << 6 | r | 4);
      byte((uint32_t)m.scale << 6 | (m.index == NO_REG ? 4u : m.index & 7u) << 3 | (m.base & 7));
    } else {
      byte(mod << 6 | r | (m.base & 7));
    }
    if (mod == 1)
      byte((uint32_t)m.disp);
    else if (mod == 2)
      word((uint32_t)m.disp);
  }
  void branch(uint32_t shortOp, uint32_t longOp, Label& l) {
    need(32);
    if (l.pos >= 0 && isInt8(l.pos - (int64_t)n - 2)) {
      byte(shortOp);
      byte((uint32_t)(l.pos - (int32_t)n - 1));
      return;
    }
    if (longOp > 0xFF)
      byte(longOp >> 8);
    byte(longOp);
    if (l.pos >= 0) {
      word((uint32_t)(l.pos - (int32_t)n - 4));
    } else {
      const int32_t at = (int32_t)n;
      word((uint32_t)l.last);
      l.last = at;
    }
  }
};

constexpr bool isFloat(ValType t) { return t == ValType::F32 || t == ValType::F64; }
constexpr bool isWide(ValType t) { return t != ValType::I32 && t != ValType::F32; }

struct Value {
  enum Kind : uint8_t { Slot,   // in its place in the frame
                        InReg,  // in a register of its own
                        Local,
                        Const } kind = Slot;
  ValType type = ValType::I32;
  uint8_t reg = NO_REG;
  uint32_t local = 0;
  int32_t home = 0;  // from rbp
  uint64_t bits = 0;
  static Value constant(ValType t, uint64_t v) {
    Value c;
    c.kind = Const, c.type = t, c.bits = v;
    return c;
  }
};

class Compiler {
public:
  Compiler(const BaseInput& i, BaseCode& o)
      : in(i), mod(i.mod), body(i.mod.funcs[i.func - i.imported]), type(mod.types[body.typeIdx]), code(o), a(o.bytes) {}

  bool run() {
    if (!scan())
      return false;
    prologue();
    while (!ctls.empty())
      if (!step() || isUnknown)
        return false;
    epilogue();
    for (size_t i = 0; i < laters.size(); i++)
      later(laters[i]);
    emitTraps();
    const uint32_t frame = ((uint32_t)-lowest + outBytes + 15) & ~15u;
    a.setWord(frameAt, frame);
    a.out.resize(a.n);
    return !isUnknown;
  }

private:
  struct Block {
    uint8_t kind = 0;  // 0: the function, 1: block, 2: loop, 3: if, 4: its else, 5: try, 6: try_table
    ValType one = ValType::I32;
    bool hasOne = false;
    const FuncType* type = nullptr;
    size_t base = 0;       // values below it
    size_t params = 0;     // of `if`, in `kept`
    int32_t top = 0;       // the home of its first value ends here
    Label end, other;      // other: the start of a loop, the else, or where exceptions go that no catch has taken
    int32_t exnAt = 0;     // the ExnFrame of a try block
    bool isListed = false;  // as the handler of what its body throws
  };
  struct Later {  // code away from the path that runs mostly
    enum Kind : uint8_t { Poll,
                          Loop,
                          Trunc,
                          Subtype,
                          New } kind;
    uint8_t reg = 0, from = 0;
    bool is32 = false;
    uint32_t saved = 0, n = 0, m = 0;
    Label start, back;
    explicit Later(Kind k) : kind(k) {}
  };
  struct Move {
    uint8_t to, from;
    bool is64;
  };

  const BaseInput& in;
  const Module& mod;
  const FuncBody& body;
  const FuncType& type;
  BaseCode& code;
  Asm a;
  CodeReader r{body.code.data(), body.code.size()};
  const Features& cpu = features();

  std::vector<ValType> locals;
  std::vector<uint8_t> fixed;     // the register of each local, or NO_REG
  std::vector<uint32_t> pending;  // how often the stack names each local
  std::vector<Value> stack;
  std::vector<Value> kept;  // the parameters of all `if` that are open
  std::vector<Block> ctls;
  std::vector<Later> laters;
  Label traps[TRAP_ENDED + 1];
  Label leave;

  uint32_t busy = 0;     // registers of values on the stack
  uint32_t held = 0;     // registers of this instruction
  uint32_t ints = kInts, floats = kFloats;  // those without a local
  uint32_t owner[32] = {};
  uint32_t lost = 0;   // registers of locals whose value is only in the frame, after a call
  uint32_t dirty = 0;  // ... whose value is not in the frame
  uint32_t volatiles = 0;  // registers of locals that calls change
  uint32_t localOf[32] = {};
  uint8_t saved[5] = {CTX};
  uint32_t numSaved = 1;
  int32_t localsAt = 0, top = 0, lowest = 0;
  uint32_t outBytes = 0;
  size_t frameAt = 0;
  size_t flushed = 0;  // values at the bottom of the stack that have no register
  uint32_t loops = 0, loopDepth = 0, skipped = 0;
  bool isDead = false, isUnknown = false;
  size_t handlersFrom = SIZE_MAX;  // of a delegate: the blocks whose handlers do not get the exception
  bool hasFlags = false;  // the value on top of the stack is a condition
  Cond flags = CC_E;
  uint32_t want = UINT32_MAX;  // the local that the result goes to
  size_t wantEnd = 0;
  bool wantTee = false;
  bool hasCall = false, countsCalls = false, hasTry = false;
  uint32_t stackArgs = 0;  // of this function

  bool unknown() {
    isUnknown = true;
    return false;
  }

  // ---- Before the code: what the function has, and the registers of its locals

  bool scan() {
    for (const ValType t : type.results)
      if (t == ValType::V128)
        return false;
    locals.reserve(type.params.size() + body.locals.size());
    locals = type.params;
    locals.insert(locals.end(), body.locals.begin(), body.locals.end());
    if (std::find(locals.begin(), locals.end(), ValType::V128) != locals.end())
      return false;
    std::vector<uint64_t> uses(locals.size());
    std::vector<uint8_t> loopsIn;
    uint64_t weight = 1, calls = 0;
    bool hasTail = false;
    CodeReader s{body.code.data(), body.code.size()};
    for (Instr i; nextInstr(mod, s, i);)
      switch (i.op) {
      case 0x06:
      case 0x1F: hasTry = true; [[fallthrough]];
      case 0x02:
      case 0x04: loopsIn.push_back(0); break;
      case 0x03:
        loopsIn.push_back(1);
        if (weight < 1u << 18)
          weight *= 8;
        else
          loopsIn.back() = 0;
        break;
      case 0x18:
      case 0x0B:
        if (!loopsIn.empty()) {
          if (loopsIn.back())
            weight /= 8;
          loopsIn.pop_back();
        }
        break;
      case 0x10:
        countsCalls |= i.a == in.func;
        hasCall = true;
        calls += weight;
        break;
      case 0x11:
      case 0x14:
        hasCall = true;
        calls += weight;
        break;
      case 0x20:
      case 0x21:
      case 0x22:
        if (i.a < uses.size())
          uses[i.a] += weight;
        break;
      case 0x12:
      case 0x13:
      case 0x15:
        hasTail = true;
        calls += weight;
        break;
      case 0xFD:
      case 0xFE: return false;
      case 0xFB: calls += i.sub >= 6 && i.sub <= 19 && (i.sub <= 10 || i.sub >= 16) ? weight : 0; break;
      case 0x40:
      case 0xFC: calls += weight; break;
      default: break;
      }
    if (hasTail && hasTry)
      return false;
    countsCalls = (countsCalls || hasTail) && in.isPolled;

    fixed.assign(locals.size(), NO_REG);
    pending.assign(locals.size(), 0);
    std::vector<uint32_t> order;
    for (uint32_t i = 0; i < locals.size(); i++)
      if (uses[i] > 2 && !hasTry)  // a handler starts with the registers of the time when its block began
        order.push_back(i);
    constexpr size_t kMost = 24;  // more than there are registers
    const size_t n = std::min(order.size(), kMost);
    std::partial_sort(order.begin(), order.begin() + (ptrdiff_t)n, order.end(),
                      [&](uint32_t x, uint32_t y) { return uses[x] != uses[y] ? uses[x] > uses[y] : x < y; });
    size_t nSaved = 0, nOther = 0, nFloat = 0;
    const size_t maxSaved = std::size(kSavedLocals) - in.guardMem0;
    for (size_t k = 0; k < n; k++) {
      const uint32_t i = order[k];
      const bool overCalls = uses[i] > 3 * calls;  // a call writes and reads it
      uint32_t reg = NO_REG;
      if (isFloat(locals[i])) {
        if (overCalls && nFloat < 6)
          reg = XMM8 + (uint32_t)nFloat++;
      } else if (nSaved < maxSaved) {
        reg = kSavedLocals[nSaved++];
        saved[numSaved++] = (uint8_t)reg;
      } else if (overCalls && nOther < std::size(kOtherLocals)) {
        reg = kOtherLocals[nOther++];
      }
      if (reg == NO_REG)
        continue;
      fixed[i] = (uint8_t)reg;
      localOf[reg] = i;
      if (isXmm(reg) || reg < R12)
        volatiles |= bit(reg);
    }
    if (in.guardMem0)
      saved[numSaved++] = MEM;
    ints &= ~volatiles;
    floats &= ~volatiles;
    return true;
  }

  Mem localHome(uint32_t i) const { return {RBP, NO_REG, 0, localsAt + 8 * (int32_t)i}; }
  static Mem ctx(size_t offset) { return {CTX, NO_REG, 0, (int32_t)offset}; }

  void prologue() {
    // Goes to the optimized code when it ran often enough
    a.imm(TMP, (uint64_t)(uintptr_t)in.callsLeft);
    a.aluImm(0, SUB, Mem{TMP}, 1);
    Label cold;
    a.jump(CC_NS, cold);
    a.aluImm(0, ADD, Mem{TMP}, 1);
    a.storeImm(0, {RDI, NO_REG, 0, offsetof(WasmCtx, lazyIdx)}, (int32_t)in.func);
    a.imm(TMP, (uint64_t)(uintptr_t)in.hotFn);
    a.op(0, 0, 0xFF, 4, Mem{TMP});
    a.bind(cold);

    a.push(RBP);
    a.mov(1, RBP, RSP);
    a.op(1, 0, 0x81, SUB, RSP);
    frameAt = a.n;
    a.word(0);
    constexpr size_t kSmallFrame = 1024;  // smaller ones may go below the limit, which is far from the end of the stack
    const bool isChecked = hasCall || hasTry || locals.size() * 8 + body.code.size() * 8 > kSmallFrame;
    if (isChecked)
      a.alu(1, CMP, RSP, Mem{RDI, NO_REG, 0, offsetof(WasmCtx, stackLimit)});
    for (uint32_t k = 0; k < numSaved; k++)
      a.store(1, {RBP, NO_REG, 0, -8 * (int32_t)(k + 1)}, saved[k]);
    a.mov(1, CTX, RDI);
    if (isChecked)
      trapIf(CC_B, TRAP_STACK_OVERFLOW);
    localsAt = -8 * (int32_t)(numSaved + locals.size());
    top = lowest = localsAt;

    std::vector<Move> moves;
    size_t nInt = 1, nFloat = 0;
    std::vector<std::pair<uint32_t, int32_t>> fromStack;
    for (uint32_t i = 0; i < type.params.size(); i++) {
      const ValType t = locals[i];
      uint32_t from = NO_REG;
      if (isFloat(t) ? nFloat < 8 : nInt < std::size(kIntArgs))
        from = isFloat(t) ? XMM0 + (uint32_t)nFloat++ : kIntArgs[nInt++];
      if (from == NO_REG)
        fromStack.push_back({i, 16 + 8 * (int32_t)stackArgs++});
      else if (fixed[i] == NO_REG)
        storeReg(t, localHome(i), from);
      else if (fixed[i] == from)
        isFloat(t) || isWide(t) ? void() : a.mov(0, from, from);  // the upper half can have anything
      else
        moves.push_back({fixed[i], (uint8_t)from, isWide(t)});
    }
    parallel(moves);
    for (const auto& [i, off] : fromStack) {
      const Mem m{RBP, NO_REG, 0, off};
      if (fixed[i] != NO_REG) {
        loadMem(locals[i], fixed[i], m);
      } else {
        a.load(isWide(locals[i]), TMP, m);
        a.store(isWide(locals[i]), localHome(i), TMP);
      }
    }
    bool isZero = false;
    for (uint32_t i = (uint32_t)type.params.size(); i < locals.size(); i++) {
      if (const uint32_t f = fixed[i]; f != NO_REG) {
        isXmm(f) ? a.op(0, 0, 0x0F57, f - XMM0, f - XMM0) : a.alu(0, XOR, f, f);
        continue;
      }
      if (!isZero)
        a.op(0, 0, 0x0F57, FTMP - XMM0, FTMP - XMM0);
      isZero = true;
      if (i + 1 < locals.size() && fixed[i + 1] == NO_REG)
        a.op(0, 0, 0x0F11, FTMP - XMM0, localHome(i++));  // two
      else
        a.fstore(true, localHome(i), FTMP);
    }
    if (in.guardMem0)
      a.load(1, MEM, ctx(offsetof(WasmCtx, memBase)));
    dirty = volatiles;
    if (countsCalls)
      poll();
    Block f;
    f.type = &type;
    f.top = top;
    ctls.push_back(f);
  }

  void epilogue() {
    a.bind(leave);
    leaveFrame();
    a.byte(0xC3);
  }
  void leaveFrame() {
    for (uint32_t k = 0; k < numSaved; k++)
      a.load(1, saved[k], {RBP, NO_REG, 0, -8 * (int32_t)(k + 1)});
    a.need(32);
    a.byte(0xC9);  // leave
  }

  void trapIf(Cond c, TrapCode t) { a.jump(c, traps[t]); }
  void emitTraps() {
    for (uint32_t t = 0; t < std::size(traps); t++) {
      if (!traps[t].isUsed())
        continue;
      a.bind(traps[t]);
      a.mov(1, RDI, CTX);
      a.imm(RSI, t);
      host((const void*)rivr_wasm_trap);
    }
  }
  void host(const void* fn) {
    a.need(32);
    a.byte(0xE8);
    code.hostCalls.push_back({(uint32_t)a.n, fn});
    a.word(0);
  }

  // ---- Values

  // Loads and stores by type, and copies between registers of a kind
  void loadMem(ValType t, uint32_t d, const Mem& m) { isXmm(d) ? a.fload(t == ValType::F64, d, m) : a.load(isWide(t), d, m); }
  void storeReg(ValType t, const Mem& m, uint32_t s) { isXmm(s) ? a.fstore(t == ValType::F64, m, s) : a.store(isWide(t), m, s); }
  void copy(ValType t, uint32_t d, uint32_t s) {
    if (d != s)
      isXmm(d) ? a.fmov(d, s) : a.mov(isWide(t), d, s);
  }
  void setConst(ValType t, uint32_t d, uint64_t v) {
    if (!isXmm(d)) {
      if (v || hasFlags)
        a.imm(d, v);
      else
        a.alu(0, XOR, d, d);
    } else if (!v) {
      a.op(0, 0, 0x0F57, d - XMM0, d - XMM0);
    } else {
      a.imm(TMP, v);
      a.toXmm(isWide(t), d, TMP);
    }
  }
  void storeConst(ValType t, const Mem& m, uint64_t v) {
    if (!isWide(t) || isInt32((int64_t)v)) {
      a.storeImm(isWide(t), m, (int32_t)v);
    } else {
      a.imm(TMP, v);
      a.store(1, m, TMP);
    }
  }

  // The register that has the value now, or NO_REG
  uint32_t regOf(const Value& v) const {
    if (v.kind == Value::InReg)
      return v.reg;
    if (v.kind != Value::Local || fixed[v.local] == NO_REG || (lost & bit(fixed[v.local])))
      return NO_REG;
    return fixed[v.local];
  }
  Mem memOf(const Value& v) const {
    if (v.kind == Value::Local)
      return localHome(v.local);
    return {RBP, NO_REG, 0, v.home};
  }
  void loadTo(uint32_t d, const Value& v) {
    if (const uint32_t s = regOf(v); s != NO_REG)
      copy(v.type, d, s);
    else if (v.kind == Value::Const)
      setConst(v.type, d, v.bits);
    else
      loadMem(v.type, d, memOf(v));
  }
  void storeTo(const Mem& m, const Value& v) {
    if (const uint32_t s = regOf(v); s != NO_REG) {
      storeReg(v.type, m, s);
    } else if (v.kind == Value::Const) {
      storeConst(v.type, m, v.bits);
    } else {
      const Mem from = memOf(v);
      if (from.disp == m.disp && from.base == m.base)
        return;
      a.load(isWide(v.type), TMP, from);
      a.store(isWide(v.type), m, TMP);
    }
  }

  uint32_t alloc(bool isF, uint32_t avoid = 0) {
    const uint32_t pool = (isF ? floats : ints) & ~avoid;
    uint32_t free = pool & ~(busy | held);
    if (free & kFirstInts)
      free &= kFirstInts;
    uint32_t reg = 0;
    if (free) {
      reg = (uint32_t)__builtin_ctz(free);
    } else {  // the value that is deepest in the stack goes to the frame
      uint32_t from = pool & busy, best = UINT32_MAX;
      for (; from; from &= from - 1)
        if (const uint32_t o = owner[__builtin_ctz(from)]; o < best)
          best = o;
      if (best == UINT32_MAX) {
        isUnknown = true;
        return isF ? XMM0 : RAX;
      }
      reg = stack[best].reg;
      spill(reg);
    }
    held |= bit(reg);
    return reg;
  }
  void spill(uint32_t reg) {
    Value& v = stack[owner[reg]];
    storeReg(v.type, {RBP, NO_REG, 0, v.home}, reg);
    v.kind = Value::Slot;
    busy &= ~bit(reg);
  }
  void spillAll() {
    while (busy)
      spill((uint32_t)__builtin_ctz(busy));
  }
  // A register for this instruction alone. The values that it has taken from the stack move away from it
  void claim(uint32_t reg, std::initializer_list<Value*> taken) {
    if (busy & bit(reg))
      spill(reg);
    for (Value* v : taken)
      if (v->kind == Value::InReg && v->reg == reg) {
        const uint32_t to = alloc(isXmm(reg), bit(RAX) | bit(RCX) | bit(RDX));
        copy(v->type, to, reg);
        v->reg = (uint8_t)to;
      }
    held |= bit(reg);
  }

  Value& push(Value v) {
    top -= 8;
    lowest = std::min(lowest, top);
    v.home = top;
    stack.push_back(v);
    return stack.back();
  }
  void pushReg(ValType t, uint32_t reg) {
    Value v;
    v.kind = Value::InReg, v.type = t, v.reg = (uint8_t)reg;
    held &= ~bit(reg);
    busy |= bit(reg);
    owner[reg] = (uint32_t)stack.size();
    push(v);
  }
  void pushLocal(uint32_t i) {
    Value v;
    v.kind = Value::Local, v.type = locals[i], v.local = i;
    pending[i]++;
    push(v);
  }
  void pushConst(ValType t, uint64_t v) { push(Value::constant(t, v)); }
  void pushSlot(ValType t) {  // whose value is in its home already
    Value v;
    v.type = t;
    push(v);
  }
  Value pop() {
    const Value v = stack.back();
    stack.pop_back();
    top += 8;
    flushed = std::min(flushed, stack.size());
    if (v.kind == Value::InReg) {
      busy &= ~bit(v.reg);
      held |= bit(v.reg);
    } else if (v.kind == Value::Local) {
      pending[v.local]--;
    }
    return v;
  }
  void dropTo(size_t size) {
    while (stack.size() > size)
      pop();
    held = 0;
  }

  // The register of a value, which has to stay as it is
  uint32_t use(Value& v) {
    if (v.kind == Value::Local && fixed[v.local] != NO_REG) {
      const uint32_t f = fixed[v.local];
      if (lost & bit(f)) {
        loadMem(v.type, f, localHome(v.local));
        lost &= ~bit(f);
      }
      return f;
    }
    if (v.kind == Value::InReg)
      return v.reg;
    return take(v);
  }
  // The register of a value, for this instruction to change
  uint32_t take(Value& v, uint32_t avoid = 0) {
    if (v.kind == Value::InReg && !(avoid & bit(v.reg)))
      return v.reg;
    const uint32_t d = alloc(isFloat(v.type), avoid);
    loadTo(d, v);
    v.kind = Value::InReg;
    v.reg = (uint8_t)d;
    return d;
  }

  // All values but constants into their homes, so that every path to a place finds them there
  void flush() {
    for (size_t i = flushed; i < stack.size(); i++) {
      Value& v = stack[i];
      if (v.kind == Value::Slot || v.kind == Value::Const)
        continue;
      storeTo({RBP, NO_REG, 0, v.home}, v);
      if (v.kind == Value::InReg)
        busy &= ~bit(v.reg);
      else if (v.kind == Value::Local)
        pending[v.local]--;
      v.kind = Value::Slot;
    }
    flushed = stack.size();
  }
  // All registers of locals have their values, as at every place where paths meet
  void restoreLocals() {
    for (; lost; lost &= lost - 1) {
      const uint32_t f = (uint32_t)__builtin_ctz(lost);
      loadMem(locals[localOf[f]], f, localHome(localOf[f]));
    }
  }
  void saveLocals() {
    for (uint32_t s = volatiles & dirty & ~lost; s; s &= s - 1) {
      const uint32_t f = (uint32_t)__builtin_ctz(s);
      storeReg(locals[localOf[f]], localHome(localOf[f]), f);
    }
    dirty = 0;
  }
  void meet(Label& l) {
    a.bind(l);
    lost = 0;
    dirty = volatiles;
  }

  // ---- Results that go straight to a local

  // Whether the next instruction sets a local that has a register and is not on the stack
  bool findWanted(uint32_t avoid = 0) {
    want = UINT32_MAX;
    if (r.pos >= r.n || (r.p[r.pos] != 0x21 && r.p[r.pos] != 0x22))
      return false;
    CodeReader next = r;
    uint8_t op = 0;
    uint32_t i = 0;
    if (!next.readByte(op) || !next.readU32(i) || fixed[i] == NO_REG || pending[i] || (avoid & bit(fixed[i])))
      return false;
    want = i;
    wantEnd = next.pos;
    wantTee = op == 0x22;
    return true;
  }
  uint32_t result(bool isF, uint32_t avoid = 0) { return findWanted(avoid) ? fixed[want] : alloc(isF); }
  // The register with the first operand for instructions that change that
  uint32_t resultFrom(Value& x, Value* y, bool canSwap) {
    if (findWanted()) {
      const uint32_t d = fixed[want];
      if (canSwap && y && regOf(*y) == d)
        std::swap(x, *y);
      if (!y || regOf(*y) != d) {
        loadTo(d, x);
        return d;
      }
      want = UINT32_MAX;
    }
    if (canSwap && y && x.kind != Value::InReg && y->kind == Value::InReg)
      std::swap(x, *y);
    return take(x);
  }
  void done(ValType t, uint32_t d) {
    if (want == UINT32_MAX)
      return pushReg(t, d);
    r.pos = wantEnd;
    lost &= ~bit(d);
    dirty |= bit(d);
    if (wantTee)
      pushLocal(want);
    want = UINT32_MAX;
  }

  void setLocal(uint32_t i, bool isTee) {
    Value v = pop();
    if (pending[i])
      keepOld(i);
    if (const uint32_t f = fixed[i]; f != NO_REG) {
      loadTo(f, v);
      lost &= ~bit(f);
      dirty |= bit(f);
      if (isTee)
        pushLocal(i);
      return;
    }
    storeTo(localHome(i), v);
    if (!isTee)
      return;
    if (v.kind == Value::InReg)
      pushReg(locals[i], v.reg);
    else if (v.kind == Value::Const)
      pushConst(locals[i], v.bits);
    else
      pushLocal(i);
  }
  // The values of the stack that name a local get its value before it changes
  void keepOld(uint32_t i) {
    for (size_t k = stack.size(); pending[i] && k-- > 0;) {
      if (stack[k].kind != Value::Local || stack[k].local != i)
        continue;
      const uint32_t d = alloc(isFloat(locals[i]));
      loadTo(d, stack[k]);
      stack[k].kind = Value::InReg;
      stack[k].reg = (uint8_t)d;
      held &= ~bit(d);
      busy |= bit(d);
      owner[d] = (uint32_t)k;
      pending[i]--;
    }
  }

  // ---- Conditions

  // A comparison is done: the next instruction can use the flags, else they become a value
  void pushFlags(Cond c) {
    held = 0;
    for (; r.pos < r.n && r.p[r.pos] == 0x45; r.pos++)
      c = inverse(c);
    const uint8_t next = r.pos < r.n ? r.p[r.pos] : 0;
    if (next == 0x0D || next == 0x04 || next == 0x1B || next == 0x1C) {
      hasFlags = true;
      flags = c;
      return;
    }
    const uint32_t d = result(false);
    if (c >= CC_FEQ) {
      a.op(0, 0, c == CC_FEQ ? 0x0F9B : 0x0F9A, 0, TMP, true);
      a.op(0, 0, c == CC_FEQ ? 0x0F94 : 0x0F95, 0, d, true);
      a.alu(0, c == CC_FEQ ? AND : OR, d, TMP);
    } else {
      a.op(0, 0, 0x0F90u | c, 0, d, true);
    }
    a.op(0, 0, 0x0FB6, d, d, true);
    done(ValType::I32, d);
  }
  // Takes the condition from the stack; hasFlags stays until it is used
  Cond popCond() {
    if (hasFlags)
      return flags;
    Value v = pop();
    if (v.kind == Value::Const) {
      a.imm(TMP, v.bits);
      a.test(0, TMP, TMP);
    } else if (const uint32_t s = regOf(v); s != NO_REG) {
      a.test(0, s, s);
    } else {
      a.aluImm(0, CMP, memOf(v), 0);
    }
    hasFlags = true;
    return CC_NE;
  }

  // ---- Control flow

  size_t count(const Block& b, bool params) const {
    if (b.type)
      return params ? b.type->params.size() : b.type->results.size();
    return !params && b.hasOne;
  }
  ValType typeAt(const Block& b, bool params, size_t i) const {
    return b.type ? (params ? b.type->params[i] : b.type->results[i]) : b.one;
  }
  static uint32_t resultReg(ValType t) { return isFloat(t) ? XMM0 : RAX; }

  // The values on top of the stack to where the target of a branch has them. The stack stays as it is
  void passResults(const Block& b) {
    const bool params = b.kind == 2;
    const size_t n = count(b, params);
    if (b.kind == 0) {
      passReturn(n);
      return;
    }
    if (n == 1 && !params) {
      loadTo(resultReg(stack.back().type), stack.back());
      return;
    }
    for (size_t k = 0; k < n; k++)
      storeTo({RBP, NO_REG, 0, b.top - 8 * (int32_t)(k + 1)}, stack[stack.size() - n + k]);
  }
  // The first result is in a register, the others in ctx->retBuf
  void passReturn(size_t n) {
    toBuffer(offsetof(WasmCtx, retBuf), 1, n);
    if (n)
      loadTo(resultReg(stack[stack.size() - n].type), stack[stack.size() - n]);
  }
  // Of the n values on top of the stack those from the first one on, to a buffer of the context
  void toBuffer(size_t buffer, size_t first, size_t n) {
    for (size_t k = first; k < n; k++) {
      const Value& v = stack[stack.size() - n + k];
      if (const uint32_t s = regOf(v); s != NO_REG && isXmm(s) && v.type == ValType::F64) {
        a.fmov(FTMP, s);
      } else {
        if (s != NO_REG && isXmm(s))
          a.fromXmm(0, TMP, s);
        else if (v.kind == Value::Const)
          a.imm(TMP, v.bits);
        else if (s != NO_REG)
          a.mov(isWide(v.type), TMP, s);
        else
          a.load(isWide(v.type), TMP, memOf(v));
        a.toXmm(1, FTMP, TMP);
      }
      a.load(1, TMP, ctx(buffer));
      a.fstore(true, {TMP, NO_REG, 0, 16 * (int32_t)k}, FTMP);
    }
  }
  Label& target(Block& b) { return b.kind == 0 ? leave : b.kind == 2 ? b.other : b.end; }

  // A call in code that leaves the normal path: the values are all in their homes
  void callAside(const void* fn, std::initializer_list<uint32_t> behindCtx) {
    a.mov(1, RDI, CTX);
    uint32_t k = 1;
    for (const uint32_t v : behindCtx)
      a.imm(kIntArgs[k++], v);
    host(fn);
  }
  void frameTo(uint32_t reg, const Block& b) { a.lea(1, reg, {RBP, NO_REG, 0, b.exnAt}); }
  bool hasHandlers(size_t from) const {
    return hasTry && std::any_of(ctls.begin() + (ptrdiff_t)from, ctls.end(), [](const Block& b) { return b.isListed; });
  }
  void popHandlers(size_t from) {
    for (size_t i = ctls.size(); hasTry && i-- > from;)
      if (ctls[i].isListed) {
        frameTo(RDI, ctls[i]);
        host((const void*)rivr_wasm_exn_pop);
      }
  }

  void branch(uint32_t depth) {
    Block& b = ctls[ctls.size() - 1 - depth];
    if (b.kind)
      restoreLocals();
    if (hasHandlers(ctls.size() - 1 - depth)) {
      flush();
      popHandlers(ctls.size() - 1 - depth);
    }
    passResults(b);
    a.jump(target(b));
  }
  void branchIf(Cond c, uint32_t depth) {
    Block& b = ctls[ctls.size() - 1 - depth];
    if (b.kind)
      restoreLocals();
    const size_t n = count(b, b.kind == 2);
    if (hasHandlers(ctls.size() - 1 - depth)) {
      flush();
      Label no;
      a.jump(inverse(c), no);
      hasFlags = false;
      branch(depth);
      a.bind(no);
      return;
    }
    const bool isThere = n == 1 && b.kind != 2 && regOf(stack.back()) == resultReg(stack.back().type);
    if (!n || isThere) {
      a.jump(c, target(b));
      hasFlags = false;
      return;
    }
    Label no;
    a.jump(inverse(c), no);
    hasFlags = false;
    passResults(b);
    a.jump(target(b));
    a.bind(no);
  }
  void die() {
    isDead = true;
    dropTo(ctls.back().base);
  }

  bool readBlock(Block& b) {
    if (r.pos >= r.n)
      return false;
    const uint8_t t = r.p[r.pos];
    if (t == 0x40)
      return r.skip(1);
    if (isValTypeByte(t)) {
      b.hasOne = true;
      return readValType(r, mod.rtts, b.one) && b.one != ValType::V128;
    }
    int64_t i = 0;
    if (!r.readS33(i) || i < 0 || (uint64_t)i >= mod.types.size())
      return false;
    b.type = &mod.types[(size_t)i];
    for (const auto* types : {&b.type->params, &b.type->results})
      if (std::find(types->begin(), types->end(), ValType::V128) != types->end())
        return false;
    return true;
  }

  bool enter(uint8_t kind) {
    Block b;
    b.kind = kind;
    if (!readBlock(b))
      return unknown();
    const Cond c = kind == 3 ? popCond() : CC_E;
    const size_t n = count(b, true);
    b.base = stack.size() - n;
    b.top = top + 8 * (int32_t)n;
    flush();
    restoreLocals();
    if (kind == 3) {
      b.params = kept.size();
      kept.insert(kept.end(), stack.end() - (ptrdiff_t)n, stack.end());
      a.jump(inverse(c), b.other);
      hasFlags = false;
    } else if (kind == 2) {
      if (!stack.empty() || hasHandlers(0))
        return unknown();  // optimized code begins with the locals alone
      meet(b.other);
      if (in.isPolled)
        poll();
      enterLoop(loops++);
      loopDepth++;
    }
    ctls.push_back(b);
    return true;
  }
  void orElse() {
    Block& b = ctls.back();
    if (!isDead) {
      restoreLocals();
      passResults(b);
      a.jump(b.end);
    }
    dropTo(b.base);
    startOther(b);
  }
  // The path of an `if` whose condition is false, with the parameters as they were
  void startOther(Block& b) {
    meet(b.other);
    b.kind = 4;
    for (size_t k = b.params; k < kept.size(); k++)
      push(kept[k]);
    kept.resize(b.params);
    isDead = false;
  }
  void finish() {
    Block& b = ctls.back();
    if (b.kind == 2) {  // only its end leads here
      loopDepth--;
      if (isDead)
        dropTo(b.base);
      ctls.pop_back();
      return;
    }
    if (b.kind >= 5 && b.isListed && !isDead) {
      flush();
      popHandlers(ctls.size() - 1);
    }
    if (b.kind == 5 && b.other.isUsed()) {  // what no catch has taken goes on
      if (!isDead) {
        passResults(b);
        a.jump(b.end);
      }
      isDead = true;
      a.bind(b.other);
      if (handlersFrom != SIZE_MAX) {  // a delegate
        b.isListed = false;
        popHandlers(handlersFrom);
        handlersFrom = SIZE_MAX;
      }
      frameTo(RSI, b);
      a.mov(1, RDI, CTX);
      host((const void*)rivr_wasm_exn_rethrow);
    }
    if (b.kind == 3) {  // without else: the parameters are the results
      if (count(b, true)) {
        orElse();
      } else {
        if (!isDead)
          restoreLocals();
        startOther(b);
      }
    }
    if (!isDead) {
      if (b.kind)
        restoreLocals();
      passResults(b);
    }
    const bool isReached = !isDead || b.end.isUsed();
    dropTo(b.base);
    top = b.top;
    if (b.kind && isReached) {
      if (b.end.isUsed())
        meet(b.end);
      const size_t n = count(b, false);
      if (n == 1)
        pushReg(typeAt(b, false, 0), resultReg(typeAt(b, false, 0)));
      else
        for (size_t k = 0; k < n; k++)
          pushSlot(typeAt(b, false, k));
    }
    isDead = !isReached;
    ctls.pop_back();
  }

  // ---- Exceptions

  // Begins a block with a handler. Its frame is below the values, and the code goes on behind the call of _setjmp(), a
  // second time when something was thrown: then at b.other
  bool enterTry(Block& b) {
    if (!readBlock(b))
      return false;
    if (count(b, true))
      return unknown();
    b.base = stack.size();
    b.top = top;
    flush();
    top = ((top - (int32_t)sizeof(ExnFrame)) & ~15);
    b.exnAt = top;
    lowest = std::min(lowest, top);
    return true;
  }
  void setHandler(Block& b) {
    frameTo(RDI, b);
    host((const void*)rivr_wasm_exn_push);
    frameTo(RDI, b);
    host((const void*)&_setjmp);
    b.isListed = true;
    a.test(0, RAX, RAX);
  }
  void match(const Block& b, uint32_t tag, bool withRef, Label& other) {
    frameTo(RSI, b);
    a.mov(1, RDI, CTX);
    a.imm(RDX, tag);
    a.imm(RCX, withRef);
    host((const void*)rivr_wasm_exn_match);
    a.test(1, RAX, RAX);
    a.jump(CC_E, other);
  }
  // Values of ctx->retBuf to where a label has its results
  void fromBuffer(Block& b) {
    const bool params = b.kind == 2;
    const size_t n = count(b, params);
    if (!n)
      return;
    a.load(1, TMP, ctx(offsetof(WasmCtx, retBuf)));
    if (b.kind == 0 || (n == 1 && !params))
      return loadMem(typeAt(b, params, 0), resultReg(typeAt(b, params, 0)), Mem{TMP});
    for (size_t k = 0; k < n; k++) {
      a.fload(true, FTMP, {TMP, NO_REG, 0, 16 * (int32_t)k});
      a.fstore(true, {RBP, NO_REG, 0, b.top - 8 * (int32_t)(k + 1)}, FTMP);
    }
  }
  bool tryTable() {
    Block b;
    b.kind = 6;
    uint32_t n = 0;
    if (!enterTry(b) || !r.readU32(n))
      return unknown();
    setHandler(b);
    Label body;
    a.jump(CC_E, body);
    for (; n; n--) {
      uint8_t kind = 0;
      uint32_t tag = UINT32_MAX, label = 0;
      if (!r.readByte(kind) || (kind < 2 && !r.readU32(tag)) || !r.readU32(label))
        return false;
      Label next;
      match(b, tag, kind & 1, next);
      Block& to = ctls[ctls.size() - 1 - label];
      popHandlers(ctls.size() - 1 - label);
      fromBuffer(to);
      a.jump(target(to));
      a.bind(next);
    }
    frameTo(RSI, b);
    a.mov(1, RDI, CTX);
    host((const void*)rivr_wasm_exn_rethrow);
    a.bind(body);
    ctls.push_back(b);
    return true;
  }
  bool tryBlock() {
    Block b;
    b.kind = 5;
    if (!enterTry(b))
      return false;
    setHandler(b);
    a.jump(CC_NE, b.other);
    ctls.push_back(b);
    return true;
  }
  void endBody(Block& b) {  // ... or that of a catch
    if (!isDead) {
      flush();
      if (b.isListed)
        popHandlers(ctls.size() - 1);
      passResults(b);
      a.jump(b.end);
    }
    dropTo(b.base);
    top = b.exnAt;
    b.isListed = false;
  }
  bool onCatch(bool isAll) {
    uint32_t tag = UINT32_MAX;
    if (!isAll && !r.readU32(tag))
      return false;
    Block& b = ctls.back();
    endBody(b);
    a.bind(b.other);
    b.other = Label{};
    match(b, tag, false, b.other);
    isDead = false;
    if (isAll)
      return true;
    const std::vector<ValType>& types = mod.types[mod.tagTypeIdx(tag)].params;
    if (std::find(types.begin(), types.end(), ValType::V128) != types.end())
      return unknown();
    if (!types.empty())
      a.load(1, TMP, ctx(offsetof(WasmCtx, retBuf)));
    for (size_t k = 0; k < types.size(); k++) {
      pushSlot(types[k]);
      a.fload(true, FTMP, {TMP, NO_REG, 0, 16 * (int32_t)k});
      a.fstore(true, memOf(stack.back()), FTMP);
    }
    return true;
  }
  bool delegate() {
    uint32_t label = 0;
    if (!r.readU32(label))
      return false;
    handlersFrom = ctls.size() - 1 - label;
    finish();
    return true;
  }
  bool throwTag() {
    uint32_t tag = 0;
    if (!r.readU32(tag))
      return false;
    const FuncType& f = mod.types[mod.tagTypeIdx(tag)];
    if (hasVector(f))
      return unknown();
    toBuffer(offsetof(WasmCtx, argBuf), 0, f.params.size());
    callAside((const void*)rivr_wasm_throw, {tag});
    die();
    return true;
  }

  // ---- Calls in place of the function

  // Puts the arguments where the caller has those of this function, and leaves its frame
  bool passTail(const FuncType& f) {
    size_t nInt = 1, nFloat = 0, nStack = 0;
    for (const ValType t : f.params)
      isFloat(t) ? (nFloat < 8 ? nFloat++ : nStack++) : (nInt < std::size(kIntArgs) ? nInt++ : nStack++);
    if (nStack > stackArgs || hasVector(f))
      return unknown();
    popArgs(f.params.size());
    passArgs(1, {RBP, NO_REG, 0, 16});
    return true;
  }
  bool tailCall(uint32_t func) {
    if (!passTail(mod.types[in.funcTypes[func]]))
      return false;
    a.mov(1, RDI, CTX);
    leaveFrame();
    a.byte(0xE9);
    code.calls.push_back({(uint32_t)a.n, func});
    a.word(0);
    die();
    return true;
  }
  // ... what an entry of a table or a cell names, whose address is in rax
  bool tailEntry(const FuncType& f) {
    if (f.results.size() > 1)  // in the buffer of the other instance
      return unknown();
    if (!passTail(f))
      return false;
    a.load(1, RDI, {RAX, NO_REG, 0, offsetof(TableEntry, ownerCtx)});
    a.load(1, TMP, {RAX, NO_REG, 0, offsetof(TableEntry, jitFn)});
    leaveFrame();
    a.op(0, 0, 0xFF, 4, TMP);
    die();
    return true;
  }

  bool branchTable() {
    uint32_t n = 0;
    if (!r.readU32(n))
      return false;
    Value v = pop();
    std::vector<uint32_t> depths(n + 1);
    for (uint32_t& d : depths)
      if (!r.readU32(d))
        return false;
    restoreLocals();
    if (!n) {
      branch(depths[0]);
      die();
      return true;
    }
    const size_t results = count(ctls[ctls.size() - 1 - depths[n]], ctls[ctls.size() - 1 - depths[n]].kind == 2);
    if (results || hasTry)
      flush();
    loadTo(TMP, v);
    a.aluImm(0, CMP, TMP, (int32_t)n);
    Label other;
    a.jump(CC_AE, other);
    a.op(1, 0, 0x8D, RCX, 5);  // mod 0 below makes it [rip + disp32]
    a.out[a.n - 1] = (RCX & 7) << 3 | 5;
    const size_t leaAt = a.n;
    a.word(0);
    a.op(1, 0, 0x63, TMP, Mem{RCX, TMP, 2, 0});
    a.alu(1, ADD, TMP, RCX);
    a.op(0, 0, 0xFF, 4, TMP);
    const size_t tableAt = a.n;
    a.setWord(leaAt, (uint32_t)(tableAt - leaAt - 4));
    a.need(size_t(n) * 4 + 32);
    a.n += size_t(n) * 4;
    std::vector<std::pair<uint32_t, uint32_t>> ways(n);  // depth and place in the table, to make each way once
    for (uint32_t k = 0; k < n; k++)
      ways[k] = {depths[k], k};
    std::sort(ways.begin(), ways.end());
    uint32_t at = 0;
    for (uint32_t k = 0; k < n; k++) {
      if (!k || ways[k].first != ways[k - 1].first) {
        at = (uint32_t)(a.n - tableAt);
        branch(ways[k].first);
      }
      a.setWord(tableAt + size_t(ways[k].second) * 4, at);
    }
    a.bind(other);
    branch(depths[n]);
    die();
    return true;
  }

  // ---- Counters of rounds and calls

  void poll() {
    a.aluImm(0, SUB, ctx(offsetof(WasmCtx, rounds)), 1);
    Later l(Later::Poll);
    a.jump(CC_S, l.start);
    a.bind(l.back);
    laters.push_back(l);
  }
  void enterLoop(uint32_t loop) {
    a.imm(TMP, (uint64_t)(uintptr_t)in.callsLeft);
    a.aluImm(0, SUB, Mem{TMP}, 1);
    Later l(Later::Loop);
    l.n = loop;
    if (loopDepth) {  // waits for the next round of the outer one, unless that takes long
      a.aluImm(0, CMP, Mem{TMP}, -4 * in.quickRuns);
      a.jump(CC_L, l.start);
    } else {
      a.jump(CC_S, l.start);
    }
    a.bind(l.back);
    laters.push_back(l);
  }

  void later(Later& l) {
    a.bind(l.start);
    lost = 0;
    dirty = volatiles;
    switch (l.kind) {
    case Later::Poll:
      saveLocals();
      a.mov(1, RDI, CTX);
      a.load(0, RSI, ctx(offsetof(WasmCtx, rounds)));
      host((const void*)rivr_wasm_poll);
      a.store(0, ctx(offsetof(WasmCtx, rounds)), RAX);
      lost = volatiles;
      restoreLocals();
      break;
    case Later::Loop: {
      for (uint32_t i = 0; i < locals.size(); i++)
        if (fixed[i] != NO_REG)
          storeReg(locals[i], localHome(i), fixed[i]);
      a.mov(1, RDI, CTX);
      a.imm(RSI, in.func);
      a.imm(RDX, l.n);
      host((const void*)rivr_wasm_loop_code);
      a.test(1, RAX, RAX);
      Label none;
      a.jump(CC_E, none);
      a.mov(1, RDI, CTX);
      a.lea(1, RSI, localHome(0));
      a.op(0, 0, 0xFF, 2, RAX);
      a.jump(leave);
      a.bind(none);
      lost = volatiles;
      restoreLocals();
      break;
    }
    case Later::Trunc: {
      const int32_t bytes = push(l.saved);
      if (l.from != XMM0)
        a.fmov(XMM0, l.from);
      if (l.n < 8)
        a.mov(1, RDI, CTX);
      host(in.truncFns[l.n]);
      a.mov(!l.is32, TMP, RAX);
      popSaved(l.saved, bytes);
      a.mov(1, l.reg, TMP);
      break;
    }
    case Later::New: {
      const int32_t bytes = push(l.saved);
      a.mov(1, RDI, CTX);
      a.imm(RSI, (uint64_t)(uintptr_t)mod.rtts[l.n]);
      host((const void*)rivr_wasm_struct_new);
      a.mov(1, TMP, RAX);
      popSaved(l.saved, bytes);
      a.mov(1, l.reg, TMP);
      break;
    }
    case Later::Subtype: {
      const int32_t bytes = push(l.saved);
      a.mov(0, RDI, TMP);
      a.imm(RSI, l.m);
      host((const void*)rivr_wasm_is_subtype);
      a.mov(1, TMP, RAX);
      popSaved(l.saved, bytes);
      a.test(1, TMP, TMP);
      break;
    }
    }
    a.jump(l.back);
  }
  // Registers for the time of a call, below the frame
  int32_t push(uint32_t regs) {
    const int32_t bytes = (8 * __builtin_popcount(regs) + 15) & ~15;
    if (bytes)
      a.aluImm(1, SUB, RSP, bytes);
    int32_t at = 0;
    for (; regs; regs &= regs - 1, at += 8)
      storeReg(isXmm((uint32_t)__builtin_ctz(regs)) ? ValType::F64 : ValType::I64, {RSP, NO_REG, 0, at}, (uint32_t)__builtin_ctz(regs));
    return bytes;
  }
  void popSaved(uint32_t regs, int32_t bytes) {
    int32_t at = 0;
    for (; regs; regs &= regs - 1, at += 8)
      loadMem(isXmm((uint32_t)__builtin_ctz(regs)) ? ValType::F64 : ValType::I64, (uint32_t)__builtin_ctz(regs), {RSP, NO_REG, 0, at});
    if (bytes)
      a.aluImm(1, ADD, RSP, bytes);
  }
  uint32_t liveRegs() const { return busy | held | (volatiles & ~lost); }

  // ---- Calls

  // Moves that happen at once: each goes when nothing else needs its target any more
  void parallel(std::vector<Move>& moves) {
    while (!moves.empty()) {
      bool hasMoved = false;
      for (size_t i = 0; i < moves.size();) {
        const Move m = moves[i];
        const bool isNeeded = std::any_of(moves.begin(), moves.end(), [&](const Move& o) { return &o != &moves[i] && o.from == m.to; });
        if (isNeeded) {
          i++;
          continue;
        }
        if (isXmm(m.to))
          a.fmov(m.to, m.from);
        else
          a.mov(m.is64, m.to, m.from);
        moves.erase(moves.begin() + (ptrdiff_t)i);
        hasMoved = true;
      }
      if (hasMoved || moves.empty())
        continue;
      const uint8_t to = moves[0].to, tmp = isXmm(to) ? FTMP : TMP;  // a circle
      isXmm(to) ? a.fmov(tmp, to) : a.mov(1, tmp, to);
      for (Move& m : moves)
        if (m.from == to)
          m.from = tmp;
    }
  }
  std::vector<Value> args;
  std::vector<Move> argMoves;
  std::vector<std::pair<uint32_t, const Value*>> argLoads;
  // Puts `args` where a function finds them, behind the context. All registers but those of locals over calls are free then
  void passArgs(size_t nInt, Mem onStack = {RSP, NO_REG, 0, 0}) {
    spillAll();
    saveLocals();
    argMoves.clear();
    argLoads.clear();
    size_t nFloat = 0;
    uint32_t nStack = 0;
    for (const Value& v : args) {
      const bool isF = isFloat(v.type);
      if (isF ? nFloat == 8 : nInt == std::size(kIntArgs)) {
        storeTo({onStack.base, NO_REG, 0, onStack.disp + 8 * (int32_t)nStack++}, v);
        continue;
      }
      const uint32_t to = isF ? XMM0 + (uint32_t)nFloat++ : kIntArgs[nInt++];
      const uint32_t from = regOf(v);
      if (from == NO_REG)
        argLoads.push_back({to, &v});
      else if (from != to)
        argMoves.push_back({(uint8_t)to, (uint8_t)from, isWide(v.type)});
    }
    outBytes = std::max(outBytes, 8 * nStack);
    parallel(argMoves);
    for (const auto& [to, v] : argLoads)
      loadTo(to, *v);
    held = 0;
    lost |= volatiles;
  }
  void popArgs(size_t n) {
    args.resize(n);
    for (size_t k = n; k-- > 0;)
      args[k] = pop();
  }
  // A helper of the runtime, with the context as its first argument. Its result is in rax
  void callHost(const void* fn, bool hasCtx = true) {
    passArgs(hasCtx);
    if (hasCtx)
      a.mov(1, RDI, CTX);
    host(fn);
  }
  bool hasVector(const FuncType& f) const {
    return std::find(f.params.begin(), f.params.end(), ValType::V128) != f.params.end() ||
           std::find(f.results.begin(), f.results.end(), ValType::V128) != f.results.end();
  }
  // The results after the first one are in the buffer of the instance of the function, whose context is in TMP
  void pushResults(const FuncType& f) {
    const size_t n = f.results.size();
    if (!n)
      return;
    if (n > 1) {
      a.load(1, TMP, {TMP, NO_REG, 0, offsetof(WasmCtx, retBuf)});
      for (size_t k = 1; k < n; k++) {
        a.fload(true, FTMP, {TMP, NO_REG, 0, 16 * (int32_t)k});
        a.fstore(true, {RBP, NO_REG, 0, top - 8 * (int32_t)(k + 1)}, FTMP);
      }
    }
    pushReg(f.results[0], resultReg(f.results[0]));
    for (size_t k = 1; k < n; k++)
      pushSlot(f.results[k]);
  }
  bool call(uint32_t func) {
    const FuncType& f = mod.types[in.funcTypes[func]];
    if (hasVector(f))
      return unknown();
    popArgs(f.params.size());
    passArgs(1);
    a.mov(1, RDI, CTX);
    a.need(32);
    a.byte(0xE8);
    code.calls.push_back({(uint32_t)a.n, func});
    a.word(0);
    if (f.results.size() > 1)
      a.mov(1, TMP, CTX);
    pushResults(f);
    return true;
  }
  // Calls what an entry of a table or a cell names, whose address is in rax
  void callEntry(const FuncType& f) {
    passArgs(1);
    a.load(1, RDI, {RAX, NO_REG, 0, offsetof(TableEntry, ownerCtx)});
    const bool needsCtx = f.results.size() > 1;
    const int32_t ctxAt = top - 8;
    if (needsCtx) {
      lowest = std::min(lowest, ctxAt);
      a.store(1, {RBP, NO_REG, 0, ctxAt}, RDI);
    }
    a.op(0, 0, 0xFF, 2, Mem{RAX, NO_REG, 0, offsetof(TableEntry, jitFn)});
    if (needsCtx)
      a.load(1, TMP, {RBP, NO_REG, 0, ctxAt});
    pushResults(f);
  }
  bool callIndirect(uint32_t typeIdx, uint32_t table, bool isTail) {
    const FuncType& f = mod.types[typeIdx];
    if (hasVector(f))
      return unknown();
    Value idx = pop();
    claim(RAX, {&idx});
    loadTo(RAX, idx);
    entryOf(table, RAX, TRAP_UNDEF_ELEM);
    const uint32_t id = mod.canonType[typeIdx];
    a.aluImm(0, CMP, Mem{RAX, NO_REG, 0, offsetof(TableEntry, canonType)}, (int32_t)id);
    Label ok;
    a.jump(CC_E, ok);
    a.aluImm(1, CMP, Mem{RAX, NO_REG, 0, offsetof(TableEntry, jitFn)}, 0);
    trapIf(CC_E, TRAP_UNDEF_ELEM);
    if (mod.rtts[typeIdx]->isFinal) {
      a.jump(traps[TRAP_INDIRECT_TYPE]);
    } else {
      a.load(0, TMP, {RAX, NO_REG, 0, offsetof(TableEntry, canonType)});
      isSubtypeOf(id);
      trapIf(CC_E, TRAP_INDIRECT_TYPE);
    }
    a.bind(ok);
    if (isTail)
      return tailEntry(f);
    popArgs(f.params.size());
    callEntry(f);
    return true;
  }
  // Whether the type in TMP is one below another, which the flags tell afterwards
  void isSubtypeOf(uint32_t id) {
    Later l(Later::Subtype);
    l.m = id;
    l.saved = liveRegs();
    a.jump(l.start);
    a.bind(l.back);
    laters.push_back(l);
  }
  // The index in `reg` becomes the address of the entry of a table
  void entryOf(uint32_t table, uint32_t reg, TrapCode trap) {
    const int32_t at = (int32_t)(table * sizeof(TableView));
    a.load(1, TMP, ctx(offsetof(WasmCtx, tables)));
    if (mod.tableIs64(table)) {  // an index beyond 32 bits is beyond the table
      const uint32_t len = alloc(false);
      a.load(0, len, {TMP, NO_REG, 0, at + (int32_t)offsetof(TableView, len)});
      a.alu(1, CMP, reg, len);
    } else {
      a.alu(0, CMP, reg, Mem{TMP, NO_REG, 0, at + (int32_t)offsetof(TableView, len)});
    }
    trapIf(CC_AE, trap);
    static_assert(sizeof(TableEntry) == 1 << 5);
    a.shiftImm(1, SHL, reg, 5);
    a.alu(1, ADD, reg, Mem{TMP, NO_REG, 0, at + (int32_t)offsetof(TableView, entries)});
  }

  // ---- Memory

  bool readMemArg(uint32_t& mem, uint64_t& offset) {
    uint32_t align = 0, off32 = 0;
    mem = 0;
    if (!r.readU32(align) || ((align & 0x40) && !r.readU32(mem)))
      return false;
    if (mod.memIs64(mem))
      return r.readU64(offset);
    if (!r.readU32(off32))
      return false;
    offset = off32;
    return true;
  }
  // The place of an access of `size` bytes, after a look at the size of a memory without guard pages
  Mem addressOf(Value& at, uint32_t mem, uint64_t offset, uint32_t size) {
    const bool is64 = mod.memIs64(mem);
    if (in.guardMem0 && !mem && !is64 && offset <= (1ull << 31) - 16) {
      if (at.kind == Value::Const && at.bits + offset <= INT32_MAX)
        return {MEM, NO_REG, 0, (int32_t)(at.bits + offset)};
      return {MEM, (uint8_t)use(at), 0, (int32_t)offset};
    }
    const uint32_t x = use(at), base = alloc(false);
    if (!is64 && offset + size <= INT32_MAX) {
      a.lea(1, TMP, {(uint8_t)x, NO_REG, 0, (int32_t)(offset + size)});
    } else {
      a.imm(TMP, offset);
      a.alu(1, ADD, TMP, x);
      if (is64)
        trapIf(CC_B, TRAP_OOB_MEM);
      a.aluImm(1, ADD, TMP, (int32_t)size);
      if (is64)
        trapIf(CC_B, TRAP_OOB_MEM);
    }
    const int32_t view = (int32_t)(mem * sizeof(MemView));
    if (mem) {
      a.load(1, base, ctx(offsetof(WasmCtx, mems)));
      a.alu(1, CMP, TMP, Mem{(uint8_t)base, NO_REG, 0, view + (int32_t)offsetof(MemView, size)});
    } else {
      a.alu(1, CMP, TMP, ctx(offsetof(WasmCtx, memSize)));
    }
    trapIf(CC_A, TRAP_OOB_MEM);
    if (mem)
      a.load(1, base, {(uint8_t)base, NO_REG, 0, view + (int32_t)offsetof(MemView, base)});
    else
      a.load(1, base, ctx(offsetof(WasmCtx, memBase)));
    if (offset <= INT32_MAX)
      return {(uint8_t)base, (uint8_t)x, 0, (int32_t)offset};
    a.alu(1, ADD, base, TMP);
    return {(uint8_t)base, NO_REG, 0, -(int32_t)size};
  }
  bool load(uint8_t op) {
    struct Form {
      ValType type;
      uint8_t size, w, prefix;
      uint16_t opc;
    };
    static constexpr Form forms[] = {
        {ValType::I32, 4, 0, 0, 0x8B}, {ValType::I64, 8, 1, 0, 0x8B}, {ValType::F32, 4, 0, 0xF3, 0x0F10}, {ValType::F64, 8, 0, 0xF2, 0x0F10},
        {ValType::I32, 1, 0, 0, 0x0FBE}, {ValType::I32, 1, 0, 0, 0x0FB6}, {ValType::I32, 2, 0, 0, 0x0FBF}, {ValType::I32, 2, 0, 0, 0x0FB7},
        {ValType::I64, 1, 1, 0, 0x0FBE}, {ValType::I64, 1, 0, 0, 0x0FB6}, {ValType::I64, 2, 1, 0, 0x0FBF}, {ValType::I64, 2, 0, 0, 0x0FB7},
        {ValType::I64, 4, 1, 0, 0x63}, {ValType::I64, 4, 0, 0, 0x8B}};
    const Form& f = forms[op - 0x28];
    uint32_t mem = 0;
    uint64_t offset = 0;
    if (!readMemArg(mem, offset))
      return false;
    Value at = pop();
    const Mem m = addressOf(at, mem, offset, f.size);
    const bool isF = isFloat(f.type);
    const uint32_t d = findWanted() ? fixed[want] : !isF && at.kind == Value::InReg ? at.reg : alloc(isF);
    a.op(f.w, f.prefix, f.opc, isF ? d - XMM0 : d, m);
    done(f.type, d);
    return true;
  }
  // The lowest bytes of a value, by way of TMP if it has no register
  void storeSized(const Mem& m, uint32_t size, const Value& v) {
    const int w = size == 8;
    uint32_t s = regOf(v);
    if (v.kind == Value::Const && (!w || isInt32((int64_t)v.bits))) {
      a.op(w, size == 2 ? 0x66 : 0, size == 1 ? 0xC6 : 0xC7, 0, m);
      for (uint32_t k = 0; k < std::min(size, 4u); k++)
        a.byte((uint32_t)(v.bits >> 8 * k));
      return;
    }
    if (s == NO_REG)
      v.kind == Value::Const ? a.imm(s = TMP, v.bits) : a.load(isWide(v.type), s = TMP, memOf(v));
    if (isXmm(s))
      a.fstore(w, m, s);
    else
      a.op(w, size == 2 ? 0x66 : 0, size == 1 ? 0x88 : 0x89, s, m, size == 1);
  }
  bool store(uint8_t op) {
    static constexpr uint8_t sizes[] = {4, 8, 4, 8, 1, 2, 1, 2, 4};
    const uint32_t size = sizes[op - 0x36];
    uint32_t mem = 0;
    uint64_t offset = 0;
    if (!readMemArg(mem, offset))
      return false;
    Value v = pop(), at = pop();
    storeSized(addressOf(at, mem, offset, size), size, v);
    return true;
  }

  // ---- Integers

  void aluValue(int w, Alu op, uint32_t d, Value& v) {
    if (v.kind == Value::Const) {
      if (!w || isInt32((int64_t)v.bits)) {
        a.aluImm(w, op, d, (int32_t)v.bits);
      } else {
        a.imm(TMP, v.bits);
        a.alu(w, op, d, TMP);
      }
    } else if (const uint32_t s = regOf(v); s != NO_REG) {
      a.alu(w, op, d, s);
    } else {
      a.alu(w, op, d, memOf(v));
    }
  }
  void binary(int w, Alu op) {
    Value y = pop(), x = pop();
    const ValType t = w ? ValType::I64 : ValType::I32;
    if (op != SUB && x.kind == Value::Const)
      std::swap(x, y);
    if (op == SUB && y.kind == Value::Const && (w ? isInt32((int64_t)y.bits) : true) && (int32_t)y.bits != INT32_MIN) {
      y.bits = w ? (uint64_t)-(int64_t)y.bits : (uint32_t)-(int32_t)y.bits;
      op = ADD;
    }
    if (op == ADD && x.kind != Value::InReg && regOf(x) != NO_REG) {  // a sum elsewhere than in an operand
      const uint32_t s = regOf(x), o = regOf(y);
      const bool isImm = y.kind == Value::Const && (!w || isInt32((int64_t)y.bits));
      if (isImm || (o != NO_REG && y.kind != Value::InReg)) {
        const uint32_t d = result(false);
        if (d != s && d != o) {
          a.lea(w, d, isImm ? Mem{(uint8_t)s, NO_REG, 0, (int32_t)y.bits} : Mem{(uint8_t)s, (uint8_t)o, 0, 0});
        } else {
          aluValue(w, op, d, d == s ? y : x);
        }
        return done(t, d);
      }
    }
    const uint32_t d = resultFrom(x, &y, op != SUB);
    aluValue(w, op, d, y);
    done(t, d);
  }
  void multiply(int w) {
    Value y = pop(), x = pop();
    if (x.kind == Value::Const)
      std::swap(x, y);
    const ValType t = w ? ValType::I64 : ValType::I32;
    if (y.kind == Value::Const && (!w || isInt32((int64_t)y.bits))) {
      const uint32_t s = use(x), d = result(false);
      a.op(w, 0, 0x69, d, s);
      a.word((uint32_t)y.bits);
      return done(t, d);
    }
    const uint32_t d = resultFrom(x, &y, true);
    if (y.kind != Value::Const && regOf(y) == NO_REG)
      a.op(w, 0, 0x0FAF, d, memOf(y));
    else
      a.op(w, 0, 0x0FAF, d, use(y));
    done(t, d);
  }
  void shift(int w, Shift op) {
    Value y = pop(), x = pop();
    const ValType t = w ? ValType::I64 : ValType::I32;
    if (y.kind == Value::Const) {
      const uint32_t d = resultFrom(x, nullptr, false), by = (uint32_t)y.bits & (w ? 63 : 31);
      if (by)
        a.shiftImm(w, op, d, by);
      return done(t, d);
    }
    if (cpu.bmi2 && op >= SHL) {
      const uint32_t by = use(y), s = use(x), d = result(false);
      a.shiftx(w, op == SHL ? 0x66 : op == SAR ? 0xF3 : 0xF2, d, s, by);
      return done(t, d);
    }
    if (x.kind == Value::InReg && x.reg == RCX)
      take(x, bit(RCX));
    claim(RCX, {});
    loadTo(RCX, y);
    const uint32_t d = take(x, bit(RCX));
    a.op(w, 0, 0xD3, op, d);
    done(t, d);
  }
  void divide(int w, bool isSigned, bool isRem) {
    Value y = pop(), x = pop();
    const ValType t = w ? ValType::I64 : ValType::I32;
    const bool isConst = y.kind == Value::Const && y.bits;
    if (isConst && !isSigned && !(y.bits & (y.bits - 1))) {
      const uint32_t d = resultFrom(x, nullptr, false);
      Value mask = Value::constant(t, y.bits - 1);
      if (isRem)
        aluValue(w, AND, d, mask);
      else if (y.bits > 1)
        a.shiftImm(w, SHR, d, (uint32_t)__builtin_ctzll(y.bits));
      return done(t, d);
    }
    loadTo(TMP, y);
    claim(RAX, {&x});
    claim(RDX, {&x});
    loadTo(RAX, x);
    if (!isConst) {
      a.test(w, TMP, TMP);
      trapIf(CC_E, TRAP_DIV_ZERO);
    }
    Label ok, end;
    if (isSigned && (!isConst || (w ? y.bits == UINT64_MAX : (uint32_t)y.bits == UINT32_MAX))) {  // the smallest number by -1
      a.aluImm(w, CMP, TMP, -1);
      a.jump(CC_NE, ok);
      if (isRem) {
        a.alu(0, XOR, RDX, RDX);
        a.jump(end);
      } else {
        a.op(w, 0, 0xF7, 3, RAX);  // neg
        trapIf(CC_O, TRAP_INT_OVERFLOW);
        a.jump(end);
      }
      a.bind(ok);
    }
    if (isSigned) {
      a.need(32);
      if (w)
        a.byte(0x48);
      a.byte(0x99);  // cdq, cqo
    } else {
      a.alu(0, XOR, RDX, RDX);
    }
    a.op(w, 0, 0xF7, isSigned ? 7 : 6, TMP);
    a.bind(end);
    pushReg(t, isRem ? RDX : RAX);
  }
  void compare(int w, Cond c) {
    Value y = pop(), x = pop();
    if (x.kind == Value::Const) {
      std::swap(x, y);
      c = swapped(c);
    }
    const bool isImm = y.kind == Value::Const && (!w || isInt32((int64_t)y.bits));
    if (isImm && x.kind != Value::Const && regOf(x) == NO_REG) {
      a.aluImm(w, CMP, memOf(x), (int32_t)y.bits);
    } else {
      const uint32_t s = use(x);
      if (isImm && !y.bits)
        a.test(w, s, s);
      else
        aluValue(w, CMP, s, y);
    }
    pushFlags(c);
  }
  void countBits(int w, uint8_t op) {  // 0: clz, 1: ctz, 2: popcnt
    Value x = pop();
    const ValType t = w ? ValType::I64 : ValType::I32;
    const uint32_t s = use(x);
    if (op == 2 ? cpu.popcnt : op ? cpu.bmi1 : cpu.lzcnt) {
      const uint32_t d = result(false);
      a.op(w, 0xF3, op == 2 ? 0x0FB8 : op ? 0x0FBC : 0x0FBD, d, s);
      return done(t, d);
    }
    if (op == 2)
      return void(unknown());
    const uint32_t d = alloc(false);
    a.op(w, 0, op ? 0x0FBC : 0x0FBD, TMP, s);  // bsf, bsr: zero leaves no result
    a.imm(d, op ? (w ? 64 : 32) : (w ? 127 : 63));
    a.op(w, 0, 0x0F45, d, TMP);
    if (!op)
      a.aluImm(w, XOR, d, w ? 63 : 31);
    pushReg(t, d);
  }
  void extend(ValType t, int w, uint32_t opc, bool isByte) {
    Value x = pop();
    const uint32_t s = use(x), d = result(false);
    a.op(w, 0, opc, d, s, isByte);
    done(t, d);
  }
  void isNull(Value& v) {
    const uint32_t s = use(v);
    a.test(1, s, s);
  }

  bool select(bool hasTypes) {
    uint32_t n = 0;
    ValType t = ValType::I32;
    if (hasTypes && !r.readU32(n))
      return false;
    for (; n; n--)
      if (!readValType(r, mod.rtts, t))
        return false;
    Cond c = popCond();
    Value y = pop(), x = pop();
    t = hasTypes ? t : x.type;
    if (t == ValType::V128)
      return unknown();
    if (isFloat(t)) {
      const uint32_t d = take(x);
      Label end;
      a.jump(c, end);
      hasFlags = false;
      loadTo(d, y);
      a.bind(end);
      pushReg(t, d);
      return true;
    }
    if (c == CC_FNE) {
      std::swap(x, y);
      c = CC_FEQ;
    }
    const uint32_t d = take(x);
    const int w = isWide(t);
    auto moveIf = [&](Cond k) {
      if (y.kind != Value::Const && regOf(y) == NO_REG)
        a.op(w, 0, 0x0F40u | k, d, memOf(y));
      else
        a.op(w, 0, 0x0F40u | k, d, use(y));
    };
    if (c == CC_FEQ) {
      moveIf(CC_NE);
      moveIf(CC_P);
    } else {
      moveIf(inverse(c));
    }
    hasFlags = false;
    pushReg(t, d);
    return true;
  }

  // ---- Floats

  void floatValue(bool is64, uint32_t opc, uint32_t d, Value& v) {
    if (v.kind != Value::Const && regOf(v) == NO_REG)
      a.fop(is64, opc, d, memOf(v));
    else
      a.fop(is64, opc, d, use(v) - XMM0);
  }
  void floatBinary(bool is64, uint32_t opc, bool canSwap) {
    Value y = pop(), x = pop();
    const uint32_t d = resultFrom(x, &y, canSwap);
    floatValue(is64, opc, d, y);
    done(is64 ? ValType::F64 : ValType::F32, d);
  }
  void compareFloats(bool is64, Cond c) {
    Value y = pop(), x = pop();
    if (c == CC_B || c == CC_BE) {  // below is true for NaN as well, above is not
      std::swap(x, y);
      c = swapped(c);
    }
    const uint32_t s = use(x);
    if (y.kind != Value::Const && regOf(y) == NO_REG)
      a.op(0, is64 ? 0x66 : 0, 0x0F2E, s - XMM0, memOf(y));
    else
      a.op(0, is64 ? 0x66 : 0, 0x0F2E, s - XMM0, use(y) - XMM0);
    pushFlags(c);
  }
  void minMax(bool is64, bool isMax) {
    Value y = pop(), x = pop();
    const uint32_t o = use(y), d = take(x);
    const uint32_t packed = is64 ? 0x66 : 0;
    Label isNan, differ, end;
    a.op(0, packed, 0x0F2E, d - XMM0, o - XMM0);
    a.jump(CC_P, isNan);
    a.jump(CC_NE, differ);
    a.op(0, packed, isMax ? 0x0F54 : 0x0F56, d - XMM0, o - XMM0);  // the sign of zeros
    a.jump(end);
    a.bind(isNan);
    a.fop(is64, 0x0F58, d, o - XMM0);
    a.jump(end);
    a.bind(differ);
    a.fop(is64, isMax ? 0x0F5F : 0x0F5D, d, o - XMM0);
    a.bind(end);
    pushReg(is64 ? ValType::F64 : ValType::F32, d);
  }
  void signMask(uint32_t d, bool is64, bool isSign) {  // the sign bit, or all others
    a.op(0, 0x66, 0x0F76, d - XMM0, d - XMM0);
    a.op(0, 0x66, is64 ? 0x0F73 : 0x0F72, isSign ? 6 : 2, d - XMM0);
    a.byte(isSign ? (is64 ? 63 : 31) : 1);
  }
  bool floatUnary(bool is64, uint32_t k) {
    Value x = pop();
    const ValType t = is64 ? ValType::F64 : ValType::F32;
    if (k < 2) {
      const uint32_t d = resultFrom(x, nullptr, false);
      signMask(FTMP, is64, k);
      a.op(0, 0, k ? 0x0F57 : 0x0F54, d - XMM0, FTMP - XMM0);
      done(t, d);
      return true;
    }
    const uint32_t s = use(x), d = result(true);
    if (k == 6) {
      a.fop(is64, 0x0F51, d, s - XMM0);
    } else {
      if (!cpu.sse41)
        return unknown();
      static constexpr uint8_t modes[] = {10, 9, 11, 8};  // up, down, to zero, to the nearest even
      a.op(0, 0x66, is64 ? 0x0F3A0B : 0x0F3A0A, d - XMM0, s - XMM0);
      a.byte(modes[k - 2]);
    }
    done(t, d);
    return true;
  }
  void copySign(bool is64) {
    Value y = pop(), x = pop();
    const uint32_t o = use(y), d = resultFrom(x, &y, false);
    signMask(FTMP, is64, true);
    a.fmov(FTMP2, FTMP);
    a.op(0, 0, 0x0F54, FTMP2 - XMM0, o - XMM0);
    a.op(0, 0, 0x0F55, FTMP - XMM0, d - XMM0);
    a.op(0, 0, 0x0F56, FTMP - XMM0, FTMP2 - XMM0);
    a.fmov(d, FTMP);
    done(is64 ? ValType::F64 : ValType::F32, d);
  }
  // Floats to integers. k: as the opcodes 0xFC 0 to 7, traps: as the older ones
  void truncate(uint32_t k, bool canTrap) {
    Value x = pop();
    const bool is32 = k < 4, isUnsigned = k & 1, from64 = k & 2;
    const uint32_t s = use(x), d = alloc(false);
    a.op(1, from64 ? 0xF2 : 0xF3, 0x0F2C, d, s - XMM0);  // gives the smallest number for what does not fit
    Later l(Later::Trunc);
    if (is32) {
      isUnsigned ? a.mov(0, TMP, d) : a.op(1, 0, 0x63, TMP, d);
      a.alu(1, CMP, TMP, d);
      a.jump(CC_NE, l.start);
      if (!isUnsigned)
        a.mov(0, d, d);
    } else if (isUnsigned) {
      a.test(1, d, d);
      a.jump(CC_S, l.start);
    } else {
      a.aluImm(1, CMP, d, 1);
      a.jump(CC_O, l.start);
    }
    l.from = (uint8_t)s;
    l.reg = (uint8_t)d;
    l.is32 = is32;
    l.n = canTrap ? k : 8 + k;
    l.saved = liveRegs() & ~bit(d);
    a.bind(l.back);
    laters.push_back(l);
    pushReg(is32 ? ValType::I32 : ValType::I64, d);
  }
  void toFloat(bool to64, bool from64, bool isUnsigned) {
    Value x = pop();
    const uint32_t s = use(x), d = result(true);
    const uint32_t p = to64 ? 0xF2 : 0xF3;
    a.op(0, 0, 0x0F57, d - XMM0, d - XMM0);  // cvtsi2sd keeps the upper part, which would wait for what wrote that
    if (from64 && isUnsigned) {  // halved, with the lowest bit in the one above it for the rounding
      Label big, end;
      const uint32_t t = alloc(false);
      a.test(1, s, s);
      a.jump(CC_S, big);
      a.op(1, p, 0x0F2A, d - XMM0, s);
      a.jump(end);
      a.bind(big);
      a.mov(1, TMP, s);
      a.mov(0, t, s);
      a.shiftImm(1, SHR, TMP, 1);
      a.aluImm(0, AND, t, 1);
      a.alu(1, OR, TMP, t);
      a.op(1, p, 0x0F2A, d - XMM0, TMP);
      a.fop(to64, 0x0F58, d, d - XMM0);
      a.bind(end);
    } else {
      a.op(from64 || isUnsigned, p, 0x0F2A, d - XMM0, s);
    }
    done(to64 ? ValType::F64 : ValType::F32, d);
  }
  void reinterpret(ValType to) {
    Value x = pop();
    if (x.kind == Value::Const)
      return pushConst(to, x.bits);
    const uint32_t s = regOf(x);
    const uint32_t d = result(isFloat(to));
    if (s == NO_REG)
      loadMem(to, d, memOf(x));
    else if (isXmm(d))
      a.toXmm(isWide(to), d, s);
    else
      a.fromXmm(isWide(to), d, s);
    done(to, d);
  }

  // ---- Globals, tables, references

  void global(uint32_t i, bool isSet) {
    const ValType t = in.globals[i];
    const Mem cell{TMP};
    Value v;
    uint32_t s = 0;
    if (isSet) {
      v = pop();
      s = use(v);
    }
    a.load(1, TMP, ctx(offsetof(WasmCtx, globalPtrs)));
    a.load(1, TMP, {TMP, NO_REG, 0, (int32_t)(i * 8)});
    if (isSet)
      return storeReg(t, cell, s);
    const uint32_t d = result(isFloat(t));
    loadMem(t, d, cell);
    done(t, d);
  }
  // An index or length of a table of 64 bits for a helper with 32: what is too large stays too large
  Value tableWord(Value v, uint32_t table) {
    if (!mod.tableIs64(table))
      return v;
    const uint32_t d = take(v);
    a.mov(0, TMP, d);
    a.alu(1, CMP, TMP, d);
    Label fits;
    a.jump(CC_E, fits);
    a.imm(d, UINT32_MAX);
    a.bind(fits);
    v.type = ValType::I32;
    return v;
  }
  static Value number(uint32_t v) { return Value::constant(ValType::I32, v); }

  bool bulk() {
    uint32_t sub = 0, x = 0, y = 0;
    if (!r.readU32(sub))
      return false;
    if (sub < 8) {
      truncate(sub, false);
      return true;
    }
    if (sub > 17 || !r.readU32(x) || ((sub == 8 || sub == 10 || sub == 12 || sub == 14) && !r.readU32(y)))
      return unknown();
    auto take3 = [&](Value& p, Value& q, Value& n) {
      n = pop();
      q = pop();
      p = pop();
    };
    Value p, q, n;
    switch (sub) {
    case 8:  // memory.init
      take3(p, q, n);
      args = {number(x), number(y), p, q, n};
      callHost((const void*)rivr_wasm_mem_init);
      return true;
    case 9:
      args = {number(x)};
      callHost((const void*)rivr_wasm_data_drop);
      return true;
    case 10:
      take3(p, q, n);
      args = {number(x), number(y), p, q, n};
      callHost((const void*)rivr_wasm_mem_copy);
      return true;
    case 11:
      take3(p, q, n);
      args = {number(x), p, q, n};
      callHost((const void*)rivr_wasm_mem_fill);
      return true;
    case 12:  // table.init
      take3(p, q, n);
      args = {number(y), number(x), tableWord(p, y), q, n};
      callHost((const void*)rivr_wasm_table_init);
      return true;
    case 13:
      args = {number(x)};
      callHost((const void*)rivr_wasm_elem_drop);
      return true;
    case 14: {
      take3(p, q, n);
      const Value to = tableWord(p, x), from = tableWord(q, y), len = n.type == ValType::I32 ? n : tableWord(n, x);
      args = {number(x), number(y), to, from, len};
      callHost((const void*)rivr_wasm_table_copy);
      return true;
    }
    case 15:  // table.grow
      n = pop(), p = pop();
      args = {number(x), p, tableWord(n, x)};
      callHost((const void*)rivr_wasm_table_grow);
      mod.tableIs64(x) ? a.op(1, 0, 0x63, RAX, RAX) : a.mov(0, RAX, RAX);
      pushReg(mod.tableIs64(x) ? ValType::I64 : ValType::I32, RAX);
      return true;
    case 16: {  // table.size
      const uint32_t d = result(false);
      a.load(1, TMP, ctx(offsetof(WasmCtx, tables)));
      a.load(0, d, {TMP, NO_REG, 0, (int32_t)(x * sizeof(TableView) + offsetof(TableView, len))});
      done(mod.tableIs64(x) ? ValType::I64 : ValType::I32, d);
      return true;
    }
    default:  // table.fill
      take3(p, q, n);
      args = {number(x), tableWord(p, x), q, tableWord(n, x)};
      callHost((const void*)rivr_wasm_table_fill);
      return true;
    }
  }

  // ---- Objects

  // The register of an object, after a look whether there is one
  uint32_t useObject(Value& ref) {
    const uint32_t s = use(ref);
    if (isNullable(ref.type)) {
      a.test(1, s, s);
      trapIf(CC_E, TRAP_NULL_REF);
    }
    return s;
  }
  static bool hasVector(const Rtt* t) {
    return std::any_of(t->fields.begin(), t->fields.end(), [](const Rtt::Field& f) { return f.type == ValType::V128; });
  }
  void loadField(ValType t, const Mem& m, bool isSigned) {
    const bool isF = isFloat(t);
    const uint32_t d = result(isF);
    if (isPacked(t))
      a.op(0, 0, (isSigned ? 0x0FBEu : 0x0FB6u) | (t == ValType::I16), d, m);
    else
      loadMem(t, d, m);
    done(unpacked(t), d);
  }
  // The place of an element, after a look at the length
  Mem element(Value& array, Value& idx, uint32_t size) {
    const uint32_t o = useObject(array), i = use(idx);
    a.alu(0, CMP, i, Mem{(uint8_t)o, NO_REG, 0, offsetof(GcObject, length)});
    trapIf(CC_AE, TRAP_OOB_ARRAY);
    return {(uint8_t)o, (uint8_t)i, (uint8_t)__builtin_ctz(size), sizeof(GcObject)};
  }

  void newStruct(uint32_t typeIdx, bool isDefault) {
    const Rtt* t = mod.rtts[typeIdx];
    const size_t n = isDefault ? 0 : t->fields.size();
    const bool isSmall = t->size <= GcHeap::kMaxSmall;
    constexpr size_t kInRegs = 3;
    if (n > kInRegs || !isSmall)
      flush();
    std::vector<Value> vals(n);
    for (size_t k = n; k-- > 0;)
      vals[k] = pop();
    uint32_t d = RAX;
    if (isSmall) {  // the first free cell of its size
      d = alloc(false);
      const uint32_t lists = alloc(false);
      const Mem head{(uint8_t)lists, NO_REG, 0, (int32_t)(GcHeap::classOf(t->size) * 8)};
      Later l(Later::New);
      l.n = typeIdx;
      l.reg = (uint8_t)d;
      a.load(1, lists, ctx(offsetof(WasmCtx, gcFree)));
      a.load(1, d, head);
      a.test(1, d, d);
      a.jump(CC_E, l.start);
      a.load(1, TMP, {(uint8_t)d, NO_REG, 0, offsetof(GcObject, length)});  // the next one
      a.store(1, head, TMP);
      a.storeImm(1, {(uint8_t)d, NO_REG, 0, offsetof(GcObject, length)}, 0);
      a.imm(TMP, (uint64_t)(uintptr_t)t);
      a.store(1, Mem{(uint8_t)d}, TMP);
      a.bind(l.back);
      held &= ~bit(lists);
      l.saved = liveRegs() & ~bit(d);
      laters.push_back(l);
    } else {
      args = {Value::constant(ValType::I64, (uint64_t)(uintptr_t)t)};
      callHost((const void*)rivr_wasm_struct_new);
      held |= bit(RAX);
    }
    for (size_t k = 0; k < n; k++)
      storeSized({(uint8_t)d, NO_REG, 0, (int32_t)t->fields[k].offset}, sizeOfField(t->fields[k].type), vals[k]);
    for (uint32_t at = sizeof(GcObject); isDefault && at < t->size; at += 8)
      a.storeImm(1, {(uint8_t)d, NO_REG, 0, (int32_t)at}, 0);
    pushReg(refTo(t, false), d);
  }
  Mem below(uint32_t k) {  // the home of the next values, for the time of an instruction
    const int32_t at = top - 8 * (int32_t)(k + 1);
    lowest = std::min(lowest, at);
    return {RBP, NO_REG, 0, at};
  }
  // Calls rivr_wasm_array_fill() with the address of a value that is in memory; the other arguments are in `args`
  void fill(const Mem& value) {
    passArgs(1);
    a.lea(1, RCX, value);
    a.mov(1, RDI, CTX);
    host((const void*)rivr_wasm_array_fill);
  }
  static Value inReg(ValType t, uint32_t reg) {
    Value v;
    v.kind = Value::InReg, v.type = t, v.reg = (uint8_t)reg;
    return v;
  }
  Value inHome(ValType t, const Mem& m) const {
    Value v;
    v.type = t, v.home = m.disp;
    return v;
  }
  void newArray(uint32_t typeIdx, bool isDefault) {
    const Value n = pop();
    const Value v = isDefault ? number(0) : pop();
    const ValType t = refTo(mod.rtts[typeIdx], false);
    const bool isZero = v.kind == Value::Const && !v.bits;
    const Mem valueAt = below(0), countAt = below(1), refAt = below(2);
    if (!isZero) {
      storeTo(valueAt, v);
      storeTo(countAt, n);
    }
    args = {number(typeIdx), n};
    callHost((const void*)rivr_wasm_array_new);
    if (!isZero) {
      a.store(1, refAt, RAX);
      args = {inReg(t, RAX), number(0), number(0), inHome(ValType::I32, countAt)};
      fill(valueAt);
      a.load(1, RAX, refAt);
    }
    pushReg(t, RAX);
  }

  // Whether an object is of a type. One of the two answers follows the code, the other is a jump
  void cast(uint32_t s, uint32_t tmp, ValType from, ValType to, Label& yes, Label& no, bool thenYes) {
    auto last = [&](Cond c) { thenYes ? a.jump(inverse(c), no) : a.jump(c, yes); };
    auto always = [&](bool isYes) {
      if (isYes != thenYes)
        a.jump(isYes ? yes : no);
    };
    auto testBits = [&](uint32_t bits) {
      a.op(0, 0, 0xF7, 0, s);
      a.word(bits);
    };
    if (isNullable(from)) {
      a.test(1, s, s);
      a.jump(CC_E, isNullable(to) ? yes : no);
    }
    if (isSubtype(asNonNull(from), to))
      return always(true);
    const RefKind kind = refKind(to), known = refKind(from);
    if (kind == RefKind::Bottom)
      return always(false);
    if (isFuncRef(to)) {
      const Rtt* t = rttOf(refId(to));
      a.load(0, TMP, {(uint8_t)s, NO_REG, 0, offsetof(FuncCell, canonType)});
      a.aluImm(0, CMP, TMP, (int32_t)t->id);
      if (t->isFinal)
        return last(CC_E);
      a.jump(CC_E, yes);
      isSubtypeOf(t->id);
      return last(CC_NE);
    }
    if (kind == RefKind::I31) {
      testBits(1);
      return last(CC_NE);
    }
    if (kind == RefKind::Eq) {  // all but values of the host
      a.mov(0, TMP, s);
      a.aluImm(0, AND, TMP, 7);
      a.aluImm(0, CMP, TMP, 2);
      return last(CC_NE);
    }
    if (known == RefKind::Top || known == RefKind::Eq) {  // no object, perhaps
      testBits(7);
      a.jump(CC_NE, no);
    }
    if (known == RefKind::I31)
      return always(false);
    a.load(1, tmp, {(uint8_t)s, NO_REG, 0, offsetof(GcObject, rtt)});
    if (kind != RefKind::Type) {
      a.op(0, 0, 0x80, CMP, Mem{(uint8_t)tmp, NO_REG, 0, offsetof(Rtt, kind)});
      a.byte(kind == RefKind::Struct ? Rtt::Struct : Rtt::Array);
      return last(CC_E);
    }
    const Rtt* t = rttOf(refId(to));
    a.imm(TMP, (uint64_t)(uintptr_t)t);
    a.alu(1, CMP, tmp, TMP);
    if (!t->isFinal) {
      a.jump(CC_E, yes);
      if (t->depth > Rtt::kMinChain) {
        a.aluImm(0, CMP, Mem{(uint8_t)tmp, NO_REG, 0, offsetof(Rtt, depth)}, (int32_t)t->depth);
        a.jump(CC_B, no);
      }
      a.load(1, tmp, {(uint8_t)tmp, NO_REG, 0, offsetof(Rtt, chain)});
      a.alu(1, CMP, TMP, Mem{(uint8_t)tmp, NO_REG, 0, (int32_t)(t->depth - 1) * 8});
    }
    last(CC_E);
  }

  bool object() {
    uint32_t op = 0, x = 0, y = 0;
    if (!r.readU32(op))
      return false;
    const Rtt* t = nullptr;
    if (op <= 19 && op != 15) {
      if (!r.readU32(x) || x >= mod.rtts.size())
        return false;
      t = mod.rtts[x];
      if (hasVector(t))
        return unknown();
    }
    if (((op >= 2 && op <= 5) || (op >= 8 && op <= 10) || (op >= 17 && op <= 19)) && !r.readU32(y))
      return false;
    switch (op) {
    case 0:  // struct.new, struct.new_default
    case 1: newStruct(x, op); return true;
    case 2:  // struct.get, struct.get_s, struct.get_u
    case 3:
    case 4: {
      Value ref = pop();
      const uint32_t s = useObject(ref);
      loadField(t->fields[y].type, {(uint8_t)s, NO_REG, 0, (int32_t)t->fields[y].offset}, op == 3);
      return true;
    }
    case 5: {  // struct.set
      const Value v = pop();
      Value ref = pop();
      const uint32_t s = useObject(ref);
      storeSized({(uint8_t)s, NO_REG, 0, (int32_t)t->fields[y].offset}, sizeOfField(t->fields[y].type), v);
      return true;
    }
    case 6:
    case 7: newArray(x, op == 7); return true;
    case 8: {  // array.new_fixed
      flush();
      std::vector<Value> vals(y);
      for (size_t k = y; k-- > 0;)
        vals[k] = pop();
      args = {number(x), number(y)};
      callHost((const void*)rivr_wasm_array_new);
      for (uint32_t k = 0; k < y; k++)
        storeSized({RAX, NO_REG, 0, (int32_t)(sizeof(GcObject) + k * t->size)}, sizeOfField(t->fields[0].type), vals[k]);
      pushReg(refTo(t, false), RAX);
      return true;
    }
    case 9:     // array.new_data
    case 10: {  // array.new_elem
      const Value n = pop(), from = pop();
      args = {number(x), number(y), from, n};
      callHost((const void*)rivr_wasm_array_new_seg);
      pushReg(refTo(t, false), RAX);
      return true;
    }
    case 11:  // array.get, array.get_s, array.get_u
    case 12:
    case 13: {
      Value at = pop(), array = pop();
      const Mem m = element(array, at, t->size);
      loadField(t->fields[0].type, m, op == 12);
      return true;
    }
    case 14: {  // array.set
      const Value v = pop();
      Value at = pop(), array = pop();
      const Mem m = element(array, at, t->size);
      storeSized(m, t->size, v);
      return true;
    }
    case 15: {  // array.len
      Value array = pop();
      const uint32_t s = useObject(array), d = result(false);
      a.load(0, d, {(uint8_t)s, NO_REG, 0, offsetof(GcObject, length)});
      done(ValType::I32, d);
      return true;
    }
    case 16: {  // array.fill
      const Value n = pop(), v = pop(), at = pop(), array = pop();
      const Mem valueAt = below(4);
      storeTo(valueAt, v);
      args = {array, at, number(0), n};
      fill(valueAt);
      return true;
    }
    case 17: {  // array.copy
      const Value n = pop(), srcAt = pop(), src = pop(), dstAt = pop(), dst = pop();
      args = {dst, dstAt, src, srcAt, n};
      callHost((const void*)rivr_wasm_array_copy);
      return true;
    }
    case 18:    // array.init_data
    case 19: {  // array.init_elem
      const Value n = pop(), from = pop(), at = pop(), array = pop();
      args = {array, at, number(y), from, n};
      callHost(op == 18 ? (const void*)rivr_wasm_array_init_data : (const void*)rivr_wasm_array_init_elem);
      return true;
    }
    case 20:  // ref.test, ref.test null
    case 21: {
      ValType to = ValType::AnyRef;
      if (!readHeapType(r, mod.rtts, op & 1, to))
        return false;
      Value ref = pop();
      const uint32_t s = use(ref), tmp = alloc(false), d = alloc(false);
      Label yes, no, end;
      cast(s, tmp, ref.type, to, yes, no, true);
      a.bind(yes);
      a.imm(d, 1);
      a.jump(end);
      a.bind(no);
      a.imm(d, 0);
      a.bind(end);
      pushReg(ValType::I32, d);
      return true;
    }
    case 22:  // ref.cast, ref.cast null
    case 23: {
      ValType to = ValType::AnyRef;
      if (!readHeapType(r, mod.rtts, op & 1, to))
        return false;
      Value ref = pop();
      const uint32_t s = take(ref), tmp = alloc(false);
      Label yes;
      cast(s, tmp, ref.type, to, yes, traps[TRAP_CAST], true);
      a.bind(yes);
      pushReg(to, s);
      return true;
    }
    case 24:    // br_on_cast
    case 25: {  // br_on_cast_fail
      uint8_t bits = 0;
      ValType from = ValType::AnyRef, to = ValType::AnyRef;
      if (!r.readByte(bits) || !r.readU32(x) || !readHeapType(r, mod.rtts, bits & 1, from) || !readHeapType(r, mod.rtts, bits & 2, to))
        return false;
      Value ref = pop();
      const uint32_t s = take(ref), tmp = alloc(false);
      restoreLocals();
      Label yes, no;
      cast(s, tmp, ref.type, to, yes, no, op == 24);
      pushReg(ref.type, s);
      a.bind(op == 24 ? yes : no);
      branch(x);
      a.bind(op == 24 ? no : yes);
      stack.back().type = op == 25 ? to : isNullable(to) ? asNonNull(from) : from;
      return true;
    }
    case 26:  // any.convert_extern, extern.convert_any
    case 27: {
      ValType& v = stack.back().type;
      v = makeRef(op == 26 ? ValType::AnyRef : ValType::ExternRef, RefKind::Top, isNullable(v));
      return true;
    }
    case 28: {  // ref.i31
      Value v = pop();
      const uint32_t d = take(v);
      a.shiftImm(0, SHL, d, 1);
      a.aluImm(0, OR, d, 1);
      pushReg(makeRef(ValType::AnyRef, RefKind::I31, false), d);
      return true;
    }
    case 29:  // i31.get_s, i31.get_u
    case 30: {
      Value ref = pop();
      const uint32_t d = take(ref);
      if (isNullable(ref.type)) {
        a.test(1, d, d);
        trapIf(CC_E, TRAP_NULL_REF);
      }
      a.shiftImm(0, op == 30 ? SHR : SAR, d, 1);
      pushReg(ValType::I32, d);
      return true;
    }
    default: return unknown();
    }
  }

  // ---- One instruction

  bool step() {
    held = 0;
    if (isDead)
      return skip();
    uint8_t op = 0;
    uint32_t x = 0, y = 0;
    if (!r.readByte(op))
      return false;
    if (hasFlags && op != 0x0D && op != 0x04 && op != 0x1B && op != 0x1C)
      return unknown();
    switch (op) {
    case 0x00:
      a.jump(traps[TRAP_UNREACHABLE]);
      die();
      return true;
    case 0x01: return true;
    case 0x02: return enter(1);
    case 0x03: return enter(2);
    case 0x04: return enter(3);
    case 0x05: orElse(); return true;
    case 0x06: return tryBlock();
    case 0x07:
    case 0x19: return onCatch(op == 0x19);
    case 0x08: return throwTag();
    case 0x09: {  // rethrow
      if (!r.readU32(x))
        return false;
      frameTo(RSI, ctls[ctls.size() - 1 - x]);
      a.mov(1, RDI, CTX);
      host((const void*)rivr_wasm_exn_rethrow);
      die();
      return true;
    }
    case 0x0A: {  // throw_ref
      const Value v = pop();
      loadTo(RSI, v);
      callAside((const void*)rivr_wasm_throw_ref, {});
      die();
      return true;
    }
    case 0x0B: finish(); return true;
    case 0x18: return delegate();
    case 0x1F: return tryTable();
    case 0x0C:
      if (!r.readU32(x))
        return false;
      branch(x);
      die();
      return true;
    case 0x0D: {
      if (!r.readU32(x))
        return false;
      const Cond c = popCond();
      branchIf(c, x);
      return true;
    }
    case 0x0E: return branchTable();
    case 0x0F:
      branch((uint32_t)ctls.size() - 1);
      die();
      return true;
    case 0x10: return r.readU32(x) && call(x);
    case 0x11:
    case 0x13: return r.readU32(x) && r.readU32(y) && callIndirect(x, y, op == 0x13);
    case 0x12: return r.readU32(x) && tailCall(x);
    case 0x14:
    case 0x15: {  // call_ref, return_call_ref
      if (!r.readU32(x))
        return false;
      const FuncType& f = mod.types[x];
      if (hasVector(f))
        return unknown();
      Value ref = pop();
      claim(RAX, {&ref});
      loadTo(RAX, ref);
      a.test(1, RAX, RAX);
      trapIf(CC_E, TRAP_NULL_REF);
      if (op == 0x15)
        return tailEntry(f);
      popArgs(f.params.size());
      callEntry(f);
      return true;
    }
    case 0x1A: pop(); return true;
    case 0x1B: return select(false);
    case 0x1C: return select(true);
    case 0x20:
      if (!r.readU32(x))
        return false;
      pushLocal(x);
      return true;
    case 0x21:
    case 0x22:
      if (!r.readU32(x))
        return false;
      setLocal(x, op == 0x22);
      return true;
    case 0x23:
    case 0x24:
      if (!r.readU32(x) || in.globals[x] == ValType::V128)
        return unknown();
      global(x, op == 0x24);
      return true;
    case 0x25: {  // table.get
      if (!r.readU32(x))
        return false;
      Value idx = pop();
      const uint32_t d = take(idx);
      entryOf(x, d, TRAP_OOB_TABLE);
      a.load(1, d, {(uint8_t)d, NO_REG, 0, offsetof(TableEntry, rawRef)});
      pushReg(in.tables[x], d);
      return true;
    }
    case 0x26: {  // table.set
      if (!r.readU32(x))
        return false;
      const Value v = pop(), idx = pop();
      args = {number(x), tableWord(idx, x), v, number(1)};
      callHost((const void*)rivr_wasm_table_fill);
      return true;
    }
    case 0x3F: {  // memory.size
      if (!r.readU32(x))
        return false;
      const uint32_t d = result(false);
      if (x) {
        a.load(1, TMP, ctx(offsetof(WasmCtx, mems)));
        a.load(1, d, {TMP, NO_REG, 0, (int32_t)(x * sizeof(MemView) + offsetof(MemView, size))});
      } else {
        a.load(1, d, ctx(offsetof(WasmCtx, memSize)));
      }
      a.shiftImm(1, SHR, d, 16);
      done(mod.memIs64(x) ? ValType::I64 : ValType::I32, d);
      return true;
    }
    case 0x40: {  // memory.grow
      if (!r.readU32(x))
        return false;
      const Value n = pop();
      args = {number(x), n};
      callHost((const void*)rivr_wasm_mem_grow);
      if (!mod.memIs64(x))
        a.mov(0, RAX, RAX);
      pushReg(mod.memIs64(x) ? ValType::I64 : ValType::I32, RAX);
      return true;
    }
    case 0x41: {
      int32_t v = 0;
      if (!r.readI32(v))
        return false;
      pushConst(ValType::I32, (uint32_t)v);
      return true;
    }
    case 0x42: {
      int64_t v = 0;
      if (!r.readI64(v))
        return false;
      pushConst(ValType::I64, (uint64_t)v);
      return true;
    }
    case 0x43:
    case 0x44: {
      uint8_t b[8] = {};
      uint64_t v = 0;
      if (!r.readBytes(b, op == 0x43 ? 4 : 8))
        return false;
      std::memcpy(&v, b, 8);
      pushConst(op == 0x43 ? ValType::F32 : ValType::F64, v);
      return true;
    }
    case 0x45:
    case 0x50: {  // eqz
      pushConst(op == 0x45 ? ValType::I32 : ValType::I64, 0);
      compare(op == 0x50, CC_E);
      return true;
    }
    case 0x67:
    case 0x68:
    case 0x69: countBits(0, op - 0x67); return true;
    case 0x79:
    case 0x7A:
    case 0x7B: countBits(1, op - 0x79); return true;
    case 0x6A:
    case 0x7C: binary(op == 0x7C, ADD); return true;
    case 0x6B:
    case 0x7D: binary(op == 0x7D, SUB); return true;
    case 0x6C:
    case 0x7E: multiply(op == 0x7E); return true;
    case 0x6D:
    case 0x6E:
    case 0x6F:
    case 0x70: divide(0, op == 0x6D || op == 0x6F, op >= 0x6F); return true;
    case 0x7F:
    case 0x80:
    case 0x81:
    case 0x82: divide(1, op == 0x7F || op == 0x81, op >= 0x81); return true;
    case 0x71:
    case 0x83: binary(op == 0x83, AND); return true;
    case 0x72:
    case 0x84: binary(op == 0x84, OR); return true;
    case 0x73:
    case 0x85: binary(op == 0x85, XOR); return true;
    case 0x74:
    case 0x75:
    case 0x76:
    case 0x77:
    case 0x78:
    case 0x86:
    case 0x87:
    case 0x88:
    case 0x89:
    case 0x8A: {
      static constexpr Shift kinds[] = {SHL, SAR, SHR, ROL, ROR};
      const int w = op >= 0x86;
      shift(w, kinds[op - (w ? 0x86 : 0x74)]);
      return true;
    }
    case 0x98:
    case 0xA6: copySign(op == 0xA6); return true;
    case 0xA7: {  // i32.wrap_i64
      Value v = pop();
      if (v.kind == Value::Const) {
        pushConst(ValType::I32, (uint32_t)v.bits);
        return true;
      }
      const uint32_t s = regOf(v), d = result(false);
      s == NO_REG ? a.load(0, d, memOf(v)) : a.mov(0, d, s);
      done(ValType::I32, d);
      return true;
    }
    case 0xA8:
    case 0xA9:
    case 0xAA:
    case 0xAB: truncate(op - 0xA8u, true); return true;
    case 0xAE:
    case 0xAF:
    case 0xB0:
    case 0xB1: truncate(op - 0xAEu + 4, true); return true;
    case 0xAC: extend(ValType::I64, 1, 0x63, false); return true;
    case 0xAD: extend(ValType::I64, 0, 0x8B, false); return true;
    case 0xB2:
    case 0xB3:
    case 0xB4:
    case 0xB5: toFloat(false, op >= 0xB4, op & 1); return true;
    case 0xB7:
    case 0xB8:
    case 0xB9:
    case 0xBA: toFloat(true, op >= 0xB9, !(op & 1)); return true;
    case 0xB6:    // f32.demote_f64
    case 0xBB: {  // f64.promote_f32
      Value v = pop();
      const uint32_t s = use(v), d = result(true);
      a.fop(op == 0xB6, 0x0F5A, d, s - XMM0);
      done(op == 0xB6 ? ValType::F32 : ValType::F64, d);
      return true;
    }
    case 0xBC: reinterpret(ValType::I32); return true;
    case 0xBD: reinterpret(ValType::I64); return true;
    case 0xBE: reinterpret(ValType::F32); return true;
    case 0xBF: reinterpret(ValType::F64); return true;
    case 0xC0: extend(ValType::I32, 0, 0x0FBE, true); return true;
    case 0xC1: extend(ValType::I32, 0, 0x0FBF, false); return true;
    case 0xC2: extend(ValType::I64, 1, 0x0FBE, true); return true;
    case 0xC3: extend(ValType::I64, 1, 0x0FBF, false); return true;
    case 0xC4: extend(ValType::I64, 1, 0x63, false); return true;
    case 0xD0: {  // ref.null
      ValType t = ValType::FuncRef;
      if (!readHeapType(r, mod.rtts, true, t))
        return false;
      pushConst(t, REF_NULL);
      return true;
    }
    case 0xD1: {  // ref.is_null
      Value v = pop();
      isNull(v);
      pushFlags(CC_E);
      return true;
    }
    case 0xD2: {  // ref.func
      if (!r.readU32(x))
        return false;
      const uint32_t d = result(false);
      const int32_t at = (int32_t)(x * sizeof(FuncCell));
      a.load(1, d, ctx(offsetof(WasmCtx, funcCells)));
      if (x < in.imported)  // the cell is in its own instance
        a.load(1, d, {(uint8_t)d, NO_REG, 0, at + (int32_t)offsetof(FuncCell, rawRef)});
      else
        a.aluImm(1, ADD, d, at);
      done(asNonNull(ValType::FuncRef), d);
      return true;
    }
    case 0xD3: compare(1, CC_E); return true;
    case 0xD4: {  // ref.as_non_null
      Value v = pop();
      const uint32_t s = take(v);
      a.test(1, s, s);
      trapIf(CC_E, TRAP_NULL_REF);
      pushReg(asNonNull(v.type), s);
      return true;
    }
    case 0xD5:    // br_on_null
    case 0xD6: {  // br_on_non_null
      if (!r.readU32(x))
        return false;
      Value v = pop();
      const uint32_t s = take(v);
      a.test(1, s, s);
      hasFlags = true;
      if (op == 0xD5) {
        branchIf(CC_E, x);
        pushReg(asNonNull(v.type), s);
      } else {
        pushReg(asNonNull(v.type), s);
        branchIf(CC_NE, x);
        pop();
      }
      return true;
    }
    case 0xFB: return object();
    case 0xFC: return bulk();
    default: break;
    }
    if (op >= 0x28 && op <= 0x35)
      return load(op);
    if (op >= 0x36 && op <= 0x3E)
      return store(op);
    static constexpr Cond ints32[] = {CC_E, CC_NE, CC_L, CC_B, CC_G, CC_A, CC_LE, CC_BE, CC_GE, CC_AE};
    static constexpr Cond floatConds[] = {CC_FEQ, CC_FNE, CC_B, CC_A, CC_BE, CC_AE};
    if (op >= 0x46 && op <= 0x4F)
      return compare(0, ints32[op - 0x46]), true;
    if (op >= 0x51 && op <= 0x5A)
      return compare(1, ints32[op - 0x51]), true;
    if (op >= 0x5B && op <= 0x66)
      return compareFloats(op >= 0x61, floatConds[(op - 0x5B) % 6]), true;
    if ((op >= 0x8B && op <= 0x91) || (op >= 0x99 && op <= 0x9F))
      return floatUnary(op >= 0x99, (op - 0x8Bu) % 14);
    if ((op >= 0x92 && op <= 0x97) || (op >= 0xA0 && op <= 0xA5)) {
      static constexpr uint32_t opcs[] = {0x0F58, 0x0F5C, 0x0F59, 0x0F5E};
      const uint32_t k = (op - 0x92u) % 14;
      if (k < 4)
        floatBinary(op >= 0xA0, opcs[k], k == 0 || k == 2);
      else
        minMax(op >= 0xA0, k == 5);
      return true;
    }
    return unknown();
  }

  // Code that nothing leads to, up to the end or else of the block
  bool skip() {
    Instr i;
    const size_t at = r.pos;
    if (!nextInstr(mod, r, i))
      return false;
    switch (i.op) {
    case 0x03: loops++; [[fallthrough]];
    case 0x02:
    case 0x04:
    case 0x06:
    case 0x1F: skipped++; break;
    case 0x05:
      if (!skipped)
        orElse();
      break;
    case 0x07:
    case 0x19:
      if (!skipped) {
        r.pos = at + 1;
        return onCatch(i.op == 0x19);
      }
      break;
    case 0x18:
      if (!skipped) {
        r.pos = at + 1;
        return delegate();
      }
      skipped--;
      break;
    case 0x0B:
      if (skipped)
        skipped--;
      else
        finish();
      break;
    default: break;
    }
    return true;
  }
};

}  // namespace

bool hasBaseCompiler() { return true; }

bool baseCompile(const BaseInput& in, BaseCode& out) { return Compiler(in, out).run(); }

void baseStub(uint32_t func, std::vector<uint8_t>& out) {
  std::vector<uint8_t> bytes;
  Asm a(bytes);
  a.storeImm(0, {RDI, NO_REG, 0, offsetof(WasmCtx, lazyIdx)}, (int32_t)func);
  a.load(1, TMP, {RDI, NO_REG, 0, offsetof(WasmCtx, codeFns)});
  a.op(0, 0, 0xFF, 4, Mem{TMP, NO_REG, 0, (int32_t)(func * 8)});
  out.insert(out.end(), bytes.begin(), bytes.begin() + (ptrdiff_t)a.n);
}

void baseFirstCall(BaseCode& out) {
  Asm a(out.bytes);
  a.push(RBP);
  a.mov(1, RBP, RSP);
  constexpr int32_t kArgs = 8 * (6 + 8);
  a.aluImm(1, SUB, RSP, kArgs);
  auto each = [&](auto&& f) {
    int32_t at = 0;
    for (const uint32_t reg : kIntArgs)
      f(reg, Mem{RSP, NO_REG, 0, at}), at += 8;
    for (uint32_t k = 0; k < 8; k++)
      f(XMM0 + k, Mem{RSP, NO_REG, 0, at}), at += 8;
  };
  each([&](uint32_t reg, const Mem& m) { isXmm(reg) ? a.fstore(true, m, reg) : a.store(1, m, reg); });
  a.need(32);
  a.byte(0xE8);
  out.hostCalls.push_back({(uint32_t)a.n, (const void*)rivr_wasm_first_call});
  a.word(0);
  a.mov(1, TMP, RAX);
  each([&](uint32_t reg, const Mem& m) { isXmm(reg) ? a.fload(true, reg, m) : a.load(1, reg, m); });
  a.need(32);
  a.byte(0xC9);
  a.op(0, 0, 0xFF, 4, TMP);
  a.out.resize(a.n);
}

namespace {

// Where each parameter of a function is, behind `hidden` pointers: a register, or the n-th place on the stack
struct ArgPlaces {
  struct Place {
    ValType type;
    uint32_t reg, stack;
  };
  std::vector<Place> each;
  uint32_t onStack = 0;
  ArgPlaces(const FuncType& f, size_t hidden) {
    size_t nFloat = 0;
    for (const ValType t : f.params)
      if (isFloat(t) ? nFloat < 8 : hidden < std::size(kIntArgs))
        each.push_back({t, isFloat(t) ? XMM0 + (uint32_t)nFloat++ : kIntArgs[hidden++], 0});
      else
        each.push_back({t, NO_REG, onStack++});
  }
};

// Code around a call. A vector is passed by its address, and is returned in the buffer like the results after the first
class Wrapper {
public:
  explicit Wrapper(BaseCode& o) : code(o), a(o.bytes) {}

  void entry(const FuncType& f) {
    const ArgPlaces args(f, 1);
    enter({RBX, R12}, args.onStack);
    a.mov(1, RBX, RDI);
    a.mov(1, R12, RDX);
    a.mov(1, TMP, RCX);
    a.mov(1, RAX, RSI);
    int32_t at = 0;
    for (const auto& p : args.each) {
      const Mem from{RAX, NO_REG, 0, at};
      const uint32_t to = p.reg == NO_REG ? (uint32_t)R10 : p.reg;
      if (p.type == ValType::V128)
        a.lea(1, to, from);
      else if (isXmm(to))
        a.fload(p.type == ValType::F64, to, from);
      else
        a.load(isWide(p.type), to, from);
      if (p.reg == NO_REG)
        a.store(1, {RSP, NO_REG, 0, 8 * (int32_t)p.stack}, to);
      at += 16;
    }
    a.op(0, 0, 0xFF, 2, TMP);
    const bool inBuffer = isInBuffer(f);
    if (!f.results.empty() && !inBuffer)
      storeRaw(f.results[0], {R12}, isFloat(f.results[0]) ? XMM0 : RAX);
    if (inBuffer || f.results.size() > 1) {
      a.load(1, RAX, {RBX, NO_REG, 0, offsetof(WasmCtx, retBuf)});
      copyResults(f, R12, RAX);
    }
    leave({RBX, R12});
  }

  void import(const FuncType& f, uint32_t func, bool isDirect, bool canBeFast) {
    if (isDirect || canBeFast) {
      const int32_t at = (int32_t)(func * sizeof(FastHost));
      Label slow;
      a.load(1, RAX, {RDI, NO_REG, 0, offsetof(WasmCtx, fastHosts)});
      if (!isDirect) {
        a.test(1, RAX, RAX);
        a.jump(CC_E, slow);
        a.aluImm(1, CMP, Mem{RAX, NO_REG, 0, at + (int32_t)offsetof(FastHost, fn)}, 0);
        a.jump(CC_E, slow);
      }
      const ArgPlaces from(f, 1), to(f, 2);
      enter({}, to.onStack);
      for (size_t i = 0; i < to.each.size(); i++)
        if (to.each[i].reg == NO_REG)
          passOnStack(from.each[i], to.each[i].stack);
      for (size_t i = to.each.size(); i-- > 0;)
        if (const uint32_t reg = to.each[i].reg; reg != NO_REG && reg != from.each[i].reg)
          a.mov(1, reg, from.each[i].reg);
      a.load(1, RSI, {RAX, NO_REG, 0, at + (int32_t)offsetof(FastHost, ud)});
      a.op(0, 0, 0xFF, 2, Mem{RAX, NO_REG, 0, at + (int32_t)offsetof(FastHost, fn)});
      if (!f.results.empty() && f.results[0] == ValType::I32)
        a.mov(0, RAX, RAX);  // the upper half can have anything
      leave({});
      if (isDirect)
        return;
      a.bind(slow);
    }
    // A function of another instance, by what its references name: that has its newest code
    const int32_t at = (int32_t)(func * sizeof(FuncCell));
    Label host;
    a.load(1, RAX, {RDI, NO_REG, 0, offsetof(WasmCtx, funcCells)});
    a.load(1, TMP, {RAX, NO_REG, 0, at + (int32_t)offsetof(FuncCell, ownerCtx)});
    a.alu(1, CMP, TMP, RDI);
    a.jump(CC_E, host);
    a.load(1, RAX, {RAX, NO_REG, 0, at + (int32_t)offsetof(FuncCell, rawRef)});
    const Mem linked{RAX, NO_REG, 0, offsetof(FuncCell, jitFn)};
    if (f.results.size() <= 1 && !isInBuffer(f)) {
      a.mov(1, RDI, TMP);
      a.op(0, 0, 0xFF, 4, linked);
    } else {  // its other results are in the buffer of its instance
      const ArgPlaces args(f, 1);
      enter({RBX, R12}, args.onStack);
      a.mov(1, RBX, RDI);
      a.mov(1, R12, TMP);
      for (const auto& p : args.each)
        if (p.reg == NO_REG)
          passOnStack(p, p.stack);
      a.mov(1, RDI, R12);
      a.op(0, 0, 0xFF, 2, linked);
      a.load(1, TMP, {R12, NO_REG, 0, offsetof(WasmCtx, retBuf)});
      a.load(1, RCX, {RBX, NO_REG, 0, offsetof(WasmCtx, retBuf)});
      copyResults(f, RCX, TMP);
      leave({RBX, R12});
    }
    a.bind(host);
    enter({RBX}, 0);
    a.mov(1, RBX, RDI);
    a.load(1, RAX, {RDI, NO_REG, 0, offsetof(WasmCtx, argBuf)});
    int32_t to = 0;
    for (const auto& p : ArgPlaces(f, 1).each) {
      uint32_t reg = p.reg;
      if (reg == NO_REG)
        a.load(isWide(p.type), reg = TMP, stackArg(p.stack));
      if (p.type == ValType::V128)
        copy16({RAX, NO_REG, 0, to}, {(uint8_t)reg});
      else if (p.reg == NO_REG)
        a.store(1, {RAX, NO_REG, 0, to}, reg);
      else
        storeRaw(p.type, {RAX, NO_REG, 0, to}, reg);
      to += 16;
    }
    a.imm(RSI, func);
    a.imm(RDX, f.params.size());
    a.need(32);
    a.byte(0xE8);
    code.hostCalls.push_back({(uint32_t)a.n, (const void*)rivr_wasm_host_call});
    a.word(0);
    if (!f.results.empty() && !isInBuffer(f)) {
      a.load(1, RAX, {RBX, NO_REG, 0, offsetof(WasmCtx, retBuf)});
      const ValType t = f.results[0];
      isFloat(t) ? a.fload(t == ValType::F64, XMM0, {RAX}) : a.load(isWide(t), RAX, {RAX});
    }
    leave({RBX});
  }

  void end() { a.out.resize(a.n); }

private:
  BaseCode& code;
  Asm a;

  static bool isInBuffer(const FuncType& f) { return !f.results.empty() && f.results[0] == ValType::V128; }
  static Mem stackArg(uint32_t n) { return {RBP, NO_REG, 0, 16 + 8 * (int32_t)n}; }
  static Mem savedAt(size_t n) { return {RBP, NO_REG, 0, -8 * (int32_t)(n + 1)}; }

  void enter(std::initializer_list<uint32_t> saved, uint32_t onStack) {
    a.push(RBP);
    a.mov(1, RBP, RSP);
    if (const size_t bytes = (8 * (saved.size() + onStack) + 15) & ~(size_t)15)
      a.aluImm(1, SUB, RSP, (int32_t)bytes);
    size_t n = 0;
    for (const uint32_t r : saved)
      a.store(1, savedAt(n++), r);
  }
  void leave(std::initializer_list<uint32_t> saved) {
    size_t n = 0;
    for (const uint32_t r : saved)
      a.load(1, r, savedAt(n++));
    a.need(32);
    a.byte(0xC9);
    a.byte(0xC3);
  }
  void passOnStack(const ArgPlaces::Place& from, uint32_t to) {
    const Mem m{RSP, NO_REG, 0, 8 * (int32_t)to};
    if (from.reg != NO_REG)
      return isXmm(from.reg) ? a.fstore(true, m, from.reg) : a.store(1, m, from.reg);
    a.load(1, TMP, stackArg(from.stack));
    a.store(1, m, TMP);
  }
  // All 8 bytes of a place in a buffer, changes the register
  void storeRaw(ValType t, const Mem& m, uint32_t s) {
    if (t == ValType::F32)
      a.fromXmm(0, TMP, s);
    else if (t == ValType::I32)
      a.mov(0, s, s);
    t == ValType::F64 ? a.fstore(true, m, s) : a.store(1, m, t == ValType::F32 ? (uint32_t)TMP : s);
  }
  void copy16(const Mem& to, const Mem& from) {
    a.op(0, 0, 0x0F10, FTMP - XMM0, from);
    a.op(0, 0, 0x0F11, FTMP - XMM0, to);
  }
  void copyResults(const FuncType& f, uint8_t to, uint8_t from) {
    for (size_t k = isInBuffer(f) ? 0 : 1; k < f.results.size(); k++)
      copy16({to, NO_REG, 0, 16 * (int32_t)k}, {from, NO_REG, 0, 16 * (int32_t)k});
  }
};

}  // namespace

void baseEntry(const FuncType& type, BaseCode& out) {
  Wrapper w(out);
  w.entry(type);
  w.end();
}

void baseImport(const FuncType& type, uint32_t func, bool isDirect, bool canBeFast, BaseCode& out) {
  Wrapper w(out);
  w.import(type, func, isDirect, canBeFast);
  w.end();
}

}  // namespace rivr_wasm

#else

namespace rivr_wasm {

bool hasBaseCompiler() { return false; }
bool baseCompile(const BaseInput&, BaseCode&) { return false; }
void baseStub(uint32_t, std::vector<uint8_t>&) {}
void baseFirstCall(BaseCode&) {}
void baseEntry(const FuncType&, BaseCode&) {}
void baseImport(const FuncType&, uint32_t, bool, bool, BaseCode&) {}

}  // namespace rivr_wasm

#endif
