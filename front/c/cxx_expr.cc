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
      x.ptrConst = dc.ptrConst || (dc.ty == sp.ty && sp.ptrConst);
      if (accept(T_COLON)) {
        if (x.ty->atom)
          cError(dc.loc, "'_Atomic' bit-field is not allowed");
        i64 w = constInt("a bit-field's width");
        if (!isInt(x.ty) || w < 0 || w > (x.ty->kind == Type::Bool ? 1 : (i64)x.ty->bits) || (!w && x.name))
          cError(dc.loc, "not a valid bit-field");
        x.isBit = true;
        x.bits = (u32)w;
        if (!w) {
          d->members.push(x);
          continue;
        }
      }
      // a[0] may be anywhere (GNU C), a flexible array is the last member
      bool flex = x.ty->kind == Type::Array && !x.ty->len, open = flex && toks[at - 2].k == T_LBRACK;
      Spec msp = sp;
      attributes(&msp);
      needComplete(flex && !(open && !(k() == T_SEMI && k(1) == T_RBRACE)) ? x.ty->elem : x.ty, dc.loc);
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
  if (cxx) {
    const char* on = op == T_MINUS ? "operator-" : op == T_BANG ? "operator!"
                                               : op == T_TILDE  ? "operator~"
                                                                : nullptr;
    if (on)
      if (Expr* ov = cxxTryUnaryOp(on, e, false, l))
        return ov;
  }
  if (Type* ce = complexElemOf(e->ty)) {
    if (op == T_BANG)
      return cast(mkBin(T_EQ, isTrue(e), num(0, types.tbool, l), types.tbool, l), cxx ? types.tbool : types.ti32);
    Vec<Stmt*> ss;
    Var* tv = newVar(0, e->ty->plain(), l);
    tv->mem = true;
    ss.push(let(tv, rv(e), l));
    Expr* re = field(nameOf(tv, l), ce, 0, l);
    Expr* im = field(nameOf(tv, l), ce, ce->size(), l);
    if (op == T_MINUS) {
      re = unary(T_MINUS, re, l);
      im = unary(T_MINUS, im, l);
    } else if (op == T_TILDE) {
      im = unary(T_MINUS, im, l);
    } else {
      cError(l, "invalid operand %s", tn(e->ty));
    }
    Var* rv_ = newVar(0, e->ty->plain(), l);
    rv_->mem = true;
    ss.push(let(rv_, nullptr, l));
    ss.push(store(field(nameOf(rv_, l), ce, 0, l), re));
    ss.push(store(field(nameOf(rv_, l), ce, ce->size(), l), im));
    return seq(ss, nameOf(rv_, l));
  }
  e = op == T_BANG ? isTrue(e) : promote(e);
  if (op != T_BANG && (!e->ty->isNum() || (op == T_TILDE && e->ty->isFloat())))
    cError(l, "invalid operand %s", tn(e->ty));
  Type* t = op == T_BANG ? types.tbool : e->ty->plain();
  Type* boolRes = cxx ? types.tbool : types.ti32;
  if (e->k == EK::Float)
    return fnum(-fval(e), t, l);
  u8 rank = op == T_BANG ? 0 : arithRank(t, e, e);
  if (e->k == EK::Int) {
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

Expr* CParser::select(Expr* c, Expr* a, Expr* b, const Loc& l) {
  // [expr.cond]/2: the type and category of the operand that is no throw
  if (cxx && isThrow(a) != isThrow(b)) {
    Expr *&t = isThrow(a) ? a : b, *v = isThrow(a) ? b : a;
    if (v->ty->plain()->kind != Type::Void) {
      // a value that is not reached
      Var* none = newVar(strtab.internf("__none_%u", statics++), v->ty->plain(), l);
      none->mem = true;
      Expr* d = nameOf(none, l);
      d->cXval = !isLval(v);
      d->cConst = v->cConst;
      d->cPtrConst = v->cPtrConst;
      d->cRank = v->cRank;
      if (Sym es = getExprEnum(v))
        setExprEnum(d, es);
      Vec<Stmt*> ss;
      ss.push(exprStmt(t));
      ss.push(let(none, nullptr, l));
      t = seq(ss, d);
    }
  }
  if (cxx && isLval(a) && isLval(b) && a->cXval == b->cXval && a->ty->plain() == b->ty->plain() && !isBits(a) &&
      !isBits(b)) {
    Type* pt = types.ptr(a->ty->plain());
    Expr* p = select(c, addrOf(a, pt), addrOf(b, pt), l);
    Expr* d = deref(p, l);
    d->cConst = a->cConst || b->cConst || a->k == EK::Str || b->k == EK::Str;
    d->cPtrConst = a->cPtrConst || b->cPtrConst;
    d->cXval = a->cXval && b->cXval;
    if (a->cRank || b->cRank)
      d->cRank = a->cRank ? a->cRank : b->cRank;
    return d;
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
  Type *x = a->ty->plain(), *y = b->ty->plain(), *t;
  Sym enumA = getExprEnum(a);
  if (!enumA && a->k == EK::Int && a->sym)
    enumA = a->sym;
  Sym enumB = getExprEnum(b);
  if (!enumB && b->k == EK::Int && b->sym)
    enumB = b->sym;
  Sym sameEnum = (enumA && enumA == enumB && x == y) ? enumA : 0;
  if (sameEnum) {
    t = x;
  } else if (cxx && x == y && (x->kind == Type::Bool || (x->kind == Type::Int && x->bits < 32))) {
    t = x;
  } else if ((x->isNum() || x->kind == Type::Bool) && (y->isNum() || y->kind == Type::Bool)) {
    a = promote(a);
    b = promote(b);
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
          x = a->ty->plain();
        }
      if (x != y && y->kind == Type::Struct)
        if (Expr* cv = cxxTryConvOp(b, x, false, l)) {
          b = cv;
          y = b->ty->plain();
        }
      if (x != y && x->kind == Type::Struct)
        if (Expr* cv = cxxTryConvCtor(b, (CStruct*)x->sd, false, l)) {
          b = cv;
          y = b->ty->plain();
        }
      if (x != y && y->kind == Type::Struct)
        if (Expr* cv = cxxTryConvCtor(a, (CStruct*)y->sd, false, l)) {
          a = cv;
          x = a->ty->plain();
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
    if (x != y)
      cError(l, "the operands are %s and %s", tn(x), tn(y));
    t = x;
  } else {
    // 6.5.15: a null constant takes the other type, void * wins
    auto wins = [&](Type* p, Type* q) {
      return p->kind == Type::Ptr && q->kind == Type::Ptr && p->elem->plain()->kind == Type::Struct && q->elem->plain()->kind == Type::Struct &&
             isBaseOf((CStruct*)p->elem->plain()->sd, (CStruct*)q->elem->plain()->sd);
    };
    t = isNullConst(a) ? y : isNullConst(b)                                    ? x
                         : y->kind == Type::Ptr && y->elem->kind == Type::Void ? y
                         : cxx && wins(y, x)                                   ? y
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
      w->cPtrConst = r->cPtrConst;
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
      Vec<Expr*> arms;
      arms.push(a);
      arms.push(b);
      TempArgs* sel = A.make<TempArgs>();
      sel->args = A.slice(arms);
      sel->c = c;
      tempArgs.set(tmp->name, sel);
      Vec<Stmt*> ts, es;
      Vec<Expr*> ta, ea;
      ta.push(a->k == EK::Cast && a->a && a->a->ty->plain() == t ? a->a : a);
      ea.push(b->k == EK::Cast && b->a && b->a->ty->plain() == t ? b->a : b);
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
      *x = seq(one, num(0, types.ti32, l));
    }
  }
  Stmt* s = mkS(SK::If, l);
  s->e = c;
  s->then_ = exprStmt(a);
  s->else_ = exprStmt(b);
  if (cxx && t->kind == Type::Void) {
    s->ty = s->then_->ty = s->else_->ty = types.ti32;
    s->then_->tail = s->else_->tail = true;
    Expr* e = mk(EK::If, types.ti32, l);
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
    e->cPtrConst = a->cPtrConst || b->cPtrConst;
    if (a->cRank || b->cRank)
      e->cRank = a->cRank ? a->cRank : b->cRank;
  } else if (a->cRank && a->cRank == b->cRank) {
    e->cRank = a->cRank;
  }
  if (sameEnum)
    setExprEnum(e, sameEnum);
  return e;
}

Expr* CParser::assignment() {
  Depth _d(*this, loc());
  if (cxx && acceptKey(K_throw))
    return cxxThrowExpr(loc());
  Expr* l = conditional();
  Loc at_ = loc();
  Tok op;
  Tok rawOp = (Tok)k();
  switch (k()) {
  case T_ASSIGN: {
    at++;
    Expr* r = (cxx && k() == T_LBRACE) ? cxxBracedExpr(l->ty->plain(), at_) : assignment();
    if (cxx) {
      if (Expr* ov = cxxTryAssignOp(l, r, at_))
        return ov;
      if (l->ty->plain()->kind == Type::Struct && ((CStruct*)l->ty->plain()->sd)->isEmptyClass) {
        Vec<Stmt*> ss;
        Expr* lp = addrOf(l, types.ptr(l->ty->plain()));
        Var* pv = newVar(strtab.internf("__ea_%u", statics++), lp->ty, at_);
        ss.push(let(pv, lp, at_));
        ss.push(effect(r));
        return deref(seq(ss, nameOf(pv, at_)), at_);
      }
    }
    return assign(l, r, at_);
  }
  case T_PLUSEQ: op = T_PLUS; break;
  case T_MINUSEQ: op = T_MINUS; break;
  case T_STAREQ: op = T_STAR; break;
  case T_SLASHEQ: op = T_SLASH; break;
  case T_PERCENTEQ: op = T_PERCENT; break;
  case T_AMPEQ: op = T_AMP; break;
  case T_PIPEEQ: op = T_PIPE; break;
  case T_CARETEQ: op = T_CARET; break;
  case T_SHLEQ: op = T_SHL; break;
  case T_SHREQ: op = T_SHR; break;
  default: return l;
  }
  at++;
  Expr* r = assignment();
  if (cxx)
    if (Expr* ov = cxxTryBinaryOp(rawOp, l, r, at_))
      return ov;
  return update(op, l, r, false, at_);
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
    Var* v = newVar(0, c->ty->plain(), l);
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
  for (;;) {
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
      u32 savedParseDepth = parseDepth;
      u32 savedDepth = depth;
      u32 savedBlockUsedNs = blockUsedNs.n;
      u32 instMark = sfinaeInsts.n;
      u32 savedUneval = unevalDepth;
      u32 smark = enter();
      jmp_buf jb;
      jmp_buf* prevJmp = cSfinaeJmp;
      cSfinaeJmp = &jb;
      volatile bool rhsOk = false;
      if (setjmp(jb) == 0) {
        b = binaries(p + 1);
        rhsOk = true;
      }
      cSfinaeJmp = prevJmp;
      unevalDepth = savedUneval;
      parseDepth = savedParseDepth;
      if (!rhsOk) {
        rollbackSfinaeInsts(instMark);
        leave(smark);
        depth = savedDepth;
        blockUsedNs.resize(savedBlockUsedNs);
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
      } else {
        sfinaeInsts.resize(instMark);
        leave(smark);
      }
    } else {
      b = binaries(p + 1);
    }
    if (dead)
      unevalDepth--;
    a = binary((Tok)op, a, b, l);
  }
}

Expr* CParser::castExpr() {
  if (k() != T_LPAREN || !isType(1))
    return unaryExpr();
  if (cxx) {
    // C++17 fold expression '(pat op ...)' is never a C-style cast
    {
      u32 scan = at + 1, par = 0, brc = 0;
      while (scan < toks.n) {
        u16 tk = toks[scan].k;
        if (tk == T_LPAREN || tk == T_LBRACK)
          par++;
        else if (tk == T_RPAREN) {
          if (par == 0 && brc == 0)
            break;
          if (par > 0)
            par--;
        } else if (tk == T_RBRACK && par > 0)
          par--;
        else if (tk == T_LBRACE)
          brc++;
        else if (tk == T_RBRACE && brc > 0)
          brc--;
        else if (par == 0 && brc == 0 && tk == T_ELLIPSIS)
          return unaryExpr();
        scan++;
      }
    }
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
  bool ptrConst = false;
  CxxScope* esc = nullptr;
  bool isRef = false, isConst = false, isRvalRef = false;
  Type* t = typeName_(&rk, &isRef, &isConst, &isRvalRef, &ptrConst, &esc);
  expect(T_RPAREN);
  if (isRef)
    return cxxRefCast(0, castExpr(), t, isConst, isRvalRef, esc, l);
  if (k() == T_LBRACE)
    return postfix(compound(t, l));
  Expr* e = rv(castExpr());
  if (t->kind == Type::Struct && t->plain() == e->ty->plain())
    return e;
  Expr* r = cast(e, t);
  if (r == e && !esc && (getExprEnum(e) || (e->k == EK::Int && e->sym))) {
    r = mk(EK::Cast, t->plain(), l);
    r->a = e;
  }
  r->cRank = rk;
  r->cPtrConst = ptrConst;
  if (esc)
    setExprEnum(r, esc->name);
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
      if (Expr* ov = cxxTryUnaryOp(isInc ? "operator++" : "operator--", e, false, l))
        return ov;
    return update(op, e, num(1, types.ti32, l), false, l);
  }
  case T_AMP: {
    at++;
    if (cxx) {
      CxxScope* qsc = nullptr;
      u32 nextOff = 0;
      if (peekScopePrefix(0, qsc, nextOff) && qsc->isClass && qsc->cls && k(nextOff) == T_IDENT && !key(nextOff)) {
        Sym fnm = peek(nextOff).s;
        if (FieldAt f = cxxFieldAt(qsc->cls, fnm); f.m) {
          if (f.many)
            cError(l, "the member '%s' of '%s' is ambiguous", S(fnm), S(qsc->cls->name));
          if (f.m->isBit || f.m->isRef)
            cError(l, "a pointer to the %s member '%s'", f.m->isBit ? "bit-field" : "reference", S(fnm));
          at += nextOff + 1;
          return num(f.off, memberPtrType(f.cls, f.m->ty), l);
        }
        // (of overloaded ones the context has to choose)
        Ent* fe = cxxLookupInScope(qsc, fnm, false);
        if (fe && fe->overloads && fe->overloads->n == 1 && !fe->ftmpls && (*fe->overloads)[0]->member == MK_METHOD) {
          Expr* e = castExpr();
          return isFnName(e) ? cxxMemberFnPtr((*fe->overloads)[0], l) : e;
        }
      }
    }
    Expr* e = castExpr();
    if (isFnName(e))
      return e;
    if (!isLval(e))
      cError(l, "the address of a value");
    if (isBits(e))
      cError(l, "the address of a bit-field");
    Expr* r = addrOf(e, ptrTo(e->ty));
    r->cRank = e->cRank;
    if (e->cConst)
      r->cPtrConst = true;
    return r;
  }
  case T_STAR: {
    at++;
    Expr* e = castExpr();
    if (cxx && e->ty->plain()->kind == Type::Struct)
      if (Expr* ov = cxxTryUnaryOp("operator*", e, false, l))
        return ov;
    e = rv(e);
    if (e->ty->kind == Type::Fn)
      return e;
    if (e->ty->kind != Type::Ptr)
      cError(l, "'*' of %s, not a pointer", tn(e->ty));
    Expr* r = deref(e, l);
    if (e->cPtrConst)
      r->cConst = true;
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
  case T_PLUS: {
    at++;
    Expr* e = castExpr();
    return complexElemOf(e->ty) ? rv(e) : promote(e);
  }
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
      return field(e, ce, isImag ? ce->size() : 0, l);
    return isImag ? (e->ty->isFloat() ? fnum(0.0, e->ty->plain(), l) : num(0, e->ty->plain(), l)) : e;
  }
  if (key() == K_sizeof || key() == K__Alignof || key() == K_alignof)
    return sizeofExpr(key() == K__Alignof || key() == K_alignof);
  return postfix(primary());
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
      u64 off = at.at.off + at.off;
      bool vol = t->vol, objConst = e->ty->kind == Type::Ptr ? e->cPtrConst : e->cConst;
      if (at.at.virt && (e->ty->kind == Type::Ptr || isLval(e))) {
        e = cxxToPart(e->ty->kind == Type::Ptr ? e : addrOf(e, types.ptr(t->plain())), at.at, types.ptr(at.cls->ty), l, false);
        off = at.off;
      } else if (at.at.virt)
        off += cxxVbaseOff((CStruct*)t->sd, at.at.virt);
      if (x->bits)
        return bitMember(off ? field(e, at.in->ty, off, l) : e, *x, vol, l);
      if (x->isRef) {
        Expr* fp = field(e, types.ptr(x->ty->plain()), off, l);
        fp->sym = x->name;
        Expr* d = deref(fp, l);
        d->cRank = x->rank;
        d->cConst = x->isConst;
        d->cPtrConst = x->ptrConst;
        if (x->enumScope)
          setExprEnum(d, x->enumScope->name);
        return d;
      }
      Expr* f = field(e, vol ? types.volat(x->ty) : x->ty, off, l);
      f->sym = x->name;
      f->cRank = x->rank;
      f->cConst = x->isConst || (objConst && !x->isMutable);
      f->cPtrConst = x->ptrConst;
      if (x->enumScope)
        setExprEnum(f, x->enumScope->name);
      return f;
    }
    // Static data member accessed via obj.statVar or ptr->statVar
    if (Ent* se = cxxLookupInScope(((CStruct*)t->sd)->scope, s, false))
      if (se->k == Ent::Var_ || se->k == Ent::Enum)
        return use(se, s, l);
    cError(l, "%s has no member '%s'", tn(t), S(s));
  }
  Vec<const Member_*> path;
  if (!findMember(t, s, path))
    cError(l, "%s has no member '%s'", tn(t), S(s));
  bool vol = t->vol, cnst = e->ty->kind == Type::Ptr ? e->cPtrConst : e->cConst;
  for (const Member_* x : path) {
    if (x->bits)
      return bitMember(e, *x, vol, l);
    e = field(e, vol ? types.volat(x->ty) : x->ty, x->off, l);
    e->sym = x->name;
    e->cRank = x->rank;
    e->cConst = cnst |= x->isConst;
    e->cPtrConst = x->ptrConst;
    vol = e->ty->vol;
  }
  return e;
}

Expr* CParser::postfix(Expr* e) {
  for (;;) {
    Loc l = loc();
    switch (k()) {
    case T_LBRACK: {
      if (cxx && k(1) == T_LBRACK && e->ty->plain()->kind == Type::Bool)
        return e;
      at++;
      Expr* i = expr();
      expect(T_RBRACK);
      if (cxx && e->ty->plain()->kind == Type::Struct) {
        if (Expr* ov = cxxTrySubscript(e, i, l)) {
          e = ov;
          break;
        }
      }
      if (isInt(e->ty))
        std::swap(e, i);
      i = promote(i);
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
        at++;
        Vec<Expr*> args;
        cxxParseArgList(args, nullptr, nullptr, T_RPAREN);
        expect(T_RPAREN);
        e = cxxTryCallOp(e, args, l);
      } else {
        e = call(e);
      }
      break;
    case T_DOT:
    case C_ARROW: {
      bool arrow = k() == C_ARROW;
      at++;
      if (cxx && accept(T_STAR)) {
        Expr* pm = castExpr();
        if (Expr* ov = arrow ? cxxTryBinaryOp(C_ARROW, e, pm, l) : nullptr) {
          e = ov;
          break;
        }
        pm = rv(pm);
        if (!findMemberPtr(pm->ty))
          cError(l, "right operand of '%s*' is not a pointer to member", arrow ? "->" : ".");
        Vec<Stmt*> pre;
        Expr* obj = arrow ? rv(e) : isLval(e) ? addrOf(e, types.ptr(e->ty->plain()))
                                              : cxxBindRef(e, e->ty->plain(), true, pre, l);
        e = cxxMemberPtrCall(pre.n ? seq(pre, obj) : obj, pm, l);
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
      bool objConst = arrow ? e->cPtrConst : e->cConst;
      bool objVol = arrow ? (e->ty->plain()->kind == Type::Ptr && e->ty->plain()->elem->vol) : e->ty->vol;
      e = rv(e);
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
          needComplete(st, l);
          // Explicit destructor call: obj.~Cls() or p->~Cls()
          if (accept(T_TILDE)) {
            ident("destructor name");
            expect(T_LPAREN);
            expect(T_RPAREN);
            Expr* objPtr = arrow ? e : addrOf(e, types.ptr(st));
            Vec<Stmt*> ss;
            ss.push(cxxDestruct(cls, objPtr, l, false));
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
          if (peekScopePrefix(0, qsc, nextOff) && qsc->isClass && qsc->cls) {
            at += nextOff;
            targetCls = qsc->cls;
            nonVirt = true;
          }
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
                e = cxxCallFunc(cf, nullptr, args, l, true);
              } else {
                Vec<Stmt*> pre;
                Expr* objPtr = arrow ? e : (isLval(e) ? addrOf(e, types.ptr(st)) : cxxBindRef(e, st, true, pre, l));
                Expr* res = cxxCallFunc(cf, objPtr, args, l, nonVirt);
                e = pre.n ? seq(pre, res) : res;
              }
              break;
            }
          }
          e = member(e, s, l);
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
      if (cxx && e->ty->plain()->kind == Type::Struct) {
        if (Expr* ov = cxxTryUnaryOp(isInc ? "operator++" : "operator--", e, true, l)) {
          e = ov;
          break;
        }
      }
      e = update(isInc ? T_PLUS : T_MINUS, e, num(1, types.ti32, l), true, l);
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
  Type* ft = f->ty->plain();
  checkReturnAbi(ft->elem, l);
  bool dots = variadic(ft), open = noproto(ft);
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
        Type* pt = ft->params[av.n];
        if (pt->plain()->kind == Type::Ptr) {
          Type* pe = pt->plain()->elem->plain();
          Type* ae = a->ty->plain();
          if (isLval(a)) {
            if (ae == pe)
              a = addrOf(a, pt);
            else if (ae->kind == Type::Struct && pe->kind == Type::Struct && isBaseOf((CStruct*)pe->sd, (CStruct*)ae->sd))
              a = cxxToBase(addrOf(a, types.ptr(ae)), (CStruct*)pe->sd, l);
            else
              a = convert(a, pt, "argument");
          } else if (ae == pe && !isNullConst(a)) {
            Vec<Stmt*> tmpSs;
            a = cxxBindRef(a, pe, true, tmpSs, l);
            if (tmpSs.n)
              a = seq(tmpSs, a);
          } else {
            a = convert(a, pt, "argument");
          }
        } else {
          a = convert(a, pt, "argument");
        }
      } else {
        a = promote(a);
        if (a->ty->plain() == types.tf32)
          a = cast(a, types.tf64);
        if (!isScalar(a->ty) && a->ty->kind != Type::Struct)
          cError(a->loc, "an argument of %s", tn(a->ty));
      }
      av.push(a);
      ts.push(av.n <= np ? ft->params[av.n - 1] : a->ty->plain());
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
  Expr* e = mk(EK::Call, ft->elem, l);
  if (dots || open) {
    // a call through the type of just these arguments
    if (dots)
      varArgs(av, ts, np, l);
    Type* t = types.fn(ft->elem, ts, dots);
    if (dots && isFnName(f) && !f->fn->checked && f->fn->pub)
      callVariant(e, f->fn, t);
    else
      e->a = retype(f, t);
  } else if (isFnName(f)) {
    e->fn = f->fn;
  } else {
    e->a = f;
  }
  e->args = A.slice(av);
  if (isFnName(f)) {
    e->cRank = f->fn->retRank;
    e->cPtrConst = f->fn->retPtrConst;
  }
  if (pre.n)
    e = seq(pre, e);
  if (cxx) {
    if (u8 rf = getFnRetRef(ft)) {
      e = deref(e, l);
      if (rf & 2)
        e->cXval = true;
      if (rf & 4)
        e->cConst = true;
      if (rf & 8)
        e->cPtrConst = true;
    }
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
  Type* t = !typed ? nullptr : len == "" ? (sgn ? types.ti32 : types.tu32)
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
    return rt->bits < x->ty->plain()->bits ? rel(T_NE, cast(result(x), x->ty), get(low))
           : rt->sign                      ? (result(x), num(0, types.tbool, l))
                                           : (result(x), rel(T_LT, get(low), num(0, x->ty->plain(), l)));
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
  } else if (u32 regs = types.ptrBytes * 8; need <= 32 || (need <= 64 && (regs == 64 || max > 32 || op != T_STAR))) {
    // exact in a signed type
    Type* wt = need <= 32 ? types.ti32 : types.ti64;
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
      ct = genericType(types.ptr(ctrl->ty->elem), ctrl->cRank, ctrl->k != EK::Str && ctrl->cConst);
    else
      ct = genericType(ctrl->ty, ctrl->cRank, ctrl->cPtrConst);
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
        bool pc = false;
        Type* ty = typeName_(&rk, nullptr, nullptr, nullptr, &pc, nullptr, true);
        expect(T_COLON);
        GenericType g = genericType(ty, rk, pc);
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
    if (!vaDefs())
      cError(l, "stdarg builtins are not supported on this target yet");
    auto vaPtr = [&](Expr* e) -> Expr* {
      if (!tvaTag) {
        if (e->ty->plain() != tvalist || !isLval(e))
          cError(e->loc, "expected va_list");
        taken(e);
        return addrOf(e, types.ptr(tvalist));
      }
      if (T.cc == CC_AAPCS64 && e->ty->plain() == tvaTag) {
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
    auto vaField = [&](Var* pv, u32 idx) -> Expr* {
      const Field& fd = tvaTag->sd->fields[idx];
      Expr* f = mk(EK::Field, fd.ty, l);
      f->a = nameOf(pv, l);
      f->sym = fd.name;
      f->ival = (i64)fd.off;
      return f;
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
    // __builtin_va_arg(ap, T): System V AMD64 ABI 3.5.7
    Expr* ap = vaPtr(assignment());
    expect(T_COMMA);
    Type* ty = typeName_();
    expect(T_RPAREN);
    needComplete(ty, l);
    noLongDouble(ty, l);
    if (!tvaTag) {
      // System V i386 ABI: the arguments in memory one after another, in words
      Vec<Stmt*> ss;
      Var* pv = newVar(0, ap->ty, l);
      ss.push(let(pv, ap, l));
      Type* pu8 = types.ptr(types.tu8);
      Var* av = newVar(0, pu8, l);
      ss.push(let(av, retype(deref(nameOf(pv, l), l), pu8), l));
      Expr* next = mk(EK::Binary, pu8, l);
      next->op = T_PLUS;
      next->a = nameOf(av, l);
      next->b = num((i64)((ty->size() + 3) & ~3ull), tintptr(), l);
      ss.push(exprStmt(assign(deref(nameOf(pv, l), l), retype(next, tvalist), l)));
      return seq(ss, deref(retype(nameOf(av, l), types.ptr(ty)), l));
    }
    if (ty->kind == Type::Struct || ty->kind == Type::Array)
      cError(l, "va_arg of aggregate type is not supported yet");
    bool isFp = ty->isFloat();
    Type* pu8 = types.ptr(types.tu8);
    Vec<Stmt*> ss;
    Var* pv = newVar(0, types.ptr(tvaTag), l);
    ss.push(let(pv, ap, l));
    Var* av = newVar(0, pu8, l);
    ss.push(let(av, nullptr, l));
    if (T.cc == CC_AAPCS64) {
      u32 offField = isFp ? 4 : 3;
      u32 topField = isFp ? 2 : 1;
      i64 step = isFp ? 16 : 8;
      Var* ov = newVar(0, types.ti32, l);
      ss.push(let(ov, vaField(pv, offField), l));
      // then: a = p->top + (isize)o; p->offs = o + step;
      Vec<Stmt*> th;
      Expr* ptrAdd = mk(EK::Binary, pu8, l);
      ptrAdd->op = T_PLUS;
      ptrAdd->a = vaField(pv, topField);
      ptrAdd->b = cast(nameOf(ov, l), tintptr());
      th.push(exprStmt(assign(nameOf(av, l), ptrAdd, l)));
      th.push(exprStmt(assign(vaField(pv, offField), binary(T_PLUS, nameOf(ov, l), num(step, types.ti32, l), l), l)));
      // else: a = p->__stack; p->__stack = a + 8;
      Vec<Stmt*> el;
      el.push(exprStmt(assign(nameOf(av, l), vaField(pv, 0), l)));
      Expr* ovAdd = mk(EK::Binary, pu8, l);
      ovAdd->op = T_PLUS;
      ovAdd->a = nameOf(av, l);
      ovAdd->b = num(8, tintptr(), l);
      el.push(exprStmt(assign(vaField(pv, 0), ovAdd, l)));
      Stmt* ifs = mkS(SK::If, l);
      ifs->e = binary(T_LT, nameOf(ov, l), num(0, types.ti32, l), l);
      ifs->then_ = mkS(SK::Block, l);
      ifs->then_->body = A.slice(th);
      ifs->else_ = mkS(SK::Block, l);
      ifs->else_->body = A.slice(el);
      ss.push(ifs);
      return seq(ss, deref(retype(nameOf(av, l), types.ptr(ty)), l));
    }
    if (ty->plain() == tldouble && ty->bits == 128) {
      Expr* p = vaField(pv, 2);
      Type* ut = tuintptr();
      Expr* aligned = binary(T_AMP, binary(T_PLUS, cast(p, ut), num(15, ut, l), l), num(~15ull, ut, l), l);
      ss.push(exprStmt(assign(nameOf(av, l), cast(aligned, pu8), l)));
      ss.push(exprStmt(assign(p, advance(nameOf(av, l), num(16, tintptr(), l), false, l), l)));
      return seq(ss, deref(retype(nameOf(av, l), types.ptr(ty)), l));
    }
    u32 offField = isFp ? 1 : 0;
    i64 limit = isFp ? 160 : 40;
    i64 step = isFp ? 16 : 8;
    Var* ov = newVar(0, types.tu32, l);
    ss.push(let(ov, vaField(pv, offField), l));
    // then: a = p->reg_save_area + o; p->offset = o + step;
    Vec<Stmt*> th;
    Expr* ptrAdd = mk(EK::Binary, pu8, l);
    ptrAdd->op = T_PLUS;
    ptrAdd->a = vaField(pv, 3);
    ptrAdd->b = cast(nameOf(ov, l), tintptr());
    th.push(exprStmt(assign(nameOf(av, l), ptrAdd, l)));
    th.push(exprStmt(assign(vaField(pv, offField), binary(T_PLUS, nameOf(ov, l), num(step, types.tu32, l), l), l)));
    // else: a = p->overflow_arg_area; p->overflow_arg_area = a + 8;
    Vec<Stmt*> el;
    el.push(exprStmt(assign(nameOf(av, l), vaField(pv, 2), l)));
    Expr* ovAdd = mk(EK::Binary, pu8, l);
    ovAdd->op = T_PLUS;
    ovAdd->a = nameOf(av, l);
    ovAdd->b = num(8, tintptr(), l);
    el.push(exprStmt(assign(vaField(pv, 2), ovAdd, l)));
    Stmt* ifs = mkS(SK::If, l);
    ifs->e = binary(T_LE, nameOf(ov, l), num(limit, types.tu32, l), l);
    ifs->then_ = mkS(SK::Block, l);
    ifs->then_->body = A.slice(th);
    ifs->else_ = mkS(SK::Block, l);
    ifs->else_->body = A.slice(el);
    ss.push(ifs);
    return seq(ss, deref(retype(nameOf(av, l), types.ptr(ty)), l));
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
    return num((u64)a.off, tuintptr(), l);
  }
  return nullptr;
}

Expr* CParser::primary() {
  Depth _d(*this, loc());
  Loc l = loc();
  const CTok& t = peek();
  switch (t.k) {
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
      }
      Expr* e = mk(EK::Block, val ? last->e->ty->plain() : types.tvoid, l);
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
        u32 scan = at, par = 0, brc = 0, elPos = 0, endPos = 0;
        while (scan < toks.n) {
          u16 tk = toks[scan].k;
          if (tk == T_LPAREN || tk == T_LBRACK)
            par++;
          else if (tk == T_RPAREN) {
            if (par == 0 && brc == 0) {
              endPos = scan;
              break;
            }
            if (par > 0)
              par--;
          } else if (tk == T_RBRACK && par > 0)
            par--;
          else if (tk == T_LBRACE)
            brc++;
          else if (tk == T_RBRACE && brc > 0)
            brc--;
          else if (par == 0 && brc == 0 && tk == T_ELLIPSIS)
            elPos = scan;
          scan++;
        }
        if (elPos && endPos > at) {
          auto hasPackIn = [&](u32 s, u32 e) -> bool {
            for (u32 j = s; j < e; j++)
              if (toks[j].k == T_IDENT && !(toks[j].s < kw.n && kw[toks[j].s]))
                if (Ent* pe = cxxLookupName(toks[j].s); pe && (pe->k == Ent::Pack || pe->k == Ent::ValPack))
                  return true;
            return false;
          };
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
            if (hasPackIn(elPos + 2, endPos)) {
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
            Vec<Pair<Sym, Ent*>> packs;
            u32 packLen = 0;
            bool foundPack = false;
            for (u32 j = patS; j < patE; j++)
              if (toks[j].k == T_IDENT && !(toks[j].s < kw.n && kw[toks[j].s]))
                if (Ent* pe = cxxLookupName(toks[j].s); pe && (pe->k == Ent::Pack || pe->k == Ent::ValPack)) {
                  bool dup = false;
                  for (const auto& pp : packs)
                    if (pp.first == toks[j].s)
                      dup = true;
                  if (!dup) {
                    packs.push(makePair(toks[j].s, pe));
                    packLen = pe->k == Ent::Pack ? (pe->packElems ? pe->packElems->n : 0)
                                                 : (pe->valPack ? pe->valPack->n : 0);
                    foundPack = true;
                  }
                }
            if (foundPack) {
              auto evalSlice = [&](u32 s) -> Expr* {
                TokPos sv = savePos();
                at = s;
                pendingGt = false;
                inTmplArg = false;
                Expr* r = castExpr();
                if (k() != foldOp && k() != T_RPAREN) {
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
                return binary((Tok)foldOp, lhs, rhs, l);
              };
              Vec<Expr*> elems;
              for (u32 pi = 0; pi < packLen; pi++) {
                u32 mk = enter();
                for (const auto& pp : packs) {
                  if (pp.second->k == Ent::Pack) {
                    cxxBindTmplArg(pp.first, (*pp.second->packElems)[pi], l);
                  } else {
                    Ent* ve = (*pp.second->valPack)[pi];
                    if (names.n <= pp.first)
                      names.resize(pp.first + 1);
                    undo.push(Undo{pp.first, false, names[pp.first]});
                    names[pp.first] = ve;
                  }
                }
                elems.push(evalSlice(patS));
                leave(mk);
              }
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
                      : foldOp == T_COMMA ? retypeVoid(num(0, types.ti32, l))
                                          : num(0, types.ti32, l);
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
      Type* ct = u8c ? types.tu8 : pre == 'L' ? twchar
                               : pre == 'u'   ? types.tu16
                                              : types.tu32;
      return num((u64)v, ct, l);
    }
    if (cxx && !wide) {
      Expr* r = num(wrap(v, tchar), tchar, l);
      r->cRank = 3;
      return r;
    }
    return num((u64)v, u8c ? types.tu8 : types.ti32, l);
  }
  case T_STR: return string();
  default: break;
  }
  if (cxx) {
    if (k() == T_LBRACK && k(1) != T_LBRACK)
      return cxxLambda(l);
    switch (key()) {
    case K_true: at++; return num(1, types.tbool, l);
    case K_false: at++; return num(0, types.tbool, l);
    case K_nullptr: {
      at++;
      Expr* e = mk(EK::Null, types.ptr(types.tvoid), l);
      e->cRank = 6;
      return e;
    }
    case K_noexcept:
      if (k(1) == T_LPAREN) {
        at++;
        skipParens();
        return num(1, types.tbool, l);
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
        if (Ent* oe = cxxLookupName(opNm); oe && oe->k == Ent::Overload) {
          static const Vec<CxxFuncTmpl*> emptyTmpls;
          Vec<CxxTmplArg> noExpl;
          CxxFunc* cf = cxxResolveCall(*oe->overloads, oe->ftmpls ? *oe->ftmpls : emptyTmpls, noExpl, false, args, lv, cs, l, S(opNm));
          return cxxCallFunc(cf, nullptr, args, l);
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
    case K___decltype: {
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
        Expr* r = args.n ? cast(rv(args[0]), sp.ty) : zero(sp.ty, l);
        r->cRank = sp.rank;
        return r;
      }
      restorePos(dsv);
      break;
    }
    case K_bool:
    case K_char:
    case K_wchar_t:
    case K_char8_t:
    case K_char16_t:
    case K_char32_t:
    case K_short:
    case K_int:
    case K_long:
    case K_signed:
    case K_unsigned:
    case K_float:
    case K_double:
    case K_void: {
      Spec sp;
      specifiers(sp);
      bool braced = accept(T_LBRACE);
      if (!braced)
        expect(T_LPAREN);
      u16 endTok = braced ? T_RBRACE : T_RPAREN;
      if (accept(endTok)) {
        if (sp.ty->kind == Type::Void)
          return retypeVoid(num(0, types.ti32, l));
        Expr* z = zero(sp.ty, l);
        z->cRank = sp.rank;
        return z;
      }
      Expr* arg = rv(braced ? assignment() : expr());
      expect(endTok);
      Expr* r = cast(arg, sp.ty);
      if (r == arg && getExprEnum(r) && !sp.enumScope) {
        Expr* c = mk(EK::Cast, sp.ty->plain(), l);
        c->a = r;
        r = c;
      }
      r->cRank = sp.rank;
      return r;
    }
    default: break;
    }
    // Qualified name or qualified type functional cast: [::] (Scope ::)+ name
    CxxScope* qsc = nullptr;
    u32 nextOff = 0;
    if (peekScopePrefix(0, qsc, nextOff)) {
      u32 after = 0;
      if (Ent* te = cxxLookupTypeAt(0, &after)) {
        if (k(after) == T_LPAREN || k(after) == T_LBRACE) {
          bool braced = k(after) == T_LBRACE;
          if (te->ty->plain()->kind == Type::Struct)
            needComplete(te->ty->plain(), l);
          if (braced && (te->ty->plain()->kind == Type::Array ||
                         (te->ty->plain()->kind == Type::Struct && !((CStruct*)te->ty->plain()->sd)->hasUserCtor))) {
            at += after;
            return cxxTempAggregate(te->ty, l);
          }
          at += after + 1;
          u16 endTok = braced ? T_RBRACE : T_RPAREN;
          Vec<Expr*> args;
          cxxParseArgList(args, nullptr, nullptr, endTok);
          expect(endTok);
          if (te->ty->plain()->kind == Type::Struct)
            return cxxTempConstruct((CStruct*)te->ty->plain()->sd, args, l, braced);
          Expr* a0 = args.n ? rv(args[0]) : nullptr;
          Expr* r = a0 ? cast(a0, te->ty) : zero(te->ty, l);
          if (r == a0 && getExprEnum(r) && !te->enumScope) {
            Expr* c = mk(EK::Cast, te->ty->plain(), l);
            c->a = r;
            r = c;
          }
          r->cRank = te->rank;
          if (te->enumScope)
            setExprEnum(r, te->enumScope->name);
          return r;
        }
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
          return cxxCallFunc(cf, nameOf(thisVar, l), args, l, true);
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
            return member(retype(nameOf(thisVar, l), types.ptr(qsc->cls->ty)), nm, l);
        }
        if (unevalDepth) {
          u64 off = 0;
          if (cxxFindField(qsc->cls, nm, off))
            return member(mk(EK::Null, types.ptr(qsc->cls->ty), l), nm, l);
        }
        if (Ent* se = cxxLookupInScope(qsc, nm, false)) {
          if (se->k == Ent::VarTmpl && k() == T_LT) {
            Vec<CxxTmplArg> targs;
            parseTemplateArgs(targs, &se->vtmpl->params);
            return use(instantiateVarTmpl(se->vtmpl, targs, l), nm, l);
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
        if (ftmpls.n && k() == T_LT) {
          Vec<CxxTmplArg> explArgs;
          parseTemplateArgs(explArgs, ftmpls.n == 1 ? &ftmpls[0]->params : nullptr);
          CxxFuncTmpl* chosen = ftmpls[0];
          for (CxxFuncTmpl* cand : ftmpls)
            if (cand->params.n >= explArgs.n) {
              chosen = cand;
              break;
            }
          while (explArgs.n < chosen->params.n && chosen->params[explArgs.n].defStart)
            explArgs.push(cxxEvalTmplDefault(chosen->params[explArgs.n], chosen->params, explArgs, chosen->scope, chosen->owner));
          CxxFunc* cf = instantiateFuncTmpl(chosen, explArgs, l);
          addFunc(cf->fn);
          Expr* fe = mk(EK::Name, cf->fn->ty, l);
          fe->fn = cf->fn;
          return fe;
        }
      }
      return use(e, nm, l);
    }
    // Unqualified type functional cast / temporary construction: T(args) or T{args}
    u32 after = 0;
    if (Ent* te = cxxLookupTypeAt(0, &after)) {
      bool shadowedByVal = false;
      if (after == 1 && k() == T_IDENT && !key() && !(curClass && peek().s == curClass->name)) {
        Ent* ve = cxxLookupName(peek().s);
        if (ve && ve->k != Ent::Typedef && ve->k != Ent::Tag && ve->k != Ent::ClassTmpl &&
            ve->k != Ent::AliasTmpl)
          shadowedByVal = true;
      }
      if (!shadowedByVal && (k(after) == T_LPAREN || k(after) == T_LBRACE)) {
        bool braced = k(after) == T_LBRACE;
        if (te->ty->plain()->kind == Type::Struct)
          needComplete(te->ty->plain(), l);
        if (braced && (te->ty->plain()->kind == Type::Array ||
                       (te->ty->plain()->kind == Type::Struct && !((CStruct*)te->ty->plain()->sd)->hasUserCtor))) {
          at += after;
          return cxxTempAggregate(te->ty, l);
        }
        at += after + 1;
        u16 endTok = braced ? T_RBRACE : T_RPAREN;
        Vec<Expr*> args;
        cxxParseArgList(args, nullptr, nullptr, endTok);
        expect(endTok);
        if (te->ty->plain()->kind == Type::Struct)
          return cxxTempConstruct((CStruct*)te->ty->plain()->sd, args, l, braced);
        Expr* a0 = args.n ? rv(args[0]) : nullptr;
        Expr* r = a0 ? cast(a0, te->ty) : zero(te->ty, l);
        if (r == a0 && getExprEnum(r) && !te->enumScope) {
          Expr* c = mk(EK::Cast, te->ty->plain(), l);
          c->a = r;
          r = c;
        }
        r->cRank = te->rank;
        if (te->enumScope)
          setExprEnum(r, te->enumScope->name);
        return r;
      }
    }
  }
  if (Expr* b = cxxPrimaryBuiltin(l))
    return b;
  if (t.k != T_IDENT || key())
    cError(l, "expected an expression, found '%s'", at < toks.n ? S(t.s) : "end of file");
  std::string_view s = S(t.s);
  if (k(1) == T_LPAREN &&
      (s == "__isnan" || s == "__isnanf" || s == "__builtin_isnan" || s == "__isinf" || s == "__isinff" ||
       s == "__builtin_isinf" || s == "__isfinite" || s == "__isfinitef" || s == "__builtin_isfinite" ||
       s == "__signbit" || s == "__signbitf" || s == "__builtin_signbit")) {
    at++;
    expect(T_LPAREN);
    Expr* a = rv(assignment());
    expect(T_RPAREN);
    bool isF = s == "__isnanf" || s == "__isinff" || s == "__isfinitef" || s == "__signbitf";
    bool isGen = s.size() > 10 && s.substr(0, 10) == "__builtin_";
    Type* ft = isGen && a->ty->plain()->isFloat() ? a->ty->plain() : (isF ? types.tf32 : types.tf64);
    noLongDouble(ft, l);
    if (ft == tldouble && !longDouble())
      ft = types.tf64;
    a = convert(a, ft, "argument");
    if (s == "__isnan" || s == "__isnanf" || s == "__builtin_isnan") {
      Vec<Stmt*> ss;
      Var* v = newVar(0, ft, l);
      ss.push(let(v, a, l));
      return seq(ss, cast(binary(T_NE, nameOf(v, l), nameOf(v, l), l), types.ti32));
    }
    if (ft->bits == 128) {
      Vec<Stmt*> ss;
      Var* v = newVar(0, ft, l);
      ss.push(let(v, a, l));
      if (s == "__builtin_signbit") {
        Expr* bytes = cast(addrOf(nameOf(v, l), types.ptr(ft)), types.ptr(types.tu8));
        Expr* hi = deref(advance(bytes, num(9, tintptr(), l), false, l), l);
        return seq(ss, binary(T_SHR, hi, num(7, types.ti32, l), l));
      }
      bool finite = s == "__builtin_isfinite";
      Expr* lo = binary(finite ? T_GT : T_EQ, nameOf(v, l), fnum(-(long double)HUGE_VAL, ft, l), l);
      Expr* hi = binary(finite ? T_LT : T_EQ, nameOf(v, l), fnum((long double)HUGE_VAL, ft, l), l);
      return seq(ss, binary(finite ? T_ANDAND : T_OROR, lo, hi, l));
    }
    Type* ut = ft->bits == 32 ? types.tu32 : types.tu64;
    Vec<Expr*> ba;
    ba.push(a);
    Expr* bc = mk(EK::Call, ut, l);
    bc->builtin = BI_BITCAST;
    bc->args = A.slice(ba);
    if (s == "__signbit" || s == "__signbitf" || s == "__builtin_signbit")
      return cast(binary(T_SHR, bc, num(ft->bits - 1, ut, l), l), types.ti32);
    u64 mask = ft->bits == 32 ? 0x7fffffffu : 0x7fffffffffffffffull;
    u64 inf = ft->bits == 32 ? 0x7f800000u : 0x7ff0000000000000ull;
    if (s == "__isfinite" || s == "__isfinitef" || s == "__builtin_isfinite")
      return cast(binary(T_NE, binary(T_AMP, bc, num(inf, ut, l), l), num(inf, ut, l), l), types.ti32);
    return cast(binary(T_EQ, binary(T_AMP, bc, num(mask, ut, l), l), num(inf, ut, l), l), types.ti32);
  }
  if (cxx) {
    Ent* locE = get(names, t.s);
    if (locE && locE->k == Ent::Overload && fn && locE->depth >= fnBaseDepth && k(1) == T_LPAREN) {
      at += 2;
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
      auto addAdlScope = [&](CxxScope* sc) {
        if (!sc)
          return;
        Ent* ae = cxxLookupInScope(sc, t.s, false);
        if (ae && ae->k == Ent::Overload) {
          if (ae->overloads)
            for (CxxFunc* f : *ae->overloads) {
              bool dup = false;
              for (CxxFunc* ex : cands)
                if (ex == f)
                  dup = true;
              if (!dup)
                cands.push(f);
            }
          if (ae->ftmpls)
            for (CxxFuncTmpl* ft : *ae->ftmpls) {
              bool dup = false;
              for (CxxFuncTmpl* ex : allTmpls)
                if (ex == ft)
                  dup = true;
              if (!dup)
                allTmpls.push(ft);
            }
        }
      };
      auto addAdlCls = [&](auto& self, CStruct* cs) -> void {
        if (!cs)
          return;
        if (cs->scope)
          for (CxxScope* ns = cs->scope->parent; ns; ns = ns->parent)
            if (!ns->isClass)
              addAdlScope(ns);
        for (const auto& b : cs->cxxBases)
          self(self, b.base);
      };
      for (Expr* a : args) {
        Type* aty = a->ty->plain();
        if (aty->kind == Type::Ptr)
          aty = aty->elem->plain();
        if (aty->kind == Type::Struct)
          addAdlCls(addAdlCls, (CStruct*)aty->sd);
        else if (aty->kind == Type::Int) {
          Sym es = getExprEnum(a);
          if (!es && a->k == EK::Int && a->sym)
            es = a->sym;
          if (es) {
            CxxScope* esc = nullptr;
            if (Ent* te = cxxLookupTag(es); te && te->enumScope)
              esc = te->enumScope;
            else
              esc = cxxLookupScope(es);
            if (esc)
              for (CxxScope* ns = esc->parent; ns; ns = ns->parent)
                if (!ns->isClass)
                  addAdlScope(ns);
          }
        }
      }
      Vec<CxxTmplArg> noExpl;
      CxxFunc* cf = cxxResolveCall(cands, allTmpls, noExpl, false, args, lv, cs, l, S(t.s));
      return cxxCallFunc(cf, nullptr, args, l);
    }
    if (locE && locE->k != Ent::Typedef &&
        (locE->isTmplParam || (fn && locE->depth >= fnBaseDepth) ||
         (locE->k == Ent::Var_ && locE->var && locE->var->value && locE->var->value->k == EK::Int) ||
         (curClass && curClass->lamOuterClass && locE->depth > 0 && locE->k == Ent::Var_ && locE->var && locE->var->global))) {
      if (locE->k == Ent::VarTmpl && k(1) == T_LT) {
        at++;
        Vec<CxxTmplArg> targs;
        parseTemplateArgs(targs, &locE->vtmpl->params);
        return use(instantiateVarTmpl(locE->vtmpl, targs, l), t.s, l);
      }
      at++;
      return use(locE, t.s, l);
    }
    if (curClass) {
      u64 off = 0;
      if (curClass->lamOuterClass && thisVar && cxxFindField(curClass, t.s, off)) {
        at++;
        return member(nameOf(thisVar, l), t.s, l);
      }
      CStruct* cls = curClass->lamOuterClass ? curClass->lamOuterClass : curClass;
      Expr* clsThis = curClass->lamOuterClass ? (curClass->lamHasThis ? cxxOuterThis(l) : nullptr)
                                              : (thisVar ? nameOf(thisVar, l) : nullptr);
      if (clsThis && !curClass->lamOuterClass && curCxxFn && curCxxFn->isConstMethod)
        clsThis->cPtrConst = true;
      Vec<CxxFunc*> mcands;
      Vec<CxxFuncTmpl*> mftmpls;
      cxxCollectMethods(cls, t.s, mcands, &mftmpls);
      bool hasExpl = mftmpls.n && k(1) == T_LT && skipAngleBrackets(at + 1) < toks.n && toks[skipAngleBrackets(at + 1)].k == T_LPAREN;
      if (hasExpl || ((mcands.n || mftmpls.n) && k(1) == T_LPAREN)) {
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
      if (Ent* cm = cxxLookupInScope(cls->scope, t.s, false)) {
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
          CxxFunc* scf = (*cm->overloads)[0];
          if (!scf->defined && (scf->bodyTok || scf->initListTok) && (scf->owner || scf->friendClass))
            cxxInstantiateClassTmplMethod(scf);
          Func* sf = scf->fn;
          addFunc(sf);
          Expr* fe = mk(EK::Name, sf->ty, l);
          fe->fn = sf;
          return fe;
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
          // C++ [basic.lookup.argdep]: merge ADL candidates from argument types
          if (blockUsedNs.n) {
            auto addScope = [&](CxxScope* sc) {
              if (!sc)
                return;
              Ent* ae = cxxLookupInScope(sc, t.s, false);
              if (ae && ae->k == Ent::Overload) {
                if (ae->overloads)
                  for (CxxFunc* f : *ae->overloads) {
                    bool dup = false;
                    for (CxxFunc* ex : cands)
                      if (ex == f)
                        dup = true;
                    if (!dup)
                      cands.push(f);
                  }
                if (ae->ftmpls)
                  for (CxxFuncTmpl* ft : *ae->ftmpls) {
                    bool dup = false;
                    for (CxxFuncTmpl* ex : allTmpls)
                      if (ex == ft)
                        dup = true;
                    if (!dup)
                      allTmpls.push(ft);
                  }
              }
            };
            for (u32 bi = blockUsedNs.n; bi-- > 0;)
              addScope(blockUsedNs[bi].second);
            for (CxxScope* sc = curNs; sc; sc = sc->parent)
              addScope(sc);
            addScope(globalNs);
          }
          Vec<Type*> argTys;
          for (Expr* a : args)
            argTys.push(a->ty);
          cxxCollectAdl(t.s, argTys, &args, cands, &allTmpls, true);
          CxxFunc* cf = cxxResolveCall(cands, allTmpls, explArgs, hasExpl, args, lv, cs, l, S(t.s));
          return cxxCallFunc(cf, nullptr, args, l);
        }
        if (ftmpls.n && k(1) == T_LT) {
          at++;
          Vec<CxxTmplArg> explArgs;
          parseTemplateArgs(explArgs, ftmpls.n == 1 ? &ftmpls[0]->params : nullptr);
          CxxFuncTmpl* chosen = ftmpls[0];
          for (CxxFuncTmpl* cand : ftmpls)
            if (cand->params.n >= explArgs.n) {
              chosen = cand;
              break;
            }
          while (explArgs.n < chosen->params.n && chosen->params[explArgs.n].defStart)
            explArgs.push(cxxEvalTmplDefault(chosen->params[explArgs.n], chosen->params, explArgs, chosen->scope, chosen->owner));
          CxxFunc* cf = instantiateFuncTmpl(chosen, explArgs, l);
          addFunc(cf->fn);
          Expr* fe = mk(EK::Name, cf->fn->ty, l);
          fe->fn = cf->fn;
          return fe;
        }
      }
      if (e->k == Ent::Overload && e->overloads && e->overloads->n >= 1) {
        at++;
        Func* sf = (*e->overloads)[0]->fn;
        addFunc(sf);
        Expr* fe = mk(EK::Name, sf->ty, l);
        fe->fn = sf;
        return fe;
      }
      at++;
      return use(e, t.s, l);
    }
  } else if (Ent* e = get(names, t.s)) {
    at++;
    return use(e, t.s, l);
  }
  if (k(1) == T_LPAREN && (s == "__builtin_alloca" || s == "alloca")) {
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
  if (t.s < bname.n && bname[t.s])
    return builtinCall(builtinNames[bname[t.s] - 1]);
  if (s == "__func__" || s == "__FUNCTION__" || s == "__PRETTY_FUNCTION__") {
    at++;
    Expr* e = mk(EK::Str, types.array(tchar, strtab.len(fn ? fn->name : 0) + 1), l);
    e->sym = fn ? fn->name : strtab.intern("");
    return e;
  }
  if (s == "__builtin_expect") {
    at++;
    expect(T_LPAREN);
    Expr* e = convert(assignment(), tlong, "argument");
    expect(T_COMMA);
    Expr* v = fold(assignment());
    expect(T_RPAREN);
    if (e->k != EK::Int && v->k == EK::Int) {
      if (e->k != EK::Cast) {
        Expr* c = mk(EK::Cast, tlong, l);
        c->a = e;
        e = c;
      }
      e->expect = v->ival ? 1 : 2;
    }
    return e;
  }
  if (s == "__builtin_prefetch") {
    at++;
    expect(T_LPAREN);
    Vec<Expr*> args;
    args.push(convert(assignment(), types.ptr(types.tu8), "argument"));
    if (accept(T_COMMA)) {
      args.push(convert(assignment(), types.ti32, "argument"));
      if (accept(T_COMMA))
        assignment();
    }
    expect(T_RPAREN);
    Expr* e = mk(EK::Call, types.tvoid, l);
    e->builtin = BI_PREFETCH;
    e->args = A.slice(args);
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
    Type* ft = extended && longDouble() ? tldouble : single ? types.tf32
                                                            : types.tf64;
    at++;
    expect(T_LPAREN);
    expect(T_RPAREN);
    return fnum((long double)HUGE_VAL, ft, l);
  }
  if (s == "__builtin_nan" || s == "__builtin_nanf" || s == "__builtin_nanl" ||
      s == "__builtin_nans" || s == "__builtin_nansf" || s == "__builtin_nansl") {
    Type* ft = s.back() == 'l' && longDouble() ? tldouble : s.back() == 'f' ? types.tf32
                                                                            : types.tf64;
    at++;
    expect(T_LPAREN);
    if (k() != T_RPAREN)
      assignment();
    expect(T_RPAREN);
    return fnum(__builtin_nanl(""), ft, l);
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
    return seq(ss, retypeVoid(num(0, types.ti32, l)));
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
      Type* t = len == "" ? types.tu32 : len == "l" ? tulong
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
      c = cast(c, types.ti32);
      if (par)
        return seq(ss, mkBin(T_AMP, c, num(1, types.ti32, l), types.ti32, l));
      // (ctz(x) + 1) & -(x != 0)
      Expr* some = cast(mkBin(T_NE, nameOf(v, l), num(0, t, l), types.tbool, l), types.ti32);
      return seq(ss, mkBin(T_AMP, mkBin(T_PLUS, c, num(1, types.ti32, l), types.ti32, l), unary(T_MINUS, some, l), types.ti32, l));
    }
    if (n == "choose_expr" && !cxx) {
      at += 2;
      bool c = constInt("the condition of __builtin_choose_expr") != 0;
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
        bool pc = false;
        Type* t = typeName_(&rk, nullptr, nullptr, nullptr, &pc, nullptr, true);
        x = genericType(t, rk, pc);
      }
      expect(T_RPAREN);
      bool open = g[0].ty->kind == Type::Array && g[1].ty->kind == Type::Array && g[0].ty->elem == g[1].ty->elem &&
                  (!g[0].ty->len || !g[1].ty->len);
      return num(g[0] == g[1] || open, types.ti32, l);
    }
  }
  if (s == "__atomic_thread_fence" || s == "__sync_synchronize" || s == "__atomic_signal_fence") {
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
    Expr* e = mk(EK::Call, types.tvoid, l);
    e->builtin = BI_ATOMIC_FENCE;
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
    if (s == "__builtin_popcountg" || s == "__builtin_clzg" || s == "__builtin_ctzg") {
      at++;
      expect(T_LPAREN);
      Expr* a = fold(assignment());
      Expr* defVal = nullptr;
      if (accept(T_COMMA))
        defVal = fold(assignment());
      expect(T_RPAREN);
      if (a->k == EK::Int) {
        u64 v = a->ival;
        u32 bits = a->ty->bits ? a->ty->bits : 32;
        if (bits < 64)
          v &= (1ull << bits) - 1;
        i64 res = 0;
        if (s == "__builtin_popcountg")
          res = __builtin_popcountll(v);
        else if (v == 0)
          res = defVal && defVal->k == EK::Int ? (i64)defVal->ival : (i64)bits;
        else if (s == "__builtin_clzg")
          res = __builtin_clzll(v) - (64 - (i64)bits);
        else
          res = __builtin_ctzll(v);
        return num((u64)res, types.ti32, l);
      }
      u8 bi = s == "__builtin_popcountg" ? BI_POPCOUNT : s == "__builtin_clzg" ? BI_CLZ
                                                                               : BI_CTZ;
      Type* ut = a->ty->bits <= 32 ? types.tu32 : types.tu64;
      Vec<Expr*> av;
      av.push(convert(a, ut, "argument"));
      Expr* ce = mk(EK::Call, ut, l);
      ce->builtin = bi;
      ce->args = A.slice(av);
      return cast(ce, types.ti32);
    }
    if (s == "__builtin_ia32_pause") {
      at++;
      expect(T_LPAREN);
      expect(T_RPAREN);
      return mk(EK::Int, types.tvoid, l);
    }
    if (s == "__builtin_constant_p") {
      at++;
      expect(T_LPAREN);
      unevalDepth++;
      Expr* a = fold(assignment());
      unevalDepth--;
      expect(T_RPAREN);
      return num(a->k == EK::Int || a->k == EK::Float ? 1 : 0, types.ti32, l);
    }
    if (s == "__builtin_fpclassify") {
      at++;
      expect(T_LPAREN);
      Expr* cNan = assignment();
      expect(T_COMMA);
      Expr* cInf = assignment();
      expect(T_COMMA);
      Expr* cNorm = assignment();
      expect(T_COMMA);
      Expr* cSub = assignment();
      expect(T_COMMA);
      Expr* cZero = assignment();
      expect(T_COMMA);
      Expr* x = rv(assignment());
      expect(T_RPAREN);
      (void)cSub;
      Expr* xd = x->ty->plain() == types.tf64 ? x : cast(x, types.tf64);
      Var* xv = newVar(strtab.internf("__fpc_%u", statics++), types.tf64, l);
      Expr* isNan = mkBin(T_NE, nameOf(xv, l), nameOf(xv, l), types.tbool, l);
      Expr* isZero = mkBin(T_EQ, nameOf(xv, l), fnum(0.0, types.tf64, l), types.tbool, l);
      Expr* diff = mkBin(T_MINUS, nameOf(xv, l), nameOf(xv, l), types.tf64, l);
      Expr* isInf = mkBin(T_NE, diff, diff, types.tbool, l);
      auto mkCond = [&](Expr* cond, Expr* th, Expr* el) {
        Stmt* st = mkS(SK::If, l);
        st->ty = types.ti32;
        st->e = cond;
        st->then_ = effect(convert(th, types.ti32, "fpclassify"));
        st->else_ = effect(convert(el, types.ti32, "fpclassify"));
        st->then_->tail = st->else_->tail = true;
        Expr* r = mk(EK::If, types.ti32, l);
        r->st = st;
        return r;
      };
      Vec<Stmt*> ss;
      ss.push(let(xv, xd, l));
      return seq(ss, mkCond(isNan, cNan, mkCond(isZero, cZero, mkCond(isInf, cInf, cNorm))));
    }
    if (s == "__builtin_addressof") {
      at++;
      expect(T_LPAREN);
      Expr* a = assignment();
      expect(T_RPAREN);
      return addrOf(a, ptrTo(a->ty));
    }
    if (s == "__builtin_source_location") {
      at++;
      expect(T_LPAREN);
      expect(T_RPAREN);
      if (unevalDepth) {
        Expr* e = mk(EK::Int, types.ptr(types.tvoid), l);
        e->cPtrConst = true;
        return e;
      }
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
      Expr* r = mk(EK::Addr, types.ptr(types.tvoid), l);
      r->var = g;
      r->cPtrConst = true;
      return r;
    }
    if (!ge && s == "__builtin_trap") {
      at++;
      expect(T_LPAREN);
      expect(T_RPAREN);
      Expr* e = mk(EK::Call, types.tvoid, l);
      e->builtin = BI_UNREACHABLE;
      return e;
    }
    if ((!ge || ge->k != Ent::Func_) && s.size() > 11 && s.substr(0, 11) == "__builtin_c") {
      std::string_view fn = s.substr(10);
      Type* et = types.tf64;
      if (fn.size() > 4 && fn.substr(fn.size() - 4) == "f128")
        et = types.tf64, fn = fn.substr(0, fn.size() - 4);
      else if (fn.size() > 1 && fn.back() == 'f')
        et = types.tf32, fn = fn.substr(0, fn.size() - 1);
      else if (fn.size() > 1 && fn.back() == 'l')
        et = tldouble, fn = fn.substr(0, fn.size() - 1);
      bool isRealRet = fn == "cabs" || fn == "carg";
      bool isCplx1 = fn == "ccos" || fn == "ccosh" || fn == "cexp" || fn == "clog" || fn == "csin" ||
                     fn == "csinh" || fn == "csqrt" || fn == "ctan" || fn == "ctanh" || fn == "cacos" ||
                     fn == "cacosh" || fn == "casin" || fn == "casinh" || fn == "catan" || fn == "catanh" ||
                     fn == "cproj";
      bool isCplx2 = fn == "cpow";
      if (isRealRet || isCplx1 || isCplx2) {
        Type* ct = complexType(et, l);
        Vec<Type*> ps;
        ps.push(ct);
        if (isCplx2)
          ps.push(ct);
        Type* rt = isRealRet ? et : ct;
        Type* ft = types.fn(rt, ps);
        Func* fn_ = A.make<Func>();
        fn_->name = raw;
        fn_->loc = l;
        fn_->pub = true;
        fn_->ty = ft;
        fn_->ret = rt;
        Extern* x = ext(raw);
        x->fn = fn_;
        x->used = true;
        x->useLoc = l;
        at++;
        Expr* e = mk(EK::Name, ft, l);
        e->fn = fn_;
        addFunc(fn_);
        return e;
      }
    }
    if (!ge && (s == "__builtin_vsnprintf" || s == "__builtin_strlen" || s == "__builtin_abort" ||
                s == "__builtin_memcpy" || s == "__builtin_memmove" || s == "__builtin_memset" ||
                s == "__builtin_memcmp" || s == "__builtin_memchr" || s == "__builtin_ceil" ||
                s == "__builtin_ceilf" || s == "__builtin_floor" || s == "__builtin_floorf" ||
                s == "__builtin_frexp" || s == "__builtin_frexpf" || s == "__builtin_frexpl" ||
                s == "__builtin_strcmp" || s == "__builtin_strncmp" || s == "__builtin_strcpy" ||
                s == "__builtin_strchr")) {
      Vec<Type*> ps;
      Type* rt = types.ti32;
      if (s == "__builtin_vsnprintf") {
        ps.push(ptrTo(tchar));
        ps.push(tuintptr());
        ps.push(ptrTo(tchar));
        ps.push(tvalist->kind == Type::Array ? ptrTo(tvalist->elem) : tvalist);
      } else if (s == "__builtin_strlen") {
        ps.push(ptrTo(tchar));
        rt = tuintptr();
      } else if (s == "__builtin_strcmp") {
        ps.push(ptrTo(tchar));
        ps.push(ptrTo(tchar));
      } else if (s == "__builtin_strncmp") {
        ps.push(ptrTo(tchar));
        ps.push(ptrTo(tchar));
        ps.push(tuintptr());
      } else if (s == "__builtin_strcpy") {
        ps.push(ptrTo(tchar));
        ps.push(ptrTo(tchar));
        rt = ptrTo(tchar);
      } else if (s == "__builtin_strchr") {
        ps.push(ptrTo(tchar));
        ps.push(types.ti32);
        rt = ptrTo(tchar);
      } else if (s == "__builtin_memcpy" || s == "__builtin_memmove") {
        ps.push(ptrTo(types.tvoid));
        ps.push(ptrTo(types.tvoid));
        ps.push(tuintptr());
        rt = ptrTo(types.tvoid);
      } else if (s == "__builtin_memset") {
        ps.push(ptrTo(types.tvoid));
        ps.push(types.ti32);
        ps.push(tuintptr());
        rt = ptrTo(types.tvoid);
      } else if (s == "__builtin_memcmp") {
        ps.push(ptrTo(types.tvoid));
        ps.push(ptrTo(types.tvoid));
        ps.push(tuintptr());
      } else if (s == "__builtin_memchr") {
        ps.push(ptrTo(types.tvoid));
        ps.push(types.ti32);
        ps.push(tuintptr());
        rt = ptrTo(types.tvoid);
      } else if (s == "__builtin_ceil" || s == "__builtin_floor") {
        ps.push(types.tf64);
        rt = types.tf64;
      } else if (s == "__builtin_ceilf" || s == "__builtin_floorf") {
        ps.push(types.tf32);
        rt = types.tf32;
      } else if (s == "__builtin_frexp" || s == "__builtin_frexpf" || s == "__builtin_frexpl") {
        rt = s.back() == 'l' ? tldouble : s.back() == 'f' ? types.tf32
                                                          : types.tf64;
        ps.push(rt);
        ps.push(ptrTo(types.ti32));
      } else {
        rt = types.tvoid;
      }
      Type* ft = types.fn(rt, ps);
      Func* fn_ = A.make<Func>();
      fn_->name = raw;
      fn_->loc = l;
      fn_->pub = true;
      fn_->ty = ft;
      fn_->ret = rt;
      Extern* x = ext(raw);
      x->fn = fn_;
      x->used = true;
      x->useLoc = l;
      at++;
      Expr* e = mk(EK::Name, ft, l);
      e->fn = fn_;
      addFunc(fn_);
      return e;
    }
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
    cxxCollectAdl(t.s, argTys, &args, fcands, &fftmpls, false);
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

void CParser::cxxBraceElems(const Expr* arg, Vec<Expr*>& es) {
  TokPos sv = savePos();
  at = (u32)arg->ival;
  unevalDepth++;
  expect(T_LBRACE);
  cxxParseArgList(es, nullptr, nullptr, T_RBRACE);
  unevalDepth--;
  restorePos(sv);
}

// the conversion of {..} to a parameter [over.ics.list]
i32 CParser::cxxRankList(Expr* arg, const CxxParam& p) {
  if (p.isRef && !p.isConst && !p.isRvalRef)
    return -1;
  Type* to = p.ty->plain();
  Vec<Expr*> es;
  cxxBraceElems(arg, es);
  auto rank = [&](Expr* e, Type* t) {
    CxxParam q;
    q.ty = t;
    return cxxRankArg(e, isLval(e), (bool)e->cConst, q);
  };
  auto all = [&](Type* t) {
    for (Expr* e : es)
      if (rank(e, t) < 0)
        return -1;
    return 1;
  };
  if (to->kind == Type::Array)
    return to->len && es.n > to->len ? -1 : all(to->elem->plain());
  if (to->kind != Type::Struct || findMemberPtr(to))
    return es.n > 1 ? -1 : es.n ? rank(es[0], to)
                                : 0;
  needComplete(to, arg->loc);
  CStruct* cs = (CStruct*)to->sd;
  if (isInitList(cs))
    return all(cs->tmplArgs[0].ty->plain());
  i32 user = p.isRef && !p.isRvalRef ? 6 : 5;
  if (es.n == 1 && es[0]->ty->plain()->kind == Type::Struct && rank(es[0], to) >= 0)
    return user;
  if (!cs->hasUserCtor) {
    // the elements in their order, braces may be omitted
    u32 i = 0;
    auto fits = [&](auto& self, Type* t, bool top) -> bool {
      if (i == es.n)
        return true;
      CStruct* c = t->kind == Type::Struct && !findMemberPtr(t) ? (CStruct*)t->sd : nullptr;
      if (!top && rank(es[i], t) >= 0)
        return ++i;
      if (!top && isBraces(es[i]))
        return false;
      if (t->kind == Type::Array) {
        for (u64 k = 0; k < t->len && i < es.n; k++)
          if (!self(self, t->elem->plain(), false))
            return false;
        return true;
      }
      if (!c || c->hasUserCtor || c->hasVptr)
        return false;
      bool any = false;
      for (const Member_& mb : c->members)
        if (takesInit(mb) && !(c->isUnion && any)) {
          any = true;
          if (!self(self, mb.ty->plain(), false))
            return false;
        }
      return true;
    };
    return fits(fits, to, true) && i == es.n ? user : -1;
  }
  if (!es.n && cs->defCtor)
    return user;
  Vec<bool> lv, cnst;
  for (Expr* e : es) {
    lv.push(isLval(e));
    cnst.push((bool)e->cConst);
  }
  for (const CxxFunc* c : cs->ctors)
    if (c->params.n && (c->params.n == 1 || c->params[1].defStart) && c->params[0].ty->plain()->kind == Type::Struct &&
        isInitList((CStruct*)c->params[0].ty->plain()->sd) && rank(arg, c->params[0].ty) >= 0)
      return user;
  Vec<CxxTmplArg> none;
  return cxxResolveCall(cs->ctors, cs->ctorTmpls, none, false, es, lv, cnst, arg->loc, S(cs->name), true) ? user : -1;
}

i32 CParser::cxxRankArg(Expr* arg, bool argLval, bool argConst, const CxxParam& p, CStruct* skipConvCtorFor) {
  if (isBraces(arg))
    return cxxRankList(arg, p);
  if (arg->k == EK::Name && arg->ty->kind == Type::Void) {
    if (Ent* ts = getExprTmplSet(arg)) {
      if (cxxResolveTmplFnPtr(ts, p.ty, arg->loc))
        return 0;
      return -1;
    }
  }
  Type* from = arg->ty->plain();
  Type* to = p.ty->plain();
  if (from != to && memberPtrs.n) {
    const MemberPtrInfo *mf = findMemberPtr(from), *mt = findMemberPtr(to);
    if (mt && p.isRef && !p.isConst && !p.isRvalRef)
      return -1;
    if (mt)
      return mf ? (isBaseOf(mf->cls, mt->cls) && mf->elem == mt->elem ? 3 : -1) : isNullConst(arg) ? 3
                                                                                                   : -1;
    if (mf && to->kind != Type::Struct)
      return to->kind == Type::Bool ? 4 : -1;
  }
  bool decayed = false;
  if (from->kind == Type::Array && !(p.isRef && to->kind == Type::Array)) {
    from = types.ptr(from->elem);
    decayed = true;
  }
  if (p.isRef) {
    if (p.isRvalRef) {
      if (argLval)
        return -1;
      if (from == to)
        return 0;
      if (from->kind == Type::Struct && to->kind == Type::Struct && isBaseOf((CStruct*)to->sd, (CStruct*)from->sd))
        return 4;
      if (isScalar(from) && isScalar(to) && !(from->isFloat() && isPtr(to)) && !(isPtr(from) && to->isFloat())) {
        if (isPtr(to) && !isPtr(from) && !isNullConst(arg))
          return -1;
        if (isPtr(from) && !isPtr(to) && to->kind != Type::Bool)
          return -1;
        return 4;
      }
      return -1;
    }
    if (from == to) {
      if (!p.isConst) {
        if ((!argLval && !(arg->k == EK::Name && arg->fn)) || argConst)
          return -1;
        if (from->kind == Type::Int && p.rank != arg->cRank)
          return 2;
        return 0;
      }
      if (from->kind == Type::Int && p.rank != arg->cRank)
        return 3;
      return (argLval || (arg->k == EK::Name && arg->fn)) ? 0 : 1;
    }
    if (from->kind == Type::Struct && to->kind == Type::Struct) {
      i32 bd = baseDepth((CStruct*)from->sd, (CStruct*)to->sd);
      if (bd > 0) {
        if (!p.isConst && (!argLval || argConst))
          return -1;
        return 4 + bd * 2 + ((argLval && !argConst && !p.isConst) ? 0 : 1);
      }
    }
    if (!p.isConst)
      return -1;
    // const T& can bind to temporary via standard or user-defined conversion
    if (isScalar(from) && isScalar(to) && !(from->isFloat() && isPtr(to)) && !(isPtr(from) && to->isFloat())) {
      if (isPtr(to) && !isPtr(from) && !isNullConst(arg))
        return -1;
      if (isPtr(from) && !isPtr(to) && to->kind != Type::Bool)
        return -1;
      return 4;
    }
    if (from->kind == Type::Struct && to->kind == Type::Struct) {
      i32 bd = baseDepth((CStruct*)from->sd, (CStruct*)to->sd);
      if (bd > 0)
        return 4 + bd * 2;
    }
    if (from->kind == Type::Struct && cxxHasConvOp((CStruct*)from->sd, to, false))
      return 4;
    if (to->kind == Type::Struct && (CStruct*)to->sd != skipConvCtorFor &&
        cxxHasConvCtor((CStruct*)to->sd, arg, argLval, argConst, false))
      return 4;
    return -1;
  }
  if (from->kind == Type::Int && to->kind == Type::Int && p.enumScope) {
    Sym argEnum = getExprEnum(arg);
    if (!argEnum && arg->k == EK::Int && arg->sym)
      argEnum = arg->sym;
    else if (!argEnum && arg->k == EK::Name && arg->sym) {
      if (Ent* ve = cxxLookupName(arg->sym); ve && ve->enumScope)
        argEnum = ve->enumScope->name;
    }
    if (p.enumScope->isScopedEnum ? (p.enumScope->name != argEnum) : (argEnum && p.enumScope->name != argEnum))
      return -1;
  }
  if (from == to) {
    if (from->kind == Type::Ptr) {
      if (p.rank == 6)
        return arg->cRank == 6 ? 0 : -1;
      if (arg->cRank == 6)
        return 3;
      bool fromPtrConst = decayed ? argConst : arg->cPtrConst;
      if (fromPtrConst && !p.ptrConst)
        return -1;
      if (from->elem->vol && !to->elem->vol)
        return -1;
      i32 qual = ((!fromPtrConst && p.ptrConst) || (!from->elem->vol && to->elem->vol)) ? 1 : 0;
      return (decayed ? 1 : 0) + qual;
    }
    if (from->kind == Type::Int && p.rank != arg->cRank)
      return (arg->cRank == 0 && p.rank == 1 && from->bits == 64 && types.ptrBytes == 8) ? 1 : 3;
    return decayed ? 1 : 0;
  }
  if (isPtr(to) && isNullConst(arg))
    return 3;
  if (from->kind == Type::Ptr && to->kind == Type::Ptr) {
    if (p.rank == 6)
      return arg->cRank == 6 ? 0 : -1;
    if (arg->cRank == 6)
      return 3;
    Type *fe = from->elem->plain(), *te = to->elem->plain();
    bool fromConst = arg->cPtrConst;
    if (fromConst && !p.ptrConst)
      return -1;
    if (from->elem->vol && !to->elem->vol)
      return -1;
    if (fe == te)
      return ((!fromConst && p.ptrConst) || (!from->elem->vol && to->elem->vol)) ? 1 : 0;
    if (te->kind == Type::Void)
      return 3;
    if (fe->kind == Type::Struct && te->kind == Type::Struct) {
      i32 bd = baseDepth((CStruct*)fe->sd, (CStruct*)te->sd);
      if (bd > 0)
        return 4 + bd * 2;
    }
    return -1;
  }
  if (isPtr(from) && to->kind == Type::Bool)
    return 3;
  if (from->kind == Type::Struct && to->kind == Type::Struct) {
    i32 bd = baseDepth((CStruct*)from->sd, (CStruct*)to->sd);
    if (bd > 0)
      return 4 + bd * 2;
  }
  if (from->kind == Type::Struct && cxxHasConvOp((CStruct*)from->sd, to, false))
    return 4;
  if (to->kind == Type::Struct && cxxHasConvCtor((CStruct*)to->sd, arg, argLval, argConst, false))
    return 4;
  if (from->kind == Type::Struct || to->kind == Type::Struct || from->kind == Type::Void || to->kind == Type::Void)
    return -1;
  if (isPtr(from) || isPtr(to))
    return -1;
  // Numeric promotions vs standard conversions
  if ((from->kind == Type::Bool || (from->isInt() && from->bits < 32)) && to == types.ti32)
    return 2;
  if (from == types.tf32 && to == types.tf64)
    return 2;
  if (isScalar(from) && isScalar(to))
    return 3;
  return -1;
}

CxxFunc* CParser::tryInstConvOp(CxxFuncTmpl* ft, Type* to, const Loc& l) {
  Vec<CxxTmplArg> targs;
  CxxTmplArg ta;
  ta.isType = true;
  ta.ty = to;
  targs.push(ta);
  jmp_buf jb;
  jmp_buf* prevJmp = cSfinaeJmp;
  TokPos savedP = savePos();
  CxxScope* savedNs = curNs;
  CStruct* savedCls = curClass;
  u32 savedDepth = depth;
  u32 savedParseDepth = parseDepth;
  u32 savedBlockUsedNs = blockUsedNs.n;
  u32 instMark = sfinaeInsts.n;
  u32 savedUndo = undo.n;
  u32 savedUneval = unevalDepth;
  cSfinaeJmp = &jb;
  CxxFunc* volatile inst = nullptr;
  if (setjmp(jb) == 0) {
    for (u32 pi = 1; pi < ft->params.n; pi++) {
      if (!ft->params[pi].defStart) {
        cSfinaeJmp = prevJmp;
        unevalDepth = savedUneval;
        parseDepth = savedParseDepth;
        sfinaeInsts.resize(instMark);
        return nullptr;
      }
      targs.push(cxxEvalTmplDefault(ft->params[pi], ft->params, targs, ft->scope));
    }
    if (targs.n == ft->params.n)
      inst = instantiateFuncTmpl(ft, targs, l);
  } else {
    rollbackSfinaeInsts(instMark);
    depth = savedDepth;
    blockUsedNs.resize(savedBlockUsedNs);
    leave(savedUndo);
    curNs = savedNs;
    curClass = savedCls;
    restorePos(savedP);
    inst = nullptr;
  }
  cSfinaeJmp = prevJmp;
  unevalDepth = savedUneval;
  parseDepth = savedParseDepth;
  if (inst)
    sfinaeInsts.resize(instMark);
  return inst;
}

Expr* CParser::cxxBindRef(Expr* arg, Type* targetTy, bool isConstRef, Vec<Stmt*>& pre, const Loc& l, bool isRvalRef,
                          bool extendLife) {
  targetTy = targetTy->plain();
  Type* from = arg->ty->plain();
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
  if (isRvalRef && arg->cXval) {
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
       (from == targetTy && !isRvalRef && !isConstRef)))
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
        if (isRvalRef)
          cError(l, "cannot bind rvalue reference to lvalue");
        if (!isConstRef && arg->cConst)
          cError(l, "cannot bind non-const reference to const object");
        return cxxToBase(addrOf(arg, types.ptr(from)), (CStruct*)targetTy->sd, l);
      }
    }
  }
  if (!isConstRef && !isRvalRef)
    cError(l, "cannot bind non-const reference to rvalue");
  if (extendLife && from->kind == Type::Struct && targetTy->kind == Type::Struct && from != targetTy) {
    if (isBaseOf((CStruct*)targetTy->sd, (CStruct*)from->sd)) {
      Expr* dp = cxxBindRef(arg, from, isConstRef, pre, l, isRvalRef, true);
      return cxxToBase(dp, (CStruct*)targetTy->sd, l);
    }
  }
  Expr* val = from == targetTy && from->kind == Type::Array ? arg : convert(arg, targetTy, "reference binding");
  if (!extendLife && targetTy->kind == Type::Struct && ((CStruct*)targetTy->sd)->dtorFn) {
    cxxEnsureFuncDefined(((CStruct*)targetTy->sd)->dtorFn);
    return addrOf(val, types.ptr(targetTy));
  }
  if (extendLife)
    return addrOf(nameOf(cxxKeepTemp(val, pre, l), l), types.ptr(targetTy));
  Var* tmp = newVar(strtab.internf("__reftmp_%u", statics++), targetTy, l);
  tmp->mem = true;
  pre.push(let(tmp, val, l));
  return addrOf(nameOf(tmp, l), types.ptr(targetTy));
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
    t = ie->ty->plain();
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
  u32 mark = enter();
  if (cf) {
    fnBaseDepth = depth;  // no names of the caller
    curClass = cf->owner ? cf->owner : cf->friendClass;
    if (cf->scope)
      curNs = cf->scope;
    if (cf->owner && cf->owner->tmplBindings.n)
      for (const auto& b : cf->owner->tmplBindings)
        cxxBindTmplArg(b.first, b.second, cf->owner->loc);
    if (cf->tmplBindings.n)
      for (const auto& b : cf->tmplBindings)
        cxxBindTmplArg(b.first, b.second, cf->loc);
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

Expr* CParser::cxxCallFunc(CxxFunc* cf, Expr* thisPtr, const Vec<Expr*>& rawArgs, const Loc& l, bool nonVirtual, Expr* vtt) {
  if (cf->isDeleted)
    cError(l, "use of deleted function '%s'", S(cf->name));
  cxxDefineUsed(cf);
  if (!cf->retRef && !cf->isVirtual && cf->defined && cf->fn && cf->fn->body &&
      cf->fn->body->k == SK::Block && cf->fn->body->body.n >= 1 && cf->fn->body->body[0]->k == SK::Return &&
      cf->fn->body->body[0]->e &&
      (!rawArgs.n || std::string_view(S(cf->name)) == "__is_complete_or_unbounded")) {
    Expr* re = fold(cf->fn->body->body[0]->e);
    if (re->k == EK::Int) {
      Expr* r = num(re->ival, cf->retTy->plain(), l);
      r->cRank = cf->retRank;
      // the object's expression still has its effects
      Expr* o = thisPtr;
      while (o && o->k == EK::Cast)
        o = o->a;
      if (!o || !(o->k == EK::Call || (o->k == EK::AddrOf && !isLval(o->a) && cxxNeedsMemberDtor(o->a->ty->plain()))))
        return r;
      Vec<Stmt*> ss;
      ss.push(effect(thisPtr));
      return seq(ss, r);
    }
  }
  Vec<Stmt*> pre;
  Vec<Expr*> av;
  Vec<Type*> ts;
  Expr* recvPtr = nullptr;
  if (cf->owner && cf->member != MK_STATIC) {
    Type* wantPtr = types.ptr(cf->owner->ty);
    Expr* tp = thisPtr;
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
  // the address of a copy for the call
  auto copied = [&](Expr* a, CStruct* pcs) {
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
    ts.push(types.ptr(pcs->ty));
    return addrOf(nameOf(atmp, l), types.ptr(pcs->ty));
  };
  u32 np = cf->params.n;
  u32 totalArgs = rawArgs.n < np ? np : rawArgs.n;
  for (u32 i = 0; i < totalArgs; i++) {
    Expr* a = i < rawArgs.n ? rawArgs[i] : cxxEvalDefaultArg(cf->params[i], cf, l);
    if (i < np) {
      const CxxParam& p = cf->params[i];
      if (isBraces(a)) {
        TokPos sv = savePos();
        at = (u32)a->ival;
        a = cxxBracedExpr(p.ty, a->loc);
        restorePos(sv);
      }
      if (a->k == EK::Name && a->ty->kind == Type::Void) {
        if (Ent* ts = getExprTmplSet(a)) {
          if (CxxFunc* rf = cxxResolveTmplFnPtr(ts, p.ty, a->loc)) {
            addFunc(rf->fn);
            if (rf->fn->pub) {
              Extern* g = ext(rf->fn->name);
              if (!g->used)
                g->useLoc = a->loc;
              g->used = true;
            }
            Expr* fe = mk(EK::Name, rf->fn->ty, a->loc);
            fe->fn = rf->fn;
            a = fe;
          }
        }
      }
      if (p.isRef) {
        a = cxxBindRef(a, p.ty, p.isConst, pre, l, p.isRvalRef);
        ts.push(types.ptr(p.ty->plain()));
      } else if (cxxIsNonTrivialByVal(p.ty)) {
        a = copied(a, (CStruct*)p.ty->plain()->sd);
      } else {
        a = convert(a, p.ty, "argument");
        ts.push(p.ty->plain());
      }
    } else if (cxxIsNonTrivialByVal(a->ty)) {
      a = copied(a, (CStruct*)a->ty->plain()->sd);
    } else {
      a = promote(a);
      if (a->ty->plain() == types.tf32)
        a = cast(a, types.tf64);
      ts.push(a->ty->plain());
    }
    av.push(a);
  }
  Type* astRet = cf->retRef ? types.ptr(cf->retTy->plain()) : cf->retTy->plain();
  Func* target = vtt ? cxxPartFn(cf) : cf->fn;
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
  // Constant-evaluate constexpr function calls at compile time
  if (cf->isConstexpr && cf->fn && cf->fn->body && !pre.n && !cf->retRef &&
      (astRet->isInt() || astRet->kind == Type::Bool)) {
    i64 cval = 0;
    if (cxxEvalConstFunc(cf->fn, av, cval))
      return num((u64)cval, astRet, l);
  }
  Expr* e = mk(EK::Call, astRet, l);
  if (cf->isVirtual && !nonVirtual && recvPtr) {
    e->a = cxxVirtualFn(recvPtr, cf->vslot, types.fn(astRet, ts), l);
  } else if (cf->isVariadic) {
    varArgs(av, ts, np + (cf->owner && cf->member != MK_STATIC ? 1u : 0u), l);
    Type* callFnTy = types.fn(astRet, ts);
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
  Expr* res = cf->retRef ? deref(e, l) : e;
  if (cf->retRank)
    res->cRank = cf->retRank;
  if (cf->retPtrConst)
    res->cPtrConst = true;
  if (cf->retEnumScope)
    setExprEnum(res, cf->retEnumScope->name);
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
      if (cf->retRank)
        d->cRank = cf->retRank;
      if (cf->retEnumScope)
        setExprEnum(d, cf->retEnumScope->name);
      return d;
    }
    Expr* sr = seq(pre, res);
    if (cf->retEnumScope)
      setExprEnum(sr, cf->retEnumScope->name);
    return sr;
  }
  return res;
}

void CParser::cxxCollectFreeOps(Sym opSym, Type* t1, Type* t2, Vec<CxxFunc*>& out,
                                Vec<CxxFuncTmpl*>* outTmpls) const {
  Vec<CStruct*> assocClasses;
  auto collectAssoc = [&](auto& self, Type* t) -> void {
    if (!t)
      return;
    t = t->plain();
    while (t->kind == Type::Ptr || t->kind == Type::Array)
      t = t->elem->plain();
    if (t->kind != Type::Struct)
      return;
    CStruct* cs = (CStruct*)t->sd;
    for (CStruct* ex : assocClasses)
      if (ex == cs)
        return;
    assocClasses.push(cs);
    if (cs->scope && cs->scope->parent && cs->scope->parent->isClass && cs->scope->parent->cls)
      self(self, cs->scope->parent->cls->ty);
    for (const auto& b : cs->cxxBases)
      if (b.base)
        self(self, b.base->ty);
    for (const CxxTmplArg& ta : cs->tmplArgs) {
      if (ta.isPack && ta.packElems) {
        for (const CxxTmplArg& pe : *ta.packElems)
          if (pe.isType && pe.ty)
            self(self, pe.ty);
      } else if (ta.isType && ta.ty) {
        self(self, ta.ty);
      }
    }
  };
  collectAssoc(collectAssoc, t1);
  collectAssoc(collectAssoc, t2);
  auto addFromScope = [&](CxxScope* sc) {
    if (!sc)
      return;
    Ent* e = cxxLookupInScope(sc, opSym, false);
    if (e && e->k == Ent::Overload) {
      if (e->overloads)
        for (CxxFunc* cf : *e->overloads) {
          bool dup = false;
          for (CxxFunc* ex : out)
            if (ex == cf)
              dup = true;
          if (!dup)
            out.push(cf);
        }
      if (outTmpls && e->ftmpls)
        for (CxxFuncTmpl* ft : *e->ftmpls) {
          if (ft->friendClass) {
            bool assoc = false;
            for (CStruct* ac : assocClasses)
              if (ac == ft->friendClass || (ac->tmpl && ac->tmpl == ft->friendClass->tmpl)) {
                assoc = true;
                break;
              }
            if (!assoc)
              continue;
          }
          bool dup = false;
          for (CxxFuncTmpl* ex : *outTmpls)
            if (ex == ft)
              dup = true;
          if (!dup)
            outTmpls->push(ft);
        }
    }
  };
  for (CxxScope* sc = curNs; sc; sc = sc->parent)
    addFromScope(sc);
  for (u32 i = blockUsedNs.n; i-- > 0;)
    addFromScope(blockUsedNs[i].second);
  // ADL: associated namespaces of operand types (classes, bases, template args, enums)
  Vec<Type*> opTys;
  if (t1)
    opTys.push(t1);
  if (t2)
    opTys.push(t2);
  cxxCollectAdl(opSym, opTys, nullptr, out, outTmpls, false);
}

void CParser::cxxCollectAdl(Sym name, const Vec<Type*>& argTypes, const Vec<Expr*>* argExprs, Vec<CxxFunc*>& cands,
                            Vec<CxxFuncTmpl*>* tmpls, bool skipClassScopes) const {
  Vec<CStruct*> visited;
  auto collectType = [&](auto& self, Type* aty) -> void {
    if (!aty)
      return;
    aty = aty->plain();
    while (aty->kind == Type::Ptr || aty->kind == Type::Array)
      aty = aty->elem->plain();
    if (aty->kind == Type::Fn) {
      self(self, aty->elem);
      for (Type* pt : aty->params)
        self(self, pt);
      return;
    }
    if (aty->kind == Type::Struct) {
      CStruct* cls = (CStruct*)aty->sd;
      if (!cls)
        return;
      for (CStruct* v : visited)
        if (v == cls)
          return;
      visited.push(cls);
      if (cls->scope && cls->scope->parent && cls->scope->parent->isClass && cls->scope->parent->cls)
        self(self, cls->scope->parent->cls->ty);
      for (const CStruct::BaseSub& bs : cls->cxxBases)
        if (bs.base)
          self(self, bs.base->ty);
      for (const CxxTmplArg& ta : cls->tmplArgs) {
        if (ta.isPack && ta.packElems) {
          for (const CxxTmplArg& pe : *ta.packElems)
            if (pe.isType && pe.ty)
              self(self, pe.ty);
        } else if (ta.isType && ta.ty) {
          self(self, ta.ty);
        }
      }
    }
  };
  for (Type* aty : argTypes)
    collectType(collectType, aty);
  auto addFromScope = [&](CxxScope* sc) {
    if (!sc)
      return;
    Ent* ae = cxxLookupInScope(sc, name, false);
    if (!ae || ae->k != Ent::Overload)
      return;
    if (ae->overloads)
      for (CxxFunc* f : *ae->overloads) {
        bool dup = false;
        for (CxxFunc* ex : cands)
          if (ex == f)
            dup = true;
        if (!dup)
          cands.push(f);
      }
    if (tmpls && ae->ftmpls)
      for (CxxFuncTmpl* ft : *ae->ftmpls) {
        if (ft->friendClass) {
          bool assoc = false;
          for (CStruct* ac : visited)
            if (ac == ft->friendClass || (ac->tmpl && ac->tmpl == ft->friendClass->tmpl)) {
              assoc = true;
              break;
            }
          if (!assoc)
            continue;
        }
        bool dup = false;
        for (CxxFuncTmpl* ex : *tmpls)
          if (ex == ft)
            dup = true;
        if (!dup)
          tmpls->push(ft);
      }
  };
  for (CStruct* cls : visited)
    for (CxxScope* ns = cls->scope ? cls->scope->parent : nullptr; ns; ns = ns->parent)
      if (!skipClassScopes || !ns->isClass)
        addFromScope(ns);
  if (argExprs) {
    for (Expr* a : *argExprs) {
      Type* aty = a->ty->plain();
      if (aty->kind == Type::Ptr)
        aty = aty->elem->plain();
      if (aty->kind == Type::Int) {
        Sym es = getExprEnum(a);
        if (!es && a->k == EK::Int && a->sym)
          es = a->sym;
        if (es) {
          CxxScope* esc = nullptr;
          if (Ent* te = cxxLookupTag(es); te && te->enumScope)
            esc = te->enumScope;
          else
            esc = cxxLookupScope(es);
          if (esc)
            for (CxxScope* ns = esc->parent; ns; ns = ns->parent)
              if (!skipClassScopes || !ns->isClass)
                addFromScope(ns);
        }
      }
    }
  }
}

Expr* CParser::cxxNewExpr(const Loc& l) {
  if (k() == C_DCOLON)
    at++;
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
  if (k() == T_LPAREN && isType(1)) {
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
  // an exception of a constructor destroys the n elements there are, last
  // first, and frees the memory at p
  auto undoNew = [&](Vec<Stmt*>& ss, Var* p, Var* elems, Var* n, Type* t) {
    CStruct* cs = (CStruct*)t->sd;
    Vec<Stmt*> undo, parts;
    if (n && cs->dtorFn) {
      Vec<Stmt*> one, all;
      one.push(store(nameOf(n, l), mkBin(T_MINUS, nameOf(n, l), num(1, tuintptr(), l), tuintptr(), l)));
      one.push(cxxDestruct(cs, addrOf(index(nameOf(elems, l), nameOf(n, l), l), types.ptr(t)), l, false));
      all.push(mkS(SK::Block, l));
      all[0]->body = A.slice(one);
      Stmt* loop = mkS(SK::While, l);
      loop->e = mkBin(T_GT, nameOf(n, l), num(0, tuintptr(), l), types.tbool, l);
      loop->then_ = all[0];
      undo.push(loop);
    }
    if (!placeArgs.n)
      undo.push(cxxFreeCall(nameOf(p, l), n != nullptr, l));
    if (!undo.n)
      return (Var*)nullptr;
    parts.push(mkS(SK::Block, l));
    parts[0]->body = A.slice(undo);
    Var* going = cxxUndoParts(parts, SK::If, l, ss);
    if (going)
      ss.push(store(nameOf(going, l), num(1, tuintptr(), l)));
    return going;
  };
  // Array new[n]
  if (accept(T_LBRACK)) {
    Expr* countExpr = k() == T_RBRACK ? nullptr : cast(rv(expr()), tuintptr());
    expect(T_RBRACK);
    if (k() == T_LBRACK)
      elemTy = suffix(elemTy, nullptr, false);
    needComplete(elemTy, l);
    u64 inner = 1;
    Type* one = elemTy->plain();
    for (; one->kind == Type::Array; one = one->elem->plain())
      inner *= one->len;
    bool value = false;
    Vec<Stmt*> ss, init;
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
        list = initializer(listTy, l, &init);
    }
    u64 given = list ? listTy->len : 0;
    if (!countExpr && !list)
      cError(l, "the array of 'new' has no length");
    if (countExpr && countExpr->k == EK::Int && countExpr->ival < given)
      cError(l, "too many initializers");
    Var* nv = newVar(strtab.internf("__new_n_%u", statics++), tuintptr(), l);
    ss.push(let(nv, countExpr ? countExpr : num(given, tuintptr(), l), l));
    if (given && countExpr && countExpr->k != EK::Int) {
      Stmt* few = mkS(SK::If, l);
      few->e = mkBin(T_LT, nameOf(nv, l), num(given, tuintptr(), l), types.tbool, l);
      Vec<Expr*> none;
      few->then_ = exprStmt(cxxCallDirectFn(cxxEhFn("__cxa_throw_bad_array_new_length", types.tvoid, {}, l), none, l));
      ss.push(few);
    }
    if (inner != 1)
      ss.push(store(nameOf(nv, l), mkBin(T_STAR, nameOf(nv, l), num(inner, tuintptr(), l), tuintptr(), l)));
    // (ABI 2.7: the number of elements right before the first)
    u64 hdrSz = cxxNeedsMemberDtor(one) && !placeArgs.n ? alignUp(types.ptrBytes, one->align()) : 0;
    Expr* bytes = mkBin(T_STAR, nameOf(nv, l), num(one->size(), tuintptr(), l), tuintptr(), l);
    if (hdrSz)
      bytes = mkBin(T_PLUS, bytes, num(hdrSz, tuintptr(), l), tuintptr(), l);
    Type *pu8 = types.ptr(types.tu8), *pone = types.ptr(one);
    Expr* raw = placeArgs.n ? retype(rv(placeArgs[0]), types.ptr(types.tvoid)) : cxxAllocCall(bytes, true, l);
    Var* rawV = newVar(strtab.internf("__new_raw_%u", statics++), pu8, l);
    ss.push(let(rawV, retype(raw, pu8), l));
    Var* ptrV = newVar(strtab.internf("__new_p_%u", statics++), pone, l);
    ss.push(let(ptrV, cxxPtrAdjust(nameOf(rawV, l), pone, (i64)hdrSz, l), l));
    if (hdrSz)
      ss.push(store(deref(cxxPtrAdjust(nameOf(ptrV, l), types.ptr(tuintptr()), -(i64)types.ptrBytes, l), l), nameOf(nv, l)));
    if (value || cxxNeedsMemberCtor(one)) {
      Var* iv = newVar(strtab.internf("__new_i_%u", statics++), tuintptr(), l);
      ss.push(let(iv, num(0, tuintptr(), l), l));
      Var* going = cxxByCtor(one) ? undoNew(ss, rawV, ptrV, iv, one) : nullptr;
      for (Stmt* s : init)
        ss.push(s);
      if (list) {
        cxxInitAs(deref(retype(nameOf(ptrV, l), types.ptr(listTy)), l), list, l, ss);
        ss.push(store(nameOf(iv, l), num(given * inner, tuintptr(), l)));
      }
      Vec<Stmt*> lb;
      Expr* elem = index(nameOf(ptrV, l), nameOf(iv, l), l);
      if (value && one->kind == Type::Struct)
        cxxValueInit((CStruct*)one->sd, addrOf(elem, pone), l, lb);
      else if (value)
        lb.push(store(elem, zero(one, l)));
      cxxConstructMember(one, elem, lb, l);
      lb.push(store(nameOf(iv, l), mkBin(T_PLUS, nameOf(iv, l), num(1, tuintptr(), l), tuintptr(), l)));
      Stmt* loop = mkS(SK::While, l);
      loop->e = mkBin(T_LT, nameOf(iv, l), nameOf(nv, l), types.tbool, l);
      loop->then_ = mkS(SK::Block, l);
      loop->then_->body = A.slice(lb);
      ss.push(loop);
      if (going)
        ss.push(store(nameOf(going, l), num(0, tuintptr(), l)));
    }
    return seq(ss, retype(nameOf(ptrV, l), types.ptr(elemTy)));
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
  Vec<Stmt*> ss;
  Expr* raw = placeArgs.n ? retype(rv(placeArgs[0]), types.ptr(types.tvoid))
                          : cxxAllocCall(num(elemTy->size(), tuintptr(), l), false, l);
  Var* ptrV = newVar(strtab.internf("__new_p_%u", statics++), types.ptr(elemTy), l);
  ss.push(let(ptrV, retype(raw, types.ptr(elemTy)), l));
  if (elemTy->plain()->kind == Type::Struct) {
    CStruct* cs = (CStruct*)elemTy->plain()->sd;
    Var* going = cxxByCtor(elemTy) ? undoNew(ss, ptrV, nullptr, nullptr, elemTy->plain()) : nullptr;
    if (directAggBrace) {
      Expr* init = initializer(elemTy, l, &ss);
      cxxInitAs(deref(nameOf(ptrV, l), l), init, l, ss);
    } else {
      if (hasParens && !initArgs.n)
        cxxValueInit(cs, nameOf(ptrV, l), l, ss);
      cxxConstruct(cs, nameOf(ptrV, l), initArgs, l, ss, false, fromBraced);
    }
    if (going)
      ss.push(store(nameOf(going, l), num(0, tuintptr(), l)));
  } else if (hasParens) {
    Expr* iv = initArgs.n ? convert(initArgs[0], elemTy, "new initializer") : zero(elemTy, l);
    ss.push(store(deref(nameOf(ptrV, l), l), iv));
  }
  return seq(ss, nameOf(ptrV, l));
}

Expr* CParser::cxxDeleteExpr(const Loc& l) {
  if (k() == C_DCOLON)
    at++;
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
    if (p->ty->plain()->kind == Type::Struct && cxxHasConvOp((CStruct*)p->ty->plain()->sd, types.ptr(types.tvoid), false))
      p = convert(p, types.ptr(types.tvoid), "delete");
    else
      cError(l, "delete operand must be a pointer");
  }
  Type* elemTy = p->ty->plain()->elem->plain();
  while (elemTy->kind == Type::Array)
    elemTy = elemTy->elem->plain();
  if (elemTy->kind == Type::Struct && complete(elemTy))
    needComplete(elemTy, l);
  Vec<Stmt*> ss;
  Var* pv = newVar(strtab.internf("__del_p_%u", statics++), types.ptr(elemTy), l);
  ss.push(let(pv, retype(p, pv->ty), l));
  Vec<Stmt*> body;
  CStruct* cs = cxxNeedsMemberDtor(elemTy) ? (CStruct*)elemTy->sd : nullptr;
  if (isArray && cs) {
    Var* nv = newVar(strtab.internf("__del_n_%u", statics++), tuintptr(), l);
    body.push(let(nv, deref(cxxPtrAdjust(nameOf(pv, l), types.ptr(tuintptr()), -(i64)types.ptrBytes, l), l), l));
    Vec<Stmt*> lb;
    lb.push(store(nameOf(nv, l), mkBin(T_MINUS, nameOf(nv, l), num(1, tuintptr(), l), tuintptr(), l)));
    lb.push(cxxDestruct(cs, addrOf(index(nameOf(pv, l), nameOf(nv, l), l), types.ptr(elemTy)), l, false));
    Stmt* loop = mkS(SK::While, l);
    loop->e = mkBin(T_GT, nameOf(nv, l), num(0, tuintptr(), l), types.tbool, l);
    loop->then_ = mkS(SK::Block, l);
    loop->then_->body = A.slice(lb);
    body.push(loop);
    body.push(cxxFreeCall(cxxPtrAdjust(nameOf(pv, l), types.ptr(types.tu8), -(i64)alignUp(types.ptrBytes, elemTy->align()), l), true, l));
  } else if (!isArray && cs && cs->dtorFn->isVirtual) {
    // the deleting destructor of the object's class
    Vec<Expr*> args;
    args.push(nameOf(pv, l));
    Expr* e = mk(EK::Call, types.tvoid, l);
    e->a = cxxVirtualFn(nameOf(pv, l), cs->dtorFn->vslot + 1, cs->dtorFn->fn->ty, l);
    e->args = A.slice(args);
    body.push(exprStmt(e));
  } else {
    if (cs)
      body.push(cxxDestruct(cs, nameOf(pv, l), l, false));
    body.push(cxxFreeCall(nameOf(pv, l), isArray, l));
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
Expr* CParser::cxxRefCast(u8 kind, Expr* e, Type* t, bool isConst, bool isRvalRef, CxxScope* esc, const Loc& l) {
  Type* tp = t->plain();
  Type* fp = e->ty->plain();
  Expr* p = nullptr;
  bool related = (!kind || kind == K_static_cast) && tp->kind == Type::Struct && fp->kind == Type::Struct &&
                 (isBaseOf((CStruct*)tp->sd, (CStruct*)fp->sd) || isBaseOf((CStruct*)fp->sd, (CStruct*)tp->sd));
  Vec<Stmt*> pre;
  if (kind == K_dynamic_cast && tp->kind == Type::Struct && fp->kind == Type::Struct) {
    cxxEnableEh();
    Expr* basePtr = (e->cXval && e->k == EK::Deref) ? e->a : addrOf(e, types.ptr(fp));
    if (isBaseOf((CStruct*)tp->sd, (CStruct*)fp->sd)) {
      p = cxxToBase(basePtr, (CStruct*)tp->sd, l);
    } else {
      Var* srcZti = cxxTypeInfoGlobal(fp, false, false, 0, nullptr, l);
      Var* dstZti = cxxTypeInfoGlobal(tp, false, false, 0, nullptr, l);
      Func* dcFn = cxxEhFn("__dynamic_cast", types.ptr(types.tvoid),
                           {types.ptr(types.tvoid), types.ptr(types.tvoid), types.ptr(types.tvoid), tintptr()}, l);
      Func* badCast = cxxEhFn("__cxa_bad_cast", types.tvoid, {}, l);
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
  if (esc)
    setExprEnum(d, esc->name);
  return d;
}

Expr* CParser::cxxCastExpr(u8 kind, const Loc& l) {
  at++;  // consume *_cast
  expect(T_LT);
  bool isRef = false, isConst = false, isRvalRef = false, ptrConst = false;
  u8 rk = 0;
  CxxScope* esc = nullptr;
  Type* t = typeName_(&rk, &isRef, &isConst, &isRvalRef, &ptrConst, &esc);
  consumeTemplateGt();
  expect(T_LPAREN);
  Expr* e = expr();
  expect(T_RPAREN);
  if (isRef)
    return cxxRefCast(kind, e, t, isConst, isRvalRef, esc, l);
  e = rv(e);
  if (kind == K_reinterpret_cast) {
    Expr* r = (isPtr(t) && isPtr(e->ty)) ? retype(e, t->plain()) : cast(e, t);
    r->cPtrConst = ptrConst;
    return r;
  }
  if (kind == K_const_cast) {
    Expr* r = retype(e, t->plain());
    r->cPtrConst = ptrConst;
    return r;
  }
  if (kind == K_dynamic_cast) {
    cxxEnableEh();
    Type* tp = t->plain();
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
          res->cPtrConst = ptrConst;
          return seq(ss, res);
        }
        if (te->kind == Type::Struct) {
          if (isBaseOf((CStruct*)te->sd, (CStruct*)fe->sd)) {
            Expr* r = cxxToBase(e, (CStruct*)te->sd, l, true);
            r->cPtrConst = ptrConst;
            return r;
          }
          Var* srcZti = cxxTypeInfoGlobal(fe, false, false, 0, nullptr, l);
          Var* dstZti = cxxTypeInfoGlobal(te, false, false, 0, nullptr, l);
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
          res->cPtrConst = ptrConst;
          return seq(ss, res);
        }
      }
    }
    Expr* r = retype(e, tp);
    r->cPtrConst = ptrConst;
    return r;
  }
  // static_cast
  if (t->plain()->kind == Type::Struct && e->ty->plain() != t->plain()) {
    if (Expr* cv = cxxTryConvCtor(e, (CStruct*)t->plain()->sd, true, l))
      return cv;
  }
  if (e->ty->plain()->kind == Type::Struct && e->ty->plain() != t->plain()) {
    if (Expr* cv = cxxTryConvOp(e, t->plain(), true, l))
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
  Expr* r = cast(e, t);
  if (r == e && !esc && (getExprEnum(e) || (e->k == EK::Int && e->sym))) {
    r = mk(EK::Cast, t->plain(), l);
    r->a = e;
  }
  r->cRank = rk;
  r->cPtrConst = ptrConst;
  if (esc)
    setExprEnum(r, esc->name);
  return r;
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
    Type* ety = rv(elems[0])->ty->plain();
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
    rng->cRank = elems[0]->cRank;
    for (Expr* e : elems)
      rng->cPtrConst |= e->cPtrConst;
    if (Sym es = getExprEnum(elems[0]))
      setExprEnum(rng, es);
  } else {
    rng = expr();
  }
  expect(T_RPAREN);
  u32 bodyStart = at;
  u32 mark = enter();
  Type* rty = rng->ty->plain();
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
  Type* itTy = beginE->ty->plain();
  Var* itV = newVar(strtab.internf("__it_%u", statics++), itTy, l);
  Var* endV = newVar(strtab.internf("__end_%u", statics++), endE->ty->plain(), l);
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
    Expr* inc = cxxTryUnaryOp("operator++", nameOf(itV, l), false, l);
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
    elemE = cxxTryUnaryOp("operator*", nameOf(itV, l), false, l);
    if (!elemE)
      cError(l, "iterator type %s has no operator*", tn(itTy));
  } else {
    elemE = deref(nameOf(itV, l), l);
    elemE->cRank = beginE->cRank;
    if (rty->kind == Type::Array) {
      elemE->cConst = rObj->cConst;
      elemE->cPtrConst = rObj->cPtrConst;
      if (Sym es = getExprEnum(rObj))
        setExprEnum(elemE, es);
    } else {
      elemE->cConst = beginE->cPtrConst;
      if (Sym es = getExprEnum(beginE))
        setExprEnum(elemE, es);
    }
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
      Type* ety = elemE->ty->plain();
      if (d.isRef) {
        if (d.isRvalRef && isLval(elemE))
          d.isRvalRef = false;
        d.cnst |= elemE->cConst;
        d.ptrConst |= elemE->cPtrConst;
        d.ty = ety;
      } else {
        d.ty = ety->kind == Type::Array ? types.ptr(ety->elem) : ety;
      }
    }
    auto setEntMeta = [&](Ent* e) {
      if (sp.isAuto) {
        e->ptrConst = d.ptrConst || elemE->cPtrConst;
        e->rank = elemE->cRank;
        e->enumName = getExprEnum(elemE);
        if (!e->enumName && elemE->k == EK::Int && elemE->sym)
          e->enumName = elemE->sym;
      } else {
        e->ptrConst = d.ptrConst || (sp.ptrConst && d.ty == sp.ty);
        if (d.ty == sp.ty ||
            ((d.ty->kind == Type::Ptr || d.ty->kind == Type::Array) && sp.ty && d.ty->elem->plain() == sp.ty->plain())) {
          e->rank = sp.rank;
          e->enumScope = sp.enumScope;
        }
      }
    };
    if (d.isRef) {
      Expr* rptr = cxxBindRef(elemE, d.ty, d.cnst, lb, d.loc, d.isRvalRef, true);
      Var* v = newVar(d.name, types.ptr(d.ty->plain()), d.loc);
      v->mut = false;
      Ent* e = bind(d.name, Ent::Var_, d.ty, d.loc);
      e->var = v;
      e->isRef = true;
      e->isRvalRef = d.isRvalRef;
      e->cnst = d.cnst;
      setEntMeta(e);
      lb.push(let(v, rptr, d.loc));
    } else {
      Var* v = newVar(d.name, d.ty, d.loc);
      v->mut = !d.cnst;
      Ent* e = bind(d.name, Ent::Var_, d.ty, d.loc);
      e->var = v;
      e->cnst = d.cnst;
      setEntMeta(e);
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
  ctl.push(nullptr);
  lb.push(one());
  ctl.pop();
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

void CParser::cxxParseArgList(Vec<Expr*>& args, Vec<bool>* lv, Vec<bool>* cs, u16 endTok) {
  if (k() == endTok)
    return;
  do {
    if (k() == endTok)
      break;
    u32 argStart = at;
    u32 scan = at, par = 0, ang = 0;
    u32 ellPos = 0;
    while (scan < toks.n) {
      u16 tk = toks[scan].k;
      if (tk == T_LPAREN || tk == T_LBRACK || tk == T_LBRACE)
        par++;
      else if (tk == T_RPAREN || tk == T_RBRACK || tk == T_RBRACE) {
        if (par == 0)
          break;
        par--;
      } else if (par == 0) {
        if (tk == T_LT)
          ang++;
        else if (tk == T_GT && ang > 0)
          ang--;
        else if (tk == T_SHR && ang > 0)
          ang = ang >= 2 ? ang - 2 : 0;
        else if (tk == T_COMMA && ang == 0)
          break;
        else if (tk == T_ELLIPSIS && ang == 0 && scan + 1 < toks.n &&
                 (toks[scan + 1].k == T_COMMA || toks[scan + 1].k == endTok)) {
          ellPos = scan;
          break;
        }
      }
      scan++;
    }
    if (ellPos) {
      Vec<Pair<Sym, Ent*>> packs;
      i32 packLen = -1;
      for (u32 j = argStart; j < ellPos; j++) {
        if (toks[j].k != T_IDENT)
          continue;
        Sym s = toks[j].s;
        Ent* e = cxxLookupName(s);
        if (!e || (e->k != Ent::Pack && e->k != Ent::ValPack))
          continue;
        bool dup = false;
        for (const auto& p : packs)
          if (p.first == s)
            dup = true;
        if (!dup) {
          packs.push(makePair(s, e));
          i32 n = e->k == Ent::Pack ? (e->packElems ? (i32)e->packElems->n : 0)
                                    : (e->valPack ? (i32)e->valPack->n : 0);
          if (packLen < 0)
            packLen = n;
        }
      }
      if (packLen < 0)
        cError(toks[ellPos].loc, "pack expansion contains no parameter packs");
      for (i32 idx = 0; idx < packLen; idx++) {
        u32 mark = enter();
        for (const auto& p : packs) {
          if (p.second->k == Ent::Pack) {
            cxxBindTmplArg(p.first, (*p.second->packElems)[idx], toks[argStart].loc);
          } else {
            Ent* elem = (*p.second->valPack)[idx];
            if (names.n <= p.first)
              names.resize(p.first + 1);
            undo.push(Undo{p.first, false, names[p.first]});
            names[p.first] = elem;
          }
        }
        at = argStart;
        Expr* a = assignment();
        leave(mark);
        if (lv)
          lv->push(isLval(a) || (a->k == EK::Name && a->fn));
        if (cs)
          cs->push((bool)a->cConst);
        args.push(a);
      }
      at = ellPos + 1;
    } else if (k() == T_LBRACE) {
      Loc bl = loc();
      u32 bs = at;
      skipBraces();
      Expr* a = mk(EK::Block, types.tvoid, bl);
      a->ival = bs;
      if (lv)
        lv->push(false);
      if (cs)
        cs->push(false);
      args.push(a);
    } else {
      Expr* a = assignment();
      if (lv)
        lv->push(isLval(a));
      if (cs)
        cs->push((bool)a->cConst);
      args.push(a);
    }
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

Expr* CParser::cxxLambdaExpr(const Loc& l) {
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
    lc.ty = lc.initExpr->ty->plain();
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
        Sym nm = ident("capture name");
        LamCap lc;
        lc.name = nm;
        lc.byRef = byRef;
        if (accept(T_ASSIGN)) {
          lc.initExpr = assignment();
          lc.ty = lc.initExpr->ty->plain();
        } else {
          Ent* e = get(names, nm);
          if (!e || e->k != Ent::Var_)
            cError(l, "cannot capture '%s'", S(nm));
          lc.ty = e->ty->plain();
          lc.cnst = e->cnst;
          lc.ptrConst = e->ptrConst;
          lc.rank = e->rank;
          lc.enumScope = e->enumScope;
          u64 loff = 0;
          if (curClass && curClass->isLambda && thisVar && cxxFindField(curClass, nm, loff))
            lc.initExpr = member(nameOf(thisVar, l), nm, l);
          else
            lc.initExpr = use(e, nm, l);
        }
        caps.push(lc);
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
  // Optional parameter list
  u32 paramStart = 0, paramEnd = 0;
  Vec<Param_> params;
  Vec<Type*> paramTys;
  if (accept(T_LPAREN)) {
    paramStart = at;
    u32 scan = at, par = 0;
    while (scan < toks.n && (par || toks[scan].k != T_RPAREN)) {
      if (toks[scan].k == T_LPAREN)
        par++;
      else if (toks[scan].k == T_RPAREN)
        par--;
      else if (par == 0 && toks[scan].k == T_IDENT)
        isGeneric |= cxxInventParam(scan, lamTParams);
      scan++;
    }
    paramEnd = scan;
    if (isGeneric) {
      at = paramEnd;
      expect(T_RPAREN);
    } else {
      if (k() != T_RPAREN) {
        do {
          Spec psp;
          specifiers(psp);
          Declor pd;
          paramDeclarator(psp.ty, psp.cnst, pd, psp.isRef, psp.isRvalRef);
          Type* pt = pd.ty;
          if (!pd.isRef)
            pt = pt->kind == Type::Array ? types.ptr(pt->elem) : isFnType(pt) ? pt->elem
                                                                              : pt;
          u32 defStart = 0, defEnd = 0;
          if (accept(T_ASSIGN)) {
            defStart = at;
            u32 par = 0, brc = 0, brk = 0;
            while (at < toks.n) {
              u16 tk = k();
              if (tk == T_LPAREN)
                par++;
              else if (tk == T_RPAREN) {
                if (par == 0 && brc == 0 && brk == 0)
                  break;
                if (par)
                  par--;
              } else if (tk == T_LBRACE)
                brc++;
              else if (tk == T_RBRACE && brc)
                brc--;
              else if (tk == T_LBRACK)
                brk++;
              else if (tk == T_RBRACK && brk)
                brk--;
              else if (tk == T_COMMA && par == 0 && brc == 0 && brk == 0)
                break;
              at++;
            }
            defEnd = at;
          }
          params.push(Param_{pd.name, pt, pd.loc, pt == psp.ty ? psp.rank : (u8)0, pd.isRef, pd.isRvalRef, pd.cnst,
                             pd.ptrConst, defStart, defEnd, 0,
                             pt == psp.ty ? psp.enumScope : nullptr});
          paramTys.push(pd.isRef ? types.ptr(pt->plain()) : pt->plain());
        } while (accept(T_COMMA));
      }
      expect(T_RPAREN);
    }
  }
  bool isMut = false;
  while (key() == K_mutable || key() == K_constexpr || key() == K_consteval || key() == K_noexcept) {
    if (key() == K_mutable)
      isMut = true;
    else if (key() == K_noexcept) {
      at++;
      if (k() == T_LPAREN)
        skipParens();
      continue;
    }
    at++;
  }
  Type* retTy = nullptr;
  bool retRef = false, retConst = false, retRval = false, retAuto = false;
  if (accept(C_ARROW)) {
    retTy = typeName_(nullptr, &retRef, &retConst, &retRval, nullptr, nullptr, true, &retAuto);
    if (retAuto && retTy->plain() == types.tvoid)
      retTy = nullptr;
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
      lc.byRef = defCap == 2;
      lc.ty = e->ty->plain();
      lc.cnst = e->cnst;
      lc.ptrConst = e->ptrConst;
      lc.rank = e->rank;
      lc.enumScope = e->enumScope;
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
      for (const Param_& p : params)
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
    mb.ty = lc.byRef ? types.ptr(lc.ty->plain()) : lc.ty->plain();
    mb.isRef = lc.byRef;
    mb.isConst = lc.cnst;
    mb.ptrConst = lc.ptrConst;
    mb.rank = lc.rank;
    mb.enumScope = lc.enumScope;
    lam->members.push(mb);
  }
  layoutStruct(lam, false);
  if (encClass)
    lam->lamOuterClass = encClass;
  for (u32 ci = 0; ci < caps.n; ci++) {
    if (caps[ci].byRef)
      lam->members[ci].ty = caps[ci].ty->plain();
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
    ft->lamMutable = isMut;
    ft->lamRetTy = retTy;
    ft->lamRetRef = retRef;
    ft->lamRetConst = retConst;
    ft->declTok = bodyTok;
    ft->paramStartTok = paramStart;
    ft->paramEndTok = paramEnd;
    ft->endTok = bodyEnd;
    ft->loc = l;
    ft->params = std::move(lamTParams);
    Ent* ov = cxxEnsureOverloadEnt(lam->scope, opCall, l);
    if (!ov->ftmpls)
      ov->ftmpls = A.make<Vec<CxxFuncTmpl*>>();
    ov->ftmpls->push(ft);
  } else {
    Declor dc;
    dc.name = opCall;
    dc.loc = l;
    dc.isOp = true;
    dc.isConstMethod = !isMut;
    dc.isRef = retRef;
    dc.isRvalRef = retRval;
    dc.cnst = retConst;
    dc.params = std::move(params);
    Type* rty = retTy ? retTy : types.tvoid;
    Type* rAst = retRef ? types.ptr(rty->plain()) : rty->plain();
    dc.ty = fnTypeOf(types.fn(rAst, paramTys));
    Spec osp;
    osp.inl = true;
    CxxFunc* cf = cxxDeclareFunc(dc, osp, lam->scope, lam, MK_METHOD, 0);
    if (!retTy)
      cf->autoRet = true;
    TokPos saved = savePos();
    at = bodyTok;
    cxxDefineFunc(cf, false);
    restorePos(saved);

    // Captureless lambda: emit static thunk & conversion operator to function pointer
    if (!caps.n) {
      Type* fnPtrTy = types.fn(cf->fn->ret, paramTys);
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
        Type* pty = cf->params[pi].isRef ? types.ptr(cf->params[pi].ty->plain()) : cf->params[pi].ty->plain();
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
      cdc.name = strtab.internf("operator %s", typeName(fnPtrTy));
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

}  // namespace rivr_c
