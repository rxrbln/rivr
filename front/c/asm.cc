// rivr - C/C++ front end (GNU extended inline assembly)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "asm_text.h"
#include "comp/compile.h"
#include "codegen/arm/arm.h"
#include "codegen/x86/x86.h"

namespace rivr_c {

// a statement into out, at file scope (out null) functions named by its labels
void CParser::cAsmStmt(Loc l, Vec<Stmt*>* out) {
  at++;
  bool vol = false, isGoto = false;
  while (key() == K_volatile || key() == K_inline || key() == K_goto) {
    vol |= key() == K_volatile;
    isGoto |= key() == K_goto;
    at++;
  }
  if (isGoto && !out)
    cError(l, "'asm goto' outside a function");
  expect(T_LPAREN);
  std::string_view tmpl = S(string()->sym);
  AsmStmt* a = A.make<AsmStmt>();
  bool& push = a->push;
  Vec<AsmCode> code;
  Vec<AsmOp> outs, ins;
  Vec<AsmClob> clobs;

  bool isX86 = T.cc == CC_SYSV_X64 || T.cc == CC_MS_X64 || T.cc == CC_I386;
  bool isX64 = T.cc == CC_SYSV_X64 || T.cc == CC_MS_X64;
  bool isArm64 = T.cc == CC_AAPCS64;
  bool isRiscv = T.cc == CC_LP64D || T.cc == CC_ILP32D || T.cc == CC_ILP32F || T.cc == CC_ILP32;
  bool isPpc = T.cc == CC_ELFV2 || T.cc == CC_PPC32, isM68k = T.cc == CC_M68K, isBfin = T.cc == CC_BFIN;
  const bool dataAddr = isM68k || isBfin;  // data and address registers of their own

  auto mapRegName = [&](std::string_view r, Loc rl) -> u32 {
    if (r.size() && r[0] == '%')
      r.remove_prefix(1);
    std::string_view rn = r;
    if (isX86) {
      if (r == "a" || r == "al" || r == "ah" || r == "ax" || r == "eax" || r == "rax")
        rn = isX64 ? "rax" : "eax";
      else if (r == "b" || r == "bl" || r == "bh" || r == "bx" || r == "ebx" || r == "rbx")
        rn = isX64 ? "rbx" : "ebx";
      else if (r == "c" || r == "cl" || r == "ch" || r == "cx" || r == "ecx" || r == "rcx")
        rn = isX64 ? "rcx" : "ecx";
      else if (r == "d" || r == "dl" || r == "dh" || r == "dx" || r == "edx" || r == "rdx")
        rn = isX64 ? "rdx" : "edx";
      else if (r == "S" || r == "si" || r == "sil" || r == "esi" || r == "rsi")
        rn = isX64 ? "rsi" : "esi";
      else if (r == "D" || r == "di" || r == "dil" || r == "edi" || r == "rdi")
        rn = isX64 ? "rdi" : "edi";
      else if (r == "bp" || r == "ebp" || r == "rbp")
        rn = isX64 ? "rbp" : "ebp";
      else if (r == "sp" || r == "esp" || r == "rsp")
        rn = isX64 ? "rsp" : "esp";
      else if (isX64 && r.size() >= 3 && r[0] == 'r' && (r.back() == 'd' || r.back() == 'w' || r.back() == 'b'))
        rn = r.substr(0, r.size() - 1);
    }
    char buf[8];
    if (isBfin && r.size() < sizeof buf) {
      for (size_t k = 0; k < r.size(); k++)
        buf[k] = (char)(r[k] >= 'A' && r[k] <= 'Z' ? r[k] + 32 : r[k]);
      rn = std::string_view(buf, r.size());
    } else if (isPpc && r == "sp")
      rn = "r1";
    else if (isPpc && r.size() >= 1 && r.size() < 5) {
      // 3 and fr1 are r3 and f1, v2 is vr2
      const bool fr = r.substr(0, 2) == "fr";
      const char* pre = r[0] >= '0' && r[0] <= '9' ? "r" : r[0] == 'v' && (r.size() < 2 || r[1] != 'r') ? "vr"
                                                       : fr                                             ? "f"
                                                                                                        : "";
      std::string_view num = r.substr(fr ? 2 : pre[0] == 'v');
      rn = std::string_view(buf, (size_t)snprintf(buf, sizeof buf, "%s%.*s", pre, (int)num.size(), num.data()));
    } else if (isX86 && r.size() < 6 && r.substr(0, 3) == "ymm") {
      rn = std::string_view(buf, (size_t)snprintf(buf, sizeof buf, "x%.*s", (int)r.size() - 1, r.data() + 1));
    } else if (isArm64 && r.size() > 1 && r.size() < 4 && std::string_view("vqshbw").find(r[0]) != std::string_view::npos && r[1] >= '0' && r[1] <= '9') {
      rn = std::string_view(buf, (size_t)snprintf(buf, sizeof buf, "%c%.*s", r[0] == 'w' ? 'x' : 'd', (int)r.size() - 1, r.data() + 1));
    } else if (isM68k) {
      if (r == "a7")
        rn = "sp";
      else if (r == "fp")
        rn = "a6";
    } else if (isRiscv && r == "fp") {
      rn = "s0";
    } else if (isRiscv && r.size() > 1 && r.size() < 4 && (r[0] == 'x' || r[0] == 'f') && r.substr(1).find_first_not_of("0123456789") == std::string_view::npos) {
      const u32 n = r.size() == 2 ? r[1] - '0' : (r[1] - '0') * 10 + r[2] - '0';
      if (n < 32)
        return n + (r[0] == 'f' ? T.regByName("ft0") : 0);
    }
    u32 p = T.regByName(rn);
    if (p == ~0u)
      cError(rl, "unsupported inline assembly register '%.*s'", (int)r.size(), r.data());
    return p;
  };

  static const char* const conds[][3] = {{"o"}, {"no"}, {"b", "c", "nae"}, {"ae", "nb", "nc"}, {"e", "z"}, {"ne", "nz"}, {"be", "na"}, {"a", "nbe"}, {"s"}, {"ns"}, {"p", "pe"}, {"np", "po"}, {"l", "nge"}, {"ge", "nl"}, {"le", "ng"}, {"g", "nle"}};
  auto cond = [&](std::string_view n) -> u32 {
    for (u32 cc = 0; cc < countof(conds); cc++)
      for (const char* c : conds[cc])
        if (c && n == c)
          return cc;
    return countof(conds);
  };

  struct ParsedOp {
    u32 flag = countof(conds);
    Sym symName = 0;
    std::string_view constr;
    Loc loc;
    Expr* e = nullptr;
    bool isOut = false;
    bool isRW = false;
    bool earlyClob = false;
    bool isImm = false;
    bool isMem = false;
    bool isXmm = false;
    bool isQ = false;
    bool isAddr = false;  // an address register of its own class
    bool hasTie = false;
    i64 immVal = 0;
    i32 tiedTo = -1;
    u32 phys = ~0u;
  };
  Vec<ParsedOp> ops;
  u32 nOuts = 0;

  auto parseOpList = [&](bool isOut) {
    if (k() == T_COLON || k() == C_DCOLON || k() == T_RPAREN)
      return;
    do {
      ParsedOp op;
      op.loc = loc();
      op.isOut = isOut;
      if (accept(T_LBRACK)) {
        if (k() != T_IDENT)
          cError(loc(), "expected symbolic operand name");
        op.symName = toks[at++].s;
        expect(T_RBRACK);
      }
      op.constr = S(string()->sym);
      expect(T_LPAREN);
      op.e = assignment();
      expect(T_RPAREN);
      ops.push(op);
      if (isOut)
        nOuts++;
    } while (accept(T_COMMA));
  };

  RegSet clobMask;
  bool basic = true;  // without operands: no %-substitution in the template
  // C_DCOLON ('::') in asm(...) splits into two empty ':' sections (e.g. '::: "memory"')
  bool pendingColon = false;
  auto asmColon = [&]() -> bool {
    if (pendingColon) {
      pendingColon = false;
      return true;
    }
    if (accept(C_DCOLON)) {
      pendingColon = true;
      return true;
    }
    return accept(T_COLON);
  };
  // asm goto's labels: their names and whether the template jumps to them
  struct Target {
    Sym name;
    Loc loc;
    bool used = false;
  };
  Vec<Target> targets;
  if (out && asmColon()) {
    basic = false;
    if (!pendingColon)
      parseOpList(true);
    if (asmColon()) {
      if (!pendingColon)
        parseOpList(false);
      if (asmColon()) {
        if (!pendingColon && k() != T_COLON && k() != C_DCOLON && k() != T_RPAREN) {
          do {
            Loc cl = loc();
            Sym nm = string()->sym;
            std::string_view cs = S(nm);
            auto isBfinSpecial = [&]() {
              if (!isBfin || cs.size() > 8)
                return false;
              char up[8];
              for (size_t k = 0; k < cs.size(); k++)
                up[k] = cs[k] >= 'a' && cs[k] <= 'z' ? (char)(cs[k] - 32) : cs[k];
              return nthName("CC ASTAT LC0 LC1 LT0 LT1 LB0 LB1 A0 A1 I0 I1 I2 I3 M0 M1 M2 M3 B0 B1 B2 B3 L0 L1 L2 L3",
                             std::string_view(up, cs.size())) >= 0;
            };
            if (cs == "memory") {
              a->clobMem = true;
              clobs.push(AsmClob{nm, cl, 0});
            } else if (isPpc && cs.size() == 3 && cs.substr(0, 2) == "cr" && cs[2] >= '2' && cs[2] <= '4') {
              cError(cl, "'%.*s' is not saved for the caller: use another field of the condition register", (int)cs.size(), cs.data());
            } else if (cs == "cc" || (isPpc && ((cs.size() == 3 && cs.substr(0, 2) == "cr" && cs[2] >= '0' && cs[2] < '8') || cs == "ctr" || cs == "xer" || cs == "ca")) ||
                       isBfinSpecial() ||
                       (isX86 && (cs == "flags" || cs == "fpsr" || cs == "dirflag" || cs == "st" || cs.substr(0, 3) == "st("))) {
              // nothing is kept in these over the statement
              a->clobCC = true;
              clobs.push(AsmClob{strtab.intern("cc"), cl, 0});
            } else if (cs == "redzone") {
              push = true;
            } else {
              u32 phys = mapRegName(cs, cl);
              clobMask.set(phys);
              // without the unit nothing is kept in its registers
              if (!T.softFloat || T.ri.cls[phys] != RC_FP)
                clobs.push(AsmClob{nm, cl, phys});
            }
          } while (accept(T_COMMA));
        }
        if (isGoto && asmColon())
          do {
            Loc tl = loc();
            targets.push(Target{ident("a label"), tl});
          } while (accept(T_COMMA));
      }
    }
  }
  expect(T_RPAREN);
  expect(T_SEMI);
  if (isGoto && !targets.n)
    cError(l, "'asm goto' without labels");

  // Register pools for general-purpose and XMM allocation
  Vec<u32> gpPool, qPool, xmmPool, addrPool;
  if (isX64) {
    for (const char* rn : {"rax", "rcx", "rdx", "rsi", "rdi", "r8", "r9", "r10", "r11"})
      gpPool.push(T.regByName(rn));
    for (const char* rn : {"rax", "rcx", "rdx", "rbx"})
      qPool.push(T.regByName(rn));
    for (const char* rn : {"xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7"})
      xmmPool.push(T.regByName(rn));
  } else if (isX86) {
    for (const char* rn : {"eax", "ecx", "edx", "esi", "edi", "ebx"})
      gpPool.push(T.regByName(rn));
    for (const char* rn : {"eax", "ecx", "edx", "ebx"})
      qPool.push(T.regByName(rn));
    for (const char* rn : {"xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5"})
      xmmPool.push(T.regByName(rn));
  } else if (isArm64) {
    for (const char* rn : {"x0", "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x9", "x10", "x11", "x12"})
      gpPool.push(T.regByName(rn));
    for (u32 r = arm::V0; r < arm::V0 + 32; r++)
      if (T.ri.callerSaved.has(r))
        xmmPool.push(r);
    for (u32 r = arm::V0; r < arm::V0 + 8; r++)
      qPool.push(r);
  } else if (isRiscv) {
    for (const char* rn : {"a0", "a1", "a2", "a3", "a4", "a5", "a6", "a7", "t0", "t1", "t2", "t3"})
      gpPool.push(T.regByName(rn));
    for (u32 r : T.ri.order[RC_FP])
      if (T.ri.callerSaved.has(r))
        xmmPool.push(r);
  } else if (dataAddr) {
    // two of each class are the caller's, the function saves the others
    for (u32 r : T.ri.order[RC_INT])
      gpPool.push(r), qPool.push(r);
    for (u32 r : T.ri.order[RC_ADDR])
      addrPool.push(r);
    for (u32 r : T.ri.order[RC_FP])
      xmmPool.push(r);
  } else {
    for (u32 r : T.ri.order[RC_INT])
      if (T.ri.callerSaved.has(r))
        gpPool.push(r);
    if (isPpc)
      for (u32 r : T.ri.order[RC_FP])
        if (T.ri.callerSaved.has(r))
          xmmPool.push(r);
  }

  auto orSet = [](RegSet x, const RegSet& y) -> RegSet {
    for (u32 i = 0; i < NPHYS / 64; i++)
      x.w[i] |= y.w[i];
    return x;
  };
  RegSet usedOut, usedIn, earlyClobMask;

  auto checkRegType = [&](Type* t, bool xmm, Loc rl) {
    Type* p = t->plain();
    if (xmm) {
      // the assembler has no instructions on 64 bytes
      const u32 most = isX86 ? std::min(T.vec.maxBytes(), 32u) : 16;
      const bool vec = (isX86 || isArm64) && vecElemOf(p) && p->size() >= (isX86 ? 16u : 8u) && p->size() <= most;
      const u32 unit = p->size() > 4 ? x86::EXT_SSE2 : x86::EXT_SSE | x86::EXT_SSE2;
      if (!vec && !(p->isFloat() && (!(isX86 || isArm64) || p->size() <= 8) && (!isX86 || isX64 || T.ext & unit)))
        cError(rl, "the target has no floating-point or vector register for an inline assembly operand of type %s", tn(t));
    } else {
      if (!(p->isInt() || p->kind == Type::Bool || p->kind == Type::Ptr || p->kind == Type::Fn) || p->size() > T.wordBits() / 8)
        cError(rl, "scalar word-sized operand required for inline assembly constraint");
    }
  };

  // the constants of the constraint letters I-P in GCC's manual, Machine Constraints
  auto letterFits = [&](char ch, i64 v) {
    if (isArm64) {
      const u64 u = (u64)(ch == 'J' ? 0 - (u64)v : v), low = (u32)v;
      auto wide = [](u64 x, u32 halves) {
        u32 used = 0;
        for (u32 k = 0; k < halves; k++)
          used += (x >> 16 * k & 0xFFFF) != 0;
        return used < 2;
      };
      switch (ch) {
      case 'I':
      case 'J': return u < 4096 || !(u & ~0xFFF000ull);
      case 'K': return arm::logImm(low, true) >= 0;
      case 'L': return arm::logImm(u, false) >= 0;
      case 'M': return wide(low, 2) || wide((u32)~low, 2) || arm::logImm(low, true) >= 0;
      case 'N': return wide(u, 4) || wide(~u, 4) || arm::logImm(u, false) >= 0;
      case 'Z': return !v;
      default: return ch == 'i' || ch == 'n';
      }
    }
    if (isRiscv)
      return ch == 'I' ? v >= -2048 && v < 2048 : ch == 'J' ? !v
                                              : ch == 'K'   ? v >= 0 && v < 32
                                                            : ch == 'i' || ch == 'n';
    switch (ch) {
    case 'I': return isPpc ? v == (i16)v : v >= 1 && v <= 8;
    case 'J': return isPpc ? (T.wordBits() == 32 ? v == (i32)v && !(v & 0xFFFF) : (u64)v == ((u64)v & 0xFFFF0000ull)) : v == (i16)v;
    case 'K': return isPpc ? v == (u16)v : v != (i8)v;
    case 'L': return isPpc ? v == (i32)v && !(v & 0xFFFF) : v >= -8 && v <= -1;
    case 'M': return isPpc ? v > 31 : v < -256 || v > 255;
    case 'N': return isPpc ? v > 0 && !(v & (v - 1)) : v >= 24 && v <= 31;
    case 'O': return isPpc ? v == 0 : v == 16;
    case 'P': return isPpc ? v > -32768 && v <= 32768 : v >= 8 && v <= 15;
    default: return ch == 'i' || ch == 'n';
    }
  };

  // a constant operand; 32-bit targets and signed 32-bit operands sign-extend
  auto constantOf = [&](Expr* e, i64& v) {
    if (!evalInt(e, v))
      return false;
    if ((isPpc || isM68k || isBfin) && e->ty->plain()->size() == 4 && (T.wordBits() == 32 || e->ty->plain()->sign))
      v = (i32)v;
    return true;
  };
  // A register variable of the stack pointer names the register itself:
  // it is neither loaded nor stored
  const u32 stackReg = T.regByName(isX64 ? "rsp" : isX86 ? "esp"
                                               : isPpc   ? "r1"
                                                         : "sp");
  auto isStack = [&](const ParsedOp& op) { return op.phys != ~0u && op.phys == stackReg; };

  // Pass 1: parse constraint letters & assign fixed registers
  for (u32 idx = 0; idx < ops.n; idx++) {
    ParsedOp& op = ops[idx];
    if (isBits(op.e))
      cError(op.loc, "bit-field in inline assembly operand");
    Sym own = op.e->k == EK::Name && op.e->var && !op.e->var->global ? op.e->var->section : 0;
    std::string_view cs = op.constr;
    op.earlyClob = cs.find('&') != std::string_view::npos;
    while (cs.size() && (cs[0] == '=' || cs[0] == '+' || cs[0] == '&' || cs[0] == '%')) {
      op.isRW |= cs[0] == '+';
      cs.remove_prefix(1);
    }
    if (cs.empty())
      cError(op.loc, "empty inline assembly constraint");
    if (isX86 && op.isOut && op.constr.substr(0, 4) == "=@cc" && isInt(op.e->ty->plain())) {
      op.flag = cond(op.constr.substr(4));
      if (op.flag < countof(conds))
        cs = "q";
    }
    if (cs[0] == '@')
      cError(op.loc, "unsupported inline assembly constraint '%.*s'", (int)op.constr.size(), op.constr.data());
    if (!op.isOut && ((cs[0] >= '0' && cs[0] <= '9') || cs[0] == '[')) {
      u32 ti = 0;
      if (cs[0] == '[') {
        size_t close = cs.find(']');
        if (close == std::string_view::npos || close <= 1)
          cError(op.loc, "unsupported inline assembly constraint '%.*s'", (int)op.constr.size(), op.constr.data());
        const Sym nm = strtab.intern(cs.substr(1, close - 1));
        while (ti < nOuts && ops[ti].symName != nm)
          ti++;
      } else {
        for (; cs.size() && cs[0] >= '0' && cs[0] <= '9'; cs.remove_prefix(1))
          ti = ti * 10 + (u32)(cs[0] - '0');
      }
      if (ti >= nOuts)
        cError(op.loc, "tied operand '%.*s' is no output", (int)op.constr.size(), op.constr.data());
      if (ops[ti].flag < countof(conds))
        cError(op.loc, "cannot tie input operand to a condition code");
      if (ops[ti].isMem || ops[ti].isImm)
        cError(op.loc, "cannot tie input operand to memory or immediate output %u", ti);
      if (ops[ti].hasTie || ops[ti].isRW)
        cError(op.loc, "duplicate tied operand for output %u", ti);
      ops[ti].hasTie = true;
      if (ops[ti].phys != ~0u) {
        if (usedIn.has(ops[ti].phys))
          cError(op.loc, "tied operand conflicts with fixed input register");
        usedIn.set(ops[ti].phys);
      }
      op.isXmm = ops[ti].isXmm;
      op.e = rv(op.e);
      checkRegType(op.e->ty, op.isXmm, op.loc);
      op.tiedTo = (i32)ti;
      continue;
    }
    bool hasReg = false, hasMem = false, hasImm = false, hasXmm = false, hasQ = false;
    u32 fixed = ~0u;
    i64 cv = 0;
    const bool constant = !isX86 && !op.isOut && constantOf(op.e, cv);
    for (char ch : cs) {
      if (isArm64) {
        // w, x and y: v0 to v31, to v15, to v7
        hasQ |= ch == 'x' || ch == 'y';
        hasReg |= ch == 'r' || ch == 'g';
        hasXmm |= ch == 'w' || ch == 'x' || ch == 'y';
        hasMem |= ch == 'm' || ch == 'o' || ch == 'Q';
        hasImm |= constant && letterFits(ch == 'g' ? 'i' : ch, cv);
      } else if (isPpc || dataAddr || isRiscv) {
        // PowerPC: d and f float, b not r0 (no operand is); m68k, Blackfin: d data, a address registers; RISC-V: A as m
        op.isAddr |= dataAddr && ch == 'a';
        hasQ |= dataAddr && ch == 'd';
        hasReg |= ch == 'r' || ch == 'g' || (dataAddr ? ch == 'a' || ch == 'd' : isPpc && ch == 'b');
        hasXmm |= ch == 'f' || (isPpc && ch == 'd');
        hasMem |= ch == 'm' || ch == 'o' || ch == 'Q' || (isPpc && ch == 'Z') || (isRiscv && ch == 'A');
        hasImm |= constant && letterFits(ch == 'g' ? 'i' : ch, cv);
      } else if (isX86 && (ch == 'a' || ch == 'b' || ch == 'c' || ch == 'd' || ch == 'S' || ch == 'D')) {
        char buf[2] = {ch, 0};
        fixed = mapRegName(std::string_view(buf, 1), op.loc);
      } else if (ch == 'r' || ch == 'g') {
        hasReg = true;
      } else if (ch == 'q') {
        hasQ = true;
        hasReg = true;
      } else if (ch == 'x' || (isX86 && ch == 'v')) {
        hasXmm = true;
      } else if (ch == 'm') {
        hasMem = true;
      } else if (ch == 'i' || ch == 'n' || ch == 'I' || ch == 'N') {
        hasImm = true;
      }
    }
    op.isAddr &= !hasQ;
    if (hasXmm && T.softFloat)
      cError(op.loc, "a floating-point register without the unit");
    if (own && fixed == ~0u && (hasReg || hasXmm)) {
      fixed = mapRegName(S(own), op.loc);
      op.isXmm = hasXmm && (op.e->ty->plain()->isFloat() || vecElemOf(op.e->ty));
    }
    bool memory = fixed == ~0u && hasMem && !hasReg && !hasXmm;
    if (op.isOut && !(memory && isLval(op.e) && !op.e->cConst))
      modifiable(op.e);
    if (fixed != ~0u) {
      if (clobMask.has(fixed))
        cError(op.loc, "inline assembly operand conflicts with clobber");
      op.phys = fixed;
      if (op.isOut) {
        if (usedOut.has(fixed))
          cError(op.loc, "duplicate fixed output register in inline assembly");
        if (op.isRW && usedIn.has(fixed))
          cError(op.loc, "duplicate fixed input register in inline assembly");
        checkRegType(op.e->ty, op.isXmm, op.loc);
        usedOut.set(fixed);
        if (op.isRW)
          usedIn.set(fixed);
        if (op.earlyClob)
          earlyClobMask.set(fixed);
      } else {
        if (usedIn.has(fixed))
          cError(op.loc, "duplicate fixed input register in inline assembly");
        if (earlyClobMask.has(fixed))
          cError(op.loc, "fixed input register conflicts with early-clobber output");
        op.e = rv(op.e);
        checkRegType(op.e->ty, op.isXmm, op.loc);
        usedIn.set(fixed);
      }
    } else if (!op.isOut && hasImm && constantOf(op.e, op.immVal)) {
      op.isImm = true;
    } else if (memory) {
      if (!op.isOut && !isLval(op.e))
        cError(op.loc, "memory operand in inline assembly must be an lvalue");
      op.isMem = true;
    } else if (hasXmm && !hasReg) {
      if (!op.isOut)
        op.e = rv(op.e);
      checkRegType(op.e->ty, true, op.loc);
      op.isXmm = true;
      op.isQ = hasQ;
    } else if (hasQ) {
      if (!op.isOut)
        op.e = rv(op.e);
      checkRegType(op.e->ty, false, op.loc);
      op.isQ = true;
    } else if (hasReg) {
      if (!op.isOut)
        op.e = rv(op.e);
      checkRegType(op.e->ty, false, op.loc);
    } else {
      cError(op.loc, "unsupported inline assembly constraint '%.*s'", (int)op.constr.size(), op.constr.data());
    }
  }

  auto allocReg = [&](const Vec<u32>& pool, const RegSet& forbid, Loc rl) -> u32 {
    for (u32 r : pool)
      if (!forbid.has(r))
        return r;
    cError(rl, "no free register available for inline assembly operand");
    return 0;
  };

  auto poolOf = [&](const ParsedOp& op) -> const Vec<u32>& {
    if (dataAddr && (op.isMem || op.isAddr))
      return addrPool;
    return op.isXmm && !(isArm64 && op.isQ) ? xmmPool : op.isQ && qPool.n ? qPool
                                                                          : gpPool;
  };
  // Pass 2: assign registers to non-fixed outputs
  for (u32 idx = 0; idx < nOuts; idx++) {
    ParsedOp& op = ops[idx];
    if (op.phys != ~0u)
      continue;
    RegSet forbid = orSet(clobMask, usedOut);
    if (op.earlyClob || op.isRW || op.isMem || op.hasTie)
      forbid = orSet(forbid, usedIn);
    op.phys = allocReg(poolOf(op), forbid, op.loc);
    usedOut.set(op.phys);
    if (op.isRW || op.isMem || op.hasTie)
      usedIn.set(op.phys);
    if (op.earlyClob)
      earlyClobMask.set(op.phys);
  }

  // Pass 3a: assign tied inputs before free inputs so free inputs never collide with tied targets
  for (u32 idx = nOuts; idx < ops.n; idx++) {
    ParsedOp& op = ops[idx];
    if (op.tiedTo >= 0) {
      op.phys = ops[(u32)op.tiedTo].phys;
      usedIn.set(op.phys);
    }
  }

  // Pass 3b: assign registers to non-fixed, non-tied inputs
  for (u32 idx = nOuts; idx < ops.n; idx++) {
    ParsedOp& op = ops[idx];
    if (op.isImm || op.phys != ~0u)
      continue;
    RegSet forbid = orSet(orSet(clobMask, usedIn), earlyClobMask);
    op.phys = allocReg(poolOf(op), forbid, op.loc);
    usedIn.set(op.phys);
  }

  // a vector goes in from memory
  auto vecIn = [&](const ParsedOp& op, Sym cs) {
    Var* v = newVar(0, op.e->ty->plain(), op.loc);
    out->push(let(v, rv(op.e), op.loc));
    ins.push(AsmOp{cs, op.loc, addrOf(nameOf(v, op.loc), types.ptr(v->ty)), op.phys, true});
  };
  // Build AsmOp lists for lowering
  for (u32 idx = 0; idx < ops.n; idx++) {
    ParsedOp& op = ops[idx];
    if (op.isImm || isStack(op))
      continue;
    Sym cs = strtab.intern(op.constr);
    if (op.isOut) {
      if (op.isMem) {
        a->clobMem = true;
        ins.push(AsmOp{cs, op.loc, addrOf(op.e, types.ptr(types.tu8)), op.phys});
      } else {
        if (op.isRW)
          op.e = once(op.e, *out);
        const bool vec = vecElemOf(op.e->ty);
        outs.push(AsmOp{cs, op.loc, op.e, op.phys, vec});
        if (op.isRW && vec)
          vecIn(op, cs);
        else if (op.isRW)
          ins.push(AsmOp{cs, op.loc, rv(op.e), op.phys});
      }
    } else if (!op.isMem && vecElemOf(op.e->ty)) {
      vecIn(op, cs);
    } else {
      a->readMem |= op.isMem;
      Expr* ie = op.isMem ? addrOf(op.e, types.ptr(types.tu8)) : op.e;
      ins.push(AsmOp{cs, op.loc, ie, op.phys});
    }
  }

  // Assemble the template: GNU syntax (x86 in AT&T order); a literal register
  // is %%name in extended asm, %name in basic asm
  auto trim = [](std::string_view s) -> std::string_view {
    while (s.size() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n'))
      s.remove_prefix(1);
    while (s.size() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n'))
      s.remove_suffix(1);
    return s;
  };
  auto emitB = [&](u8 b) { code.push(AsmCode{nullptr, b, 1}); };
  auto emitN = [&](u64 v, u32 n) {
    for (u32 k = 0; k < n; k++)
      emitB((u8)(v >> (k * 8)));
  };
  auto emit32 = [&](u32 v) { emitN(v, 4); };
  auto bad = [&](const char* what, std::string_view s) {
    cError(l, "%s in inline assembly: '%.*s'", what, (int)s.size(), s.data());
  };
  // a number as GNU as reads it: 0x hex, 0b binary, a leading 0 octal, '-' negates
  auto number = [&](std::string_view s, i64& v) -> bool {
    bool neg = s.size() && s[0] == '-';
    if (neg)
      s.remove_prefix(1);
    u32 base = 10;
    if (s.size() > 2 && s[0] == '0' && (s[1] | 32) == 'x')
      base = 16, s.remove_prefix(2);
    else if (s.size() > 2 && s[0] == '0' && (s[1] | 32) == 'b')
      base = 2, s.remove_prefix(2);
    else if (s.size() > 1 && s[0] == '0')
      base = 8, s.remove_prefix(1);
    u64 u = 0;
    for (char ch : s) {
      u32 d = ch >= '0' && ch <= '9' ? (u32)(ch - '0') : (ch | 32) >= 'a' && (ch | 32) <= 'f' ? (u32)((ch | 32) - 'a' + 10)
                                                                                              : 99;
      if (d >= base || u > (~0ull - d) / base)
        return false;
      u = u * base + d;
    }
    v = (i64)(neg ? 0 - u : u);
    return s.size() > 0;
  };
  // an operand reference after '%': an optional modifier letter, then N or [name]
  auto opRef = [&](std::string_view s, char& mod) -> const ParsedOp& {
    std::string_view t = s;
    mod = 0;
    if (t.size() > 1 && (t[0] | 32) >= 'a' && (t[0] | 32) <= 'z' && (t[1] == '[' || (t[1] >= '0' && t[1] <= '9')))
      mod = t[0], t.remove_prefix(1);
    u32 oi = ~0u;
    if (t.size() > 2 && t[0] == '[' && t.back() == ']') {
      Sym nm = strtab.intern(t.substr(1, t.size() - 2));
      for (u32 j = 0; j < ops.n; j++)
        if (ops[j].symName == nm)
          oi = j;
    } else if (t.size() && t.size() < 4 && t.find_first_not_of("0123456789") == std::string_view::npos) {
      oi = 0;
      for (char ch : t)
        oi = oi * 10 + (u32)(ch - '0');
    }
    if (oi >= ops.n)
      bad("invalid operand reference", s);
    if (ops[oi].flag < countof(conds))
      bad("a condition code cannot appear as an operand", s);
    return ops[oi];
  };
  std::string_view pct = basic ? "%" : "%%";
  bool lock = false;  // x86: the line's instruction has the lock prefix

  using XOp = X86Op;
  auto x86Reg = [&](std::string_view n, XOp& r) -> bool {
    static const char* const r16[] = {"ax", "cx", "dx", "bx", "sp", "bp", "si", "di"};
    static const char* const r8[] = {"al", "cl", "dl", "bl", "ah", "ch", "dh", "bh", "spl", "bpl", "sil", "dil"};
    r.k = XOp::Reg;
    for (u32 i = 0; i < countof(r8); i++)
      if (n == r8[i]) {
        r.reg = i < 8 ? i : i - 4, r.width = 1, r.hi8 = i >= 4 && i < 8, r.rex8 = i >= 8;
        return isX64 || !r.rex8;
      }
    for (u32 i = 0; i < countof(r16); i++) {
      std::string_view s = r16[i];
      r.reg = i;
      if (n == s)
        return r.width = 2, true;
      if (n.size() == 3 && n.substr(1) == s && (n[0] == 'e' || (n[0] == 'r' && isX64)))
        return r.width = n[0] == 'e' ? 4 : 8, true;
    }
    i64 v;
    for (u32 w : {8, 16, 32}) {
      const std::string_view kind = w == 8 ? "mm" : w == 16 ? "xmm"
                                                            : "ymm";
      if (n.size() <= kind.size() || n.substr(0, kind.size()) != kind)
        continue;
      n.remove_prefix(kind.size());
      r.k = XOp::Vec, r.width = w;
      return (n[0] != '0' || n.size() == 1) && number(n, v) && v >= 0 && v < (isX64 && w > 8 ? 16 : 8) && (r.reg = (u32)v, true);
    }
    if (!isX64 || n.size() < 2 || n[0] != 'r')
      return false;
    n.remove_prefix(1);
    r.width = n.back() == 'd' ? 4 : n.back() == 'w' ? 2
                                : n.back() == 'b'   ? 1
                                                    : 8;
    if (r.width != 8)
      n.remove_suffix(1);
    r.rex8 = r.width == 1;
    return n.size() && n[0] != '0' && number(n, v) && v >= 8 && v < 16 && (r.reg = (u32)v, true);
  };
  // a register: %%name, or an operand reference (also an immediate or memory operand)
  auto xRegOp = [&](std::string_view s, XOp& r) -> bool {
    if (s.substr(0, pct.size()) == pct) {
      if (!x86Reg(s.substr(pct.size()), r))
        bad("unknown register", s);
      return true;
    }
    if (basic || s.size() < 2 || s[0] != '%')
      return false;
    char mod;
    const ParsedOp& p = opRef(s.substr(1), mod);
    // of GCC's manual, x86 operand modifiers: n, c, P and a name a constant
    // without '$', a the memory at an address, H 8 bytes behind the memory
    if (mod && std::string_view(p.isImm ? "bwkqncPa" : p.isXmm ? "xt"
                                                   : p.isMem   ? "bhwkqxtH"
                                                               : "bhwkqa")
                       .find(mod) == std::string_view::npos)
      bad("unsupported operand modifier", s);
    if (p.isImm) {
      r.k = mod == 'n' || mod == 'c' || mod == 'P' || mod == 'a' ? XOp::Mem : XOp::Imm;
      r.imm = mod == 'n' ? (i64)(0 - (u64)p.immVal) : p.immVal;
      return true;
    }
    if (p.isXmm) {
      r.k = XOp::Vec, r.reg = p.phys - T.regByName("xmm0");
      r.width = mod == 't' || (mod != 'x' && p.e->ty->size() > 16) ? 32 : 16;
      return true;
    }
    if (p.phys >= (isX64 ? 16u : 8u))
      bad("not a general register operand", s);
    if (p.isMem || mod == 'a') {
      r.k = XOp::Mem, r.base = (i32)p.phys, r.aw = isX64 ? 8 : 4;
      r.imm = mod == 'H' ? 8 : 0;
      return true;
    }
    r.k = XOp::Reg, r.reg = p.phys;
    r.width = mod == 'b' || mod == 'h' ? 1 : mod == 'w' ? 2
                                         : mod == 'k'   ? 4
                                         : mod == 'q'   ? 8
                                                        : (u32)p.e->ty->size();
    r.hi8 = mod == 'h';
    if (r.hi8 && r.reg >= 4)
      bad("no high byte register for", s);
    r.hi8 ? r.reg += 4 : 0;
    r.rex8 = r.width == 1 && !r.hi8 && r.reg >= 4;
    if ((r.width != 1 && r.width != 2 && r.width != 4 && r.width != 8) || (r.width == 8 && !isX64) || (r.rex8 && !isX64))
      bad("no register of the operand's size for", s);
    return true;
  };
  auto xOp = [&](std::string_view t) -> XOp {
    XOp r;
    // a number, or a constant operand
    auto constant = [&](std::string_view s, i64& v) {
      XOp x;
      if (number(s, v))
        return true;
      if (s.empty() || s[0] != '%' || !xRegOp(s, x) || !(x.k == XOp::Imm || (x.k == XOp::Mem && x.base < 0)))
        return false;
      v = x.imm;
      return true;
    };
    if (t.size() > 1 && t[0] == '$') {
      t.remove_prefix(1);
      if (constant(t, r.imm))
        return r.k = XOp::Imm, r;
      bad("invalid immediate", t);
    }
    size_t lp = t.find('(');
    if (lp != std::string_view::npos && t.back() == ')') {
      std::string_view d = trim(t.substr(0, lp)), in = t.substr(lp + 1, t.size() - lp - 2);
      if (d.size() && !constant(d, r.imm))
        bad("invalid displacement", t);
      Vec<std::string_view> part;
      for (size_t c; (c = in.find(',')) != std::string_view::npos; in.remove_prefix(c + 1))
        part.push(trim(in.substr(0, c)));
      part.push(trim(in));
      i64 sc = 1;
      if (part.n > 3 || (part.n == 3 && (!number(part[2], sc) || (sc != 1 && sc != 2 && sc != 4 && sc != 8))))
        bad("invalid memory operand", t);
      r.scale = (u32)sc;
      if (isX64 ? r.imm != (i32)r.imm : r.imm < INT32_MIN || r.imm > (i64)UINT32_MAX)
        bad("displacement out of range", t);
      for (u32 j = 0; j < part.n && j < 2; j++) {
        XOp g;
        if (part[j].empty() && j == 0 && part.n > 1)
          continue;
        if (!xRegOp(part[j], g) || g.k != XOp::Reg || g.hi8 || g.width < 4 || (r.aw && r.aw != g.width))
          bad("invalid address register", t);
        r.aw = g.width;
        (j ? r.index : r.base) = (i32)g.reg;
      }
      r.k = XOp::Mem;
      return r;
    }
    if (xRegOp(t, r))
      return r;
    if (number(t, r.imm) && (isX64 ? r.imm == (i32)r.imm : r.imm >= INT32_MIN && r.imm <= (i64)UINT32_MAX))
      return r.k = XOp::Mem, r;
    bad("unsupported operand", t);
    return r;
  };
  // [67] [66] [legacy prefix] [REX] opcode (plus m's register number when plus)
  // and the ModRM byte of m with the reg field from ro or ext, then the immediate;
  // vex >= 0: VEX in place of the prefixes, with that source and 16 for ymm
  auto xEnc = [&](u32 w, u8 legacy, u32 opc, const XOp* ro, u32 ext, const XOp& m, bool plus, i64 imm, u32 nimm, i32 vex = -1) {
    u32 rr = ro ? ro->reg : ext, b = m.k == XOp::Reg ? m.reg : m.base < 0 ? 0
                                                                          : (u32)m.base,
        x = m.index < 0 ? 0 : (u32)m.index;
    u8 rex = (u8)((w == 8 ? 8 : 0) | (rr >> 3 & 1) << 2 | (x >> 3 & 1) << 1 | (b >> 3 & 1));
    bool force = (ro && ro->rex8) || (m.k == XOp::Reg && m.rex8), hi = (ro && ro->hi8) || (m.k == XOp::Reg && m.hi8);
    if ((rex || force) && hi)
      bad("a high byte register in an instruction with REX", tmpl);
    if (m.k == XOp::Mem && isX64 && m.aw == 4)
      emitB(0x67);
    if (vex >= 0) {
      const u32 map = opc < 0x10000 ? 1 : opc < 0x0F3A00 ? 2
                                                         : 3,
                pp = legacy == 0x66 ? 1 : legacy ? 0xF5 - legacy
                                                 : 0;
      const u8 rest = (u8)((~vex & 15) << 3 | (vex & 16) >> 2 | pp);
      if (map == 1 && !(rex & 11)) {
        emitB(0xC5);
        emitB((u8)((~rex & 4) << 5 | rest));
      } else {
        emitB(0xC4);
        emitB((u8)((~rex & 7) << 5 | map));
        emitB((u8)((rex & 8) << 4 | rest));
      }
      opc &= 0xFF;
      rex = 0;
    }
    if (w == 2)
      emitB(0x66);
    if (lock)
      emitB(0xF0);
    if (legacy && vex < 0)
      emitB(legacy);
    if (rex || force)
      emitB(0x40 | rex);
    for (u32 s = opc > 0xFFFF ? 16 : opc > 0xFF ? 8
                                                : 0;
         ; s -= 8) {
      emitB((u8)((opc >> s) + (plus && !s ? b & 7 : 0)));
      if (!s)
        break;
    }
    if (m.k == XOp::Reg && !plus)
      emitB((u8)(0xC0 | (rr & 7) << 3 | (b & 7)));
    else if (m.k == XOp::Mem) {
      i64 d = isX64 ? m.imm : (i64)(i32)m.imm;
      u32 ss = m.scale == 1 ? 0 : m.scale == 2 ? 1
                              : m.scale == 4   ? 2
                                               : 3;
      if (m.index >= 0 && x == 4)
        bad("an invalid index register", tmpl);
      if (m.base < 0 && m.index < 0 && !isX64) {
        emitB((u8)((rr & 7) << 3 | 5));
        emitN((u64)d, 4);
      } else if (m.base < 0) {
        emitB((u8)((rr & 7) << 3 | 4));
        emitB((u8)(ss << 6 | (m.index < 0 ? 4 : x & 7) << 3 | 5));
        emitN((u64)d, 4);
      } else {
        u32 mod = d == 0 && (b & 7) != 5 ? 0 : d >= -128 && d <= 127 ? 1
                                                                     : 2;
        bool sib = m.index >= 0 || (b & 7) == 4;
        emitB((u8)(mod << 6 | (rr & 7) << 3 | (sib ? 4 : b & 7)));
        if (sib)
          emitB((u8)(ss << 6 | (m.index < 0 ? 4 : x & 7) << 3 | (b & 7)));
        emitN((u64)d, mod == 1 ? 1 : mod == 2 ? 4
                                              : 0);
      }
    }
    emitN((u64)imm, nimm);
  };
  // an immediate of an operation of w bytes (8: sign-extended from 32 bits)
  auto fits = [](i64 v, u32 w) { return w == 8 ? v == (i32)v : w == 4 ? v >= INT32_MIN && v <= (i64)UINT32_MAX
                                                                      : v >= -(1ll << (w * 8 - 1)) && v < (1ll << w * 8); };
  auto sext = [](i64 v, u32 w) { return w == 8 ? v : (i64)((u64)v << (64 - 8 * w)) >> (64 - 8 * w); };

  // labels of the template, and the jumps to them, filled in at the end
  struct Label {
    std::string_view name;
    u32 at;
  };
  struct Jump {
    std::string_view to;
    u32 at;
    AsmField f;
    u32 seen;  // the labels before it
    std::string_view line;
  };
  Vec<Label> locals;
  Vec<Jump> fixups;
  auto isName = [](std::string_view s) {
    for (char c : s)
      if (!((c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'z') || c == '_' || c == '.' || c == '$'))
        return false;
    return s.size() > 0;
  };
  // the asm goto label k as a name no template has
  auto targetName = [&](u32 k) { return std::string_view(S(strtab.internf(" %u", k))); };
  // the jump just emitted goes to s: a name, 1f, 1b or %l[name], %lN
  auto jumpTo = [&](std::string_view s, AsmField f, u32 bytes) {
    if (!basic && s.substr(0, 2) == "%l") {
      std::string_view t = s.substr(2);
      u32 first = ops.n;
      for (const ParsedOp& p : ops)
        first += p.isRW;
      u32 to = targets.n;
      i64 v;
      for (u32 j = 0; j < targets.n; j++)
        if (t.size() > 2 && t[0] == '[' ? t.substr(1, t.size() - 2) == S(targets[j].name) : number(t, v) && v == first + j)
          to = j;
      if (to == targets.n)
        bad("no such label", s);
      targets[to].used = true;
      s = targetName(to);
    } else if (!isName(s))
      bad("unsupported jump target", s);
    fixups.push(Jump{s, code.n - bytes, f, locals.n, s[0] == ' ' ? tmpl : s});
  };

  // what the encoders of the other files see
  auto refAt = [&](std::string_view s, AsmRef& r) -> bool {
    if (basic || s.size() < 2 || s[0] != '%' || s[1] == '%')
      return false;
    size_t i = 1 + ((s[1] | 32) >= 'a' && (s[1] | 32) <= 'z');
    if (i >= s.size() || (s[i] == '[' ? s.find(']') != s.size() - 1 : s.substr(i).find_first_not_of("0123456789") != std::string_view::npos))
      return false;
    const ParsedOp& p = opRef(s.substr(1), r.mod);
    r.k = p.isImm ? AsmRef::Imm : p.isMem ? AsmRef::Mem
                                          : AsmRef::Reg;
    r.phys = p.phys, r.imm = p.immVal;
    // %cN and %nN: a constant as it is and negated; %yN: memory as two
    // registers; those of a mnemonic (%U, %X, %I) its encoder reads
    if (r.mod == 'n' && p.isImm)
      r.imm = (i64)(0 - (u64)r.imm);
    else if (r.mod && !isArm64 && !(p.isImm && r.mod == 'c') && !(isM68k && r.mod == 'b') && !(isBfin && (r.mod == 'h' || r.mod == 'd')) && !(isRiscv && r.mod == 'z') && !(isPpc && (r.mod == 'U' || r.mod == 'X' || r.mod == 'I' || (r.mod == 'y' && p.isMem))))
      bad("unsupported operand modifier", s);
    return true;
  };
  auto emitT = [&](u32 v, u32 n) {
    u8 b[4];
    setN(b, v, n, T.bigEndian);
    for (u32 k = 0; k < n; k++)
      emitB(b[k]);
  };
  auto& numberFn = number;
  auto& badFn = bad;
  struct Text final : AsmText {
    decltype(refAt)& refOf;
    decltype(emitT)& emitOf;
    decltype(numberFn) numberOf;
    decltype(jumpTo)& jumpOf;
    decltype(badFn) badOf;
    Text(const ::Target& t, bool b, bool f, decltype(refAt)& r, decltype(emitT)& e, decltype(numberFn) n, decltype(jumpTo)& j, decltype(badFn) w)
        : AsmText(t, b, f), refOf(r), emitOf(e), numberOf(n), jumpOf(j), badOf(w) {}
    void emit(u32 v, u32 n) override { emitOf(v, n); }
    bool ref(std::string_view s, AsmRef& r) override { return refOf(s, r); }
    bool number(std::string_view s, i64& v) override { return numberOf(s, v); }
    void jump(std::string_view to, AsmField f, u32 n) override { jumpOf(to, f, n); }
    void bad(const char* what, std::string_view s) override { badOf(what, s); }
  } text(T, basic, out != nullptr, refAt, emitT, number, jumpTo, bad);

  // at file scope: the names of .globl
  Vec<Sym> globls;
  Vec<Label> dataLabels;
  Vec<u8> data;
  bool rodata = false;
  Vec<bool> sections;
  auto symbolName = [&](std::string_view s) -> Sym {
    if (std::string_view pre = T.symPrefix; pre.size() && s.substr(0, pre.size()) == pre)
      s.remove_prefix(pre.size());
    return strtab.intern(s);
  };

  u32 nInsts = 0;
  size_t pos = 0;
  while (pos < tmpl.size()) {
    size_t end = pos;
    while (end < tmpl.size() && tmpl[end] != '\n' && tmpl[end] != ';')
      end++;
    std::string_view line = tmpl.substr(pos, end - pos);
    pos = end < tmpl.size() ? end + 1 : end;
    // Strip line comments (//, | on m68k, and # where it is not an immediate prefix)
    if (auto c = line.find("//"); c != std::string_view::npos)
      line = line.substr(0, c);
    if (!isArm64)
      if (auto c = line.find(isM68k ? '|' : '#'); c != std::string_view::npos)
        line = line.substr(0, c);
    line = trim(line);
    for (size_t c; (c = line.find(':')) != std::string_view::npos && isName(line.substr(0, c)); line = trim(line.substr(c + 1)))
      (rodata ? dataLabels : locals).push(Label{line.substr(0, c), rodata ? data.n : code.n});
    lock = isX86 && line.substr(0, 4) == "lock" && (line.size() == 4 || line[4] == ' ' || line[4] == '\t');
    if (isX86 && line.size() > 4 && line.substr(0, 3) == "rep" && (line[3] == ' ' || line[3] == '\t')) {
      line = trim(line.substr(4));
      auto op = line.substr(0, line.size() - 1);
      if (op != "movs" && op != "stos" && op != "lods" && op != "outs" && op != "ins")
        bad("invalid repeat prefix", line);
      emitB(0xf3);
    }
    if (lock)
      line = trim(line.substr(4));
    if (lock && line.empty())
      emitB(0xF0);
    // alignment of the code around: only its speed
    if (line.empty() || line.substr(0, 8) == ".p2align" || line.substr(0, 7) == ".balign")
      continue;
    nInsts++;

    size_t sp = 0;
    while (sp < line.size() && line[sp] != ' ' && line[sp] != '\t')
      sp++;
    std::string_view mn = line.substr(0, sp);
    std::string_view rest = trim(line.substr(sp));
    Vec<std::string_view> argStrs;
    for (size_t i = 0, depth = 0, from = 0; i <= rest.size() && rest.size(); i++)
      if (i == rest.size() || (rest[i] == ',' && !depth)) {
        argStrs.push(trim(rest.substr(from, i - from)));
        from = i + 1;
      } else if (rest[i] == '(' || rest[i] == '[' || rest[i] == '{')
        depth++;
      else if ((rest[i] == ')' || rest[i] == ']' || rest[i] == '}') && depth)
        depth--;
    u32 na = argStrs.n;

    static const struct {
      const char* mn;
      u8 n;  // 0: the target's word
    } datas[] = {{".byte", 1}, {".2byte", 2}, {".short", 2}, {".hword", 2}, {".4byte", 4}, {".long", 4}, {".int", 4}, {".inst", 4}, {".word", 0}, {".8byte", 8}, {".quad", 8}};
    bool dataLine = false;
    for (const auto& d : datas)
      if (mn == d.mn && na) {
        u32 n = d.n ? d.n : isX86 || isPpc || isM68k ? 2
                                                     : 4;
        for (std::string_view s : argStrs) {
          u8 b[8];
          setN(b, (u64)text.constant(s), n, T.bigEndian);
          for (u32 j = 0; j < n; j++)
            if (rodata)
              data.push(b[j]);
            else
              emitB(b[j]);
        }
        dataLine = true;
      }
    if (dataLine)
      continue;
    if (!out) {
      if ((mn == ".globl" || mn == ".global") && na) {
        for (std::string_view s : argStrs)
          globls.push(symbolName(s));
        continue;
      }
      // debuggers' scripts, which no code needs
      if (mn == ".pushsection" && na && argStrs[0].find(".debug_gdb_scripts") != std::string_view::npos) {
        const size_t end = tmpl.find(".popsection", pos);
        if (end == std::string_view::npos)
          bad("'.pushsection' without '.popsection'", line);
        pos = std::min(tmpl.find_first_of(";\n", end), tmpl.size());
        continue;
      }
      if ((mn == ".pushsection" || mn == ".section") && na && (argStrs[0] == ".text" || argStrs[0] == ".rodata")) {
        if (mn == ".pushsection")
          sections.push(rodata);
        rodata = argStrs[0] == ".rodata";
        continue;
      }
      if (mn == ".popsection") {
        if (!sections.n)
          bad("'.popsection' without '.pushsection'", line);
        rodata = sections.back();
        sections.pop();
        continue;
      }
      if (mn == ".text") {
        rodata = false;
        continue;
      }
      if (mn == ".incbin" && na == 1 && rest.size() > 2 && rest.front() == '"' && rest.back() == '"') {
        u32 len;
        char* buf = readFile(S(strtab.intern(rest.substr(1, rest.size() - 2))), len);
        for (u32 j = 0; j < len; j++)
          if (rodata)
            data.push((u8)buf[j]);
          else
            emitB((u8)buf[j]);
        free(buf);
        continue;
      }
      if (rodata)
        bad("unsupported directive in .rodata", line);
      if (mn == ".type" || mn == ".size" || mn == ".align" || mn == ".cfi_startproc" || mn == ".cfi_endproc")
        continue;
    }

    if (!isX86) {
      text.line = line, text.mn = mn;
      text.args = std::move(argStrs);
      if (!(isArm64 ? asmA64(text) : isPpc ? asmPpc(text)
                                 : isBfin  ? asmBfin(text)
                                 : isM68k  ? asmM68k(text)
                                           : isRiscv && asmRiscv(text)))
        bad("unsupported instruction", line);
      continue;
    }
    if (isX86) {
      // instructions without operands: the opcode bytes and the modes that have them
      static const struct {
        const char* mn;
        u32 opc;
        u8 n, mode;  // mode: 0 both, 1 only 64-bit, 2 only 32-bit
      } plain[] = {{"nop", 0x90, 1, 0}, {"pause", 0xF390, 2, 0}, {"mfence", 0x0FAEF0, 3, 0}, {"lfence", 0x0FAEE8, 3, 0}, {"sfence", 0x0FAEF8, 3, 0}, {"cpuid", 0x0FA2, 2, 0}, {"rdtsc", 0x0F31, 2, 0}, {"rdtscp", 0x0F01F9, 3, 0}, {"xgetbv", 0x0F01D0, 3, 0}, {"syscall", 0x0F05, 2, 0}, {"ud2", 0x0F0B, 2, 0}, {"ret", 0xC3, 1, 0}, {"retq", 0xC3, 1, 1}, {"retl", 0xC3, 1, 2}, {"hlt", 0xF4, 1, 0}, {"pushf", 0x9C, 1, 0}, {"pushfq", 0x9C, 1, 1}, {"pushfl", 0x9C, 1, 2}, {"popf", 0x9D, 1, 0}, {"popfq", 0x9D, 1, 1}, {"popfl", 0x9D, 1, 2}, {"cli", 0xFA, 1, 0}, {"sti", 0xFB, 1, 0}, {"cld", 0xFC, 1, 0}, {"std", 0xFD, 1, 0}, {"clc", 0xF8, 1, 0}, {"stc", 0xF9, 1, 0}, {"cmc", 0xF5, 1, 0}, {"int3", 0xCC, 1, 0}, {"leave", 0xC9, 1, 0}, {"cltd", 0x99, 1, 0}, {"cwtl", 0x98, 1, 0}, {"cltq", 0x4898, 2, 1}, {"cqto", 0x4899, 2, 1}, {"emms", 0x0F77, 2, 0}, {"vzeroupper", 0xC5F877, 3, 0}, {"vzeroall", 0xC5FC77, 3, 0}, {"rep", 0xF3, 1, 0}, {"insb", 0x6C, 1, 0}, {"insw", 0x666D, 2, 0}, {"insl", 0x6D, 1, 0}, {"outsb", 0x6E, 1, 0}, {"outsw", 0x666F, 2, 0}, {"outsl", 0x6F, 1, 0}, {"movsb", 0xa4, 1, 0}, {"movsw", 0x66a5, 2, 0}, {"movsl", 0xa5, 1, 0}, {"movsq", 0x48a5, 2, 1}, {"stosb", 0xaa, 1, 0}, {"stosw", 0x66ab, 2, 0}, {"stosl", 0xab, 1, 0}, {"stosq", 0x48ab, 2, 1}, {"lodsb", 0xac, 1, 0}, {"lodsw", 0x66ad, 2, 0}, {"lodsl", 0xad, 1, 0}, {"lodsq", 0x48ad, 2, 1}, {"rdmsr", 0x0f32, 2, 0}, {"wrmsr", 0x0f30, 2, 0}, {"wbinvd", 0x0f09, 2, 0}, {"clts", 0x0f06, 2, 0}, {"xsetbv", 0x0f01d1, 3, 0}, {"fninit", 0xdbe3, 2, 0}, {"swapgs", 0x0f01f8, 3, 1}, {"monitor", 0x0f01c8, 3, 0}, {"mwait", 0x0f01c9, 3, 0}, {"vmxoff", 0x0f01c4, 3, 0}, {"stgi", 0x0f01dc, 3, 0}, {"clgi", 0x0f01dd, 3, 0}};
      bool done = false;
      for (const auto& p : plain)
        if (mn == p.mn && !na && !lock && p.mode != (isX64 ? 2 : 1)) {
          for (u32 s = p.n * 8; s; s -= 8)
            emitB((u8)(p.opc >> (s - 8)));
          push |= p.opc == 0x9C;
          done = true;
        }
      if (done)
        continue;
      if (!lock && na == 1) {
        if (mn == "int") {
          XOp op = xOp(argStrs[0]);
          if (op.k != XOp::Imm || op.imm < 0 || op.imm > 255)
            bad("expected an interrupt vector", line);
          emitB(0xcd);
          emitB((u8)op.imm);
          continue;
        }
        if (mn == "rdrand" || mn == "rdseed" || mn == "ltr" || mn == "str" || mn == "lldt" || mn == "sldt") {
          XOp op = xOp(argStrs[0]);
          bool rand = mn == "rdrand" || mn == "rdseed";
          if (op.k != XOp::Reg || op.width < 2 || (!rand && op.width != 2))
            bad("unsupported operands", line);
          u32 ext = rand ? (mn == "rdrand" ? 6 : 7) : mn == "ltr" ? 3
                                                  : mn == "lldt"  ? 2
                                                  : mn == "str"   ? 1
                                                                  : 0;
          xEnc(rand ? op.width : ext < 2 ? 2
                                         : 4,
               0, rand ? 0x0fc7 : 0x0f00, nullptr, ext, op, false, 0, 0);
          continue;
        }
        if (isX64 && (mn == "rdfsbase" || mn == "rdgsbase" || mn == "wrfsbase" || mn == "wrgsbase")) {
          XOp op = xOp(argStrs[0]);
          if (op.k != XOp::Reg || op.width < 4)
            bad("unsupported operands", line);
          xEnc(op.width, 0xf3, 0x0fae, nullptr, (mn[0] == 'w' ? 2 : 0) + (mn[2] == 'g'), op, false, 0, 0);
          continue;
        }
        if (mn == "vmload" || mn == "vmsave" || mn == "vmrun") {
          XOp op = xOp(argStrs[0]);
          if (op.k != XOp::Reg || op.reg != 0 || op.width != (isX64 ? 8 : 4))
            bad("unsupported operands", line);
          emitB(0x0f);
          emitB(1);
          emitB(mn == "vmload" ? 0xda : mn == "vmsave" ? 0xdb
                                                       : 0xd8);
          continue;
        }
        if ((mn == "call" || mn == "callq" || mn == "jmp" || mn == "jmpq") && argStrs[0].size() > 1 && argStrs[0][0] == '*') {
          XOp op = xOp(argStrs[0].substr(1));
          if ((!isX64 && mn.back() == 'q') || (op.k != XOp::Mem && !(op.k == XOp::Reg && op.width == (isX64 ? 8 : 4))))
            bad("unsupported operands", line);
          xEnc(4, 0, 0xff, nullptr, mn[0] == 'j' ? 4 : 2, op, false, 0, 0);
          continue;
        }
      }
      if (!lock && na == 2 && (mn == "invept" || mn == "invvpid" || mn == "invpcid" || mn == "vmread" || mn == "vmwrite")) {
        bool inv = mn[0] == 'i', read = mn == "vmread";
        XOp field = xOp(argStrs[!read]), value = xOp(argStrs[read]);
        if (field.k != XOp::Reg || field.width != (isX64 ? 8 : 4) || !(value.k == XOp::Mem || (!inv && value.k == XOp::Reg && value.width == field.width)))
          bad("unsupported operands", line);
        u32 opcode = inv    ? (mn == "invept" ? 0x0f3880 : mn == "invvpid" ? 0x0f3881
                                                                           : 0x0f3882)
                     : read ? 0x0f78
                            : 0x0f79;
        xEnc(4, inv ? 0x66 : 0, opcode, &field, 0, value, false, 0, 0);
        continue;
      }
      if (!lock && na == 2 && (mn == "mov" || mn == "movq" || mn == "movl" || mn == "movw")) {
        for (u32 i = 0; i < 2; i++) {
          auto name = argStrs[i];
          if (name.substr(0, pct.size()) != pct)
            continue;
          name.remove_prefix(pct.size());
          if (name.size() == 3 && (name[0] == 'c' || name[0] == 'd') && name[1] == 'r' && name[2] >= '0' && name[2] <= '8') {
            XOp reg = xOp(argStrs[1 - i]);
            if (reg.k != XOp::Reg || reg.width != (isX64 ? 8 : 4) || (mn != "mov" && mn != (isX64 ? "movq" : "movl")) || (name[2] == '8' && (!isX64 || name[0] == 'd')))
              bad("unsupported operands", line);
            xEnc(4, 0, 0x0f20 + (name[0] == 'd') + 2 * i, nullptr, name[2] - '0', reg, false, 0, 0);
            done = true;
            break;
          }
          if (name.size() > 3 && (name.substr(0, 3) == "gs:" || name.substr(0, 3) == "fs:")) {
            emitB(name[0] == 'g' ? 0x65 : 0x64);
            argStrs[i] = name.substr(3);
            break;
          }
          static const char* const segments[] = {"es", "cs", "ss", "ds", "fs", "gs"};
          for (u32 k = 0; k < countof(segments); k++)
            if (name == segments[k]) {
              XOp reg = xOp(argStrs[1 - i]);
              if (reg.k != XOp::Reg || reg.width < 2 || (i && k == 1))
                bad("unsupported operands", line);
              xEnc(i ? 4 : reg.width, 0, i ? 0x8e : 0x8c, nullptr, k, reg, false, 0, 0);
              done = true;
            }
          if (done)
            break;
        }
        if (done)
          continue;
      }
      if (u32 cc = countof(conds); mn.substr(0, 3) == "set" && na == 1 && !lock && (cc = cond(mn.substr(3))) < countof(conds)) {
        XOp o = xOp(argStrs[0]);
        if (o.k == XOp::Mem || (o.k == XOp::Reg && o.width == 1)) {
          xEnc(1, 0, 0x0F90 + cc, nullptr, 0, o, false, 0, 0);
          continue;
        }
      }
      if (u32 cc = countof(conds); mn[0] == 'j' && na == 1 && !lock && (mn == "jmp" || (cc = cond(mn.substr(1))) < countof(conds))) {
        if (mn != "jmp")
          emitB(0x0F);
        emitB((u8)(mn == "jmp" ? 0xE9 : 0x80 + cc));
        emitN(0, 4);
        jumpTo(argStrs[0], X86_REL32, 4);
        continue;
      }
      // in and out: the port in %dx or an immediate, the value in the accumulator
      if (bool in = mn == "inb" || mn == "inw" || mn == "inl"; (in || mn == "outb" || mn == "outw" || mn == "outl") && na == 2 && !lock) {
        XOp port = xOp(argStrs[!in]), v = xOp(argStrs[in]);
        u32 w = mn.back() == 'b' ? 1 : mn.back() == 'w' ? 2
                                                        : 4;
        bool dx = port.k == XOp::Reg && port.reg == 2 && port.width == 2;
        if (v.k != XOp::Reg || v.reg || v.width != w || !(dx || (port.k == XOp::Imm && port.imm >= 0 && port.imm < 256)))
          bad("unsupported operands", line);
        if (w == 2)
          emitB(0x66);
        emitB((u8)((dx ? 0xEC : 0xE4) + (in ? 0 : 2) + (w > 1)));
        if (!dx)
          emitB((u8)port.imm);
        continue;
      }
      static const struct {
        const char* mn;
        u32 opc, ext;
        u8 prefix = 0, width = 4;
      } memOps[] = {{"prefetchnta", 0x0F18, 0}, {"prefetcht0", 0x0F18, 1}, {"prefetcht1", 0x0F18, 2}, {"prefetcht2", 0x0F18, 3}, {"prefetch", 0x0F0D, 0}, {"prefetchw", 0x0F0D, 1}, {"ldmxcsr", 0x0FAE, 2}, {"stmxcsr", 0x0FAE, 3}, {"clflush", 0x0FAE, 7}, {"fnstcw", 0xd9, 7}, {"fldcw", 0xd9, 5}, {"fnstsw", 0xdd, 7}, {"fnstenv", 0xd9, 6}, {"fldenv", 0xd9, 4}, {"lgdt", 0x0f01, 2}, {"lidt", 0x0f01, 3}, {"sgdt", 0x0f01, 0}, {"sidt", 0x0f01, 1}, {"invlpg", 0x0f01, 7}, {"vmxon", 0x0fc7, 6, 0xf3}, {"vmclear", 0x0fc7, 6, 0x66}, {"vmptrld", 0x0fc7, 6}, {"xsaveopt64", 0x0fae, 6, 0, 8}, {"xsave64", 0x0fae, 4, 0, 8}, {"xrstor64", 0x0fae, 5, 0, 8}, {"fxsave64", 0x0fae, 0, 0, 8}, {"fxrstor64", 0x0fae, 1, 0, 8}};
      for (const auto& p : memOps)
        if (mn == p.mn && na == 1 && !lock) {
          XOp o = xOp(argStrs[0]);
          if (o.k != XOp::Mem || (p.width == 8 && !isX64))
            bad("unsupported operands", line);
          xEnc(p.width, p.prefix, p.opc, nullptr, p.ext, o, false, 0, 0);
          done = true;
        }
      if (done)
        continue;
      if (mn.substr(0, 4) == "cmov" && na == 2 && !lock) {
        u32 cc = cond(mn.substr(4)), w = 0;
        if (cc == countof(conds)) {  // with a size suffix
          cc = cond(mn.substr(4, mn.size() - 5));
          w = mn.back() == 'w' ? 2 : mn.back() == 'l' ? 4
                                 : mn.back() == 'q'   ? 8
                                                      : 1;
        }
        XOp s = xOp(argStrs[0]), d = xOp(argStrs[1]);
        if (cc < countof(conds) && d.k == XOp::Reg && d.width > 1 && (!w || w == d.width) && (s.k == XOp::Mem || (s.k == XOp::Reg && s.width == d.width))) {
          xEnc(d.width, 0, 0x0F40 + cc, &d, 0, s, false, 0, 0);
          continue;
        }
      }
      // the operations with operands; ALU 0-7 and shifts 8-15 by their ModRM extension
      enum { ADD,
             OR,
             ADC,
             SBB,
             AND,
             SUB,
             XOR,
             CMP,
             ROL,
             ROR,
             RCL,
             RCR,
             SHL,
             SHR,
             SAL,
             SAR,
             TEST,
             NOT,
             NEG,
             MUL,
             IMUL,
             DIV,
             IDIV,
             INC,
             DEC,
             MOV,
             XCHG,
             LEA,
             BSF,
             BSR,
             POPCNT,
             LZCNT,
             TZCNT,
             BSWAP,
             PUSH,
             POP,
             XADD,
             CMPXCHG,
             MOVBE,
             CRC32,
             NOPS };
      static const char* const names[] = {"add", "or", "adc", "sbb", "and", "sub", "xor", "cmp", "rol", "ror", "rcl", "rcr", "shl", "shr", "sal", "sar", "test", "not", "neg", "mul", "imul", "div", "idiv", "inc", "dec", "mov", "xchg", "lea", "bsf", "bsr", "popcnt", "lzcnt", "tzcnt", "bswap", "push", "pop", "xadd", "cmpxchg", "movbe", "crc32"};
      static_assert(countof(names) == NOPS, "names of x86 operations");
      auto find = [&](std::string_view s) -> u32 {
        for (u32 i = 0; i < NOPS; i++)
          if (s == names[i])
            return i;
        return NOPS;
      };
      u32 op = find(mn), w = 0;
      if (op == NOPS && mn.size() > 1) {
        char c = mn.back();
        w = c == 'b' ? 1 : c == 'w'        ? 2
                       : c == 'l'          ? 4
                       : c == 'q' && isX64 ? 8
                                           : 0;
        op = w ? find(mn.substr(0, mn.size() - 1)) : (u32)NOPS;
      }
      Vec<XOp> a;
      SseCode sse;
      if ((op == NOPS && !asmSse(mn, a, isX64, sse)) || na > 5)
        bad("unsupported instruction", line);
      bool vector = op == NOPS;
      for (std::string_view s : argStrs) {
        a.push(xOp(s));
        vector |= a.back().k == XOp::Vec;
      }
      if (vector) {
        if (lock || asmSse(mn, a, isX64, sse) != SSE_FOUND)
          bad("unsupported operands", line);
        xEnc(sse.w, sse.legacy, sse.opc, &sse.reg, 0, sse.rm, false, sse.imm, sse.nimm, sse.vex);
        continue;
      }
      bool shift = op >= ROL && op <= SAR;
      // the operation's size from its suffix and register operands (not a shift count)
      for (u32 j = shift && na == 2 ? 1 : op == LEA ? 1
                                                    : 0;
           j < na; j++)
        if (a[j].k == XOp::Reg && !(op == IMUL && na == 3 && j == 0) && !(op == CRC32 && j)) {
          if (w && w != a[j].width)
            bad("operand size mismatch", line);
          w = a[j].width;
        }
      if (!w)
        w = (op == PUSH || op == POP) && isX64 ? 8 : 4;
      bool memDst = na && a[na - 1].k == XOp::Mem, lockable = (op < CMP || (op >= NOT && op <= NEG) || op == INC || op == DEC || op == XCHG || op == XADD || op == CMPXCHG);
      if (lock && (!lockable || !(memDst || (op == XCHG && na == 2 && a[0].k == XOp::Mem))))
        bad("lock on an instruction that cannot be locked", line);
      bool b8 = w == 1;
      if ((b8 && ((op >= LEA && op <= POP) || op == MOVBE || (op == IMUL && na > 1))) || (op == BSWAP && w == 2) || ((op == PUSH || op == POP) && w == (isX64 ? 4u : 8u)))
        bad("invalid operand size", line);
      push |= op == PUSH;
      u32 pw = (op == PUSH || op == POP) && w == 8 ? 4 : w;  // push and pop are 64-bit without REX.W
      auto isAcc = [](const XOp& o) { return o.k == XOp::Reg && o.reg == 0 && !o.hi8; };
      auto immOk = [&](const XOp& o, u32 bytes) {
        if (!fits(o.imm, bytes))
          bad("immediate out of range", line);
        return sext(o.imm, bytes);
      };
      u32 nimm = b8 ? 1 : w == 2 ? 2
                                 : 4;
      XOp none;
      const XOp *s0 = na ? &a[0] : &none, *s1 = na > 1 ? &a[1] : &none;
      bool rmDst = s1->k == XOp::Reg || s1->k == XOp::Mem;
      if (op <= CMP && na == 2 && s0->k == XOp::Imm && rmDst) {
        i64 v = immOk(*s0, w);
        if (!b8 && v >= -128 && v <= 127)
          xEnc(w, 0, 0x83, nullptr, op, *s1, false, v, 1);
        else if (isAcc(*s1))
          xEnc(w, 0, op * 8 + (b8 ? 4 : 5), nullptr, 0, none, false, v, nimm);
        else
          xEnc(w, 0, b8 ? 0x80 : 0x81, nullptr, op, *s1, false, v, nimm);
      } else if ((op <= CMP || op == MOV || op == TEST || op == XCHG) && na == 2 && s0->k == XOp::Reg && rmDst && !(op == XCHG && s1->k == XOp::Reg && !b8 && (isAcc(*s0) || isAcc(*s1)))) {
        u32 opc = op == MOV ? 0x88 : op == TEST ? 0x84
                                 : op == XCHG   ? 0x86
                                                : op * 8;
        if (op == MOV && !isX64 && isAcc(*s0) && s1->k == XOp::Mem && s1->base < 0 && s1->index < 0)
          xEnc(w, 0, b8 ? 0xA2 : 0xA3, nullptr, 0, none, false, s1->imm, 4);
        else
          xEnc(w, 0, opc + !b8, s0, 0, *s1, false, 0, 0);
      } else if ((op <= CMP || op == MOV || op == TEST || op == XCHG) && na == 2 && s0->k == XOp::Mem && s1->k == XOp::Reg) {
        u32 opc = op == MOV ? 0x8A : op == TEST ? 0x84
                                 : op == XCHG   ? 0x86
                                                : op * 8 + 2;
        if (op == MOV && !isX64 && isAcc(*s1) && s0->base < 0 && s0->index < 0)
          xEnc(w, 0, b8 ? 0xA0 : 0xA1, nullptr, 0, none, false, s0->imm, 4);
        else
          xEnc(w, 0, opc + !b8, s1, 0, *s0, false, 0, 0);
      } else if (op == XCHG && na == 2 && s0->k == XOp::Reg && s1->k == XOp::Reg) {
        const XOp& o = isAcc(*s0) ? *s1 : *s0;  // the short form with the accumulator
        if (isAcc(o) && w == 4 && isX64)
          xEnc(w, 0, 0x87, &o, 0, o, false, 0, 0);
        else
          xEnc(isAcc(o) && w == 8 ? 4 : w, 0, 0x90, nullptr, 0, o, true, 0, 0);
      } else if (op == MOV && na == 2 && s0->k == XOp::Imm && s1->k == XOp::Reg) {
        if (w == 8 && fits(s0->imm, 8))
          xEnc(w, 0, 0xC7, nullptr, 0, *s1, false, s0->imm, 4);
        else
          xEnc(w, 0, b8 ? 0xB0 : 0xB8, nullptr, 0, *s1, true, w == 8 ? s0->imm : immOk(*s0, w), w == 8 ? 8 : nimm);
      } else if (op == MOV && na == 2 && s0->k == XOp::Imm && s1->k == XOp::Mem) {
        xEnc(w, 0, b8 ? 0xC6 : 0xC7, nullptr, 0, *s1, false, immOk(*s0, w), nimm);
      } else if (op == TEST && na == 2 && s0->k == XOp::Imm && rmDst) {
        i64 v = immOk(*s0, w);
        if (isAcc(*s1))
          xEnc(w, 0, b8 ? 0xA8 : 0xA9, nullptr, 0, none, false, v, nimm);
        else
          xEnc(w, 0, b8 ? 0xF6 : 0xF7, nullptr, 0, *s1, false, v, nimm);
      } else if (shift && (na == 1 || na == 2) && (na == 1 ? s0 : s1)->k >= XOp::Reg && (na == 1 ? s0 : s1)->k <= XOp::Mem) {
        const XOp& d = na == 1 ? *s0 : *s1;
        u32 ext = op == SAL ? 4 : op - ROL;
        if (na == 1 || (s0->k == XOp::Imm && immOk(*s0, 1) == 1))
          xEnc(w, 0, b8 ? 0xD0 : 0xD1, nullptr, ext, d, false, 0, 0);
        else if (s0->k == XOp::Imm)
          xEnc(w, 0, b8 ? 0xC0 : 0xC1, nullptr, ext, d, false, s0->imm, 1);
        else if (s0->k == XOp::Reg && s0->reg == 1 && s0->width == 1 && !s0->hi8)
          xEnc(w, 0, b8 ? 0xD2 : 0xD3, nullptr, ext, d, false, 0, 0);
        else
          bad("invalid shift count", line);
      } else if (op >= NOT && op <= IDIV && na == 1 && (s0->k == XOp::Reg || s0->k == XOp::Mem)) {
        xEnc(w, 0, b8 ? 0xF6 : 0xF7, nullptr, op - TEST + 1, *s0, false, 0, 0);
      } else if (op == IMUL && na >= 2 && a[na - 1].k == XOp::Reg && (a[na - 2].k == XOp::Reg || a[na - 2].k == XOp::Mem) && (na == 2 || a[0].k == XOp::Imm)) {
        i64 v = na == 3 ? immOk(a[0], w) : 0;
        if (na == 2)
          xEnc(w, 0, 0x0FAF, &a[1], 0, a[0], false, 0, 0);
        else if (v >= -128 && v <= 127)
          xEnc(w, 0, 0x6B, &a[2], 0, a[1], false, v, 1);
        else
          xEnc(w, 0, 0x69, &a[2], 0, a[1], false, v, nimm);
      } else if ((op == INC || op == DEC) && na == 1 && (s0->k == XOp::Reg || s0->k == XOp::Mem)) {
        if (!isX64 && !b8 && s0->k == XOp::Reg)
          xEnc(w, 0, op == INC ? 0x40 : 0x48, nullptr, 0, *s0, true, 0, 0);
        else
          xEnc(w, 0, b8 ? 0xFE : 0xFF, nullptr, op - INC, *s0, false, 0, 0);
      } else if (op == LEA && na == 2 && s0->k == XOp::Mem && s1->k == XOp::Reg) {
        xEnc(w, 0, 0x8D, s1, 0, *s0, false, 0, 0);
      } else if (op >= BSF && op <= TZCNT && na == 2 && (s0->k == XOp::Reg || s0->k == XOp::Mem) && s1->k == XOp::Reg) {
        static const u32 opc[] = {0x0FBC, 0x0FBD, 0x0FB8, 0x0FBD, 0x0FBC};
        xEnc(w, op >= POPCNT ? 0xF3 : 0, opc[op - BSF], s1, 0, *s0, false, 0, 0);
      } else if (op == BSWAP && na == 1 && s0->k == XOp::Reg) {
        xEnc(w, 0, 0x0FC8, nullptr, 0, *s0, true, 0, 0);
      } else if ((op == PUSH || op == POP) && na == 1 && s0->k == XOp::Reg) {
        xEnc(pw, 0, op == PUSH ? 0x50 : 0x58, nullptr, 0, *s0, true, 0, 0);
      } else if ((op == PUSH || op == POP) && na == 1 && s0->k == XOp::Mem) {
        xEnc(pw, 0, op == PUSH ? 0xFF : 0x8F, nullptr, op == PUSH ? 6 : 0, *s0, false, 0, 0);
      } else if (op == PUSH && na == 1 && s0->k == XOp::Imm) {
        i64 v = immOk(*s0, w);
        if (v >= -128 && v <= 127)
          xEnc(pw, 0, 0x6A, nullptr, 0, none, false, v, 1);
        else
          xEnc(pw, 0, 0x68, nullptr, 0, none, false, v, w == 2 ? 2 : 4);
      } else if ((op == XADD || op == CMPXCHG) && na == 2 && s0->k == XOp::Reg && rmDst) {
        xEnc(w, 0, (op == XADD ? 0x0FC0 : 0x0FB0) + !b8, s0, 0, *s1, false, 0, 0);
      } else if (op == MOVBE && na == 2 && s0->k + s1->k == XOp::Reg + XOp::Mem) {
        const bool load = s0->k == XOp::Mem;
        xEnc(w, 0, load ? 0x0F38F0 : 0x0F38F1, load ? s1 : s0, 0, load ? *s0 : *s1, false, 0, 0);
      } else if (op == CRC32 && na == 2 && (s0->k == XOp::Reg || s0->k == XOp::Mem) && s1->k == XOp::Reg && (s1->width == (w == 8 ? 8 : 4) || (b8 && s1->width == 8))) {
        xEnc(b8 ? s1->width : w, 0xF2, 0x0F38F0 + !b8, s1, 0, *s0, false, 0, 0);
      } else
        bad("unsupported operands", line);
      continue;
    }
    bad("unsupported instruction", line);
  }

  // SETcc and MOVZX preserve flags, including for multiple flag outputs.
  for (const ParsedOp& op : ops)
    if (op.flag < countof(conds)) {
      XOp dst;
      dst.k = XOp::Reg;
      dst.reg = op.phys;
      dst.rex8 = op.phys >= 4;
      lock = false;
      xEnc(1, 0, 0x0f90 + op.flag, nullptr, 0, dst, false, 0, 0);
      if (op.e->ty->size() > 1)
        xEnc(4, 0, 0x0fb6, &dst, 0, dst, false, 0, 0);
    }

  // the labels jumped to set a number, 0 at the template's end, by which the
  // statements after the asm go on
  Var* sel = nullptr;
  Vec<u32> taken;
  for (u32 k = 0; k < targets.n; k++)
    if (targets[k].used)
      taken.push(k);
  if (taken.n >= 2048)  // what one instruction of each target loads
    cError(l, "too many labels in 'asm goto'");
  if (taken.n) {
    sel = newVar(strtab.intern("__asm_goto"), tint, l);
    out->push(let(sel, nullptr, l));
    u32 r = allocReg(gpPool, orSet(clobMask, usedOut), l);
    outs.push(AsmOp{0, l, nameOf(sel, l), r});
    for (u32 j = 0; j <= taken.n; j++) {
      if (j)
        locals.push(Label{targetName(taken[j - 1]), code.n});
      if (isX86) {
        if (r > 7)
          emitB(0x41);
        emitB((u8)(0xB8 | (r & 7)));
        emitN(j, 4);
      } else if (isPpc)
        emitT(0x38000000u | r << 21 | j, 4);  // li
      else if (isBfin)
        emitT(0xE120u | r, 2), emitT(j, 2);  // Rn = j (X)
      else if (isM68k)
        j < 128 ? emitT(0x7000u | r << 9 | j, 2) : (emitT(0x203Cu | r << 9, 2), emitT(j, 4));  // moveq, move.l
      else
        emit32(isArm64 ? 0x52800000u | j << 5 | r : j << 20 | r << 7 | 0x13);
      if (j == taken.n)
        break;
      if (isX86)
        emitB(0xE9), emitN(0, 4);
      else if (isPpc || isM68k)
        emitT(isPpc ? 0x48000000u : 0x60000000u, 4);  // b, bra.w
      else if (isBfin)
        emitT(0x2000, 2);  // JUMP.S
      else
        emit32(isArm64 ? 0x14000000u : 0x6Fu);
      jumpTo("..end", isX86 ? X86_REL32 : isArm64 ? A64_IMM26
                                      : isPpc     ? PPC_LI
                                      : isM68k    ? M68K_D16
                                      : isBfin    ? BFIN_J12
                                                  : RV_J,
             dataAddr ? 2 : 4);
    }
    locals.push(Label{"..end", code.n});
  }
  for (const Jump& j : fixups) {
    std::string_view s = j.to;
    bool digits = s.size() > 1 && s.substr(0, s.size() - 1).find_first_not_of("0123456789") == std::string_view::npos && (s.back() == 'f' || s.back() == 'b');
    u32 to = locals.n;
    if (digits && s.back() == 'b') {
      for (u32 k = 0; k < j.seen; k++)
        if (locals[k].name == s.substr(0, s.size() - 1))
          to = k;
    } else
      for (u32 k = locals.n; k-- > (digits ? j.seen : 0);)
        if (locals[k].name == (digits ? s.substr(0, s.size() - 1) : s))
          to = k;
    if (to == locals.n)
      bad("a jump to a label that is not in the template", j.line);
    i64 d = (i64)locals[to].at - j.at;
    if (j.f == M68K_D8)
      d -= 1;
    // the start and the end of a hardware loop lie ahead of the LSETUP
    if (j.f == BFIN_LOOPEND)
      d += 2;
    static const u8 bits[ASM_FIELDS] = {32, 28, 21, 16, 21, 21, 13, 26, 16, 16, 8, 13, 25, 11, 6, 12};
    const u32 align = j.f == X86_REL32 || j.f == A64_ADR ? 0 : j.f >= M68K_D16 || j.f == RV_J || j.f == RV_B ? 1
                                                                                                             : 3;
    // the byte form of 0 and -1 are the longer forms
    if (d < -(1ll << (bits[j.f] - 1)) || d >= 1ll << (bits[j.f] - 1) || (d & align) || (j.f == M68K_D8 && (d == 0 || d == -1)) || (j.f >= BFIN_LOOP && d < 4))
      bad("a jump out of range", j.line);
    u32 u = (u32)d, v = 0;
    switch (j.f) {
    case X86_REL32: v = u - 4; break;
    case A64_IMM26: v = u >> 2 & 0x3FFFFFF; break;
    case A64_IMM19: v = (u >> 2 & 0x7FFFF) << 5; break;
    case A64_IMM14: v = (u >> 2 & 0x3FFF) << 5; break;
    case A64_ADR: v = (u & 3) << 29 | (u >> 2 & 0x7FFFF) << 5; break;
    case RV_J: v = (u >> 20 & 1) << 31 | (u >> 1 & 0x3FF) << 21 | (u >> 11 & 1) << 20 | (u >> 12 & 0xFF) << 12; break;
    case RV_B: v = (u >> 12 & 1) << 31 | (u >> 5 & 0x3F) << 25 | (u >> 1 & 0xF) << 8 | (u >> 11 & 1) << 7; break;
    case PPC_LI: v = u & 0x3FFFFFC; break;
    case PPC_BD: v = u & 0xFFFC; break;
    case M68K_D16: v = u & 0xFFFF; break;
    case M68K_D8: v = u & 0xFF; break;
    case BFIN_J12: v = u >> 1 & 0xFFF; break;
    case BFIN_J24: v = (u >> 17 & 0xFF) | (u >> 1 & 0xFFFF) << 16; break;
    case BFIN_B10:
    case BFIN_LOOPEND: v = u >> 1 & 0x3FF; break;
    case BFIN_LOOP: v = u >> 1 & 0xF; break;
    case ASM_FIELDS: break;
    }
    const u32 n = j.f < M68K_D16 || j.f == BFIN_J24 ? 4 : j.f == M68K_D8 ? 1
                                                                         : 2;
    const bool big = T.bigEndian && (isPpc || isM68k);
    for (u32 k = 0; k < n; k++)
      code[j.at + k].val |= (u8)(v >> 8 * (big ? n - 1 - k : k));
  }
  if (!out) {
    if (sections.n)
      cError(l, "'.pushsection' without '.popsection'");
    if (data.n && (!dataLabels.n || dataLabels[0].at))
      cError(l, "expected a label before data in '.rodata'");
    for (u32 j = 0; j < dataLabels.n; j++) {
      const Label& d = dataLabels[j];
      u32 end = j + 1 < dataLabels.n ? dataLabels[j + 1].at : data.n;
      if (end == d.at)
        cError(l, "empty data in '.rodata'");
      Sym bytes = strtab.intern(std::string_view((const char*)data.p + d.at, end - d.at));
      AsmData a{symbolName(d.name), bytes, l, false};
      for (Sym g : globls)
        a.global |= g == a.name;
      asmData.push(a);
    }
    if (!code.n)
      return;
    Vec<u8> bytes;
    for (const AsmCode& c : code)
      bytes.push((u8)c.val);
    for (u32 k = 0; k < locals.n; k++) {
      std::string_view n = locals[k].name;
      if (n.substr(0, 2) == ".L" || (n[0] >= '0' && n[0] <= '9'))
        continue;
      AsmFunc f{symbolName(n), l, m.texts.n, locals[k].at, code.n, false};
      for (Sym g : globls)
        f.global |= g == f.name;
      if (asmFuncs.n && asmFuncs.back().text == f.text)
        asmFuncs.back().end = f.off;
      asmFuncs.push(f);
    }
    m.texts.push(std::move(bytes));
    return;
  }

  a->vol = vol || !nInsts || outs.n == 0 || isGoto;
  a->code = A.slice(code);
  a->outs = A.slice(outs);
  a->ins = A.slice(ins);
  a->clobs = A.slice(clobs);
  Stmt* s = mkS(SK::Asm, l);
  s->asm_ = a;
  out->push(s);
  for (u32 j = 0; j < taken.n; j++) {
    Stmt* go = mkS(SK::If, l);
    go->e = mk(EK::Binary, types.tbool, l);
    go->e->op = T_EQ;
    go->e->a = nameOf(sel, l);
    go->e->b = num(j + 1, tint, l);
    const Target& t = targets[taken[j]];
    go->then_ = jump(labelRef(t.name, t.loc).label, l);
    gotos.push(GotoAt{go->then_->then_, vmCur, l});
    out->push(go);
  }
}

// Bind file-scope assembly after all the declarations in its file.
void CParser::bindAsmFuncs() {
  for (const AsmData& a : asmData) {
    Extern* x = ext(a.name);
    if (isDefined(x) || x->fn)
      cError(a.loc, "redefinition of '%s'", S(a.name));
    if (x->var && x->var->ty->size() && x->var->ty->size() != strtab.len(a.bytes))
      cError(a.loc, "size of '%s' disagrees with assembly definition", S(a.name));
    Type* t = types.array(types.tu8, strtab.len(a.bytes));
    Var* v = x->var ? x->var : newVar(a.name, t, a.loc);
    v->ty = t;
    v->mut = false;
    v->global = true;
    v->pub = a.global;
    v->section = strtab.intern(".rodata");
    x->var = v;
    x->defined = true;
    Expr* e = mk(EK::Str, t, a.loc);
    e->sym = a.bytes;
    Vec<Expr*> bytes;
    bytes.push(e);
    Expr* init = mk(EK::ArrayLit, t, a.loc);
    init->args = A.slice(bytes);
    addGlobal(v, init);
  }
  asmData.clear();
  for (const AsmFunc& a : asmFuncs) {
    Extern* x = ext(a.name);
    if (!x->fn && cxx)
      x->fn = internalFns.find(a.name);
    if (isDefined(x) || (x->fn && x->fn->checked) || (x->var && x->var->ty->kind != Type::Array))
      cError(a.loc, "redefinition of '%s'", S(a.name));
    if (!x->fn) {
      x->fn = A.make<Func>();
      x->fn->name = a.name;
      Vec<Type*> none;
      none.push(tnoproto);
      x->fn->ty = types.fn(types.tvoid, none);
      x->fn->ret = types.tvoid;
    }
    Func* f = x->fn;
    // An instruction label can be declared as an array to name its address.
    if (x->var)
      x->var->asmLabel = f;
    f->loc = a.loc;
    f->pub = a.global;
    f->text = (i32)a.text;
    f->textOff = a.off;
    f->textSize = a.end - a.off;
    x->defined = true;
    addFunc(f);
  }
  asmFuncs.clear();
}

}  // namespace rivr_c
