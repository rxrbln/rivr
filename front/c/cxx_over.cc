// rivr - C/C++ front end (overload resolution, partial ordering of templates)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "parse_priv.h"

namespace rivr_c {

// --- implicit conversion sequences ([over.best.ics]) ---

// the standard conversion of a value; null: of a null pointer constant
CParser::Conv CParser::cxxStdConv(Type* from, Type* to, bool null) {
  from = from->kind == Type::Array ? types.ptr(from->elem) : isFnType(from) ? from->elem
                                                                            : from->unqual();
  to = to->unqual();
  Conv r;
  r.from = from;
  r.to = to;
  auto is = [&](u8 rank) {
    r.kind = Conv::Std;
    r.rank = rank;
    return r;
  };
  if (from == to)
    return is(Conv::Exact);
  const MemberPtrInfo *mf = findMemberPtr(from), *mt = findMemberPtr(to);
  if (!mf && !mt && from->kind == Type::Struct && to->kind == Type::Struct && isBaseOf((CStruct*)to->sd, (CStruct*)from->sd))
    return is(Conv::Conversion);
  auto arith = [](Type* t) { return wideOf(t) || isInt(t) || t->isFloat(); };
  if ((wideOf(from) || wideOf(to)) && arith(from) && arith(to) && (wideOf(from) || !from->ed || !enumOf(from)->scoped) && !to->ed)
    return is(Conv::Conversion);
  // GNU C++: _Complex
  if (Type* te = complexElemOf(to), *fe = complexElemOf(from); te && (fe || from->isNum()) && (!from->ed || !enumOf(from)->scoped))
    return is(fe && fe->bits == 32 && te == types.tf64 ? Conv::Promotion : fe ? Conv::Conversion
                                                                              : Conv::ToComplex);
  if ((!isScalar(from) && !mf) || (!isScalar(to) && !mt))
    return r;
  if (isPtr(to) || mt)
    if (null || isNullptr(from))
      return is(Conv::Conversion);
  if (isNullptr(from) || isNullptr(to))
    return r;
  if (isPtr(from) && isPtr(to)) {
    if (cxxComposite(from, to, false) == to) {
      r.qual = true;
      return is(Conv::Exact);
    }
    auto vol = [](Type* t) { return t->vol || t->id.vol; };
    if (from->kind != Type::Ptr || to->kind != Type::Ptr || (from->elem->isConst() && !to->elem->isConst()) ||
        (vol(from->elem) && !vol(to->elem)))
      return r;
    Type *fe = types.unconst(from->elem)->unqual(), *te = types.unconst(to->elem)->unqual();
    if ((te->kind == Type::Void && !te->elem && !isFnType(fe)) ||
        (fe->kind == Type::Struct && te->kind == Type::Struct && isBaseOf((CStruct*)te->sd, (CStruct*)fe->sd)))
      return is(Conv::Conversion);
    return r;
  }
  if (mf && mt) {
    Type* q = mf->elem;
    if (isFnType(q))
      q = isFnType(mt->elem) && cxxComposite(q->elem, mt->elem->elem, false) == mt->elem->elem ? mt->elem : q;
    else
      q = full(mt->elem->vol ? volatOf(q) : q, q->isConst() || mt->elem->isConst());
    if (q != mt->elem || !mf->cls || !mt->cls || !isBaseOf(mf->cls, mt->cls))
      return r;
    r.qual = q != mf->elem;
    return is(mf->cls == mt->cls ? Conv::Exact : Conv::Conversion);
  }
  if (from->ed && enumOf(from)->scoped)
    return r;
  if (to->kind == Type::Bool) {
    r.toBool = isPtr(from) || mf;
    return is(Conv::Conversion);
  }
  if (isPtr(from) || isPtr(to) || mf || mt || to->ed)
    return r;
  // [conv.prom], [conv.fpprom]
  if (to == promoted(from) || (from == types.tf32 && to == types.tf64))
    return is(Conv::Promotion);
  if (from->ed && enumOf(from)->fixed && to == enumOf(from)->under) {
    r.under = true;
    return is(Conv::Promotion);
  }
  return is(Conv::Conversion);
}

CParser::Conv CParser::cxxConvSeq(Expr* a, bool lv, bool cs, const CxxParam& p, bool user) {
  Conv r;
  if (isBraces(a))
    return cxxListConv(a, p, user);
  if (const FnSet* set = fnSetOf(a)) {
    if (cxxFromSet(*set, p.ty, a->loc)) {
      r.kind = Conv::Std;
      r.from = r.to = p.ty;
    }
    return r;
  }
  bool fn = isFnLval(a);
  Type* from = fn ? fnTypeOf(a->ty) : a->ty;
  lv |= fn;
  if (from->kind == Type::Void && !from->elem)
    return r;
  if (!p.isRef) {
    r = cxxStdConv(cs ? full(from, true) : from, p.ty, isNullConst(a));
    if (r.kind || !user)
      return r;
    return from->kind == Type::Struct || p.ty->kind == Type::Struct ? cxxUserConv(a, lv, cs, p) : r;
  }
  // [over.ics.ref], [dcl.init.ref]/5
  Type *f = from->unqual(), *t = p.ty->unqual();
  bool same = f == t || (isFnType(f) && isFnType(t) && cxxComposite(f->elem, t->elem, false) == t->elem);
  r.ref = p.isRvalRef ? 2 : 1;
  r.rval = !lv;
  r.fn = isFnType(f);
  if (same || (f->kind == Type::Struct && t->kind == Type::Struct && isBaseOf((CStruct*)t->sd, (CStruct*)f->sd))) {
    if ((cs && !p.isConst) || (from->vol && !p.ty->vol) ||
        (p.isRvalRef ? lv && !r.fn : !lv && (!p.isConst || p.ty->vol)))
      return r;
    r.kind = Conv::Std;
    r.rank = same ? Conv::Exact : Conv::Conversion;
    r.from = f;
    r.to = full(p.ty, p.isConst);
    return r;
  }
  if (!p.isRvalRef && (!p.isConst || p.ty->vol))
    return user && f->kind == Type::Struct ? cxxUserConv(a, lv, cs, p) : r;
  CxxParam v = p;
  v.isRef = v.isRvalRef = v.isConst = false;
  Conv c = cxxConvSeq(a, lv, cs, v, user);
  c.ref = r.ref;
  c.rval = true;
  if (c.kind)
    c.to = full(p.ty, p.isConst);
  return c;
}

// the elements of a braced list, read at its place in the source
CParser::ListElems CParser::cxxList(Expr* a) {
  for (const ListElems& l : listElems)
    if (l.list == a)
      return l;
  ListElems r{a, A.make<Vec<Expr*>>(), nullptr};
  TokPos sv = savePos();
  at = (u32)a->ival;
  unevalDepth++;
  expect(T_LBRACE);
  if (k() == T_DOT) {
    r.names = A.make<Vec<Sym>>();
    do {
      if (k() == T_RBRACE)
        break;
      expect(T_DOT);
      r.names->push(ident("a member's name"));
      if (k() != T_LBRACE)
        expect(T_ASSIGN);
      cxxParseArg(*r.els);
    } while (accept(T_COMMA));
  } else {
    cxxParseArgList(*r.els, nullptr, nullptr, T_RBRACE);
  }
  unevalDepth--;
  restorePos(sv);
  listElems.push(r);
  for (Expr* e : *r.els)
    if (isBraces(e))
      cxxList(e);
  return r;
}

// [over.match.list]/1: d's constructor that takes els as one std::initializer_list
CxxFunc* CParser::cxxListCtor(CStruct* d, const Vec<Expr*>& els, const Loc& l) {
  auto takesList = [](const CxxFunc* f) {
    return f->params.n && initListElem(f->params[0].ty) && (f->params.n == 1 || f->params[1].defStart);
  };
  Vec<CxxFunc*> cands, insts;
  Vec<CxxFuncTmpl*> tmpls;
  for (CxxFunc* f : d->ctors)
    if (takesList(f))
      cands.push(f);
  for (CxxFuncTmpl* t : d->ctorTmpls)
    for (u32 i = t->paramStartTok, e = cxxFindTop(T_COMMA, i, t->paramEndTok); i < e; i++)
      if (toks[i].k == T_IDENT && std::string_view(S(toks[i].s)) == "initializer_list") {
        tmpls.push(t);
        break;
      }
  if (!cands.n && !tmpls.n)
    return nullptr;
  Expr* list = mk(EK::Block, types.tvoid, l);
  Vec<Expr*>* v = A.make<Vec<Expr*>>();
  for (Expr* e : els)
    v->push(e);
  listElems.push(ListElems{list, v, nullptr});
  Vec<Expr*> args;
  args.push(list);
  cxxAddInstances(tmpls, {}, args, l, true, false, insts);
  for (CxxFunc* f : insts)
    if (takesList(f))
      cands.push(f);
  Vec<bool> no;
  no.resize(1);
  return cxxResolveOverload(cands, args, no, no, l, S(d->name), true);
}

// [over.ics.list]
CParser::Conv CParser::cxxListConv(Expr* a, const CxxParam& p, bool user) {
  Conv r;
  if (p.isRef && !p.isRvalRef && !p.isConst)
    return r;
  const ListElems list = cxxList(a);
  const Vec<Expr*>& els = *list.els;
  Type* t = p.ty->unqual();
  if (list.names && (t->kind != Type::Struct || findMemberPtr(t)))
    return r;
  auto worst = [&](Type* e) {
    CxxParam ep;
    ep.ty = e;
    Conv w;
    w.kind = Conv::Std;
    w.from = w.to = t;
    for (Expr* x : els) {
      Conv c = cxxConvSeq(x, isLval(x), x->cConst, ep, user);
      if (!c.kind || c.kind > w.kind || (c.kind == w.kind && c.rank > w.rank))
        w = c;
      if (!w.kind)
        break;
    }
    return w;
  };
  auto done = [&](Conv c) {
    c.ref = p.isRef ? 1 + p.isRvalRef : 0;
    c.rval = true;
    return c;
  };
  if (t->kind == Type::Array)
    return els.n <= t->len || !t->len ? done(worst(types.unconst(t->elem))) : r;
  if (t->kind != Type::Struct || findMemberPtr(t)) {
    if (els.n == 1)
      return cxxConvSeq(els[0], isLval(els[0]), els[0]->cConst, p, user);
    r.kind = els.n ? Conv::None : Conv::Std;
    r.from = r.to = t;
    return done(r);
  }
  CStruct* c = (CStruct*)t->sd;
  cxxComplete(c, a->loc);
  auto param = [](const Member_& m) {
    CxxParam e;
    e.ty = m.ty;
    e.isRef = m.isRef;
    e.isRvalRef = m.isRvalRef;
    e.isConst = m.isConst;
    return e;
  };
  // [dcl.init.string]: a string for an array of characters that it fits
  auto text = [&](const Expr* e, const Type* to) {
    const Type* from = e->ty->plain();
    return e->k == EK::Str && to->kind == Type::Array && from->kind == Type::Array && from->elem->size() == to->elem->size() && from->len <= to->len;
  };
  // [over.ics.list]/2: an aggregate with these members in this order
  if (list.names) {
    if (!user || c->hasUserCtor || c->ctorTmpls.n || (c->isUnion && els.n > 1))
      return r;
    const Member_* last = nullptr;
    for (u32 i = 0; i < els.n; i++) {
      Vec<const Member_*> path;
      if (!findMember(t, (*list.names)[i], path) || path[0]->isBase || (last && path[0] <= last) ||
          (!text(els[i], path[path.n - 1]->ty->plain()) && !cxxConvSeq(els[i], isLval(els[i]), els[i]->cConst, param(*path[path.n - 1]), true).kind))
        return r;
      last = path[0];
    }
    r.kind = Conv::User;
    r.from = r.to = t;
    return done(r);
  }
  if (Type* e = initListElem(t)) {
    r = done(worst(types.unconst(e)));
    r.list = true;
    return r;
  }
  if (els.n == 1 && els[0]->ty->kind == Type::Struct && isBaseOf(c, (CStruct*)els[0]->ty->sd)) {
    CxxParam v;
    v.ty = t;
    return done(cxxConvSeq(els[0], isLval(els[0]), els[0]->cConst, v, false));
  }
  if (!user)
    return r;
  if (!c->hasUserCtor && !c->ctorTmpls.n) {
    // the elements of an aggregate in their order, braces may be omitted
    u32 i = 0;
    auto fits = [&](auto& self, const CxxParam& m, bool top) -> bool {
      if (i == els.n)
        return true;
      if (!top && (text(els[i], m.ty->plain()) || cxxConvSeq(els[i], isLval(els[i]), els[i]->cConst, m, true).kind))
        return ++i;
      CStruct* c = m.ty->kind == Type::Struct && !findMemberPtr(m.ty) ? (CStruct*)m.ty->plain()->sd : nullptr;
      CxxParam e;
      if (m.isRef || (!top && isBraces(els[i])))
        return false;
      if (m.ty->kind == Type::Array) {
        e.ty = m.ty->elem;
        for (u64 k = 0; k < m.ty->len && i < els.n; k++)
          if (!self(self, e, false))
            return false;
        return true;
      }
      if (!c || c->hasUserCtor || c->hasVptr)
        return false;
      bool any = false;
      for (const Member_& x : c->members)
        if (takesInit(x) && !(c->isUnion && any)) {
          any = true;
          if (!self(self, param(x), false))
            return false;
        }
      return true;
    };
    CxxParam self;
    self.ty = t;
    if (!fits(fits, self, true) || i < els.n)
      return r;
    // an aggregate: without a constructor
    r.kind = Conv::User;
    r.from = r.to = t;
    return done(r);
  }
  // [over.match.list]
  Vec<bool> lv, cs;
  for (Expr* x : els) {
    lv.push(isLval(x));
    cs.push((bool)x->cConst);
  }
  Vec<CxxTmplArg> none;
  if (els.n)
    r.conv = cxxListCtor(c, els, a->loc);
  if (!r.conv)
    r.conv = cxxResolveCall(c->ctors, c->ctorTmpls, none, false, els, lv, cs, a->loc, S(c->name), true);
  if (r.conv || (!els.n && !c->hasUserCtor))
    r.kind = Conv::User;
  r.from = r.to = t;
  return done(r);
}

// the conversion functions of c that may give a value of the type to
void CParser::cxxConvFns(CStruct* c, Type* to, Vec<CxxFunc*>& out, const Loc& l) {
  cxxComplete(c, l);
  u32 own = out.n;
  for (CxxFunc* f : c->convOps)
    out.push(f);
  for (u32 i = 0; i < c->convOpTmpls.n; i++)
    if (CxxFunc* f = tryInstConvOp(c->convOpTmpls[i], to->unqual(), l))
      out.push(f);
  for (const CStruct::BaseSub& bs : c->cxxBases) {
    Vec<CxxFunc*> in;
    cxxConvFns(bs.base, to, in, l);
    for (CxxFunc* f : in) {
      bool hidden = false;
      for (u32 i = own; i < out.n; i++)
        hidden |= out[i]->retTy == f->retTy && out[i]->retRef == f->retRef;
      if (!hidden)
        out.push(f);
    }
  }
}

// [over.match.conv], [over.match.ref]: the conversion function for p; second: what follows it
CxxFunc* CParser::cxxConvFn(Expr* a, bool lv, bool cs, const CxxParam& p, bool expl, Conv& second) {
  Vec<CxxFunc*> fns;
  cxxConvFns((CStruct*)a->ty->sd, p.ty, fns, a->loc);
  CxxFunc* best = nullptr;
  bool ambig = false;
  Conv obj;
  for (CxxFunc* f : fns) {
    Conv o = cxxObjConv(f, a->ty->unqual(), lv, cs, a->ty->vol);
    if ((f->isExplicit && !expl) || !o.kind)
      continue;
    CxxTmplArg r;
    r.ty = f->retTy;
    r.isRef = f->retRef;
    r.isRvalRef = f->retRvalRef;
    r.cnst = f->retConst;
    Expr* v = cxxDeclval(r, a->loc);
    Conv c = cxxConvSeq(v, isLval(v), v->cConst, p, false);
    if (!c.kind || (f->isExplicit && c.rank))
      continue;
    i32 order = -1;
    if (best) {
      i32 o1 = cxxCmpConv(o, obj), o2 = cxxCmpConv(c, second);
      order = (o1 < 0 && o2 > 0) || (o1 > 0 && o2 < 0) ? 0 : o1 ? o1
                                                                : o2;
    }
    if (!order && best->isTmplInst != f->isTmplInst)
      order = best->isTmplInst ? -1 : 1;
    if (order < 0) {
      best = f;
      second = c;
      obj = o;
      ambig = false;
    } else if (!order) {
      ambig = true;
    }
  }
  return ambig ? nullptr : best;
}

// [over.best.ics.user]: by a constructor of the target or a conversion function
CParser::Conv CParser::cxxUserConv(Expr* a, bool lv, bool cs, const CxxParam& p) {
  Conv r;
  Type* t = p.ty->unqual();
  CStruct* from = a->ty->kind == Type::Struct ? (CStruct*)a->ty->sd : nullptr;
  if (t->kind == Type::Struct && !p.isRef) {
    CStruct* c = (CStruct*)t->sd;
    cxxComplete(c, a->loc);
    Vec<Expr*> args;
    args.push(a);
    Vec<bool> alv, acs;
    alv.push(lv);
    acs.push(cs);
    r.conv = cxxResolveCtor(c, args, alv, acs, a->loc, true);
    r.from = r.to = t;
  }
  if (from)
    if (Conv second; CxxFunc* f = cxxConvFn(a, lv, cs, p, false, second)) {
      r = second;
      r.conv = f;
    }
  r.kind = r.conv ? Conv::User : Conv::None;
  return r;
}

// implicit: [over.match.copy], only converting constructors without a user's conversion in front
CxxFunc* CParser::cxxResolveCtor(CStruct* c, const Vec<Expr*>& args, const Vec<bool>& lv, const Vec<bool>& cs,
                                 const Loc& l, bool implicit) {
  Vec<CxxTmplArg> none;
  return cxxResolveCall(c->ctors, c->ctorTmpls, none, false, args, lv, cs, l, S(c->name), true, false, false, false,
                        implicit);
}

// [over.ics.rank]: below 0 where a is the better one
i32 CParser::cxxCmpConv(const Conv& a, const Conv& b) {
  if (a.kind != b.kind)
    return a.kind < b.kind ? -1 : 1;
  if (a.list != b.list)
    return a.list ? -1 : 1;
  if (a.kind == Conv::Ellipsis || (a.kind == Conv::User && (a.conv != b.conv || (!a.conv && a.to != b.to))))
    return 0;
  if (a.rank != b.rank)
    return a.rank < b.rank ? -1 : 1;
  if (a.rank == Conv::Exact && a.qual != b.qual)
    return b.qual ? -1 : 1;
  if (a.toBool != b.toBool)
    return b.toBool ? -1 : 1;
  if (a.under != b.under)
    return a.under ? -1 : 1;
  Type *x = types.unconst(a.to)->unqual(), *y = types.unconst(b.to)->unqual();
  if (a.rank == Conv::Conversion && x != y) {
    // the nearer base class, a pointer to one rather than void*
    Type *cx = x, *cy = y;
    const MemberPtrInfo *mx = findMemberPtr(x), *my = findMemberPtr(y);
    if (mx && my && mx->cls && my->cls && mx->cls != my->cls)
      return isBaseOf(mx->cls, my->cls) ? -1 : isBaseOf(my->cls, mx->cls) ? 1
                                                                          : 0;
    if (x->kind == Type::Ptr && y->kind == Type::Ptr) {
      cx = types.unconst(x->elem)->unqual();
      cy = types.unconst(y->elem)->unqual();
      if (cx != cy && (cx->kind == Type::Void || cy->kind == Type::Void))
        return cy->kind == Type::Void ? -1 : 1;
    }
    if (cx != cy && cx->kind == Type::Struct && cy->kind == Type::Struct) {
      if (isBaseOf((CStruct*)cy->sd, (CStruct*)cx->sd))
        return -1;
      if (isBaseOf((CStruct*)cx->sd, (CStruct*)cy->sd))
        return 1;
    }
  }
  if (a.ref && b.ref && a.ref != b.ref && !a.obj && !b.obj) {
    if (a.fn)
      return a.ref == 1 ? -1 : 1;
    if (a.rval && b.rval)
      return a.ref == 2 ? -1 : 1;
  }
  if (x != y) {
    Type* c = cxxComposite(x, y, false);
    return !c ? 0 : c == y ? -1
                : c == x   ? 1
                           : 0;
  }
  if (a.ref && b.ref && a.to != b.to) {
    bool ac = a.to->isConst(), bc = b.to->isConst(), av = a.to->vol, bv = b.to->vol;
    if (ac <= bc && av <= bv)
      return -1;
    if (bc <= ac && bv <= av)
      return 1;
  }
  return 0;
}

// --- the best viable function ([over.match.best]) ---

// the sequence of an object argument of type cv T for f
CParser::Conv CParser::cxxObjConv(const CxxFunc* f, Type* t, bool lv, bool cs, bool vol) const {
  Conv r;
  if (f->member == MK_METHOD) {
    if ((cs && !f->isConstMethod) || (vol && !f->isVolatileMethod) || (f->refQual == 2 && lv) ||
        (f->refQual == 1 && !lv && (!f->isConstMethod || f->isVolatileMethod)))
      return r;
    r.ref = f->refQual ? f->refQual : 1;
    r.rval = !lv;
    r.obj = !f->refQual;
    r.from = t;
    r.to = full(f->isVolatileMethod ? volatOf(t) : t, f->isConstMethod);
  }
  r.kind = Conv::Std;
  return r;
}

bool CParser::cxxBetter(const CxxMatch& a, const CxxMatch& b) {
  bool any = false;
  for (u32 i = 0; i < a.seq.n; i++) {
    // the object does not count for a static member function
    auto none = [&](const Conv& c) { return c.kind == Conv::Std && !c.to; };
    i32 c = none(a.seq[i]) || none(b.seq[i]) ? 0 : cxxCmpConv(a.seq[i], b.seq[i]);
    if (c > 0)
      return false;
    any |= c < 0;
  }
  if (any)
    return true;
  auto scopeOf = [](const CxxFunc* f) {
    const CStruct* c = f->owner ? f->owner : f->friendClass;
    return c ? c->scope : f->scope;
  };
  // a null function is a built-in operator, hidden by a declared one of the same parameters
  if (!a.cf || !b.cf)
    return a.cf ? !a.cf->tmpl : b.cf && b.cf->tmpl;
  if (!a.cf->tmpl != !b.cf->tmpl)
    return !a.cf->tmpl;
  if (a.cf->tmpl) {
    if (i32 o = cxxOrder(a.cf->tmpl, b.cf->tmpl, a.args))
      return o < 0;
    // [over.match.best.general]/2.10
    if (a.cf->tmpl->ctorGuide != b.cf->tmpl->ctorGuide)
      return b.cf->tmpl->ctorGuide;
  } else if (i32 o = cxxCmpConstraints(nullptr, a.cf->reqTok, scopeOf(a.cf), nullptr, b.cf->reqTok, scopeOf(b.cf))) {
    return o < 0;
  }
  if (a.cf->owner && b.cf->owner && a.cf->owner != b.cf->owner && isBaseOf(b.cf->owner, a.cf->owner))
    return true;
  return a.rev < b.rev;
}

// the index of the best one in v; -1 without one, -2 where it is ambiguous
i32 CParser::cxxBest(const Vec<CxxMatch>& v) {
  if (!v.n)
    return -1;
  u32 best = 0;
  for (u32 i = 1; i < v.n; i++)
    if (!cxxBetter(v[best], v[i]))
      best = i;
  // a template declared again has several instances, one of them with the body
  auto same = [&](u32 i) { return v[i].cf && v[best].cf && v[i].cf->fn == v[best].cf->fn; };
  auto body = [&](u32 i) { return v[i].cf->defined || v[i].cf->bodyTok || v[i].cf->initListTok; };
  for (u32 i = 0; i < v.n; i++)
    if (i < best && !same(i) && !cxxBetter(v[best], v[i]))
      return -2;
  for (u32 i = 0; i < v.n; i++)
    if (same(i) && body(i) && !body(best))
      best = i;
  return (i32)best;
}

// adds cf to out where the arguments fit; a member function's object is not among them
void CParser::cxxAddMatch(CxxFunc* cf, const Vec<Expr*>& args, const Vec<bool>& lv, const Vec<bool>& cs, const Conv* obj,
                          bool implicit, Vec<CxxMatch>& out) {
  u32 minArgs = 0;
  while (minArgs < cf->params.n && !cf->params[minArgs].defStart)
    minArgs++;
  if (args.n < minArgs || (args.n > cf->params.n && !cf->isVariadic) || (obj && !obj->kind) ||
      (implicit && cf->isExplicit))
    return;
  // [over.match.viable]/3: before any conversion
  if (cf->reqTok && !cf->tmpl) {
    CStruct* cls = cf->bodyClass();
    u32 mark = cxxEnter(cls ? cls->scope : cf->scope);
    bool ok = cxxEvalRequiresClause(cf->reqTok, cls && cls->scope ? cls->scope : cf->scope, nullptr, nullptr, cf->loc);
    leave(mark);
    if (!ok)
      return;
  }
  CxxMatch m;
  m.cf = cf;
  m.args = args.n;
  if (obj)
    m.seq.push(*obj);
  for (u32 i = 0; i < args.n; i++) {
    Conv c;
    c.kind = Conv::Ellipsis;
    if (i < cf->params.n) {
      const CxxParam& p = cf->params[i];
      // [over.best.ics]/4: a copy constructor's argument is not converted by another constructor
      bool user = !implicit && !(cf->member == MK_CTOR && args.n == 1 && p.ty->unqual() == cf->owner->ty &&
                                 args[i]->ty->kind != Type::Struct && !isBraces(args[i]));
      c = cxxConvSeq(args[i], lv[i], cs[i], p, user);
    }
    if (!c.kind)
      return;
    m.seq.push(c);
  }
  out.push(std::move(m));
}

// the instances of the templates that the arguments fit
void CParser::cxxAddInstances(const Vec<CxxFuncTmpl*>& tmpls, const Vec<CxxTmplArg>& expl, const Vec<Expr*>& args,
                              const Loc& l, bool sfinaeSig, bool implicit, Vec<CxxFunc*>& out) {
  // an instance may declare further templates
  for (u32 i = 0, n = tmpls.n; i < n && i < tmpls.n; i++) {
    CxxFuncTmpl* ft = tmpls[i];
    bool skip = false;
    for (u32 t = ft->declTok; implicit && t < ft->paramStartTok; t++)
      skip |= kwAt(t) == K_explicit && toks[t + 1].k != T_LPAREN;
    Vec<CxxTmplArg> deduced;
    if (!skip && cxxDeduceFuncTmpl(ft, expl, args, deduced))
      if (CxxFunc* f = instantiateFuncTmpl(ft, deduced, l, sfinaeSig, true))
        out.push(f);
  }
}

CxxFunc* CParser::cxxResolveOverload(const Vec<CxxFunc*>& cands, const Vec<Expr*>& args, const Vec<bool>& argLval,
                                     const Vec<bool>& argConst, const Loc& l, const char* name, bool allowFail,
                                     bool objConst, bool objVol, bool objRval, bool implicit) {
  Vec<CxxMatch> v;
  for (CxxFunc* cf : cands) {
    Conv o;
    if (cf->owner)
      o = cxxObjConv(cf, cf->owner->ty, !objRval, objConst, objVol);
    cxxAddMatch(cf, args, argLval, argConst, cf->owner ? &o : nullptr, implicit, v);
  }
  i32 best = cxxBest(v);
  if (best >= 0)
    return v[(u32)best].cf;
  if (allowFail)
    return nullptr;
  if (best == -1)
    cError(l, "no matching function for call to '%s'", name);
  cError(l, "call to '%s' is ambiguous", name);
}

// --- the address of an overloaded function ([over.over]) ---

Expr* CParser::cxxFnName(CxxFunc* f, const Loc& l) {
  cxxDefineUsed(f);
  Expr* x = mk(EK::Name, fnTy(f), l);
  x->fn = f->fn;
  x->sym = f->name;
  namedFns.set(f->fn->name, f);
  addFunc(f->fn);
  if (f->fn->pub) {
    Extern* g = ext(f->fn->name);
    if (!g->used)
      g->useLoc = l;
    g->used = true;
  }
  return x;
}

// the function where there is one, otherwise the set
Expr* CParser::cxxFnNames(Ent* e, const Vec<CxxTmplArg>* expl, Sym s, const Loc& l) {
  const u32 fns = e->overloads ? e->overloads->n : 0, tmpls = e->ftmpls ? e->ftmpls->n : 0;
  if (fns == 1 && !tmpls)
    return cxxFnName((*e->overloads)[0], l);
  if (expl) {
    CxxFunc* one = nullptr;
    u32 found = 0;
    const Vec<Expr*> none;
    for (u32 i = 0; i < tmpls; i++) {
      Vec<CxxTmplArg> as;
      if (cxxDeduceFuncTmpl((*e->ftmpls)[i], *expl, none, as, types.tvoid))
        if (CxxFunc* f = instantiateFuncTmpl((*e->ftmpls)[i], as, l, tmpls > 1, true)) {
          found += !one || one->fn != f->fn;
          one = !one || f->bodyTok || f->defined ? f : one;
        }
    }
    if (found == 1)
      return cxxFnName(one, l);
  }
  Expr* x = mk(EK::Name, types.tvoid, l);
  x->sym = s;
  fnSets.push(makePair(x, FnSet{e, expl}));
  return x;
}

CxxFunc* CParser::cxxFromSet(const FnSet& set, Type* t, const Loc& l) {
  t = t->unqual();
  const MemberPtrInfo* mi = findMemberPtr(t);
  Type* ft = mi ? mi->elem : t;
  if (isFnType(ft))
    ft = ft->elem;
  if (ft->kind != Type::Fn)
    return nullptr;
  auto fits = [&](const CxxFunc* f) {
    return (f->member == MK_METHOD) == (mi != nullptr) && cxxComposite(fnTy(f), ft, false) == ft;
  };
  if (set.e->overloads && !set.expl)
    for (CxxFunc* f : *set.e->overloads)
      if (fits(f))
        return f;
  CxxFunc* best = nullptr;
  const Vec<CxxTmplArg> none;
  const Vec<Expr*> noArgs;
  for (u32 i = 0; set.e->ftmpls && i < set.e->ftmpls->n; i++) {
    CxxFuncTmpl* tm = (*set.e->ftmpls)[i];
    Vec<CxxTmplArg> as;
    CxxFunc* f = cxxDeduceFuncTmpl(tm, set.expl ? *set.expl : none, noArgs, as, ft) ? instantiateFuncTmpl(tm, as, l, true, true)
                                                                                    : nullptr;
    if (f && fits(f) && (!best || cxxOrder(tm, best->tmpl, ft->params.n) < 0 || (f->fn == best->fn && f->bodyTok)))
      best = f;
  }
  return best;
}

// e with the function that t selects from an overloaded name
Expr* CParser::cxxChosen(Expr* e, Type* t) {
  const FnSet* set = fnSetOf(e);
  if (!set)
    return e;
  CxxFunc* f = cxxFromSet(*set, t, e->loc);
  if (!f)
    cError(e->loc, "no function '%s' has the type %s", S(e->sym), tn(t));
  Expr* x = cxxFnName(f, e->loc);
  return f->member == MK_METHOD ? cxxMemberFnPtr(f, e->loc) : x;
}

// [dcl.init]: the object of d at objPtr as in d x = e;
void CParser::cxxCopyConstruct(CStruct* d, Expr* objPtr, Expr* e, const Loc& l, Vec<Stmt*>& out) {
  CxxFunc* ctor = nullptr;
  Type* f = e->ty->unqual();
  if (!cxxPlain(d) && (f->kind != Type::Struct || !isBaseOf(d, (CStruct*)f->sd))) {
    CxxParam p;
    p.ty = d->ty;
    Conv c = cxxUserConv(e, isLval(e), e->cConst, p);
    if (!c.conv)
      cError(l, "cannot convert %s to %s", tn(f), tn(d->ty));
    if (c.conv->member == MK_CTOR)
      ctor = c.conv;
    else
      e = cxxTryConvOp(e, d->ty, false, l);
  }
  Vec<Expr*> args;
  args.push(e);
  cxxConstruct(d, objPtr, args, l, out, false, false, nullptr, ctor);
}

// --- which of two templates is more specialized ([temp.func.order], [temp.spec.partial.order]) ---

static const i64 uniqueValue = 0x5a17c0;  // no array too large

Type* CParser::cxxUniqueClass(Sym name, u32 uniq, CxxScope* parent) {
  CStruct* c = A.make<CStruct>();
  c->name = name;
  c->state = 2;
  c->uniq = uniq;
  c->scope = A.make<CxxScope>();
  c->scope->name = name;
  c->scope->isClass = true;
  c->scope->cls = c;
  c->scope->parent = parent ? parent : globalNs;
  Type* t = A.make<Type>();
  t->kind = Type::Struct;
  t->sd = c;
  c->ty = t;
  return t;
}

// the member s of a type sc that depends on template parameters
Ent* CParser::cxxDepMember(CxxScope* sc, Sym s, bool tmpl) {
  Ent* e = A.make<Ent>();
  if (tmpl) {
    e->k = Ent::ClassTmpl;
    e->ctmpl = A.make<CxxClassTmpl>();
    e->ctmpl->name = s;
    e->ctmpl->scope = sc;
    e->ctmpl->uniq = CStruct::UniqMember;
  } else {
    e->k = Ent::Typedef;
    e->ty = cxxUniqueClass(s, CStruct::UniqMember, sc);
  }
  sc->setEnt(s, e);
  return e;
}

// a type or value no other one is equal to, in place of the template parameter p
CxxTmplArg CParser::cxxUnique(const CxxTmplParam& p, u32 i) {
  CxxTmplArg a;
  a.isType = p.isType;
  StrBuf name;
  if (depSig) {
    mangleParam(name, i + 1);
  } else {
    i = 2 * i + p.isPack;
    while (uniqueTys.n <= i)
      uniqueTys.push(cxxUniqueClass(strtab.internf("$%u", uniqueTys.n)));
  }
  if (!p.isType) {
    a.val = depSig ? cxxDepVal(name.intern()) : uniqueValue + i;
    // a type that holds the value, whose own type may be narrow (bool)
    a.valTy = depSig ? tdep : p.valTy && p.valTy->kind != Type::Void && p.valTy->size() >= 4 ? p.valTy
                                                                                             : types.ti32;
    return a;
  }
  a.ty = depSig ? cxxDepType(name.intern(), i + 1) : uniqueTys[i];
  if (p.isTmplTmpl) {
    CxxClassTmpl* ct = A.make<CxxClassTmpl>();
    ct->name = ((CStruct*)a.ty->sd)->name;
    ct->scope = globalNs;
    if (depSig) {
      ct->uniq = i + 1;
    } else {
      CxxTmplParam any;
      any.isPack = true;
      ct->params.push(any);
    }
    a.tmplEnt = A.make<Ent>();
    a.tmplEnt->k = Ent::ClassTmpl;
    a.tmplEnt->ctmpl = ct;
  }
  return a;
}

// --- a function template's own signature, which its functions' names have (Itanium C++ ABI 5.1.5) ---

Type* CParser::cxxDepType(Sym key, u32 uniq, Type* dots) {
  if (Type* t = depTys.find(key))
    return t;
  Type* t = cxxUniqueClass(key, uniq);
  ((CStruct*)t->sd)->dots = dots;
  depTys.set(key, t);
  return t;
}

Type* CParser::cxxDots(Type* t) {
  StrBuf key;
  key.put("Dp");
  mangleType(key, t);
  return cxxDepType(key.intern(), CStruct::UniqDots, t);
}

i64 CParser::cxxDepVal(Sym text) {
  u32 i = 0;
  while (i < depVals.n && depVals[i] != text)
    i++;
  if (i == depVals.n)
    depVals.push(text);
  return i;
}

bool CParser::cxxDependent(const Type* t) const {
  for (; t; t = t->elem) {
    if (t->kind == Type::Struct)
      return ((const CStruct*)t->sd)->uniq != 0;
    if (t->kind == Type::Array && t->len >= depLen)
      return true;
    if (const MemberPtrInfo* mi = findMemberPtr((Type*)t))
      return (mi->cls && mi->cls->uniq) || cxxDependent(mi->elem);
    if (t->kind == Type::Fn)
      for (const Type* p : t->params)
        if (cxxDependent(p))
          return true;
  }
  return false;
}

bool CParser::cxxDependent(const CxxTmplArg& a) const {
  if (a.isPack) {
    for (u32 i = 0; a.packElems && i < a.packElems->n; i++)
      if (cxxDependent((*a.packElems)[i]))
        return true;
    return false;
  }
  if (a.tmplEnt)
    return a.tmplEnt->ctmpl && a.tmplEnt->ctmpl->uniq;
  return a.isType ? cxxDependent(a.ty) : a.valTy == tdep;
}

// the expression of the tokens as a vendor extended one, parameters by number; dep: whether it depends on them
Sym CParser::cxxDepText(u32 s, u32 e, bool& dep) {
  StrBuf b;
  for (u32 i = s; i < e; i++) {
    if (i > s)
      b.put('.');
    Ent* n = toks[i].k == T_IDENT && toks[i ? i - 1 : 0].k != C_DCOLON ? cxxLookupName(toks[i].s) : nullptr;
    if (n && n->isTmplParam) {
      CxxTmplArg a;
      a.isPack = n->k == Ent::Pack;
      a.packElems = n->packElems;
      a.isType = n->k != Ent::Enum;
      a.ty = n->ty;
      a.cnst = n->cnst;
      a.isRef = n->isRef;
      a.isRvalRef = n->isRvalRef;
      a.val = n->val;
      a.valTy = n->ty;
      if (!a.isType && n->arg)
        a = *n->arg;
      a.tmplEnt = n->k == Ent::ClassTmpl || n->k == Ent::AliasTmpl ? n : nullptr;
      dep |= cxxDependent(a);
      if (s + 1 == e && a.valTy == tdep && !a.isType)
        return depVals[(u32)a.val];
      mangleTmplArgOne(b, a, nullptr);
      continue;
    }
    dep |= n && n->k == Ent::Var_ && cxxDependent(n->ty);
    for (char c : std::string_view(S(toks[i].s)))
      if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_')
        b.put(c);
      else
        b.put('$').put("0123456789abcdef"[(u8)c >> 4]).put("0123456789abcdef"[c & 15]);
  }
  StrBuf x;
  x.put('u');
  mangleNamePart(x, b.c_str());
  return x.put('E').intern();
}

// the value argument from here to e where it depends on parameters
bool CParser::cxxDepArg(u32 e, CxxTmplArg& a, bool dots) {
  bool dep = false;
  Sym text = cxxDepText(at, e, dep);
  if (!dep)
    return false;
  a.isType = false;
  a.valTy = tdep;
  a.val = cxxDepVal(dots ? strtab.internf("sp%s", S(text)) : text);
  at = e;
  return true;
}

const CxxFunc* CParser::cxxTmplSig(CxxFuncTmpl* ft) {
  if (ft->sigDone || ft->isGenericLambda)
    return ft->sig;
  ft->sigDone = true;
  const bool saved = depSig;
  CxxFunc* cf = A.make<CxxFunc>();
  Vec<CxxTmplArg> autos;
  bool ok = sfinae([&] {
    depSig = true;
    unevalDepth++;
    curClass = ft->owner ? ft->owner : ft->friendClass;
    curNs = ft->scope;
    if (curClass)
      for (const auto& b : curClass->tmplBindings)
        cxxBindTmplArg(b.first, b.second, ft->loc);
    for (u32 i = 0; ft->outer && i < ft->outer->n; i++)
      cxxBindTmplArg((*ft->outer)[i].first, (*ft->outer)[i].second, ft->loc);
    cxxBindUnique(ft->params);
    at = ft->declTok;
    pendingGt = inTmplArg = false;
    Spec sp;
    Declor d;
    cxxTmplDeclor(ft, sp, d, ft->loc);
    cxxSetSig(cf, d);
  });
  if (ok) {
    ft->sig = cf;
  } else {
    bool dep = false;
    ft->sigText = cxxDepText(ft->declTok, ft->paramEndTok, dep);
  }
  depSig = saved;
  return ft->sig;
}

// whether a is an element of a unique pack, which no other parameter takes
bool CParser::cxxUniquePack(const CxxTmplArg& a) const {
  Type* t = a.ty;
  while (a.isType && t && (t->kind == Type::Ptr || t->kind == Type::Array) && t->elem)
    t = t->elem;
  for (u32 i = 1; i < uniqueTys.n; i += 2)
    if (a.isType ? t && t->unqual() == uniqueTys[i] : a.val == uniqueValue + i)
      return true;
  return false;
}

// binds the parameters to unique arguments, a pack to one
u32 CParser::cxxBindUnique(const Vec<CxxTmplParam>& params) {
  u32 mark = enter();
  for (u32 i = 0; i < params.n; i++) {
    CxxTmplArg a = cxxUnique(params[i], i);
    if (params[i].isPack) {
      CxxTmplArg pk;
      pk.isType = a.isType;
      pk.isPack = true;
      pk.packElems = A.make<Vec<CxxTmplArg>>();
      pk.packElems->push(a);
      a = pk;
    }
    if (params[i].name)
      cxxBindTmplArg(params[i].name, a, params[i].loc);
  }
  return mark;
}

// [temp.over.link]: whether f and g have equivalent parameters
bool CParser::cxxSameParams(const CxxFuncTmpl* f, const CxxFuncTmpl* g) {
  for (u32 i = 0; i < f->params.n; i++)
    if (f->params[i].isType != g->params[i].isType || f->params[i].isPack != g->params[i].isPack)
      return false;
  Vec<Pair<u32, u32>> ps, qs;
  bool fVar = false, gVar = false;
  cxxParamPats(f->paramStartTok, f->paramEndTok, ps, fVar);
  cxxParamPats(g->paramStartTok, g->paramEndTok, qs, gVar);
  if (ps.n != qs.n || fVar != gVar)
    return false;
  for (u32 k = 0; k < ps.n; k++) {
    CxxTmplArg a, b;
    if (!cxxPackEnd(ps[k].first, ps[k].second) != !cxxPackEnd(qs[k].first, qs[k].second))
      return false;
    // (a type that the unique arguments do not have is compared by its reference only)
    if (cxxUniqueParam(f, ps, k, a) && cxxUniqueParam(g, qs, k, b)) {
      a.cnst &= a.isRef;
      b.cnst &= b.isRef;
      if (!cxxTmplArgEq(a, b))
        return false;
    } else if (cxxDeclRef(cxxDeclStart(ps[k].first, ps[k].second), ps[k].second) !=
               cxxDeclRef(cxxDeclStart(qs[k].first, qs[k].second), qs[k].second)) {
      return false;
    }
  }
  return true;
}

// binds the arguments of f's class, a pack to its element elem
u32 CParser::cxxBindOwner(const CxxFuncTmpl* f, u32 elem) {
  u32 mark = enter();
  const CStruct* c = f->owner ? f->owner : f->friendClass;
  for (const CxxBinds* bs : {c ? &c->tmplBindings : nullptr, f->outer})
    for (u32 i = 0; bs && i < bs->n; i++) {
      const auto& b = (*bs)[i];
      const Vec<CxxTmplArg>* es = b.second.isPack ? b.second.packElems : nullptr;
      cxxBindTmplArg(b.first, es && elem < es->n ? (*es)[elem] : b.second, f->loc);
    }
  return mark;
}

// whether the expansion p of f's parameters is of a pack of its class, with n elements
bool CParser::cxxClassPack(const CxxFuncTmpl* f, const Pair<u32, u32>& p, u32& n) const {
  const CStruct* c = f->owner ? f->owner : f->friendClass;
  bool found = false;
  for (u32 t = p.first; t < p.second; t++) {
    if (toks[t].k != T_IDENT)
      continue;
    if (i32 i = cxxFindTmplParam(toks[t].s, f->params); i >= 0 && f->params[(u32)i].isPack)
      return false;
    for (const CxxBinds* bs : {c ? &c->tmplBindings : nullptr, f->outer})
      for (u32 i = 0; bs && i < bs->n; i++)
        if (const auto& b = (*bs)[i]; b.first == toks[t].s && b.second.isPack) {
          found = true;
          n = b.second.packElems ? b.second.packElems->n : 0;
        }
  }
  return found;
}

// f's parameter k of the unique arguments; null where it cannot be formed
bool CParser::cxxUniqueParam(const CxxFuncTmpl* f, const Vec<Pair<u32, u32>>& ps, u32 k, CxxTmplArg& out, u32 elem) {
  u32 outer = cxxBindOwner(f, elem);
  u32 mark = cxxBindUnique(f->params), dots = cxxPackEnd(ps[k].first, ps[k].second);
  Type* t = nullptr;
  bool isRef = false, cnst = false, rval = false;
  CStruct* savedCls = curClass;
  curClass = f->owner ? f->owner : f->friendClass;
  bool ok = sfinaeTypeName(ps[k].first, f->scope, &t, &isRef, &cnst, &rval, dots ? TypeId : ParamDecl);
  curClass = savedCls;
  leave(mark);
  leave(outer);
  out.isType = true;
  out.ty = t;
  out.isRef = isRef;
  out.isRvalRef = rval;
  out.cnst = cnst;
  return ok && t;
}

i32 CParser::cxxOrder(CxxFuncTmpl* f, CxxFuncTmpl* g, u32 args) {
  if (f == g || f->isGenericLambda || g->isGenericLambda)
    return 0;
  Vec<Pair<u32, u32>> ps[2];
  CxxFuncTmpl* ts[2] = {f, g};
  bool isVar = false;
  u32 dots[2], fixed[2];
  for (u32 i = 0; i < 2; i++) {
    cxxParamPats(ts[i]->paramStartTok, ts[i]->paramEndTok, ps[i], isVar);
    dots[i] = ps[i].n ? cxxPackEnd(ps[i].back().first, ps[i].back().second) : 0;
    fixed[i] = ps[i].n - (dots[i] != 0);
    if (u32 n; dots[i] && cxxClassPack(ts[i], ps[i].back(), n)) {
      fixed[i] = args;
      ps[i].back().second = dots[i];
      dots[i] = 0;
    }
  }
  auto at = [&](u32 i, u32 k) { return k < ps[i].n ? k : ps[i].n - 1; };
  // ok[i]: the parameters of ts[1 - i] deduced from those of ts[i]
  bool ok[2] = {true, true};
  for (u32 i = 0; i < 2; i++) {
    const u32 o = 1 - i;
    Vec<bool> bound;
    Vec<CxxTmplArg> deduced;
    bound.resize(ts[o]->params.n);
    deduced.resize(ts[o]->params.n);
    TmplDeduct d{ts[o]->params, bound, deduced, ts[o]->scope, TmplDeduct::Params};
    Vec<CxxTmplArg> rest;
    for (u32 k = 0; ok[i] && k < args; k++) {
      bool pack = k >= fixed[i], intoPack = k >= fixed[o];
      if ((pack && !dots[i]) || (intoPack && !dots[o]))
        break;
      CxxTmplArg a;
      const u32 from = pack ? fixed[i] : at(i, k), to = intoPack ? fixed[o] : at(o, k);
      bool formed = cxxUniqueParam(ts[i], ps[i], from, a, k - from);
      const Pair<u32, u32>& p = ps[o][to];
      if (pack && !intoPack) {
        ok[i] = false;
        break;
      }
      if (!formed)
        continue;
      // (a type that depends on the parameters without deducing one is like no other)
      const Pair<u32, u32>& q = ps[i][from];
      const Vec<CxxTmplParam>& qs = ts[i]->params;
      bool dep = false;
      for (u32 t = q.first; t < q.second; t++)
        dep |= toks[t].k == T_IDENT && cxxFindTmplParam(toks[t].s, qs) >= 0;
      if (dep && !cxxDeduces(q.first, q.second, qs, nullptr, ts[i]->scope))
        a.ty = cxxUnique(CxxTmplParam(), qs.n + k).ty;
      Type* t = types.unconst(a.ty)->unqual();
      if (u32 ref = cxxDeclRef(cxxDeclStart(p.first, p.second), intoPack ? dots[o] : p.second))
        t = types.ref(t, ref == 2);
      if (!intoPack) {
        u32 mark = cxxBindOwner(ts[o], k - to);
        ok[i] = cxxMatchType(p.first, cxxFindTop(T_ASSIGN, p.first, p.second), t, d, false, true);
        leave(mark);
        continue;
      }
      part(a, t);
      rest.push(a);
      if (pack)
        break;
    }
    if (ok[i] && rest.n)
      ok[i] = cxxMatchPack(ps[o].back().first, dots[o], rest, 0, d, true, false);
  }
  if (ok[0] != ok[1])
    return ok[0] ? -1 : 1;
  if (!ok[0])
    return 0;
  // [temp.deduct.partial]/9: of two references
  i32 r = 0;
  for (u32 k = 0; k < args && k < fixed[0] && k < fixed[1]; k++) {
    CxxTmplArg a, b;
    if (!cxxUniqueParam(f, ps[0], at(0, k), a, k - at(0, k)) || !cxxUniqueParam(g, ps[1], at(1, k), b, k - at(1, k)) || !a.isRef || !b.isRef)
      continue;
    i32 c = a.isRvalRef != b.isRvalRef ? (b.isRvalRef ? -1 : 1) : (i32)b.cnst - (i32)a.cnst;
    if (r && c && r != c)
      return 0;
    r = c ? c : r;
  }
  if (r)
    return r;
  if (!dots[0] != !dots[1])
    return dots[1] ? -1 : 1;
  return cxxCmpConstraints(&f->params, f->reqTok, f->scope, &g->params, g->reqTok, g->scope);
}

// the same for the partial specializations with the arguments at the '<' as and bs
void CParser::cxxFillDefaults(const Vec<CxxTmplParam>& primary, CxxScope* scope, Vec<CxxTmplArg>& as) {
  while (as.n < primary.n && primary[as.n].defStart)
    as.push(cxxEvalTmplDefault(primary[as.n], primary, as, scope));
}

// the arguments of a specialization against args, those it leaves out are the default ones
bool CParser::cxxMatchSpecArgs(const CxxSpec& s, const Vec<CxxTmplParam>& primary, const Vec<CxxTmplArg>& args,
                               TmplDeduct& d) {
  Vec<Pair<u32, u32>> pats;
  cxxSplitAngleArgs(s.specArgsStart, pats);
  Vec<CxxTmplArg> given, all;
  const bool dots = pats.n && cxxPackEnd(pats.back().first, pats.back().second);
  const u32 n = pats.n;
  for (u32 i = 0; i < args.n && (dots || i < n); i++) {
    all.push(args[i]);
    if (!args[i].isType || !args[i].ty || args[i].ty != tunformed) {
      given.push(args[i]);
      continue;
    }
    // says nothing where the pattern is not deduced
    const Pair<u32, u32> p = pats[given.n];
    if (dots || cxxDeduces(p.first, p.second, s.params, nullptr, d.scope))
      return false;
    pats.erase(given.n);
  }
  // patterns read before what they use was deduced are compared then
  const u32 later = lateMatches;
  if (!cxxMatchArgs(pats, given, d, false) || (later != lateMatches && !cxxMatchArgs(pats, given, d, false)))
    return false;
  if (all.n < args.n)
    cxxFillDefaults(primary, d.scope, all);
  for (u32 i = n; !dots && i < args.n; i++)
    if (i >= all.n || !cxxTmplArgEq(all[i], args[i]))
      return false;
  return true;
}

// the arguments of s one by one, tunformed for a type that cannot be formed with unique arguments
bool CParser::cxxSpecArgsEach(const CxxSpec& s, const Vec<CxxTmplParam>& primary, CxxScope* scope, Vec<CxxTmplArg>& out) {
  Vec<Pair<u32, u32>> pats;
  cxxSplitAngleArgs(s.specArgsStart, pats);
  out.clear();
  for (u32 i = 0; i < pats.n; i++) {
    const CxxTmplParam& p = primary[std::min(i, primary.n - 1)];
    if (p.isTmplTmpl || cxxPackEnd(pats[i].first, pats[i].second))
      return false;
    CxxTmplArg a;
    if (!p.isType && !tryEvalNonTypePattern(pats[i].first, scope, a))
      return false;
    if (p.isType && !sfinaeTypeName(pats[i].first, scope, &a.ty, &a.isRef, &a.cnst, &a.isRvalRef)) {
      a = CxxTmplArg();
      a.ty = tunformed = cxxDepType(strtab.intern("?"), CStruct::UniqText);
    }
    out.push(a);
  }
  return true;
}

i32 CParser::cxxOrderSpecs(const CxxSpec& a, const CxxSpec& b, const Vec<CxxTmplParam>& primary, CxxScope* scope) {
  const CxxSpec* ss[2] = {&a, &b};
  bool ok[2];
  for (u32 i = 0; i < 2; i++) {
    const CxxSpec &from = *ss[i], &to = *ss[1 - i];
    Vec<CxxTmplArg> args, deduced;
    u32 mark = cxxBindUnique(from.params);
    ok[i] = sfinae([&] {
      curNs = scope;
      at = from.specArgsStart;
      pendingGt = inTmplArg = false;
      parseTemplateArgs(args, &primary);
    });
    if (!ok[i])
      ok[i] = cxxSpecArgsEach(from, primary, scope, args);
    leave(mark);
    ok[i] = ok[i] && sfinae([&] { cxxFillDefaults(primary, scope, args); });
    Vec<bool> bound;
    bound.resize(to.params.n);
    deduced.resize(to.params.n);
    TmplDeduct d{to.params, bound, deduced, scope, TmplDeduct::Args};
    ok[i] = ok[i] && cxxMatchSpecArgs(to, primary, args, d);
  }
  if (ok[0] != ok[1])
    return ok[0] ? -1 : 1;
  return ok[0] ? cxxCmpConstraints(&a.params, a.reqTok, scope, &b.params, b.reqTok, scope) : 0;
}

bool CParser::cxxMatchSpec(CxxSpec& s, const Vec<CxxTmplParam>& primary, CxxScope* scope, const Vec<CxxTmplArg>& args,
                           Sym key, CxxBinds& binds) {
  if (!s.params.n) {
    if (s.keyOpen)  // for a class in its arguments, which it cannot be
      return false;
    if (!s.fullSpecKey) {
      SaveVal<bool> open(s.keyOpen, true);
      TokPos saved = savePos();
      CxxScope* savedNs = curNs;
      curNs = scope;
      at = s.specArgsStart;
      pendingGt = false;
      Vec<CxxTmplArg> as;
      parseTemplateArgs(as, &primary);
      curNs = savedNs;
      restorePos(saved);
      cxxFillDefaults(primary, scope, as);
      s.fullSpecKey = mangleTmplArgs(as);
    }
    return s.fullSpecKey == key;
  }
  Vec<bool> bound;
  Vec<CxxTmplArg> deduced;
  bound.resize(s.params.n);
  deduced.resize(s.params.n);
  TmplDeduct d{s.params, bound, deduced, scope};
  if (!cxxMatchSpecArgs(s, primary, args, d))
    return false;
  for (u32 i = 0; i < s.params.n; i++) {
    if (!bound[i] && !s.params[i].isPack)
      return false;
    deduced[i].isPack |= s.params[i].isPack;
    if (s.params[i].isPack && !deduced[i].packElems)
      deduced[i].packElems = A.make<Vec<CxxTmplArg>>();
  }
  if ((s.reqTok && !cxxEvalRequiresClause(s.reqTok, scope, &s.params, &deduced, s.loc)) ||
      !cxxCheckParamConcepts(s.params, deduced, scope, s.loc))
    return false;
  for (u32 i = 0; i < s.params.n; i++)
    binds.push(makePair(s.params[i].name, deduced[i]));
  return true;
}

// --- which of two constraints subsumes the other ([temp.constr.order]) ---

// the tokens [s, e) as text, the names in map replaced
void CParser::cxxTokText(u32 s, u32 e, const Vec<Pair<Sym, Sym>>& map, StrBuf& t) const {
  for (; s < e; s++) {
    if (toks[s].k != T_IDENT && toks[s].k != C_NUM) {
      t.put(" #").putU64(toks[s].k);
      continue;
    }
    Sym n = toks[s].s;
    for (const auto& m : map)
      if (toks[s].k == T_IDENT && m.first == n) {
        n = m.second;
        break;
      }
    if (n == toks[s].s)
      t.put(' ');
    t.put(S(n));
  }
}

// the normal form of the constraint in [s, e) ([temp.constr.normal]), its node in out
u32 CParser::cxxNormal(u32 s, u32 e, const Vec<Pair<Sym, Sym>>& map, Vec<Constraint>& out) {
  while (toks[s].k == T_LPAREN && skipGroup(s) == e) {
    s++;
    e--;
  }
  for (u16 op : {(u16)T_OROR, (u16)T_ANDAND})
    if (u32 c = cxxFindTop(op, s, e); c < e) {
      u32 l = cxxNormal(s, c, map, out), r = cxxNormal(c + 1, e, map, out);
      out.push(Constraint{op, l, r, 0});
      return out.n - 1;
    }
  if (toks[s].k == T_IDENT && !kwAt(s) && skipQualified(s) == e) {
    u32 last = s;
    CxxScope* sc = nullptr;
    while (toks[last + 1].k == C_DCOLON) {
      sc = sc ? cxxLookupScopeIn(sc, toks[last].s) : cxxLookupScope(toks[last].s);
      last += 2;
    }
    Ent* c = nullptr;
    {
      SaveVal<u32> look(lookAt, last);
      c = sc ? cxxLookupInScope(sc, toks[last].s, false) : cxxLookupName(toks[last].s);
    }
    if (c && c->k == Ent::VarTmpl && c->vtmpl && !c->vtmpl->typeTok) {
      Vec<Pair<u32, u32>> args;
      cxxSplitAngleArgs(last + 1, args);
      Vec<Sym> texts;
      for (const auto& a : args) {
        StrBuf t;
        cxxTokText(a.first, a.second, map, t);
        texts.push(t.intern());
      }
      return cxxNormalConcept(c->vtmpl, texts, out);
    }
  }
  // atomic: the same expression with the same parameter mapping
  StrBuf id;
  id.putU64(s);
  for (u32 t = s; t < e; t++)
    if (toks[t].k == T_IDENT)
      for (const auto& m : map)
        if (m.first == toks[t].s)
          cxxTokText(t, t + 1, map, id);
  out.push(Constraint{0, 0, 0, id.intern()});
  return out.n - 1;
}

u32 CParser::cxxNormalConcept(CxxVarTmpl* c, const Vec<Sym>& args, Vec<Constraint>& out) {
  Vec<Pair<Sym, Sym>> map;
  for (u32 i = 0; i < c->params.n && i < args.n; i++) {
    StrBuf t;
    t.put(S(args[i]));
    for (u32 k = i + 1; c->params[i].isPack && k < args.n; k++)
      t.put(S(args[k]));
    map.push(makePair(c->params[i].name, t.intern()));
  }
  CxxScope* savedNs = curNs;
  curNs = c->scope;
  u32 r = cxxNormal(c->initTok, cxxFindTop(T_SEMI, c->initTok, toks.n), map, out);
  curNs = savedNs;
  return r;
}

// whether q holds wherever all of todo and the atoms known do
static bool implies(const Vec<Constraint>& cs, Vec<u32>& todo, Vec<Sym>& known, u32 q) {
  if (!todo.n) {
    auto holds = [&](auto& self, u32 i) -> bool {
      const Constraint& c = cs[i];
      if (c.op)
        return c.op == T_ANDAND ? self(self, c.l) && self(self, c.r) : self(self, c.l) || self(self, c.r);
      for (Sym s : known)
        if (s == c.atom)
          return true;
      return false;
    };
    return holds(holds, q);
  }
  u32 i = todo.back(), n = todo.n, nk = known.n;
  const Constraint c = cs[i];
  todo.pop();
  bool ok = true;
  for (u32 side = 0; ok && side < (c.op == T_OROR ? 2 : 1); side++) {
    if (!c.op)
      known.push(c.atom);
    else
      todo.push(side ? c.r : c.l);
    if (c.op == T_ANDAND)
      todo.push(c.r);
    ok = implies(cs, todo, known, q);
    known.resize(nk);
    todo.resize(n - 1);
  }
  todo.push(i);
  return ok;
}

// below 0 where a's constraints, those of its parameters and its requires-clause, are the stronger ones
i32 CParser::cxxCmpConstraints(const Vec<CxxTmplParam>* pa, u32 ra, CxxScope* sa, const Vec<CxxTmplParam>* pb, u32 rb, CxxScope* sb) {
  Vec<Constraint> cs;
  // names mean what they do at the declaration
  auto normal = [&](const Vec<CxxTmplParam>* ps, u32 req, CxxScope* scope) {
    Vec<Pair<Sym, Sym>> map;
    u32 all = 0;
    CxxScope* savedNs = curNs;
    const u32 mark = cxxEnter(scope);
    curNs = scope;
    auto add = [&](u32 c) {
      if (all)
        cs.push(Constraint{T_ANDAND, all - 1, c, 0});
      all = cs.n;
    };
    for (u32 i = 0; ps && i < ps->n; i++)
      if ((*ps)[i].name)
        map.push(makePair((*ps)[i].name, strtab.internf("$%u", i)));
    for (u32 i = 0; ps && i < ps->n; i++)
      if (const CxxTmplParam& p = (*ps)[i]; p.conceptTmpl) {
        Vec<Sym> args;
        args.push(strtab.internf(" $%u", i));
        Vec<Pair<u32, u32>> more;
        if (p.conceptArgsStart)
          cxxSplitAngleArgs(p.conceptArgsStart, more);
        for (const auto& a : more) {
          StrBuf t;
          cxxTokText(a.first, a.second, map, t);
          args.push(t.intern());
        }
        add(cxxNormalConcept(p.conceptTmpl, args, cs));
      }
    if (req) {
      TokPos sv = savePos();
      at = req - 1;
      cxxSkipRequiresClause();
      u32 e = at;
      restorePos(sv);
      add(cxxNormal(req, e, map, cs));
    }
    leave(mark);
    curNs = savedNs;
    return all;
  };
  u32 a = normal(pa, ra, sa), b = normal(pb, rb, sb);
  if (!a || !b)
    return a ? -1 : b ? 1
                      : 0;
  auto subsumes = [&](u32 x, u32 y) {
    Vec<u32> todo;
    Vec<Sym> known;
    todo.push(x - 1);
    return implies(cs, todo, known, y - 1);
  };
  return (i32)subsumes(b, a) - (i32)subsumes(a, b);
}

// --- operators ([over.match.oper]) ---

// the operand of a built-in operator x becomes; a class by its one conversion to a scalar
CParser::Conv CParser::cxxBuiltinOperand(Expr* x, bool cond) {
  Conv c;
  Type* t = x->ty->unqual();
  if (t->kind == Type::Struct && !findMemberPtr(t)) {
    Vec<CxxFunc*> fns;
    Conv obj;
    cxxConvFns((CStruct*)t->sd, types.tbool, fns, x->loc);
    for (CxxFunc* f : fns) {
      Type* r = f->retTy->kind == Type::Array ? types.ptr(full(f->retTy->elem, f->retConst)) : f->retTy->unqual();
      Conv o = cxxObjConv(f, t, isLval(x), x->cConst, x->ty->vol);
      if (!isScalar(r) || (f->isExplicit && !(cond && r->kind == Type::Bool)) || !o.kind)
        continue;
      if (c.conv) {
        i32 order = cxxCmpConv(o, obj);
        if ((c.from != r && !(isPtr(c.from) && isPtr(r))) || !order)
          return Conv();
        if (order > 0)
          continue;
      }
      obj = o;
      c.kind = Conv::User;
      c.conv = f;
      c.from = r;
      c.to = promoted(r);
    }
    return c;
  }
  if (!isScalar(t) && !findMemberPtr(t) && t->kind != Type::Array && !isFnType(t))
    return c;
  c.kind = Conv::Std;
  c.from = t;
  c.to = isScalar(t) ? promoted(t) : t;
  c.rank = c.to == t ? Conv::Exact : Conv::Promotion;
  return c;
}

// a class as the scalar that its conversion function gives, others as they are
Expr* CParser::cxxScalarOf(Expr* e) {
  if (e->ty->kind != Type::Struct || findMemberPtr(e->ty))
    return e;
  const Conv c = cxxBuiltinOperand(e, false);
  Expr* v = c.conv ? cxxTryConvOp(e, c.from, false, e->loc) : nullptr;
  return v ? v : e;
}

// the call of the best declared operator, also through == and <=> by the C++20
// rules; null for the built-in one, class operands are then converted
Expr* CParser::cxxOperator(const char* name, Expr** ops, u32 n, const Loc& l, u16 op, bool post) {
  if (!cxx)
    return nullptr;
  bool cls = false, en = false;
  for (u32 i = 0; i < n; i++) {
    cls |= ops[i]->ty->kind == Type::Struct && !findMemberPtr(ops[i]->ty);
    en |= ops[i]->ty->ed != nullptr;
    if (isBraces(ops[i]))
      cxxListElems(ops[i]);
    if (ops[i]->ty->kind == Type::Struct)
      cxxComplete((CStruct*)ops[i]->ty->sd, l);
  }
  if (!cls && !en)
    return nullptr;
  Vec<CxxMatch> v;
  Vec<CxxTmplArg> none;
  // the candidates of the operator o for x and, with two operands, y
  auto collect = [&](const char* o, Expr* x, Expr* y, u8 rev) {
    Sym s = strtab.intern(o);
    Vec<Expr*> args;
    args.push(x);
    if (y)
      args.push(y);
    if (post)
      args.push(num(0, tint, l));
    for (u32 member = 0; member < 2; member++) {
      Vec<CxxFunc*> fns;
      Vec<CxxFuncTmpl*> tmpls;
      Vec<Expr*> as;
      Vec<bool> lv, cs;
      if (member && x->ty->kind != Type::Struct)
        break;
      if (member)
        cxxCollectMethods((CStruct*)x->ty->sd, s, fns, &tmpls);
      else
        cxxCollectFreeOps(s, x->ty, y ? y->ty : nullptr, fns, &tmpls);
      for (u32 i = member; i < args.n; i++) {
        as.push(args[i]);
        lv.push(isLval(args[i]));
        cs.push((bool)args[i]->cConst);
      }
      cxxAddInstances(tmpls, none, as, l, true, false, fns);
      for (CxxFunc* f : fns) {
        if (!member && !cls) {
          // [over.match.oper]/3.2: functions with a parameter of the enumeration
          bool of = false;
          for (const CxxParam& p : f->params)
            of |= p.ty->ed != nullptr;
          if (!of)
            continue;
        }
        Conv obj;
        if (member)
          obj = cxxObjConv(f, x->ty->unqual(), isLval(x), x->cConst, x->ty->vol);
        // [over.match.funcs]/4: of a base class, unless a using-declaration names it
        if (const CStruct* c = member ? (CStruct*)x->ty->sd : nullptr; c && obj.to && f->owner != c) {
          bool own = false;
          for (Sym u : c->usingNames)
            own |= u == s;
          if (!own) {
            obj.rank = Conv::Conversion;
            obj.to = full(f->isVolatileMethod ? volatOf(f->owner->ty) : f->owner->ty, f->isConstMethod);
          }
        }
        if (member && f->member == MK_STATIC)
          continue;
        u32 had = v.n;
        cxxAddMatch(f, as, lv, cs, member ? &obj : nullptr, false, v);
        if (v.n > had) {
          v.back().rev = rev;
          if (rev > 1 && v.back().seq.n == 2)
            std::swap(v.back().seq[0], v.back().seq[1]);
        }
      }
    }
  };
  Expr *a = ops[0], *b = n > 1 ? ops[1] : nullptr;
  bool rel = op == T_LT || op == T_LE || op == T_GT || op == T_GE;
  collect(name, a, b, 0);
  if (n > 1 && (cxxStd >= 2020 || !v.n)) {
    const char* other = op == T_EQ || op == T_NE ? "operator==" : rel || op == (Tok)C_SPACESHIP ? "operator<=>"
                                                                                                : nullptr;
    if (other) {
      if (op == T_NE || rel)
        collect(other, a, b, 1);
      collect(other, b, a, 2);
    }
  }
  if (!v.n && !cls)
    return nullptr;
  bool special = n == 1 && op == T_AMP, assigns = n > 1 && op >= T_PLUSEQ && std::string_view(name).back() == '=' && !rel && op != T_EQ && op != T_NE;
  if (op == T_COMMA)
    special = true;
  if (!special) {
    CxxMatch m;
    m.cf = nullptr;
    m.args = n;
    bool ok = true;
    for (u32 i = 0; ok && i < n; i++) {
      Conv c;
      if (!i && (assigns || post || (n == 1 && (op == C_INC || op == C_DEC))))
        c.kind = ops[i]->ty->kind == Type::Struct ? Conv::None : Conv::Std;
      else
        c = cxxBuiltinOperand(ops[i], op == T_BANG || op == T_ANDAND || op == T_OROR);
      ok = c.kind;
      m.seq.push(c);
    }
    // a scoped enumeration has only comparisons with itself
    for (u32 i = 0; i < n; i++)
      if (ops[i]->ty->ed && enumOf(ops[i]->ty)->scoped)
        ok = false;
    if (ok)
      v.push(std::move(m));
  }
  i32 best = cxxBest(v);
  if (best == -2) {
    // of a declared and the built-in one the declared
    if (v.back().cf)
      cError(l, "call to '%s' is ambiguous", name);
    v.pop();
    best = cxxBest(v);
    if (best == -2)
      cError(l, "call to '%s' is ambiguous", name);
  }
  if (best < 0)
    return nullptr;
  const CxxMatch& m = v[(u32)best];
  if (!m.cf) {
    for (u32 i = 0; i < n; i++)
      if (m.seq[i].conv)
        ops[i] = cxxTryConvOp(ops[i], m.seq[i].from, true, l);
    return nullptr;
  }
  Expr *x = m.rev > 1 ? b : a, *y = m.rev > 1 ? a : b;
  Vec<Expr*> args;
  Vec<Stmt*> pre;
  Expr* self = nullptr;
  if (m.cf->member == MK_METHOD) {
    Type* t = x->ty->unqual();
    self = isLval(x) ? addrOf(x, types.ptr(t)) : cxxBindRef(x, t, true, pre, l);
  } else {
    args.push(x);
  }
  if (y)
    args.push(y);
  if (post)
    args.push(num(0, tint, l));
  if (m.cf->tmpl && !m.cf->defined && (m.cf->bodyTok || m.cf->initListTok))
    cxxDefineAtEnd(m.cf);
  u8 rev = m.rev;
  Expr* r = cxxCallFunc(m.cf, self, args, l);
  if (pre.n)
    r = seq(pre, r);
  if (!rev)
    return r;
  if (op == T_NE)
    return unary(T_BANG, r, l);
  if (!rel && op != (Tok)C_SPACESHIP)
    return r;
  Expr* zero = num(0, tint, l);
  return rev > 1 ? binary((Tok)op, zero, r, l) : binary((Tok)op, r, zero, l);
}
// --- what may throw ([except.spec]) ---

// f, the implicit or defaulted function of c, by its bases and members
bool CParser::cxxNothrowMembers(CStruct* c, CxxFunc* CStruct::* f) {
  auto quiet = [&](Type* t) {
    while (t->kind == Type::Array)
      t = t->elem;
    if (t->kind != Type::Struct)
      return true;
    CStruct* s = (CStruct*)t->sd;
    if (!(s->*f) && f == &CStruct::moveCtor)
      return s->copyCtor ? cxxNothrow(s->copyCtor) : cxxNothrowMembers(s, f);
    if (!(s->*f) && f == &CStruct::moveAssign)
      return s->copyAssign ? cxxNothrow(s->copyAssign) : cxxNothrowMembers(s, f);
    return s->*f ? cxxNothrow(s->*f) : cxxNothrowMembers(s, f);
  };
  for (const CStruct::BaseSub& b : c->cxxBases)
    if (!quiet(b.base->ty))
      return false;
  for (const Member_& m : c->members) {
    if (f == &CStruct::defCtor && m.defInitTok && toks[m.defInitTok].k == T_ASSIGN) {
      bool ok = true;
      bool parsed = sfinae([&] {
        curClass = c;
        curNs = c->scope;
        at = m.defInitTok + 1;
        ok = k() == T_LBRACE || cxxQuiet([&] { assignment(); });
      });
      if (!parsed || !ok)
        return false;
      continue;
    }
    if (!m.isRef && !quiet(m.ty))
      return false;
  }
  return true;
}

bool CParser::cxxNothrow(const CxxFunc* cf) {
  CxxFunc* f = const_cast<CxxFunc*>(cf);
  if (f->nothrow)
    return f->nothrow == 2;
  f->nothrow = 2;  // within its own condition
  CStruct* c = f->owner;
  bool r = false;
  if (f->noexcTok) {
    CStruct* o = c ? c : f->friendClass;
    u32 mark = cxxEnter(o ? o->scope : f->scope, f->outer);
    for (const auto& b : f->tmplBindings)
      cxxBindTmplArg(b.first, b.second, f->loc);
    cxxBindParams(f->params, f->emptyPacks);
    CStruct* savedCls = curClass;
    curClass = c ? c : f->friendClass;
    Var* savedThis = thisVar;
    const bool savedThisConst = thisConst;
    if (c)
      cxxDeclThis(f->isConstMethod, f->isVolatileMethod);
    r = cxxEvalRequiresClause(f->noexcTok, f->scope, nullptr, nullptr, f->loc);
    curClass = savedCls;
    thisVar = savedThis;
    thisConst = savedThisConst;
    leave(mark);
  } else if (c && f == c->dtorFn) {
    r = cxxNothrowMembers(c, &CStruct::dtorFn);
  } else if (c && (f->isImplicit || f->isDefaulted)) {
    CxxFunc* CStruct::* const kinds[] = {&CStruct::defCtor, &CStruct::copyCtor, &CStruct::moveCtor, &CStruct::copyAssign, &CStruct::moveAssign};
    for (CxxFunc* CStruct::* k : kinds)
      if (c->*k == f)
        r = cxxNothrowMembers(c, k);
  }
  f->nothrow = 1 + r;
  return r;
}

// whether an object of the type to is initialized with args and destroyed without
bool CParser::cxxNothrowInit(const CxxTmplArg& to, Vec<Expr*>& args, const Loc& l) {
  bool quiet = false;
  return sfinae([&] {
           quiet = cxxQuiet([&] {
             Vec<Stmt*> pre;
             if (to.isRef)
               cxxBindRef(args[0], to.ty, to.cnst, pre, l, to.isRvalRef);
             else if (to.ty->kind == Type::Struct)
               cxxTempConstruct((CStruct*)to.ty->sd, args, l);
             else if (args.n)
               prvalue(args[0], to.ty);
           });
         }) &&
         quiet;
}

}  // namespace rivr_c
