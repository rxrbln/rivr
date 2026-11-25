// rivr - lowering of the core language AST to SSA IR
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// SSA is built directly (Braun et al., "Simple and Efficient Construction of
// Static Single Assignment Form"); address-taken variables and arrays live
// in stack slots.
#include "ast.h"
#include "ir.h"

static i64 extConst(i64 v, u32 bits, bool sign) {
  u32 sh = 64 - bits;
  return sign ? (i64)((u64)v << sh) >> sh : (i64)(((u64)v << sh) >> sh);
}

// 32-bit words fold with 32-bit semantics and stay sign extended
static bool foldBin32(Op op, i64 a, i64 b, i64& r) {
  u32 ua = (u32)a, ub = (u32)b;
  i32 sa = (i32)ua, sb = (i32)ub;
  u32 v;
  switch (op) {
  case Op::Add: v = ua + ub; break;
  case Op::Sub: v = ua - ub; break;
  case Op::Mul: v = ua * ub; break;
  case Op::DivS: if (!sb) return false; v = (sa == INT32_MIN && sb == -1) ? ua : (u32)(sa / sb); break;
  case Op::RemS: if (!sb) return false; v = (sa == INT32_MIN && sb == -1) ? 0 : (u32)(sa % sb); break;
  case Op::DivU: if (!ub) return false; v = ua / ub; break;
  case Op::RemU: if (!ub) return false; v = ua % ub; break;
  case Op::And: v = ua & ub; break;
  case Op::Or: v = ua | ub; break;
  case Op::Xor: v = ua ^ ub; break;
  case Op::Shl: v = ua << (ub & 31); break;
  case Op::ShrL: v = ua >> (ub & 31); break;
  case Op::ShrA: v = (u32)(sa >> (ub & 31)); break;
  case Op::Eq: v = ua == ub; break;
  case Op::Ne: v = ua != ub; break;
  case Op::LtS: v = sa < sb; break;
  case Op::LeS: v = sa <= sb; break;
  case Op::LtU: v = ua < ub; break;
  case Op::LeU: v = ua <= ub; break;
  case Op::MulHU: v = (u32)(((u64)ua * ub) >> 32); break;
  default: return false;
  }
  r = (i32)v;
  return true;
}

static bool foldBin(Op op, i64 a, i64 b, i64& r) {
  u64 ua = (u64)a, ub = (u64)b;
  switch (op) {
  case Op::Add: r = (i64)(ua + ub); return true;
  case Op::Sub: r = (i64)(ua - ub); return true;
  case Op::Mul: r = (i64)(ua * ub); return true;
  case Op::DivS:
    if (!b) return false;
    r = (a == INT64_MIN && b == -1) ? a : a / b;
    return true;
  case Op::RemS:
    if (!b) return false;
    r = (a == INT64_MIN && b == -1) ? 0 : a % b;
    return true;
  case Op::DivU: if (!b) return false; r = (i64)(ua / ub); return true;
  case Op::RemU: if (!b) return false; r = (i64)(ua % ub); return true;
  case Op::And: r = a & b; return true;
  case Op::Or: r = a | b; return true;
  case Op::Xor: r = a ^ b; return true;
  case Op::Shl: r = (i64)(ua << (b & 63)); return true;
  case Op::ShrL: r = (i64)(ua >> (b & 63)); return true;
  case Op::ShrA: r = a >> (b & 63); return true;
  case Op::Eq: r = a == b; return true;
  case Op::Ne: r = a != b; return true;
  case Op::LtS: r = a < b; return true;
  case Op::LeS: r = a <= b; return true;
  case Op::LtU: r = ua < ub; return true;
  case Op::LeU: r = ua <= ub; return true;
  default: return false;
  }
}

struct Lower {
  IRModule& M;
  Module& mod;
  Func* fn = nullptr;
  IRFunc* f = nullptr;
  Block* cur = nullptr;
  u32 nvars = 0;
  Vec<u8> varTy;  // IR type of each SSA variable
  Vec<u32> slotOf;
  struct LoopCtx { Block* head; Block* exit; };
  Vec<LoopCtx> loops;
  Vec<u32> strGlobal; // Sym -> global index + 1

  Lower(IRModule& m, Module& a) : M(m), mod(a) {}

  Block* newBlock(bool sealed) {
    Block* b = M.A.make<Block>();
    b->id = f->blocks.n;
    b->sealed = sealed;
    f->blocks.push(b);
    return b;
  }
  Inst* mk(Op op, Block* b) {
    Inst* i = M.A.make<Inst>();
    i->op = op;
    i->id = f->nextId++;
    i->bb = b;
    return i;
  }
  Inst* emit(Op op, Inst* a = nullptr, Inst* b = nullptr) {
    Inst* i = mk(op, cur);
    if (a) addArg(i, a);
    if (b) addArg(i, b);
    cur->insts.push(i);
    return i;
  }
  // word constants are kept sign extended from the word size
  i64 canon(i64 v) { return M.wordBits == 32 ? (i64)(i32)(u32)v : v; }
  Inst* cnst(i64 v) { Inst* i = emit(Op::Const); i->imm = canon(v); return i; }
  Inst* icnst(i64 v, u8 ty) {
    if (ty != IT_I64) return cnst(v);
    Inst* i = emit(Op::Const);
    i->imm = v;
    i->ty = IT_I64;
    return i;
  }
  bool fold(Op op, Inst* a, Inst* b, i64& r) {
    if (a->ty == IT_W && M.wordBits == 32) return foldBin32(op, a->imm, b->imm, r);
    return foldBin(op, a->imm, b->imm, r);
  }
  static bool isC(Inst* i) { return i->op == Op::Const; }

  Inst* bin(Op op, Inst* a, Inst* b) {
    i64 r;
    if (isC(a) && isC(b) && fold(op, a, b, r)) return isCmp(op) ? cnst(r) : icnst(r, a->ty);
    if (isC(b) && b->imm == 0) {
      switch (op) {
      case Op::Add: case Op::Sub: case Op::Or: case Op::Xor:
      case Op::Shl: case Op::ShrL: case Op::ShrA: return a;
      default: break;
      }
    }
    if (isC(b) && b->imm == 1 && (op == Op::Mul || op == Op::DivS || op == Op::DivU)) return a;
    if (op == Op::Mul && isC(b) && b->imm > 0 && isPow2((u64)b->imm)) return bin(Op::Shl, a, cnst(log2u((u64)b->imm)));
    Inst* i = emit(op, a, b);
    if (!isCmp(op)) i->ty = a->ty;
    return i;
  }
  Inst* un(Op op, Inst* a) {
    if (isC(a)) return icnst(op == Op::Neg ? (i64)(0 - (u64)a->imm) : ~a->imm, a->ty);
    Inst* i = emit(op, a);
    i->ty = a->ty;
    return i;
  }

  // --- floating point ---
  u8 ity(Type* t) {
    if (t->isFloat()) return t->bits == 16 ? IT_F16 : t->bits == 32 ? IT_F32 : t->bits == 64 ? IT_F64 : IT_F128;
    if (t->isInt() && t->bits == 64 && M.wordBits == 32) return IT_I64;
    return t->kind == Type::Void ? IT_VOID : IT_W;
  }
  u32 newTemp(u8 ty) { varTy.push(ty); return nvars++; }
  Inst* fcnst(u64 bits, u8 ty) { Inst* i = emit(Op::Const); i->imm = (i64)bits; i->ty = ty; return i; }
  // constants are folded at their own precision
  static double fval(Inst* c) {
    if (c->ty == IT_F32) { float f; u32 u = (u32)c->imm; memcpy(&f, &u, 4); return f; }
    double d;
    memcpy(&d, &c->imm, 8);
    return d;
  }
  Inst* fconst(double v, u8 ty) {
    if (ty == IT_F32) { float f = (float)v; u32 u; memcpy(&u, &f, 4); return fcnst(u, ty); }
    u64 u;
    memcpy(&u, &v, 8);
    return fcnst(u, ty);
  }
  static bool foldable(Inst* c) { return isC(c) && (c->ty == IT_F32 || c->ty == IT_F64); }
  Inst* fbin(Op op, Inst* a, Inst* b) {
    u8 ty = a->ty;
    if (foldable(a) && foldable(b)) {
      if (ty == IT_F32) {
        float x = (float)fval(a), y = (float)fval(b);
        switch (op) {
        case Op::FAdd: return fconst(x + y, ty);
        case Op::FSub: return fconst(x - y, ty);
        case Op::FMul: return fconst(x * y, ty);
        case Op::FDiv: return fconst(x / y, ty);
        case Op::FEq: return cnst(x == y);
        case Op::FNe: return cnst(x != y);
        case Op::FLt: return cnst(x < y);
        case Op::FLe: return cnst(x <= y);
        default: break;
        }
      } else {
        double x = fval(a), y = fval(b);
        switch (op) {
        case Op::FAdd: return fconst(x + y, ty);
        case Op::FSub: return fconst(x - y, ty);
        case Op::FMul: return fconst(x * y, ty);
        case Op::FDiv: return fconst(x / y, ty);
        case Op::FEq: return cnst(x == y);
        case Op::FNe: return cnst(x != y);
        case Op::FLt: return cnst(x < y);
        case Op::FLe: return cnst(x <= y);
        default: break;
        }
      }
    }
    Inst* i = emit(op, a, b);
    i->ty = isFCmp(op) ? (u8)IT_W : ty;
    return i;
  }
  Inst* fneg(Inst* a) {
    if (foldable(a)) return fcnst((u64)a->imm ^ (a->ty == IT_F32 ? 0x80000000ull : 0x8000000000000000ull), a->ty);
    Inst* i = emit(Op::FNeg, a);
    i->ty = a->ty;
    return i;
  }
  Inst* farith(Tok op, Inst* a, Inst* b) {
    switch (op) {
    case T_PLUS: return fbin(Op::FAdd, a, b);
    case T_MINUS: return fbin(Op::FSub, a, b);
    case T_STAR: return fbin(Op::FMul, a, b);
    case T_SLASH: return fbin(Op::FDiv, a, b);
    default: fatal("internal: bad float operator");
    }
  }
  // value conversions between integer and float, and between float widths
  Inst* conv(Op op, Inst* a, u8 ty, bool sign) {
    Inst* i = emit(op, a);
    i->ty = ty;
    i->sign = sign;
    return i;
  }

  // canonical register form of a narrow integer: sign or zero extended
  Inst* norm(Inst* v, Type* t) {
    if (!t->isInt() || t->bits >= M.wordBits) return v;
    Op op = t->sign ? Op::SExt : Op::ZExt;
    if (isC(v)) return cnst(extConst(v->imm, t->bits, t->sign));
    if (v->op == op && v->imm <= t->bits) return v;
    if (v->op == Op::Load && v->size * 8u <= t->bits && v->sign == t->sign) return v;
    Inst* i = emit(op, v);
    i->imm = t->bits;
    return i;
  }

  void edge(Block* from, Block* to) { from->succs.push(to); to->preds.push(from); }
  void br(Block* t) {
    Inst* i = emit(Op::Br);
    i->ty = IT_VOID;
    i->tgt[0] = t;
    edge(cur, t);
  }
  void condbr(Inst* c, Block* t, Block* e) {
    if (isC(c)) { br(c->imm ? t : e); return; }
    Inst* i = emit(Op::CondBr, c);
    i->ty = IT_VOID;
    i->tgt[0] = t;
    i->tgt[1] = e;
    edge(cur, t);
    edge(cur, e);
  }

  // --- SSA construction ---
  static Inst* res(Inst* v) { while (v->fwd) v = v->fwd; return v; }
  static u32 phiEnd(Block* b) {
    u32 k = 0;
    while (k < b->insts.n && b->insts[k]->op == Op::Phi) k++;
    return k;
  }
  Inst* newPhi(Block* b, u8 ty) {
    Inst* p = mk(Op::Phi, b);
    p->ty = ty;
    b->insts.insert(phiEnd(b), p);
    return p;
  }
  Inst* undef(Block* b, u8 ty) {
    Inst* i = mk(Op::Const, b);
    i->ty = ty;
    b->insts.insert(phiEnd(b), i);
    return i;
  }
  void writeVar(u32 v, Block* b, Inst* val) {
    if (b->defs.n <= v) b->defs.resize(nvars > v ? nvars : v + 1);
    b->defs[v] = val;
  }
  Inst* readVar(u32 v, Block* b) {
    if (v < b->defs.n && b->defs[v]) return res(b->defs[v]);
    return readVarRec(v, b);
  }
  Inst* readVarRec(u32 v, Block* b) {
    Inst* val;
    if (!b->sealed) {
      val = newPhi(b, varTy[v]);
      b->incomplete.push(std::make_pair(v, val));
    } else if (b->preds.n == 1) {
      val = readVar(v, b->preds[0]);
    } else if (b->preds.n == 0) {
      val = undef(b, varTy[v]);
    } else {
      val = newPhi(b, varTy[v]);
      writeVar(v, b, val);
      val = addPhiOperands(v, val);
    }
    writeVar(v, b, val);
    return val;
  }
  Inst* addPhiOperands(u32 v, Inst* phi) {
    for (u32 k = 0; k < phi->bb->preds.n; k++) addArg(phi, readVar(v, phi->bb->preds[k]));
    return tryRemoveTrivialPhi(phi);
  }
  Inst* tryRemoveTrivialPhi(Inst* phi) {
    Inst* same = nullptr;
    for (Inst* op : phi->args) {
      op = res(op);
      if (op == same || op == phi) continue;
      if (same) return phi;
      same = op;
    }
    if (!same) same = undef(phi->bb, phi->ty);
    Vec<Inst*> users;
    for (Inst* u : phi->users) if (u != phi) users.push(u);
    for (Inst* a : phi->args) removeUser(a, phi);
    phi->args.clear();
    replaceAllUses(phi, same);
    phi->fwd = same;
    phi->dead = true;
    for (Inst* u : users)
      if (u->op == Op::Phi && !u->dead) tryRemoveTrivialPhi(u);
    return same;
  }
  void seal(Block* b) {
    for (auto& p : b->incomplete) addPhiOperands(p.first, p.second);
    b->incomplete.clear();
    b->sealed = true;
  }

  // --- memory ---
  Inst* slotAddr(Var* v) { Inst* s = emit(Op::Slot); s->imm = slotOf[v->id]; return s; }
  Inst* load(Inst* a, Type* t) {
    Inst* i = emit(Op::Load, a);
    i->size = (u8)t->size();
    i->sign = t->isInt() && t->sign;
    i->ty = ity(t);
    return i;
  }
  void store(Inst* a, Inst* v, u32 size) {
    Inst* i = emit(Op::Store, a, v);
    i->ty = IT_VOID;
    i->size = (u8)size;
  }
  u32 newSlot(Type* t) {
    u32 sz = (u32)alignUp(t->size(), 8), al = t->align() > 8 ? t->align() : 8;
    f->slots.push(Slot{sz, al});
    return f->slots.n - 1;
  }
  // word sized stores, slot sizes are multiples of 8
  void zeroMem(Inst* a, u32 size) {
    u32 wb = M.wordBits / 8;
    if (size <= 64) {
      for (u32 o = 0; o < size; o += wb) {
        Inst* p = bin(Op::Add, a, cnst(o));
        Inst* z = cnst(0);
        store(p, z, wb);
      }
      return;
    }
    u32 pv = newTemp(IT_W);
    writeVar(pv, cur, a);
    Inst* end = bin(Op::Add, a, cnst(size));
    Block* head = newBlock(false), *body = newBlock(false), *exit = newBlock(false);
    br(head);
    cur = head;
    Inst* p = readVar(pv, head);
    Inst* c = emit(Op::LtU, p, end);
    condbr(c, body, exit);
    seal(body);
    cur = body;
    Inst* z = cnst(0);
    store(p, z, wb);
    writeVar(pv, cur, bin(Op::Add, p, cnst(wb)));
    br(head);
    seal(head);
    seal(exit);
    cur = exit;
  }
  u32 strIndex(Sym s) {
    if (strGlobal.n <= s) strGlobal.resize(s + 1);
    if (!strGlobal[s]) {
      Global& g = M.globals.add();
      char name[32];
      snprintf(name, sizeof name, ".Lstr%u", M.globals.n - 1);
      g.name = strtab.intern(name);
      const char* str = strtab.str(s);
      for (u32 k = 0; k < strtab.len(s); k++) g.data.push((u8)str[k]);
      g.data.push((u8)0);
      strGlobal[s] = M.globals.n;
    }
    return strGlobal[s] - 1;
  }

  // --- expressions ---
  Inst* arith(Tok op, Inst* a, Inst* b, Type* t) {
    if (t->isFloat()) return farith(op, a, b);
    bool s = t->sign;
    switch (op) {
    case T_PLUS: return norm(bin(Op::Add, a, b), t);
    case T_MINUS: return norm(bin(Op::Sub, a, b), t);
    case T_STAR: return norm(bin(Op::Mul, a, b), t);
    case T_SLASH: return s ? norm(bin(Op::DivS, a, b), t) : bin(Op::DivU, a, b);
    case T_PERCENT: return bin(s ? Op::RemS : Op::RemU, a, b);
    case T_AMP: return bin(Op::And, a, b);
    case T_PIPE: return bin(Op::Or, a, b);
    case T_CARET: return bin(Op::Xor, a, b);
    case T_SHL: return norm(bin(Op::Shl, a, b), t);
    case T_SHR: return bin(s ? Op::ShrA : Op::ShrL, a, b);
    default: fatal("internal: bad arithmetic operator");
    }
  }

  Inst* logic(Expr* e) {
    u32 tv = newTemp(IT_W);
    Inst* a = rval(e->a);
    writeVar(tv, cur, a);
    Block* rhs = newBlock(false), *join = newBlock(false);
    if (e->op == T_ANDAND) condbr(a, rhs, join);
    else condbr(a, join, rhs);
    seal(rhs);
    cur = rhs;
    Inst* b = rval(e->b);
    writeVar(tv, cur, b);
    br(join);
    seal(join);
    cur = join;
    return readVar(tv, join);
  }

  // only u64 needs the unsigned conversion, narrower ints are exact in i64
  Inst* fcast(Inst* v, Type* from, Type* to) {
    if (from->isFloat() && to->isFloat()) {
      if (from->bits == to->bits) return v;
      if (foldable(v)) return fconst(fval(v), ity(to));
      return conv(Op::FConv, v, ity(to), true);
    }
    if (to->isFloat()) {
      // unsigned conversion when the value fills its register
      bool uns = from->isInt() && !from->sign && from->bits >= M.wordBits;
      bool w32 = v->ty == IT_W && M.wordBits == 32;
      if (isC(v) && to->bits == 32) {
        float fl = uns ? (w32 ? (float)(u32)v->imm : (float)(u64)v->imm) : (float)v->imm;
        u32 u;
        memcpy(&u, &fl, 4);
        return fcnst(u, IT_F32);
      }
      if (isC(v)) return fconst(uns ? (w32 ? (double)(u32)v->imm : (double)(u64)v->imm) : (double)v->imm, ity(to));
      return conv(Op::IToF, v, ity(to), !uns);
    }
    // out of range float to integer conversions are target specific
    bool uns = !to->sign && to->bits >= M.wordBits;
    return norm(conv(Op::FToI, v, ity(to), !uns), to);
  }

  Inst* binary(Expr* e) {
    if (e->op == T_ANDAND || e->op == T_OROR) return logic(e);
    Type* t = e->a->ty;
    Inst* a = rval(e->a);
    Inst* b = rval(e->b);
    if (t->isFloat()) {
      switch (e->op) {
      case T_EQ: return fbin(Op::FEq, a, b);
      case T_NE: return fbin(Op::FNe, a, b);
      case T_LT: return fbin(Op::FLt, a, b);
      case T_LE: return fbin(Op::FLe, a, b);
      case T_GT: return fbin(Op::FLt, b, a);
      case T_GE: return fbin(Op::FLe, b, a);
      default: return farith(e->op, a, b);
      }
    }
    bool u = !(t->isInt() && t->sign);
    switch (e->op) {
    case T_EQ: return bin(Op::Eq, a, b);
    case T_NE: return bin(Op::Ne, a, b);
    case T_LT: return bin(u ? Op::LtU : Op::LtS, a, b);
    case T_LE: return bin(u ? Op::LeU : Op::LeS, a, b);
    case T_GT: return bin(u ? Op::LtU : Op::LtS, b, a);
    case T_GE: return bin(u ? Op::LeU : Op::LeS, b, a);
    default: return arith(e->op, a, b, t);
    }
  }

  Inst* call(Expr* e) {
    Vec<Inst*> av;
    for (Expr* a : e->args) {
      Inst* v = rval(a);
      // system call arguments are words
      if (e->builtin && v->ty == IT_I64) v = conv(Op::Trunc64, v, IT_W, false);
      av.push(v);
    }
    Inst* c = emit(e->builtin ? Op::Syscall : Op::Call);
    for (Inst* a : av) addArg(c, a);
    if (!e->builtin) {
      c->imm = e->fn->index;
      c->ty = ity(e->fn->ret);
    } else if (ity(e->ty) == IT_I64) {
      return conv(Op::Ext64, c, IT_I64, true);
    }
    return c;
  }

  Inst* cast(Expr* e) {
    Type* from = e->a->ty, *to = e->ty;
    Inst* v = rval(e->a);
    if (from->isFloat() || to->isFloat()) return fcast(v, from, to);
    // 64-bit integers on 32-bit targets
    u8 ft = v->ty, tt = ity(to);
    if (ft == IT_I64 && tt != IT_I64) {
      v = isC(v) ? cnst(v->imm) : conv(Op::Trunc64, v, IT_W, false);
      return to->isInt() ? norm(v, to) : v;
    }
    if (tt == IT_I64 && ft != IT_I64) {
      bool s = from->isInt() && from->sign;
      if (isC(v)) return icnst(s ? v->imm : (i64)(u32)v->imm, IT_I64);
      return conv(Op::Ext64, v, IT_I64, s);
    }
    if (to->isInt() && to->bits < 64 && (from->isInt() || from->kind == Type::Bool)) {
      u32 fb = from->kind == Type::Bool ? 1 : from->bits;
      bool fs = from->isInt() && from->sign;
      bool widen = to->bits > fb && (!fs || to->sign);
      bool same = to->bits == fb && to->sign == fs;
      if (!widen && !same) v = norm(v, to);
    }
    return v;
  }

  Inst* addr(Expr* e) {
    switch (e->k) {
    case EK::Name: return slotAddr(e->var);
    case EK::Deref: return rval(e->a);
    case EK::Index: {
      Inst* base = e->a->ty->kind == Type::Array ? addr(e->a) : rval(e->a);
      Inst* idx = rval(e->b);
      if (idx->ty == IT_I64) idx = isC(idx) ? cnst(idx->imm) : conv(Op::Trunc64, idx, IT_W, false);
      Inst* sz = cnst((i64)e->ty->size());
      Inst* off = bin(Op::Mul, idx, sz);
      return bin(Op::Add, base, off);
    }
    default: fatal("internal: expression is not addressable");
    }
  }

  Inst* rval(Expr* e) {
    switch (e->k) {
    case EK::Int: return icnst(e->neg ? (i64)(0 - e->ival) : (i64)e->ival, ity(e->ty));
    case EK::Float: return fcnst(e->ival, ity(e->ty));
    case EK::Bool: return cnst((i64)e->ival);
    case EK::Str: { Inst* g = emit(Op::Global); g->imm = strIndex(e->sym); return g; }
    case EK::Name:
      if (e->var->mem) return load(slotAddr(e->var), e->ty);
      return readVar(e->var->id, cur);
    case EK::Unary: {
      Inst* a = rval(e->a);
      if (e->op == T_BANG) return bin(Op::Xor, a, cnst(1));
      if (e->ty->isFloat()) return fneg(a);
      return norm(un(e->op == T_MINUS ? Op::Neg : Op::Not, a), e->ty);
    }
    case EK::Binary: return binary(e);
    case EK::Call: return call(e);
    case EK::Index: case EK::Deref: return load(addr(e), e->ty);
    case EK::AddrOf: return addr(e->a);
    case EK::Cast: return cast(e);
    }
    return nullptr;
  }

  // --- statements ---
  void deadBlock() { cur = newBlock(true); }

  void stmt(Stmt* s) {
    switch (s->k) {
    case SK::Let: {
      Var* v = s->var;
      if (v->mem) {
        slotOf[v->id] = newSlot(v->ty);
        if (s->e) {
          Inst* val = rval(s->e);
          Inst* a = slotAddr(v);
          store(a, val, (u32)v->ty->size());
        } else {
          zeroMem(slotAddr(v), f->slots[slotOf[v->id]].size);
        }
      } else {
        Inst* val = s->e ? rval(s->e) : v->ty->isFloat() ? fcnst(0, ity(v->ty)) : cnst(0);
        writeVar(v->id, cur, val);
      }
      break;
    }
    case SK::Assign: {
      Expr* l = s->lhs;
      if (l->k == EK::Name && !l->var->mem) {
        Inst* val;
        if (s->op != T_EOF) {
          Inst* old = readVar(l->var->id, cur);
          Inst* r = rval(s->e);
          val = arith(s->op, old, r, l->ty);
        } else {
          val = rval(s->e);
        }
        writeVar(l->var->id, cur, val);
      } else {
        Inst* a = addr(l);
        Inst* val;
        if (s->op != T_EOF) {
          Inst* old = load(a, l->ty);
          Inst* r = rval(s->e);
          val = arith(s->op, old, r, l->ty);
        } else {
          val = rval(s->e);
        }
        store(a, val, (u32)l->ty->size());
      }
      break;
    }
    case SK::Expr: rval(s->e); break;
    case SK::If: {
      Inst* c = rval(s->e);
      Block* th = newBlock(false), *el = s->else_ ? newBlock(false) : nullptr, *join = newBlock(false);
      condbr(c, th, el ? el : join);
      seal(th);
      if (el) seal(el);
      cur = th;
      stmt(s->then_);
      br(join);
      if (el) {
        cur = el;
        stmt(s->else_);
        br(join);
      }
      seal(join);
      cur = join;
      break;
    }
    case SK::While: {
      Block* head = newBlock(false), *body = newBlock(false), *exit = newBlock(false);
      br(head);
      cur = head;
      Inst* c = rval(s->e);
      condbr(c, body, exit);
      seal(body);
      loops.push(LoopCtx{head, exit});
      cur = body;
      stmt(s->then_);
      br(head);
      loops.pop();
      seal(head);
      seal(exit);
      cur = exit;
      break;
    }
    case SK::Return: {
      Inst* v = s->e ? rval(s->e) : nullptr;
      Inst* r = emit(Op::Ret, v);
      r->ty = IT_VOID;
      deadBlock();
      break;
    }
    case SK::Break: br(loops.back().exit); deadBlock(); break;
    case SK::Continue: br(loops.back().head); deadBlock(); break;
    case SK::Block:
      for (Stmt* b : s->body) stmt(b);
      break;
    }
  }

  IRFunc* lowerFn(Func* fnc) {
    fn = fnc;
    f = M.A.make<IRFunc>();
    f->name = fn->name;
    f->index = fn->index;
    f->nparams = fn->params.n;
    f->retVal = fn->ret->kind != Type::Void;
    f->retTy = ity(fn->ret);
    nvars = fn->vars.n;
    varTy.clear();
    for (Var* v : fn->vars) varTy.push(ity(v->ty));
    slotOf.clear();
    slotOf.resize(nvars);
    loops.clear();
    cur = newBlock(true);
    Vec<Inst*> args;
    for (u32 k = 0; k < fn->params.n; k++) {
      Inst* a = emit(Op::Arg);
      a->imm = k;
      a->ty = ity(fn->params[k].var->ty);
      f->paramTy.push(a->ty);
      args.push(a);
    }
    for (u32 k = 0; k < fn->params.n; k++) {
      Var* v = fn->params[k].var;
      if (v->mem) {
        slotOf[v->id] = newSlot(v->ty);
        Inst* sa = slotAddr(v);
        store(sa, args[k], (u32)v->ty->size());
      } else {
        writeVar(v->id, cur, args[k]);
      }
    }
    stmt(fn->body);
    if (!cur->term()) {
      Inst* r = emit(Op::Ret);
      r->ty = IT_VOID;
      if (f->retVal) r->imm = 1; // missing return marker
    }
    irCleanup(f);
    for (Block* b : f->blocks) {
      Inst* t = b->term();
      if (t && t->op == Op::Ret && t->imm == 1)
        errorAt(fn->loc, "missing return at end of '%s'", S(fn->name));
    }
    return f;
  }
};

void lowerModule(Module& m, IRModule& M) {
  Lower L(M, m);
  Sym mainSym = strtab.intern("main");
  for (Func* fn : m.funcs) {
    M.funcs.push(L.lowerFn(fn));
    if (fn->name == mainSym) { M.mainIdx = fn->index; M.mainRet = fn->ret->kind != Type::Void; }
  }
}
