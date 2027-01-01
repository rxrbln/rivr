// rivr - C/C++ front end (constexpr evaluation)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "parse_priv.h"

namespace rivr_c {

bool CParser::lvAddress(Expr* e, Address& a) const {
  i64 i;
  switch (e->k) {
  case EK::Str:
    a.str = true;
    a.sym = e->sym;
    return true;
  case EK::Name:
    if (e->fn || !e->var->global || e->var->tls)
      return false;
    a.var = e->var;
    return true;
  case EK::Deref: return address(e->a, a);
  case EK::Field:
    if (isBits(e) || !(isPtr(e->a->ty) ? address(e->a, a) : lvAddress(e->a, a)))
      return false;
    a.off += (i64)e->ival;
    return true;
  case EK::Index:
    if (!(isPtr(e->a->ty) ? address(e->a, a) : lvAddress(e->a, a)) || !evalInt(e->b, i))
      return false;
    a.off += i * (i64)e->ty->size();
    return true;
  default: return false;
  }
}

// x op y where at least one is an address: integers are added and subtracted, the
// distance and order is of two in one object
bool CParser::foldAddresses(Tok op, const Address& x, const Address& y, Address& r) const {
  bool same = x.fn == y.fn && x.var == y.var && !x.str && !y.str;
  auto within = [](const Address& a) { return a.fn ? !a.fn->weak && !a.off : a.var && !a.var->weak && a.off >= 0 && (u64)a.off < a.var->ty->size(); };
  i64 d = x.off - y.off;
  switch (op) {
  case T_PLUS:
    if (x.any() && y.any())
      return false;
    r = x.any() ? x : y;
    r.off = x.off + y.off;
    return true;
  case T_MINUS:
    if (y.any() && !same)
      return false;
    r = y.any() ? Address() : x;
    r.off = d;
    return true;
  case T_EQ:
  case T_NE:
    if (same)
      r.off = (d == 0) == (op == T_EQ);
    else if (x.any() && y.any() ? within(x) && within(y) : truth(x.any() ? x : y) > 0 && !(x.any() ? y : x).off)
      r.off = op == T_NE;
    else
      return false;
    return true;
  case T_LT: r.off = d < 0; return same;
  case T_LE: r.off = d <= 0; return same;
  case T_GT: r.off = d > 0; return same;
  case T_GE: r.off = d >= 0; return same;
  default: return false;
  }
}

// the literal of a constexpr object, its member or element, null for others
const Expr* CParser::constObject(const Expr* e) const {
  if (cxx)
    return nullptr;
  if (e->k == EK::Name)
    return e->var && e->var->manifest ? e->var->value : nullptr;
  if ((e->k != EK::Field && e->k != EK::Index) || isPtr(e->a->ty))
    return nullptr;
  const Expr* o = constObject(e->a);
  i64 i;
  if (o && e->k == EK::Index)
    return o->k == EK::ArrayLit && evalInt(e->b, i) && i >= 0 && (u64)i < o->args.n ? o->args[(u32)i] : nullptr;
  if (!o || o->k != EK::StructLit)
    return nullptr;
  const StructDecl* d = o->ty->plain()->sd;
  for (u32 k = 0; k < o->args.n && k < d->fields.n; k++)
    if (d->fields[k].off == (u64)e->ival && d->fields[k].ty->plain() == e->ty->plain())
      return o->args[k];
  return nullptr;
}

// the constant value of e: an address of static storage plus an offset, or an integer
bool CParser::address(Expr* e, Address& a) const {
  if (e->noConst)
    return false;
  auto integer = [&](i64 v) { return a.off = v, true; };
  switch (e->k) {
  case EK::Str: return lvAddress(e, a);
  case EK::Int:
  case EK::Bool: return integer((i64)e->ival);
  case EK::Null: return true;
  case EK::AddrOf: return lvAddress(e->a, a);
  case EK::Name:
    if (e->fn) {
      a.fn = e->fn;
      return true;
    }
    return e->var && e->var->value && e->var->value->k == EK::Int && !(strictConst && !e->var->manifest) &&
           integer((i64)e->var->value->ival);
  case EK::Field: {
    const Expr* v = isBits(e) ? nullptr : constObject(e);
    return v && v->k == EK::Int && integer((i64)v->ival);
  }
  case EK::Index: {
    if (const Expr* v = constObject(e))
      return v->k == EK::Int && integer((i64)v->ival);
    Expr* base = e->a;
    while (base && (base->k == EK::AddrOf || base->k == EK::Cast))
      base = base->a;
    i64 idx = 0;
    if (!base || base->k != EK::Str || !evalInt(e->b, idx) || idx < 0)
      return false;
    std::string_view sv(strtab.str(base->sym), strtab.len(base->sym));
    if ((u64)idx > sv.size())
      return false;
    u8 ch = (u64)idx < sv.size() ? (u8)sv[(size_t)idx] : 0;
    return integer(e->ty && e->ty->plain()->sign ? (i64)(i8)ch : (i64)ch);
  }
  case EK::Cast: {
    Type* t = e->ty;
    if (t->isFloat() || e->a->ty->isFloat() || !isScalar(t) || !address(e->a, a))
      return false;
    if (t->kind == Type::Bool && e->a->ty->kind != Type::Bool) {
      i32 is = truth(a);
      a = {};
      return is >= 0 && integer(is);
    }
    if (a.any())
      return t->size() == types.ptrBytes;
    return integer((i64)wrap((u64)a.off, t));
  }
  case EK::Unary: {
    if (!address(e->a, a) || e->ty->isFloat() || e->a->ty->isFloat())
      return false;
    if (e->op == T_BANG) {
      i32 is = truth(a);
      a = {};
      return is >= 0 && integer(!is);
    }
    // (0 - the least value is no constant)
    if (u64 r; !a.any() && e->op == T_MINUS && isInt(e->ty))
      return foldInt(T_MINUS, 0, (u64)a.off, e->ty->plain(), r) && integer((i64)wrap(r, e->ty));
    return !a.any() && (e->op == T_MINUS || e->op == T_TILDE) && integer((i64)wrap(e->op == T_MINUS ? 0 - (u64)a.off : ~(u64)a.off, e->ty));
  }
  case EK::Binary: {
    Address x, y;
    if (e->ty->isFloat() || e->a->ty->isFloat() || !address(e->a, x))
      return false;
    if (e->op == T_ANDAND || e->op == T_OROR) {
      if (truth(x) < 0)
        return false;
      if (truth(x) == (e->op == T_OROR))
        return integer(truth(x));
      return address(e->b, y) && truth(y) >= 0 && integer(truth(y));
    }
    if (!address(e->b, y))
      return false;
    if (x.any() || y.any())
      return foldAddresses((Tok)e->op, x, y, a) && (!a.any() || e->ty->size() == types.ptrBytes);
    bool compares = e->op == T_EQ || e->op == T_NE || e->op == T_LT || e->op == T_LE || e->op == T_GT || e->op == T_GE;
    Type* t = compares ? e->a->ty->plain() : e->ty->plain();
    u64 r;
    if (!isInt(t))
      t = tuintptr();
    return foldInt((Tok)e->op, (u64)x.off, (u64)y.off, t, r) && integer((i64)(compares ? r : wrap(r, e->ty)));
  }
  case EK::If: {
    const Stmt* s = e->st;
    i64 c;
    if (!isScalar(e->ty) || !s || !s->e || !s->else_ || !evalInt(s->e, c))
      return false;
    s = c ? s->then_ : s->else_;
    return s->k == SK::Expr && s->e && address(s->e, a);
  }
  case EK::Call:
  case EK::Block: return cxx && const_cast<CParser*>(this)->cxxEvalInt(e, a.off);
  default: return false;
  }
}

// whether evaluating e does more than give a value; own: the variables of its blocks
bool CParser::hasEffects(const Expr* e, Vec<const Var*>& own) {
  auto stmt = [&](auto& self, const Stmt* s) -> bool {
    if (!s)
      return false;
    switch (s->k) {
    case SK::Let: own.push(s->var); return hasEffects(s->e, own);
    case SK::Expr: return hasEffects(s->e, own);
    case SK::Assign: {
      const Expr* l = s->lhs;
      while (l && l->k == EK::Field)
        l = l->a;
      bool local = false;
      for (const Var* v : own)
        local |= l && l->k == EK::Name && l->var == v;
      return !local || hasEffects(s->e, own);
    }
    case SK::If: return hasEffects(s->e, own) || self(self, s->then_) || self(self, s->else_);
    case SK::Block:
      for (const Stmt* x : s->body)
        if (self(self, x))
          return true;
      return false;
    default: return true;
    }
  };
  if (!e)
    return false;
  if (e->ty && e->ty->anyVol())
    return true;
  switch (e->k) {
  case EK::Block:
  case EK::If: return stmt(stmt, e->st);
  case EK::Call:
  case EK::Switch: return true;
  case EK::Binary:
  case EK::Index: return hasEffects(e->a, own) || hasEffects(e->b, own);
  case EK::ArrayLit:
  case EK::StructLit:
    for (const Expr* x : e->args)
      if (hasEffects(x, own))
        return true;
    return false;
  default: return hasEffects(e->a, own);
  }
}

bool CParser::evalInt(Expr* e, i64& v) const {
  Address a;
  if (e->ty && e->ty->isFloat())
    return false;
  if (!address(e, a) || a.any())
    return false;
  v = a.off;
  return true;
}

// the variables of statements that are run on their own
struct CParser::ConstVars : CSaved {
  struct Seen {
    Var* v;
    u32 id;
    bool global, mem, own;
  };
  Vec<Seen> all;
  bool known = true;  // no others than constants
  bool ok = true;
  ConstVars() {
    undo = [](CSaved* s) { ((ConstVars*)s)->restore(); };
  }
  Seen& see(Var* v) {
    if (v->id >= all.n || all[v->id].v != v) {
      all.push(Seen{v, v->id, v->global, v->mem, false});
      v->id = all.n - 1;
    }
    return all[v->id];
  }
  void expr(const Expr* e) {
    if (!e)
      return;
    ok &= !e->noConst && !(e->k == EK::Call && e->builtin == BI_SRET_ADDR);
    if (e->k == EK::Name && !e->fn && e->var && !e->var->global)
      see(e->var);
    expr(e->a);
    if (e->k == EK::Binary || e->k == EK::Index)
      expr(e->b);
    if (e->k == EK::Block || e->k == EK::If || e->k == EK::Switch)
      stmt(e->st);
    for (const Expr* x : e->args)
      expr(x);
  }
  void stmt(const Stmt* s) {
    if (!s)
      return;
    if (s->k == SK::Let && s->var && !s->var->global)
      see(s->var).own = true;
    expr(s->e);
    expr(s->lhs);
    stmt(s->then_);
    stmt(s->else_);
    if (s->k == SK::Block)
      for (const Stmt* x : s->body)
        stmt(x);
    if (s->k == SK::Switch)
      for (const Case& c : s->cases)
        stmt(c.body);
    ok &= s->k <= SK::Defer;
  }
  // those of the function around are objects of which only constants are known
  void take(Func& f) {
    for (Seen& s : all)
      if (s.own) {
        s.v->id = f.vars.n;
        f.vars.push(s.v);
      } else {
        known &= s.v->value != nullptr;
        s.v->global = s.v->mem = true;
      }
  }
  void restore() {
    for (const Seen& s : all) {
      s.v->id = s.id;
      s.v->global = s.global;
      s.v->mem = s.mem;
    }
    all.reset();
  }
  ~ConstVars() {
    restore();
    cSaved = up;
  }
};

Expr* CParser::value(Var* v) {
  if (v->value)
    return v->value;
  if (v->mut)
    return nullptr;
  const Extern* x = v->pub ? ext(v->name) : nullptr;
  return v->decl ? v->decl->e : x && x->var == v ? x->init
                                                 : nullptr;
}

void CParser::define(Func* f) {
  for (u32 i = 0; manifest && i < cxxPendingBodies.n; i++)
    if (cxxPendingBodies[i]->fn == f)
      return cxxDefineBody(cxxPendingBodies[i]);
  for (u32 i = 0; manifest && i < cxxEndBodies.n; i++)
    if (cxxEndBodies[i]->fn == f)
      return cxxDefineBody(cxxEndBodies[i]);
}

// the literal of an object's bytes, null if it has none; those not zero that it
// has are counted in 'has'
Expr* CParser::cxxLiteral(const ConstData& d, Type* t, u64 at, const Loc& l, u32& has) {
  t = t->unqual();
  const u64 size = t->size();
  auto count = [&] {
    u32 n = 0;
    for (u64 k = at; k < at + size; k++)
      n += d.data[(u32)k] != 0;
    for (const ConstData::Ref& r : d.refs)
      n += r.off >= at && r.off < at + size;
    return n;
  };
  Vec<Expr*> es;
  if (t->kind == Type::Struct && t->sd->isUnion) {
    // any member with all of them, whichever is the active one
    es.resize(t->sd->fields.n);
    bool any = !es.n;
    for (u32 k = 0; k < es.n && !any; k++) {
      u32 n = 0;
      Expr* x = cxxLiteral(d, t->sd->fields[k].ty, at, l, n);
      any = x && n == count();
      es[k] = any ? x : nullptr;
    }
    if (!any)
      return nullptr;
    has += count();
    Expr* e = mk(EK::StructLit, t, l);
    e->args = A.slice(es);
    return e;
  }
  if (t->kind == Type::Array || t->kind == Type::Struct) {
    const bool arr = t->kind == Type::Array;
    for (u32 k = 0, n = arr ? (u32)t->len : t->sd->fields.n; k < n; k++) {
      es.push(cxxLiteral(d, arr ? t->elem : t->sd->fields[k].ty, at + (arr ? k * t->elem->size() : t->sd->fields[k].off), l, has));
      if (!es.back())
        return nullptr;
    }
    Expr* e = mk(arr ? EK::ArrayLit : EK::StructLit, t, l);
    e->args = A.slice(es);
    return e;
  }
  has += count();
  for (const ConstData::Ref& r : d.refs)
    if (r.off < at + size && r.off + types.ptrBytes > at) {
      if (r.off != at || size != types.ptrBytes || t->isFloat())
        return nullptr;
      Expr* e = mk(EK::Addr, t, l);
      e->fn = r.fn;
      if (!r.fn)
        e->var = r.var;
      e->sym = r.sym;
      e->ival = (u64)r.addend;
      return e;
    }
  const bool extended = t->isFloat() && t->bits > 64;
  if (size > 8 && !extended)
    return nullptr;
  u64 v = 0, high = 0;
  for (u32 k = 0; k < size; k++) {
    const u32 b = extended ? realByte(T.longDouble, (u32)size, k, T.bigEndian) : T.bigEndian ? (u32)size - 1 - k
                                                                                             : k;
    (b < 8 ? v : high) |= (u64)d.data[(u32)at + k] << (8 * (b % 8));
  }
  if (!t->isFloat())
    return num(t->isInt() ? wrap(v, t) : v, t, l);
  Expr* e = mk(EK::Float, t, l);
  e->ival = v;
  e->sym = high ? strtab.intern((const char*)&high, sizeof high) : 0;
  return e;
}

// what the statements since 'from', which only write the global to, give it
Expr* CParser::cxxEval(const Vec<Stmt*>& ss, u32 from, Var& to, const Loc& l) {
  Func f;
  f.name = to.name;
  f.loc = l;
  f.ret = types.tvoid;
  f.ty = types.fn(f.ret, Vec<Type*>());
  f.cxx = f.checked = true;
  f.body = mkS(SK::Block, l);
  Vec<Stmt*> body;
  for (u32 k = from; k < ss.n; k++)
    body.push(ss[k]);
  f.body->body = A.slice(body);
  ConstVars vars;
  vars.stmt(f.body);
  vars.take(f);
  if (!vars.ok || (!manifest && !vars.known))
    return nullptr;
  if (!constants)
    constants = newConstEval(m, T, *this);
  ConstData d;
  u32 has = 0;
  return constants->run(f, to, manifest, manifest ? 1 << 25 : 100000, d) ? cxxLiteral(d, to.ty, 0, l, has) : nullptr;
}

Expr* CParser::cxxEvalTo(Vec<Stmt*>& ss, Expr* e) {
  Var to;
  to.name = strtab.intern("constant");
  to.ty = e->ty->unqual();
  to.global = to.mem = to.mut = true;
  ss.push(store(nameOf(&to, e->loc), e));
  return cxxEval(ss, 0, to, e->loc);
}

bool CParser::cxxEvalInt(Expr* e, i64& v) {
  Vec<Stmt*> ss;
  Expr* r = cxxEvalTo(ss, e);
  if (!r || r->k != EK::Int)
    return false;
  v = (i64)r->ival;
  return true;
}

// the constexpr variable v, which the statements since 'from' initialize, gets
// its literal; whether the object can be that from the start on
bool CParser::cxxConstVar(Var* v, const Vec<Stmt*>& ss, u32 from) {
  if (v->value || v->tls || cxxHasMutable(v->ty->plain()))
    return v->value;
  SaveVal<bool> strict(manifest, true);
  if (v->global) {
    v->value = cxxEval(ss, from, *v, v->loc);
  } else {
    Vec<Stmt*> own;
    for (u32 k = from; k < ss.n; k++)
      own.push(ss[k]);
    v->value = cxxEvalTo(own, nameOf(v, v->loc));
  }
  if (!v->value)
    cError(v->loc, "the initializer of the constexpr variable '%s' has to be constant", S(v->name));
  if (!v->value || !cxxTrivial(v->ty->plain(), TrivDtor))
    return false;
  v->mut = false;
  if (v->decl)
    v->decl->e = v->value;
  return true;
}

}  // namespace rivr_c
