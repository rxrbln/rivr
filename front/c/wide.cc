// rivr - C/C++ front end: __int128, a structure of two 64-bit integers
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "parse_priv.h"

namespace rivr_c {

Type* CParser::wideType(bool sign, const Loc& l) {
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
  cs->size = 16;
  cs->align = T.wordBits() == 64 ? 16 : types.tu64->align();
  cs->state = 2;
  return t;
}

Var* CParser::wideVar(Expr* e, Vec<Stmt*>& ss) {
  Var* v = newVar(0, e->ty->plain(), e->loc);
  v->mem = e->ty->plain()->kind == Type::Struct;
  ss.push(let(v, e, e->loc));
  return v;
}

// e to be used several times (by copies): a constant itself, else a variable's name
Expr* CParser::kept(Expr* e, Vec<Stmt*>& ss) { return e->k == EK::Int ? e : nameOf(wideVar(e, ss), e->loc); }

// the words of a value of integer type, evaluated once
CParser::Words CParser::wideWords(Expr* e, Vec<Stmt*>& ss) {
  Loc l = e->loc;
  if (wideOf(e->ty)) {
    if (e->k == EK::Name && e->var && e->var->global)
      if (Expr* c = wideConst(e))
        e = c;
    // a literal, a word left out is 0
    auto word = [&](u32 i) { return i < e->args.n && e->args[i] ? e->args[i] : num(0, types.tu64, l); };
    if (e->k == EK::StructLit && word(0)->k == EK::Int && word(1)->k == EK::Int)
      return Words{word(T.bigEndian), word(!T.bigEndian)};
    Var* v = wideVar(rv(e), ss);
    u64 lo = T.bigEndian ? 8 : 0;
    return Words{kept(field(nameOf(v, l), types.tu64, lo, l), ss), kept(field(nameOf(v, l), types.tu64, 8 - lo, l), ss)};
  }
  e = isPtr(e->ty) ? cast(e, tuintptr()) : promote(e);
  if (e->ty->isFloat())
    return floatWords(e->ty->bits < 32 ? cast(e, types.tf32) : e, ss);
  if (!e->ty->isInt())
    cError(l, "cannot convert %s to __int128", tn(e->ty));
  bool sign = e->ty->sign;
  Expr *lo = kept(cast(e, types.tu64), ss), *hi = num(0, types.tu64, l);
  if (sign && lo->k == EK::Int)
    hi = num((u64)((i64)lo->ival >> 63), types.tu64, l);
  else if (sign)
    hi = cast(mkBin(T_SHR, cast(A.make<Expr>(*lo), types.ti64), num(63, types.ti64, l), types.ti64, l), types.tu64);
  return Words{lo, kept(hi, ss)};
}

static Real pow2_64() { return Real::of((u64)1 << 32) * Real::of((u64)1 << 32); }

// a function of the runtime support (comp/wide.cc)
Expr* CParser::wideCall(const char* name, Vec<Expr*>& args, const Loc& l) {
  Sym s = strtab.intern(name);
  for (Func* f : m.funcs)
    if (f->name == s)
      return cxxCallDirectFn(f, args, l);
  cError(l, "floating point is not supported on target '%s'", T.name);
}

// the words of a floating-point value (6.3.1.4), each of its integer part's exact
CParser::Words CParser::floatWords(Expr* e, Vec<Stmt*>& ss) {
  Loc l = e->loc;
  Type *t = e->ty->plain(), *u = types.tu64;
  if (e->k == EK::Float) {
    Real v = fval(e);
    bool neg = v.neg;
    v.neg = false;
    u64 lo = v.trunc(), hi = (v / pow2_64()).trunc();
    return Words{num(neg ? 0 - lo : lo, u, l), num(neg ? 0 - hi - (lo != 0) : hi, u, l)};
  }
  auto get = [&](Var* v) { return nameOf(v, l); };
  Var* v = wideVar(e, ss);
  Var* neg = wideVar(cast(binary(T_LT, get(v), zero(t, l), l), u), ss);
  Var* a = wideVar(select(get(neg), unary(T_MINUS, get(v), l), get(v), l), ss);
  Var* hi = wideVar(cast(binary(T_STAR, get(a), fnum(Real::of((u64)1) / pow2_64(), t, l), l), u), ss);
  Var* lo = wideVar(cast(binary(T_MINUS, get(a), binary(T_STAR, cast(get(hi), t), fnum(pow2_64(), t, l), l), l), u), ss);
  // ~x + 1 for a negative value
  auto flip = [&](Var* w) { return binary(T_CARET, get(w), unary(T_MINUS, get(neg), l), l); };
  Expr* low = kept(binary(T_PLUS, flip(lo), get(neg), l), ss);
  Expr* carry = cast(binary(T_LT, A.make<Expr>(*low), get(neg), l), u);
  return Words{low, kept(binary(T_PLUS, flip(hi), carry, l), ss)};
}

Expr* CParser::wideToFloat(const Words& w, bool sign, Type* t, const Loc& l) {
  if (w.lo->k == EK::Int && w.hi->k == EK::Int) {
    u64 lo = w.lo->ival, hi = w.hi->ival;
    bool neg = sign && (i64)hi < 0;
    if (neg) {
      hi = 0 - hi - (lo != 0);
      lo = 0 - lo;
    }
    Real v = Real::of(hi) * pow2_64() + Real::of(lo);
    v.neg = neg;
    return fnum(v, t->plain(), l);
  }
  // a format that holds each word, the sum rounded once
  if (t->bits > 64)
    return binary(T_PLUS, binary(T_STAR, cast(cast(w.hi, sign ? types.ti64 : types.tu64), t), fnum(pow2_64(), t, l), l), cast(w.lo, t), l);
  Vec<Expr*> args;
  args.push(w.lo);
  args.push(w.hi);
  args.push(num(sign, types.tu32, l));
  return cast(wideCall(t->bits == 32 ? "__rv_ti_to_f32" : "__rv_ti_to_f64", args, l), t);
}

// x to its quotient or remainder by y
void CParser::wideDivide(bool rem, bool sign, Words& x, const Words& y, Vec<Stmt*>& ss, const Loc& l, bool& noConst) {
  Type* u = types.tu64;
  bool overflow = sign && x.lo->k == EK::Int && x.hi->k == EK::Int && y.lo->k == EK::Int && y.hi->k == EK::Int &&
                  !x.lo->ival && x.hi->ival == (u64)1 << 63 && y.lo->ival == ~0ull && y.hi->ival == ~0ull;
  noConst |= overflow && cxx && !m.wrapv;
  if (x.lo->k == EK::Int && x.hi->k == EK::Int && y.lo->k == EK::Int && y.hi->k == EK::Int && (y.lo->ival | y.hi->ival)) {
    u64 n[2] = {x.lo->ival, x.hi->ival}, d[2] = {y.lo->ival, y.hi->ival}, r[2] = {0, 0};
    auto negate = [](u64* v) {
      v[1] = 0 - v[1] - (v[0] != 0);
      v[0] = 0 - v[0];
    };
    bool nn = sign && n[1] >> 63, dn = sign && d[1] >> 63;
    if (nn)
      negate(n);
    if (dn)
      negate(d);
    for (u32 i = 0; i < 128; i++) {
      bool over = r[1] >> 63;
      r[1] = r[1] << 1 | r[0] >> 63;
      r[0] = r[0] << 1 | n[1] >> 63;
      n[1] = n[1] << 1 | n[0] >> 63;
      n[0] <<= 1;
      if (over || r[1] > d[1] || (r[1] == d[1] && r[0] >= d[0])) {
        r[1] -= d[1] + (r[0] < d[0]);
        r[0] -= d[0];
        n[0] |= 1;
      }
    }
    u64* v = rem ? r : n;
    if (rem ? nn : nn != dn)
      negate(v);
    x = Words{num(v[0], u, l), num(v[1], u, l)};
    return;
  }
  Var* h = newVar(0, u, l);
  h->mem = true;
  ss.push(let(h, nullptr, l));
  Vec<Expr*> args;
  args.push(addrOf(nameOf(h, l), types.ptr(u)));
  for (Expr* e : {x.lo, x.hi, y.lo, y.hi})
    args.push(e);
  args.push(num(rem | sign << 1, types.tu32, l));
  x.lo = kept(wideCall("__rv_divti", args, l), ss);
  x.hi = nameOf(h, l);
}

Expr* CParser::wideOfWords(Type* t, Expr* lo, Expr* hi, Vec<Stmt*>& ss, const Loc& l) {
  if (lo->k == EK::Int && hi->k == EK::Int && !ss.n) {
    Expr* x = zero(t->plain(), l);
    x->args[T.bigEndian] = lo;
    x->args[!T.bigEndian] = hi;
    return x;
  }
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
  Vec<Stmt*> ss;
  Words w = wideWords(e, ss);
  Expr* x = wideOfWords(t, w.lo, w.hi, ss, e->loc);
  x->noConst |= e->noConst;
  return x;
}

// the constant value of e, null for none
Expr* CParser::wideConst(Expr* e) {
  if (e->noConst)
    return nullptr;
  if (e->k == EK::StructLit)
    return e;
  if (e->k == EK::Name && e->var && e->var->global && !e->var->replaceable && !e->ty->vol)
    if (Expr* v = value(e->var); v && !v->noConst && v->k == EK::StructLit)
      return v;
  Expr* x = zero(e->ty->plain(), e->loc);
  for (u32 i = 0; i < x->args.n; i++) {
    i64 v;
    if (!evalInt(field(e, types.tu64, i * 8, e->loc), v))
      return nullptr;
    x->args[i] = num((u64)v, types.tu64, e->loc);
  }
  return x;
}

// e as no constant, which no operator folds either
Expr* CParser::notConst(Expr* e) {
  Vec<Stmt*> none;
  e = seq(none, e);
  e->noConst = true;
  return e;
}

Expr* CParser::fromWide(Expr* e, Type* t) {
  if (!isScalar(t))
    cError(e->loc, "cannot convert __int128");
  Vec<Stmt*> ss;
  Words w = wideWords(e, ss);
  if (t->isFloat()) {
    Expr* x = wideToFloat(w, wideOf(e->ty) == 1, t, e->loc);
    x = ss.n ? seq(ss, x) : x;
    return e->noConst ? notConst(x) : x;
  }
  Expr* x = t->kind == Type::Bool ? isTrue(binary(T_PIPE, w.lo, w.hi, e->loc)) : cast(w.lo, t);
  x = ss.n ? seq(ss, x) : x;
  return e->noConst ? notConst(x) : x;
}

Expr* CParser::wideUnary(Tok op, Expr* e, const Loc& l) {
  if (op == T_BANG)
    return cast(unary(T_BANG, isTrue(e), l), cxx ? types.tbool : tint);
  return op == T_MINUS ? wideBinary(T_MINUS, num(0, tint, l), e, l) : wideBinary(T_CARET, e, num(~0ull, tint, l), l);
}

Expr* CParser::wideBinary(Tok op, Expr* a, Expr* b, const Loc& l) {
  Type* u = types.tu64;
  bool sh = op == T_SHL || op == T_SHR;
  if (sh && !wideOf(a->ty))
    return binary(op, a, cast(b, tuint), l);
  // unsigned if an operand is unsigned __int128, whose values all other types' do not reach
  bool sign = wideOf(a->ty) != 2 && (sh || wideOf(b->ty) != 2);
  Vec<Stmt*> ss;
  Words x = wideWords(a, ss), y = wideWords(b, ss);
  bool noConst = a->noConst || b->noConst ||
                 (sh && y.lo->k == EK::Int && y.hi->k == EK::Int && (y.hi->ival || y.lo->ival >= 128));
  auto get = [&](Expr* e) { return A.make<Expr>(*e); };
  // constant operands give a constant, also where there is no function for variables
  auto op2 = [&](Tok o, Expr* p, Expr* q, Type* t) {
    return p->k == EK::Int && q->k == EK::Int ? cast(binary(o, p, q, l), t) : mkBin(o, p, q, t, l);
  };
  auto bin = [&](Tok o, Expr* p, Expr* q) { return op2(o, p, q, u); };
  auto rel = [&](Tok o, Expr* p, Expr* q) { return op2(o, p, q, types.tbool); };
  auto k = [&](u64 v) { return num(v, u, l); };
  auto result = [&](Expr* e) {
    e = ss.n ? seq(ss, e) : e;
    return noConst ? notConst(e) : e;
  };
  Expr *lo = nullptr, *hi = nullptr;
  switch (op) {
  case T_SLASH:
  case T_PERCENT:
    wideDivide(op == T_PERCENT, sign, x, y, ss, l, noConst);
    lo = x.lo;
    hi = x.hi;
    break;
  case T_EQ:
  case T_NE: {
    Expr* d = bin(T_PIPE, bin(T_CARET, get(x.lo), get(y.lo)), bin(T_CARET, get(x.hi), get(y.hi)));
    return result(cast(rel(op, d, k(0)), cxx ? types.tbool : tint));
  }
  case T_LT:
  case T_GT:
  case T_LE:
  case T_GE: {
    // x < y, y < x and their negations
    if (op == T_GT || op == T_LE)
      std::swap(x, y);
    Type* ht = sign ? types.ti64 : u;
    Expr* less = rel(T_OROR, rel(T_LT, cast(get(x.hi), ht), cast(get(y.hi), ht)),
                     rel(T_ANDAND, rel(T_EQ, get(x.hi), get(y.hi)), rel(T_LT, get(x.lo), get(y.lo))));
    if (op == T_LE || op == T_GE)
      less = unary(T_BANG, less, l);
    return result(cast(less, cxx ? types.tbool : tint));
  }
  case T_AMP:
  case T_PIPE:
  case T_CARET:
    lo = bin(op, get(x.lo), get(y.lo));
    hi = bin(op, get(x.hi), get(y.hi));
    break;
  case T_PLUS: {
    Expr* s = kept(bin(op, get(x.lo), get(y.lo)), ss);
    lo = get(s);
    hi = bin(op, bin(op, get(x.hi), get(y.hi)), cast(rel(T_LT, get(s), get(x.lo)), u));
    break;
  }
  case T_MINUS:
    lo = bin(op, get(x.lo), get(y.lo));
    hi = bin(op, bin(op, get(x.hi), get(y.hi)), cast(rel(T_LT, get(x.lo), get(y.lo)), u));
    break;
  case T_STAR: {
    Expr* high;
    if (u64 h; x.lo->k == EK::Int && y.lo->k == EK::Int) {
      mulWide(x.lo->ival, y.lo->ival, &h);
      high = k(h);
    } else {
      Vec<Expr*> args;
      args.push(get(x.lo));
      args.push(get(y.lo));
      high = mk(EK::Call, u, l);
      high->builtin = BI_UMULH;
      high->args = A.slice(args);
    }
    lo = bin(op, get(x.lo), get(y.lo));
    hi = bin(T_PLUS, high, bin(T_PLUS, bin(op, get(x.lo), get(y.hi)), bin(op, get(x.hi), get(y.lo))));
    break;
  }
  case T_SHL:
  case T_SHR: {
    // n = 64 * far + m; the bits between the words move by 1 and 63 - m, as m may be 0
    bool left = op == T_SHL;
    Type* ht = sign && !left ? types.ti64 : u;
    Expr *from = left ? x.lo : x.hi, *to = left ? x.hi : x.lo;
    auto m = [&](Type* t) { return cast(bin(T_AMP, get(y.lo), k(63)), t); };
    Expr* moved = op2(op, cast(get(from), ht), m(ht), ht);
    Expr* between = bin(left ? T_SHR : T_SHL, bin(left ? T_SHR : T_SHL, get(from), k(1)), bin(T_CARET, m(u), k(63)));
    Expr* near = kept(bin(T_PIPE, bin(op, get(to), m(u)), between), ss);
    Expr* over = kept(cast(moved, u), ss);
    Expr* fill = sign && !left ? cast(op2(T_SHR, cast(get(from), ht), num(63, ht, l), ht), u) : k(0);
    Expr* far = kept(rel(T_NE, bin(T_AMP, get(y.lo), k(64)), k(0)), ss);
    Expr* first = select(get(far), fill, get(over), l);
    Expr* second = select(get(far), get(over), get(near), l);
    lo = left ? first : second;
    hi = left ? second : first;
    break;
  }
  default: cError(l, "invalid operands %s and %s", tn(a->ty), tn(b->ty));
  }
  bool known = lo->k == EK::Int && hi->k == EK::Int;
  for (Expr* e : {x.lo, x.hi, y.lo, y.hi})
    known &= e->k == EK::Int;
  if (known && sign && cxx && !m.wrapv) {
    u64 p = x.hi->ival, q = y.hi->ival, r = hi->ival;
    if (op == T_PLUS || op == T_MINUS) {
      noConst |= ((op == T_PLUS ? ~(p ^ q) : p ^ q) & (p ^ r)) >> 63;
    } else if (op == T_STAR && (y.lo->ival | q)) {  // a product that fits has x as its quotient by y
      Words back{lo, hi};
      wideDivide(false, true, back, y, ss, l, noConst);
      noConst |= back.lo->ival != x.lo->ival || back.hi->ival != p;
    }
  }
  Expr* r = wideOfWords(wideType(sign, l), lo, hi, ss, l);
  r->noConst |= noConst;
  return r;
}

}  // namespace rivr_c
