// rivr - C/C++ front end (expressions, casts, lambdas, overload resolution and ADL)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <cmath>
#include "parse_priv.h"

namespace rivr_c {

void CParser::members(CStruct* d, bool structPacked) {
  d->state = 1;
  d->pack = packHere();
  expect(T_LBRACE);
  while (!accept(T_RBRACE)) {
    if (key() == K__Static_assert) {
      staticAssert();
      continue;
    }
    if (accept(T_SEMI))
      continue;
    Spec sp;
    specifiers(sp);
    if (sp.store || sp.tls)
      cError(loc(), "a member has no storage class");
    if (accept(T_SEMI)) {
      if (sp.ty->kind == Type::Struct && std::string_view(S(sp.ty->sd->name)) == "anonymous") {
        Member_ x;
        x.ty = sp.ty;
        x.align = sp.align;
        x.packed = sp.packed;
        d->members.push(x);
      }
      continue;
    }
    do {
      Declor dc;
      if (k() != T_COLON)
        declarator(sp.ty, sp.cnst, dc);
      else
        dc.ty = sp.ty, dc.loc = loc();
      Member_ x;
      x.name = dc.name;
      x.loc = dc.loc;
      x.ty = dc.ty;
      x.rank = dc.ty == sp.ty || ((dc.ty->kind == Type::Ptr || dc.ty->kind == Type::Array) && dc.ty->elem->plain() == sp.ty->plain()) ? sp.rank : 0;
      x.isConst = dc.cnst;
      if (variablyModified(x.ty))
        cError(dc.loc, "the member '%s' has a type of variable length", S(x.name));
      if (accept(T_COLON)) {
        if (x.ty->atom)
          cError(dc.loc, "'_Atomic' bit-field is not allowed");
        i64 w = constInt("a bit-field's width");
        checkBitField(x.ty, w, x.name != 0, dc.loc);
        x.isBit = true;
        x.bits = (u32)w;
        if (!w) {
          d->members.push(x);
          continue;
        }
      }
      // a[0] may be anywhere (GNU C), a flexible array is the last member or one of a union
      bool flex = x.ty->kind == Type::Array && !x.ty->len, open = flex && toks[at - 2].k == T_LBRACK;
      d->zeros = std::max(d->zeros, (u8)(flex + open));
      Spec msp = sp;
      attributes(&msp);
      x.ty = vecOn(x.ty);
      needComplete(flex && !(open && !d->isUnion && !(k() == T_SEMI && k(1) == T_RBRACE)) ? x.ty->elem : x.ty, dc.loc);
      x.align = msp.align;
      x.packed = msp.packed;
      if (cxx && (k() == T_ASSIGN || k() == T_LBRACE)) {
        x.defInitTok = at;
        if (k() == T_LBRACE) {
          skipBraces();
        } else {
          at++;
          u32 nest = 0;
          while (at < toks.n && (nest || (k() != T_COMMA && k() != T_SEMI))) {
            if (!nest && k() == T_LT && at > 0 && toks[at - 1].k == T_IDENT) {
              u32 endGt = skipAngleBrackets(at);
              if (endGt > at && endGt < toks.n &&
                  (toks[endGt].k == T_LPAREN || toks[endGt].k == T_LBRACE || toks[endGt].k == C_DCOLON)) {
                at = endGt;
                continue;
              }
            }
            if (k() == T_LPAREN || k() == T_LBRACK || k() == T_LBRACE)
              nest++;
            else if (k() == T_RPAREN || k() == T_RBRACK || k() == T_RBRACE)
              nest--;
            at++;
          }
        }
        x.defInitEnd = at;
      }
      d->members.push(x);
    } while (accept(T_COMMA));
    expect(T_SEMI);
  }
  symSet.checkDups(d->members, [](const Member_& m) { cError(m.loc, "duplicate member '%s'", S(m.name)); });
  layoutStruct(d, structPacked);
  d->state = 2;
}

Expr* CParser::unary(Tok op, Expr* e, const Loc& l) {
  if (cxx)
    if (Expr* ov = cxxOperator(tokToOpName(op), &e, 1, l, op))
      return ov;
  if (vecElemOf(e->ty))
    return vecUnary(op, e, l);
  if (op == T_PLUS) {
    if (e->ty->kind == Type::Struct && !complexElemOf(e->ty) && !wideOf(e->ty))
      cError(l, "invalid operand %s", tn(e->ty));
    if (complexElemOf(e->ty) || wideOf(e->ty))
      return rv(e);
    e = promote(e);
    return cxx ? prvalue(e, e->ty) : e;
  }
  if (wideOf(e->ty))
    return wideUnary(op, e, l);
  if (Type* ce = complexElemOf(e->ty)) {
    if (op == T_BANG)
      return cast(mkBin(T_EQ, isTrue(e), num(0, types.tbool, l), types.tbool, l), cxx ? types.tbool : tint);
    if (op != T_MINUS && op != T_TILDE)
      cError(l, "invalid operand %s", tn(e->ty));
    Vec<Stmt*> ss;
    Expr *re, *im;
    if (!complexConst(e, ce, re, im)) {
      Var* tv = newVar(0, e->ty->unqual(), l);
      tv->mem = true;
      ss.push(let(tv, rv(e), l));
      re = field(nameOf(tv, l), ce, 0, l);
      im = field(nameOf(tv, l), ce, ce->size(), l);
    }
    if (op == T_MINUS)
      re = unary(T_MINUS, re, l);
    im = unary(T_MINUS, im, l);
    return complexOf(e->ty->plain(), re, im, ss, l);
  }
  e = op == T_BANG ? isTrue(e) : promote(e);
  if (op != T_BANG && (!e->ty->isNum() || e->ty->ed || (op == T_TILDE && e->ty->isFloat())))
    cError(l, "invalid operand %s", tn(e->ty));
  if (Type* bt = e->ty->unqual(); bt->id.width && op != T_BANG)
    return cast(unary(op, cast(e, bitIntIn(bt)), l), bt);
  Type* t = op == T_BANG ? types.tbool : e->ty->unqual();
  Type* boolRes = cxx ? types.tbool : tint;
  if (e->k == EK::Float)
    return fnum(-fval(e), t, l);
  u8 rank = op == T_BANG ? 0 : arithRank(t, e, e);
  const bool least = cxx && op == T_MINUS && t->sign && !m.wrapv && t->bits <= 64 && e->k == EK::Int && (i64)e->ival == INT64_MIN >> (64 - t->bits);
  if (e->k == EK::Int && !least) {
    u64 v = e->ival;
    Expr* n = num(op == T_MINUS ? 0 - v : op == T_TILDE ? ~v
                                                        : !v,
                  op == T_BANG ? boolRes : t, l);
    n->cRank = rank;
    return n;
  }
  Expr* x = mk(EK::Unary, t, l);
  x->op = op;
  x->a = e;
  x->cRank = rank;
  return op == T_BANG ? cast(x, boolRes) : x;
}

// a throw-expression
static bool isThrow(const Expr* e) {
  while (e && e->k == EK::Block && e->st && e->st->body.n)
    e = e->st->body[e->st->body.n - 1]->e;
  return e && e->k == EK::Call && e->fn && (std::string_view(S(e->fn->name)) == "__cxa_throw" || std::string_view(S(e->fn->name)) == "__cxa_rethrow");
}

// [conv.qual]/3: the cv-combined type of x and y, or at the top the composite pointer type
Type* CParser::cxxComposite(Type* x, Type* y, bool top) const {
  if (x == y)
    return x;
  if (x->kind == Type::Fn && y->kind == Type::Fn) {
    Type* f = fnQuals(x, x->id.quals & ~FQ_NOEXCEPT);
    return f == fnQuals(y, y->id.quals & ~FQ_NOEXCEPT) ? f : nullptr;
  }
  if (x->kind != Type::Ptr || y->kind != Type::Ptr || isNullptr(x) || isNullptr(y))
    return nullptr;
  Type *ex = types.unconst(x->elem)->unqual(), *ey = types.unconst(y->elem)->unqual(), *r = ex;
  bool cnst = x->elem->isConst() || y->elem->isConst(), vol = x->elem->vol || y->elem->vol || x->elem->id.vol || y->elem->id.vol;
  if (ex != ey) {
    r = cxxComposite(ex, ey, false);
    cnst |= r && (r != ex || r != ey);
    if (!r && top) {
      auto isVoid = [](Type* t) { return t->kind == Type::Void && !t->elem; };
      u64 off = 0;
      if (isVoid(ex) || isVoid(ey))
        r = types.tvoid;
      else if (ex->kind == Type::Struct && ey->kind == Type::Struct)
        r = baseOffset((CStruct*)ey->sd, (CStruct*)ex->sd, off)   ? ex
            : baseOffset((CStruct*)ex->sd, (CStruct*)ey->sd, off) ? ey
                                                                  : nullptr;
    }
  }
  return r ? types.ptr(full(vol ? volatOf(r) : r, cnst)) : nullptr;
}

// the type of a conditional's pointers x and y (C11 6.5.15p6): void * wins, the
// qualifiers of both; null for no such pair
Type* CParser::composite(Type* x, Type* y) {
  if (x->kind == Type::Fn && y->kind == Type::Fn)
    return noproto(x) ? y : x;
  if (x == y || x->kind != Type::Ptr || y->kind != Type::Ptr || x->elem->atom || y->elem->atom || isVla(x->elem) || isVla(y->elem))
    return nullptr;
  Type *ex = x->elem, *ey = y->elem, *px = ex->plain(), *py = ey->plain();
  Type* t = py->kind == Type::Void || (px->kind == Type::Array && !complete(px)) ? py : px;
  if (px != t && py != t)
    return nullptr;
  if (ex->vol || ey->vol)
    t = volatOf(t);
  return types.ptr(ex->isConst() || ey->isConst() ? types.constOf(t) : t);
}

Expr* CParser::select(Expr* c, Expr* a, Expr* b, const Loc& l) {
  if (cxx && vecElemOf(c->ty))
    return vecSelect(c, a, b, l);
  // [expr.cond]/2: the type and category of the operand that is no throw
  if (cxx && isThrow(a) != isThrow(b)) {
    Expr *&t = isThrow(a) ? a : b, *v = isThrow(a) ? b : a;
    if (v->ty->plain()->kind != Type::Void) {
      // a value that is not reached
      Var* none = newVar(strtab.internf("__none_%u", statics++), v->ty->unqual(), l);
      none->mem = true;
      Expr* d = nameOf(none, l);
      d->cXval = !isLval(v);
      d->cConst = v->cConst;
      Vec<Stmt*> ss;
      ss.push(exprStmt(t));
      ss.push(let(none, nullptr, l));
      t = seq(ss, d);
    }
  }
  if (cxx && isLval(a) && isLval(b) && a->cXval == b->cXval && a->ty->unqual() == b->ty->unqual() && !isBits(a) &&
      !isBits(b)) {
    Type* ut = a->ty->unqual();
    if (ut->kind != Type::Struct && ut->kind != Type::Array && !a->ty->atom && !b->ty->atom && !isVla(ut) &&
        !isFnType(ut)) {
      c = isTrue(c);
      Type* rt = full(a->ty->vol ? a->ty : b->ty, a->cConst || b->cConst);
      bool anyC = a->cConst || b->cConst;
      if (c->k == EK::Int) {
        Expr* r = c->ival ? a : b;
        if (r->ty == rt && r->cConst == anyC)
          return r;
      }
      Stmt* s = mkS(SK::If, l);
      s->e = c;
      s->then_ = exprStmt(a);
      s->else_ = exprStmt(b);
      s->ty = s->then_->ty = s->else_->ty = rt;
      s->then_->tail = s->else_->tail = true;
      Expr* r = mk(EK::If, rt, l);
      r->st = s;
      r->cXval = a->cXval;
      r->cConst = anyC;
      r->cRank = a->cRank;
      return r;
    }
    Type* pt = types.ptr(full(a->ty->vol ? a->ty : b->ty, a->cConst || b->cConst));
    Expr* p = select(c, retype(addrOf(a, types.ptr(a->ty)), pt), retype(addrOf(b, types.ptr(b->ty)), pt), l);
    Expr* d = deref(p, l);
    d->cXval = a->cXval;
    return d;
  }
  // [expr.cond]/4: the object of a derived class as its base's
  if (cxx && isLval(a) && isLval(b) && a->ty->plain()->kind == Type::Struct && b->ty->plain()->kind == Type::Struct) {
    auto part = [&](Expr* from, const Expr* to) {
      CStruct* base = (CStruct*)to->ty->plain()->sd;
      if (from->cXval != to->cXval || from->cConst > to->cConst || from->ty->unqual() == to->ty->unqual() || !isBaseOf(base, (CStruct*)from->ty->plain()->sd))
        return from;
      const bool cnst = from->cConst, xval = from->cXval;
      Expr* p = deref(cxxPartOf(addrOf(from, types.ptr(from->ty->unqual())), base, cnst, false, l), l);
      p->cConst = cnst;
      p->cXval = xval;
      return p;
    };
    Expr *pa = part(a, b), *pb = part(b, a);
    if (pa != a || pb != b)
      return select(c, pa, pb, l);
  }
  c = isTrue(c);
  bool known = c->k == EK::Int;
  if (known && !c->ival)
    unevalDepth++;
  a = rv(a);
  if (known && !c->ival)
    unevalDepth--;
  if (known && c->ival)
    unevalDepth++;
  b = rv(b);
  if (known && c->ival)
    unevalDepth--;
  if (const MemberPtrInfo *ma = findMemberPtr(a->ty), *mb = findMemberPtr(b->ty); ma || mb) {
    if (!ma || (mb && isBaseOf(ma->cls, mb->cls)))
      a = convert(a, b->ty, "conditional");
    else
      b = convert(b, a->ty, "conditional");
  }
  if (wideOf(a->ty) && b->ty->isFloat())
    a = cast(a, b->ty->unqual());
  else if (wideOf(b->ty) && a->ty->isFloat())
    b = cast(b, a->ty->unqual());
  if (u8 wa = wideOf(a->ty), wb = wideOf(b->ty); wa != wb && isInt(a->ty) + isInt(b->ty) + !!wa + !!wb == 2) {
    Type* w = wideType(wa != 2 && wb != 2, l);
    a = toWide(a, w);
    b = toWide(b, w);
  }
  Type *x = a->ty->unqual(), *y = b->ty->unqual(), *t;
  if (cxx && x == y && (x->isNum() || x->kind == Type::Bool)) {
    t = x;
  } else if ((x->isNum() || x->kind == Type::Bool) && (y->isNum() || y->kind == Type::Bool)) {
    a = promote(a);
    b = promote(b);
    if (a->ty->ed || b->ty->ed)
      cError(l, "the operands are %s and %s", tn(x), tn(y));
    t = common(a->ty, b->ty);
    u8 crk = arithRank(t, a, b);
    if (known && !c->ival)
      unevalDepth++;
    a = cast(a, t);
    if (known && !c->ival)
      unevalDepth--;
    if (known && c->ival)
      unevalDepth++;
    b = cast(b, t);
    if (known && c->ival)
      unevalDepth--;
    if (crk)
      a->cRank = b->cRank = crk;
  } else if (x->kind == Type::Void || y->kind == Type::Void) {
    t = types.tvoid;
  } else if (x->kind == Type::Struct || y->kind == Type::Struct) {
    if (x != y && cxx) {
      if (x->kind == Type::Struct)
        if (Expr* cv = cxxTryConvOp(a, y, false, l)) {
          a = cv;
          x = a->ty->unqual();
        }
      if (x != y && y->kind == Type::Struct)
        if (Expr* cv = cxxTryConvOp(b, x, false, l)) {
          b = cv;
          y = b->ty->unqual();
        }
      if (x != y && x->kind == Type::Struct)
        if (Expr* cv = cxxTryConvCtor(b, (CStruct*)x->sd, false, l)) {
          b = cv;
          y = b->ty->unqual();
        }
      if (x != y && y->kind == Type::Struct)
        if (Expr* cv = cxxTryConvCtor(a, (CStruct*)y->sd, false, l)) {
          a = cv;
          x = a->ty->unqual();
        }
      if (x == y) {
        bool anyC = a->cConst || b->cConst;
        if (isLval(a)) {
          Expr* pa = mk(EK::Cast, x, l);
          pa->a = a;
          a = pa;
        }
        if (isLval(b)) {
          Expr* pb = mk(EK::Cast, y, l);
          pb->a = b;
          b = pb;
        }
        a->cConst = b->cConst = anyC;
      }
    }
    if (x != y && cxx) {
      // [expr.cond]/6: classes by their conversions for the built-in operator
      Expr *na = a, *nb = b;
      bool some = false, all = true;
      for (Expr** o : {&na, &nb})
        if ((*o)->ty->kind == Type::Struct && !findMemberPtr((*o)->ty)) {
          Expr* v = cxxScalarOf(*o);
          some |= v != *o;
          all &= v != *o;
          *o = v;
        }
      if (some && all)
        return select(c, na, nb, l);
    }
    if (x != y)
      cError(l, "the operands are %s and %s", tn(x), tn(y));
    t = x;
  } else {
    // 6.5.15: a null constant takes the other type, void * wins
    t = isNullConst(a) || isNullConst(b) ? nullptr : cxx ? cxxComposite(x, y)
                                                         : composite(x, y);
    if (t)
      ;
    else
      t = isNullConst(a) ? y : isNullConst(b)                                    ? x
                           : y->kind == Type::Ptr && y->elem->kind == Type::Void ? y
                                                                                 : x;
    a = convert(a, t, "conditional");
    b = convert(b, t, "conditional");
  }
  if (c->k == EK::Int) {
    Expr* r = c->ival ? a : b;
    if (cxx && isLval(r) && t->kind != Type::Struct) {
      Expr* w = mk(EK::Cast, t, l);
      w->a = r;
      w->cRank = r->cRank;
      return w;
    }
    return r;
  }
  if (cxx && t->kind == Type::Struct) {
    CStruct* cs = (CStruct*)t->sd;
    if (cs->dtorFn)
      cxxEnsureFuncDefined(cs->dtorFn);
    if (cs->copyCtor || cs->moveCtor) {
      Vec<Stmt*> ss;
      Var* tmp = newVar(strtab.internf("__cond_%u", statics++), t, l);
      tmp->mem = true;
      ss.push(let(tmp, nullptr, l));
      // Use the same value category when eliding this temporary into an outer initializer.
      Vec<Stmt*> ts, es;
      Vec<Expr*> ta, ea;
      ta.push(a->k == EK::Cast && a->a && a->a->ty->plain() == t ? a->a : a);
      ea.push(b->k == EK::Cast && b->a && b->a->ty->plain() == t ? b->a : b);
      Vec<Expr*> arms;
      arms.push(ta[0]);
      arms.push(ea[0]);
      TempArgs* sel = A.make<TempArgs>();
      sel->args = A.slice(arms);
      sel->c = c;
      tempArgs.set(tmp->name, sel);
      cxxConstruct(cs, addrOf(nameOf(tmp, l), types.ptr(t)), ta, l, ts);
      cxxConstruct(cs, addrOf(nameOf(tmp, l), types.ptr(t)), ea, l, es);
      Stmt* tb = mkS(SK::Block, l);
      tb->body = A.slice(ts);
      Stmt* eb = mkS(SK::Block, l);
      eb->body = A.slice(es);
      Stmt* ifs = mkS(SK::If, l);
      ifs->e = c;
      ifs->then_ = tb;
      ifs->else_ = eb;
      ss.push(ifs);
      Expr* res = seq(ss, nameOf(tmp, l));
      res->cXval = true;
      res->cConst = a->cConst || b->cConst;
      return res;
    }
  }
  if (cxx && t->kind == Type::Void) {
    // values, as their temporaries end with the full expression
    for (Expr** x : {&a, &b}) {
      Vec<Stmt*> one;
      one.push(exprStmt(*x));
      dropValue(one[0]);
      *x = seq(one, num(0, tint, l));
    }
  }
  Stmt* s = mkS(SK::If, l);
  s->e = c;
  s->then_ = exprStmt(a);
  s->else_ = exprStmt(b);
  if (cxx && t->kind == Type::Void) {
    s->ty = s->then_->ty = s->else_->ty = tint;
    s->then_->tail = s->else_->tail = true;
    Expr* e = mk(EK::If, tint, l);
    e->st = s;
    s = exprStmt(e);
    dropValue(s);
  }
  if (t->kind == Type::Void) {
    Vec<Stmt*> ss;
    ss.push(s);
    Stmt* bl = mkS(SK::Block, l);
    bl->body = A.slice(ss);
    Expr* e = mk(EK::Block, t, l);
    e->st = bl;
    return e;
  }
  s->ty = s->then_->ty = s->else_->ty = t;
  s->then_->tail = s->else_->tail = true;
  Expr* e = mk(EK::If, t, l);
  e->st = s;
  if (t->kind == Type::Ptr) {
    if (a->cRank || b->cRank)
      e->cRank = a->cRank ? a->cRank : b->cRank;
  } else if (a->cRank && a->cRank == b->cRank) {
    e->cRank = a->cRank;
  }
  return e;
}

// whether evaluating e may change something
static bool changes(const Expr* e) {
  switch (e->k) {
  case EK::Int:
  case EK::Float:
  case EK::Bool:
  case EK::Str:
  case EK::Name:
  case EK::SizeOf:
  case EK::Addr:
  case EK::Null: return false;
  case EK::Binary:
  case EK::Index: return changes(e->a) || changes(e->b);
  case EK::Unary:
  case EK::Deref:
  case EK::AddrOf:
  case EK::Cast:
  case EK::Field: return changes(e->a);
  case EK::ArrayLit:
  case EK::StructLit:
    for (const Expr* x : e->args)
      if (x && changes(x))
        return true;
    return false;
  default: return true;
  }
}

// an object whose place no evaluation changes
static bool isPlace(const Expr* e) {
  if (e->k == EK::Field || e->k == EK::Index)
    return e->a->ty->kind != Type::Ptr && isPlace(e->a) && (e->k == EK::Field || e->b->k == EK::Int);
  return e->k == EK::Name || (e->k == EK::Deref && e->a->k == EK::Name && e->a->var && !e->a->var->mut);
}

// [expr.ass]/1, C++17: the right operand r is sequenced before l; into ss where that matters;
// reads: l's value is an operand, too
Expr* CParser::cxxRightFirst(Expr* l, Expr* r, Vec<Stmt*>& ss, bool reads) {
  bool cls = l->ty->kind == Type::Struct;
  if (cxxStd < 2017 || unevalDepth || r->ty->kind == Type::Void || r->k == EK::Int || r->k == EK::Float || r->k == EK::Null || r->k == EK::Str ||
      isFnName(r) || !(changes(l) || (changes(r) && !vecPure(r) && ((reads && !cls) || !isPlace(l)))))
    return r;
  if (r->ty->kind != Type::Struct && !(cls && isLval(r))) {
    Var* v = newVar(strtab.internf("__right_%u", statics++), rv(r)->ty->unqual(), r->loc);
    ss.push(let(v, rv(r), r->loc));
    Expr* x = nameOf(v, r->loc);
    x->cRank = r->cRank;
    x->cXval = true;
    return x;
  }
  Type* t = types.ptr(full(r->ty, r->cConst));
  Var* v = newVar(strtab.internf("__right_%u", statics++), t, r->loc);
  ss.push(let(v, isLval(r) ? addrOf(r, t) : retype(cxxBindRef(r, r->ty, true, ss, r->loc), t), r->loc));
  Expr* x = deref(nameOf(v, r->loc), r->loc);
  x->cConst = r->cConst;
  x->cXval = !isLval(r);
  return x;
}

// the operator of the assignment op, T_ASSIGN of '=', else 0
u16 CParser::assignedOp(u16 op) {
  switch (op) {
  case T_ASSIGN: return T_ASSIGN;
  case T_PLUSEQ: return T_PLUS;
  case T_MINUSEQ: return T_MINUS;
  case T_STAREQ: return T_STAR;
  case T_SLASHEQ: return T_SLASH;
  case T_PERCENTEQ: return T_PERCENT;
  case T_AMPEQ: return T_AMP;
  case T_PIPEEQ: return T_PIPE;
  case T_CARETEQ: return T_CARET;
  case T_SHLEQ: return T_SHL;
  case T_SHREQ: return T_SHR;
  default: return 0;
  }
}

Expr* CParser::assignment() {
  Depth _d(*this, loc());
  if (cxx && acceptKey(K_throw))
    return cxxThrowExpr(loc());
  Expr* l = conditional();
  Loc at_ = loc();
  u16 op = k();
  if (!assignedOp(op))
    return l;
  at++;
  Expr* r = cxx && op == T_ASSIGN && k() == T_LBRACE ? cxxBracedExpr(l->ty->unqual(), at_) : assignment();
  return assignWith(op, l, r, at_);
}

Expr* CParser::assignWith(u16 op, Expr* l, Expr* r, const Loc& at_) {
  Vec<Stmt*> first;
  auto after = [&](Expr* x) { return first.n ? seq(first, x) : x; };
  if (cxx)
    r = cxxRightFirst(l, r, first, op != T_ASSIGN);
  if (op == T_ASSIGN) {
    if (cxx) {
      if (Expr* ov = cxxTryAssignOp(l, r, at_))
        return after(ov);
      if (l->ty->plain()->kind == Type::Struct && ((CStruct*)l->ty->plain()->sd)->isEmptyClass) {
        Vec<Stmt*> ss;
        Expr* lp = addrOf(l, types.ptr(l->ty->plain()));
        Var* pv = newVar(strtab.internf("__ea_%u", statics++), lp->ty, at_);
        ss.push(let(pv, lp, at_));
        ss.push(effect(r));
        return after(deref(seq(ss, nameOf(pv, at_)), at_));
      }
    }
    return after(assign(l, r, at_));
  }
  if (cxx) {
    Expr* ops[] = {l, r};
    if (Expr* ov = cxxOperator(tokToOpName(op), ops, countof(ops), at_, op))
      return after(ov);
    r = ops[1];
  }
  return after(update((Tok)assignedOp(op), l, r, false, at_));
}

Expr* CParser::conditional() {
  Depth _d(*this, loc());
  Expr* c = binaries(1);
  Loc l = loc();
  if (!accept(C_QUEST))
    return c;
  if (accept(T_COLON)) {
    // GNU: a ?: b
    c = rv(c);
    Vec<Stmt*> ss;
    Var* v = newVar(0, c->ty->unqual(), l);
    ss.push(let(v, c, l));
    Expr* n = nameOf(v, l);
    return seq(ss, select(n, n, conditional(), l));
  }
  i64 cv = 0;
  bool known = evalInt(c, cv);
  if (known && !cv)
    unevalDepth++;
  Expr* a = expr();
  if (known && !cv)
    unevalDepth--;
  expect(T_COLON);
  if (known && cv)
    unevalDepth++;
  Expr* b = cxx ? assignment() : conditional();
  if (known && cv)
    unevalDepth--;
  return select(c, a, b, l);
}

Expr* CParser::binaries(int min) {
  Expr* a = castExpr();
  for (u32 n = 0;; chained(n)) {
    u16 op = k();
    if (inTmplArg && (op == T_GT || op == T_SHR))
      return a;
    int p = cPrec(op);
    if (!p || p < min)
      return a;
    Loc l = loc();
    at++;
    bool dead = false;
    if (op == T_ANDAND || op == T_OROR) {
      i64 av = 0;
      if (evalInt(a, av))
        dead = op == T_ANDAND ? !av : av != 0;
    }
    if (dead)
      unevalDepth++;
    Expr* volatile b = nullptr;
    if (dead && cSfinaeJmp) {
      const bool inArg = inTmplArg;
      volatile u32 end = 0;
      if (sfinae([&] {
            inTmplArg = inArg;
            b = binaries(p + 1);
            end = at;
          })) {
        at = end;
      } else {
        // Skip remaining tokens of the dead RHS operand
        u32 par = 0, ang = 0, brc = 0;
        while (at < toks.n) {
          u16 tk = k();
          if (tk == T_LPAREN || tk == T_LBRACK)
            par++;
          else if ((tk == T_RPAREN || tk == T_RBRACK) && par > 0)
            par--;
          else if (tk == T_LBRACE)
            brc++;
          else if (tk == T_RBRACE && brc > 0)
            brc--;
          else if (par == 0 && brc == 0) {
            if (tk == T_LT)
              ang++;
            else if (tk == T_GT && ang > 0)
              ang--;
            else if (tk == T_SHR && ang > 0)
              ang = ang >= 2 ? ang - 2 : 0;
            else if (ang == 0) {
              if (tk == T_SEMI || tk == T_RPAREN || tk == T_RBRACK || tk == T_RBRACE || tk == T_COMMA ||
                  (inTmplArg && (tk == T_GT || tk == T_SHR)))
                break;
              int cp = cPrec(tk);
              if (cp && cp < p + 1)
                break;
            }
          }
          at++;
        }
        b = num(0, types.tbool, l);
      }
    } else {
      b = binaries(p + 1);
    }
    if (dead)
      unevalDepth--;
    a = binary((Tok)op, a, b, l);
  }
}

// a data member of the class d whose body is being read, only for its type
Expr* CParser::cxxPendingField(const CStruct* d, Sym s, bool cnst, const Loc& l) {
  if (!unevalDepth)
    return nullptr;
  for (u32 i = 0; d->pending && i < d->pending->n; i++)
    if (const Member_& m = (*d->pending)[i]; m.name == s) {
      Expr* e = deref(retype(num(0, tuintptr(), l), types.ptr(m.ty)), l);
      e->cConst = m.isConst || (cnst && !m.isMutable);
      return cxxNames(e, m);
    }
  return nullptr;
}

// the '...' of the fold expression in the parentheses at i, or 0
u32 CParser::cxxFold(u32 i) const {
  const u32 e = skipGroup(i) - 1;
  for (u32 j = i + 1; j < e; j++) {
    u16 tk = toks[j].k, before = toks[j - 1].k;
    if (tk == T_LPAREN || tk == T_LBRACK || tk == T_LBRACE)
      j = skipGroup(j) - 1;
    else if (tk != T_ELLIPSIS)
      continue;
    else if (j == i + 1 ? j + 1 < e : before == T_COMMA || assignedOp(before) || (cPrec(before) && ((before != T_GT && before != T_SHR) || cxxFindTop(tk, i + 1, e) == j)))
      return j;
  }
  return 0;
}

Expr* CParser::castExpr() {
  if (k() != T_LPAREN || (cxx && cxxFold(at)) || !isType(1))
    return unaryExpr();
  if (cxx) {
    // Distinguish '(T(expr))' parenthesized functional cast from '(T)expr' C-style cast
    if (!cxxCastType(1) && k(1) == T_IDENT && !key(1)) {
      if (Ent* e = cxxLookupName(peek(1).s); e && e->k == Ent::Pack)
        return unaryExpr();
    }
    if (cxxValueAt(1))
      return unaryExpr();
  }
  Loc l = loc();
  Depth _d(*this, l);
  at++;
  u8 rk = 0;
  bool isRef = false, isConst = false, isRvalRef = false;
  Type* t = typeName_(&rk, &isRef, &isConst, &isRvalRef);
  expect(T_RPAREN);
  if (isRef)
    return cxxRefCast(0, castExpr(), t, isConst, isRvalRef, l);
  if (k() == T_LBRACE && isVla(t))
    cError(l, "a compound literal of variable length");
  if (k() == T_LBRACE)
    return postfix(compound(t, l));
  Vec<Stmt*> lens;
  if (fn && vlaTypes.n)
    materializeVla(t, lens, l, true);
  Expr* e = rv(castExpr());
  if (t->kind == Type::Struct && t->plain() == e->ty->plain())
    return e;
  Expr* r = cxx ? prvalue(e, t) : cast(e, t);
  if (lens.n)
    r = seq(lens, r);
  r->cRank = rk;
  return r;
}

Expr* CParser::unaryExpr() {
  Depth _d(*this, loc());
  Loc l = loc();
  switch (k()) {
  case C_INC:
  case C_DEC: {
    bool isInc = k() == C_INC;
    Tok op = isInc ? T_PLUS : T_MINUS;
    at++;
    Expr* e = unaryExpr();
    if (cxx)
      if (Expr* ov = cxxOperator(isInc ? "operator++" : "operator--", &e, 1, l, isInc ? C_INC : C_DEC))
        return ov;
    return update(op, e, num(1, tint, l), false, l);
  }
  case T_AMP: {
    at++;
    if (cxx) {
      CxxScope* qsc = nullptr;
      u32 nextOff = 0;
      if (peekScopePrefix(0, qsc, nextOff) && qsc->isClass && qsc->cls && k(nextOff) == T_IDENT &&
          (!key(nextOff) || key(nextOff) == K_operator)) {
        Sym fnm = peek(nextOff).s;
        if (key(nextOff)) {
          TokPos sv = savePos();
          at += nextOff;
          fnm = parseOperatorName();
          restorePos(sv);
        }
        if (FieldAt f = cxxFieldAt(qsc->cls, fnm); f.m) {
          if (f.many)
            cError(l, "the member '%s' of '%s' is ambiguous", S(fnm), S(qsc->cls->name));
          if (f.m->isBit || f.m->isRef)
            cError(l, "a pointer to the %s member '%s'", f.m->isBit ? "bit-field" : "reference", S(fnm));
          at += nextOff + 1;
          return num(f.off, memberPtrType(f.cls, full(f.m->ty, f.m->isConst)), l);
        }
        // (of overloaded ones the context has to choose)
        Ent* fe = cxxLookupInScope(qsc, fnm, false);
        if (Vec<CxxFunc*> fns; fe && fe->k == Ent::Overload)
          cxxCollectMethods(qsc->cls, fnm, fns);
        if (fe && fe->overloads && fe->overloads->n == 1 && !fe->ftmpls && (*fe->overloads)[0]->member == MK_METHOD) {
          Expr* e = castExpr();
          return isFnName(e) ? cxxMemberFnPtr((*fe->overloads)[0], l) : e;
        }
      }
    }
    Expr* e = castExpr();
    if (cxx && isFnLval(e)) {
      e = A.make<Expr>(*e);
      e->cXval = true;
    }
    if (isFnName(e) || (e->ty->kind == Type::Fn && e->cXval) || fnSetOf(e))
      return e;
    if (Expr* ov = cxx ? cxxOperator("operator&", &e, 1, l, T_AMP) : nullptr)
      return ov;
    if (!isLval(e))
      cError(l, "the address of a value");
    if (isBits(e))
      cError(l, "the address of a bit-field");
    Expr* r = addrOf(e, ptrTo(full(e->ty, e->cConst)));
    r->cRank = e->cRank;
    return r;
  }
  case T_STAR: {
    at++;
    Expr* e = castExpr();
    if (cxx)
      if (Expr* ov = cxxOperator("operator*", &e, 1, l, T_STAR))
        return ov;
    e = rv(e);
    if (e->ty->kind == Type::Fn)
      return e;
    if (e->ty->kind != Type::Ptr)
      cError(l, "'*' of %s, not a pointer", tn(e->ty));
    Expr* r = deref(e, l);
    if (e->cRank)
      r->cRank = e->cRank;
    return r;
  }
  case T_ANDAND: {
    if (cxx || !fn)
      break;
    // the address of a label (GNU C): its number, see gotoTable()
    at++;
    LabelRef& r = labelRef(ident("a label"), l);
    if (!r.number)
      r.number = ++labelNumbers;
    return cast(num(r.number, tuintptr(), l), types.ptr(types.tvoid));
  }
  case T_PLUS:
  case T_MINUS:
  case T_TILDE:
  case T_BANG: {
    Tok op = (Tok)k();
    at++;
    return unary(op, castExpr(), l);
  }
  default: break;
  }
  if (cxx && (key() == K_new || (k() == C_DCOLON && key(1) == K_new)))
    return cxxNewExpr(l);
  if (cxx && (key() == K_delete || (k() == C_DCOLON && key(1) == K_delete)))
    return cxxDeleteExpr(l);
  if (acceptKey(K___extension__))
    return castExpr();
  if (key() == K___real__ || key() == K___imag__) {
    bool isImag = key() == K___imag__;
    at++;
    Expr* e = unaryExpr();
    if (Type* ce = complexElemOf(e->ty))
      return complexPart(e, ce, isImag, l);
    if (!isImag)
      return e;
    Expr* zero_ = zero(e->ty->plain(), l);
    if (!hasEffects(e))
      return zero_;
    Vec<Stmt*> ss;
    ss.push(effect(e));
    return seq(ss, zero_);
  }
  if (key() == K_sizeof || key() == K__Alignof || key() == K_alignof)
    return ranked(sizeofExpr(key() == K__Alignof || key() == K_alignof), ct.size);
  return postfix(primary());
}

// [class.access]: may a member of the class `of`, named as one of `in`, be used here?
// Friends are known by their names, so more may than should
bool CParser::cxxMayUse(const CStruct* in, const CStruct* of, u8 access) {
  auto has = [](const Vec<Sym>& v, Sym s) {
    for (Sym x : v)
      if (x == s)
        return true;
    return false;
  };
  auto derives = [&](const CStruct* c) { return c == of || isBaseOf(of, (CStruct*)c); };
  auto befriended = [&](Sym s) {
    if (has(of->friends, s))
      return true;
    bool hit = false;
    auto scan = [&](auto& self, const CStruct* c) -> void {
      hit |= has(c->friends, s) && access == 1;
      for (u32 k = 0; k < c->cxxBases.n && !hit; k++)
        self(self, c->cxxBases[k].base);
    };
    scan(scan, in);
    return hit;
  };
  auto allowed = [&](const CStruct* c) {
    const CxxScope* sc = c ? c->scope : nullptr;
    for (; sc; sc = sc->parent)
      if (const CStruct* x = sc->cls; sc->isClass && x && (x == of || x->localId || x->isLambda || (access == 1 && derives(x)) || befriended(x->name)))
        return true;
    return false;
  };
  return !access || allowed(curClass) ||
         (curCxxFn && (allowed(curCxxFn->owner) || allowed(curCxxFn->friendClass) || befriended(curCxxFn->name)));
}

// is `base` an accessible base class of c, on any path?
bool CParser::cxxOpenBase(const CStruct* c, const CStruct* base) {
  for (const CStruct::BaseSub& b : c->cxxBases)
    if ((b.base == base || cxxOpenBase(b.base, base)) && cxxMayUse(c, c, b.access))
      return true;
  return c == base;
}

void CParser::cxxCheckBase(const CStruct* c, const CStruct* base, const Loc& l) {
  if (!cxxOpenBase(c, base))
    cError(l, "'%s' is an inaccessible base class of '%s'", S(base->name), S(c->name));
}

// --- __PRETTY_FUNCTION__, whose form programs take type names out of (as GCC's) ---

void CParser::cxxScopeText(StrBuf& b, const CxxScope* sc) const {
  if (!sc || (!sc->parent && !sc->name))
    return;
  cxxScopeText(b, sc->parent);
  b.put(sc->isAnon ? "{anonymous}" : S(sc->name));
  if (sc->cls && sc->cls->tmpl) {
    b.put('<');
    for (u32 i = 0; i < sc->cls->tmplArgs.n; i++) {
      if (i)
        b.put(", ");
      cxxArgText(b, sc->cls->tmplArgs[i]);
    }
    b.put('>');
  }
  b.put("::");
}

void CParser::cxxArgText(StrBuf& b, const CxxTmplArg& a) const {
  if (a.isPack) {
    for (u32 i = 0; a.packElems && i < a.packElems->n; i++) {
      if (i)
        b.put(", ");
      cxxArgText(b, (*a.packElems)[i]);
    }
    return;
  }
  if (a.tmplEnt) {
    const Ent* e = a.tmplEnt;
    cxxScopeText(b, e->ctmpl ? e->ctmpl->scope : e->atmpl ? e->atmpl->scope
                                                          : nullptr);
    b.put(S(e->ctmpl ? e->ctmpl->name : e->atmpl ? e->atmpl->name
                                                 : 0));
    return;
  }
  if (a.isType)
    return cxxTypeText(b, full(a.ty, a.cnst, a.isRef, a.isRvalRef));
  Type* t = a.valTy ? a.valTy->plain() : tint;
  auto number = [&](bool sign) {
    const bool neg = sign && a.val < 0;
    b.put(neg ? "-" : "").putU64(neg ? 0 - (u64)a.val : (u64)a.val);
  };
  if (a.obj) {
    const Expr* o = a.obj->k == EK::AddrOf ? a.obj->a : a.obj;
    b.put('&').put(S(o->fn ? o->fn->name : o->var ? o->var->name
                                                  : 0));
  } else if (const CxxScope* es = enumScopeOf(a.valTy ? a.valTy : t)) {
    for (const auto& sl : es->entries.tab)
      if (sl.key && sl.val->k == Ent::Enum && sl.val->val == a.val) {
        cxxScopeText(b, enumOf(a.valTy ? a.valTy : t)->scoped ? es : es->parent);
        b.put(S(sl.key - 1));
        return;
      }
    b.put('(');
    cxxTypeText(b, a.valTy);
    b.put(')');
    number(true);
  } else if (t->kind == Type::Bool) {
    b.put(a.val ? "true" : "false");
  } else {
    number(!t->isInt() || t->sign);
  }
}

// the type t of the declarator in
void CParser::cxxTypeText(StrBuf& b, Type* t, std::string_view in) const {
  const bool vol = t->vol || t->id.vol, isFn = t->kind == Type::Void && t->elem;
  const MemberPtrInfo* mi = findMemberPtr(t);
  if (mi || (t->kind == Type::Ptr && !isFn) || t->kind == Type::Fn) {
    StrBuf d;
    if (mi && !isFnType(mi->elem))
      d.put(' ');
    if (mi && mi->cls)
      cxxScopeText(d, mi->cls->scope);
    d.put(t->id.ref == 1 ? "&" : t->id.ref ? "&&"
                                           : "*");
    if (!t->id.ref && t->id.cnst)
      d.put(" const");
    if (!t->id.ref && vol)
      d.put(" volatile");
    d.put(in);
    Type* e = mi ? mi->elem : t->kind == Type::Fn ? fnTypeOf(const_cast<Type*>(t)->unqual())
                                                  : t->elem;
    if (isFnType(e) || e->kind == Type::Array) {
      StrBuf p;
      p.put('(').put(d.sv()).put(')');
      return cxxTypeText(b, e, p.sv());
    }
    return cxxTypeText(b, e, d.sv());
  }
  if (isFn) {
    StrBuf d;
    d.put(in.empty() || in[0] == ' ' ? "" : " ").put(in).put('(');
    for (u32 i = 0; i < t->elem->params.n; i++) {
      if (i)
        d.put(", ");
      if (t->elem->params[i] == tdots)
        d.put("...");
      else
        cxxTypeText(d, t->elem->params[i]);
    }
    d.put(')');
    return cxxTypeText(b, t->elem->elem, d.sv());
  }
  if (t->kind == Type::Array) {
    StrBuf d;
    if (in.empty() || in[0] != '[')
      d.put(' ');
    d.put(in).put('[').putU64(t->len).put(']');
    return cxxTypeText(b, t->elem, d.sv());
  }
  if (t->id.cnst)
    b.put("const ");
  if (vol)
    b.put("volatile ");
  const char* sg = t->sign ? "" : "unsigned ";
  if (t->ed) {
    cxxScopeText(b, enumScopeOf(t) ? enumScopeOf(t)->parent : nullptr);
    b.put(S(t->ed->name));
  } else if (wideOf(t)) {
    b.put(wideOf(t) == 1 ? "__int128" : "__int128 unsigned");
  } else if (t->kind == Type::Struct) {
    const u32 from = b.size();
    if (const CxxScope* sc = ((CStruct*)t->sd)->scope) {
      cxxScopeText(b, sc);
      b.pop();
      b.pop();
    }
    if (b.size() == from)
      b.put(S(t->sd->name));
  } else if (t->id.rank == 1 || t->id.rank == 2) {
    b.put(t->id.rank == 2 ? "long long " : "long ").put(sg).put("int");
  } else if (t->id.rank == 3) {
    b.put("char");
  } else if (t->id.rank == 4) {
    b.put("char").putU64(t->bits).put("_t");
  } else if (t->id.rank && t->id.rank != RANK_SHORT) {
    b.put(t->id.rank == 5 ? "wchar_t" : "std::nullptr_t");
  } else if (t->kind == Type::Bool || t->kind == Type::Void) {
    b.put(t->kind == Type::Bool ? "bool" : "void");
  } else if (t->isFloat()) {
    b.put(t->plain() == tldouble ? "long double" : t->bits == 32 ? "float"
                                               : t->bits == 64   ? "double"
                                                                 : "_Float16");
  } else if (t->bits == 8) {
    b.put(t->sign ? "signed char" : "unsigned char");
  } else {
    b.put(t->id.rank || t->bits < tint->bits ? "short " : t->bits > tint->bits ? "long "
                                                                               : "")
        .put(sg)
        .put("int");
  }
  b.put(in);
}

Sym CParser::cxxPretty(const CxxFunc* cf) const {
  StrBuf b, d;
  if (cf->isConstexpr)
    b.put("constexpr ");
  if (cf->member == MK_STATIC)
    b.put("static ");
  d.put(' ');
  cxxScopeText(d, cf->owner ? cf->owner->scope : cf->scope);
  d.put(S(cf->name)).put('(');
  for (u32 i = 0; i < cf->params.n; i++) {
    const CxxParam& p = cf->params[i];
    if (i)
      d.put(", ");
    cxxTypeText(d, full(p.ty, p.isRef && p.isConst, p.isRef, p.isRvalRef));
  }
  d.put(cf->isVariadic ? cf->params.n ? ", ...)" : "...)" : ")");
  if (cf->member == MK_CTOR || cf->member == MK_DTOR)
    b.put(d.sv().substr(1));
  else
    cxxTypeText(b, full(cf->retTy, cf->retConst, cf->retRef, cf->retRvalRef), d.sv());
  if (cf->isConstMethod)
    b.put(" const");
  u32 n = 0;
  auto with = [&](const Vec<CxxTmplParam>& ps, const Vec<CxxTmplArg>& as) {
    for (u32 i = 0; i < ps.n && i < as.n; i++) {
      b.put(n++ ? "; " : " [with ");
      if (!ps[i].isType && as[i].valTy) {
        cxxTypeText(b, as[i].valTy);
        b.put(' ');
      }
      b.put(S(ps[i].name)).put(ps[i].isPack ? " = {" : " = ");
      cxxArgText(b, as[i]);
      if (ps[i].isPack)
        b.put('}');
    }
  };
  if (cf->owner && cf->owner->tmpl)
    with(cf->owner->tmpl->params, cf->owner->tmplArgs);
  if (cf->tmpl)
    with(cf->tmpl->params, cf->tmplArgs);
  if (n)
    b.put(']');
  return b.intern();
}

// T(args) or T{args}, the name of the type te in the next `after` tokens
Expr* CParser::cxxConstructExpr(const Ent* te, u32 after, const Loc& l) {
  if (te->access)
    cxxCheckAccess(te->memberOf, te->memberOf, te->access, peek(after - 1).s, l);
  const bool braced = k(after) == T_LBRACE;
  CStruct* cs = te->ty->plain()->kind == Type::Struct && !wideOf(te->ty) ? (CStruct*)te->ty->plain()->sd : nullptr;
  if (cs)
    needComplete(te->ty->plain(), l);
  at += after;
  if (braced && (cs ? !cs->hasUserCtor : te->ty->plain()->kind == Type::Array))
    return cxxTempAggregate(te->ty, l);
  at++;
  const u16 end = braced ? T_RBRACE : T_RPAREN;
  Vec<Expr*> args;
  cxxParseArgList(args, nullptr, nullptr, end);
  expect(end);
  if (cs)
    return cxxTempConstruct(cs, args, l, braced);
  return args.n ? prvalue(args[0], te->ty) : zero(te->ty, l);
}

void CParser::cxxCheckLate(const Vec<LateAccess>& late, CStruct* owner) {
  SaveVal<CStruct*> sc(curClass, owner ? owner : curClass);
  for (const LateAccess& a : late)
    cxxCheckAccess(a.e->memberOf, a.e->memberOf, a.e->access, a.name, a.loc);
}

void CParser::cxxCheckAccess(const CStruct* in, const CStruct* of, u8 access, Sym name, const Loc& l) {
  auto published = [&](auto& self, const CStruct* c) -> bool {
    bool hit = false;
    for (Sym s : c->usingNames)
      hit |= s == name;
    for (u32 k = 0; k < c->cxxBases.n && !hit; k++)
      hit = self(self, c->cxxBases[k].base);
    return hit;
  };
  const bool open = in == of || cxxOpenBase(in, of);
  if ((open && cxxMayUse(in, of, access)) || published(published, in))
    return;
  if (!access || !open)
    cError(l, "'%s' is a member of '%s', an inaccessible base class of '%s'", S(name), S(of->name), S(in->name));
  cError(l, "'%s' is a %s member of '%s'", S(name), access == 1 ? "protected" : "private", S(of->name));
}

Expr* CParser::member(Expr* e, Sym s, const Loc& l) {
  Type* t = e->ty->kind == Type::Ptr ? e->ty->elem : e->ty;
  if (t->kind != Type::Struct)
    cError(l, "'%s' of %s, not a struct", S(s), tn(t));
  needComplete(t, l);
  if (cxx) {
    if (FieldAt at = cxxFieldAt((CStruct*)t->sd, s); at.m) {
      const Member_* x = at.m;
      if (at.many)
        cError(l, "the member '%s' of '%s' is ambiguous", S(s), S(t->sd->name));
      cxxCheckAccess((CStruct*)t->sd, at.cls, x->access, s, l);
      u64 off = at.at.off + at.off;
      bool vol = t->vol, objConst = e->ty->kind == Type::Ptr ? e->ty->elem->isConst() : e->cConst;
      if (at.at.virt && (e->ty->kind == Type::Ptr || isLval(e))) {
        e = cxxToPart(e->ty->kind == Type::Ptr ? e : addrOf(e, types.ptr(t->plain())), at.at, types.ptr(at.cls->ty), l, false);
        off = at.off;
      } else if (at.at.virt)
        off += cxxVbaseOff((CStruct*)t->sd, at.at.virt);
      if (x->bits)
        return cxxNames(bitMember(off ? field(e, at.in->ty, off, l) : e, *x, vol, l), *x);
      if (x->isRef) {
        Expr* fp = field(e, full(x->ty, x->isConst, true), off, l);
        fp->sym = x->name;
        return cxxNames(deref(fp, l), *x);
      }
      Expr* f = field(e, vol ? types.volat(x->ty) : x->ty, off, l);
      f->sym = x->name;
      f->cConst = x->isConst || (objConst && !x->isMutable);
      return cxxNames(f, *x);
    }
    // Static data member accessed via obj.statVar or ptr->statVar
    if (Ent* se = cxxLookupInScope(((CStruct*)t->sd)->scope, s, false))
      if (se->k == Ent::Var_ || se->k == Ent::Enum) {
        Expr* v = use(se, s, l);
        return cxxNamed.e = hasEffects(e) ? after(e, v) : v;
      }
    cError(l, "%s has no member '%s'", tn(t), S(s));
  }
  Vec<const Member_*> path;
  if (!findMember(t, s, path))
    cError(l, "%s has no member '%s'", tn(t), S(s));
  bool vol = t->vol, cnst = e->ty->kind == Type::Ptr ? e->ty->elem->isConst() : e->cConst;
  for (const Member_* x : path) {
    if (x->bits) {
      e = bitMember(e, *x, vol, l);
      e->cConst = cnst || x->isConst;
      return e;
    }
    e = field(e, vol ? types.volat(x->ty) : x->ty, x->off, l);
    e->sym = x->name;
    e->cRank = x->rank;
    e->cConst = cnst |= x->isConst;
    vol = e->ty->vol;
  }
  return e;
}

Expr* CParser::postfix(Expr* e) {
  for (u32 n = 0;; chained(n)) {
    Loc l = loc();
    switch (k()) {
    case T_LBRACK: {
      if (cxx && k(1) == T_LBRACK && e->ty->plain()->kind == Type::Bool)
        return e;
      at++;
      Vec<Expr*> list;
      if (cxx && k() == T_LBRACE)
        cxxParseArgList(list, nullptr, nullptr, T_RBRACK);
      Expr* i = list.n ? list[0] : expr();
      expect(T_RBRACK);
      if (vecElemOf(e->ty)) {
        e = vecLane(e, i, l);
        break;
      }
      if (cxx && e->ty->plain()->kind == Type::Struct) {
        if (Expr* ov = cxxTrySubscript(e, i, l)) {
          e = ov;
          break;
        }
        e = cxxScalarOf(e);
      }
      if (isInt(e->ty) || wideOf(e->ty))
        std::swap(e, i);
      i = wideOf(i->ty) ? fromWide(i, tintptr()) : promote(i);
      if (!i->ty->isInt())
        cError(l, "the index is %s, not an integer", tn(i->ty));
      if (isVla(e->ty) || (e->ty->kind == Type::Ptr && isVla(e->ty->elem))) {
        Expr* base = isVla(e->ty) ? retype(vlaPtr(e), types.ptr(e->ty->elem)) : rv(e);
        if (isVla(base->ty->elem))
          e = deref(advance(base, i, false, l), l);
        else
          e = index(base, i, l);
        break;
      }
      if (e->ty->kind != Type::Array || e->k == EK::Str || !isLval(e))
        e = rv(e);
      if (e->ty->kind != Type::Array && e->ty->kind != Type::Ptr)
        cError(l, "%s cannot be indexed", tn(e->ty));
      needComplete(e->ty->elem, l);
      e = index(e, i, l);
      break;
    }
    case T_LPAREN:
      if (cxx && e->ty->plain()->kind == Type::Struct) {
        const u32 open = at++;
        Vec<Expr*> args;
        cxxParseArgList(args, nullptr, nullptr, T_RPAREN);
        expect(T_RPAREN);
        if (Type* f = cxxSurrogate(e, args, l)) {
          at = open;
          e = call(cxxTryConvOp(e, f, false, l));
        } else {
          e = cxxTryCallOp(e, args, l);
        }
      } else {
        e = call(e);
      }
      break;
    case T_DOT:
    case C_ARROW: {
      bool arrow = k() == C_ARROW;
      at++;
      if (cxx && accept(T_STAR)) {
        Expr* ops[] = {e, castExpr()};
        if (Expr* ov = arrow ? cxxOperator("operator->*", ops, countof(ops), l, C_ARROW) : nullptr) {
          e = ov;
          break;
        }
        e = ops[0];
        Expr* pm = rv(ops[1]);
        if (!findMemberPtr(pm->ty))
          cError(l, "right operand of '%s*' is not a pointer to member", arrow ? "->" : ".");
        Vec<Stmt*> pre;
        Expr* obj = arrow ? rv(e) : isLval(e) ? addrOf(e, types.ptr(full(e->ty, e->cConst)))
                                              : cxxBindRef(e, e->ty->unqual(), true, pre, l);
        const bool xval = !arrow && !isLval(e);
        e = cxxMemberPtrCall(pre.n ? seq(pre, obj) : obj, pm, l);
        e->cXval |= xval && e->k == EK::Deref;
        break;
      }
      if (cxx && arrow && e->ty->plain()->kind == Type::Struct) {
        u32 guard = 0;
        while (e->ty->plain()->kind == Type::Struct && guard++ < 16) {
          Expr* nxt = cxxTryArrowOp(e, l);
          if (!nxt)
            break;
          e = nxt;
        }
      }
      bool objConst = arrow ? toConst(e->ty) : e->cConst;
      bool objVol = arrow ? (e->ty->plain()->kind == Type::Ptr && e->ty->plain()->elem->vol) : e->ty->vol;
      e = rv(e);
      // p->T::~T(), not a virtual call
      CxxScope* dsc = nullptr;
      u32 off = 2;
      const bool direct = cxx && k() == T_IDENT && ((k(1) == C_DCOLON && k(2) == T_TILDE) || (peekScopePrefix(0, dsc, off) && k(off) == T_TILDE));
      if (direct)
        at += off;
      if (cxx && k() == T_TILDE) {
        Type* st = arrow ? (e->ty->kind == Type::Ptr ? e->ty->elem->plain() : nullptr) : e->ty->plain();
        if (st && st->kind != Type::Struct) {
          // Pseudo-destructor call on scalar/pointer type: p[i].~T() or p->~T()
          at++;
          if (k() == T_IDENT)
            at++;
          expect(T_LPAREN);
          expect(T_RPAREN);
          e = retypeVoid(e);
          break;
        }
      }
      if (arrow != (e->ty->kind == Type::Ptr))
        cError(l, arrow ? "'->' of %s, not a pointer" : "'.' of %s, not a struct", tn(e->ty));
      if (cxx) {
        Type* st = arrow ? e->ty->elem->plain() : e->ty->plain();
        if (st->kind == Type::Struct) {
          CStruct* cls = (CStruct*)st->sd;
          if (Expr* f = k() == T_IDENT ? cxxPendingField(cls, peek().s, objConst, l) : nullptr) {
            at++;
            e = f;
            continue;
          }
          // [expr.ref]: the class needs not be complete in its own definition
          bool within = false;
          for (const CxxScope* sc = curClass ? curClass->scope : nullptr; sc && cls->state == 1; sc = sc->parent)
            within |= sc->cls == cls;
          if (!within)
            needComplete(st, l);
          // Explicit destructor call: obj.~Cls() or p->~Cls()
          if (accept(T_TILDE)) {
            ident("destructor name");
            expect(T_LPAREN);
            expect(T_RPAREN);
            Expr* objPtr = arrow ? e : addrOf(e, types.ptr(st));
            Vec<Stmt*> ss;
            ss.push(cxxDestruct(cls, objPtr, l, !direct && (arrow || e->k == EK::Deref)));
            Stmt* blk = mkS(SK::Block, l);
            blk->body = A.slice(ss);
            e = mk(EK::Block, types.tvoid, l);
            e->st = blk;
            break;
          }
          CStruct* targetCls = cls;
          bool nonVirt = !arrow && e->k != EK::Deref;
          CxxScope* qsc = nullptr;
          u32 nextOff = 0;
          {
            // [basic.lookup.classref]/4: a qualifier that the object's class has
            const bool own = k() == T_IDENT && (k(1) == C_DCOLON || k(1) == T_LT) && cxxLookupInScope(cls->scope, peek().s, false);
            SaveVal<CStruct*> in(curClass, own ? cls : curClass);
            if (peekScopePrefix(0, qsc, nextOff) && qsc->isClass && qsc->cls) {
              at += nextOff;
              targetCls = qsc->cls;
              nonVirt = true;
            }
          }
          // [class.member.lookup]: the member is one of that class's part of the object
          auto part = [&](Expr* p) { return targetCls == cls || !isBaseOf(targetCls, cls) ? p : cxxPartOf(p, targetCls, objConst, objVol, l); };
          acceptKey(K_template);
          Sym s = key() == K_operator ? parseOperatorName() : (k() == T_IDENT ? toks[at++].s : 0);
          if (!s)
            cError(loc(), "expected a member's name");
          {
            Vec<CxxFunc*> mcands;
            Vec<CxxFuncTmpl*> mftmpls;
            cxxCollectMethods(targetCls, s, mcands, &mftmpls);
            bool hasExpl = mftmpls.n && k() == T_LT && skipAngleBrackets(at) < toks.n && toks[skipAngleBrackets(at)].k == T_LPAREN;
            if (hasExpl || ((mcands.n || mftmpls.n) && k() == T_LPAREN)) {
              Vec<CxxTmplArg> explArgs;
              if (hasExpl)
                parseTemplateArgs(explArgs, mftmpls.n == 1 ? &mftmpls[0]->params : nullptr);
              expect(T_LPAREN);
              Vec<Expr*> args;
              Vec<bool> lv, cs;
              cxxParseArgList(args, &lv, &cs, T_RPAREN);
              expect(T_RPAREN);
              if (!arrow && e->k == EK::Name && e->var && e->var->value && e->var->value->k == EK::Str && !args.n) {
                std::string_view mn = S(s);
                u64 slen = e->var->value->ty->kind == Type::Array && e->var->value->ty->len ? e->var->value->ty->len - 1 : 0;
                if (mn == "empty") {
                  e = num(slen == 0 ? 1 : 0, types.tbool, l);
                  continue;
                }
                if (mn == "size" || mn == "length") {
                  e = num(slen, tuintptr(), l);
                  continue;
                }
              }
              CxxFunc* cf = cxxResolveCall(mcands, mftmpls, explArgs, hasExpl, args, lv, cs, l, S(s), false, objConst, objVol,
                                           !arrow && !isLval(e));
              if (cf->member == MK_STATIC) {
                Expr* res = cxxCallFunc(cf, nullptr, args, l, true);
                e = hasEffects(e) ? after(e, res) : res;
              } else {
                Vec<Stmt*> pre;
                Expr* objPtr = arrow ? e : (isLval(e) ? addrOf(e, types.ptr(st)) : cxxBindRef(e, st, true, pre, l));
                Expr* res = cxxCallFunc(cf, part(objPtr), args, l, nonVirt);
                e = pre.n ? seq(pre, res) : res;
              }
              break;
            }
          }
          if (targetCls != cls && !arrow && !isLval(e)) {
            Vec<Stmt*> pre;
            Expr* p = part(cxxBindRef(e, st, true, pre, l));
            e = member(pre.n ? seq(pre, p) : p, s, l);
          } else {
            e = targetCls == cls ? member(e, s, l) : member(part(arrow ? e : addrOf(e, types.ptr(st))), s, l);
          }
          break;
        }
      }
      if (k() != T_IDENT)
        cError(loc(), "expected a member's name");
      Sym s = toks[at++].s;
      e = member(e, s, l);
      break;
    }
    case C_INC:
    case C_DEC: {
      bool isInc = k() == C_INC;
      at++;
      if (cxx) {
        if (Expr* ov = cxxOperator(isInc ? "operator++" : "operator--", &e, 1, l, isInc ? C_INC : C_DEC, true)) {
          e = ov;
          break;
        }
      }
      e = update(isInc ? T_PLUS : T_MINUS, e, num(1, tint, l), true, l);
      break;
    }
    default: return e;
    }
  }
}

Expr* CParser::call(Expr* f) {
  Loc l = loc();
  at++;
  f = rv(f);
  if (f->ty->kind != Type::Fn)
    cError(l, "a call of %s, not a function", tn(f->ty));
  Type* ft = f->ty->unqual();
  checkReturnAbi(ft->elem, l);
  noFloat16(ft, l);
  if (!isFnName(f) || f->fn->pub)
    noVecAbi(ft, l);
  bool dots = variadic(ft), open = noproto(ft), hidden = false;
  u32 np = ft->params.n - (dots || open);
  Vec<Expr*> av;
  Vec<Type*> ts;
  Vec<Stmt*> pre;
  if (cxx) {
    if (PmfCall* pc = findPmfCall(f); pc && np >= 1) {
      av.push(pc->self);
      ts.push(ft->params[0]);
      pre = std::move(pc->pre);
    }
    Vec<Expr*> raw;
    cxxParseArgList(raw, nullptr, nullptr, T_RPAREN);
    for (Expr* a : raw) {
      if (av.n < np) {
        CxxParam p;
        Type* pt = ft->params[av.n];
        p.isRef = pt->id.ref;
        p.isRvalRef = pt->id.ref == 2;
        p.isConst = p.isRef && pt->elem->isConst();
        p.ty = p.isRef ? types.unconst(pt->elem) : pt;
        a = cxxPassArg(a, p, pre, l);
      } else {
        a = promote(a);
        if (a->ty->plain() == types.tf32)
          a = cast(a, types.tf64);
        if (!isScalar(a->ty) && a->ty->kind != Type::Struct)
          cError(a->loc, "an argument of %s", tn(a->ty));
      }
      av.push(a);
      ts.push(av.n <= np ? cxxIsNonTrivialByVal(ft->params[av.n - 1]) ? a->ty : ft->params[av.n - 1] : a->ty->plain());
      hidden |= av.n <= np && ts[ts.n - 1] != ft->params[av.n - 1];
    }
  } else if (k() != T_RPAREN)
    do {
      Expr* a = assignment();
      if (av.n < np) {
        a = convert(a, ft->params[av.n], "argument");
      } else {
        // 6.5.2.2: the default argument promotions
        a = promote(a);
        if (a->ty->plain() == types.tf32)
          a = cast(a, types.tf64);
        if (a->ty->id.width)
          a = cast(a, promoted(a->ty->plain()));
        if (!isScalar(a->ty) && a->ty->kind != Type::Struct)
          cError(a->loc, "an argument of %s", tn(a->ty));
      }
      av.push(a);
      ts.push(av.n <= np ? ft->params[av.n - 1] : a->ty->plain());
    } while (accept(T_COMMA));
  expect(T_RPAREN);
  if (av.n < np || (av.n > np && !dots && !open))
    cError(l, "%u arguments, the function takes %u", av.n, np);
  if (ft->elem->kind != Type::Void)
    needComplete(ft->elem, l);
  throwing += !(ft->id.quals & FQ_NOEXCEPT);
  Expr* e = mk(EK::Call, ft->elem, l);
  if (dots || open) {
    // a call through the type of just these arguments
    if (dots)
      varArgs(av, ts, np, ft->elem, l);
    Type* t = types.fn(ft->elem, ts, dots, false, dots ? np : ~0u);
    if (dots && isFnName(f) && !f->fn->checked && f->fn->pub)
      callVariant(e, f->fn, t);
    else
      e->a = retype(f, t);
  } else if (isFnName(f)) {
    e->fn = unchecked(f, av, l)->fn;
  } else {
    e->a = hidden ? retype(f, types.fn(ft->elem, ts)) : f;
  }
  e->args = A.slice(av);
  if (isFnName(f))
    e->cRank = f->fn->retRank;
  if (pre.n)
    e = seq(pre, e);
  if (ft->elem->id.ref) {
    e = deref(e, l);
    e->cXval = ft->elem->id.ref == 2;
  }
  return e;
}

// [su]{add,sub,mul}{l,ll}_overflow and {add,sub,mul}_overflow[_p], the name past
// __builtin_: the exact result, whether its type (6.3.1.3) holds it
Expr* CParser::overflowBuiltin(std::string_view n, const Loc& l) {
  bool test = n.size() > 2 && n.substr(n.size() - 2) == "_p";
  if (test)
    n.remove_suffix(2);
  std::string_view tail = "_overflow";
  if (n.size() < 3 + tail.size() || n.substr(n.size() - tail.size()) != tail)
    return nullptr;
  n.remove_suffix(tail.size());
  bool sgn = n[0] == 's' && n[1] != 'u', typed = sgn || n[0] == 'u';
  if (typed)
    n.remove_prefix(1);
  std::string_view len = n.substr(n.size() < 3 ? n.size() : 3);
  n = n.substr(0, 3);
  Tok op = n == "add" ? T_PLUS : n == "sub" ? T_MINUS
                             : n == "mul"   ? T_STAR
                                            : T_EOF;
  if (op == T_EOF || (typed ? test || !(len == "" || len == "l" || len == "ll") : len != ""))
    return nullptr;
  at += 2;
  Type* t = !typed ? nullptr : len == "" ? (sgn ? tint : tuint)
                           : len == "l"  ? (sgn ? tlong : tulong)
                                         : (sgn ? types.ti64 : types.tu64);
  Expr* e[2];
  for (Expr*& x : e) {
    x = typed ? convert(assignment(), t, "argument") : rv(assignment());
    expect(T_COMMA);
    if (x->ty->kind != Type::Bool && !isInt(x->ty))
      cError(x->loc, "%s is no integer", tn(x->ty));
  }
  Expr* rp = rv(assignment());
  expect(T_RPAREN);
  Type* rt = rp->ty->plain();
  if (!test)
    rt = rt->kind == Type::Ptr ? rt->elem->plain() : types.tvoid;
  if ((rp->ty->kind == Type::Ptr ? rp->ty->elem : rp->ty)->id.width)
    cError(rp->loc, "a _BitInt result of an overflow builtin is not supported");
  if (!rt->isInt())
    cError(rp->loc, test ? "expected an integer" : "expected a pointer to an integer");

  Vec<Stmt*> ss;
  auto var = [&](Expr* x) {
    Var* v = newVar(0, x->ty->plain(), l);
    ss.push(let(v, x, l));
    return v;
  };
  auto bin = [&](Tok o, Expr* x, Expr* y) { return mkBin(o, x, y, x->ty->plain(), l); };
  auto rel = [&](Tok o, Expr* x, Expr* y) { return mkBin(o, x, y, types.tbool, l); };
  auto get = [&](Var* v) { return nameOf(v, l); };
  bool s[2];
  u32 w[2], max = rt->bits;  // of the operands as signed numbers
  for (u32 k = 0; k < 2; k++) {
    Type* x = e[k]->ty->plain();
    u32 b = x->isInt() ? x->bits : 1;
    s[k] = x->isInt() && x->sign;
    w[k] = b + !s[k];
    max = b > max ? b : max;
  }
  Type *x0 = e[0]->ty->plain(), *x1 = e[1]->ty->plain();
  Var* vp = test ? nullptr : var(rp);
  Var *low, *res = nullptr;
  Expr* ov;
  auto result = [&](Expr* x) {
    res = var(cast(x, rt));
    return get(res);
  };
  u32 need = op == T_STAR ? w[0] + w[1] : (w[0] > w[1] ? w[0] : w[1]) + 1;
  // an extension of the result says whether it is x, a value of a signed type
  auto fitsIn = [&](Expr* x) {
    Type* wide = x->ty->plain()->bits == 32 ? types.ti32 : types.ti64;
    return rt->bits < x->ty->plain()->bits    ? rel(T_NE, cast(result(x), x->ty), get(low))
           : rt->sign == x->ty->plain()->sign ? (result(x), num(0, types.tbool, l))
                                              : (result(x), rel(T_LT, cast(get(low), wide), num(0, wide, l)));
  };
  if (op != T_STAR && x0 == rt && x1 == rt && rt->bits >= 32) {
    Type* ut = rt->bits == 32 ? types.tu32 : types.tu64;
    Var *a = var(e[0]), *b = var(e[1]);
    result(bin(op, cast(get(a), ut), cast(get(b), ut)));
    // signed: the sign of (r ^ a) & (r ^ b) for a + b, of (r ^ a) & (a ^ b) for a - b
    if (!rt->sign)
      ov = op == T_PLUS ? rel(T_LT, get(res), get(a)) : rel(T_LT, get(a), get(b));
    else
      ov = rel(T_LT, bin(T_AMP, bin(T_CARET, get(res), get(a)), bin(T_CARET, get(op == T_PLUS ? res : a), get(b))), num(0, rt, l));
  } else if (u32 regs = T.wordBits(); need <= 32 || (need - (op == T_STAR && !s[0] && !s[1]) * 2 <= 64 && (regs == 64 || max > 32 || op != T_STAR))) {
    // exact in a signed type, or as an unsigned product
    Type* wt = need <= 32 ? types.ti32 : need <= 64 ? types.ti64
                                                    : types.tu64;
    Expr *a = cast(e[0], wt), *b = cast(e[1], wt);
    low = var(bin(op, a, b));
    ov = fitsIn(get(low));
  } else {
    // two words: low and what is above it
    bool half = max <= 32 && regs == 32;
    u32 bits = half ? 32 : 64;
    Type *ut = half ? types.tu32 : types.tu64, *st = half ? types.ti32 : types.ti64;
    Var* v[2];
    for (u32 k = 0; k < 2; k++)
      v[k] = var(cast(cast(e[k], s[k] ? st : ut), ut));
    auto sign = [&](Var* x) { return bin(T_SHR, cast(get(x), st), num(bits - 1, st, l)); };
    auto high = [&](u8 bi, Type* t) {
      Expr* c = mk(EK::Call, t, l);
      Vec<Expr*> av;
      for (Var* x : v)
        av.push(cast(get(x), t));
      c->builtin = bi;
      c->args = A.slice(av);
      return c;
    };
    low = var(bin(op, get(v[0]), get(v[1])));
    Expr* hi;
    if (op == T_STAR) {
      hi = s[0] && s[1] ? high(BI_SMULH, st) : cast(high(BI_UMULH, ut), st);
      for (u32 k = 0; k < 2 && !(s[0] && s[1]); k++)
        if (s[k])
          hi = bin(T_MINUS, hi, bin(T_AMP, sign(v[k]), cast(get(v[!k]), st)));
    } else {
      Expr* carry = cast(op == T_PLUS ? rel(T_LT, get(low), get(v[0])) : rel(T_LT, get(v[0]), get(v[1])), st);
      hi = s[0] ? sign(v[0]) : num(0, st, l);
      if (s[1])
        hi = bin(op, hi, sign(v[1]));
      hi = bin(op, hi, carry);
    }
    ov = rel(T_NE, hi, rt->sign ? sign(low) : num(0, st, l));
    if (rt->bits < bits)
      ov = rel(T_OROR, ov, rel(T_NE, cast(result(get(low)), ut), get(low)));
    else
      result(get(low));
  }
  if (test)
    return seq(ss, ov);
  Var* lost = var(ov);
  ss.push(store(deref(get(vp), l), get(res)));
  return seq(ss, get(lost));
}

Expr* CParser::cxxPrimaryBuiltin(const Loc& l) {
  if (key() == K__Generic) {
    at++;
    expect(T_LPAREN);
    unevalDepth++;
    Expr* ctrl = assignment();
    unevalDepth--;
    GenericType ct;
    if (ctrl->ty->kind == Type::Array)
      ct = genericType(types.ptr(full(ctrl->ty, ctrl->k != EK::Str && ctrl->cConst)->elem), ctrl->cRank);
    else
      ct = genericType(ctrl->ty, ctrl->cRank);
    Expr* match = nullptr;
    Expr* def = nullptr;
    u32 defPos = 0;
    Vec<GenericType> seen;
    while (accept(T_COMMA)) {
      if (acceptKey(K_default)) {
        expect(T_COLON);
        if (def)
          cError(l, "duplicate default in _Generic");
        defPos = at;
        unevalDepth++;
        def = assignment();
        unevalDepth--;
      } else {
        u8 rk = 0;
        Type* ty = typeName_(&rk);
        expect(T_COLON);
        GenericType g = genericType(ty, rk);
        for (const GenericType& prev : seen)
          if (prev == g)
            cError(l, "duplicate type %s in _Generic", tn(ty));
        seen.push(g);
        bool hit = g == ct;
        if (!hit)
          unevalDepth++;
        Expr* e = assignment();
        if (!hit)
          unevalDepth--;
        if (hit && !match)
          match = e;
      }
    }
    expect(T_RPAREN);
    if (!match && def && !unevalDepth) {
      u32 end = at;
      at = defPos;
      def = assignment();
      at = end;
    }
    Expr* res = match ? match : def;
    if (!res)
      cError(l, "no matching type %s in _Generic", tn(ct.ty));
    return res;
  }
  if (key() == K___builtin_va_start || key() == K___builtin_va_end ||
      key() == K___builtin_va_copy || key() == K___builtin_va_arg) {
    u8 bk = key();
    at++;
    expect(T_LPAREN);
    if (!vaD)
      cError(l, "stdarg builtins are not supported on this target yet");
    auto vaPtr = [&](Expr* e) -> Expr* {
      if (!tvaTag) {
        if (e->ty->plain() != tvalist || !isLval(e))
          cError(e->loc, "expected va_list");
        taken(e);
        return addrOf(e, types.ptr(tvalist));
      }
      if (tvalist == tvaTag && e->ty->plain() == tvaTag) {
        taken(e);
        Expr* a = mk(EK::AddrOf, types.ptr(tvaTag), e->loc);
        a->a = e;
        return a;
      }
      e = rv(e);
      if (e->ty->plain() != types.ptr(tvaTag))
        cError(e->loc, "expected va_list");
      return e;
    };
    if (bk == K___builtin_va_start) {
      if (!fn || !fn->variadic)
        cError(l, "va_start used in a non-variadic function");
      Expr* ap = vaPtr(assignment());
      expect(T_COMMA);
      assignment();
      expect(T_RPAREN);
      Expr* c = mk(EK::Call, types.tvoid, l);
      c->builtin = BI_VASTART;
      Vec<Expr*> a;
      a.push(ap);
      c->args = A.slice(a);
      return c;
    }
    if (bk == K___builtin_va_end) {
      Expr* ap = vaPtr(assignment());
      expect(T_RPAREN);
      return retypeVoid(ap);
    }
    if (bk == K___builtin_va_copy) {
      Expr* d = vaPtr(assignment());
      expect(T_COMMA);
      Expr* s = vaPtr(assignment());
      expect(T_RPAREN);
      return retypeVoid(assign(deref(d, l), deref(s, l), l));
    }
    Expr* ap = vaPtr(assignment());
    expect(T_COMMA);
    Type* ty = typeName_();
    expect(T_RPAREN);
    needComplete(ty, l);
    checkFloat128(ty, l);
    if (ty->kind == Type::Array)
      cError(l, "va_arg of an array");
    if (ty->id.width)
      return cast(rv(vaArg(ap, promoted(ty->plain()), l)), ty);
    return vaArg(ap, ty, l);
  }
  if (key() == K___builtin_offsetof) {
    at++;
    expect(T_LPAREN);
    Type* s = typeName_();
    expect(T_COMMA);
    Expr* e = deref(mk(EK::Null, types.ptr(s), l), l);
    Sym n = ident("a member's name");
    e = member(e, n, l);
    while (k() == T_DOT || k() == T_LBRACK) {
      if (accept(T_DOT)) {
        e = member(e, ident("a member's name"), l);
      } else {
        at++;
        Expr* idx = fold(expr());
        expect(T_RBRACK);
        if (e->ty->kind != Type::Array && e->ty->kind != Type::Ptr)
          cError(l, "%s cannot be indexed", tn(e->ty));
        needComplete(e->ty->elem, l);
        e = index(e, idx, l);
      }
    }
    expect(T_RPAREN);
    Address a;
    if (!lvAddress(e, a))
      cError(l, "not a constant offset");
    return ranked(num((u64)a.off, tuintptr(), l), ct.size);
  }
  return nullptr;
}

Expr* CParser::primary() {
  Depth _d(*this, loc());
  Loc l = loc();
  const CTok& t = peek();
  switch (t.k) {
  case C_EMBED: {
    // operands of commas: the last one
    Expr* e = num((u8)S(t.s)[strtab.len(t.s) - 1], tint, l);
    embedOff = 0;
    at++;
    return e;
  }
  case T_LPAREN: {
    at++;
    if (k() == T_LBRACE) {
      // GNU: ({ ... }) has the value of its last expression
      u32 outer = valueDepth;
      valueDepth = depth + 1;
      Stmt* b = block();
      b->full = true;
      valueDepth = outer;
      expect(T_RPAREN);
      Stmt* last = b->body.n ? b->body[b->body.n - 1] : nullptr;
      bool val = last && last->k == SK::Expr && last->e->ty->kind != Type::Void;
      if (val && cxx && isLval(last->e) && last->e->ty->kind == Type::Struct && cxxByCtor(last->e->ty)) {
        // a copy of an object
        Vec<Expr*> one;
        one.push(last->e);
        last->e = cxxTempConstruct((CStruct*)last->e->ty->plain()->sd, one, l);
      } else if (val && cxx && isLval(last->e) && last->e->ty->kind != Type::Struct && last->e->ty->kind != Type::Array) {
        last->e = prvalue(last->e, last->e->ty->unqual());
      }
      Expr* e = mk(EK::Block, val ? last->e->ty->unqual() : types.tvoid, l);
      if (val) {
        last->tail = b->tail = true;
        last->ty = b->ty = e->ty;
      }
      e->st = b;
      return e;
    }
    if (cxx) {
      // C++17 fold expressions: (pat op ...), (... op pat), (init op ... op pat), (pat op ... op init)
      {
        const u32 elPos = cxxFold(at - 1), endPos = elPos ? skipGroup(at - 1) - 1 : 0;
        if (elPos) {
          Packs right;
          u32 patS = 0, patE = 0, initS = 0, initE = 0;
          u16 foldOp = 0;
          bool leftFold = false;
          if (elPos == at && elPos + 2 < endPos) {
            leftFold = true;
            foldOp = toks[elPos + 1].k;
            patS = elPos + 2;
            patE = endPos;
          } else if (elPos + 1 == endPos && elPos >= at + 2) {
            leftFold = false;
            foldOp = toks[elPos - 1].k;
            patS = at;
            patE = elPos - 1;
          } else if (elPos >= at + 2 && elPos + 2 < endPos) {
            foldOp = toks[elPos - 1].k;
            if (cxxPacksIn(elPos + 2, endPos, right)) {
              leftFold = true;
              initS = at;
              initE = elPos - 1;
              patS = elPos + 2;
              patE = endPos;
            } else {
              leftFold = false;
              patS = at;
              patE = elPos - 1;
              initS = elPos + 2;
              initE = endPos;
            }
          }
          if (foldOp && patS < patE) {
            Packs packs;
            if (cxxPacksIn(patS, patE, packs)) {
              auto evalSlice = [&](u32 s) -> Expr* {
                TokPos sv = savePos();
                at = s;
                pendingGt = false;
                inTmplArg = false;
                Expr* r = castExpr();
                if (k() != foldOp && k() != T_RPAREN && cPrec(foldOp)) {
                  at = s;
                  r = binaries(cPrec(foldOp) + 1);
                }
                restorePos(sv);
                return r;
              };
              auto combine = [&](Expr* lhs, Expr* rhs) -> Expr* {
                if (foldOp == T_COMMA) {
                  Vec<Stmt*> ss;
                  ss.push(effect(lhs));
                  return seq(ss, rhs);
                }
                return assignedOp(foldOp) ? assignWith(foldOp, lhs, rhs, l) : binary((Tok)foldOp, lhs, rhs, l);
              };
              Vec<Expr*> elems;
              cxxExpand(packs, patS, [&] { elems.push(evalSlice(patS)); });
              Expr* res = nullptr;
              if (initS < initE) {
                Expr* iv = evalSlice(initS);
                if (leftFold) {
                  res = iv;
                  for (u32 pi = 0; pi < elems.n; pi++)
                    res = combine(res, elems[pi]);
                } else {
                  res = iv;
                  for (u32 pi = elems.n; pi-- > 0;)
                    res = combine(elems[pi], res);
                }
              } else if (!elems.n) {
                res = foldOp == T_ANDAND  ? num(1, types.tbool, l)
                      : foldOp == T_OROR  ? num(0, types.tbool, l)
                      : foldOp == T_COMMA ? retypeVoid(num(0, tint, l))
                                          : num(0, tint, l);
              } else if (leftFold) {
                res = elems[0];
                for (u32 pi = 1; pi < elems.n; pi++)
                  res = combine(res, elems[pi]);
              } else {
                res = elems.back();
                for (u32 pi = elems.n - 1; pi-- > 0;)
                  res = combine(elems[pi], res);
              }
              at = endPos + 1;
              return res;
            }
          }
        }
      }
      // Parenthesized function/template call: (std::min)(a, b)
      CxxScope* qsc = nullptr;
      u32 nextOff = 0;
      bool hasQ = peekScopePrefix(0, qsc, nextOff);
      u32 nmOff = hasQ ? nextOff : 0;
      if (k(nmOff) == T_IDENT && !key(nmOff) && k(nmOff + 1) == T_RPAREN && k(nmOff + 2) == T_LPAREN) {
        Sym nm = peek(nmOff).s;
        Ent* ov = hasQ ? cxxLookupInScope(qsc, nm, false) : cxxLookupName(nm);
        if (ov && ov->k == Ent::Overload && ((ov->overloads && ov->overloads->n) || (ov->ftmpls && ov->ftmpls->n))) {
          at += nmOff + 3;  // consume [scope::]name ) (
          Vec<Expr*> args;
          Vec<bool> lv, cs;
          cxxParseArgList(args, &lv, &cs, T_RPAREN);
          expect(T_RPAREN);
          Vec<CxxFunc*> cands;
          Vec<CxxFuncTmpl*> ftmpls;
          if (ov->overloads)
            for (CxxFunc* cf : *ov->overloads)
              cands.push(cf);
          if (ov->ftmpls)
            for (CxxFuncTmpl* ft : *ov->ftmpls)
              ftmpls.push(ft);
          Vec<CxxTmplArg> noExpl;
          CxxFunc* cf = cxxResolveCall(cands, ftmpls, noExpl, false, args, lv, cs, l, S(nm));
          return cxxCallFunc(cf, nullptr, args, l);
        }
      }
    }
    bool savedInTmpl = inTmplArg;
    inTmplArg = false;
    Expr* e = expr();
    inTmplArg = savedInTmpl;
    expect(T_RPAREN);
    return e;
  }
  case C_NUM: at++; return number(t);
  case C_CHAR: {
    at++;
    const char* p = S(t.s);
    bool u8c = p[0] == 'u' && p[1] == '8';
    bool wide = *p != '\'';
    char pre = u8c || !wide ? 0 : *p;
    while (*p != '\'')
      p++;
    p++;
    i64 v = cCharValue(p, wide, !tchar->sign);
    const char* one = p;
    if (*one != '\'')
      cWideChar(one);
    if (*one != '\'' && (wide || cxx))
      cError(l, "a character constant of one character is supported");
    if (!cxx && wide) {
      Type* wt = u8c ? types.tu8 : pre == 'L' ? twchar
                               : pre == 'u'   ? types.tu16
                                              : types.tu32;
      Expr* c = num((u64)v, wt, l);
      return pre == 'L' ? ranked(c, ct.wchar) : c;
    }
    if (cxx && !wide) {
      Expr* r = num(wrap(v, tchar), tchar, l);
      r->cRank = 3;
      return r;
    }
    if (!cxx && c23 && u8c)
      return num(wrap((u64)v, tchar8), tchar8, l);
    if (!cxx)
      return num((u64)v, tint, l);
    Type* wt = u8c ? tchar8 : pre == 'u' ? tchar16
                          : pre == 'U'   ? tchar32
                                         : twchar;
    return num(wrap((u64)v, wt), wt, l);
  }
  case T_STR: return string();
  default: break;
  }
  switch (key()) {
  case K_true:
  case K_false: return num(toks[at++].s == strtab.intern("true"), types.tbool, l);
  case K_nullptr: at++; return mk(EK::Null, tnullptr, l);
  default: break;
  }
  if (cxx) {
    if (k() == T_LBRACK && k(1) != T_LBRACK)
      return cxxLambda(l);
    switch (key()) {
    case K_noexcept:
      if (k(1) == T_LPAREN) {
        at += 2;
        bool quiet = cxxQuiet([&] { expr(); });
        expect(T_RPAREN);
        return num(quiet, types.tbool, l);
      }
      break;
    case K_requires: return cxxRequiresExpr(l);
    case K_this:
      at++;
      if (!thisVar)
        cError(l, "'this' used outside non-static member function");
      if (curClass && curClass->lamOuterClass) {
        if (!curClass->lamHasThis)
          cError(l, "'this' was not captured for this lambda function");
        return cxxOuterThis(l);
      }
      return nameOf(thisVar, l);
    case K_static_cast:
    case K_reinterpret_cast:
    case K_const_cast:
    case K_dynamic_cast: return cxxCastExpr(key(), l);
    case K_typeid: return cxxTypeidExpr(l);
    case K_operator: {
      Sym opNm = parseOperatorName();
      if (k() == T_LPAREN) {
        expect(T_LPAREN);
        Vec<Expr*> args;
        Vec<bool> lv, cs;
        cxxParseArgList(args, &lv, &cs, T_RPAREN);
        expect(T_RPAREN);
        if (curClass && thisVar) {
          Vec<CxxFunc*> mcands;
          Vec<CxxFuncTmpl*> mftmpls;
          cxxCollectMethods(curClass, opNm, mcands, &mftmpls);
          if (mcands.n || mftmpls.n) {
            Vec<CxxTmplArg> noExpl;
            CxxFunc* cf = cxxResolveCall(mcands, mftmpls, noExpl, false, args, lv, cs, l, S(opNm), false, thisConst);
            return cxxCallFunc(cf, nameOf(thisVar, l), args, l);
          }
        }
        Vec<Type*> ts;
        for (const Expr* a : args)
          ts.push(a->ty);
        Vec<CxxFunc*> fns;
        Vec<CxxFuncTmpl*> tmpls;
        cxxCollectFns(opNm, fns, &tmpls);
        cxxCollectAdl(opNm, ts, fns, &tmpls);
        if (fns.n || tmpls.n) {
          const Vec<CxxTmplArg> none;
          return cxxCallFunc(cxxResolveCall(fns, tmpls, none, false, args, lv, cs, l, S(opNm)), nullptr, args, l);
        }
      }
      cError(l, "'%s' is not declared", S(opNm));
    }
    default: break;
    }
    if (k() == T_IDENT && !key() && k(1) == T_LPAREN) {
      std::string_view tr = S(peek().s);
      if (cxxIsTypeTraitName(tr))
        return cxxEvalTypeTrait(tr, l);
    }
    switch (key()) {
    case K_auto:
      if (k(1) == T_LPAREN || k(1) == T_LBRACE) {
        bool braced = k(1) == T_LBRACE;
        at += 2;
        Expr* arg = rv(assignment());
        expect(braced ? T_RBRACE : T_RPAREN);
        if (arg->ty->plain()->kind == Type::Struct) {
          CStruct* cs = (CStruct*)arg->ty->plain()->sd;
          needComplete(cs->ty, l);
          if (!cs->copyCtor && !cs->moveCtor)
            return arg;
          Vec<Expr*> a1;
          a1.push(arg);
          return cxxTempConstruct(cs, a1, l, braced);
        }
        return arg;
      }
      break;
    case K_decltype:
    case K___typeof__:
    case K___decltype: {
      if (!isType())
        break;
      TokPos dsv = savePos();
      Spec sp;
      specifiers(sp);
      if (k() == T_LPAREN || k() == T_LBRACE) {
        bool braced = accept(T_LBRACE);
        if (!braced)
          expect(T_LPAREN);
        u16 endTok = braced ? T_RBRACE : T_RPAREN;
        Vec<Expr*> args;
        cxxParseArgList(args, nullptr, nullptr, endTok);
        expect(endTok);
        if (sp.ty->plain()->kind == Type::Struct)
          return cxxTempConstruct((CStruct*)sp.ty->plain()->sd, args, l, braced);
        return args.n ? prvalue(args[0], sp.ty) : zero(sp.ty, l);
      }
      restorePos(dsv);
      break;
    }
    default:
      if (!isSimpleType(key()))
        break;
      Spec sp;
      specifiers(sp);
      bool braced = accept(T_LBRACE);
      if (!braced)
        expect(T_LPAREN);
      u16 endTok = braced ? T_RBRACE : T_RPAREN;
      if (accept(endTok)) {
        if (sp.ty->kind == Type::Void)
          return retypeVoid(num(0, tint, l));
        return zero(sp.ty, l);
      }
      Expr* arg = braced ? assignment() : expr();
      expect(endTok);
      return prvalue(arg, sp.ty);
    }
    // Qualified name or qualified type functional cast: [::] (Scope ::)+ name
    CxxScope* qsc = nullptr;
    u32 nextOff = 0;
    if (peekScopePrefix(0, qsc, nextOff)) {
      u32 after = 0;
      if (Ent* te = cxxLookupTypeAt(0, &after)) {
        if (k(after) == T_LPAREN || k(after) == T_LBRACE)
          return cxxConstructExpr(te, after, l);
      }
      at += nextOff;
      acceptKey(K_template);
      Sym nm = key() == K_operator ? parseOperatorName() : ident("a qualified name");
      if (qsc->isClass && qsc->cls) {
        Vec<CxxFunc*> mcands;
        Vec<CxxFuncTmpl*> mftmpls;
        cxxCollectMethods(qsc->cls, nm, mcands, &mftmpls);
        bool hasExpl = mftmpls.n && k() == T_LT && skipAngleBrackets(at) < toks.n && toks[skipAngleBrackets(at)].k == T_LPAREN;
        if (hasExpl || ((mcands.n || mftmpls.n) && k() == T_LPAREN)) {
          Vec<CxxTmplArg> explArgs;
          if (hasExpl)
            parseTemplateArgs(explArgs, mftmpls.n == 1 ? &mftmpls[0]->params : nullptr);
          expect(T_LPAREN);
          Vec<Expr*> args;
          Vec<bool> lv, cs;
          cxxParseArgList(args, &lv, &cs, T_RPAREN);
          expect(T_RPAREN);
          CxxFunc* cf = cxxResolveCall(mcands, mftmpls, explArgs, hasExpl, args, lv, cs, l, S(nm), false, thisConst);
          if (cf->member == MK_STATIC)
            return cxxCallFunc(cf, nullptr, args, l, true);
          if (!thisVar || !curClass || !isBaseOf(qsc->cls, curClass))
            cError(l, "cannot call non-static member '%s' without object", S(nm));
          return cxxCallFunc(cf, cxxPartOf(nameOf(thisVar, l), qsc->cls, thisConst, false, l), args, l, true);
        }
        if (thisVar && curClass && isBaseOf(qsc->cls, curClass)) {
          if (std::string_view(S(nm)) == "operator=" && k() == T_LPAREN) {
            at++;
            Vec<Expr*> args;
            cxxParseArgList(args, nullptr, nullptr, T_RPAREN);
            expect(T_RPAREN);
            if (args.n == 1 && !qsc->cls->isEmptyClass) {
              u64 off = 0;
              baseOffset(curClass, qsc->cls, off);
              Expr* dst = cxxPtrAdjust(nameOf(thisVar, l), types.ptr(qsc->cls->ty), (i64)off, l);
              Expr* src = args[0];
              if (src->ty->plain() != qsc->cls->ty && src->ty->plain()->kind == Type::Struct) {
                u64 soff = 0;
                if (baseOffset((CStruct*)src->ty->plain()->sd, qsc->cls, soff))
                  src = deref(cxxPtrAdjust(addrOf(src, types.ptr(src->ty->plain())), types.ptr(qsc->cls->ty), (i64)soff, l), l);
              }
              Vec<Stmt*> ps;
              ps.push(store(deref(dst, l), rv(src)));
              return seq(ps, deref(dst, l));
            }
            return deref(nameOf(thisVar, l), l);
          }
        }
        if (thisVar && curClass && isBaseOf(qsc->cls, curClass)) {
          u64 off = 0;
          if (cxxFindField(qsc->cls, nm, off))
            return member(cxxPartOf(nameOf(thisVar, l), qsc->cls, thisConst, false, l), nm, l);
        }
        if (unevalDepth) {
          u64 off = 0;
          if (cxxFindField(qsc->cls, nm, off))
            return member(mk(EK::Null, types.ptr(qsc->cls->ty), l), nm, l);
        }
        if (Expr* f = cxxPendingField(qsc->cls, nm, thisConst, l))
          return f;
        if (Ent* se = cxxLookupInScope(qsc, nm, false)) {
          if (se->k == Ent::VarTmpl && k() == T_LT) {
            Vec<CxxTmplArg> targs;
            parseTemplateArgs(targs, &se->vtmpl->params);
            return use(instantiateVarTmpl(se->vtmpl, targs, l), nm, l);
          }
          if (se->k == Ent::Overload && se->ftmpls && k() == T_LT) {
            Vec<CxxTmplArg>* expl = A.make<Vec<CxxTmplArg>>();
            parseTemplateArgs(*expl, se->ftmpls->n == 1 ? &(*se->ftmpls)[0]->params : nullptr);
            return cxxFnNames(se, expl, nm, l);
          }
          return use(se, nm, l);
        }
        cError(l, "'%s' is not a member of '%s'", S(nm), S(qsc->name));
      }
      Ent* e = cxxLookupInScope(qsc, nm, false);
      if (!e && qsc == globalNs)
        e = get(names, nm);
      if (!e)
        cError(l, "'%s' is not declared in scope", S(nm));
      e = cxxFnsIn(qsc, e);
      if (e->k == Ent::VarTmpl && k() == T_LT) {
        Vec<CxxTmplArg> targs;
        parseTemplateArgs(targs, &e->vtmpl->params);
        return use(instantiateVarTmpl(e->vtmpl, targs, l), nm, l);
      }
      if (e->k == Ent::Overload) {
        static const Vec<CxxFuncTmpl*> emptyTmpls;
        const Vec<CxxFuncTmpl*>& ftmpls = e->ftmpls ? *e->ftmpls : emptyTmpls;
        bool hasExpl = ftmpls.n && k() == T_LT && skipAngleBrackets(at) < toks.n && toks[skipAngleBrackets(at)].k == T_LPAREN;
        if (hasExpl || k() == T_LPAREN) {
          Vec<CxxTmplArg> explArgs;
          if (hasExpl)
            parseTemplateArgs(explArgs, ftmpls.n == 1 ? &ftmpls[0]->params : nullptr);
          expect(T_LPAREN);
          Vec<Expr*> args;
          Vec<bool> lv, cs;
          cxxParseArgList(args, &lv, &cs, T_RPAREN);
          expect(T_RPAREN);
          static const Vec<CxxFunc*> emptyFns;
          CxxFunc* cf = cxxResolveCall(e->overloads ? *e->overloads : emptyFns, ftmpls, explArgs, hasExpl, args, lv, cs, l, S(nm));
          return cxxCallFunc(cf, nullptr, args, l);
        }
        Vec<CxxTmplArg>* expl = nullptr;
        if (ftmpls.n && k() == T_LT)
          parseTemplateArgs(*(expl = A.make<Vec<CxxTmplArg>>()), ftmpls.n == 1 ? &ftmpls[0]->params : nullptr);
        return cxxFnNames(e, expl, nm, l);
      }
      return use(e, nm, l);
    }
    // Unqualified type functional cast / temporary construction: T(args) or T{args}
    u32 after = 0;
    if (Ent* te = cxxLookupTypeAt(0, &after)) {
      if (k(after) == T_LPAREN || k(after) == T_LBRACE)
        return cxxConstructExpr(te, after, l);
    }
  }
  if (Expr* b = cxxPrimaryBuiltin(l))
    return b;
  if (t.k != T_IDENT || key())
    cError(l, "expected an expression, found '%s'", at < toks.n ? S(t.s) : "end of file");
  std::string_view s = S(t.s);
  if (k(1) == T_LPAREN) {
    if (Expr* e = fpClassFn(s, l))
      return e;
    if (!cxx || !cLibBuiltin(t.s))
      if (Expr* e = builtin(t.s, l))
        return e;
  }
  if (k(1) == T_LPAREN && (s == "__builtin_alloca" || s == "alloca" || (T.pe && s == "_alloca")) && !definedName(t.s)) {
    at++;
    expect(T_LPAREN);
    Vec<Expr*> args;
    args.push(convert(assignment(), tuintptr(), "argument"));
    expect(T_RPAREN);
    if (!T.stackOps)
      cError(l, "alloca is not supported on this target yet");
    Expr* e = mk(EK::Call, types.ptr(types.tvoid), l);
    e->builtin = BI_ALLOCA;
    e->args = A.slice(args);
    return e;
  }
  if (cxx) {
    Ent* locE = get(names, t.s);
    const u32 past = locE && locE->k == Ent::Overload && locE->ftmpls && k(1) == T_LT ? skipAngleBrackets(at + 1) : at + 1;
    if (locE && locE->k == Ent::Overload && fn && locE->depth >= fnBaseDepth && past < toks.n && toks[past].k == T_LPAREN) {
      Vec<CxxTmplArg> expl;
      const bool hasExpl = past != ++at;
      if (hasExpl)
        parseTemplateArgs(expl, locE->ftmpls->n == 1 ? &(*locE->ftmpls)[0]->params : nullptr);
      expect(T_LPAREN);
      Vec<Expr*> args;
      Vec<bool> lv, cs;
      cxxParseArgList(args, &lv, &cs, T_RPAREN);
      expect(T_RPAREN);
      Vec<CxxFunc*> cands;
      Vec<CxxFuncTmpl*> allTmpls;
      if (locE->overloads)
        for (CxxFunc* f : *locE->overloads)
          cands.push(f);
      if (locE->ftmpls)
        for (CxxFuncTmpl* ft : *locE->ftmpls)
          allTmpls.push(ft);
      if (!locE->blockFns) {  // [basic.lookup.argdep]/3
        Vec<Type*> argTys;
        for (Expr* a : args)
          argTys.push(a->ty);
        cxxCollectAdl(t.s, argTys, cands, &allTmpls);
      }
      CxxFunc* cf = cxxResolveCall(cands, allTmpls, expl, hasExpl, args, lv, cs, l, S(t.s));
      return cxxCallFunc(cf, nullptr, args, l);
    }
    if (locE && locE->k != Ent::Typedef &&
        (locE->isTmplParam || (fn && locE->depth >= fnBaseDepth) ||
         (curClass && curClass->isLambda && (locE->depth > 1 || locE->outer) && locE->k == Ent::Var_ && locE->var && locE->var->global))) {
      if (locE->k == Ent::VarTmpl && k(1) == T_LT) {
        at++;
        Vec<CxxTmplArg> targs;
        parseTemplateArgs(targs, &locE->vtmpl->params);
        return use(instantiateVarTmpl(locE->vtmpl, targs, l), t.s, l);
      }
      at++;
      return use(locE, t.s, l);
    }
    CStruct* inCls = curClass && curClass->lamOuterClass ? curClass->lamOuterClass : curClass;
    if (inCls && !cxxPastBases(inCls, t.s)) {
      u64 off = 0;
      bool viaUsing = false;
      for (Sym u : inCls->usingNames)
        viaUsing |= u == t.s;
      SaveVal<const CStruct*> own(unqualIn, !viaUsing && cxxOwnMember(inCls, t.s) ? inCls : nullptr);
      if (curClass->lamOuterClass && thisVar && cxxFindField(curClass, t.s, off)) {
        at++;
        return member(nameOf(thisVar, l), t.s, l);
      }
      CStruct* cls = inCls;
      Expr* clsThis = curClass->lamOuterClass ? (curClass->lamHasThis ? cxxOuterThis(l) : nullptr)
                                              : (thisVar ? nameOf(thisVar, l) : nullptr);
      Vec<CxxFunc*> mcands;
      Vec<CxxFuncTmpl*> mftmpls;
      cxxCollectMethods(cls, t.s, mcands, &mftmpls);
      bool hasExpl = mftmpls.n && k(1) == T_LT && skipAngleBrackets(at + 1) < toks.n && toks[skipAngleBrackets(at + 1)].k == T_LPAREN;
      if (hasExpl || ((mcands.n || mftmpls.n) && k(1) == T_LPAREN)) {
        unqualIn = nullptr;
        at++;
        Vec<CxxTmplArg> explArgs;
        if (hasExpl)
          parseTemplateArgs(explArgs, mftmpls.n == 1 ? &mftmpls[0]->params : nullptr);
        expect(T_LPAREN);
        Vec<Expr*> args;
        Vec<bool> lv, cs;
        cxxParseArgList(args, &lv, &cs, T_RPAREN);
        expect(T_RPAREN);
        CxxFunc* cf = cxxResolveCall(mcands, mftmpls, explArgs, hasExpl, args, lv, cs, l, S(t.s), false,
                                     curClass->lamOuterClass ? curClass->lamOuterThisConst : thisConst);
        if (cf->member == MK_STATIC)
          return cxxCallFunc(cf, nullptr, args, l, true);
        if (!clsThis)
          cError(l, "cannot call non-static member '%s' in static method", S(t.s));
        return cxxCallFunc(cf, clsThis, args, l, false);
      }
      if (clsThis && cxxFindField(cls, t.s, off)) {
        at++;
        return member(clsThis, t.s, l);
      }
      // [expr.prim.id]/2: a member's name in an operand that is not evaluated
      if (Expr* e = cxxPendingField(cls, t.s, thisConst, l)) {
        at++;
        return e;
      }
      if (unevalDepth && !cls->pending && cxxFindField(cls, t.s, off)) {
        at++;
        return member(retype(num(0, tuintptr(), l), types.ptr(cls->ty)), t.s, l);
      }
      if (Ent* cm = cxxLookupInScope(cls->scope, t.s, false)) {
        unqualIn = nullptr;
        if (cm->k == Ent::VarTmpl && k(1) == T_LT) {
          at++;
          Vec<CxxTmplArg> targs;
          parseTemplateArgs(targs, &cm->vtmpl->params);
          Ent* inst = instantiateVarTmpl(cm->vtmpl, targs, l);
          return use(inst, t.s, l);
        }
        if (cm->k == Ent::Var_ || cm->k == Ent::Enum || cm->k == Ent::Func_) {
          at++;
          return use(cm, t.s, l);
        }
        if (cm->k == Ent::Overload && cm->overloads && cm->overloads->n == 1 && (*cm->overloads)[0]->member == MK_STATIC) {
          at++;
          return use(cm, t.s, l);
        }
      }
    }
    if (Ent* e = cxxLookupName(t.s)) {
      if (e->k == Ent::VarTmpl && k(1) == T_LT) {
        at++;
        Vec<CxxTmplArg> targs;
        parseTemplateArgs(targs, &e->vtmpl->params);
        return use(instantiateVarTmpl(e->vtmpl, targs, l), t.s, l);
      }
      if (e->k == Ent::Overload) {
        static const Vec<CxxFuncTmpl*> emptyTmpls;
        const Vec<CxxFuncTmpl*>& ftmpls = e->ftmpls ? *e->ftmpls : emptyTmpls;
        bool hasExpl = ftmpls.n && k(1) == T_LT && skipAngleBrackets(at + 1) < toks.n && toks[skipAngleBrackets(at + 1)].k == T_LPAREN;
        if (hasExpl || k(1) == T_LPAREN) {
          at++;
          Vec<CxxTmplArg> explArgs;
          if (hasExpl)
            parseTemplateArgs(explArgs, ftmpls.n == 1 ? &ftmpls[0]->params : nullptr);
          expect(T_LPAREN);
          Vec<Expr*> args;
          Vec<bool> lv, cs;
          cxxParseArgList(args, &lv, &cs, T_RPAREN);
          expect(T_RPAREN);
          Vec<CxxFunc*> cands;
          Vec<CxxFuncTmpl*> allTmpls;
          if (e->overloads)
            for (CxxFunc* f : *e->overloads)
              cands.push(f);
          for (CxxFuncTmpl* ft : ftmpls)
            allTmpls.push(ft);
          // of a namespace: also those that a using-directive adds and the arguments' ([basic.lookup.argdep]/3)
          if (!e->blockFns && (cands.n ? !cands[0]->owner : !allTmpls[0]->owner)) {
            cxxCollectFns(t.s, cands, &allTmpls);
            Vec<Type*> argTys;
            for (Expr* a : args)
              argTys.push(a->ty);
            cxxCollectAdl(t.s, argTys, cands, &allTmpls);
          }
          CxxFunc* cf = cxxResolveCall(cands, allTmpls, explArgs, hasExpl, args, lv, cs, l, S(t.s));
          return cxxCallFunc(cf, nullptr, args, l);
        }
        at++;
        Vec<CxxTmplArg>* expl = nullptr;
        if (ftmpls.n && k() == T_LT)
          parseTemplateArgs(*(expl = A.make<Vec<CxxTmplArg>>()), ftmpls.n == 1 ? &ftmpls[0]->params : nullptr);
        return cxxFnNames(e, expl, t.s, l);
      }
      at++;
      return use(e, t.s, l);
    }
  } else if (Ent* e = get(names, t.s)) {
    at++;
    return use(e, t.s, l);
  }
  if (t.s < bname.n && bname[t.s])
    return builtinCall(builtinNames[bname[t.s] - 1]);
  // the place of the call, in a default argument of the function's call
  const bool file = s == "__builtin_FILE", line = s == "__builtin_LINE", site = file || line || s == "__builtin_FUNCTION";
  if (site || s == "__func__" || s == "__FUNCTION__" || s == "__PRETTY_FUNCTION__") {
    at++;
    if (site)
      expect(T_LPAREN), expect(T_RPAREN);
    const Loc& where = srcLocSite.line ? srcLocSite : l;
    if (line)
      return num(where.line, tint, l);
    const Sym name = file ? strtab.intern(where.file < srcFiles.n ? srcFiles[where.file].name : "") : !fn                      ? strtab.intern("")
                                                                                                  : !curCxxFn                  ? fn->name
                                                                                                  : s == "__PRETTY_FUNCTION__" ? cxxPretty(curCxxFn)
                                                                                                                               : curCxxFn->name;
    Expr* e = mk(EK::Str, types.array(tchar, strtab.len(name) + 1), l);
    e->sym = name;
    e->cRank = 3;
    return e;
  }
  if (const bool weighed = s == "__builtin_expect_with_probability"; weighed || s == "__builtin_expect") {
    at++;
    expect(T_LPAREN);
    Expr* e = convert(assignment(), tlong, "argument");
    expect(T_COMMA);
    Expr* v = fold(assignment());
    // the value itself or, below one half, the other
    int likely = 1;
    if (weighed) {
      expect(T_COMMA);
      Expr* p = fold(convert(assignment(), types.tf64, "argument"));
      if (p->k != EK::Float)
        cError(l, "the probability has to be constant");
      likely = fval(p).cmp(Real::of(0.5));
    }
    expect(T_RPAREN);
    if (e->k != EK::Int && v->k == EK::Int && likely) {
      if (e->k != EK::Cast) {
        Expr* c = mk(EK::Cast, tlong, l);
        c->a = e;
        e = c;
      }
      e->expect = !v->ival == (likely < 0) ? 1 : 2;
    }
    if (hasEffects(v)) {
      Vec<Stmt*> ss;
      Var* x = newVar(0, tlong, l);
      ss.push(let(x, e, l));
      ss.push(effect(v));
      return seq(ss, nameOf(x, l));
    }
    return e;
  }
  if (s == "__builtin_prefetch") {
    at++;
    expect(T_LPAREN);
    Vec<Expr*> args;
    args.push(cast(convert(assignment(), types.ptr(types.constOf(types.tvoid)), "argument"), types.ptr(types.tu8)));
    if (accept(T_COMMA)) {
      args.push(convert(assignment(), tint, "argument"));
      if (accept(T_COMMA))
        assignment();
    }
    expect(T_RPAREN);
    Expr* e = mk(EK::Call, types.tvoid, l);
    e->builtin = BI_PREFETCH;
    e->args = A.slice(args);
    return e;
  }
  if (s == "__builtin_return_address" && k(1) == T_LPAREN) {
    if (!cHasBuiltin(t.s, T, cxx))
      cError(l, "a program for target '%s' cannot read its return address", T.name);
    at += 2;
    const i64 level = constInt("a level");
    expect(T_RPAREN);
    if (level < 0)
      cError(l, "negative level for '__builtin_return_address'");
    // of the callers' frames nothing is known
    Expr* e = mk(EK::Call, types.ptr(types.tvoid), l);
    if (level)
      return cast(num(0, tuintptr(), l), e->ty);
    e->builtin = BI_RETURN_ADDRESS;
    return e;
  }
  if (s == "__builtin_unreachable") {
    at++;
    expect(T_LPAREN);
    expect(T_RPAREN);
    Expr* e = mk(EK::Call, types.tvoid, l);
    e->builtin = BI_UNREACHABLE;
    return e;
  }
  if (s == "__builtin_inf" || s == "__builtin_huge_val" || s == "__builtin_inff" || s == "__builtin_huge_valf" ||
      s == "__builtin_infl" || s == "__builtin_huge_vall") {
    bool extended = s == "__builtin_infl" || s == "__builtin_huge_vall";
    bool single = s == "__builtin_inff" || s == "__builtin_huge_valf";
    Type* ft = extended ? tldouble : single ? types.tf32
                                            : types.tf64;
    at++;
    expect(T_LPAREN);
    expect(T_RPAREN);
    return fnum(Real::of(HUGE_VAL), ft, l);
  }
  if (s == "__builtin_nan" || s == "__builtin_nanf" || s == "__builtin_nanl" ||
      s == "__builtin_nans" || s == "__builtin_nansf" || s == "__builtin_nansl") {
    Type* ft = s.back() == 'l' ? tldouble : s.back() == 'f' ? types.tf32
                                                            : types.tf64;
    at++;
    expect(T_LPAREN);
    if (k() != T_RPAREN)
      assignment();
    expect(T_RPAREN);
    return fnum(Real::special(Real::NaN), ft, l);
  }
  if (s == "__builtin___clear_cache") {
    at++;
    expect(T_LPAREN);
    Expr* a = assignment();
    expect(T_COMMA);
    Expr* b = assignment();
    expect(T_RPAREN);
    Vec<Stmt*> ss;
    ss.push(effect(a));
    ss.push(effect(b));
    return seq(ss, retypeVoid(num(0, tint, l)));
  }
  if (k(1) == T_LPAREN && s.substr(0, 10) == "__builtin_") {
    if (Expr* e = overflowBuiltin(s.substr(10), l))
      return e;
    std::string_view n = s.substr(10);
    bool ffs = n.substr(0, 3) == "ffs", par = n.substr(0, 6) == "parity";
    std::string_view len = ffs ? n.substr(3) : par ? n.substr(6)
                                                   : "?";
    if (len == "" || len == "l" || len == "ll") {
      at += 2;
      Type* t = len == "" ? tuint : len == "l" ? tulong
                                               : types.tu64;
      Vec<Stmt*> ss;
      Var* v = newVar(0, t, l);
      ss.push(let(v, convert(assignment(), t, "argument"), l));
      expect(T_RPAREN);
      Expr* c = mk(EK::Call, t, l);
      Vec<Expr*> av;
      av.push(nameOf(v, l));
      c->builtin = ffs ? BI_CTZ : BI_POPCOUNT;
      c->args = A.slice(av);
      c = cast(c, tint);
      if (par)
        return seq(ss, mkBin(T_AMP, c, num(1, tint, l), tint, l));
      // (ctz(x) + 1) & -(x != 0)
      Expr* some = cast(mkBin(T_NE, nameOf(v, l), num(0, t, l), types.tbool, l), tint);
      return seq(ss, mkBin(T_AMP, mkBin(T_PLUS, c, num(1, tint, l), tint, l), unary(T_MINUS, some, l), tint, l));
    }
    if (n == "choose_expr" && !cxx) {
      at += 2;
      bool c = constCond("the condition of __builtin_choose_expr");
      Expr* res = nullptr;
      for (bool take : {c, !c}) {
        expect(T_COMMA);
        unevalDepth += !take;
        Expr* e = assignment();
        unevalDepth -= !take;
        if (take)
          res = e;
      }
      expect(T_RPAREN);
      return res;
    }
    if (n == "types_compatible_p" && !cxx) {
      at += 2;
      GenericType g[2];
      for (GenericType& x : g) {
        if (&x != g)
          expect(T_COMMA);
        u8 rk = 0;
        Type* t = typeName_(&rk);
        x = genericType(t, rk);
      }
      expect(T_RPAREN);
      bool open = g[0].ty->kind == Type::Array && g[1].ty->kind == Type::Array && g[0].ty->elem == g[1].ty->elem &&
                  (!g[0].ty->len || !g[1].ty->len);
      return num(g[0] == g[1] || open, tint, l);
    }
  }
  if (isFence(s)) {
    at++;
    expect(T_LPAREN);
    i64 mo = 5;
    Vec<Stmt*> side;
    if (s != "__sync_synchronize") {
      Expr* me = assignment();
      if (!evalInt(me, mo)) {
        side.push(exprStmt(rv(me)));
        mo = 5;
      }
    }
    expect(T_RPAREN);
    if (s == "__atomic_signal_fence" || mo == 0) {
      AsmStmt* a = A.make<AsmStmt>();
      a->vol = true;
      a->clobMem = true;
      Vec<AsmClob> clobs;
      clobs.push(AsmClob{strtab.intern("memory"), l});
      a->clobs = A.slice(clobs);
      Stmt* sm = mkS(SK::Asm, l);
      sm->asm_ = a;
      side.push(sm);
      Stmt* bl = mkS(SK::Block, l);
      bl->body = A.slice(side);
      Expr* e = mk(EK::Block, types.tvoid, l);
      e->st = bl;
      return e;
    }
    Expr* e = atomCall(BI_ATOMIC_FENCE, types.tvoid, num(mo > 0 && mo < MO_COUNT ? (u64)mo : (u64)MO_SEQ_CST, types.ti32, l), nullptr, nullptr, l);
    return side.n ? seq(side, e) : e;
  }
  if (Expr* e = atomicBuiltin(s, l))
    return e;
  if (s.size() > 10 && s.substr(0, 10) == "__builtin_" && k(1) == T_LPAREN) {
    Sym raw = strtab.intern(s.substr(10));
    Ent* ge = cxx ? cxxLookupName(raw) : nullptr;
    if (!ge && cxx)
      ge = cxxLookupInScope(globalNs, raw, false);
    if (!ge)
      ge = get(names, raw);
    if (s == "__builtin_bit_cast") {
      at++;
      expect(T_LPAREN);
      Type* dst = typeName_();
      expect(T_COMMA);
      Expr* src = rv(assignment());
      expect(T_RPAREN);
      dst = dst->plain();
      Type* st = src->ty->plain();
      if (dst == st)
        return src;
      if (isScalar(dst) && isScalar(st) && dst->size() == st->size()) {
        Vec<Expr*> av;
        av.push(src);
        Expr* ce = mk(EK::Call, dst, l);
        ce->builtin = BI_BITCAST;
        ce->args = A.slice(av);
        return ce;
      }
      Vec<Stmt*> ss;
      Var* tmp = newVar(0, st, l);
      tmp->mem = true;
      ss.push(let(tmp, src, l));
      return seq(ss, deref(retype(addrOf(nameOf(tmp, l), types.ptr(st)), types.ptr(dst)), l));
    }
    if (s == "__builtin_ia32_pause") {
      at++;
      expect(T_LPAREN);
      expect(T_RPAREN);
      return mk(EK::Int, types.tvoid, l);
    }
    if (s == "__builtin_is_constant_evaluated") {
      at++;
      expect(T_LPAREN);
      expect(T_RPAREN);
      return constEval(l);
    }
    if (s == "__builtin_constant_p") {
      at++;
      expect(T_LPAREN);
      unevalDepth++;
      Expr* a = fold(assignment());
      unevalDepth--;
      expect(T_RPAREN);
      return num(a->k == EK::Int || a->k == EK::Float ? 1 : 0, tint, l);
    }
    if (s == "__builtin_addressof") {
      at++;
      expect(T_LPAREN);
      Expr* a = assignment();
      expect(T_RPAREN);
      return isFnLval(a) ? a : addrOf(a, ptrTo(full(a->ty, a->cConst)));
    }
    if (s == "__builtin_source_location") {
      at++;
      expect(T_LPAREN);
      expect(T_RPAREN);
      if (unevalDepth)
        return mk(EK::Int, types.ptr(types.constOf(types.tvoid)), l);
      if (!srcLocImplTy) {
        CStruct* d = A.make<CStruct>();
        d->name = strtab.intern("__source_location_impl");
        Vec<Field> fs;
        Type* pc = types.ptr(tchar);
        fs.push(Field{strtab.intern("_M_file_name"), true, l, nullptr, pc, 0});
        fs.push(Field{strtab.intern("_M_function_name"), true, l, nullptr, pc, types.ptrBytes});
        fs.push(Field{strtab.intern("_M_line"), true, l, nullptr, types.tu32, 2 * types.ptrBytes});
        fs.push(Field{strtab.intern("_M_column"), true, l, nullptr, types.tu32, 2 * types.ptrBytes + 4});
        d->fields = A.slice(fs);
        d->size = 2 * types.ptrBytes + 8;
        d->align = types.ptrBytes;
        d->state = 2;
        Type* w = types.A.make<Type>();
        w->kind = Type::Struct;
        w->sd = d;
        d->ty = w;
        srcLocImplTy = w;
      }
      Loc sl = srcLocSite.line ? srcLocSite : l;
      Sym fSym = strtab.intern(sl.file < srcFiles.n ? srcFiles[sl.file].name : "");
      Sym fnSym = fn ? fn->name : strtab.intern("");
      Expr* fa = mk(EK::Addr, types.ptr(tchar), l);
      fa->sym = fSym;
      Expr* fna = mk(EK::Addr, types.ptr(tchar), l);
      fna->sym = fnSym;
      Vec<Expr*> elems;
      elems.push(fa);
      elems.push(fna);
      elems.push(num(sl.line, types.tu32, l));
      elems.push(num(sl.col, types.tu32, l));
      Expr* lit = mk(EK::StructLit, srcLocImplTy, l);
      lit->args = A.slice(elems);
      Var* g = global(strtab.internf(".srcloc.%u", statics++), srcLocImplTy, l);
      g->mut = false;
      addGlobal(g, lit);
      Expr* r = mk(EK::Addr, types.ptr(types.constOf(types.tvoid)), l);
      r->var = g;
      return r;
    }
    if (!ge && s == "__builtin_trap") {
      at++;
      expect(T_LPAREN);
      expect(T_RPAREN);
      Expr* e = mk(EK::Call, types.tvoid, l);
      e->builtin = BI_TRAP;
      return e;
    }
    if (!ge || (cLibBuiltin(t.s) && ge->k != Ent::Func_ && ge->k != Ent::Overload))
      if (Expr* e = builtin(t.s, l))
        return e;
    if (ge && ge->k == Ent::Func_) {
      at++;
      return use(ge, raw, l);
    }
    if (ge && ge->k == Ent::Overload) {
      at++;
      expect(T_LPAREN);
      Vec<Expr*> args;
      Vec<bool> lv, cs;
      cxxParseArgList(args, &lv, &cs, T_RPAREN);
      expect(T_RPAREN);
      static const Vec<CxxFuncTmpl*> emptyTmpls;
      Vec<CxxTmplArg> noExpl;
      Vec<CxxFunc*> cCands;
      for (CxxFunc* x : *ge->overloads)
        if (x->isExternC)
          cCands.push(x);
      const Vec<CxxFunc*>& cands = cCands.n ? cCands : *ge->overloads;
      CxxFunc* cf = cxxResolveCall(cands, cCands.n ? emptyTmpls : (ge->ftmpls ? *ge->ftmpls : emptyTmpls), noExpl,
                                   false, args, lv, cs, l, S(raw));
      return cxxCallFunc(cf, nullptr, args, l);
    }
  }
  if (cxx && k(1) == T_LPAREN) {
    // ADL fallback for unqualified call f(args...) not found in lexical scope
    TokPos adlSave = savePos();
    at += 2;
    Vec<Expr*> args;
    Vec<bool> lv, cs;
    cxxParseArgList(args, &lv, &cs, T_RPAREN);
    expect(T_RPAREN);
    Vec<CxxFunc*> fcands;
    Vec<CxxFuncTmpl*> fftmpls;
    Vec<Type*> argTys;
    for (Expr* a : args)
      argTys.push(a->ty);
    cxxCollectAdl(t.s, argTys, fcands, &fftmpls);
    if (fcands.n || fftmpls.n) {
      Vec<CxxTmplArg> noExpl;
      CxxFunc* cf = cxxResolveCall(fcands, fftmpls, noExpl, false, args, lv, cs, l, S(t.s));
      return cxxCallFunc(cf, nullptr, args, l);
    }
    restorePos(adlSave);
  }
  if (k(1) == T_LPAREN)
    cError(l, "a call of '%s', which is not declared", S(t.s));
  cError(l, "'%s' is not declared", S(t.s));
}

// [temp.deduct.conv]: the conversion function template for the type to
CxxFunc* CParser::tryInstConvOp(CxxFuncTmpl* ft, Type* to, const Loc& l) {
  u32 s = ft->declTok, e = ft->paramStartTok - 1;
  while (s < e && kwAt(s++) != K_operator)
    ;
  while (e > s && (toks[e - 1].k == T_AMP || toks[e - 1].k == T_ANDAND))
    e--;
  while (s < e && cxxFindTop(T_STAR, s, e) == e && (kwAt(s) == K_const || kwAt(s) == K_volatile))
    s++;
  Vec<bool> bound;
  Vec<CxxTmplArg> targs;
  bound.resize(ft->params.n);
  targs.resize(ft->params.n);
  CxxFunc* volatile inst = nullptr;
  SaveVal<CStruct*> in(curClass, ft->owner);
  const u32 mark = cxxEnter(ft->owner->scope, ft->outer);
  sfinae([&] {
    CxxTmplArg a;
    a.isType = true;
    part(a, to);
    TmplDeduct d{ft->params, bound, targs, ft->scope};
    if (!cxxMatchArg(s, e, a, d, false))
      return;
    if (!cxxFillDefaultArgs(ft, bound, targs))
      return;
    inst = instantiateFuncTmpl(ft, targs, l, false, true);
  });
  leave(mark);
  return inst;
}

Expr* CParser::cxxBindRef(Expr* arg, Type* targetTy, bool isConstRef, Vec<Stmt*>& pre, const Loc& l, bool isRvalRef,
                          bool extendLife) {
  targetTy = targetTy->unqual();
  arg = cxxChosen(arg, targetTy);
  if (isFnType(targetTy) && arg->ty->kind == Type::Fn)
    return retype(cast(arg, targetTy->elem), types.ptr(targetTy));
  Type* from = arg->ty->unqual();
  if (extendLife) {
    // [class.temporary]/6: the whole object of a bound subobject lives on
    Expr** t = cxxTempIn(arg, false, pre);
    if (t && *t != arg) {
      *t = nameOf(cxxKeepTemp(*t, pre, l), l);
      arg->cXval = true;
      if (!isRvalRef && isConstRef) {
        arg->cXval = false;
        arg->cConst = true;
      }
    }
  }
  if (isBits(arg)) {
    // [dcl.init.ref]/5: a copy
    if (!isConstRef && !isRvalRef)
      cError(l, "cannot bind non-const reference to bit-field");
    if (isRvalRef && from == targetTy && !arg->cXval && (arg->a->ty->kind == Type::Ptr || isLval(arg->a)))
      cError(l, "cannot bind rvalue reference to lvalue");
    arg = rv(arg);
  }
  if (isRvalRef && arg->cXval && !isFnName(arg)) {
    Expr* ptr = arg->k == EK::Deref ? arg->a : (arg->k == EK::Name || arg->k == EK::Field || arg->k == EK::Index ? addrOf(arg, types.ptr(from)) : nullptr);
    if (ptr) {
      if (from == targetTy)
        return ptr;
      if (from->kind == Type::Struct && targetTy->kind == Type::Struct) {
        if (isBaseOf((CStruct*)targetTy->sd, (CStruct*)from->sd))
          return cxxToBase(retype(ptr, types.ptr(from)), (CStruct*)targetTy->sd, l);
      }
    }
  }
  if (arg->k == EK::Name && arg->fn &&
      ((targetTy->kind == Type::Fn && from == types.ptr(targetTy)) ||
       (from->plain() == targetTy->plain() && !isRvalRef && !isConstRef)))
    return arg;
  if (isLval(arg)) {
    if (from == targetTy) {
      if (isRvalRef)
        cError(l, "cannot bind rvalue reference to lvalue");
      if (!isConstRef && arg->cConst)
        cError(l, "cannot bind non-const reference to const object");
      return addrOf(arg, types.ptr(targetTy));
    }
    if (from->kind == Type::Struct && targetTy->kind == Type::Struct) {
      if (isBaseOf((CStruct*)targetTy->sd, (CStruct*)from->sd)) {
        cxxCheckBase((CStruct*)from->sd, (CStruct*)targetTy->sd, l);
        if (isRvalRef)
          cError(l, "cannot bind rvalue reference to lvalue");
        if (!isConstRef && arg->cConst)
          cError(l, "cannot bind non-const reference to const object");
        return cxxToBase(addrOf(arg, types.ptr(from)), (CStruct*)targetTy->sd, l);
      }
    }
  }
  if (!isRvalRef && from->kind == Type::Struct && from != targetTy && !cxxDerives(from, targetTy)) {
    CxxParam p;
    p.ty = targetTy;
    p.isRef = true;
    p.isConst = isConstRef;
    if (Expr* r = cxxTryConvOp(arg, targetTy, false, l, &p))
      return cxxBindRef(r, targetTy, isConstRef, pre, l);
  }
  if (!isConstRef && !isRvalRef)
    cError(l, "cannot bind non-const reference to rvalue");
  if (from->kind == Type::Struct && targetTy->kind == Type::Struct && from != targetTy) {
    if (isBaseOf((CStruct*)targetTy->sd, (CStruct*)from->sd)) {
      cxxCheckBase((CStruct*)from->sd, (CStruct*)targetTy->sd, l);
      Expr* dp = cxxBindRef(arg, from, isConstRef, pre, l, isRvalRef, extendLife);
      return cxxToBase(dp, (CStruct*)targetTy->sd, l);
    }
  }
  Expr* val = from == targetTy && from->kind == Type::Array ? arg : convert(arg, targetTy, "reference binding");
  if (!extendLife && targetTy->kind == Type::Struct && ((CStruct*)targetTy->sd)->dtorFn) {
    cxxEnsureFuncDefined(((CStruct*)targetTy->sd)->dtorFn);
    return addrOf(val, types.ptr(targetTy));
  }
  if (!extendLife && val->cXval && cxxMadeIn(val))
    return addrOf(val, types.ptr(targetTy));
  if (extendLife)
    return addrOf(nameOf(cxxKeepTemp(val, pre, l), l), types.ptr(targetTy));
  Var* tmp = newVar(strtab.internf("__reftmp_%u", statics++), targetTy, l);
  tmp->mem = true;
  pre.push(let(tmp, val, l));
  return addrOf(nameOf(tmp, l), types.ptr(targetTy));
}

// whether e is a block that makes the object it has the value of
bool CParser::cxxMadeIn(const Expr* e) {
  if (e->k != EK::Block || !e->st || e->st->full || !e->st->body.n)
    return false;
  const Expr* v = e->st->body[e->st->body.n - 1]->e;
  if (v && v->k == EK::Name && !v->fn)
    for (const Stmt* s : e->st->body)
      if (s->k == SK::Let && s->var == v->var)
        return true;
  return false;
}

// a variable of the scope of out for the temporary val
Var* CParser::cxxKeepTemp(Expr* val, Vec<Stmt*>& out, const Loc& l) {
  Type* t = val->ty->plain();
  Sym name = strtab.internf("__reftmp_%u", statics++);
  CStruct* cs = t->kind == Type::Struct ? (CStruct*)t->sd : nullptr;
  Var* v = staticTemps ? global(name, t, l) : newVar(name, t, l);
  v->mem = true;
  bool ctors = cxxByCtor(t);
  if (staticTemps) {
    Expr* c = ctors ? nullptr : tryConstant(val);
    addGlobal(v, c);
    if (c)
      return v;
  } else {
    out.push(let(v, ctors ? nullptr : val, l));
  }
  if (cs && ctors) {
    Expr* dst = addrOf(nameOf(v, l), types.ptr(t));
    if (!cxxInitFrom(cs, dst, val, l, out)) {
      Vec<Expr*> one;
      one.push(deref(addrOf(val, types.ptr(t)), l));
      one[0]->cXval = true;
      cxxConstruct(cs, dst, one, l, out);
    }
  } else if (staticTemps || ctors) {
    cxxInitAs(nameOf(v, l), val, l, out);
  }
  if (staticTemps)
    cxxAtExit(v, l, out);
  else
    cxxDeferDestroy(v, l, out);
  return v;
}

// e, an initializer's part, after the statements that make what it refers to:
// they run in its turn, their variables live around the whole initializer
Expr* CParser::cxxInPlace(const Vec<Stmt*>& made, Expr* e, const Loc& l, Vec<Stmt*>& keep) {
  Vec<Stmt*> run, gone;
  for (Stmt* s : made)
    if (s->k == SK::Let) {
      keep.push(let(s->var, nullptr, l));
      if (s->e)
        run.push(s->e->k == EK::ArrayLit || s->e->k == EK::StructLit ? initStore(nameOf(s->var, l), s->e) : store(nameOf(s->var, l), s->e));
    } else if (s->k == SK::Defer && !s->thrown && !s->else_) {
      Var* is = newVar(strtab.internf("__made_%u", statics++), types.tbool, l);
      Stmt* on = mkS(SK::If, l);
      on->e = nameOf(is, l);
      on->then_ = s->then_;
      gone.push(store(nameOf(is, l), num(0, types.tbool, l)));
      gone.push(s->then_);
      s->then_ = on;
      keep.push(let(is, num(0, types.tbool, l), l));
      keep.push(s);
      run.push(store(nameOf(is, l), num(1, types.tbool, l)));
    } else {
      run.push(s);
    }
  if (!run.n)
    return e;
  e = seq(run, e);
  if (gone.n) {
    // the last made first, each after its flag
    Vec<Stmt*> undo;
    for (u32 k = gone.n; k; k -= 2) {
      undo.push(gone[k - 2]);
      undo.push(gone[k - 1]);
    }
    Stmt* b = mkS(SK::Block, l);
    b->body = A.slice(undo);
    keptBy.push(Pair<Expr*, Stmt*>{e, b});
  }
  return e;
}

// the temporary object that e (ptr: that a pointer e points into) is or is a
// part of, null for none; what only makes it goes to out
Expr** CParser::cxxTempIn(Expr*& e, bool ptr, Vec<Stmt*>& out) {
  auto whole = [&](Expr* a) { return isPtr(a->ty); };
  if (ptr)
    switch (e->k) {
    case EK::Cast: return whole(e->a) ? cxxTempIn(e->a, true, out) : nullptr;
    case EK::AddrOf: return cxxTempIn(e->a, false, out);
    case EK::Binary: return e->op == T_PLUS && whole(e->a) ? cxxTempIn(e->a, true, out) : nullptr;
    case EK::Block: {
      // a temporary without a destructor, made in the block
      if (e->st->full || !e->st->body.n)
        return nullptr;
      u32 n = e->st->body.n - 1;
      Expr* v = e->st->body[n]->e;
      while (v && v->k == EK::Cast && whole(v->a))
        v = v->a;
      if (!v || v->k != EK::AddrOf || v->a->k != EK::Name)
        return nullptr;
      bool own = false;
      for (u32 i = 0; i < n; i++) {
        if (e->st->body[i]->k == SK::Defer)
          return nullptr;
        own |= e->st->body[i]->k == SK::Let && e->st->body[i]->var == v->a->var;
      }
      if (own) {
        for (u32 i = 0; i < n; i++)
          out.push(e->st->body[i]);
        e = e->st->body[n]->e;
      }
      return nullptr;
    }
    default: return nullptr;
    }
  switch (e->k) {
  case EK::Field:
  case EK::Index: return cxxTempIn(e->a, whole(e->a), out);
  case EK::Deref: return cxxTempIn(e->a, true, out);
  case EK::Call:
  case EK::Block:
  case EK::StructLit: return e->ty->plain()->kind == Type::Struct && !isLval(e) ? &e : nullptr;
  default: return nullptr;
  }
}

// = x, (x) or {x} after a reference to t
Expr* CParser::cxxRefInit(Type* t) {
  if (accept(T_LPAREN)) {
    Expr* e = assignment();
    expect(T_RPAREN);
    return e;
  }
  accept(T_ASSIGN);
  if (k() != T_LBRACE)
    return assignment();
  Loc l = loc();
  if (k(1) != T_RBRACE && k(1) != T_LBRACE && k(1) != T_DOT) {
    // one of the same type or a derived one is bound itself
    TokPos from = savePos();
    at++;
    Expr* e = assignment();
    Type* f = e->ty->plain();
    bool one = f == t->plain() || (f->kind == Type::Struct && t->plain()->kind == Type::Struct && isBaseOf((CStruct*)t->plain()->sd, (CStruct*)f->sd));
    if (one && accept(T_RBRACE))
      return e;
    restorePos(from);
  }
  return cxxBracedExpr(t, l);
}

// what the reference d to t of static storage duration, after pre, points to
Expr* CParser::cxxStaticRef(Declor& d, Type*& t, Expr* ie, bool isAuto, Vec<Stmt*>& pre) {
  if (!ie)
    ie = cxxRefInit(t);
  TempsOf temps(*this, true, true);
  if (isAuto) {
    d.isRvalRef &= !isLval(ie);
    d.cnst |= ie->cConst;
    t = types.unconst(ie->ty);
  }
  return cxxBindRef(ie, t, d.cnst, pre, d.loc, d.isRvalRef, true);
}

Expr* CParser::cxxEvalDefaultArg(const CxxParam& p, CxxFunc* cf, const Loc& callLoc) {
  u32 saved = at;
  CStruct* savedCls = curClass;
  CxxScope* savedNs = curNs;
  u32 savedBase = fnBaseDepth;
  Loc savedSite = srcLocSite;
  if (!srcLocSite.line && callLoc.line)
    srcLocSite = callLoc;
  u32 mark = cf ? cxxEnter(cf->owner ? cf->owner->scope : cf->scope) : enter();
  if (cf) {
    fnBaseDepth = depth;  // no names of the caller
    curClass = cf->bodyClass();
    if (cf->scope)
      curNs = cf->scope;
    if (cf->tmplBindings.n)
      for (const auto& b : cf->tmplBindings)
        cxxBindTmplArg(b.first, b.second, cf->loc);
    cxxBindParams(cf->params, cf->emptyPacks);
  }
  at = p.defStart;
  Expr* e = k() == T_LBRACE ? cxxBracedExpr(p.ty, loc()) : assignment();
  leave(mark);
  at = saved;
  fnBaseDepth = savedBase;
  curClass = savedCls;
  curNs = savedNs;
  srcLocSite = savedSite;
  return e;
}

// the address of a copy of a for a call
Expr* CParser::cxxArgCopy(Expr* a, CStruct* pcs, Vec<Stmt*>& pre, const Loc& l) {
  Var* atmp = newVar(strtab.internf("__arg_%u", statics++), pcs->ty, l);
  atmp->mem = true;
  pre.push(let(atmp, nullptr, l));
  Expr* aAddr = addrOf(nameOf(atmp, l), types.ptr(pcs->ty));
  Vec<Expr*> cargs;
  cargs.push(a);
  cxxConstruct(pcs, aAddr, cargs, l, pre);
  if (pcs->dtorFn) {
    cxxEnsureFuncDefined(pcs->dtorFn);
    Stmt* def = mkS(SK::Defer, l);
    def->then_ = cxxDestruct(pcs, addrOf(nameOf(atmp, l), types.ptr(pcs->ty)), l, false);
    pre.push(def);
  }
  return addrOf(nameOf(atmp, l), types.ptr(pcs->ty));
}

// a as the argument of p: a reference, an object of its own by address, or a value
Expr* CParser::cxxPassArg(Expr* a, const CxxParam& p, Vec<Stmt*>& pre, const Loc& l) {
  if (isBraces(a)) {
    TokPos sv = savePos();
    at = (u32)a->ival;
    a = cxxBracedExpr(p.ty, a->loc);
    restorePos(sv);
  }
  a = cxxChosen(a, p.ty);
  if (p.isRef)
    return cxxBindRef(a, p.ty, p.isConst, pre, l, p.isRvalRef);
  if (!cxxIsNonTrivialByVal(p.ty))
    return convert(a, p.ty, "argument");
  return cxxArgCopy(a, (CStruct*)p.ty->plain()->sd, pre, l);
}

static bool wholeObject(const Expr* p) {
  if (!p || p->ty->plain()->kind != Type::Ptr)
    return false;
  const Type* t = p->ty->plain()->elem->plain();
  while (p->k == EK::Cast)
    p = p->a;
  return p->k == EK::AddrOf && p->a->k == EK::Name && p->a->var && p->a->var->ty->plain() == t;
}

Expr* CParser::cxxCallFunc(CxxFunc* cf, Expr* thisPtr, const Vec<Expr*>& rawArgs, const Loc& l, bool nonVirtual, Expr* vtt) {
  if (cf->isDeleted)
    cError(l, "use of deleted function '%s'", S(cf->name));
  if (cf->access && cf->owner) {
    const Type* o = thisPtr ? thisPtr->ty->plain() : cf->owner->ty;
    o = o->kind == Type::Ptr ? o->elem->plain() : o;
    cxxCheckAccess(o->kind == Type::Struct ? (const CStruct*)o->sd : cf->owner, cf->owner, cf->access, cf->name, l);
  }
  if (noexcOperand) {
    const CStruct* rs = !cf->retRef && cf->retTy->kind == Type::Struct ? (CStruct*)cf->retTy->sd : nullptr;
    throwing += !cxxNothrow(cf) || (rs && rs->dtorFn && !cxxNothrow(rs->dtorFn));
  }
  cxxDefineUsed(cf);
  if (!cf->retRef && !cf->isVirtual && cf->defined && cf->fn && cf->fn->body && !cf->fn->replaceable &&
      cf->fn->body->k == SK::Block && cf->fn->body->body.n >= 1 && cf->fn->body->body[0]->k == SK::Return &&
      cf->fn->body->body[0]->e &&
      (!rawArgs.n || std::string_view(S(cf->name)) == "__is_complete_or_unbounded")) {
    Expr* re = fold(cf->fn->body->body[0]->e);
    if (re->k == EK::Int) {
      Expr* r = num(re->ival, cf->retTy->unqual(), l);
      // the object's expression still has its effects
      Expr* o = thisPtr;
      while (o && o->k == EK::Cast)
        o = o->a;
      if (!hasEffects(o) && !(o && o->k == EK::AddrOf && !isLval(o->a) && cxxNeedsMemberDtor(o->a->ty->plain())))
        return r;
      Vec<Stmt*> ss;
      ss.push(effect(thisPtr));
      return seq(ss, r);
    }
  }
  if (cf->fn && cf->fn->pub)
    noVecAbi(cf->fn->ty, l);
  Vec<Stmt*> pre;
  Vec<Expr*> av;
  Vec<Type*> ts;
  Expr* recvPtr = nullptr;
  if (cf->owner && cf->member != MK_STATIC) {
    Type* wantPtr = types.ptr(cf->owner->ty);
    Expr* tp = thisPtr;
    if (cf->isVirtual && !nonVirtual && !cf->isPure && thisPtr->ty->plain()->kind == Type::Ptr) {
      const Type* et = thisPtr->ty->plain()->elem->plain();
      const CStruct* cs = et->kind == Type::Struct ? (const CStruct*)et->sd : nullptr;
      if ((cs && cs->isFinal) || wholeObject(thisPtr))
        nonVirtual = true;
    }
    if (tp->ty->plain() != wantPtr) {
      if (tp->ty->plain()->kind == Type::Ptr && tp->ty->plain()->elem->plain()->kind == Type::Struct)
        tp = cxxToBase(tp, cf->owner, l);
      else
        tp = retype(tp, wantPtr);
    }
    if (cf->isVirtual && !nonVirtual) {
      Var* pv = newVar(strtab.internf("__vthis_%u", statics++), wantPtr, l);
      pre.push(let(pv, tp, l));
      recvPtr = nameOf(pv, l);
      av.push(nameOf(pv, l));
    } else {
      av.push(tp);
    }
    ts.push(wantPtr);
    if (vtt) {
      av.push(vtt);
      ts.push(vtt->ty);
    }
  }
  u32 np = cf->params.n;
  u32 totalArgs = rawArgs.n < np ? np : rawArgs.n;
  for (u32 i = 0; i < totalArgs; i++) {
    Expr* a = i < rawArgs.n ? rawArgs[i] : cxxEvalDefaultArg(cf->params[i], cf, l);
    if (i < np) {
      const CxxParam& p = cf->params[i];
      a = cxxPassArg(a, p, pre, l);
      ts.push(argTy(p));
    } else if (cxxIsNonTrivialByVal(a->ty)) {
      a = cxxArgCopy(a, (CStruct*)a->ty->plain()->sd, pre, l);
      ts.push(a->ty);
    } else {
      a = promote(a);
      if (a->ty->plain() == types.tf32)
        a = cast(a, types.tf64);
      ts.push(a->ty->plain());
    }
    av.push(a);
  }
  Type* astRet = retTy(cf);
  Func* target = vtt ? cxxPartFn(cf) : cf->fn;
  if (m.emitEhFrame && (cf->nothrow || cf->member == MK_DTOR))
    target->nothrow |= cxxNothrow(cf);
  if (!cf->isVariadic && cf->fn && cf->fn->ty && cf->fn->ty->params.n == ts.n) {
    bool needRefresh = false;
    for (u32 ti = 0; ti < ts.n; ti++)
      if (ts[ti]->kind == Type::Ptr && cf->fn->ty->params[ti]->kind == Type::Struct)
        needRefresh = true;
    if (needRefresh)
      cf->fn->ty = types.fn(cf->fn->ret, ts);
  }
  if (astRet->kind != Type::Void)
    needComplete(astRet, l);
  if (!cf->retRef && astRet->kind == Type::Struct && ((CStruct*)astRet->sd)->dtorFn)
    cxxEnsureFuncDefined(((CStruct*)astRet->sd)->dtorFn);
  if (!(cf->isVirtual && !nonVirtual && recvPtr))
    cxxUseFn(target, l);
  Expr* e = mk(EK::Call, astRet, l);
  u32 named = ~0u;
  if (cf->isVariadic) {
    named = np + (cf->owner && cf->member != MK_STATIC);
    varArgs(av, ts, named, astRet, l);
  }
  if (cf->isVirtual && !nonVirtual && recvPtr) {
    e->a = cxxVirtualFn(recvPtr, cf->vslot, types.fn(astRet, ts, cf->isVariadic, false, named), l);
  } else if (cf->isVariadic) {
    Type* callFnTy = types.fn(astRet, ts, true, false, named);
    if (!cf->fn->checked && cf->fn->pub)
      callVariant(e, cf->fn, callFnTy);
    else {
      Expr* fnExpr = mk(EK::Name, cf->fn->ty, l);
      fnExpr->fn = cf->fn;
      e->a = retype(fnExpr, callFnTy);
    }
  } else {
    e->fn = target;
  }
  e->args = A.slice(av);
  if (i64 v; cf->isConstexpr && e->fn && e->fn->body && !pre.n && !cf->retRef && isInt(astRet) && cxxEvalInt(e, v))
    return num((u64)v, astRet, l);
  Expr* res = cf->retRef ? deref(e, l) : e;
  res->cConst = cf->retConst && astRet->kind == Type::Struct;
  if (cf->retRef) {
    if (cf->retConst)
      res->cConst = true;
    if (cf->retRvalRef)
      res->cXval = true;
  }
  if (pre.n) {
    if (cf->retRef) {
      // Keep reference lvalue by storing pointer in temp before dereferencing outside seq
      Var* rp = newVar(strtab.internf("__retref_%u", statics++), astRet, l);
      pre.push(let(rp, e, l));
      Expr* blk = seq(pre, nameOf(rp, l));
      Expr* d = deref(blk, l);
      d->cConst = cf->retConst;
      d->cXval = cf->retRvalRef;
      return d;
    }
    return seq(pre, res);
  }
  return res;
}

void CParser::cxxCollectFreeOps(Sym opSym, Type* t1, Type* t2, Vec<CxxFunc*>& out,
                                Vec<CxxFuncTmpl*>* outTmpls) const {
  Vec<Type*> ts;
  ts.push(t1);
  if (t2)
    ts.push(t2);
  cxxCollectFns(opSym, out, outTmpls);
  cxxCollectAdl(opSym, ts, out, outTmpls);
}

Ent* CParser::cxxSeenOf(Ent* e) const {
  if (e->k != Ent::Overload)
    return nullptr;
  auto later = [&](auto* fs) {
    bool r = false;
    for (u32 i = 0; fs && i < fs->n; i++)
      r |= (*fs)[i]->pos > seenAt();
    return r;
  };
  if (!later(e->overloads) && !later(e->ftmpls))
    return e;
  Ent* r = A.make<Ent>(*e);
  auto seen = [&](auto*& fs) {
    if (!fs)
      return false;
    auto* some = A.make<std::remove_reference_t<decltype(*fs)>>();
    for (auto* f : *fs)
      if (f->pos <= seenAt())
        some->push(f);
    fs = some;
    return some->n != 0;
  };
  const bool fns = seen(r->overloads), tmpls = seen(r->ftmpls);
  return fns || tmpls ? r : nullptr;
}

// f(entity, of a friend) of name's in sc and its inline namespaces, all: also those its using-directives name
template <class F>
bool CParser::cxxEachNs(CxxScope* sc, Sym name, bool all, u32 gen, F&& f) const {
  if (sc->visitGen == gen)
    return false;
  sc->visitGen = gen;
  Ent* e = sc->findEnt(name);
  if (all)
    e = cxxSeen(e);
  if (e)
    f(e, false);
  bool any = e;
  for (CxxScope* u : sc->usedNs)
    if (all || u->isInline)
      any |= cxxEachNs(u, name, all, gen, f);
  if (Ent* x = !all && sc->friends ? sc->friends->findEnt(name) : nullptr)
    f(x, true);
  return any;
}

template <class T>
static bool addOnce(Vec<T>& v, T x) {
  for (T y : v)
    if (y == x)
      return false;
  v.push(x);
  return true;
}

static void addFns(const Ent* e, Vec<CxxFunc*>& cands, Vec<CxxFuncTmpl*>* tmpls) {
  if (!e || e->k != Ent::Overload)
    return;
  if (e->overloads)
    for (CxxFunc* f : *e->overloads)
      addOnce(cands, f);
  if (tmpls && e->ftmpls)
    for (CxxFuncTmpl* ft : *e->ftmpls)
      addOnce(*tmpls, ft);
}

// a function that a block declares: hides those of the scopes around it ([basic.scope.hiding]/1)
void CParser::cxxBindBlockFn(CxxFunc* f, const Loc& l) {
  Ent* e = get(names, f->name);
  const bool same = e && e->k == Ent::Overload && e->depth == depth && (!globalNs || e != globalNs->findEnt(f->name));
  if (!same || !e->blockFns) {
    Vec<CxxFunc*>* fns = A.make<Vec<CxxFunc*>>();
    if (same)  // a using-declaration's
      addFns(e, *fns, nullptr);
    else
      e = bind(f->name, Ent::Overload, nullptr, l);
    e->overloads = fns;
    e->blockFns = true;
  }
  addOnce(*e->overloads, f);
}

// [namespace.qual]/2: the functions of the namespace sc and its inline ones, without any
// those of all that its using-directives name. e: the first ones
Ent* CParser::cxxFnsIn(CxxScope* sc, Ent* e) const {
  if (!sc->usedNs.n || sc->isClass || e->k != Ent::Overload)
    return e;
  const Sym name = e->overloads && e->overloads->n ? (*e->overloads)[0]->name : (*e->ftmpls)[0]->name;
  Vec<CxxFunc*> fns;
  Vec<CxxFuncTmpl*> tmpls;
  Vec<CxxScope*> seen;
  auto collect = [&](auto& self, CxxScope* ns) -> void {
    if (!addOnce(seen, ns) || cxxEachNs(ns, name, false, ++scopeVisitGen, [&](Ent* x, bool friends) {
          if (!friends)
            addFns(cxxSeen(x), fns, &tmpls);
        }))
      return;
    for (CxxScope* u : ns->usedNs)
      self(self, u);
  };
  collect(collect, sc);
  if (fns.n + tmpls.n <= (e->overloads ? e->overloads->n : 0) + (e->ftmpls ? e->ftmpls->n : 0))
    return e;
  Ent* r = A.make<Ent>(*e);
  r->overloads = fns.n ? A.make<Vec<CxxFunc*>>(std::move(fns)) : nullptr;
  r->ftmpls = tmpls.n ? A.make<Vec<CxxFuncTmpl*>>(std::move(tmpls)) : nullptr;
  return r;
}

// the functions that unqualified lookup finds in namespaces: all of the innermost that has one
void CParser::cxxCollectFns(Sym name, Vec<CxxFunc*>& cands, Vec<CxxFuncTmpl*>* tmpls) const {
  auto add = [&](const Ent* e, bool) { addFns(e, cands, tmpls); };
  const u32 gen = ++scopeVisitGen;
  for (u32 i = blockUsedNs.n; i-- > 0 && blockUsedNs[i].second;)
    cxxEachNs(blockUsedNs[i].second, name, true, gen, add);
  for (CxxScope* sc = curNs; sc; sc = sc->parent)
    if (cxxEachNs(sc, name, true, gen, add))
      return;
}

// the functions of the namespaces associated with types ([basic.lookup.argdep])
void CParser::cxxCollectAdl(Sym name, const Vec<Type*>& types, Vec<CxxFunc*>& cands, Vec<CxxFuncTmpl*>* tmpls) const {
  Vec<const CStruct*> classes, whole;
  Vec<CxxScope*> scopes;
  // the namespace around sc, that around an inline one too
  auto addNs = [&](CxxScope* sc) {
    while (sc && sc->isClass)
      sc = sc->parent;
    while (sc && sc->isInline && sc->parent)
      sc = sc->parent;
    if (sc)
      addOnce(scopes, sc);
  };
  auto addClass = [&](auto& self, const CStruct* c) -> void {
    if (!addOnce(classes, c))
      return;
    addNs(c->scope);
    for (const CStruct::BaseSub& b : c->cxxBases)
      if (b.base)
        self(self, b.base);
  };
  auto collect = [&](auto& self, Type* t) -> void {
    if (!t)
      return;
    t = t->unqual();
    while (t->kind == Type::Ptr || t->kind == Type::Array)
      t = t->elem->unqual();
    if (const MemberPtrInfo* mi = findMemberPtr(t)) {
      self(self, mi->cls->ty);
      return self(self, mi->elem);
    }
    if (isFnType(t))
      t = t->elem;
    if (t->kind == Type::Fn) {
      self(self, t->elem);
      for (Type* p : t->params)
        self(self, p);
      return;
    }
    const CxxScope* sc = enumScopeOf(t);
    if (t->kind == Type::Struct) {
      const CStruct* c = (const CStruct*)t->sd;
      if (!addOnce(whole, c))
        return;
      sc = c->scope;
      addClass(addClass, c);
      auto arg = [&](const CxxTmplArg& a) {
        if (a.tmplEnt)
          addNs(a.tmplEnt->k == Ent::AliasTmpl ? a.tmplEnt->atmpl->scope : a.tmplEnt->ctmpl->scope);
        else if (a.isType)
          self(self, a.ty);
      };
      for (const CxxTmplArg& a : c->tmplArgs)
        if (a.isPack && a.packElems)
          for (const CxxTmplArg& e : *a.packElems)
            arg(e);
        else
          arg(a);
    }
    if (!sc)
      return;
    if (sc->parent && sc->parent->isClass && sc->parent->cls)
      addOnce(classes, (const CStruct*)sc->parent->cls);
    addNs(sc->parent);
  };
  for (Type* t : types)
    collect(collect, t);
  auto add = [&](const Ent* e, bool friends) {
    auto found = [&](const CStruct* f) {
      bool r = !friends || !f;
      for (const CStruct* c : classes)
        r |= c == f || (c->tmpl && f && c->tmpl == f->tmpl);
      return r;
    };
    if (e->k != Ent::Overload)
      return;
    if (e->overloads)
      for (CxxFunc* f : *e->overloads)
        if (f->manyFriends || found(f->friendClass))
          addOnce(cands, f);
    if (tmpls && e->ftmpls)
      for (CxxFuncTmpl* ft : *e->ftmpls)
        if (found(ft->friendClass))
          addOnce(*tmpls, ft);
  };
  const u32 gen = ++scopeVisitGen;
  for (CxxScope* sc : scopes)
    cxxEachNs(sc, name, false, gen, add);
}

// the functions 'operator new' or 'operator delete' for t; true: of its class ([expr.new]/9, [expr.delete]/10)
bool CParser::cxxAllocFns(bool isNew, bool isArray, Type* t, bool global, Vec<CxxFunc*>& fns, Vec<CxxFuncTmpl*>& tmpls) {
  Sym op = strtab.internf("operator %s%s", isNew ? "new" : "delete", isArray ? "[]" : "");
  while (t->kind == Type::Array)
    t = t->elem;
  if (!global && t->kind == Type::Struct) {
    cxxCollectMethods((CStruct*)t->sd, op, fns, &tmpls);
    if (fns.n || tmpls.n)
      return true;
  }
  if (Ent* e = cxxLookupInScope(globalNs, op, false); e && e->k == Ent::Overload) {
    for (u32 i = 0; e->overloads && i < e->overloads->n; i++)
      fns.push((*e->overloads)[i]);
    for (u32 i = 0; e->ftmpls && i < e->ftmpls->n; i++)
      tmpls.push((*e->ftmpls)[i]);
  }
  return false;
}

// [basic.align]/3: aligned to more than operator new does by itself
bool CParser::cxxOverAligned(Type* t) {
  while (t->plain()->kind == Type::Array)
    t = t->plain()->elem;
  return cxxStd >= 2017 && t->kind != Type::Void && t->align() > cNewAlign(T);
}

// std::align_val_t, null: not declared, so no function takes one
Type* CParser::cxxAlignVal() {
  CxxScope* std = cxxLookupScopeIn(globalNs, strtab.intern("std"));
  const Ent* e = std ? cxxLookupInScope(std, strtab.intern("align_val_t"), true) : nullptr;
  return e && e->ty ? e->ty->unqual() : nullptr;
}

// the C++ library's ::operator new(size_t, align_val_t) or operator delete(void*, align_val_t)
Func* CParser::cxxAlignedFn(bool isNew, bool isArray, const Loc& l) {
  Type *pv = types.ptr(types.tvoid), *sz = tuintptr();
  StrBuf nm;
  nm.put(isNew ? "_Zn" : "_Zd").put(isArray ? 'a' : isNew ? 'w'
                                                          : 'l');
  mangleType(nm, isNew ? sz : pv);
  nm.put("St11align_val_t");
  return isNew ? cxxEhFn(nm.c_str(), pv, {sz, sz}, l) : cxxEhFn(nm.c_str(), types.tvoid, {pv, sz}, l, true);
}

static bool takes(const CxxFunc* f, const Type* t) {
  for (u32 k = 1; k < f->params.n; k++)
    if (!f->params[k].isRef && f->params[k].ty->unqual() == t)
      return true;
  return false;
}

// the usual deallocation function ([expr.delete]/10): with the alignment where
// t needs it, a class's without a size if it has that, the global one with it
// where it is known
CxxFunc* CParser::cxxUsualDelete(Type* t, bool isArray, bool global, bool known, bool& cls) {
  Vec<CxxFunc*> fns;
  Vec<CxxFuncTmpl*> tmpls;
  cls = cxxAllocFns(false, isArray, t, global, fns, tmpls);
  const Type* av = cxxAlignVal();
  CxxFunc* found[2][2] = {};  // aligned, sized
  for (CxxFunc* f : fns) {
    const bool sized = takes(f, tsize), aligned = av && takes(f, av);
    if (f->params.n == 1u + sized + aligned)
      found[aligned][sized] = f;
  }
  const bool over = cxxOverAligned(t);
  CxxFunc** to = found[over];
  if (cls && !to[0] && !to[1])
    to = found[!over];
  // (C++14 has the global one with it)
  return (cls ? to[0] != nullptr : !known || cxxStd < 2014 || !to[1]) ? to[0] : to[1];
}

// the one for the arguments of the allocation function a ([expr.new]/22)
CxxFunc* CParser::cxxPlacementDelete(CxxFunc* a, Type* t, bool isArray, bool global) {
  Vec<CxxFunc*> fns;
  Vec<CxxFuncTmpl*> tmpls;
  cxxAllocFns(false, isArray, t, global, fns, tmpls);
  for (CxxFunc* f : fns) {
    bool same = f->params.n == a->params.n;
    for (u32 i = 1; same && i < f->params.n; i++)
      same = argTy(f->params[i]) == argTy(a->params[i]);
    if (same)
      return f;
  }
  return nullptr;
}

// the bytes before an array's elements, with their number (Itanium C++ ABI 2.7)
u64 CParser::cxxCookie(Type* t, bool global) {
  t = t->unqual();
  bool cls = false;
  if (t->kind != Type::Struct)
    return 0;
  CxxFunc* f = ((CStruct*)t->sd)->dtorFn ? nullptr : cxxUsualDelete(t, true, global, false, cls);
  return ((CStruct*)t->sd)->dtorFn || (f && takes(f, tsize)) ? alignUp(types.ptrBytes, t->align()) : 0;
}

// used: the allocation function called, null: none of the program's or the reserved placement
Expr* CParser::cxxNewCall(Type* t, Expr* bytes, bool isArray, bool global, Vec<Expr*>& place, const Loc& l, CxxFunc*& used) {
  Vec<CxxFunc*> fns;
  Vec<CxxFuncTmpl*> tmpls;
  Vec<CxxTmplArg> none;
  Vec<Expr*> args;
  bool cls = cxxAllocFns(true, isArray, t, global, fns, tmpls);
  auto resolve = [&](Type* align) {
    Vec<bool> lv, cs;
    args.clear();
    args.push(bytes);
    if (align)
      args.push(retype(num(t->align(), tuintptr(), l), align));
    for (Expr* a : place)
      args.push(a);
    for (Expr* a : args) {
      lv.push(isLval(a));
      cs.push((bool)a->cConst);
    }
    return fns.n || tmpls.n ? cxxResolveCall(fns, tmpls, none, false, args, lv, cs, l, "operator new", true) : nullptr;
  };
  // [expr.new]/19: with the alignment first where t needs it, for others if there is nothing else
  const bool over = cxxOverAligned(t);
  Type* av = cxxAlignVal();
  used = over && !av ? nullptr : resolve(over ? av : nullptr);
  if (!used && (over ? cls || place.n : av && fns.n))
    used = resolve(over ? nullptr : av);
  // [new.delete.placement]: gives its argument
  if (!cls && place.n == 1 && (used ? used->params.n == 2 && used->params[1].ty->unqual() == types.ptr(types.tvoid) : isPtr(place[0]->ty))) {
    used = nullptr;
    return retype(rv(place[0]), types.ptr(types.tvoid));
  }
  if (used)
    return cxxCallFunc(used, nullptr, args, l);
  if (cls || place.n)
    cError(l, "no matching 'operator new'");
  throwing++;
  if (!over)
    return cxxAllocCall(bytes, l);
  auto align = [&] { return num(t->align(), tuintptr(), l); };
  args.clear();
  if (!cxxOwnAligned()) {
    args.push(bytes), args.push(align());
    return cxxCallDirectFn(cxxAlignedFn(true, isArray, l), args, l);
  }
  // an aligned part of malloc's memory, whose address is before it
  Type* pp = types.ptr(types.ptr(types.tvoid));
  Vec<Stmt*> ss, ok;
  const u64 max = lowMask(8 * types.ptrBytes), al = t->align();
  Var *bv = newVar(strtab.internf("__new_a_%u", statics++), tuintptr(), l), *all = newVar(0, tuintptr(), l),
      *at = newVar(0, tuintptr(), l);
  ss.push(let(bv, bytes, l));
  Expr* total = select(mkBin(T_GT, nameOf(bv, l), num(max - al, tuintptr(), l), types.tbool, l), num(max, tuintptr(), l),
                       mkBin(T_PLUS, nameOf(bv, l), align(), tuintptr(), l), l);
  ss.push(let(all, retype(cxxAllocCall(total, l), tuintptr()), l));
  ss.push(let(at, num(0, tuintptr(), l), l));
  ok.push(store(nameOf(at, l), mkBin(T_AMP, mkBin(T_PLUS, nameOf(all, l), align(), tuintptr(), l), num(~(u64)(t->align() - 1), tuintptr(), l), tuintptr(), l)));
  ok.push(store(deref(retype(mkBin(T_MINUS, nameOf(at, l), num(types.ptrBytes, tuintptr(), l), tuintptr(), l), pp), l), retype(nameOf(all, l), pp->elem)));
  Stmt* ifs = mkS(SK::If, l);
  ifs->e = mkBin(T_NE, nameOf(all, l), num(0, tuintptr(), l), types.tbool, l);
  ifs->then_ = mkS(SK::Block, l);
  ifs->then_->body = A.slice(ok);
  ss.push(ifs);
  return seq(ss, retype(nameOf(at, l), pp->elem));
}

Stmt* CParser::cxxDeleteCall(Type* t, Expr* ptr, Expr* bytes, bool isArray, bool global, const Loc& l) {
  bool cls = false;
  CxxFunc* f = cxxUsualDelete(t, isArray, global, bytes != nullptr, cls);
  if (!f && cls)
    cError(l, "no usual 'operator delete' for %s", tn(t));
  const bool over = cxxOverAligned(t);
  Type* pv = types.ptr(types.tvoid);
  if (!f && over && cxxOwnAligned())
    ptr = deref(retype(mkBin(T_MINUS, retype(ptr, tuintptr()), num(types.ptrBytes, tuintptr(), l), tuintptr(), l), types.ptr(pv)), l);
  if (!f && (!over || cxxOwnAligned()))
    return cxxFreeCall(ptr, l);
  Vec<Expr*> args;
  args.push(retype(ptr, pv));
  if (!f) {
    args.push(num(t->align(), tuintptr(), l));
    return exprStmt(cxxCallDirectFn(cxxAlignedFn(false, isArray, l), args, l));
  }
  for (u32 k = 1; k < f->params.n; k++)
    args.push(f->params[k].ty->unqual() == tsize ? bytes : retype(num(t->align(), tuintptr(), l), f->params[k].ty->unqual()));
  return exprStmt(cxxCallFunc(f, nullptr, args, l));
}

Expr* CParser::cxxNewExpr(const Loc& l) {
  bool global = accept(C_DCOLON);
  at++;  // consume 'new'
  Vec<Expr*> placeArgs;
  if (k() == T_LPAREN && !isType(1)) {
    at++;
    if (k() != T_RPAREN)
      do {
        placeArgs.push(assignment());
      } while (accept(T_COMMA));
    expect(T_RPAREN);
  }
  Type* elemTy = nullptr;
  CtadGuard ctadGuard{*this, ctadInit, ctadLams.n};
  CxxScope* q = nullptr;
  u32 nm = 0;
  const bool qual = peekScopePrefix(0, q, nm);
  Ent* e = k(nm) != T_IDENT || key(nm) || (k(nm + 1) != T_LPAREN && k(nm + 1) != T_LBRACE) ? nullptr
           : qual                                                                          ? cxxLookupInScope(q, peek(nm).s, false)
                                                                                           : cxxLookupName(peek().s);
  u32 in = 0;
  const Ent* self = e && e->k == Ent::ClassTmpl ? cxxLookupTypeAt(0, &in) : nullptr;  // the class whose member this is
  if (e && e->k == Ent::ClassTmpl && (!self || self->k == Ent::ClassTmpl)) {
    ctadInit = true;
    at += nm + 1;
    elemTy = cxxCtadOf(e->ctmpl, l)->ty;
  } else if (k() == T_LPAREN && isType(1)) {
    at++;
    elemTy = typeName_();
    expect(T_RPAREN);
  } else {
    Spec sp;
    specifiers(sp);
    elemTy = sp.ty;
    while (accept(T_STAR)) {
      elemTy = ptrTo(elemTy);
      while (key() == K_const || key() == K_volatile || key() == K_restrict)
        at++;
    }
  }
  needComplete(elemTy, l);
  cxxCheckAbstract(elemTy, l);
  CxxFunc* alloc = nullptr;
  Expr* size = nullptr;
  Vec<Stmt*> ss;
  // the memory by the allocation function, its arguments kept for the matching operator delete
  auto allocate = [&](bool isArray) {
    if (placeArgs.n && cxxByCtor(elemTy))
      for (Expr*& a : placeArgs) {
        bool lval = isLval(a);
        Type* t = lval ? types.ptr(full(a->ty, a->cConst)) : a->ty->unqual();
        if (!lval && t->kind == Type::Struct)
          continue;
        Var* v = newVar(strtab.internf("__new_a_%u", statics++), t, l);
        ss.push(let(v, lval ? addrOf(a, t) : a, l));
        bool cnst = a->cConst;
        a = lval ? deref(nameOf(v, l), l) : nameOf(v, l);
        a->cConst = cnst;
      }
    return cxxNewCall(elemTy, size, isArray, global, placeArgs, l, alloc);
  };
  // an exception of a constructor destroys the n elements there are, last
  // first, and frees the memory at p
  auto undoNew = [&](Vec<Stmt*>& ss, Var* p, Var* elems, Var* n, Type* t) {
    CStruct* cs = (CStruct*)t->sd;
    Vec<Stmt*> undo, one;
    if (n && cs->dtorFn) {
      one.push(cxxDestruct(cs, addrOf(index(nameOf(elems, l), nameOf(n, l), l), types.ptr(t)), l, false));
      undo.push(countDown(n, one, l));
    }
    if (!placeArgs.n)
      undo.push(cxxDeleteCall(elemTy, nameOf(p, l), size, n != nullptr, global, l));
    else if (CxxFunc* pd = alloc ? cxxPlacementDelete(alloc, elemTy, n != nullptr, global) : nullptr) {
      Vec<Expr*> as;
      as.push(retype(nameOf(p, l), types.ptr(types.tvoid)));
      if (alloc->params.n > 1 && alloc->params[1].ty->unqual() == cxxAlignVal())
        as.push(retype(num(elemTy->align(), tuintptr(), l), cxxAlignVal()));
      for (Expr* a : placeArgs)
        as.push(a);
      undo.push(exprStmt(cxxCallFunc(pd, nullptr, as, l)));
    }
    if (!undo.n)
      return (Stmt*)nullptr;
    Stmt* b = mkS(SK::Block, l);
    b->body = A.slice(undo);
    return cxxOnThrow(b, ss);
  };
  // [expr.new]/20: nothing is initialized at null
  auto ifAllocated = [&](bool mayFail, Var* p, Vec<Stmt*>& init) {
    if (!mayFail) {
      for (Stmt* i : init)
        ss.push(i);
      return;
    }
    Stmt* c = mkS(SK::If, l);
    c->e = isTrue(nameOf(p, l));
    c->then_ = mkS(SK::Block, l);
    c->then_->body = A.slice(init);
    ss.push(c);
  };
  // Array new[n]
  const bool named = elemTy->plain()->kind == Type::Array && k() != T_LBRACK;
  if (named || accept(T_LBRACK)) {
    Expr* rawCount = named ? num(elemTy->plain()->len, tuintptr(), l) : k() == T_RBRACK ? nullptr
                                                                                        : rv(expr());
    Expr* countExpr = rawCount ? cast(rawCount, tuintptr()) : nullptr;
    const bool signedCount = (rawCount && rawCount->ty->unqual()->isInt() && rawCount->ty->unqual()->sign) ||
                             (countExpr && countExpr->k == EK::Cast && countExpr->a->ty->unqual()->isInt() &&
                              countExpr->a->ty->unqual()->sign);
    if (named)
      elemTy = elemTy->plain()->elem;
    else
      expect(T_RBRACK);
    if (k() == T_LBRACK)
      elemTy = suffix(elemTy, nullptr, false);
    needComplete(elemTy, l);
    u64 inner = 1;
    Type* one = elemTy->unqual();
    for (; one->kind == Type::Array; one = one->elem->unqual())
      inner *= one->len;
    bool value = false;
    Vec<Stmt*> init, listPre;
    Expr* list = nullptr;
    Type* listTy = types.array(elemTy, 0);
    if (accept(T_LPAREN)) {
      expect(T_RPAREN);
      value = true;
    } else if (k() == T_LBRACE) {
      value = true;
      if (k(1) == T_RBRACE)
        at += 2;
      else
        list = initializer(listTy, l, &listPre);
    }
    u64 given = list ? listTy->len : 0;
    if (!countExpr && !list)
      cError(l, "the array of 'new' has no length");
    if (countExpr && countExpr->k == EK::Int && countExpr->ival < given)
      cError(l, "too many initializers");
    Var* nv = newVar(strtab.internf("__new_n_%u", statics++), tuintptr(), l);
    ss.push(let(nv, countExpr ? countExpr : num(given, tuintptr(), l), l));
    // a length that does not fit asks for the greatest size, which no allocation has
    const u64 max = lowMask(8 * types.ptrBytes), each = inner * one->size();
    u64 hdrSz = cxxCookie(one, global), extra = hdrSz;
    if (cxxOverAligned(one) && cxxOwnAligned())
      extra += one->align();
    u64 limit = each ? (max - extra) / each : max;
    if (signedCount && limit > (max >> 1))
      limit = max >> 1;
    const bool fixed = !countExpr || countExpr->k == EK::Int;
    if ((countExpr && fixed ? countExpr->ival : given) > limit)
      cError(l, "the array of 'new' is too large");
    size = mkBin(T_STAR, nameOf(nv, l), num(each, tuintptr(), l), tuintptr(), l);
    if (hdrSz)
      size = mkBin(T_PLUS, size, num(hdrSz, tuintptr(), l), tuintptr(), l);
    if (!fixed) {
      Expr* more = given ? mkBin(T_MINUS, nameOf(nv, l), num(given, tuintptr(), l), tuintptr(), l) : nameOf(nv, l);
      size = select(mkBin(T_GT, more, num(limit - given, tuintptr(), l), types.tbool, l), num(max, tuintptr(), l), size, l);
    }
    Var* sizeV = newVar(strtab.internf("__new_s_%u", statics++), tuintptr(), l);
    ss.push(let(sizeV, size, l));
    size = nameOf(sizeV, l);
    if (inner != 1)
      ss.push(store(nameOf(nv, l), mkBin(T_STAR, nameOf(nv, l), num(inner, tuintptr(), l), tuintptr(), l)));
    Type *pu8 = types.ptr(types.tu8), *pone = types.ptr(one);
    Var* rawV = newVar(strtab.internf("__new_raw_%u", statics++), pu8, l);
    Expr* raw = allocate(true);
    ss.push(let(rawV, retype(raw, pu8), l));
    if (placeArgs.n && !alloc)
      hdrSz = 0;
    const bool mayFail = alloc && cxxNothrow(alloc);
    Var* ptrV = newVar(strtab.internf("__new_p_%u", statics++), pone, l);
    ss.push(let(ptrV, cxxPtrAdjust(nameOf(rawV, l), pone, (i64)hdrSz, l, mayFail), l));
    // (ABI 2.7: the number of elements right before the first)
    if (hdrSz)
      init.push(store(deref(cxxPtrAdjust(nameOf(ptrV, l), types.ptr(tuintptr()), -(i64)types.ptrBytes, l), l), nameOf(nv, l)));
    if (value || cxxNeedsMemberCtor(one)) {
      Var* iv = newVar(strtab.internf("__new_i_%u", statics++), tuintptr(), l);
      init.push(let(iv, num(0, tuintptr(), l), l));
      Stmt* going = cxxByCtor(one) ? undoNew(init, rawV, ptrV, iv, one) : nullptr;
      for (Stmt* s : listPre)
        init.push(s);
      if (list) {
        cxxInitAs(deref(retype(nameOf(ptrV, l), types.ptr(listTy)), l), list, l, init);
        init.push(store(nameOf(iv, l), num(given * inner, tuintptr(), l)));
      }
      // a list for all elements leaves none to construct without a value
      if (!list || (countExpr && (countExpr->k != EK::Int || countExpr->ival != given))) {
        Vec<Stmt*> lb;
        Expr* elem = index(nameOf(ptrV, l), nameOf(iv, l), l);
        if (value && one->kind == Type::Struct)
          cxxValueInit((CStruct*)one->sd, addrOf(elem, pone), l, lb);
        else if (value)
          lb.push(store(elem, zero(one, l)));
        cxxConstructMember(one, elem, lb, l);
        init.push(countUp(iv, nameOf(nv, l), lb, l));
      }
      cxxEndThrow(going, init);
    }
    ifAllocated(mayFail, ptrV, init);
    return seq(ss, prvalue(nameOf(ptrV, l), types.ptr(elemTy)));
  }
  // Single object new T[(args)] or new T{args}
  Vec<Expr*> initArgs;
  bool hasParens = false, fromBraced = false, directAggBrace = false;
  if (accept(T_LPAREN)) {
    hasParens = true;
    cxxParseArgList(initArgs, nullptr, nullptr, T_RPAREN);
    expect(T_RPAREN);
  } else if (k() == T_LBRACE) {
    hasParens = true;
    fromBraced = true;
    if (elemTy->plain()->kind == Type::Struct && !((CStruct*)elemTy->plain()->sd)->hasUserCtor &&
        !((CStruct*)elemTy->plain()->sd)->hasVptr && k(1) != T_RBRACE) {
      directAggBrace = true;
    } else {
      at++;
      cxxParseArgList(initArgs, nullptr, nullptr, T_RBRACE);
      expect(T_RBRACE);
    }
  }
  size = num(elemTy->size(), tuintptr(), l);
  Expr* raw = allocate(false);
  Var* ptrV = newVar(strtab.internf("__new_p_%u", statics++), types.ptr(elemTy), l);
  ss.push(let(ptrV, retype(raw, types.ptr(elemTy)), l));
  Vec<Stmt*> init;
  if (elemTy->plain()->kind == Type::Struct) {
    CStruct* cs = (CStruct*)elemTy->plain()->sd;
    Stmt* going = cxxByCtor(elemTy) ? undoNew(init, ptrV, nullptr, nullptr, elemTy->plain()) : nullptr;
    if (directAggBrace) {
      Expr* agg = initializer(elemTy, l, &init);
      cxxInitAs(deref(nameOf(ptrV, l), l), agg, l, init);
    } else {
      if (hasParens && !initArgs.n)
        cxxValueInit(cs, nameOf(ptrV, l), l, init);
      cxxConstruct(cs, nameOf(ptrV, l), initArgs, l, init, false, fromBraced);
    }
    cxxEndThrow(going, init);
  } else if (hasParens) {
    Expr* iv = initArgs.n ? cxxDirect(initArgs[0], elemTy) : zero(elemTy, l);
    init.push(store(deref(nameOf(ptrV, l), l), iv));
  }
  ifAllocated(alloc && cxxNothrow(alloc), ptrV, init);
  return seq(ss, prvalue(nameOf(ptrV, l), ptrV->ty));
}

Expr* CParser::cxxDeleteExpr(const Loc& l) {
  bool global = accept(C_DCOLON);
  at++;  // consume 'delete'
  bool isArray = false;
  if (accept(T_LBRACK)) {
    expect(T_RBRACK);
    isArray = true;
  }
  Expr* p = rv(castExpr());
  if (p->k == EK::Null)
    return zero(types.tvoid, l);
  if (p->ty->plain()->kind != Type::Ptr) {
    Conv c = cxxBuiltinOperand(p, false);
    if (c.conv && c.from->kind == Type::Ptr)
      p = cxxTryConvOp(p, c.from, false, l);
    else
      cError(l, "delete operand must be a pointer");
  }
  Type* memTy = p->ty->plain()->elem;  // with the alignment of a typedef
  while (memTy->plain()->kind == Type::Array)
    memTy = memTy->plain()->elem;
  Type* elemTy = memTy->plain();
  if (elemTy->kind == Type::Struct && complete(elemTy))
    needComplete(elemTy, l);
  Vec<Stmt*> ss;
  Var* pv = newVar(strtab.internf("__del_p_%u", statics++), types.ptr(elemTy), l);
  ss.push(let(pv, retype(p, pv->ty), l));
  Vec<Stmt*> body;
  if (isArray) {
    if (u64 hdrSz = cxxCookie(elemTy, global)) {
      CStruct* cs = (CStruct*)elemTy->sd;
      Var* rawV = newVar(strtab.internf("__del_raw_%u", statics++), types.ptr(types.tu8), l);
      body.push(let(rawV, advance(retype(nameOf(pv, l), types.ptr(types.tu8)), num(hdrSz, tintptr(), l), true, l), l));
      Var* nv = newVar(strtab.internf("__del_n_%u", statics++), tuintptr(), l);
      body.push(let(nv, deref(retype(advance(nameOf(rawV, l), num(hdrSz - types.ptrBytes, tintptr(), l), false, l), types.ptr(tuintptr())), l), l));
      Var* sz = newVar(strtab.internf("__del_s_%u", statics++), tuintptr(), l);
      body.push(let(sz, mkBin(T_PLUS, mkBin(T_STAR, nameOf(nv, l), num(elemTy->size(), tuintptr(), l), tuintptr(), l), num(hdrSz, tuintptr(), l), tuintptr(), l), l));
      Vec<Stmt*> lb;
      lb.push(store(nameOf(nv, l), mkBin(T_MINUS, nameOf(nv, l), num(1, tuintptr(), l), tuintptr(), l)));
      Expr* elemPtr = addrOf(index(nameOf(pv, l), nameOf(nv, l), l), types.ptr(elemTy));
      lb.push(cxxDestruct(cs, elemPtr, l, false));
      Stmt* lblk = mkS(SK::Block, l);
      lblk->body = A.slice(lb);
      Stmt* loop = mkS(SK::While, l);
      loop->e = mkBin(T_GT, nameOf(nv, l), num(0, tuintptr(), l), types.tbool, l);
      loop->then_ = lblk;
      if (cs->dtorFn)
        body.push(loop);
      body.push(cxxDeleteCall(memTy, nameOf(rawV, l), nameOf(sz, l), true, global, l));
    } else {
      body.push(cxxDeleteCall(memTy, nameOf(pv, l), nullptr, true, global, l));
    }
  } else {
    CStruct* cs = elemTy->kind == Type::Struct ? (CStruct*)elemTy->sd : nullptr;
    Expr* sz = elemTy->kind != Type::Void && complete(elemTy) ? num(elemTy->size(), tuintptr(), l) : nullptr;
    if (cs && cs->dtorFn && cs->dtorFn->isVirtual && (!cs->isFinal || cs->dtorFn->isPure)) {
      Vec<Expr*> args;
      if (global) {
        // the whole object's memory
        Var* whole = newVar(strtab.internf("__del_raw_%u", statics++), types.ptr(types.tvoid), l);
        body.push(let(whole, cxxCastTo(K_dynamic_cast, nameOf(pv, l), whole->ty, l), l));
        body.push(cxxDestruct(cs, nameOf(pv, l), l, true));
        body.push(cxxDeleteCall(elemTy, nameOf(whole, l), nullptr, false, true, l));
      } else {
        // the deleting destructor (ABI 2.5.2) knows the class's operator delete
        args.push(nameOf(pv, l));
        Expr* e = mk(EK::Call, types.tvoid, l);
        e->a = cxxVirtualFn(nameOf(pv, l), cs->dtorFn->vslot + 1, cs->dtorFn->fn->ty, l);
        e->args = A.slice(args);
        body.push(exprStmt(e));
      }
    } else {
      if (cs && cs->dtorFn)
        body.push(cxxDestruct(cs, nameOf(pv, l), l, false));
      body.push(cxxDeleteCall(memTy, nameOf(pv, l), sz, false, global, l));
    }
  }
  Stmt* tb = mkS(SK::Block, l);
  tb->body = A.slice(body);
  Stmt* ifs = mkS(SK::If, noLoc);
  ifs->e = mkBin(T_NE, nameOf(pv, noLoc), mk(EK::Null, pv->ty, noLoc), types.tbool, noLoc);
  ifs->then_ = tb;
  ss.push(ifs);
  Stmt* outer = mkS(SK::Block, l);
  outer->body = A.slice(ss);
  Expr* e = mk(EK::Block, types.tvoid, l);
  e->st = outer;
  return e;
}

// a cast of e to a reference to t, kind 0: (T&)e
Expr* CParser::cxxRefCast(u8 kind, Expr* e, Type* t, bool isConst, bool isRvalRef, const Loc& l) {
  Type* tp = t->unqual();
  Type* fp = e->ty->unqual();
  Expr* p = nullptr;
  bool related = (!kind || kind == K_static_cast) && tp->kind == Type::Struct && fp->kind == Type::Struct &&
                 (isBaseOf((CStruct*)tp->sd, (CStruct*)fp->sd) || isBaseOf((CStruct*)fp->sd, (CStruct*)tp->sd));
  Vec<Stmt*> pre;
  if (isFnType(tp)) {
    p = cxxBindRef(e, t, isConst, pre, l, isRvalRef);
  } else if (kind == K_dynamic_cast && tp->kind == Type::Struct && fp->kind == Type::Struct) {
    cxxEnableEh();
    Expr* basePtr = (e->cXval && e->k == EK::Deref) ? e->a : addrOf(e, types.ptr(fp));
    if (isBaseOf((CStruct*)tp->sd, (CStruct*)fp->sd)) {
      p = cxxToBase(basePtr, (CStruct*)tp->sd, l);
    } else {
      Var* srcZti = cxxTypeInfoGlobal(fp, l);
      Var* dstZti = cxxTypeInfoGlobal(tp, l);
      Func* dcFn = cxxEhFn("__dynamic_cast", types.ptr(types.tvoid),
                           {types.ptr(types.tvoid), types.ptr(types.tvoid), types.ptr(types.tvoid), tintptr()}, l);
      Func* badCast = cxxEhFn("__cxa_bad_cast", types.tvoid, {}, l);
      throwing++;
      Vec<Expr*> cargs;
      cargs.push(retype(basePtr, types.ptr(types.tvoid)));
      Expr* sa = mk(EK::Addr, types.ptr(types.tvoid), l);
      sa->var = srcZti;
      cargs.push(sa);
      Expr* da = mk(EK::Addr, types.ptr(types.tvoid), l);
      da->var = dstZti;
      cargs.push(da);
      cargs.push(num((u64)cxxCastHint((CStruct*)fp->sd, (CStruct*)tp->sd), tintptr(), l));
      Expr* callE = mk(EK::Call, types.ptr(types.tvoid), l);
      callE->fn = dcFn;
      callE->args = A.slice(cargs);
      Var* resV = newVar(strtab.internf("__dcr_%u", statics++), types.ptr(tp), l);
      pre.push(let(resV, retype(callE, types.ptr(tp)), l));
      Expr* bcCall = mk(EK::Call, types.tvoid, l);
      bcCall->fn = badCast;
      Stmt* chk = mkS(SK::If, l);
      chk->e = unary(T_BANG, isTrue(nameOf(resV, l)), l);
      chk->then_ = exprStmt(bcCall);
      pre.push(chk);
      p = nameOf(resV, l);
    }
  } else if (related && (isLval(e) || (e->cXval && e->k == EK::Deref))) {
    Expr* basePtr = (e->cXval && e->k == EK::Deref) ? e->a : addrOf(e, types.ptr(fp));
    basePtr = retype(basePtr, types.ptr(fp));
    if (isBaseOf((CStruct*)tp->sd, (CStruct*)fp->sd))
      p = cxxToBase(basePtr, (CStruct*)tp->sd, l);
    else
      p = cxxToDerived(basePtr, (CStruct*)tp->sd, l);
  } else if (Expr* cv = kind != K_reinterpret_cast && fp->kind == Type::Struct && fp != tp ? cxxTryConvOp(e, tp, true, l) : nullptr) {
    p = isLval(cv) ? addrOf(cv, types.ptr(tp)) : cxxBindRef(cv, t, isConst, pre, l, isRvalRef);
  } else if (kind != K_reinterpret_cast && fp != tp && isScalar(fp) && isScalar(tp) && (isConst || isRvalRef)) {
    p = cxxBindRef(cast(rv(e), tp), t, isConst, pre, l, isRvalRef);
  } else if (e->cXval && e->k == EK::Deref) {
    p = retype(e->a, types.ptr(tp));
  } else if (isLval(e)) {
    p = retype(addrOf(e, types.ptr(fp)), types.ptr(tp));
  } else if (isRvalRef || isConst) {
    p = cxxBindRef(e, t, isConst, pre, l, isRvalRef);
  } else {
    cError(l, "cast to reference requires an lvalue");
  }
  if (pre.n)
    p = seq(pre, p);
  Expr* d = deref(p, l);
  d->cConst = isConst;
  d->cXval = isRvalRef;
  return d;
}

Expr* CParser::cxxCastExpr(u8 kind, const Loc& l) {
  at++;  // consume *_cast
  expect(T_LT);
  bool isRef = false, isConst = false, isRvalRef = false;
  Type* t = typeName_(nullptr, &isRef, &isConst, &isRvalRef);
  consumeTemplateGt();
  expect(T_LPAREN);
  Expr* e = expr();
  expect(T_RPAREN);
  if (isRef)
    return cxxRefCast(kind, e, t, isConst, isRvalRef, l);
  return cxxCastTo(kind, e, t, l);
}

Expr* CParser::cxxCastTo(u8 kind, Expr* e, Type* t, const Loc& l) {
  e = rv(e);
  if (kind == K_reinterpret_cast)
    return isPtr(t) && isPtr(e->ty) ? retype(e, t->unqual()) : prvalue(e, t);
  if (kind == K_const_cast)
    return retype(e, t->unqual());
  if (kind == K_dynamic_cast) {
    cxxEnableEh();
    Type* tp = t->unqual();
    Type* fp = e->ty->plain();
    if (tp->kind == Type::Ptr && fp->kind == Type::Ptr) {
      Type *te = tp->elem->plain(), *fe = fp->elem->plain();
      if (fe->kind == Type::Struct) {
        if (te->kind == Type::Void) {
          Vec<Stmt*> ss;
          Var* pv = newVar(strtab.internf("__dc_%u", statics++), fp, l);
          ss.push(let(pv, e, l));
          Expr* vptr = deref(retype(nameOf(pv, l), types.ptr(types.ptr(tintptr()))), l);
          Expr* off = deref(advance(vptr, num((u64)(i64)-2, tintptr(), l), false, l), l);
          Expr* adj = retype(advance(retype(nameOf(pv, l), types.ptr(types.tu8)), off, false, l), tp);
          Expr* res = select(isTrue(nameOf(pv, l)), adj, mk(EK::Null, tp, l), l);
          return seq(ss, res);
        }
        if (te->kind == Type::Struct) {
          if (isBaseOf((CStruct*)te->sd, (CStruct*)fe->sd))
            return cxxToBase(e, (CStruct*)te->sd, l, true);
          Var* srcZti = cxxTypeInfoGlobal(fe, l);
          Var* dstZti = cxxTypeInfoGlobal(te, l);
          Func* dcFn = cxxEhFn("__dynamic_cast", types.ptr(types.tvoid),
                               {types.ptr(types.tvoid), types.ptr(types.tvoid), types.ptr(types.tvoid), tintptr()}, l);
          Vec<Stmt*> ss;
          Var* pv = newVar(strtab.internf("__dc_%u", statics++), fp, l);
          ss.push(let(pv, e, l));
          Vec<Expr*> cargs;
          cargs.push(retype(nameOf(pv, l), types.ptr(types.tvoid)));
          Expr* sa = mk(EK::Addr, types.ptr(types.tvoid), l);
          sa->var = srcZti;
          cargs.push(sa);
          Expr* da = mk(EK::Addr, types.ptr(types.tvoid), l);
          da->var = dstZti;
          cargs.push(da);
          cargs.push(num((u64)cxxCastHint((CStruct*)fe->sd, (CStruct*)te->sd), tintptr(), l));
          Expr* callE = cxxCallDirectFn(dcFn, cargs, l);
          Expr* res = select(isTrue(nameOf(pv, noLoc)), retype(callE, tp), mk(EK::Null, tp, l), noLoc);
          return seq(ss, res);
        }
      }
    }
    return retype(e, tp);
  }
  // static_cast
  if (t->plain()->kind == Type::Struct && e->ty->plain() != t->plain()) {
    if (Expr* cv = cxxTryConvCtor(e, (CStruct*)t->plain()->sd, true, l))
      return cv;
  }
  if (e->ty->plain()->kind == Type::Struct && e->ty->plain() != t->plain()) {
    if (Expr* cv = cxxTryConvOp(e, t->unqual(), true, l))
      return cv;
  }
  if (t->plain()->kind == Type::Ptr && e->ty->plain()->kind == Type::Ptr) {
    Type *te = t->plain()->elem->plain(), *fe = e->ty->plain()->elem->plain();
    if (te->kind == Type::Struct && fe->kind == Type::Struct) {
      if (isBaseOf((CStruct*)te->sd, (CStruct*)fe->sd))
        return cxxToBase(e, (CStruct*)te->sd, l, true);
      if (isBaseOf((CStruct*)fe->sd, (CStruct*)te->sd))
        return cxxToDerived(e, (CStruct*)te->sd, l, true);
    }
  }
  return prvalue(e, t);
}

void CParser::cxxRangeFor(const Loc& l, u32 colonPos, Vec<Stmt*>& out) {
  u32 declStart = at;
  at = colonPos + 1;
  Vec<Stmt*> ss;
  Expr* rng = nullptr;
  if (accept(T_LBRACE)) {
    Vec<Expr*> elems;
    cxxParseArgList(elems, nullptr, nullptr, T_RBRACE);
    expect(T_RBRACE);
    if (!elems.n)
      cError(l, "cannot deduce the type of an empty initializer list");
    Type* ety = rv(elems[0])->ty->unqual();
    Var* arr = nullptr;
    if (cxxByCtor(ety)) {
      arr = cxxListArray(ety, elems, l, ss);
      cxxDeferDestroy(arr, l, ss);
    } else {
      Expr* lit = mk(EK::ArrayLit, types.array(ety, elems.n), l);
      arr = newVar(strtab.internf("__rlist_%u", statics++), lit->ty, l);
      arr->mem = true;
      Vec<Expr*> vals;
      for (Expr* e : elems)
        vals.push(convert(e, ety, "range initializer"));
      lit->args = A.slice(vals);
      ss.push(let(arr, lit, l));
    }
    rng = nameOf(arr, l);
    rng->cConst = true;
  } else {
    rng = expr();
  }
  expect(T_RPAREN);
  u32 bodyStart = at;
  u32 mark = enter();
  Type* rty = rng->ty->unqual();
  Expr* rObj = nullptr;
  bool rConst = rng->cConst;
  if (isLval(rng)) {
    if (rty->kind == Type::Array) {
      rObj = rng;
    } else {
      Var* rp = newVar(strtab.internf("__rng_%u", statics++), types.ptr(rty), l);
      ss.push(let(rp, addrOf(rng, types.ptr(rty)), l));
      rObj = deref(nameOf(rp, l), l);
      rObj->cConst = rConst;
    }
  } else {
    Expr* p = cxxBindRef(rng, rty, true, ss, l, true, true);
    if (p->k != EK::AddrOf || p->a->k != EK::Name) {
      Var* rp = newVar(strtab.internf("__rng_%u", statics++), types.ptr(rty), l);
      ss.push(let(rp, p, l));
      p = nameOf(rp, l);
    }
    rObj = deref(p, l);
    rObj->cConst = rConst;
  }
  Expr *beginE = nullptr, *endE = nullptr;
  if (rty->kind == Type::Array) {
    beginE = rv(rObj);
    endE = advance(beginE, num(rty->len, tintptr(), l), false, l);
  } else if (rty->kind == Type::Struct) {
    CStruct* rcs = (CStruct*)rty->sd;
    auto callMem = [&](const char* mname) -> Expr* {
      Sym ms = strtab.intern(mname);
      Vec<CxxFunc*> mcands;
      Vec<CxxFuncTmpl*> mftmpls;
      cxxCollectMethods(rcs, ms, mcands, &mftmpls);
      if (mcands.n || mftmpls.n) {
        Vec<Expr*> none;
        Vec<bool> nl, nc;
        Vec<CxxTmplArg> ne;
        CxxFunc* cf = cxxResolveCall(mcands, mftmpls, ne, false, none, nl, nc, l, mname, false, rConst);
        return cxxCallFunc(cf, addrOf(rObj, types.ptr(rty)), none, l);
      }
      Vec<CxxFunc*> fcands;
      Vec<CxxFuncTmpl*> fftmpls;
      cxxCollectFreeOps(ms, rty, nullptr, fcands, &fftmpls);
      Vec<Expr*> fargs;
      fargs.push(rObj);
      Vec<bool> fl, fc;
      fl.push(true);
      fc.push(rConst);
      Vec<CxxTmplArg> ne;
      CxxFunc* cf = cxxResolveCall(fcands, fftmpls, ne, false, fargs, fl, fc, l, mname, false);
      return cxxCallFunc(cf, nullptr, fargs, l);
    };
    beginE = callMem("begin");
    endE = callMem("end");
  } else {
    cError(l, "cannot iterate over type %s in range-based for", tn(rty));
  }
  Type* itTy = beginE->ty->unqual();
  Var* itV = newVar(strtab.internf("__it_%u", statics++), itTy, l);
  Var* endV = newVar(strtab.internf("__end_%u", statics++), endE->ty->unqual(), l);
  if (itTy->kind == Type::Struct) {
    itV->mem = true;
    endV->mem = true;
  }
  ss.push(let(itV, rv(beginE), l));
  ss.push(let(endV, rv(endE), l));
  Stmt* loop = mkS(SK::While, l);
  loop->e = isTrue(binary(T_NE, nameOf(itV, l), nameOf(endV, l), l));
  // Step: ++it
  if (itTy->kind == Type::Struct) {
    Expr* it = nameOf(itV, l);
    Expr* inc = cxxOperator("operator++", &it, 1, l, C_INC);
    if (!inc)
      cError(l, "iterator type %s has no operator++", tn(itTy));
    loop->else_ = effect(inc);
  } else {
    loop->else_ = store(nameOf(itV, l), advance(nameOf(itV, l), num(1, tintptr(), l), false, l));
  }
  // Loop body: bind loop variable from *it, then parse body
  u32 bodyMark = enter();
  Vec<Stmt*> lb;
  Expr* elemE = nullptr;
  if (itTy->kind == Type::Struct) {
    Expr* it = nameOf(itV, l);
    elemE = cxxOperator("operator*", &it, 1, l, T_STAR);
    if (!elemE)
      cError(l, "iterator type %s has no operator*", tn(itTy));
  } else {
    elemE = deref(nameOf(itV, l), l);
  }
  // Parse loop variable declaration at [declStart, colonPos)
  at = declStart;
  Spec sp;
  specifiers(sp);
  bool sbDone = false;
  if (sp.isAuto) {
    u32 sbSave = at;
    bool sbRef = false;
    if (accept(T_ANDAND) || accept(T_AMP))
      sbRef = true;
    if (accept(T_LBRACK)) {
      Vec<Sym> bnames;
      do {
        bnames.push(ident("structured binding name"));
      } while (accept(T_COMMA));
      expect(T_RBRACK);
      cxxStructuredBinding(bnames, elemE, sbRef, sp.cnst, l, lb);
      sbDone = true;
    } else {
      at = sbSave;
    }
  }
  if (!sbDone) {
    Declor d;
    declarator(sp.ty, sp.cnst, d, sp.isRef, sp.isRvalRef);
    if (sp.isAuto) {
      if (d.isRef) {
        if (d.isRvalRef && isLval(elemE))
          d.isRvalRef = false;
        if (d.ty->kind == Type::Void)
          d.cnst |= elemE->cConst;
      } else if (elemE->ty->kind == Type::Array) {
        elemE = rv(elemE);
      }
      d.ty = cxxAutoType(d.ty, elemE->ty->unqual(), d.loc);
    }
    if (d.isRef) {
      Expr* rptr = cxxBindRef(elemE, d.ty, d.cnst, lb, d.loc, d.isRvalRef, true);
      Var* v = newVar(d.name, full(d.ty, d.cnst, true, d.isRvalRef), d.loc);
      v->mut = false;
      Ent* e = bind(d.name, Ent::Var_, d.ty, d.loc);
      e->var = v;
      e->isRef = true;
      e->isRvalRef = d.isRvalRef;
      e->cnst = d.cnst;
      lb.push(let(v, rptr, d.loc));
    } else {
      Var* v = newVar(d.name, d.ty, d.loc);
      v->mut = !d.cnst;
      Ent* e = bind(d.name, Ent::Var_, d.ty, d.loc);
      e->var = v;
      e->cnst = d.cnst;
      if (d.ty->plain()->kind == Type::Struct) {
        CStruct* cs = (CStruct*)d.ty->plain()->sd;
        v->mem = true;
        lb.push(let(v, nullptr, d.loc));
        if (elemE->ty->plain() == cs->ty && !cs->copyCtor && !cs->moveCtor) {
          lb.push(store(nameOf(v, d.loc), rv(elemE)));
        } else {
          Vec<Expr*> cargs;
          cargs.push(elemE);
          cxxConstruct(cs, addrOf(nameOf(v, d.loc), types.ptr(cs->ty)), cargs, d.loc, lb);
        }
        if (cs->dtorFn) {
          Stmt* def = mkS(SK::Defer, d.loc);
          def->then_ = cxxDestruct(cs, addrOf(nameOf(v, d.loc), types.ptr(cs->ty)), d.loc, false);
          lb.push(def);
        }
      } else {
        lb.push(let(v, convert(elemE, d.ty, "range-for element"), d.loc));
      }
    }
  }
  at = bodyStart;
  lb.push(loopBody());
  leave(bodyMark);
  Stmt* bodyBlk = mkS(SK::Block, l);
  bodyBlk->body = A.slice(lb);
  loop->then_ = bodyBlk;
  leave(mark);
  ss.push(loop);
  Stmt* outerBlk = mkS(SK::Block, l);
  outerBlk->body = A.slice(ss);
  out.push(outerBlk);
}

void CParser::cxxParseArg(Vec<Expr*>& args, Vec<bool>* lv, Vec<bool>* cs) {
  auto add = [&](Expr* a, bool isLv) {
    if (lv)
      lv->push(isLv);
    if (cs)
      cs->push((bool)a->cConst);
    args.push(a);
  };
  if (cxxExpansion(cxxFindTop(T_COMMA, at, toks.n), [&] {
        Expr* a = assignment();
        add(a, isLval(a) || (a->k == EK::Name && a->fn));
      }))
    return;
  if (k() == T_LBRACE) {
    Expr* a = mk(EK::Block, types.tvoid, loc());
    a->ival = at;
    skipBraces();
    add(a, false);
  } else {
    Expr* a = assignment();
    add(a, isLval(a));
  }
}

void CParser::cxxParseArgList(Vec<Expr*>& args, Vec<bool>* lv, Vec<bool>* cs, u16 endTok) {
  if (k() == endTok)
    return;
  do {
    if (k() == endTok)
      break;
    cxxParseArg(args, lv, cs);
  } while (accept(T_COMMA));
}

// the initializer of a variable with a deduced class template is read several
// times (variable(), initOf()): a lambda in it is one closure of one type
Expr* CParser::cxxLambda(const Loc& l) {
  const u32 from = at;
  for (const CtadLam& c : ctadLams)
    if (c.from == from && c.fn == fn) {
      at = c.to;
      return c.e;
    }
  bool keep = ctadInit;
  ctadInit = false;
  Expr* e = cxxLambdaExpr(l);
  ctadInit = keep;
  if (keep)
    ctadLams.push(CtadLam{fn, from, at, e});
  return e;
}

// '(parameters) specifiers -> type' of a lambda, or a part of it
void CParser::cxxLambdaDeclor(Declor& d, Spec& sp) {
  d.name = strtab.intern("operator()");
  d.isOp = d.isConstMethod = true;
  d.lambda = &sp;
  sp.inl = true;
  if (k() == T_LPAREN) {
    d.ty = suffix(types.tvoid, &d.params, false, false, false, &d);
    return;
  }
  Type* t = types.tvoid;
  cxxFnSpecs(d.params, d, t);
  d.ty = fnTypeOf(types.fn(full(t, d.cnst, d.isRef, d.isRvalRef), {}));
}

Expr* CParser::cxxLambdaExpr(const Loc& l) {
  const u32 capMark = enter();
  expect(T_LBRACK);
  u8 defCap = 0;  // 0=none, 1=val (=), 2=ref (&)
  Vec<LamCap> caps;
  CStruct* encClass = (curClass && curClass->lamOuterClass) ? curClass->lamOuterClass : curClass;
  auto makeThisCap = [&](bool copy = false) {
    LamCap lc;
    lc.name = strtab.intern("__this");
    lc.isThis = true;
    lc.initExpr = (curClass && curClass->lamOuterClass) ? cxxOuterThis(l) : nameOf(thisVar, l);
    if (copy)
      lc.initExpr = deref(lc.initExpr, l);
    lc.ty = lc.initExpr->ty->unqual();
    caps.push(lc);
  };
  auto hasCap = [&](Sym s) {
    for (const LamCap& c : caps)
      if (c.name == s)
        return true;
    return false;
  };
  if (k() != T_RBRACK) {
    if (accept(T_ASSIGN)) {
      defCap = 1;
      accept(T_COMMA);
    } else if (accept(T_AMP)) {
      if (k() == T_RBRACK || k() == T_COMMA) {
        defCap = 2;
        accept(T_COMMA);
      } else {
        // [&x] explicit ref capture
        at--;
      }
    }
    while (k() != T_RBRACK && k() != T_EOF) {
      bool byRef = accept(T_AMP), copy = k() == T_STAR && key(1) == K_this;
      at += copy;
      if (acceptKey(K_this)) {
        if (!thisVar)
          cError(l, "'this' captured outside member function");
        if (!hasCap(strtab.intern("__this")))
          makeThisCap(copy);
      } else {
        auto one = [&](Sym as) {
          Ent* e = get(names, ident("capture name"));
          LamCap lc;
          lc.byRef = byRef;
          if (k() == T_ASSIGN || k() == T_LPAREN || k() == T_LBRACE) {
            const u32 close = k() == T_ASSIGN ? 0 : skipGroup(at) - 1;
            at++;
            lc.name = as;
            lc.initExpr = assignment();
            if (!lc.byRef)
              lc.initExpr = rvArray(lc.initExpr);
            lc.ty = lc.initExpr->ty->unqual();
            lc.cnst = lc.byRef && lc.initExpr->cConst;
            if (close)
              expect(toks[close].k);
          } else {
            if (!e || e->k != Ent::Var_)
              cError(l, "cannot capture '%s'", S(as));
            lc.of = e;
            lc.name = e->var->name;
            lc.ty = e->ty->unqual();
            lc.cnst = e->cnst;
            u64 loff = 0;
            if (curClass && curClass->isLambda && thisVar && cxxFindField(curClass, lc.name, loff))
              lc.initExpr = member(nameOf(thisVar, l), lc.name, l);
            else
              lc.initExpr = use(e, lc.name, l);
          }
          caps.push(lc);
        };
        const Sym nm = peek(k() == T_ELLIPSIS).s;
        if (accept(T_ELLIPSIS)) {
          // a pack of the variables name#0 ..., as of a function's parameters
          const u32 s = at, e = cxxFindTop(T_COMMA, s, toks.n);
          Packs packs;
          if (!cxxPacksIn(s + 1, e, packs))
            cError(l, "pack expansion contains no parameter packs");
          Vec<Ent*> es;
          cxxExpand(packs, s, [&] {
            one(strtab.internf("%s#%u", S(nm), es.n));
            Ent* v = A.make<Ent>();
            v->ty = caps.back().ty;
            v->cnst = caps.back().cnst;
            v->isRef = byRef;
            v->depth = depth - 1;
            v->loc = l;
            v->var = A.make<Var>();
            v->var->name = caps.back().name;
            es.push(v);
          });
          at = e;
          cxxBindPack(nm, nullptr, l);
          for (Ent* v : es)
            cxxBindPack(nm, v, l);
        } else if (!cxxExpansion(cxxFindTop(T_COMMA, at, toks.n), [&] { one(nm); })) {
          one(nm);
        }
      }
      if (!accept(T_COMMA))
        break;
    }
  }
  expect(T_RBRACK);
  // Optional C++20 explicit template parameter list: [&]<typename... Ts>(...)
  Vec<CxxTmplParam> lamTParams;
  bool isGeneric = false;
  if (k() == T_LT) {
    parseTemplateParams(lamTParams);
    isGeneric = true;
  }
  // the parameters and what follows them, of a generic lambda read for each instance
  const u32 declTok = at;
  bool isMut = false;
  Spec osp;
  Declor dc;
  dc.loc = l;
  if (k() == T_LPAREN)
    isGeneric |= cxxInventParams(at, lamTParams);
  if (isGeneric) {
    while (at < toks.n && k() != T_LBRACE) {
      isMut |= key() == K_mutable;
      if (key() == K_requires)
        cxxSkipRequiresClause();
      else
        at = k() == T_LPAREN || k() == T_LBRACK ? skipGroup(at) : k() == T_LT ? skipAngleBrackets(at)
                                                                              : at + 1;
    }
  } else {
    cxxLambdaDeclor(dc, osp);
    isMut = !dc.isConstMethod;
  }
  u32 bodyTok = at;
  skipBraces();
  u32 bodyEnd = at;

  // Implicit captures for [=] or [&]
  if (defCap != 0) {
    // variables of this function, or that the lambda around it holds: where
    // the first use defines a member function, others are in names as well
    auto capture = [&](Ent* e, Sym s) {
      u64 off = 0;
      if (!e || e->k != Ent::Var_ || !e->var || e->var->global || !s || hasCap(s))
        return;
      bool held = e->depth < fnBaseDepth;
      if (held && !(curClass && curClass->isLambda && thisVar && cxxFindField(curClass, s, off)))
        return;
      LamCap lc;
      lc.name = s;
      lc.of = e;
      lc.byRef = defCap == 2;
      lc.ty = e->ty->unqual();
      lc.cnst = e->cnst;
      lc.initExpr = held ? member(nameOf(thisVar, l), s, l) : use(e, s, l);
      caps.push(lc);
    };
    if (thisVar && encClass && !hasCap(strtab.intern("__this")))
      makeThisCap();
    for (u32 j = bodyTok; j < bodyEnd; j++) {
      if (toks[j].k == T_IDENT && toks[j].s < kw.n && kw[toks[j].s] == K_this) {
        if (thisVar && !hasCap(strtab.intern("__this")))
          makeThisCap();
        continue;
      }
      if (toks[j].k != T_IDENT)
        continue;
      if (j > bodyTok && (toks[j - 1].k == T_DOT || toks[j - 1].k == C_ARROW || toks[j - 1].k == C_DCOLON))
        continue;
      Sym s = toks[j].s;
      if (s < kw.n && kw[s])
        continue;
      if (hasCap(s))
        continue;
      // Skip parameter names of this lambda
      bool isPar = false;
      for (const Param_& p : dc.params)
        if (p.name == s)
          isPar = true;
      if (isPar)
        continue;
      Ent* e = get(names, s);
      if (e && e->k == Ent::ValPack && e->valPack)
        for (Ent* pe : *e->valPack)
          capture(pe, pe && pe->var ? pe->var->name : 0);
      else
        capture(e, s);
    }
  }

  // Create anonymous closure struct
  CStruct* lam = A.make<CStruct>();
  u32 lamSeq = 0;
  u64 lamH = cxxLocalHash(lamSeq);
  lam->name = lamH ? strtab.internf("__lambda_%llx_%u", (unsigned long long)lamH, lamSeq)
                   : strtab.internf("__lambda_%u", lamSeq);
  lam->loc = l;
  lam->isLambda = true;
  Type* lamTy = types.A.make<Type>();
  lamTy->kind = Type::Struct;
  lamTy->sd = lam;
  lam->ty = lamTy;
  lam->scope = A.make<CxxScope>();
  lam->scope->name = lam->name;
  lam->scope->isClass = true;
  lam->scope->cls = lam;
  lam->scope->parent = curClass ? curClass->scope : curNs;
  lam->scope->internal = !lamH;

  for (const LamCap& lc : caps) {
    Member_ mb;
    mb.name = lc.name;
    mb.loc = l;
    mb.ty = lc.byRef ? types.ptr(lc.ty) : lc.ty->unqual();
    mb.isRef = lc.byRef;
    mb.isConst = lc.cnst;
    mb.capOf = lc.of;
    lam->members.push(mb);
  }
  layoutStruct(lam, false);
  if (encClass)
    lam->lamOuterClass = encClass;
  cxxKeepEnv(lam);
  for (u32 ci = 0; ci < caps.n; ci++) {
    if (caps[ci].byRef)
      lam->members[ci].ty = caps[ci].ty->unqual();
    if (caps[ci].isThis && encClass) {
      lam->lamHasThis = true;
      lam->lamThisOff = lam->members[ci].off;
      lam->lamOuterThisConst = (curClass && curClass->lamOuterClass) ? curClass->lamOuterThisConst : thisConst;
      lam->lamThisCopy = caps[ci].ty->kind == Type::Struct;
      lam->lamOuterThisConst |= lam->lamThisCopy && !isMut;
    }
  }
  if (!lam->size)
    lam->size = 1;
  lam->state = 2;
  if (caps.n) {
    bool needLamDtor = false;
    for (const Member_& mb : lam->members)
      if (!mb.isRef && cxxNeedsMemberDtor(mb.ty->plain()))
        needLamDtor = true;
    if (needLamDtor)
      cxxAddDtor(lam);
    cxxSynthesizeSpecialMembers(lam);
  }

  Sym opCall = strtab.intern("operator()");
  if (isGeneric) {
    CxxFuncTmpl* ft = A.make<CxxFuncTmpl>();
    ft->name = opCall;
    ft->scope = lam->scope;
    ft->owner = lam;
    ft->isGenericLambda = true;
    ft->declTok = declTok;
    if (toks[declTok].k == T_LPAREN) {
      ft->paramStartTok = declTok + 1;
      ft->paramEndTok = skipGroup(declTok) - 1;
    }
    ft->endTok = bodyEnd;
    ft->loc = l;
    ft->params = std::move(lamTParams);
    Ent* ov = cxxEnsureOverloadEnt(lam->scope, opCall, l);
    if (!ov->ftmpls)
      ov->ftmpls = A.make<Vec<CxxFuncTmpl*>>();
    ov->ftmpls->push(ft);
  } else {
    CxxFunc* cf = cxxDeclareFunc(dc, osp, lam->scope, lam, MK_METHOD, 0);
    cf->autoRet = !dc.hasTrailingRet;
    TokPos saved = savePos();
    at = bodyTok;
    cxxDefineFunc(cf, false);
    restorePos(saved);

    // Captureless lambda: emit static thunk & conversion operator to function pointer
    if (!caps.n && !cf->isVariadic) {
      Type* fnPtrTy = types.fn(full(cf->retTy, cf->retConst, cf->retRef, cf->retRvalRef), dc.ty->elem->params);
      Func* inv = A.make<Func>();
      inv->name = strtab.internf("%s_inv", S(lam->name));
      inv->loc = l;
      inv->pub = false;
      inv->ty = fnPtrTy;
      inv->ret = cf->fn->ret;
      inv->checked = true;
      addFunc(inv);
      Func* savedFn = fn;
      fn = inv;
      Vec<Param> fps;
      Vec<Expr*> cargs;
      cargs.push(mk(EK::Null, types.ptr(lamTy), l));
      for (u32 pi = 0; pi < cf->params.n; pi++) {
        Type* pty = argTy(cf->params[pi]);
        Var* pv = newVar(strtab.internf("__p%u", pi), pty, l);
        pv->param = true;
        Param pq;
        pq.name = pv->name;
        pq.loc = l;
        pq.var = pv;
        fps.push(pq);
        cargs.push(nameOf(pv, l));
      }
      inv->params = A.slice(fps);
      Expr* call = mk(EK::Call, cf->fn->ret, l);
      call->fn = cf->fn;
      call->args = A.slice(cargs);
      addFunc(cf->fn);
      Vec<Stmt*> invBody;
      if (cf->fn->ret->kind == Type::Void) {
        invBody.push(exprStmt(call));
      } else {
        Stmt* rs = mkS(SK::Return, l);
        rs->e = call;
        invBody.push(rs);
      }
      Stmt* ib = mkS(SK::Block, l);
      ib->body = A.slice(invBody);
      inv->body = ib;
      fn = savedFn;

      // Conversion operator: operator fnPtrTy() const { return &inv; }
      Declor cdc;
      cdc.name = cxxConvName(fnPtrTy);
      cdc.loc = l;
      cdc.isOp = true;
      cdc.isConstMethod = true;
      Vec<Type*> noParams;
      cdc.ty = fnTypeOf(types.fn(fnPtrTy, noParams));
      Spec csp;
      csp.inl = true;
      CxxFunc* conv = cxxDeclareFunc(cdc, csp, lam->scope, lam, MK_METHOD, 0);
      conv->isConvOp = true;
      conv->defined = true;
      conv->fn->pub = false;
      conv->fn->checked = true;
      addFunc(conv->fn);
      lam->convOps.push(conv);
      fn = conv->fn;
      Var* tv = newVar(strtab.intern("this"), types.ptr(lamTy), l);
      tv->param = true;
      Vec<Param> cfps;
      Param cpq;
      cpq.name = tv->name;
      cpq.loc = l;
      cpq.var = tv;
      cfps.push(cpq);
      conv->fn->params = A.slice(cfps);
      Expr* fnAddr = mk(EK::Name, fnPtrTy, l);
      fnAddr->fn = inv;
      Stmt* crs = mkS(SK::Return, l);
      crs->e = fnAddr;
      Vec<Stmt*> cbody;
      cbody.push(crs);
      Stmt* cb = mkS(SK::Block, l);
      cb->body = A.slice(cbody);
      conv->fn->body = cb;
      fn = savedFn;
    }
  }

  // Materialize closure object
  leave(capMark);
  if (!caps.n)
    return zero(lamTy, l);
  Vec<Stmt*> pre;
  Vec<Expr*> vals;
  for (const LamCap& c : caps)
    vals.push(c.byRef ? cxxBindRef(c.initExpr, c.ty, c.cnst, pre, l) : c.ty->plain()->kind == Type::Array ? c.initExpr
                                                                                                          : rv(c.initExpr));
  Expr* lit = mk(EK::StructLit, lamTy, l);
  lit->args = A.slice(vals);
  return cxxTempInit(lamTy, lit, pre, l);
}

Expr* CParser::cxxMemberOp(Expr* a, const char* opName, Vec<Expr*>& args, const Loc& l, bool mustExist, bool isAssign) {
  if (!cxx || a->ty->plain()->kind != Type::Struct)
    return nullptr;
  Type* ta = a->ty->plain();
  if (mustExist || isAssign)
    needComplete(ta, l);
  CStruct* d = (CStruct*)ta->sd;
  Vec<CxxFunc*> mcands;
  Vec<CxxFuncTmpl*> mftmpls;
  cxxCollectMethods(d, strtab.intern(opName), mcands, &mftmpls);
  if (!mcands.n && !mftmpls.n) {
    if (mustExist)
      cError(l, "object of type '%s' is not callable", tn(ta));
    return nullptr;
  }
  Vec<bool> lv, cs;
  argCats(args, lv, cs);
  Vec<CxxTmplArg> noExpl;
  CxxFunc* cf = cxxResolveCall(mcands, mftmpls, noExpl, false, args, lv, cs, l, opName, isAssign, a->cConst, a->ty->vol, !isLval(a));
  if (!cf) {
    // the implicit one, which is trivial
    CxxParam p;
    p.ty = ta;
    p.isRef = p.isConst = true;
    if (isAssign && !d->copyAssign && !d->moveAssign && !d->moveCtor && cxxConvSeq(args[0], lv[0], cs[0], p).kind)
      return nullptr;
    cxxResolveCall(mcands, mftmpls, noExpl, false, args, lv, cs, l, opName, false, a->cConst, a->ty->vol, !isLval(a));
    return nullptr;
  }
  if (cf->member == MK_STATIC)
    return cxxCallFunc(cf, nullptr, args, l, true);
  Vec<Stmt*> pre;
  Expr* thisPtr = isAssign || isLval(a) ? addrOf(a, types.ptr(ta)) : cxxBindRef(a, ta, true, pre, l);
  Expr* res = cxxCallFunc(cf, thisPtr, args, l);
  return pre.n ? seq(pre, res) : res;
}

Expr* CParser::cxxTryAssignOp(Expr* a, Expr* b, const Loc& l) {
  Vec<Expr*> margs;
  margs.push(b);
  return cxxMemberOp(a, "operator=", margs, l, false, true);
}

Expr* CParser::cxxTrySubscript(Expr* a, Expr* idx, const Loc& l) {
  Vec<Expr*> margs;
  margs.push(idx);
  return cxxMemberOp(a, "operator[]", margs, l);
}

Expr* CParser::cxxTryCallOp(Expr* a, Vec<Expr*>& args, const Loc& l) {
  return cxxMemberOp(a, "operator()", args, l, true);
}

// [over.call.object]/2: the type of the function pointer (or reference) to call that a
// conversion function of a gives, null where an operator() can be called
Type* CParser::cxxSurrogate(Expr* a, const Vec<Expr*>& args, const Loc& l) {
  Vec<CxxFunc*> convs, cands;
  cxxConvFns((CStruct*)a->ty->plain()->sd, types.tvoid, convs, l);
  for (const CxxFunc* f : convs) {
    Type* t = isFnType(f->retTy) ? f->retTy->elem : f->retTy->unqual();
    if (t->kind != Type::Fn || f->isExplicit || (a->cConst && !f->isConstMethod))
      continue;
    CxxFunc* c = A.make<CxxFunc>();
    c->name = f->name;
    c->scope = globalNs;
    c->retTy = t;
    c->isVariadic = variadic(t);
    for (u32 i = 0; i < t->params.n - c->isVariadic; i++) {
      CxxTmplArg x;
      part(x, t->params[i]);
      CxxParam p;
      p.ty = x.ty;
      p.isRef = x.isRef;
      p.isRvalRef = x.isRvalRef;
      p.isConst = x.cnst;
      c->params.push(p);
    }
    cands.push(c);
  }
  if (!cands.n)
    return nullptr;
  Vec<bool> lv, cs;
  argCats(args, lv, cs);
  Vec<CxxFunc*> ops;
  Vec<CxxFuncTmpl*> tmpls;
  cxxCollectMethods((CStruct*)a->ty->plain()->sd, strtab.intern("operator()"), ops, &tmpls);
  if ((ops.n || tmpls.n) && cxxResolveCall(ops, tmpls, {}, false, args, lv, cs, l, "operator()", true, a->cConst, a->ty->vol, !isLval(a)))
    return nullptr;
  const CxxFunc* f = cxxResolveOverload(cands, args, lv, cs, l, tn(a->ty), ops.n || tmpls.n);
  return f ? f->retTy : nullptr;
}

Expr* CParser::cxxTryArrowOp(Expr* a, const Loc& l) {
  Vec<Expr*> none;
  return cxxMemberOp(a, "operator->", none, l);
}

}  // namespace rivr_c
