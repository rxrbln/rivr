// rivr - C/C++ front end: __int128 on 64-bit targets, a structure of two words
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "parse_priv.h"

namespace rivr_c {

Type* CParser::wideType(bool sign, const Loc& l) {
  if (types.ptrBytes != 8)
    cError(l, "__int128 is not supported on target '%s'", T.name);
  Type*& t = wideTypes[sign];
  if (t)
    return t;
  CStruct* cs = A.make<CStruct>();
  cs->name = strtab.intern(sign ? "__int128" : "unsigned __int128");
  cs->loc = l;
  cs->wide = sign ? 1 : 2;
  t = types.A.make<Type>();
  t->kind = Type::Struct;
  t->sd = cs;
  cs->ty = t;
  Vec<Field> fs;
  for (u32 i = 0; i < 2; i++) {
    Field f;
    f.name = strtab.intern((i == 0) == T.bigEndian ? "__hi" : "__lo");
    f.ty = types.tu64;
    f.off = i * 8;
    fs.push(f);
    Member_ m;
    m.name = f.name;
    m.loc = l;
    m.ty = f.ty;
    m.off = f.off;
    m.field = (i32)i;
    cs->members.push(m);
  }
  cs->fields = A.slice(fs);
  cs->size = cs->align = 16;
  cs->state = 2;
  return t;
}

Var* CParser::wideVar(Expr* e, Vec<Stmt*>& ss) {
  Var* v = newVar(0, e->ty->plain(), e->loc);
  v->mem = e->ty->plain()->kind == Type::Struct;
  ss.push(let(v, e, e->loc));
  return v;
}

// the words of a value of integer type, evaluated once
CParser::Words CParser::wideWords(Expr* e, Vec<Stmt*>& ss) {
  Loc l = e->loc;
  if (wideOf(e->ty)) {
    Var* v = wideVar(rv(e), ss);
    u64 lo = T.bigEndian ? 8 : 0;
    return Words{wideVar(field(nameOf(v, l), types.tu64, lo, l), ss), wideVar(field(nameOf(v, l), types.tu64, 8 - lo, l), ss)};
  }
  e = isPtr(e->ty) ? cast(e, tuintptr()) : promote(e);
  if (e->ty->isFloat())
    cError(l, "conversions between __int128 and floating point are not supported yet");
  if (!e->ty->isInt())
    cError(l, "cannot convert %s to __int128", tn(e->ty));
  bool sign = e->ty->sign;
  Var* lo = wideVar(cast(e, types.tu64), ss);
  Expr* hi = num(0, types.tu64, l);
  if (sign)
    hi = cast(mkBin(T_SHR, cast(nameOf(lo, l), types.ti64), num(63, types.ti64, l), types.ti64, l), types.tu64);
  return Words{lo, wideVar(hi, ss)};
}

Expr* CParser::wideOfWords(Type* t, Expr* lo, Expr* hi, Vec<Stmt*>& ss, const Loc& l) {
  Var* v = newVar(0, t->plain(), l);
  v->mem = true;
  ss.push(let(v, nullptr, l));
  u64 off = T.bigEndian ? 8 : 0;
  ss.push(store(field(nameOf(v, l), types.tu64, off, l), lo));
  ss.push(store(field(nameOf(v, l), types.tu64, 8 - off, l), hi));
  return seq(ss, nameOf(v, l));
}

// e as the __int128 type t (6.3.1.3)
Expr* CParser::toWide(Expr* e, Type* t) {
  e = rv(e);
  if (e->ty->plain() == t->plain())
    return e;
  if (e->k == EK::Int) {
    Expr* x = zero(t->plain(), e->loc);
    bool neg = e->ty->isInt() && e->ty->plain()->sign && (i64)e->ival < 0;
    x->args[T.bigEndian] = num(e->ival, types.tu64, e->loc);
    x->args[!T.bigEndian] = num(neg ? ~0ull : 0, types.tu64, e->loc);
    return x;
  }
  Vec<Stmt*> ss;
  Words w = wideWords(e, ss);
  return wideOfWords(t, nameOf(w.lo, e->loc), nameOf(w.hi, e->loc), ss, e->loc);
}

// the constant value of e, null for none
Expr* CParser::wideConst(Expr* e) {
  if (e->k == EK::StructLit)
    return e;
  Expr* x = zero(e->ty->plain(), e->loc);
  for (u32 i = 0; i < x->args.n; i++) {
    i64 v;
    if (!evalInt(field(e, types.tu64, i * 8, e->loc), v))
      return nullptr;
    x->args[i] = num((u64)v, types.tu64, e->loc);
  }
  return x;
}

Expr* CParser::fromWide(Expr* e, Type* t) {
  if (!isScalar(t) || t->isFloat())
    cError(e->loc, t->isFloat() ? "conversions between __int128 and floating point are not supported yet" : "cannot convert __int128");
  Vec<Stmt*> ss;
  Words w = wideWords(e, ss);
  Expr* lo = nameOf(w.lo, e->loc);
  return seq(ss, t->kind == Type::Bool ? isTrue(mkBin(T_PIPE, lo, nameOf(w.hi, e->loc), types.tu64, e->loc)) : cast(lo, t));
}

Expr* CParser::wideUnary(Tok op, Expr* e, const Loc& l) {
  if (op == T_BANG)
    return cast(unary(T_BANG, isTrue(e), l), cxx ? types.tbool : types.ti32);
  return op == T_MINUS ? wideBinary(T_MINUS, num(0, types.ti32, l), e, l) : wideBinary(T_CARET, e, num(~0ull, types.ti32, l), l);
}

Expr* CParser::wideBinary(Tok op, Expr* a, Expr* b, const Loc& l) {
  Type* u = types.tu64;
  bool sh = op == T_SHL || op == T_SHR;
  if (sh && !wideOf(a->ty))
    return binary(op, a, cast(b, types.tu32), l);
  if (op == T_SLASH || op == T_PERCENT)
    cError(l, "the division of __int128 is not supported yet");
  // unsigned if an operand is unsigned __int128, whose values all other types' do not reach
  bool sign = wideOf(a->ty) != 2 && (sh || wideOf(b->ty) != 2);
  Vec<Stmt*> ss;
  Words x = wideWords(a, ss), y = wideWords(b, ss);
  auto get = [&](Var* v) { return nameOf(v, l); };
  auto bin = [&](Tok o, Expr* p, Expr* q) { return mkBin(o, p, q, u, l); };
  auto rel = [&](Tok o, Expr* p, Expr* q) { return mkBin(o, p, q, types.tbool, l); };
  auto k = [&](u64 v) { return num(v, u, l); };
  Expr *lo = nullptr, *hi = nullptr;
  switch (op) {
  case T_EQ:
  case T_NE: {
    Expr* d = bin(T_PIPE, bin(T_CARET, get(x.lo), get(y.lo)), bin(T_CARET, get(x.hi), get(y.hi)));
    return seq(ss, cast(rel(op, d, k(0)), cxx ? types.tbool : types.ti32));
  }
  case T_LT:
  case T_GT:
  case T_LE:
  case T_GE: {
    // x < y, y < x and their negations
    if (op == T_GT || op == T_LE)
      std::swap(x, y);
    Type* ht = sign ? types.ti64 : u;
    Expr* less = mkBin(T_OROR, rel(T_LT, cast(get(x.hi), ht), cast(get(y.hi), ht)),
                       mkBin(T_ANDAND, rel(T_EQ, get(x.hi), get(y.hi)), rel(T_LT, get(x.lo), get(y.lo)), types.tbool, l), types.tbool, l);
    if (op == T_LE || op == T_GE)
      less = unary(T_BANG, less, l);
    return seq(ss, cast(less, cxx ? types.tbool : types.ti32));
  }
  case T_AMP:
  case T_PIPE:
  case T_CARET:
    lo = bin(op, get(x.lo), get(y.lo));
    hi = bin(op, get(x.hi), get(y.hi));
    break;
  case T_PLUS: {
    Var* s = wideVar(bin(op, get(x.lo), get(y.lo)), ss);
    lo = get(s);
    hi = bin(op, bin(op, get(x.hi), get(y.hi)), cast(rel(T_LT, get(s), get(x.lo)), u));
    break;
  }
  case T_MINUS:
    lo = bin(op, get(x.lo), get(y.lo));
    hi = bin(op, bin(op, get(x.hi), get(y.hi)), cast(rel(T_LT, get(x.lo), get(y.lo)), u));
    break;
  case T_STAR: {
    Vec<Expr*> args;
    args.push(get(x.lo));
    args.push(get(y.lo));
    Expr* high = mk(EK::Call, u, l);
    high->builtin = BI_UMULH;
    high->args = A.slice(args);
    lo = bin(op, get(x.lo), get(y.lo));
    hi = bin(T_PLUS, high, bin(T_PLUS, bin(op, get(x.lo), get(y.hi)), bin(op, get(x.hi), get(y.lo))));
    break;
  }
  case T_SHL:
  case T_SHR: {
    // n = 64 * far + m; the bits between the words move by 1 and 63 - m, as m may be 0
    bool left = op == T_SHL;
    Type* ht = sign && !left ? types.ti64 : u;
    Var *from = left ? x.lo : x.hi, *to = left ? x.hi : x.lo;
    auto m = [&](Type* t) { return cast(bin(T_AMP, get(y.lo), k(63)), t); };
    Expr* moved = mkBin(op, cast(get(from), ht), m(ht), ht, l);
    Expr* between = bin(left ? T_SHR : T_SHL, bin(left ? T_SHR : T_SHL, get(from), k(1)), bin(T_CARET, m(u), k(63)));
    Var* near = wideVar(bin(T_PIPE, bin(op, get(to), m(u)), between), ss);
    Var* over = wideVar(cast(moved, u), ss);
    Expr* fill = sign && !left ? cast(mkBin(T_SHR, cast(get(from), ht), num(63, ht, l), ht, l), u) : k(0);
    Var* far = wideVar(rel(T_NE, bin(T_AMP, get(y.lo), k(64)), k(0)), ss);
    Expr* first = select(get(far), fill, get(over), l);
    Expr* second = select(get(far), get(over), get(near), l);
    lo = left ? first : second;
    hi = left ? second : first;
    break;
  }
  default: cError(l, "invalid operands %s and %s", tn(a->ty), tn(b->ty));
  }
  return wideOfWords(wideType(sign, l), lo, hi, ss, l);
}

}  // namespace rivr_c
