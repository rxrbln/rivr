// rivr - C/C++ front end: GNU C's vectors (vector_size), structures of an array of
// lanes; an expression of them is one loop over the lanes
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "parse_priv.h"
#include "codegen/x86/x86.h"

namespace rivr_c {

enum VecKind : u8 {
  VEC_MEM,     // the array e
  VEC_ALL,     // e in every lane
  VEC_LIT,     // the constants 'lits', in the array e where the lane is no constant
  VEC_UNARY,   // op a
  VEC_BINARY,  // a op b
  VEC_REL,     // a op b, -1 or 0
  VEC_TRUTH,   // whether a is not 0, -1 or 0
  VEC_CAST,    // a converted
  VEC_SQRT,    // the square root of a
  VEC_BITS,    // the representation of the constant a
  VEC_SELECT,  // a ? b : c
  VEC_PICK,    // of the lanes of b and then those of c, if any, the one a gives
};
// more operations in one loop would only take more registers
static constexpr u32 VEC_FUSED = 16;

struct CParser::VecX {
  VecKind k;
  Tok op = T_EOF;
  bool opaque = false;  // a comparison's result, which converts to any vector of its size
  Type* ty = nullptr;   // of a lane
  u32 n = 0, ops = 0;
  VecX *a = nullptr, *b = nullptr, *c = nullptr;
  Expr* e = nullptr;
  Slice<Expr*> lits;
  Slice<Stmt*> pre;  // evaluated before
};

Type* CParser::vecType(Type* elem, u64 bytes, const Loc& l) {
  elem = cxx ? types.unconst(elem->unqual()) : elem->plain();
  Type* p = elem->plain();
  if ((!p->isInt() && p != types.tf32 && p != types.tf64) || elem->ed || elem->id.width || findMemberPtr(elem))
    cError(l, "a vector of %s is not supported", tn(elem));
  const u64 n = bytes / elem->size();
  if (!n || bytes % elem->size() || (n & (n - 1)) || bytes > MAX_ALIGN)
    cError(l, "%llu bytes are no power of two of %s", (unsigned long long)bytes, tn(elem));
  for (Type* t : vecTypes)
    if (vecElemOf(t) == elem && t->size() == bytes)
      return t;
  CStruct* cs = A.make<CStruct>();
  StrBuf name;
  name.put("__vector(").putU64(n).put(") ");
  cxxTypeText(name, elem);
  cs->name = name.intern();
  cs->loc = l;
  cs->vecElem = elem;
  cs->lanes = true;
  Type* t = types.A.make<Type>();
  t->kind = Type::Struct;
  t->sd = cs;
  cs->ty = t;
  Vec<Field> fs;
  Field f;
  f.name = strtab.intern("__lanes");
  f.ty = types.array(elem, n);
  fs.push(f);
  cs->fields = A.slice(fs);
  Member_ m;
  m.name = f.name;
  m.loc = l;
  m.ty = f.ty;
  m.field = 0;
  cs->members.push(m);
  cs->size = bytes;
  // (the largest of a containerized vector, AAPCS32 4.1.2 and AAPCS64 5.4)
  const u32 most = T.cc == CC_AAPCS32 ? 8 : T.cc == CC_AAPCS64 ? 16
                                                               : ~0u;
  cs->align = bytes < most ? (u32)bytes : most;
  cs->state = 2;
  vecTypes.push(t);
  return t;
}

// t with the attribute vector_size read before, of what t points to or has as elements
Type* CParser::vecOn(Type* t) {
  if (!vecAttr.line)
    return t;
  if (t->kind == Type::Ptr && !t->id.ref) {
    Type* p = types.ptr(vecOn(t->elem));
    return t->id.cnst ? types.constOf(p) : p;
  }
  if (t->kind == Type::Array)
    return types.array(vecOn(t->elem), t->len);
  Type* v = vecType(t, vecBytes, vecAttr);
  vecAttr.line = 0;
  return t->vol ? types.volat(v) : t->id.cnst ? types.constOf(v)
                                              : v;
}

bool CParser::hasVec(Type* t) const {
  if (!vecTypes.n)
    return false;
  t = t->plain();
  while (t->kind == Type::Array)
    t = t->elem->plain();
  if (t->kind != Type::Struct || !t->sd)
    return false;
  if (vecElemOf(t))
    return true;
  for (const Member_& m : ((const CStruct*)t->sd)->members)
    if (!m.isRef && hasVec(m.ty))
      return true;
  return false;
}

// vectors by value pass where other compilers have them
bool CParser::vecAbi() const {
  // some only where the unit has the registers
  const bool unit = T.cc == CC_SYSV_X64 || T.cc == CC_MS_X64 || T.cc == CC_ELFV2 || (T.cc == CC_I386 && T.pe);
  return passesVectors(T.cc) && (!unit || T.vec.casts);
}

void CParser::noVecAbi(Type* ft, const Loc& l) {
  const bool i386 = T.cc == CC_I386 && vecAbi();
  if (!vecTypes.n || unevalDepth || (vecAbi() && !i386))
    return;
  auto check = [&](Type* t) {
    // (i386: vectors of 8 bytes are in MMX registers)
    if ((i386 ? vecElemOf(t) && t->size() == 8 : hasVec(t)) && !(cxx && cxxIsNonTrivialByVal(t)))
      cError(l, "%s by value in a function that is not static is not supported yet", tn(t));
  };
  check(ft->elem);
  for (Type* p : ft->params)
    check(p);
}

// the lanes of the vector v
Expr* CParser::vecLanes(Expr* v, const Loc& l) {
  Type* a = types.array(vecElemOf(v->ty), v->ty->size() / vecElemOf(v->ty)->size());
  Expr* e = field(v, v->ty->vol ? types.volat(a) : a, 0, l);
  e->cConst = v->cConst || v->ty->isConst();
  return e;
}

// v[i]
Expr* CParser::vecLane(Expr* v, Expr* i, const Loc& l) {
  i = promote(i);
  if (!i->ty->isInt())
    cError(l, "the index is %s, not an integer", tn(i->ty));
  if (isLval(v))
    return index(vecLanes(v, l), i, l);
  Vec<Stmt*> ss;
  Var* t = newVar(0, v->ty->unqual(), l);
  ss.push(let(t, v, l));
  Expr* e = index(vecLanes(nameOf(t, l), l), i, l);
  e->cXval = true;
  return seq(ss, e);
}

CParser::VecX* CParser::vecNode(u8 k, Type* ty, VecX* a, VecX* b, VecX* c) {
  VecX* x = A.make<VecX>();
  x->k = (VecKind)k;
  x->ty = ty;
  x->a = a;
  x->b = b;
  x->c = c;
  x->ops = 1;
  Vec<Stmt*> pre;
  for (VecX* o : {a, b, c})
    if (o) {
      x->n = o->n ? o->n : x->n;
      x->ops += o->ops;
      for (Stmt* s : o->pre)
        pre.push(s);
    }
  x->pre = A.slice(pre);
  return x;
}

// the expression whose value e is, null for other values
CParser::VecX* CParser::vecKnown(const Expr* e) const {
  return e->k == EK::Block && e->ival && vecElemOf(e->ty) ? vecs[(u32)e->ival - 1] : nullptr;
}

// an expression whose operands have no effects
bool CParser::vecPure(const Expr* e) const {
  const VecX* x = vecKnown(e);
  if (e->k == EK::Deref && e->args.n)
    return true;
  for (u32 i = 0; x && i < x->pre.n; i++)
    if (hasEffects(x->pre[i]->e))
      return false;
  return x;
}

// the constant lanes of e
bool CParser::vecConst(Expr* e, Vec<Expr*>& lanes) {
  if (e->k == EK::Deref && e->args.n)
    e = e->args[0];
  if (e->k != EK::StructLit || e->names.n || !e->args.n)
    return false;
  Expr* a = e->args[0];
  Type* et = vecElemOf(e->ty);
  lanes.resize((u32)(e->ty->size() / et->size()));
  if (a && (a->k != EK::ArrayLit || a->names.n || a->args.n > lanes.n))
    return false;
  for (u32 i = 0; i < lanes.n; i++) {
    Expr* x = a && i < a->args.n ? a->args[i] : nullptr;
    lanes[i] = x ? x : zero(et, e->loc);
    if (lanes[i]->k != EK::Int && lanes[i]->k != EK::Float)
      return false;
  }
  return true;
}

// e as an operand: read where it is unless 'copy'
CParser::VecX* CParser::vecOperand(Expr* e, bool copy, bool fuse) {
  const Loc l = e->loc;
  if (VecX* x = vecKnown(e); x && fuse && x->ops <= VEC_FUSED / 2)
    return x;
  Type* et = vecElemOf(e->ty);
  VecX* x = vecNode(VEC_MEM, et);
  x->ops = 0;
  x->n = (u32)(e->ty->size() / et->size());
  Vec<Expr*> lanes;
  if (vecConst(e, lanes)) {
    bool same = true;
    for (Expr* i : lanes)
      same &= i->ival == lanes[0]->ival;
    x->k = same ? VEC_ALL : VEC_LIT;
    x->e = same ? lanes[0] : nullptr;
    x->lits = A.slice(lanes);
    return x;
  }
  Vec<Stmt*> pre;
  if (copy || !isLval(e) || e->ty->vol) {
    Var* v = newVar(0, e->ty->plain(), l);
    pre.push(let(v, rv(e), l));
    e = nameOf(v, l);
  } else {
    e = once(e, pre);
  }
  x->e = vecLanes(e, l);
  x->pre = A.slice(pre);
  return x;
}

// a scalar operand for lanes of the type et: only one that converts without loss, or a shift's count
CParser::VecX* CParser::vecScalar(Expr* e, Type* et, bool count) {
  const Loc l = e->loc;
  e = rv(e);
  Type *f = e->ty->plain(), *t = et->plain();
  if ((!isInt(f) && !f->isFloat()) || (count && f->isFloat()) || (cxx && e->ty->ed && enumOf(e->ty)->scoped))
    cError(l, "invalid operand %s of a vector operation", tn(e->ty));
  const u32 bits = f->kind == Type::Bool ? 1 : f->bits, digits = t->bits == 64 ? 53 : 24;
  Expr* c = cast(e, et);
  bool fits = f->isFloat() ? t->isFloat() && f->bits <= t->bits : bits <= (t->isFloat() ? digits : t->bits);
  if (e->k == EK::Int && t->isInt())
    fits = t->bits == 64 || (i64)e->ival >> (t->bits - 1) == -1 || !(e->ival >> t->bits);
  else if ((e->k == EK::Int || e->k == EK::Float) && c->k == EK::Float)
    fits = e->k == EK::Int ? cast(c, e->ty)->ival == e->ival : !fval(c).cmp(fval(e));
  if (!fits && !count)
    cError(l, "%s does not convert to lanes of %s without loss", tn(e->ty), tn(et));
  VecX* x = vecNode(VEC_ALL, et);
  x->ops = 0;
  x->e = c;
  if (c->k != EK::Int && c->k != EK::Float) {
    Vec<Stmt*> pre;
    Var* v = newVar(0, et->unqual(), l);
    pre.push(let(v, c, l));
    x->e = nameOf(v, l);
    x->pre = A.slice(pre);
  }
  return x;
}

// the lane i of x
Expr* CParser::vecAt(VecX* x, Expr* i, const Loc& l) {
  auto truth = [&](Expr* c) { return select(c, num(~0ull, x->ty, l), num(0, x->ty, l), l); };
  Expr *a = x->a && x->k != VEC_PICK ? vecAt(x->a, i, l) : nullptr, *b = nullptr;
  switch (x->k) {
  case VEC_MEM: return rv(index(x->e, i, l));
  case VEC_ALL: return x->e;
  case VEC_LIT:
    if (i->k == EK::Int)
      return x->lits[(u32)i->ival];
    if (!x->e) {
      Expr* lit = mk(EK::ArrayLit, types.array(x->ty, x->n), l);
      lit->args = x->lits;
      Var* g = global(strtab.internf(".lanes.%u", statics++), lit->ty, l);
      g->mut = false;
      addGlobal(g, lit);
      x->e = nameOf(g, l);
    }
    return index(x->e, i, l);
  case VEC_UNARY: return cast(unary(x->op, a, l), x->ty);
  case VEC_BINARY:
    b = vecAt(x->b, i, l);
    return cast(binary(x->op, a, b, l), x->ty);
  case VEC_REL:
    b = vecAt(x->b, i, l);
    return truth(binary(x->op, a, b, l));
  case VEC_TRUTH: return truth(isTrue(a));
  case VEC_CAST: return cast(a, x->ty);
  case VEC_SQRT: {
    Expr* e = mk(EK::Call, x->ty, l);
    e->builtin = BI_SQRT;
    Vec<Expr*> args;
    args.push(a);
    e->args = A.slice(args);
    return e;
  }
  case VEC_BITS: {
    if (!x->ty->isFloat())
      return num(a->ival, x->ty, l);
    Expr* e = mk(EK::Float, x->ty, l);
    e->ival = x->ty->bits == 32 ? (u32)a->ival : a->ival;
    return e;
  }
  case VEC_SELECT: {
    Expr* c = isTrue(a);
    a = vecAt(x->b, i, l);
    b = vecAt(x->c, i, l);
    return select(c, a, b, l);
  }
  case VEC_PICK: break;
  }
  auto at_ = [&](u32 n) {
    Expr* m = cast(vecAt(x->a, i, l), types.tu32);
    return binary(T_AMP, m, num(n - 1, types.tu32, l), l);
  };
  const u32 n = x->b->n;
  if (i->k == EK::Int && x->a->lits.n) {
    const u32 m = (u32)x->a->lits[(u32)i->ival]->ival & (x->c ? 2 * n - 1 : n - 1);
    return vecAt(m < n ? x->b : x->c, num(m % n, types.tu32, l), l);
  }
  a = vecAt(x->b, at_(n), l);
  if (!x->c)
    return a;
  b = vecAt(x->c, at_(n), l);
  Expr* first = binary(T_LT, at_(2 * n), num(n, types.tu32, l), l);
  return select(first, a, b, l);
}

// is x made of constants?
bool CParser::vecFixed(const VecX* x) {
  if (!x || x->lits.n)
    return true;
  if (x->k == VEC_ALL)
    return x->e->k == EK::Int || x->e->k == EK::Float;
  return x->k != VEC_MEM && x->k != VEC_SQRT && vecFixed(x->a) && vecFixed(x->b) && vecFixed(x->c);
}

// the value v of x after ss
Expr* CParser::vecMade(VecX* x, Vec<Stmt*>& ss, Var* v, const Loc& l) {
  Expr* n = nameOf(v, l);
  n->cXval = true;
  Expr* e = seq(ss, n);
  if (x) {
    vecs.push(x);
    e->ival = vecs.n;
  }
  return e;
}

// the value of x, one loop over its lanes
Expr* CParser::vecValue(VecX* x, const Loc& l) {
  Type* t = vecType(x->ty, x->n * x->ty->size(), l);
  // of constants, or of lanes that are chosen by them
  const bool cnst = vecFixed(x), each = cnst || x->n == 1 || (x->k == VEC_PICK && x->a->lits.n);
  Vec<Expr*> lanes;
  for (u32 i = 0; each && i < x->n; i++)
    lanes.push(vecAt(x, num(i, tint, l), l));
  if (cnst) {
    Expr *a = mk(EK::ArrayLit, t->sd->fields[0].ty, l), *e = mk(EK::StructLit, t, l);
    bool lit = true;
    for (Expr* i : lanes)
      lit &= i->k == EK::Int || i->k == EK::Float;
    a->args = A.slice(lanes);
    Vec<Expr*> one;
    one.push(a);
    e->args = A.slice(one);
    if (lit)
      return e;
  }
  Vec<Stmt*> ss;
  for (Stmt* s : x->pre)
    ss.push(s);
  Var* r = newVar(0, t, l);
  ss.push(let(r, nullptr, l));
  auto to = [&](Expr* i) { return index(vecLanes(nameOf(r, l), l), i, l); };
  for (u32 i = 0; i < lanes.n; i++)
    ss.push(store(to(num(i, tint, l)), lanes[i]));
  if (!each) {
    Var* i = newVar(0, tint, l);
    ss.push(let(i, num(0, tint, l), l));
    Stmt* s = mkS(SK::While, l);
    s->e = mkBin(T_LT, nameOf(i, l), num(x->n, tint, l), types.tbool, l);
    s->then_ = store(to(nameOf(i, l)), vecAt(x, nameOf(i, l), l));
    s->else_ = store(nameOf(i, l), mkBin(T_PLUS, nameOf(i, l), num(1, tint, l), tint, l));
    ss.push(s);
  }
  return vecMade(x, ss, r, l);
}

Type* CParser::vecTruthType(Type* et) const {
  return et->bits == 8 ? types.ti8 : et->bits == 16  ? types.ti16
                                 : et->bits == 32    ? types.ti32
                                 : tlong->bits == 64 ? tlong
                                                     : tllong;
}

Expr* CParser::vecUnary(Tok op, Expr* e, const Loc& l) {
  if (op == T_PLUS)
    return rv(e);
  Type* et = vecElemOf(e->ty);
  if ((op != T_MINUS && op != T_TILDE && (op != T_BANG || !cxx)) || (op == T_TILDE && et->isFloat()))
    cError(l, "invalid operand %s", tn(e->ty));
  VecX* a = vecOperand(e);
  if (op == T_BANG) {
    VecX* x = vecNode(VEC_REL, vecTruthType(et), a, vecScalar(num(0, tint, l), et));
    x->op = T_EQ;
    x->opaque = true;
    return vecValue(x, l);
  }
  VecX* x = vecNode(VEC_UNARY, et, a);
  x->op = op;
  return vecValue(x, l);
}

Expr* CParser::vecBinary(Tok op, Expr* a, Expr* b, const Loc& l) {
  const bool sh = op == T_SHL || op == T_SHR, rel = op == T_EQ || op == T_NE || op == T_LT || op == T_LE || op == T_GT || op == T_GE,
             both = op == T_ANDAND || op == T_OROR, bits = sh || op == T_PERCENT || op == T_AMP || op == T_PIPE || op == T_CARET;
  Type *ae = vecElemOf(a->ty), *be = vecElemOf(b->ty), *et = ae ? ae : be;
  auto bad = [&] { cError(l, "invalid operands %s and %s", tn(a->ty), tn(b->ty)); };
  if ((both && !cxx) || (bits && et->isFloat()) || (u16)op == C_SPACESHIP)
    bad();
  if (ae && be) {
    if (a->ty->size() != b->ty->size() || ae->size() != be->size() || (ae->plain() != be->plain() && (ae->isFloat() || be->isFloat())))
      bad();
    // of int and unsigned: C++ takes the unsigned one, C the first
    const VecX *x = vecKnown(a), *y = vecKnown(b);
    if (!sh && ((x && x->opaque && !(y && y->opaque)) || (cxx && ae->sign && !be->sign && !(y && y->opaque))))
      et = be;
  }
  VecX* y = be ? vecOperand(b) : vecScalar(b, et, sh);
  // C++17: a shift's first operand is read before the other is evaluated
  VecX* x = ae ? vecOperand(a, cxx && sh && y->pre.n) : vecScalar(a, et);
  if (x->ty->plain() != et->plain())
    x = vecNode(VEC_CAST, et, x);
  if (y->ty->plain() != et->plain() && !sh)
    y = vecNode(VEC_CAST, et, y);
  if (both) {
    x = vecNode(VEC_TRUTH, vecTruthType(et), x);
    y = vecNode(VEC_TRUTH, vecTruthType(et), y);
    et = x->ty;
    op = op == T_ANDAND ? T_AMP : T_PIPE;
  }
  VecX* r = vecNode(rel ? VEC_REL : VEC_BINARY, rel ? vecTruthType(et) : et, x, y);
  r->op = op;
  r->opaque = rel || both;
  return vecValue(r, l);
}

// GNU C++: c ? a : b by lanes
Expr* CParser::vecSelect(Expr* c, Expr* a, Expr* b, const Loc& l) {
  Type *ce = vecElemOf(c->ty), *ae = vecElemOf(a->ty), *be = vecElemOf(b->ty);
  Type* et = ae ? ae : be ? be
                          : rv(a)->ty->unqual();
  if (ce->isFloat() || (ae && be && a->ty->plain() != b->ty->plain()) || (!ae && !be && rv(b)->ty->unqual() != et) ||
      et->size() != ce->size() || (ae || be ? (ae ? a : b)->ty->size() != c->ty->size() : !et->isNum()))
    cError(l, "the operands are %s, %s and %s", tn(c->ty), tn(a->ty), tn(b->ty));
  VecX* x = vecOperand(c);
  VecX* y = ae ? vecOperand(a) : vecScalar(a, et);
  VecX* z = be ? vecOperand(b) : vecScalar(b, et);
  return vecValue(vecNode(VEC_SELECT, et, x, y, z), l);
}

// a cast between vectors of one size or an integer of it keeps the representation,
// implicitly only a comparison's result; null for others
Expr* CParser::vecConvert(Expr* e, Type* t, bool expl) {
  Type *f = e->ty->plain(), *te = vecElemOf(t), *fe = vecElemOf(f);
  const VecX* known = fe ? vecKnown(e) : nullptr;
  auto whole = [&](Type* x) { return vecElemOf(x) || wideOf(x) || x->isInt(); };
  if (t->kind == Type::Void || !whole(t) || !whole(f) || t->size() != f->size() || (!expl && !(te && known && known->opaque)))
    return nullptr;
  const Loc l = e->loc;
  if (te && fe && te->size() == fe->size())
    if (VecX* x = vecOperand(e); te->isFloat() == fe->isFloat() || vecFixed(x))
      return vecValue(vecNode(te->isFloat() == fe->isFloat() ? VEC_CAST : VEC_BITS, te, x), l);
  // the same memory
  Vec<Stmt*> ss;
  Var *v = newVar(0, f, l), *r = newVar(0, t, l);
  v->mem = true;
  if (isLval(e) && !e->ty->vol)
    e = once(e, ss);
  else
    ss.push(let(v, e, l)), e = nameOf(v, l);
  Expr* m = deref(retype(addrOf(e, types.ptr(e->ty)), types.ptr(types.aliasing(e->ty->al ? types.aligned(t, e->ty->al) : t))), l);
  VecX* x = te ? vecNode(VEC_MEM, te) : nullptr;
  if (x) {
    x->ops = 0;
    x->n = (u32)(t->size() / te->size());
    x->e = vecLanes(m, l);
    x->pre = A.slice(ss);
  }
  ss.push(let(r, m, l));
  return vecMade(x, ss, r, l);
}

// after the '(' of __builtin_machine_vector(T, i, a[, b]): the T that the target's instruction
// i makes of the vectors, for headers of its intrinsic functions; (T, 0, a): the scalar a in every lane.
// Integers go in general registers
Expr* CParser::vecMachine(const Loc& l, u8 what) {
  const bool packed = what != VEC_MACHINE;
  const bool movmsk = what == VEC_MOVMSKPS;
  Type* t = movmsk ? tint : packed ? vecType(types.tf32, 16, l)
                                   : typeName_();
  if (!packed)
    expect(T_COMMA);
  const i64 insn = movmsk ? (0x450 | x86::XM_UNARY) : what == VEC_MINPS ? 0x45d
                                                  : what == VEC_MAXPS   ? 0x45f
                                                                        : constInt("an instruction");
  const bool vec = vecElemOf(t), memory = insn & x86::XM_MEM;
  if (!x86::vecMachine(T))
    cError(l, "'__builtin_machine_vector' is not supported on this target");
  if (!vec && (!insn || !(isInt(t->plain()) || (memory && t->plain() == types.tvoid))))
    cError(l, "%s is no vector", tn(t));
  Vec<Expr*> args;
  Vec<Stmt*> ss;
  Var* r = vec ? newVar(0, t, l) : nullptr;
  auto at = [&](Var* v) { return addrOf(nameOf(v, l), types.ptr(v->ty)); };
  if (vec)
    ss.push(let(r, nullptr, l));
  args.push(num((u64)insn, types.tu64, l));
  args.push(vec ? at(r) : num(0, types.tu32, l));
  while (packed ? args.n < (movmsk ? 3u : 4u) : args.n < 8 && accept(T_COMMA)) {
    if (packed && args.n > 2)
      expect(T_COMMA);
    Expr* e = rv(assignment());
    if (packed && (!vecElemOf(e->ty) || e->ty->size() != 16 || vecElemOf(e->ty)->plain() != types.tf32))
      cError(l, "expected a vector of four floats");
    if (Type* et = vecElemOf(t); !insn && et && args.n == 2 && !vecElemOf(e->ty)) {
      e = cast(e, et);
      if (t->size() > (et->isFloat() ? T.vec.maxBytes() : T.vec.bytes)) {
        VecX* x = vecScalar(e, et);
        x->n = (u32)(t->size() / et->size());
        return vecValue(x, l);
      }
      args.push(e);
      break;
    }
    if (isInt(e->ty->plain()) && e->ty->plain()->size() <= T.wordBits() / 8) {
      args.push(cast(e, T.wordBits() == 64 ? types.tu64 : types.tu32));
      continue;
    }
    if (!vecElemOf(e->ty) || e->ty->size() > T.vec.maxBytes())
      cError(e->loc, "%s is no vector of this target", tn(e->ty));
    Var* v = newVar(0, e->ty->plain(), l);
    ss.push(let(v, e, l));
    args.push(at(v));
  }
  if (args.n < 3 || (vec && t->size() > T.vec.maxBytes()))
    cError(l, "%s is no vector of this target", tn(t));
  Expr* e = mk(EK::Call, vec ? types.tvoid : t, l);
  e->builtin = memory ? BI_VEC_MACHINE_MEM : BI_VEC_MACHINE;
  e->args = A.slice(args);
  if (!vec)
    return seq(ss, e);
  ss.push(exprStmt(e));
  return vecMade(nullptr, ss, r, l);
}

Expr* CParser::vecSqrt(Expr* v, const Loc& l) { return vecValue(vecNode(VEC_SQRT, vecElemOf(v->ty), vecOperand(v)), l); }

// after the '(' of __builtin_shuffle, __builtin_shufflevector or __builtin_convertvector
Expr* CParser::vecBuiltin(u8 what, const Loc& l) {
  if (what == VEC_MACHINE || what == VEC_MOVMSKPS || what == VEC_MINPS || what == VEC_MAXPS)
    return vecMachine(l, what);
  auto operand = [&] {
    Expr* e = rv(assignment());
    if (!vecElemOf(e->ty))
      cError(e->loc, "%s is no vector", tn(e->ty));
    return e;
  };
  Expr* a = operand();
  Type* et = vecElemOf(a->ty);
  expect(T_COMMA);
  if (what == VEC_CONVERT) {
    Type *t = typeName_(), *te = vecElemOf(t);
    VecX* x = vecOperand(a);
    if (!te || t->size() / te->size() != x->n)
      cError(l, "%s has not the %u lanes of %s", tn(t), x->n, tn(a->ty));
    return vecValue(vecNode(VEC_CAST, te, x), l);
  }
  Expr *b = operand(), *mask = nullptr;
  VecX *x = vecOperand(a, false, false), *y = nullptr, *m = nullptr;
  if (what == VEC_SHUFFLE) {
    mask = accept(T_COMMA) ? operand() : b;
    Type* me = vecElemOf(mask->ty);
    if (me->isFloat() || me->size() != et->size() || mask->ty->size() != a->ty->size() || (mask != b && b->ty->plain() != a->ty->plain()))
      cError(l, "a shuffle of %s by %s", tn(a->ty), tn(mask->ty));
    y = mask != b ? vecOperand(b, false, false) : nullptr;
    m = vecOperand(mask, false, false);
    return vecValue(vecNode(VEC_PICK, et, m, x, y), l);
  }
  // of vectors of any lengths, a list of constants
  if (vecElemOf(b->ty)->plain() != et->plain())
    cError(l, "a shuffle of %s and %s", tn(a->ty), tn(b->ty));
  y = vecOperand(b, false, false);
  Vec<Expr*> lanes;
  Vec<Stmt*> ss;
  for (const VecX* o : {x, y})
    for (Stmt* s : o->pre)
      ss.push(s);
  while (accept(T_COMMA)) {
    i64 i = constInt("a lane");
    if (i < -1 || i >= (i64)x->n + y->n)
      cError(l, "there is no lane %lld", (long long)i);
    i = i < 0 ? 0 : i;
    lanes.push(vecAt(i < x->n ? x : y, num((u64)(i < x->n ? i : i - x->n), tint, l), l));
  }
  Var* r = newVar(0, vecType(et, lanes.n * et->size(), l), l);
  ss.push(let(r, nullptr, l));
  for (u32 i = 0; i < lanes.n; i++)
    ss.push(store(index(vecLanes(nameOf(r, l), l), num(i, tint, l), l), lanes[i]));
  return vecMade(nullptr, ss, r, l);
}

}  // namespace rivr_c
