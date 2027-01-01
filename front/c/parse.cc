// rivr - C/C++ front end (core C11/C++ parser, types, declarators and statements)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "parse_priv.h"
#include "comp/abi.h"

namespace rivr_c {

void CParser::cxxParseBaseList(CStruct* d) {
  do {
    u8 ba = d->isClass ? 2 : 0;
    bool dep = false;
    bool isVirt = acceptKey(K_virtual);
    if (acceptKey(K_public))
      ba = 0;
    else if (acceptKey(K_protected))
      ba = 1;
    else if (acceptKey(K_private))
      ba = 2;
    if (acceptKey(K_virtual))
      isVirt = true;
    Loc bl = loc();
    Type* baseTy = nullptr;
    auto one = [&] {
      if (acceptKey(K_decltype) || acceptKey(K___decltype)) {
        expect(T_LPAREN);
        unevalDepth++;
        baseTy = expr()->ty->plain();
        unevalDepth--;
        expect(T_RPAREN);
      } else {
        u32 after = 0;
        Ent* be = cxxLookupTypeAt(0, &after);
        if (be && be->ty)
          baseTy = be->ty->plain();
        at += after;
      }
      if (!baseTy || baseTy->kind != Type::Struct)
        cError(bl, "expected a base class name");
      CStruct* base = (CStruct*)baseTy->sd;
      if (base->tmpl && !complete(base->ty) && !base->instantiating)
        instantiateClassTmpl(base->tmpl, base->tmplArgs, bl, false);
      needComplete(base->ty, bl);
      if (base->isFinal)
        cError(bl, "cannot inherit from final class '%s'", S(base->name));
      CStruct::BaseSub bs;
      bs.base = base;
      bs.access = ba;
      bs.isVirtual = isVirt;
      bs.dep = dep;
      d->cxxBases.push(bs);
      if (!d->cxxBase) {
        d->cxxBase = base;
        d->baseAccess = ba;
      }
    };
    const u32 s = at, body = cxxFindTop(T_LBRACE, s, toks.n), e = cxxFindTop(T_COMMA, s, body);
    for (u32 i = s; i < e; i++) {
      const Ent* p = toks[i].k == T_IDENT ? get(names, toks[i].s) : nullptr;
      dep |= p && p->isTmplParam;
    }
    if (!cxxExpansion(e, one))
      one();
  } while (accept(T_COMMA));
  cxxCollectVbases(d);
}

u32 CParser::cxxEnter(const CxxScope* sc, const CxxBinds* outer) {
  u32 mark = enter();
  for (u32 i = undo.n, from = hidden.n ? hidden.back() : outerUndo; i-- > from;) {
    Undo u = undo[i];
    Vec<Ent*>& v = u.tag ? tags : names;
    undo.push(Undo{u.s, u.tag, v[u.s]});
    v[u.s] = u.old;
  }
  if (undo.n > mark)
    hidden.push(undo.n);
  blockUsedNs.push(makePair(depth, (CxxScope*)nullptr));  // hides the function's
  for (u32 i = 0; outer && i < outer->n; i++)
    cxxBindTmplArg((*outer)[i].first, (*outer)[i].second, {});
  auto bound = [&](const Vec<Ent*>& v, Sym s) { return get(v, s) && v[s]->isTmplParam && v[s]->depth == depth; };
  for (; sc; sc = sc->parent) {
    if (!sc->cls)
      continue;
    for (const auto& b : sc->cls->tmplBindings)
      if (!bound(names, b.first))
        cxxBindTmplArg(b.first, b.second, sc->cls->loc);
    if (!sc->cls->env)
      continue;
    for (CxxScope* u : sc->cls->envNs)
      blockUsedNs.push(makePair(depth, u));
    for (auto [s, e] : *sc->cls->env) {
      Vec<Ent*>& v = e->k == Ent::Tag ? tags : names;
      if (bound(v, s))
        continue;
      undo.push(Undo{s, e->k == Ent::Tag, v[s]});
      v[s] = e;
    }
    break;
  }
  return mark;
}

// e as the next element of the function parameter pack, null: which is empty
void CParser::cxxBindPack(Sym pack, Ent* e, const Loc& l) {
  Ent* vp = get(names, pack);
  if (!vp || vp->k != Ent::ValPack || vp->depth != depth) {
    vp = bind(pack, Ent::ValPack, types.tvoid, l);
    vp->isTmplParam = true;
    vp->valPack = A.make<Vec<Ent*>>();
  }
  if (e)
    vp->valPack->push(e);
}

void CParser::cxxDeclThis(bool isConst, bool isVolatile) {
  thisVar = A.make<Var>();
  thisVar->name = strtab.intern("this");
  thisVar->ty = types.ptr(full(isVolatile ? types.volat(curClass->ty) : curClass->ty, isConst));
  thisConst = isConst;
}

void CParser::cxxKeepEnv(CStruct* d) {
  auto outer = [&](const Ent* e) {
    Ent* c = A.make<Ent>(*e);
    c->depth = 0;
    c->outer = true;
    return c;
  };
  d->env = A.make<Vec<Pair<Sym, Ent*>>>();
  for (u32 i = blockUsedNs.n; i-- > 0 && blockUsedNs[i].second;)
    d->envNs.push(blockUsedNs[i].second);
  for (u32 i = 0; i < d->envNs.n / 2; i++)
    std::swap(d->envNs[i], d->envNs[d->envNs.n - 1 - i]);
  for (u32 i = hidden.n ? hidden.back() : outerUndo; i < undo.n; i++) {
    const Ent* e = (undo[i].tag ? tags : names)[undo[i].s];
    if (!e || (e->depth <= 1 && !e->outer && !e->isTmplParam))  // of the file: found by scope
      continue;
    Ent* c = outer(e);
    if (e->valPack) {
      c->valPack = A.make<Vec<Ent*>>();
      for (const Ent* p : *e->valPack)
        c->valPack->push(p ? outer(p) : nullptr);
    }
    d->env->push(makePair(undo[i].s, c));
  }
}

bool CParser::cxxOwnMember(CStruct* c, Sym s) const {
  bool own = true;
  for (const CStruct::BaseSub& b : c->cxxBases)
    own &= !b.dep;
  own |= c->pending != nullptr;
  for (u32 i = 0; !own && i < c->usingNames.n; i++)
    own = c->usingNames[i] == s;
  if (own)
    return true;
  SaveVal<const CStruct*> in(unqualIn, c);
  return cxxFieldAt(c, s).m || cxxLookupInScope(c->scope, s, false) || cxxLookupInScope(c->scope, s, true);
}

bool CParser::cxxPastBases(CStruct* c, Sym s) const {
  if (cxxOwnMember(c, s))
    return false;
  const Ent *e = cxxLookupName(s), *t = cxxLookupTag(s);
  return (e && e != cxxLookupInScope(c->scope, s, false)) || (t && t != cxxLookupInScope(c->scope, s, true));
}

CxxScope* CParser::cxxLookupScope(Sym s) const {
  const Ent *name = get(names, s), *tag = get(tags, s);
  if (name && tag && tag->depth > 1 && tag->depth > name->depth)
    name = nullptr;
  if (const Ent* td = name)
    if (td->isTmplParam && td->k == Ent::Typedef && !td->isRef && td->ty && td->ty->plain()->kind == Type::Struct &&
        ((CStruct*)td->ty->plain()->sd)->scope)
      return ((CStruct*)td->ty->plain()->sd)->scope;
  auto scopeOf = [](const Ent* e) -> CxxScope* {
    if (!e || !e->ty || e->isRef || (e->k != Ent::Typedef && e->k != Ent::Tag))
      return nullptr;
    return e->ty->kind == Type::Struct ? ((CStruct*)e->ty->sd)->scope : enumScopeOf(e->ty);
  };
  // the function's own types hide those of its class and namespace, a local class's members its function's
  CxxScope *type = scopeOf(name), *local = type && fn && name->depth >= fnBaseDepth ? type : nullptr;
  if (!local && tag && fn && tag->depth >= fnBaseDepth)
    local = scopeOf(tag);
  if (local)
    return local;
  if (type && (name->outer || name->depth > 1))
    local = type;
  else if (tag && (tag->outer || tag->depth > 1))
    local = scopeOf(tag);
  for (CxxScope* csc = curClass ? curClass->scope : nullptr; csc && csc->isClass; csc = csc->parent) {
    if (CxxScope* r = cxxLookupScopeIn(csc, s))
      return r;
    if (local && csc->cls && (csc->cls->localId || csc->cls->isLambda))
      return local;
  }
  for (u32 i = blockUsedNs.n; i-- > 0 && blockUsedNs[i].second;)
    if (CxxScope* r = cxxLookupScopeIn(blockUsedNs[i].second, s))
      return r;
  for (CxxScope* sc = curNs; sc; sc = sc->parent)
    if (CxxScope* r = cxxLookupScopeIn(sc, s))
      return r;
  CxxScope* r = scopeOf(tag);
  return r ? r : type;
}

bool CParser::peekScopePrefix(u32 n, CxxScope*& outScope, u32& nextOff) {
  if (!cxx)
    return false;
  TokPos saved = savePos();
  at += n;
  pendingGt = false;
  u32 baseAt = at;
  CxxScope* sc = nullptr;
  if (k() == C_DCOLON) {
    sc = globalNs;
    at++;
  } else if ((key() == K_decltype || key() == K___decltype) && k(1) == T_LPAREN) {
    u32 p = 1, scan = at + 2;
    while (scan < toks.n && p > 0) {
      if (toks[scan].k == T_LPAREN)
        p++;
      else if (toks[scan].k == T_RPAREN)
        p--;
      scan++;
    }
    if (scan < toks.n && toks[scan].k == C_DCOLON) {
      Spec dsp;
      dsp.isPrefix = true;
      specifiers(dsp);
      Type* dt = dsp.ty ? dsp.ty->plain() : nullptr;
      if (dt && dt->kind == Type::Struct && dt->sd) {
        needComplete(dt, loc());
        sc = ((CStruct*)dt->sd)->scope;
      } else if (dt) {
        sc = enumScopeOf(dsp.ty);
      }
      if (sc && k() == C_DCOLON) {
        at++;
      } else {
        restorePos(saved);
        return false;
      }
    }
  }
  for (;;) {
    u32 segStart = at;
    if (sc && key() == K_template)
      at++;
    if (k() != T_IDENT || key()) {
      at = segStart;
      break;
    }
    Sym seg = peek().s;
    if (k(1) == C_DCOLON) {
      if (depSig && sc && sc->isClass && sc->cls && sc->cls->uniq && !sc->findEnt(seg))
        cxxDepMember(sc, seg, false);
      CxxScope* next = sc ? cxxLookupScopeIn(sc, seg) : cxxLookupScope(seg);
      if (!next) {
        restorePos(saved);
        return false;
      }
      if (next->isClass && next->cls && next->cls->deferredBodyTok && !next->cls->instantiating)
        needComplete(next->cls->ty, toks[segStart].loc);
      else if (next->isClass && next->cls && next->cls->tmpl && next->cls->state != 2 && !next->cls->instantiating)
        instantiateClassTmpl(next->cls->tmpl, next->cls->tmplArgs, toks[segStart].loc, false);
      sc = next;
      at += 2;
      continue;
    }
    if (k(1) == T_LT) {
      Ent* te = sc ? cxxLookupInScope(sc, seg, false) : cxxLookupName(seg);
      if (!te && depSig && sc && sc->isClass && sc->cls && sc->cls->uniq)
        te = cxxDepMember(sc, seg, true);
      CxxClassTmpl* ct = entAsClassTmpl(te);
      CxxAliasTmpl* at_ = (te && te->k == Ent::AliasTmpl) ? te->atmpl : nullptr;
      if (!ct && !at_) {
        Ent* tt = sc ? cxxLookupInScope(sc, seg, true) : cxxLookupTag(seg);
        ct = entAsClassTmpl(tt);
      }
      if (!ct && !at_) {
        at = segStart;
        break;
      }
      u32 afterAng = skipAngleBrackets(at + 1);
      if (afterAng >= toks.n || toks[afterAng].k != C_DCOLON) {
        at = segStart;
        break;
      }
      Loc tl = loc();
      at++;  // at '<'
      Vec<CxxTmplArg> targs;
      parseTemplateArgs(targs, ct ? &ct->params : &at_->params);
      if (pendingGt || k() != C_DCOLON) {
        at = segStart;
        pendingGt = false;
        break;
      }
      if (ct) {
        CStruct* inst = instantiateClassTmpl(ct, targs, tl);
        sc = inst->scope;
      } else {
        Ent* inst = instantiateAliasTmpl(at_, targs, tl);
        if (!inst || !inst->ty || inst->ty->plain()->kind != Type::Struct) {
          restorePos(saved);
          return false;
        }
        CStruct* cs = (CStruct*)inst->ty->plain()->sd;
        if (!cs->instantiating)
          needComplete(cs->ty, tl);
        sc = cs->scope;
      }
      at++;  // consume '::'
      continue;
    }
    at = segStart;
    break;
  }
  u32 consumed = at - baseAt;
  restorePos(saved);
  if (!sc)
    return false;
  if (sc->isClass && sc->cls && sc->cls->state != 2 && sc->cls->tmpl && sc->cls->tmpl->hasBody &&
      !sc->cls->instantiating) {
    Vec<CxxTmplArg> ta;
    for (const CxxTmplArg& a : sc->cls->tmplArgs)
      ta.push(a);
    instantiateClassTmpl(sc->cls->tmpl, ta, sc->cls->loc);
  }
  outScope = sc;
  nextOff = n + consumed;
  return true;
}

// the type e<..> of a class or alias template e, whose name is token n
Ent* CParser::cxxTmplIdType(Ent* e, u32 n, u32* afterOff, bool* outSplitGt) {
  CxxClassTmpl* ct = e && k(n + 1) == T_LT ? entAsClassTmpl(e) : nullptr;
  if (!ct && !(e && e->k == Ent::AliasTmpl && k(n + 1) == T_LT))
    return nullptr;
  TokPos saved = savePos();
  at += n + 1;
  pendingGt = false;
  const u32 startAt = at;
  Vec<CxxTmplArg> targs;
  parseTemplateArgs(targs, ct ? &ct->params : &e->atmpl->params);
  if (ct)
    e = instantiateClassTmpl(ct, targs, toks[startAt - 1].loc, true)->selfEnt;
  else
    e = instantiateAliasTmpl(e->atmpl, targs, toks[startAt - 1].loc);
  if (afterOff)
    *afterOff = n + 1 + at - startAt;
  if (outSplitGt)
    *outSplitGt = pendingGt;
  restorePos(saved);
  return e;
}

Ent* CParser::cxxLookupTypeAt(u32 n, u32* afterOff, bool* outSplitGt) {
  if (!cxx)
    return nullptr;
  CxxScope* sc = nullptr;
  u32 i = n;
  if (key(i) == K_typename)
    i++;
  if (peekScopePrefix(i, sc, i)) {
    if (key(i) == K_template)
      i++;
    if (k(i) != T_IDENT || key(i))
      return nullptr;
    Sym s = peek(i).s;
    Ent* e = cxxLookupInScope(sc, s, false);
    if (!e && sc->isClass && sc->cls && sc->cls->uniq && (depSig || (at + n && (key(n) == K_typename || kwAt(at + n - 1) == K_typename))))
      e = cxxDepMember(sc, s, k(i + 1) == T_LT);
    if (Ent* inst = cxxTmplIdType(e, i, afterOff, outSplitGt))
      return inst;
    if (e && e->k == Ent::Typedef) {
      if (afterOff)
        *afterOff = i + 1;
      return e;
    }
    if (e && e->k == Ent::ClassTmpl && k(i + 1) == T_IDENT && !key(i + 1)) {
      if (afterOff)
        *afterOff = i + 1;
      return e;
    }
    // [basic.scope.hiding]/2: a function or an object hides the class of its name
    Ent* t = e && (e->k == Ent::Overload || e->k == Ent::Var_) ? nullptr : cxxLookupInScope(sc, s, true);
    if (t) {
      if (afterOff)
        *afterOff = i + 1;
      return t;
    }
    return nullptr;
  }
  if (k(i) != T_IDENT || key(i))
    return nullptr;
  Sym s = peek(i).s;
  // [basic.lookup.qual]: no class, enumeration or namespace, whose member would be the type
  if (k(i + 1) == C_DCOLON && k(i + 2) != T_STAR)
    return nullptr;
  // a template parameter or type of the function hides the names around it
  if (Ent* lt = get(names, s); lt && lt->k == Ent::Typedef && k(i + 1) != T_LT &&
                               (lt->isTmplParam || (fn && fnBaseDepth && lt->depth >= fnBaseDepth))) {
    if (Ent* tag = get(tags, s); tag && tag->depth > lt->depth)
      lt = tag;
    if (afterOff)
      *afterOff = i + 1;
    return lt;
  }
  if (fn && fnBaseDepth && !inTmplArg && k(i + 1) != T_LT) {
    CStruct* fnCls = curCxxFn ? curCxxFn->bodyClass() : nullptr;
    CxxScope* fnNs = curCxxFn ? curCxxFn->scope : nullptr;
    while (fnNs && fnNs->isClass)
      fnNs = fnNs->parent;
    if (curClass == fnCls && (!fnNs || curNs == fnNs)) {
      const Ent* tag = get(tags, s);
      if (Ent* lv = get(names, s); lv && lv->depth >= fnBaseDepth && !(tag && tag->depth > lv->depth) &&
                                   (lv->k == Ent::Var_ || lv->k == Ent::Enum || lv->k == Ent::Func_ || lv->k == Ent::Overload))
        return nullptr;
    }
    if (Ent* lt = get(tags, s))
      if (lt->depth > 1 || lt->outer) {
        if (afterOff)
          *afterOff = i + 1;
        return lt;
      }
  }
  // [basic.lookup.unqual]/1: the search ends where the name is a function or an object
  auto value = [](const Ent* v) { return v && (v->k == Ent::Overload || v->k == Ent::Var_); };
  if (curClass && k(i + 1) != T_LT) {
    for (CxxScope* sc2 = curClass->scope; sc2 && sc2->isClass; sc2 = sc2->parent) {
      if (sc2->cls && sc2->cls->name == s && sc2->cls->selfEnt) {
        if (afterOff)
          *afterOff = i + 1;
        return sc2->cls->selfEnt;
      }
      if (Ent* de = sc2->findEnt(s)) {
        if (de->k == Ent::Typedef) {
          if (afterOff)
            *afterOff = i + 1;
          return de;
        }
        if (value(de))
          return nullptr;
        break;
      }
      if (cxxPastBases(sc2->cls, s))
        continue;
      if (u64 off; fn && cxxFindField(sc2->cls, s, off))
        return nullptr;
      if (Ent* ct = cxxLookupInScope(sc2, s, true)) {
        if (afterOff)
          *afterOff = i + 1;
        return ct;
      }
      if (Ent* ce = cxxLookupInScope(sc2, s, false)) {
        if (ce->k == Ent::Typedef) {
          if (afterOff)
            *afterOff = i + 1;
          return ce;
        }
        if (value(ce))
          return nullptr;
        break;
      }
      // the types of the function around a local class or lambda
      if (Ent* lt = get(names, s); lt && lt->k == Ent::Typedef && (lt->outer || lt->depth > 1) && sc2->cls && (sc2->cls->localId || sc2->cls->isLambda)) {
        if (afterOff)
          *afterOff = i + 1;
        return lt;
      }
    }
  }
  if (k(i + 1) != T_LT) {
    for (CxxScope* sc2 = curNs; sc2 && sc2 != globalNs; sc2 = sc2->parent) {
      const Ent* v = sc2->findEnt(s);
      if (Ent* ct = value(v) ? nullptr : cxxLookupInScope(sc2, s, true)) {
        if (afterOff)
          *afterOff = i + 1;
        return ct;
      }
      if (Ent* ce = cxxLookupInScope(sc2, s, false)) {
        if (ce->k == Ent::Typedef) {
          if (afterOff)
            *afterOff = i + 1;
          return ce;
        }
        if (value(ce))
          return nullptr;
        break;
      }
    }
  }
  Ent* e = cxxLookupName(s);
  if (e) {
    if (Ent* inst = cxxTmplIdType(e, i, afterOff, outSplitGt))
      return inst;
    if (e->k == Ent::Typedef) {
      if (afterOff)
        *afterOff = i + 1;
      return e;
    }
    if (e->k == Ent::ClassTmpl && k(i + 1) == T_IDENT && !key(i + 1)) {
      if (afterOff)
        *afterOff = i + 1;
      return e;
    }
    if (e->k != Ent::ClassTmpl)
      return nullptr;  // value name shadows tag name
  }
  Ent* t = cxxLookupTag(s);
  if (t) {
    if (Ent* inst = cxxTmplIdType(t, i, afterOff, outSplitGt))
      return inst;
    if (afterOff)
      *afterOff = i + 1;
    return t;
  }
  return nullptr;
}

// defines the class if it is an instance, or a member of one, not needed so far
void CParser::cxxComplete(CStruct* cs, const Loc& l) {
  if (cs->state == 2 || cs->instantiating)
    return;
  if (cs->deferredBodyTok) {
    TokPos sv = savePos();
    CStruct* savedCls = curClass;
    CxxScope* savedNs = curNs;
    CxxFunc* savedFn = curCxxFn;
    Func* savedF = fn;
    curCxxFn = nullptr;
    fn = nullptr;
    curClass = cs->deferredOwner;
    curNs = cs->deferredNs;
    u32 mark = cxxEnter(cs->deferredOwner->scope);
    at = cs->deferredBodyTok;
    pendingGt = false;
    inTmplArg = false;
    cs->deferredBodyTok = 0;
    {
      SaveVal<bool> instGuard(cs->instantiating, true);
      if (accept(T_COLON))
        cxxParseBaseList(cs);
      Spec sp;
      sp.packed = cs->deferredPacked;
      sp.align = cs->deferredAlign;
      cxxClassBody(cs, sp);
    }
    leave(mark);
    fn = savedF;
    curCxxFn = savedFn;
    curClass = savedCls;
    curNs = savedNs;
    restorePos(sv);
  } else if (cs->tmpl && (cs->tmpl->hasBody || cs->tmpl->specs.n)) {
    Vec<CxxTmplArg> ta;
    for (const CxxTmplArg& a : cs->tmplArgs)
      ta.push(a);
    instantiateClassTmpl(cs->tmpl, ta, l);
  }
}

void CParser::needComplete(Type* t, const Loc& l) {
  if (cxx && t->plain()->kind == Type::Struct)
    cxxComplete((CStruct*)t->plain()->sd, l);
  if (!complete(t))
    cError(l, "the type %s is incomplete here", isFnType(t) ? "of a function" : tn(t));
}

bool CParser::isType(u32 n) {
  switch (key(n)) {
  case K_NONE: break;
  case K_auto:
  case K_char:
  case K_const:
  case K_double:
  case K_enum:
  case K_extern:
  case K_float:
  case K_inline:
  case K_int:
  case K_long:
  case K_register:
  case K_restrict:
  case K_short:
  case K_signed:
  case K_static:
  case K_struct:
  case K_typedef:
  case K_union:
  case K_unsigned:
  case K_void:
  case K_volatile:
  case K__Alignas:
  case K__Bool:
  case K__Noreturn:
  case K__Thread_local:
  case K__Atomic:
  case K__Complex:
  case K___int128:
  case K___int128_t:
  case K___uint128_t:
  case K__BitInt:
  case K___attribute__:
  case K___typeof__:
  case K_typeof_unqual:
  case K___builtin_va_list:
  case K__Float16:
  case K__Float128:
  case K___float128:
  case K_bool:
  case K_class:
  case K_virtual:
  case K_explicit:
  case K_mutable:
  case K_friend:
  case K_typename:
  case K_constexpr:
  case K_consteval:
  case K_constinit:
  case K___auto_type:
  case K_alignas:
  case K_thread_local:
  case K_char8_t:
  case K_char16_t:
  case K_char32_t:
  case K_wchar_t: return true;
  case K_decltype:
  case K___decltype:
    return k(n + 1) != T_LPAREN || toks[skipGroup(at + n + 1)].k != C_DCOLON || cxxLookupTypeAt(n);
  case K___extension__: return isType(n + 1);  // else of an expression
  default: return false;
  }
  if (cxx) {
    if (cxxLookupTypeAt(n) != nullptr || cxxTypeTransform(n))
      return true;
    if (k(n) == T_IDENT && !key(n)) {
      Ent* e = cxxLookupName(peek(n).s);
      if (e && e->k == Ent::Pack)
        return true;
    }
    const TokPos sv = savePos();
    CxxTmplParam c;
    at += n;
    const bool constrained = cxxTypeConstraint(c) && (key() == K_auto || key() == K_decltype || invented.find(peek().s));
    restorePos(sv);
    return constrained;
  }
  if (k(n) != T_IDENT)
    return false;
  Ent* e = get(names, peek(n).s);
  return e && e->k == Ent::Typedef;
}

// what only advises, or what rivr does anyway
static const char* const adviceAttrs[] = {
    "abi_tag", "access", "alloc_align", "alloc_size", "allocator", "artificial", "assume", "assume_aligned", "availability", "btf_decl_tag",
    "btf_type_tag", "carries_dependency", "cold", "copy", "counted_by", "deprecated", "designated_init", "diagnose_if",
    "error", "exclude_from_explicit_instantiation", "externally_visible", "fallthrough", "fd_arg", "fd_arg_read", "fd_arg_write", "flag_enum",
    "flatten", "format", "format_arg", "gcc_struct", "hot", "internal_linkage", "leaf", "likely", "malloc", "maybe_unused",
    "no_icf", "noalias", "no_instrument_function", "no_profile_instrument_function", "no_reorder", "no_sanitize", "no_sanitize_address",
    "no_sanitize_thread", "no_sanitize_undefined", "no_split_stack", "no_stack_limit", "no_stack_protector",
    "nocf_check", "noclone", "nodebug", "nodiscard", "noescape", "noinit", "noipa", "nonnull", "nonstring", "noplt", "noreturn",
    "nothrow", "null_terminated_string_arg", "optimize", "reproducible", "restrict", "retain", "returns_nonnull", "sentinel", "simd",
    "stack_protect", "sysv_abi", "tls_model", "type_visibility", "unavailable", "uninitialized", "unlikely", "unsequenced",
    "unused", "used", "visibility", "warn_if_not_aligned", "warn_unused", "warn_unused_result", "warning"};
// what changes the meaning of the program
static const char* const missingAttrs[] = {
    "address_space", "alias", "dllexport", "dllimport", "fastcall", "ifunc", "interrupt", "mode", "ms_abi",
    "ms_struct", "naked", "pcs", "regparm", "scalar_storage_order", "signal", "stdcall", "symver", "target_clones", "thiscall", "thread",
    "weakref"};

static constexpr struct {
  std::string_view s;
  bool Spec::* flag;
} flagAttrs[] = {{"constructor", &Spec::ctor}, {"destructor", &Spec::dtor}, {"always_inline", &Spec::alwaysInline}, {"noinline", &Spec::noinline}, {"returns_twice", &Spec::returnsTwice}, {"const", &Spec::isConst}, {"pure", &Spec::isPure}, {"packed", &Spec::packed}, {"may_alias", &Spec::mayAlias}, {"gnu_inline", &Spec::gnuInline}, {"no_unique_address", &Spec::overlaps}, {"transparent_union", &Spec::transparent}, {"cdecl", &Spec::cConv}};
// with a branch of their own in CParser::attribute
enum Attr : u8 { AT_OTHER,
                 AT_ALIGNED,
                 AT_VECTOR_SIZE,
                 AT_SECTION,
                 AT_MODE,
                 AT_CLEANUP,
                 AT_REGPARM,
                 AT_SELECTANY,
                 AT_THREAD,
                 AT_WEAK,
                 AT_INIT_PRIORITY,
                 AT_DEFAULT };  // what the target does without it

static Attr attrOf(std::string_view s, const Target& T, bool cxx) {
  static constexpr struct {
    std::string_view s;
    Attr a;
  } as[] = {{"aligned", AT_ALIGNED}, {"align", AT_ALIGNED}, {"vector_size", AT_VECTOR_SIZE}, {"section", AT_SECTION}, {"mode", AT_MODE}, {"weak", AT_WEAK}};
  for (auto& x : as)
    if (s == x.s)
      return x.a;
  if (s == "cleanup" && !cxx)
    return AT_CLEANUP;
  if (s == "init_priority" && cxx)
    return AT_INIT_PRIORITY;
  if (s == "regparm" && T.cc == CC_I386 && !T.pe)
    return AT_REGPARM;
  if (s == "selectany" && T.pe)
    return AT_SELECTANY;
  if (s == "thread" && T.pe)
    return AT_THREAD;
  // the functions' convention without it, 64-bit targets have only one; what a DLL has needs no mark
  if (((s == "stdcall" || s == "dllimport" || s == "dllexport") && T.pe) ||
      ((s == "stdcall" || s == "fastcall" || s == "thiscall" || s == "regparm") && T.cc != CC_I386))
    return AT_DEFAULT;
  return AT_OTHER;
}

// __name__ is name
static std::string_view attrName(std::string_view s) {
  return s.size() > 4 && s.substr(0, 2) == "__" && s.substr(s.size() - 2) == "__" ? s.substr(2, s.size() - 4) : s;
}

template <size_t N>
static bool among(const char* const (&names)[N], std::string_view s) {
  for (const char* n : names)
    if (s == n)
      return true;
  return false;
}

}  // namespace rivr_c

// __has_attribute
bool cHasAttribute(std::string_view s, const Target& T, bool cxx) {
  s = rivr_c::attrName(s);
  for (auto& f : rivr_c::flagAttrs)
    if (s == f.s)
      return true;
  return rivr_c::attrOf(s, T, cxx) || rivr_c::among(rivr_c::adviceAttrs, s);
}

namespace rivr_c {

// (N) of the attributes that order what runs before main, lower ones first
void CParser::priority(const Loc& al, u16* to) {
  at++;
  const i64 n = constInt("a priority");
  expect(T_RPAREN);
  if (n < 0 || n > Func::LAST_PRIORITY)
    cError(al, "not a priority from 0 to %u", Func::LAST_PRIORITY);
  if (to)
    *to = (u16)n;
}

// one attribute, its name read already, with its arguments
void CParser::attribute(Sym name, const Loc& al, Spec* sp) {
  std::string_view s = attrName(S(name));
  for (auto& f : flagAttrs)
    if (s == f.s) {
      if (sp)
        sp->*f.flag = true;
      const bool ctor = f.flag == &Spec::ctor;
      if ((ctor || f.flag == &Spec::dtor) && k() == T_LPAREN && k(1) != T_RPAREN)
        priority(al, sp ? ctor ? &sp->ctorPrio : &sp->dtorPrio : nullptr);
      else if (k() == T_LPAREN)
        skipParens();
      return;
    }
  const Attr a = attrOf(s, T, cxx);
  if (a == AT_ALIGNED) {
    u32 n = cMaxAlign(T);
    if (accept(T_LPAREN)) {
      n = alignment(al);
      expect(T_RPAREN);
      if (!n)
        cError(al, "not an alignment");
    }
    if (sp && n > sp->align)
      sp->align = n;
    return;
  }
  if (a == AT_VECTOR_SIZE && accept(T_LPAREN)) {
    if (vecAttr.line && (vecAttr.line != al.line || vecAttr.col != al.col))
      cError(vecAttr, "'vector_size' is not supported here");
    vecBytes = (u64)constInt("a size");
    expect(T_RPAREN);
    vecAttr = al;
    return;
  }
  if (a == AT_SECTION && accept(T_LPAREN)) {
    if (k() != T_STR)
      cError(loc(), "expected a section name string");
    Sym sec = string()->sym;
    expect(T_RPAREN);
    if (sp)
      sp->section = sec;
    return;
  }
  if (a == AT_MODE && sp && sp->store == K_typedef && accept(T_LPAREN)) {
    static constexpr struct {
      std::string_view s;
      u32 bytes;
    } modes[] = {{"QI", 1}, {"byte", 1}, {"HI", 2}, {"SI", 4}, {"DI", 8}, {"TI", 16}, {"TC", 32}};
    std::string_view m = attrName(S(ident("a mode")));
    sp->mode = m == "word" ? T.wordBits() / 8 : m == "pointer" ? types.ptrBytes
                                                               : 0;
    for (auto& x : modes)
      if (m == x.s)
        sp->mode = x.bytes;
    if (!sp->mode)
      cError(al, "the mode '%.*s' is not supported yet", (int)m.size(), m.data());
    expect(T_RPAREN);
    return;
  }
  if (a == AT_CLEANUP && accept(T_LPAREN)) {
    Sym f = ident("a function");
    expect(T_RPAREN);
    if (sp)
      sp->cleanup = f;
    return;
  }
  if (a == AT_REGPARM && accept(T_LPAREN)) {
    i64 n = constInt("a number of registers");
    expect(T_RPAREN);
    if (n < 0 || n > 3)
      cError(al, "'regparm' takes 0 to 3 registers");
    if (regparmTok != at)
      regparmTaken();
    if (!n)
      return;
    regparmTok = at;
    regparmLoc = al;
    if (sp)
      sp->regparm = (u8)n;
    return;
  }
  if (a == AT_SELECTANY) {
    if (sp)
      sp->selectAny = true;
    return;
  }
  if (a == AT_THREAD) {
    if (!T.threadLocals())
      cError(al, "thread-local variables are not supported on target '%s'", T.name);
    if (sp)
      sp->tls = true;
    return;
  }
  if (a == AT_INIT_PRIORITY && k() == T_LPAREN) {
    priority(al, sp ? &sp->initPrio : nullptr);
    return;
  }
  if (a == AT_WEAK && sp) {
    sp->weak = true;
    return;
  }
  if (a == AT_DEFAULT) {
    if (k() == T_LPAREN)
      skipParens();
    return;
  }
  if (among(missingAttrs, s) || (cxx && s == "cleanup"))
    cError(al, "the attribute '%.*s' is not supported yet", (int)s.size(), s.data());
  if (!among(adviceAttrs, s))
    warnAt(W_ATTRIBUTES, al, "unknown attribute '%s' ignored", S(name));
  if (k() == T_LPAREN)
    skipParens();
}

// a parameter of this union is passed as its first member (GNU C), here always a pointer
void CParser::transparentUnion(Type* t, const Loc& l) {
  bool ok = t->plain()->kind == Type::Struct && ((CStruct*)t->plain()->sd)->isUnion;
  CStruct* cs = ok ? (CStruct*)t->plain()->sd : nullptr;
  for (u32 i = 0; ok && i < cs->members.n; i++)
    ok = isPtr(cs->members[i].ty);
  if (!ok || !cs->members.n)
    cError(l, "the attribute 'transparent_union' needs a union of pointers");
  cs->transparent = true;
}

// a constant power of two, or 0
u32 CParser::alignment(const Loc& l) {
  const i64 n = constInt("an alignment");
  if (n < 0 || (n & (n - 1)) || n > (i64)MAX_ALIGN)
    cError(l, "not an alignment");
  return (u32)n;
}

// t with the attributes of a typedef
Type* CParser::typedefType(Type* t, const Spec& sp, const Loc& l) {
  t = vecOn(t);
  if (sp.mode == 32) {  // glibc's name of the complex _Float128
    if (!complexElemOf(t->plain()))
      cError(l, "the mode 'TC' needs a complex type");
    t = complexType(tfloat128, l);
  } else if (sp.mode) {
    if (!t->isInt())
      cError(l, "the attribute 'mode' needs an integer type");
    bool sg = t->plain()->sign;
    t = sp.mode == 16 ? wideType(sg, l) : sp.mode == 1 ? sg ? types.ti8 : types.tu8
                                      : sp.mode == 2   ? sg ? types.ti16 : types.tu16
                                      : sp.mode == 4   ? int32(sg)
                                      : sg             ? types.ti64
                                                       : types.tu64;
  }
  if (sp.align && t->kind != Type::Void)
    t = types.aligned(t, sp.align);
  if (sp.transparent)
    transparentUnion(t, l);
  return sp.mayAlias ? types.aliasing(t) : t;
}

void CParser::attributes(Spec* sp) {
  for (;;) {
    if (k() == T_LBRACK && k(1) == T_LBRACK) {
      at += 2;
      while (k() == T_IDENT || accept(T_COMMA)) {
        if (k() != T_IDENT)
          continue;
        Loc al = loc();
        Sym s = toks[at++].s;
        bool gnu = std::string_view(S(s)) == "gnu" || std::string_view(S(s)) == "__gnu__";
        // C++17: [[using gnu: ..]]
        if (std::string_view(S(s)) == "using") {
          at += 2;
          continue;
        }
        if (accept(C_DCOLON)) {
          s = toks[at++].s;
          if (!gnu) {
            if (k() == T_LPAREN)
              skipParens();
            continue;
          }
        }
        attribute(s, al, sp);
      }
      expect(T_RBRACK);
      expect(T_RBRACK);
      continue;
    }
    if (key() != K___attribute__)
      return;
    at++;
    expect(T_LPAREN);
    expect(T_LPAREN);
    while (!accept(T_RPAREN))
      if (!accept(T_COMMA)) {
        Loc al = loc();
        if (k() != T_IDENT)
          cError(al, "expected an attribute, found '%s'", S(peek().s));
        attribute(toks[at++].s, al, sp);
      }
    expect(T_RPAREN);
  }
}

// the token after the attributes at n
u32 CParser::pastAttributes(u32 n) {
  while (key(n) == K___attribute__) {
    if (k(n + 1) != T_LPAREN)
      return n + 1;
    u32 nest = 0;
    do {
      n++;
      nest += k(n) == T_LPAREN;
      nest -= k(n) == T_RPAREN;
    } while (nest && at + n < toks.n);
    n++;
  }
  return n;
}

// attributes and then a '*' at n, in the parentheses of a function pointer's declarator
bool CParser::atAttrDeclor(u32 n) {
  if (key(n) != K___attribute__)
    return false;
  n = pastAttributes(n);
  return k(n) == T_STAR || (k(n) == T_IDENT && !isType(n));
}

void CParser::specifiers(Spec& sp) {
  u32 nlong = 0, nshort = 0, nchar = 0, nint = 0, sign = 0, uns = 0, flt = 0, dbl = 0, boolean = 0, vd = 0, wide = 0;
  i64 width = 0;  // _BitInt's
  bool vol = false, atom = false, cplx = false, outerConst = false, refConst = false, inferred = false;
  Type* ty = nullptr;
  Loc l = loc();
  for (;; at++) {
    if (pendingGt)
      break;
    attributes(&sp);
    switch (key()) {
    case K_auto:
      if (cxx) {
        sp.isAuto = true;
        ty = depSig ? cxxDepType(strtab.internf("Da"), CStruct::UniqText) : types.tvoid;
        continue;
      }
      if (c23) {
        inferred = true;
        continue;
      }
      // fall through
    case K_typedef:
    case K_extern:
    case K_static:
    case K_register:
      if (sp.store)
        cError(loc(), "more than one storage class");
      sp.store = key();
      continue;
    case K_inline: sp.inl = sp.inlObj = true; continue;
    case K_constexpr:
    case K_consteval:
      sp.isConstexpr = true;
      sp.inl |= cxx;
      outerConst |= !cxx;
      continue;
    case K___auto_type: inferred = true; continue;
    case K_constinit: sp.isConstinit = true; continue;
    case K_const: outerConst = true; continue;
    case K_volatile: vol = true; continue;
    case K_virtual: sp.isVirtual = true; continue;
    case K_explicit:
      sp.isExplicit = true;
      if (cxx && k(1) == T_LPAREN) {
        at++;
        at++;  // consume '('
        i64 ev = 1;
        Expr* ee = expr();
        evalInt(ee, ev);
        sp.isExplicit = ev != 0;
        if (k() != T_RPAREN)
          expect(T_RPAREN);
      }
      continue;
    case K_mutable: sp.isMutable = true; continue;
    case K_friend: sp.isFriend = true; continue;
    case K_typename: continue;
    case K_restrict:
    case K__Noreturn:
    case K___extension__: continue;
    case K_long: nlong++; continue;
    case K_short: nshort++; continue;
    case K_char: nchar++; continue;
    case K_int: nint++; continue;
    case K_signed: sign++; continue;
    case K_unsigned: uns++; continue;
    case K_float: flt++; continue;
    case K_double: dbl++; continue;
    case K__Bool:
    case K_bool: boolean++; continue;
    case K_void: vd++; continue;
    case K___builtin_va_list:
      ty = tvalist;
      if (T.cc == CC_I386)
        sp.rank = 3;
      continue;
    case K__Float16: ty = types.tf16; continue;
    case K__Float128:
    case K___float128: ty = tfloat128; continue;
    case K_char8_t: ty = tchar8; continue;
    case K_char16_t: ty = tchar16; continue;
    case K_char32_t: ty = tchar32; continue;
    case K_wchar_t: ty = twchar; continue;
    case K__Alignas:
    case K_alignas: {
      Loc al = loc();
      at++;
      expect(T_LPAREN);
      const u32 n = isType() ? (u32)typeName_()->align() : alignment(al);
      if (k() != T_RPAREN)
        expect(T_RPAREN);
      sp.align = std::max(sp.align, n);
      continue;
    }
    case K__Atomic:
      if (k(1) == T_LPAREN) {
        at += 2;
        ty = typeName_();
        expect(T_RPAREN);
        at--;
      }
      atom = true;
      continue;
    case K__Thread_local:
    case K_thread_local: {
      if (sp.tls)
        cError(loc(), "duplicate '_Thread_local'");
      if (!T.threadLocals())
        cError(loc(), "'_Thread_local' is not supported on target '%s'", T.name);
      sp.tls = true;
      sp.isTlsClass = cxx && key() == K_thread_local;
      continue;
    }
    case K__Complex: cplx = true; continue;
    case K___int128: wide++; continue;
    case K__BitInt: {
      if (cxx)
        cError(loc(), "'_BitInt' is no type in C++");
      if (width)
        cError(loc(), "not a combination of type specifiers");
      at++;
      expect(T_LPAREN);
      width = constInt("the width of a _BitInt");
      if (k() != T_RPAREN)
        expect(T_RPAREN);
      if (width < 1 || width > BITINT_MAX)
        cError(l, "the width of a _BitInt is 1 to %u", BITINT_MAX);
      continue;
    }
    case K___int128_t:
    case K___uint128_t: ty = wideType(key() == K___int128_t, loc()); continue;
    case K_struct:
    case K_class:
    case K_union:
      ty = structType();
      at--;
      continue;
    case K_enum:
      ty = enumType();
      at--;
      continue;
    case K___typeof__:
    case K_typeof_unqual:
    case K_decltype:
    case K___decltype: {
      if (cxx && !sp.isPrefix && k(1) == T_LPAREN && toks[skipGroup(at + 1)].k == C_DCOLON)
        break;
      bool unqual = key() == K_typeof_unqual;
      bool isDecltype = key() == K_decltype || key() == K___decltype;
      at++;
      expect(T_LPAREN);
      bool dep = false;
      Sym text = depSig ? cxxDepText(at, skipGroup(at - 1) - 1, dep) : 0;
      if (isDecltype && acceptKey(K_auto)) {
        sp.isAuto = true;
        ty = depSig ? cxxDepType(strtab.internf("Dc"), CStruct::UniqText) : tdeclauto;
      } else if (dep) {
        ty = cxxDepType(strtab.internf("DT%sE", S(text)), CStruct::UniqText);
        at = skipGroup(at - 1) - 1;
      } else if (!isDecltype && isType()) {
        ty = typeName_(&sp.rank);
      } else {
        const u32 from = at;
        // only its type is read: a declaration can still name it anew
        Ent* id = k() == T_IDENT && k(1) == T_RPAREN ? get(names, peek().s) : nullptr;
        Extern* x = id && id->k == Ent::Func_ && id->fn && id->fn->pub ? ext(id->fn->name) : nullptr;
        bool used = x && x->used;
        unevalDepth++;
        u32 savedThrowing = throwing;
        Expr* te = expr();
        throwing = savedThrowing;
        if (x)
          x->used = used;
        ty = te->ty;
        sp.rank = te->cRank;
        if (isDecltype) {
          const Entity d = cxxDecltype(te, inParens(from));
          ty = d.ty;
          sp.isRef = d.ref;
          sp.isRvalRef = d.ref == 2;
          (d.ref ? refConst : sp.cnst) |= d.cnst;
        } else if (isFnLval(te)) {
          ty = fnTypeOf(ty);
        }
        unevalDepth--;
      }
      if (unqual)
        ty = ty->plain();
      if (k() != T_RPAREN)
        expect(T_RPAREN);
      continue;
    }
    default: break;
    }
    if (!ty && !(nlong | nshort | nchar | nint | sign | uns | flt | dbl | boolean | vd | wide) && !width) {
      if (const u8 what = cxxTypeTransform(0)) {
        at += 2;
        const CxxTmplArg a = cxxTransform(typeArg(), what);
        ty = a.ty;
        sp.isRef = a.isRef;
        sp.isRvalRef = a.isRvalRef;
        (a.isRef ? refConst : sp.cnst) |= a.cnst;
        if (k() != T_RPAREN)
          expect(T_RPAREN);
        continue;
      }
      if (cxx) {
        u32 after = 0;
        bool splitGt = false;
        if (Ent* e = cxxLookupTypeAt(0, &after, &splitGt)) {
          if (e->k == Ent::ClassTmpl) {
            sp.isAuto = true;
            sp.ctadTmpl = e->ctmpl;
            ty = types.tvoid;
            at += after - 1;
            continue;
          }
          if (e->access) {
            const Sym s = peek(after - 1).s;
            if (lateAccess)
              lateAccess->push(LateAccess{e, s, loc()});
            else
              cxxCheckAccess(e->memberOf, e->memberOf, e->access, s, loc());
          }
          ty = e->ty;
          if (e->k == Ent::Typedef) {
            if (e->isRef) {
              sp.isRef = true;
              sp.isRvalRef = e->isRvalRef;
              refConst = e->cnst;
            } else {
              sp.cnst |= e->cnst;
            }
          }
          at += after - 1;
          if (splitGt)
            pendingGt = true;
          continue;
        }
        // Concept auto: the parameter's constraint is with its template parameter (cxxInventParams)
        if (CxxTmplParam c; cxxTypeConstraint(c)) {
          at--;
          continue;
        }
      } else if (k() == T_IDENT && !key()) {
        Ent* e = get(names, peek().s);
        if (e && e->k == Ent::Typedef) {
          ty = e->ty;
          sp.cnst |= e->cnst;
          sp.rank = e->rank;
          continue;
        }
      }
    }
    break;
  }
  if (sp.tls && sp.store && sp.store != K_static && sp.store != K_extern)
    cError(l, "'_Thread_local' can only be combined with 'static' or 'extern'");
  u32 basic = nlong + nshort + nchar + nint + sign + uns + flt + dbl + boolean + vd + wide + (width != 0);
  if (cplx && !ty && !basic)
    dbl = 1, basic = 1;
  // C23 6.7.10: the type of the initializer, as GNU C's __auto_type
  if (inferred && !ty && !basic) {
    sp.isAuto = true;
    ty = types.tvoid;
  }
  if (ty ? basic : !basic)
    cError(l, ty ? "conflicting types" : "expected a type, found '%s'", at < toks.n ? S(peek().s) : "end of file");
  if (!ty) {
    bool ok = sign + uns <= 1 && nint <= 1 && nlong <= 2 && nshort + nchar + flt + dbl + boolean + vd <= 1;
    if (flt || boolean || vd)
      ok &= basic == 1;
    if (dbl)
      ok &= basic == 1 + nlong && nlong <= 1;
    if (nchar || wide || width)
      ok &= basic == 1 + sign + uns;
    if (nshort)
      ok &= !nlong;
    if (!ok)
      cError(l, "not a combination of type specifiers");
    if (width == 1 && !uns)
      cError(l, "a signed _BitInt has at least 2 bits");
    ty = wide         ? wideType(!uns, l)
         : width      ? bitInt((u32)width, !uns)
         : vd         ? types.tvoid
         : boolean    ? types.tbool
         : flt        ? types.tf32
         : dbl        ? (nlong ? tldouble : types.tf64)
         : nchar      ? (uns ? types.tu8 : sign ? types.ti8
                                                : tchar)
         : nshort     ? (uns ? tushort : tshort)
         : nlong == 2 ? (uns ? tullong : tllong)
         : nlong      ? (uns ? tulong : tlong)
                      : (uns ? tuint : tint);
    if (nlong == 1 && !dbl)
      sp.rank = 1;
    else if (nlong == 2)
      sp.rank = 2;
    else if (nchar && !sign && !uns)
      sp.rank = 3;
    else if (nshort && tint->bits == 16)
      sp.rank = RANK_SHORT;
  }
  if (cplx)
    ty = complexType(ty, l);
  ty = vecOn(ty);
  if (sp.isRef)
    sp.cnst = refConst;
  else if (outerConst)
    sp.cnst = true;
  sp.ty = atom ? atomicType(ty, l) : (vol && !sp.isRef) ? volatOf(ty)
                                                        : ty;
  if (cxx && isFnType(sp.ty) && !sp.isRef)
    sp.cnst = false;
}

// [dcl.enum]: the type of an enumeration of values up to most (negative ones to ~most),
// pack: its underlying type where it is packed
Type* CParser::cxxEnumType(CEnum* d, Type* under, Type* pack, bool neg, u64 most) {
  auto fit = [&](bool prefer) {
    Type* const ts[][2] = {{tint, tuint}, {tlong, tulong}, {tllong, tullong}};
    for (Type* const(&t)[2] : ts) {
      const u64 max = ~0ull >> (65 - t[0]->bits);
      if ((neg || prefer) && most <= max)
        return t[0];
      if (!neg && most <= 2 * max + 1)
        return t[1];
    }
    return tullong;
  };
  d->fixed = under;
  d->under = under ? under : pack ? pack
                                  : fit(false);
  d->promo = under ? promoted(under) : fit(true);
  return d->ty = types.kin(d->under, Type::Ident(), d);
}

Type* CParser::enumType() {
  at++;
  Spec esp;
  attributes(&esp);
  bool scoped = cxx && (acceptKey(K_class) || acceptKey(K_struct));
  SaveVal<CStruct*> inCls(curClass, curClass);
  SaveVal<CxxScope*> inNs(curNs, curNs);
  CxxScope* qsc = nullptr;
  if (u32 off = 0; cxx && peekScopePrefix(0, qsc, off)) {
    at += off;
    curClass = qsc->isClass ? qsc->cls : nullptr;
    if (!qsc->isClass)
      curNs = qsc;
  }
  Loc l = loc();
  Sym tag = k() == T_IDENT && !key() ? toks[at++].s : 0;
  Type* under = nullptr;
  if (k() == T_COLON && (cxx || isType(1))) {
    at++;
    under = typeName_()->unqual();
  } else if (scoped)
    under = tint;
  auto newEnum = [&]() {
    CEnum* d = A.make<CEnum>();
    d->name = tag ? tag : strtab.internf("$_%u", statics++);
    d->loc = l;
    d->scoped = scoped;
    CxxScope* esc = d->scope = A.make<CxxScope>();
    esc->name = d->name;
    esc->isScopedEnum = scoped;
    esc->parent = curClass ? curClass->scope : curNs;
    if (fn) {
      esc->localId = cxxLocalStructId();
      esc->internal = !fn->pub;
    }
    return d;
  };
  if (!accept(T_LBRACE)) {
    Ent* e = tag ? (cxx ? cxxLookupTag(tag) : get(tags, tag)) : nullptr;
    if (!e && cxx && tag && under) {
      e = bind(tag, Ent::Tag, cxxEnumType(newEnum(), under, nullptr, false, 0), l);
      e->tag = K_enum;
      cxxRecordScope(tag, e, true);
      return e->ty;
    }
    // GNU C: declared before its definition, for pointers
    if (!e && !cxx && tag) {
      e = bind(tag, Ent::Tag, tuint, l);
      e->tag = K_enum;
      e->val = ENUM_AHEAD;
    }
    if (!e || e->tag != K_enum)
      cError(l, "unknown enum '%s'", S(tag));
    return e->ty;
  }
  CEnum* ed = nullptr;
  if (cxx) {
    Ent* prev = !tag ? nullptr : curClass ? curClass->scope->findTag(tag)
                             : fn         ? get(tags, tag)
                                          : curNs->findTag(tag);
    if (prev && fn && !curClass && prev->depth != depth)
      prev = nullptr;
    ed = prev && prev->tag == K_enum && prev->ty->ed ? enumOf(prev->ty) : newEnum();
    if (under && !ed->ty)
      cxxEnumType(ed, under, nullptr, false, 0);
  }
  CxxScope* esc = ed ? ed->scope : nullptr;
  // 6.7.2.2: the constants are int, or all of the enum's type where one does
  // not fit; the type is one that holds them
  i64 v = 0;
  u64 most = 0;
  bool neg = false, big = false;  // big: v is above INT64_MAX
  auto holding = [&](u32 bits) {
    u32 have = neg ? 65 - (u32)__builtin_clzll(most | 1) : 64 - (u32)__builtin_clzll(most | 1);
    return have <= bits;
  };
  Vec<Ent*> es;
  u32 scopedMark = scoped ? enter() : 0;
  while (k() != T_RBRACE) {
    Loc nl = loc();
    Sym s = ident("an enumeration constant");
    attributes();
    if (accept(T_ASSIGN)) {
      Loc vl = loc();
      Expr* ve = conditional();
      v = constOf(ve, "an enumeration constant's value", vl);
      big = v < 0 && !ve->ty->plain()->sign;
    } else if (v == INT64_MIN && es.n && es.back()->val == INT64_MAX) {
      big = true;
    }
    bool below = v < 0 && !big;
    neg |= below;
    u64 mag = below ? ~(u64)v : (u64)v;
    if (mag > most)
      most = mag;
    if (!under && !holding(64))
      cError(nl, "no integer type holds the values up to '%s'", S(s));
    auto holds = [&](Type* t) { return v == extConst(v, t->bits, t->sign); };
    Type* ety = under               ? under
                : holds(tint)       ? tint
                : holds(tuint)      ? tuint
                : holds(types.ti32) ? tlong
                : holds(types.tu32) ? tulong
                : big               ? tullong
                                    : tllong;
    Ent* e = nullptr;
    if (scoped) {
      e = A.make<Ent>();
      e->k = Ent::Enum;
      e->ty = ety;
      e->val = v;
      e->depth = depth;
      e->loc = nl;
      if (esc)
        esc->setEnt(s, e);
      if (names.n <= s)
        names.resize(s + 1);
      undo.push(Undo{s, false, names[s]});
      names[s] = e;
    } else {
      if (cxx && !fn && (curClass || curNs != globalNs)) {
        e = A.make<Ent>();
        e->k = Ent::Enum;
        e->ty = ety;
        e->val = v;
        e->depth = depth;
        e->loc = nl;
        cxxRecordScope(s, e, false);
      } else {
        e = bind(s, Ent::Enum, ety, nl);
        e->val = v;
        cxxRecordScope(s, e, false);
      }
      if (esc)
        esc->setEnt(s, e);
    }
    es.push(e);
    v = (i64)((u64)v + 1);
    if (!accept(T_COMMA))
      break;
  }
  if (scoped)
    leave(scopedMark);
  expect(T_RBRACE);
  attributes(&esp);
  Type* t = under;
  for (Type* x : {types.tu8, types.tu16, types.tu32, types.tu64})
    if (!t && (esp.packed || x->bits >= tint->bits) && holding(x->bits))
      t = !neg ? x : x->bits == 8 ? types.ti8
                 : x->bits == 16  ? types.ti16
                 : x->bits == 32  ? types.ti32
                                  : types.ti64;
  if (ed)
    t = ed->ty ? ed->ty : cxxEnumType(ed, under, esp.packed ? t : nullptr, neg, most);
  if (Ent* e = !cxx && tag && t != tuint ? get(tags, tag) : nullptr)
    if (e->tag == K_enum && e->val == ENUM_AHEAD && e->depth == depth)
      cError(l, "an enum of %s declared before its definition is not supported yet", tn(t));
  if (cxx || (!under && (t->bits > tint->bits || (t->bits == tint->bits && !t->sign && most > ~0ull >> (65 - t->bits)))))
    for (Ent* ee : es)
      ee->ty = t;
  if (tag) {
    Ent* e = nullptr;
    if (cxx && !fn && (curClass || curNs != globalNs)) {
      e = A.make<Ent>();
      e->k = Ent::Tag;
      e->ty = t;
      e->tag = K_enum;
      e->depth = depth;
      e->loc = l;
      cxxRecordScope(tag, e, true);
    } else {
      e = bind(tag, Ent::Tag, t, l);
      e->tag = K_enum;
      cxxRecordScope(tag, e, true);
    }
  }
  return t;
}

// the attributes and alignas of a class, before its name
void CParser::classAttrs(Spec& sp) {
  attributes(&sp);
  while (cxx && (key() == K_alignas || key() == K__Alignas)) {
    Loc al = loc();
    at++;
    expect(T_LPAREN);
    const u32 n = isType() ? (u32)typeName_()->align() : alignment(al);
    expect(T_RPAREN);
    sp.align = std::max(sp.align, n);
    attributes(&sp);
  }
}

Type* CParser::structType() {
  Depth _d(*this, loc());
  u8 what = key();
  at++;
  Spec ssp;
  classAttrs(ssp);
  Loc l = loc();
  if (cxx) {
    CxxScope* qsc = nullptr;
    u32 nextOff = 0;
    if (peekScopePrefix(0, qsc, nextOff)) {
      at += nextOff;
      Sym qtag = ident("a tag name");
      bool qFinal = false;
      if (isCtxKey("final")) {
        qFinal = true;
        at++;
      }
      bool qdef = k() == T_LBRACE || k() == T_COLON;
      Type* qt = nullptr;
      if (Ent* te = cxxLookupInScope(qsc, qtag, true)) {
        qt = te->ty;
      } else if (!qdef) {
        if (Ent* ee = cxxLookupInScope(qsc, qtag, false); ee && ee->k == Ent::Typedef)
          return ee->ty;
      }
      if (!qt) {
        CStruct* fwd = A.make<CStruct>();
        fwd->name = qtag;
        fwd->isUnion = what == K_union;
        fwd->isClass = what == K_class;
        fwd->ty = types.A.make<Type>();
        fwd->ty->kind = Type::Struct;
        fwd->ty->sd = fwd;
        CxxScope* csc = A.make<CxxScope>();
        csc->name = qtag;
        csc->parent = qsc;
        csc->isClass = true;
        csc->cls = fwd;
        fwd->scope = csc;
        Ent* te = A.make<Ent>();
        te->k = Ent::Tag;
        te->tag = what;
        te->ty = fwd->ty;
        te->loc = l;
        qsc->setTag(qtag, te);
        fwd->selfEnt = te;
        qt = fwd->ty;
      }
      if (qdef) {
        if (qt->sd->state)
          cError(l, "redefinition of '%s'", S(qtag));
        CStruct* savedCls = curClass;
        CxxScope* savedNs = curNs;
        if (qsc->isClass)
          curClass = qsc->cls;
        else
          curNs = qsc;
        CStruct* d = (CStruct*)qt->sd;
        d->isClass = what == K_class;
        d->isFinal = qFinal;
        if (accept(T_COLON))
          cxxParseBaseList(d);
        cxxClassBody(d, ssp);
        curClass = savedCls;
        curNs = savedNs;
      }
      return qt;
    }
  }
  Sym tag = k() == T_IDENT && !key() ? toks[at++].s : 0;
  bool isFinal = false;
  if (cxx && isCtxKey("final")) {
    isFinal = true;
    at++;
  }
  bool def = k() == T_LBRACE || (cxx && k() == T_COLON);
  Ent* e = tag ? (cxx ? (fn ? get(tags, tag) : curClass ? curClass->scope->findTag(tag)
                                                        : curNs->findTag(tag))
                      : get(tags, tag))
               : nullptr;
  // [basic.scope.pdecl]/7: only named, it is declared in the enclosing namespace
  const bool named = cxx && tag && !def && k() != T_SEMI;
  if (!e && named) {
    e = cxxLookupTag(tag);
    if (!e && !fn)  // (after the template that is read)
      e = curNs->findTag(tag);
  }
  // a definition, or 'struct S;', declares the tag in this scope
  if ((!cxx || fn) && e && e->depth != depth && (def || k() == T_SEMI))
    e = nullptr;
  auto sameTagKind = [&](u8 a, u8 b) { return a == b || (cxx && (a == K_struct || a == K_class) && (b == K_struct || b == K_class)); };
  if (e && !sameTagKind(e->tag, what))
    cError(l, "'%s' is another kind of tag", S(tag));
  if (!tag && !def)
    cError(l, "expected a tag or '{'");
  Type* t;
  if (e) {
    t = e->ty;
    if (cxx && def)
      ((CStruct*)t->sd)->isClass = what == K_class;
  } else {
    SaveVal<CStruct*> in(curClass, named && !fn ? nullptr : curClass);
    CStruct* d = A.make<CStruct>();
    d->name = tag ? tag : strtab.intern("anonymous");
    d->loc = l;
    d->isUnion = what == K_union;
    d->isClass = what == K_class;
    t = types.A.make<Type>();
    t->kind = Type::Struct;
    t->sd = d;
    d->ty = t;
    if (cxx) {
      if (fn)
        d->localId = cxxLocalStructId();
      if (fn)
        cxxKeepEnv(d);
      d->scope = A.make<CxxScope>();
      d->scope->name = d->name;
      d->scope->isClass = true;
      d->scope->cls = d;
      d->scope->parent = curClass ? curClass->scope : curNs;
      d->scope->internal = fn && !fn->pub;
    }
    if (tag) {
      const bool inner = fn && curClass && curClass->localId;  // of a local class: a name of its scope only
      Ent* te = inner ? A.make<Ent>() : bind(tag, Ent::Tag, t, l);
      if (inner)
        te->k = Ent::Tag, te->ty = t, te->depth = depth, te->loc = l;
      te->tag = what;
      if (cxx && d->scope)
        d->scope->setTag(tag, te);
      cxxRecordScope(tag, te, true);
    }
  }
  if (def) {
    if (t->sd->state)
      cError(l, "redefinition of '%s'", S(tag));
    CStruct* d = (CStruct*)t->sd;
    // of a class template's member: with the parameters named as here
    for (const CxxScope* sc = inOutOfLineReplay && replayOuter ? d->scope : nullptr; sc; sc = sc->parent)
      if (sc->cls == replayClass && sc->cls != d) {
        for (const auto& b : *replayOuter)
          d->tmplBindings.push(b);
        break;
      }
    if (cxx && fn && !d->localId)
      d->localId = cxxLocalStructId();
    d->isFinal = isFinal;
    if (cxx && !fn && tag && curClass && (curClass->tmpl || curClass->deferredOwner)) {
      d->deferredBodyTok = at;
      d->deferredOwner = curClass;
      d->deferredNs = curNs;
      d->deferredPacked = ssp.packed;
      d->deferredAlign = ssp.align;
      if (accept(T_COLON)) {
        u32 ang = 0, par = 0;
        while (at < toks.n && (ang || par || k() != T_LBRACE)) {
          if (k() == T_LT)
            ang++;
          else if (k() == T_GT && ang)
            ang--;
          else if (k() == T_SHR && ang)
            ang = ang >= 2 ? ang - 2 : 0;
          else if (k() == T_LPAREN)
            par++;
          else if (k() == T_RPAREN && par)
            par--;
          at++;
        }
      }
      if (k() == T_LBRACE)
        skipBraces();
      return t;
    }
    if (cxx && accept(T_COLON))
      cxxParseBaseList(d);
    if (cxx) {
      cxxClassBody(d, ssp);
    } else {
      members(d, ssp.packed);
      bool wasPacked = ssp.packed;
      attributes(&ssp);
      if (ssp.packed && !wasPacked)
        layoutStruct(d, true);
    }
    u32 keep = 0;
    for (u32 i = 0; i < d->members.n; i++)
      if (d->members[i].name || !d->members[i].isBit)
        d->members[keep++] = d->members[i];
    d->members.n = keep;
    t->any |= ssp.mayAlias;
    if (ssp.transparent)
      transparentUnion(t, l);
    d->reqAlign = std::max(d->reqAlign, ssp.align);
    if (ssp.align > d->align) {
      d->align = ssp.align;
      u64 sz = alignUp(d->size, d->align);
      if (sz > MAX_OBJ_SIZE)
        cError(d->loc, "%s '%s' is too large", d->what(), S(d->name));
      d->size = sz;
    }
  }
  return t;
}

void CParser::layoutStruct(CStruct* d, bool structPacked, u32 minAlign) {
  // AAPCS32 5.3 and AAPCS64 5.9: unnamed bit-fields align their struct too
  bool unnamed = (T.cc == CC_AAPCS32 || T.cc == CC_AAPCS64) && !T.macho;
  // m68k (GCC): bit-fields follow each other whatever their types, one of width 0 aligns to 16 bits,
  // one of a whole integer at such a place its structure
  const bool loose = T.cc == CC_M68K;
  u64 bit = 0, size = 0, packed = 0, whole = 0;
  Vec<Field> fs;
  d->align = minAlign;
  d->reqAlign = 0;
  d->packed = false;
  bool parts = false;
  // adjacent bit-fields, which may share the units they are stored in
  u32 run = ~0u;
  auto endRun = [&](u32 i, u64 end) {
    for (; run < i; run++)
      d->members[run].runHi = (u32)end;
    run = ~0u;
  };
  // the end of what is not a virtual base
  auto endParts = [&]() {
    parts = true;
    d->nvSize = size;
    d->nvAlign = d->align;
    if (!cxx || (d->layoutPod && !d->isEmptyClass))
      return;
    StructDecl* pd = A.make<StructDecl>();
    pd->name = d->name;
    pd->loc = d->loc;
    pd->isUnion = d->isUnion;
    if (!d->isEmptyClass) {
      pd->size = size;
      pd->fields = A.slice(fs);
    }
    pd->align = d->align;
    pd->state = 2;
    d->partTy = types.A.make<Type>();
    d->partTy->kind = Type::Struct;
    d->partTy->sd = pd;
    pd->ty = d->partTy;
    pd->partOf = d;
  };
  for (u32 i = 0; i < d->members.n; i++) {
    Member_& x = d->members[i];
    Type* t = x.ty;
    d->reqAlign = std::max(d->reqAlign, x.align);
    const Type* e = t;
    while (e->kind == Type::Array)
      e = e->elem;
    if (e->kind == Type::Struct)
      d->reqAlign = std::max(d->reqAlign, e->sd->reqAlign);
    if (x.isVirtBase && !parts)
      endParts();
    bool pk = (structPacked || x.packed) && (!cxx || t->plain()->kind != Type::Struct || ((CStruct*)t->plain()->sd)->layoutPod);
    // #pragma pack replaces a bit-field's packed attribute
    u32 al = (pk && !(x.isBit && (!x.bits || d->pack))) || (loose && x.bits) ? 1u : t->align();
    d->packed |= al < t->align();
    if (x.align > al)
      al = x.align;
    if (d->isUnion)
      bit = 0;
    CStruct* part = cxx && (x.isBase || x.overlaps) && !x.isBit && t->plain()->kind == Type::Struct ? (CStruct*)t->plain()->sd : nullptr;
    if (x.isBase)
      al = part->layoutPod ? part->align : part->nvAlign;
    if (d->pack && al > d->pack)
      al = d->pack;
    if (!x.isBit)
      endRun(i, d->isUnion ? size : alignUp((bit + 7) / 8, al));
    if (cxx && !x.isBit) {
      // Itanium C++ ABI 2.4: a part that may overlap others without its tail
      // padding, an empty one at 0 if it can be; no two objects of a class at one place
      bool empty = part && part->isEmptyClass;
      u64 at = empty ? 0 : alignUp((bit + 7) / 8, al);
      if (!d->isUnion)
        for (u64 next = alignUp((bit + 7) / 8, al); cxxPartConflict(d, i, at, size); next += al)
          at = next;
      if (part && at <= MAX_OBJ_SIZE) {
        u64 n = empty || part->layoutPod                   ? part->size
                : x.overlaps && part->dSize > part->nvSize ? part->dSize
                                                           : part->nvSize;
        x.off = at;
        x.field = empty ? -1 : (i32)fs.n;
        size = size > at + n ? size : at + n;
        if (x.overlaps && at + part->size > whole)
          whole = at + part->size;
        d->align = d->align > al ? d->align : al;
        if (!empty) {
          Field f;
          f.name = x.name;
          f.ty = part->vbases.n && !x.isBase ? t : cxxPartTy(part);
          f.off = at;
          fs.push(f);
          bit = (at + n) * 8;
          packed = at + n;
        }
        continue;
      }
      bit = at * 8;
    }
    if (x.isBit && !x.bits) {
      const u32 to = loose ? 2 : t->align();
      if (!d->isUnion) {
        bit = alignUp(bit, to * 8);
        if (bit > MAX_OBJ_BITS)
          cError(d->loc, "%s '%s' is too large", d->what(), S(d->name));
        endRun(i, bit / 8);
      }
      if ((bit + 7) / 8 > size)
        size = (bit + 7) / 8;
      if ((unnamed || loose) && to > d->align)
        d->align = to;
      continue;
    }
    if (x.bits) {
      u64 unit = t->size() * 8, pad = 0;
      if (run == ~0u)
        run = i;
      x.runLo = run < i ? d->members[run].runLo : (u32)((bit + 7) / 8);
      if (cxx && x.bits > unit) {
        // wider than its type (ABI 2.4): aligned as the largest integer it holds, the rest padding
        u32 big = T.wordBits() / 8;
        while (big * 8 > x.bits)
          big /= 2;
        al = pk ? al : al > big ? al
                                : big;
        bit = alignUp(bit, (u64)al * 8);
        pad = x.bits - unit;
        x.bits = (u32)unit;
      }
      // within the span of its type from a multiple of the type's alignment,
      // with #pragma pack right after the one before
      if (x.align)
        bit = alignUp(bit, (d->pack && x.align > d->pack ? d->pack : x.align) * 8);
      if (!pk && !d->pack && !loose && bit % (t->align() * 8) + x.bits > unit)
        bit = alignUp(bit, t->align() * 8);
      if (bit > MAX_OBJ_BITS || x.bits > MAX_OBJ_BITS - bit)
        cError(d->loc, "%s '%s' is too large", d->what(), S(d->name));
      x.bit = (u32)bit;
      if (loose && !pk && bit % 16 == 0 && x.bits >= 16 && !(x.bits & (x.bits - 1)))
        al = std::max(al, 2u);
      if (d->isUnion) {
        Field f;
        f.ty = unitType(t);
        x.field = (i32)fs.n;
        fs.push(f);
      }
      u64 lo = d->isUnion ? (bit + x.bits + 7) / 8 : bit / 8 > packed ? bit / 8
                                                                      : packed;
      if (lo > bit / 8)
        fs.back().begins++;
      u64 first = bit / 8;
      bit += x.bits;
      for (u64 b = lo; b < (bit + 7) / 8; b++) {
        Field f;
        f.name = strtab.intern("");
        f.ty = types.tu8;
        f.off = b;
        f.begins = b == first;
        fs.push(f);
      }
      bit += pad;
      if ((bit + 7) / 8 > packed)
        packed = (bit + 7) / 8;
    } else {
      u64 byteOff = alignUp(alignUp(bit, 8) / 8, al);
      u64 msz = t->size();
      if (byteOff > MAX_OBJ_SIZE || msz > MAX_OBJ_SIZE - byteOff)
        cError(d->loc, "%s '%s' is too large", d->what(), S(d->name));
      bit = byteOff * 8;
      x.off = byteOff;
      x.field = (i32)fs.n;
      Field f;
      f.name = x.name;
      f.ty = t;
      f.off = x.off;
      fs.push(f);
      bit += msz * 8;
      if (!d->isUnion)
        packed = bit / 8;
    }
    if (x.name || !x.bits || unnamed)
      d->align = d->align > al ? d->align : al;
    if ((bit + 7) / 8 > size)
      size = (bit + 7) / 8;
  }
  d->natAlign = d->align;
  if (!parts)
    endParts();
  d->dSize = d->isUnion ? size : (bit + 7) / 8;
  d->fields = A.slice(fs);
  Vec<BitField> bf;
  for (const Member_& x : d->members)
    if (x.isBit && x.bits && x.name)
      bf.push(BitField{x.name, x.ty, x.bit, x.bits});
  d->bitFields = A.slice(bf);
  u64 finalSize = alignUp(size > whole ? size : whole, d->align);
  if (finalSize > MAX_OBJ_SIZE)
    cError(d->loc, "%s '%s' is too large", d->what(), S(d->name));
  d->size = finalSize;
  // (a derived class may use the tail padding of others)
  endRun(d->members.n, !cxx || d->layoutPod ? finalSize : d->dSize);
}

// the one of the conversion function to t: classes and enums of the same name differ
Sym CParser::cxxConvName(Type* t) {
  StrBuf b;
  mangleType(b, t);
  const Sym m = b.intern();
  return std::string_view(S(m)).find_first_of("0123456789") == std::string_view::npos
             ? strtab.internf("operator %s", typeName(t))
             : strtab.internf("operator %s [%s]", typeName(t), S(m));
}

// the type behind 'operator' and the name of the conversion function to it ([class.conv.fct])
Type* CParser::cxxConvType(Declor& d, bool& cnst) {
  Spec sp;
  specifiers(sp);
  Type* t = sp.ty;
  cnst = sp.cnst;
  d.isRef = sp.isRef;
  d.isRvalRef = sp.isRvalRef;
  while (!d.isRef && accept(T_STAR)) {
    t = ptrTo(cnst ? types.constOf(t) : t);
    cnst = false;
    for (; key() == K_const || key() == K_volatile || key() == K_restrict; at++)
      if (key() == K_const)
        cnst = true;
      else if (key() == K_volatile)
        t = types.volat(t);
  }
  while (k() == T_AMP || k() == T_ANDAND) {
    d.isRvalRef = k() == T_ANDAND && (!d.isRef || d.isRvalRef);
    d.isRef = true;
    at++;
  }
  d.name = cxxConvName(t->unqual());
  return t;
}

void CParser::cxxConvDeclor(Declor& d) {
  bool cnst;
  Type* t = cxxConvType(d, cnst);
  d.isOp = true;
  d.cnst = cnst;
  d.ty = suffix(t, &d.params, cnst, false, d.isRef, &d, d.isRvalRef);
}

Sym CParser::parseOperatorName() {
  Loc l = loc();
  at++;  // consume 'operator'
  if (acceptKey(K_new)) {
    if (accept(T_LBRACK)) {
      expect(T_RBRACK);
      return strtab.intern("operator new[]");
    }
    return strtab.intern("operator new");
  }
  if (acceptKey(K_delete)) {
    if (accept(T_LBRACK)) {
      expect(T_RBRACK);
      return strtab.intern("operator delete[]");
    }
    return strtab.intern("operator delete");
  }
  if (isType()) {
    Declor d;
    bool cnst;
    cxxConvType(d, cnst);
    return d.name;
  }
  u16 tk = k();
  at++;
  switch (tk) {
  case T_PLUS: return strtab.intern("operator+");
  case T_MINUS: return strtab.intern("operator-");
  case T_STAR: return strtab.intern("operator*");
  case T_SLASH: return strtab.intern("operator/");
  case T_PERCENT: return strtab.intern("operator%");
  case T_EQ: return strtab.intern("operator==");
  case T_NE: return strtab.intern("operator!=");
  case T_LT: return strtab.intern("operator<");
  case T_LE: return strtab.intern("operator<=");
  case T_GT: return strtab.intern("operator>");
  case T_GE: return strtab.intern("operator>=");
  case C_SPACESHIP: return strtab.intern("operator<=>");
  case T_ASSIGN: return strtab.intern("operator=");
  case T_PLUSEQ: return strtab.intern("operator+=");
  case T_MINUSEQ: return strtab.intern("operator-=");
  case T_STAREQ: return strtab.intern("operator*=");
  case T_SLASHEQ: return strtab.intern("operator/=");
  case T_PERCENTEQ: return strtab.intern("operator%=");
  case T_AMPEQ: return strtab.intern("operator&=");
  case T_PIPEEQ: return strtab.intern("operator|=");
  case T_CARETEQ: return strtab.intern("operator^=");
  case T_SHLEQ: return strtab.intern("operator<<=");
  case T_SHREQ: return strtab.intern("operator>>=");
  case T_ANDAND: return strtab.intern("operator&&");
  case T_OROR: return strtab.intern("operator||");
  case T_COMMA: return strtab.intern("operator,");
  case C_INC: return strtab.intern("operator++");
  case C_DEC: return strtab.intern("operator--");
  case T_BANG: return strtab.intern("operator!");
  case T_TILDE: return strtab.intern("operator~");
  case C_ARROW: return strtab.intern(accept(T_STAR) ? "operator->*" : "operator->");
  case T_SHL: return strtab.intern("operator<<");
  case T_SHR: return strtab.intern("operator>>");
  case T_AMP: return strtab.intern("operator&");
  case T_PIPE: return strtab.intern("operator|");
  case T_CARET: return strtab.intern("operator^");
  case T_LBRACK: expect(T_RBRACK); return strtab.intern("operator[]");
  case T_LPAREN: expect(T_RPAREN); return strtab.intern("operator()");
  case T_STR: {
    if (std::string_view(S(toks[at - 1].s)) != "\"\"")
      cError(l, "expected empty string literal after 'operator'");
    if (k() != T_IDENT)
      cError(loc(), "expected literal suffix identifier after 'operator\"\"'");
    StrBuf nm;
    nm.put("operator\"\"");
    nm.put(S(toks[at++].s));
    return nm.intern();
  }
  default: cError(l, "unsupported operator overload");
  }
}

Type* CParser::typeName_(u8* rankOut, bool* isRefOut, bool* isConstOut,
                         bool* isRvalRefOut, bool* isAutoOut) {
  Spec sp;
  specifiers(sp);
  if (sp.store || sp.tls)
    cError(loc(), "a type name has no storage class");
  if (sp.align || sp.mayAlias)
    sp.ty = typedefType(sp.ty, sp, loc());
  Declor d;
  declarator(sp.ty, sp.cnst, d, sp.isRef, sp.isRvalRef, false);
  d.asType();
  if (d.name)
    cError(d.loc, "unexpected name '%s'", S(d.name));
  if (rankOut)
    *rankOut = (d.ty == sp.ty ||
                ((d.ty->plain()->kind == Type::Ptr || d.ty->plain()->kind == Type::Array) &&
                 d.ty->plain()->elem->plain() == sp.ty->plain()))
                   ? sp.rank
                   : 0;
  if (isRefOut)
    *isRefOut = d.isRef;
  if (isConstOut)
    *isConstOut = d.cnst;
  if (isRvalRefOut)
    *isRvalRefOut = d.isRvalRef;
  if (isAutoOut)
    *isAutoOut = sp.isAuto;
  return d.ty;
}

void CParser::declarator(Type* t, bool cnst, Declor& d, bool initRef, bool initRvalRef,
                         bool allowName) {
  Depth _d(*this, loc());
  if (pendingGt) {
    d.loc = loc();
    d.ty = t;
    d.cnst = cnst;
    d.isRef = initRef;
    d.isRvalRef = initRvalRef;
    return;
  }
  bool isRef = initRef;
  bool isRvalRef = initRvalRef, restr = false;
  for (;;) {
    Spec asp;
    attributes(&asp);
    // before a '*' it is the convention of the function pointed to
    if (asp.cConv) {
      if (k() == T_STAR && isFnType(t) && T.cc == CC_I386 && T.pe) {
        Type* f = t->elem;
        t = fnTypeOf(types.fn(f->elem, f->params, f->variadic, true));
      } else if (k() != T_STAR) {
        d.cConv = true;
      }
    }
    if (cxx) {
      CxxScope* qsc = nullptr;
      u32 nextOff = 0;
      if (peekScopePrefix(0, qsc, nextOff) && qsc->isClass && qsc->cls && k(nextOff) == T_STAR) {
        at += nextOff + 1;
        t = memberPtrType(qsc->cls, full(t, cnst, isRef, isRvalRef));
        cnst = false;
        isRef = false;
        isRvalRef = false;
        for (;; at++)
          if (key() == K_const)
            cnst = true;
          else if (key() == K_volatile)
            t = types.volat(t);
          else if (key() != K_restrict)
            break;
        continue;
      }
      if (k() == T_IDENT && !key() && k(1) == C_DCOLON && k(2) == T_STAR) {
        Ent* ce = cxxLookupName(toks[at].s);
        CStruct* cls = (ce && ce->k == Ent::Typedef && ce->ty->plain()->kind == Type::Struct)
                           ? (CStruct*)ce->ty->plain()->sd
                           : nullptr;
        at += 3;
        t = memberPtrType(cls, full(t, cnst, isRef, isRvalRef));
        cnst = false;
        isRef = false;
        isRvalRef = false;
        for (;; at++)
          if (key() == K_const)
            cnst = true;
          else if (key() == K_volatile)
            t = types.volat(t);
          else if (key() != K_restrict)
            break;
        continue;
      }
    }
    if (accept(T_STAR)) {
      t = ptrTo(cnst ? types.constOf(t) : t);
      cnst = false;
      isRef = false;
      isRvalRef = false;
      restr = false;
      for (;; at++)
        if (key() == K_const)
          cnst = true;
        else if (key() == K__Atomic)
          t = atomicType(t, loc());
        else if (key() == K_volatile)
          t = volatOf(t);
        else if (key() == K_restrict)
          restr = true;
        else
          break;
      continue;
    }
    if (cxx && accept(T_ANDAND)) {
      if (!isRef) {
        isRef = true;
        isRvalRef = true;
      }
      acceptKey(K_restrict);
      continue;
    }
    if (cxx && accept(T_AMP)) {
      isRef = true;
      isRvalRef = false;
      acceptKey(K_restrict);
      continue;
    }
    break;
  }
  bool isMemPtrParen = false;
  if (cxx && k() == T_LPAREN) {
    CxxScope* qsc = nullptr;
    u32 nextOff = 0;
    if ((peekScopePrefix(1, qsc, nextOff) && k(nextOff) == T_STAR) ||
        (k(1) == T_IDENT && !key(1) && k(2) == C_DCOLON && k(3) == T_STAR))
      isMemPtrParen = true;
  }
  if (k() == T_LPAREN &&
      (isMemPtrParen || atAttrDeclor(1) ||
       (k(1) != T_RPAREN && k(1) != T_ELLIPSIS && !isType(1) &&
        !(cxx && (k(1) == T_IDENT && !key(1) && k(2) != T_RPAREN && k(2) != T_LBRACK && k(2) != T_LPAREN))))) {
    u32 in = at;
    skipParens();
    Vec<Param_> ps;
    t = suffix(t, &ps, cnst, false, isRef, &d, isRvalRef, d.attrs && d.attrs->isAuto && t->kind == Type::Void);
    u32 end = at;
    at = in + 1;
    declarator(t, cnst, d);
    expect(T_RPAREN);
    at = end;
    if (!d.ownParams)
      d.params = std::move(ps);
    return;
  }
  d.loc = loc();
  if (cxx) {
    CxxScope* qsc = nullptr;
    u32 nextOff = 0;
    if (peekScopePrefix(0, qsc, nextOff)) {
      at += nextOff;
      d.qualScope = qsc;
    }
    if (key() == K_operator) {
      d.name = parseOperatorName();
      d.isOp = true;
      attributes();
    } else if (k() == T_TILDE && k(1) == T_IDENT && !key(1)) {
      at++;
      d.name = toks[at++].s;
      d.isDtor = true;
    } else if (k() == T_IDENT && !key() && (allowName || (!isCtxKey("override") && !isCtxKey("final")))) {
      d.name = toks[at++].s;
      attributes(d.attrs);
    }
    if (d.tmplArgs && d.name && k() == T_LT) {
      const Ent* e = cxxLookupInScope(d.qualScope ? d.qualScope : curClass ? curClass->scope
                                                                           : curNs,
                                      d.name, false);
      parseTemplateArgs(*d.tmplArgs, e && e->k == Ent::VarTmpl ? &e->vtmpl->params : nullptr);
    }
  } else if (k() == T_IDENT && !key()) {
    d.name = toks[at++].s;
  }
  d.params.clear();
  d.isRef = isRef;
  d.isRvalRef = isRvalRef;
  CStruct* savedCls = curClass;
  if (d.qualScope && d.qualScope->isClass && d.qualScope->cls)
    curClass = d.qualScope->cls;
  CxxScope* in = d.qualScope;
  while (in && in->isClass)
    in = in->parent;
  SaveVal<CxxScope*> ns(curNs, in && !fn ? in : curNs);
  d.ownParams = k() == T_LPAREN;
  d.ty = suffix(t, &d.params, cnst, false, isRef, &d, isRvalRef);
  d.toFn = isRef && isFnType(t) && d.ty == t;
  d.ofResult = d.ty != t && isFnType(d.ty);
  curClass = savedCls;
  d.cnst |= cnst;
  d.restr = restr && d.ty == t;
}

// what follows the parameters ps of the function d with the result t
void CParser::cxxFnSpecs(const Vec<Param_>& ps, Declor& d, Type*& t) {
  auto pure = [&] {
    if (k() == T_ASSIGN && k(1) == C_NUM && std::string_view(S(peek(1).s)) == "0") {
      d.isPure = true;
      at += 2;
    }
  };
  for (;; at++) {
    if (key() == K_const) {
      d.isConstMethod = true;
    } else if (key() == K_volatile) {
      d.isVolatileMethod = true;
    } else if (k() == T_AMP) {
      d.refQual = 1;
    } else if (k() == T_ANDAND) {
      d.refQual = 2;
    } else if (key() == K_noexcept || key() == K_throw) {
      at++;
      d.noexc = k() != T_LPAREN || k(1) == T_RPAREN;
      d.noexcTok = d.noexc ? 0 : at + 1;
      if (k() == T_LPAREN && !d.name && !d.noexc)
        // of a type
        d.noexc = constCond("noexcept");
      else if (k() == T_LPAREN)
        skipParens();
      at--;
    } else if (key() == K_requires) {
      d.reqTok = at + 1;
      cxxSkipRequiresClause();
      at--;
    } else if (d.lambda && key() == K_mutable) {
      d.isConstMethod = false;
    } else if (d.lambda && key() == K___attribute__) {
      attributes(d.lambda);
      at--;
    } else if (!isCtxKey("override") && !isCtxKey("final") && !(d.lambda && (key() == K_constexpr || key() == K_consteval))) {
      break;
    }
  }
  pure();
  // C++11 trailing return type: auto f(...) -> Ret (parameter names are in scope)
  if (!accept(C_ARROW))
    return;
  SaveVal<CStruct*> cls(curClass, d.qualScope && d.qualScope->isClass && d.qualScope->cls ? d.qualScope->cls : curClass);
  SaveVal<Var*> obj(thisVar, thisVar);
  SaveVal<bool> cnst(thisConst, thisConst);
  if (curClass && !d.lambda)
    cxxDeclThis(d.isConstMethod, d.isVolatileMethod);
  const u32 mark = enter();
  cxxBindParams(ps, d.emptyPacks);
  bool isAuto = false;
  t = typeName_(nullptr, &d.isRef, &d.cnst, &d.isRvalRef, &isAuto);
  leave(mark);
  d.isTrailing = true;
  d.hasTrailingRet = !isAuto || t->kind != Type::Void;
  while (isCtxKey("override") || isCtxKey("final"))
    at++;
  pure();
}

Type* CParser::suffix(Type* t, Vec<Param_>* params, bool cnst, bool param, bool retRef, Declor* decl,
                      bool retRvalRef, bool autoArray) {
  Loc l = loc();
  Depth _d(*this, l);
  if (k(1) != T_LBRACK && accept(T_LBRACK)) {
    while (key() == K_static || key() == K_const || key() == K_restrict || key() == K_volatile ||
           key() == K__Atomic)
      at++;
    u64 n = 0;
    CxxTmplArg dep;
    Expr* vlaLen = nullptr;
    if (param) {
      // a parameter is a pointer, its length only evaluated by the function
      decl->lenTok = !cxx && k() != T_RBRACK && !(k() == T_STAR && k(1) == T_RBRACK) ? at : 0;
      for (u32 nest = 0; at < toks.n && (nest || k() != T_RBRACK); at++) {
        nest += k() == T_LBRACK;
        nest -= k() == T_RBRACK;
      }
    } else if (paramDepth && k() == T_STAR && k(1) == T_RBRACK) {
      // of unspecified length, in a prototype
      at++;
      vlaLen = num(1, tuintptr(), l);
    } else if (depSig && k() != T_RBRACK && cxxDepArg(skipGroup(at - 1) - 1, dep)) {
      n = depLen + (u64)dep.val;
    } else if (k() != T_RBRACK) {
      Expr* e = assignment();
      e = foldWord(e, l);
      if (e->k != EK::Int) {
        if (!fn && !paramDepth)
          cError(l, "variably modified type at file scope");
        vlaLen = e;
      } else {
        if ((i64)e->ival < 0 && e->ty->sign)
          cError(l, "an array's length has to be positive");
        n = e->ival;
      }
    }
    expect(T_RBRACK);
    t = suffix(t, nullptr, cnst, false, false, nullptr, false, autoArray);
    if (isFnType(t))
      cError(l, "an array of functions");
    // Windows' headers have parameters '[]' of structs not complete yet
    // In auto (*p)[N] the element type is a placeholder until the initializer.
    if (!autoArray && !(param && T.pe && !complete(t)))
      needComplete(t, l);
    if (vlaLen || isVla(t))
      return vlaArray(t, vlaLen ? vlaLen : num(n, tuintptr(), l));
    u64 es = t->size();
    if (dep.isType && (n > MAX_OBJ_SIZE || (es && n > MAX_OBJ_SIZE / es)))
      cError(l, "array too large");
    return types.array(t, n);
  }
  if (k() == T_LPAREN) {
    // In C++, 'T x(expr)' is direct-initialization, not a function declarator.
    if (cxx && !param && (fn || !curClass || decl->qualScope) && decl && decl->name && !decl->isOp && k(1) != T_RPAREN && k(1) != T_ELLIPSIS &&
        !(k(1) == T_LBRACK && k(2) == T_LBRACK) && key(1) != K___attribute__ && cxxArgsAt(1))
      return t;
    at++;
    Vec<Param_> ps;
    Vec<Type*> ts;
    u32 mark = enter();
    CStruct* savedParamCls = curClass;
    if (cxx && decl && decl->qualScope && decl->qualScope->isClass && decl->qualScope->cls)
      curClass = decl->qualScope->cls;
    if (k() == T_RPAREN) {
      if (!cxx && !c23)
        ts.push(tnoproto);
    } else if (key() == K_void && k(1) == T_RPAREN) {
      at++;
    } else if (const u32 past = decl && decl->oldStyle && !isType() ? skipGroup(at - 1) - at : 0;
               past && (k(1) == T_COMMA || k(1) == T_RPAREN) && (k(past) == T_LBRACE || k(past) == T_RPAREN || isType(past))) {
      do {
        const Loc pl = loc();
        ps.push(Param_{ident("a parameter"), nullptr, pl});
      } while (accept(T_COMMA));
      ts.push(tnoproto);
    } else {
      const u32 close = skipGroup(at - 1) - 1;
      paramDepth += !cxx;
      do {
        if (accept(T_ELLIPSIS)) {
          ts.push(tdots);
          break;
        }
        // [temp.variadic]: a pattern with '...' declares a parameter for each element
        const u32 start = at, end = cxx ? cxxFindTop(T_COMMA, at, close) : 0;
        u32 dots = cxx ? cxxPackEnd(at, end) : 0, n = 1;
        Vec<Pair<Sym, Ent*>> packs;
        for (u32 t = start; t < dots; t++)
          if (Ent* e = toks[t].k == T_IDENT ? cxxLookupName(toks[t].s) : nullptr; e && e->k == Ent::Pack) {
            packs.push(makePair(toks[t].s, e));
            n = e->packElems ? e->packElems->n : 0;
          }
        if (!packs.n)
          dots = 0;
        Sym pName = dots && end > dots + 1 ? toks[dots + 1].s : 0;
        if (!n && pName && decl)
          decl->emptyPacks.push(pName);
        // [basic.scope.param]: the parameters before it are in scope
        static const Vec<Sym> none;
        const Vec<Sym>& empty = decl ? decl->emptyPacks : none;
        bool uses = false;
        for (u32 t = start; cxx && t < end && ps.n + empty.n; t++) {
          for (u32 i = 0; toks[t].k == T_IDENT && i < ps.n; i++)
            uses |= toks[t].s == ps[i].name || toks[t].s == ps[i].packName;
          for (u32 i = 0; toks[t].k == T_IDENT && i < empty.n; i++)
            uses |= toks[t].s == empty[i];
        }
        const u32 before = uses ? enter() : 0;
        if (uses)
          cxxBindParams(ps, empty);
        for (u32 pi = 0; pi < n; pi++) {
          at = start;
          u32 patMark = enter();
          for (const auto& pk : packs)
            if (pk.second->packElems && pi < pk.second->packElems->n)
              cxxBindTmplArg(pk.first, (*pk.second->packElems)[pi], l);
          Spec sp;
          specifiers(sp);
          if (sp.tls)
            cError(loc(), "'_Thread_local' is not allowed on a parameter");
          Declor d;
          paramDeclarator(sp.ty, sp.cnst, d, sp.isRef, sp.isRvalRef);
          d.asType();
          Type* p = d.ty;
          if (!d.isRef)
            p = p->kind == Type::Array ? types.ptr(full(p, d.cnst)->elem) : isFnType(p) ? p->elem
                                                                                        : p;
          if (p->kind == Type::Void && !(d.isRef && isFnType(p)))
            cError(d.loc, "a parameter of type void");
          leave(patMark);
          if (dots)
            d.name = pName ? strtab.internf("%s__%u", S(pName), pi) : 0;
          else
            attributes();
          p = vecOn(p);
          u32 defStart = 0, defEnd = 0;
          if (cxx && accept(T_ASSIGN)) {
            defStart = at;
            u32 nest = 0;
            for (u32 ang = 0; at < toks.n && (nest || ((ang || k() != T_COMMA) && k() != T_RPAREN)); at++)
              if (k() == T_LPAREN || k() == T_LBRACK || k() == T_LBRACE)
                nest++;
              else if (k() == T_RPAREN || k() == T_RBRACK || k() == T_RBRACE)
                nest--;
              else if (!nest && k() == T_LT)
                ang += toks[at - 1].k == T_IDENT && !cxxValueTok(at - 1);
              else if (!nest && (k() == T_GT || k() == T_SHR))
                ang -= std::min(ang, k() == T_SHR ? 2u : 1u);
            defEnd = at;
          }
          if (depSig && dots && cxxDependent(p)) {
            p = cxxDots(full(p, d.cnst, d.isRef, d.isRvalRef));
            d.isRef = d.isRvalRef = d.cnst = false;
          }
          ps.push(Param_{d.name, p, d.loc,
                         (p == sp.ty || (p->plain()->kind == Type::Ptr && p->plain()->elem->plain() == sp.ty->plain()))
                             ? sp.rank
                             : (u8)0,
                         d.isRef, d.isRvalRef, d.cnst, defStart, defEnd, pName});
          if (!cxx)
            paramVar(ps.back(), d);
          ts.push(d.isRef ? full(p, d.cnst, true, d.isRvalRef) : cxx ? p->unqual()
                                                                     : fixedType(p->unqual()));
        }
        if (uses)
          leave(before);
        if (dots)
          at = end;
      } while (accept(T_COMMA));
      paramDepth -= !cxx;
    }
    expect(T_RPAREN);
    if (cxx && decl) {
      cxxFnSpecs(ps, *decl, t);
      if (decl->isTrailing) {
        retRef = decl->isRef;
        retRvalRef = decl->isRvalRef;
        cnst = decl->cnst;
      }
    }
    curClass = savedParamCls;
    leave(mark);
    if (params)
      *params = std::move(ps);
    t = suffix(t, nullptr, cnst);
    if (!retRef && (isFnType(t) || t->kind == Type::Array))
      cError(l, "a function cannot give a function or an array");
    Type* retAst = cxx ? full(t, cnst, retRef, retRvalRef) : t->unqual();
    ts.push(retAst);
    ts.pop();
    Type* fnPtr = types.fn(retAst, ts);
    if (cxx)
      noFloat16(fnPtr, l);
    if (cxx && decl) {
      u8 quals = (decl->isConstMethod ? FQ_CONST : 0) | (decl->isVolatileMethod ? FQ_VOLATILE : 0) |
                 (decl->refQual == 1 ? FQ_LREF : decl->refQual == 2 ? FQ_RREF
                                                                    : 0) |
                 (decl->noexc && cxxStd >= 2017 ? FQ_NOEXCEPT : 0);
      fnPtr = fnQuals(fnPtr, quals);
    }
    return fnTypeOf(fnPtr);
  }
  return t;
}

// the variable of the parameter p in C, which the lengths of arrays after it may use
void CParser::paramVar(Param_& p, const Declor& d) {
  p.isConst &= d.ty->kind != Type::Array;  // of an array the elements are
  p.var = A.make<Var>();
  p.var->name = d.name;
  p.var->ty = p.ty;
  p.var->loc = d.loc;
  p.var->mut = p.var->param = true;
  p.lenTok = d.lenTok;
  p.var->restr = d.restr;
  if (d.name)
    bindParam(p);
}

// 6.9.1p6: the declarations of the parameters that d names, before its body
void CParser::oldStyleParams(Declor& d) {
  u32 mark = enter();
  paramDepth++;
  while (k() != T_LBRACE) {
    Spec sp;
    specifiers(sp);
    if (sp.tls || (sp.store && sp.store != K_register))
      cError(loc(), "a parameter has no storage class but 'register'");
    do {
      Declor pd;
      paramDeclarator(sp.ty, sp.cnst, pd);
      attributes();
      Param_* p = nullptr;
      for (Param_& x : d.params)
        if (x.name == pd.name)
          p = &x;
      if (!p)
        cError(pd.loc, "'%s' is no parameter", pd.name ? S(pd.name) : "");
      if (p->ty)
        cError(pd.loc, "redefinition of '%s'", S(pd.name));
      p->ty = pd.ty->kind == Type::Array ? types.ptr(full(pd.ty, pd.cnst)->elem) : isFnType(pd.ty) ? pd.ty->elem
                                                                                                   : pd.ty;
      if (p->ty->kind == Type::Void)
        cError(pd.loc, "a parameter of type void");
      p->isConst = pd.cnst;
      p->rank = p->ty == sp.ty ? sp.rank : 0;
      paramVar(*p, pd);
    } while (accept(T_COMMA));
    expect(T_SEMI);
  }
  paramDepth--;
  leave(mark);
  for (const Param_& p : d.params)
    if (!p.ty)
      cError(p.loc, "the parameter '%s' has no type", S(p.name));
}

// the type by which the parameters of d are passed: with the default argument
// promotions, else as a prototype before declares them (6.7.6.3p15)
Type* CParser::oldStyleType(const Declor& d, Type* ft, Type* proto) {
  Vec<Type*> ts;
  for (const Param_& p : d.params) {
    Type* t = p.ty->unqual();
    ts.push(t->plain() == types.tf32 ? types.tf64 : isInt(t) ? promoted(t)
                                                             : t);
  }
  if (!noproto(proto)) {
    bool same = !variadic(proto) && proto->params.n == ts.n && compatible(proto->elem, ft->elem);
    for (u32 i = 0; same && i < ts.n; i++)
      same = compatible(proto->params[i], ts[i]) || compatible(proto->params[i], d.params[i].ty);
    if (!same)
      cError(d.loc, "'%s' is declared with another type", S(d.name));
    return types.fn(ft->elem, proto->params);
  }
  return types.fn(ft->elem, ts);
}

void CParser::paramDeclarator(Type* t, bool cnst, Declor& d, bool initRef, bool initRvalRef) {
  u32 i = at;
  while (k() == T_STAR || key() == K_const || key() == K_volatile || key() == K_restrict || key() == K__Atomic)
    at++;
  bool arr = k() == T_LBRACK || (k() == T_IDENT && !key() && k(1) == T_LBRACK);
  at = i;
  if (!arr) {
    declarator(t, cnst, d, initRef, initRvalRef);
    return;
  }
  for (;;)
    if (accept(T_STAR)) {
      t = ptrTo(cnst ? types.constOf(t) : t);
      cnst = false;
    } else if (key() == K_const) {
      cnst = true;
      at++;
    } else if (key() == K__Atomic) {
      t = atomicType(t, loc());
      at++;
    } else if (key() == K_volatile) {
      t = volatOf(t);
      at++;
    } else if (key() == K_restrict) {
      at++;
    } else {
      break;
    }
  d.loc = loc();
  if (k() == T_IDENT)
    d.name = toks[at++].s;
  attributes();
  d.ty = suffix(t, nullptr, cnst, true, false, &d);
  d.cnst = cnst;
}

Expr* CParser::rv(Expr* e) {
  if (cxx && e->k == EK::If && e->st && e->st->then_ && e->st->then_->tail && e->st->then_->e && e->st->else_ &&
      e->st->else_->tail && e->st->else_->e) {
    Expr *a = rv(e->st->then_->e), *b = rv(e->st->else_->e);
    if (a != e->st->then_->e || b != e->st->else_->e) {
      Type* rt = e->ty->unqual();
      Stmt* s = mkS(SK::If, e->loc);
      s->e = e->st->e;
      s->then_ = exprStmt(a);
      s->else_ = exprStmt(b);
      s->ty = s->then_->ty = s->else_->ty = rt;
      s->then_->tail = s->else_->tail = true;
      Expr* r = mk(EK::If, rt, e->loc);
      r->st = s;
      r->cRank = e->cRank;
      return r;
    }
  }
  if (cxx && e->k == EK::Block && e->st && e->st->body.n && e->st->body[e->st->body.n - 1]->tail &&
      e->st->body[e->st->body.n - 1]->e) {
    Expr* tail = e->st->body[e->st->body.n - 1]->e;
    Expr* t = rv(tail);
    if (t != tail) {
      Vec<Stmt*> ss;
      for (u32 i = 0; i + 1 < e->st->body.n; i++)
        ss.push(e->st->body[i]);
      return seq(ss, t);
    }
  }
  if (e->k == EK::Index && e->a && e->a->k == EK::Str && e->b && e->b->k == EK::Int) {
    i64 idx = (i64)e->b->ival;
    std::string_view sv = strtab.str(e->a->sym);
    if (idx >= 0 && (u64)idx <= sv.size()) {
      u8 ch = (u64)idx < sv.size() ? (u8)sv[(size_t)idx] : 0;
      return num((u64)(e->ty->plain()->sign ? (i64)(i8)ch : (i64)ch), e->ty->unqual(), e->loc);
    }
  }
  if (cxx && e->k == EK::Name && e->var && e->var->value &&
      (e->var->value->k == EK::Int || e->var->value->k == EK::Float)) {
    if (e->var->value->k == EK::Float)
      return e->var->value;
    return num(e->var->value->ival, e->ty->unqual(), e->loc);
  }
  if (isVla(e->ty))
    return retype(vlaPtr(e), types.ptr(e->ty->elem));
  if (isFnType(e->ty))
    return e->k == EK::Deref ? retype(e->a, e->ty->elem) : addrOf(e, e->ty->elem);
  if (e->ty->kind == Type::Array) {
    Expr* r = addrOf(e, types.ptr(full(e->ty, e->cConst)->elem));
    r->cRank = e->cRank;
    return r;
  }
  if (e->ty->atom && isLval(e))
    return atomLoad(addrOf(e, types.ptr(e->ty)), e->ty->unqual(), MO_SEQ_CST, e->loc);
  if (isBits(e)) {
    BitRef r = bitRefs[(u32)e->ival];
    Vec<BitPart> ps;
    bitParts(r, false, ps);
    Vec<Stmt*> ss;
    if (ps.n > 1)
      r = bitRefs[(u32)once(e, ss)->ival];
    Vec<Expr*> units;
    for (const BitPart& p : ps)
      units.push(bitUnit(r, p, e->loc));
    Expr* x = bitValue(r, ps, units, e->ty, e->loc);
    return ss.n ? seq(ss, x) : x;
  }
  // the ABIs leave the bits above the width undefined
  if (e->ty->id.width && (isLval(e) || e->k == EK::Call))
    return as(extended(e, e->ty->id.width), e->ty);
  return e;
}

Expr* CParser::cast(Expr* e, Type* t) { return typed(castRep(e, t), e->ty, t); }

// e, the value of a from in t's representation, as a t: a _BitInt's bits above its width extend it
Expr* CParser::typed(Expr* e, Type* from, Type* t) {
  const u32 n = t->id.width, fn = from->id.width ? from->id.width : from->kind == Type::Bool ? 1
                                                                : from->isInt()              ? from->bits
                                                                                             : ~0u;
  if (!n || (from->sign == t->sign ? fn <= n : !from->sign && fn < n))
    return as(e, t);
  if (e->k == EK::Int)
    return num(e->ival, t->unqual(), e->loc);
  return as(extended(e, n), t);
}

Expr* CParser::extended(Expr* e, u32 n) {
  Type *t = e->ty->plain(), *ut = t->bits == 64 ? types.tu64 : types.tu32;
  if (n == t->bits)
    return e;
  if (!t->sign)
    return cast(mkBin(T_AMP, cast(e, ut), num((1ull << n) - 1, ut, e->loc), ut, e->loc), t);
  Expr* x = shift(T_SHL, cast(e, ut), ut->bits - n);
  return cast(shift(T_SHR, cast(x, ut->bits == 64 ? types.ti64 : types.ti32), ut->bits - n), t);
}

// what casts (expl) and implicit conversions to want have in common, null for the others
Expr* CParser::converted(Expr* e, Type* want, bool expl) {
  Type *t = want->plain(), *f = e->ty->plain();
  if (f == t)
    return e;
  if (cxx)
    if (Expr* c = cxxMemberPtrCast(e, t, expl))
      return c;
  if (vecElemOf(f) || vecElemOf(t))
    if (Expr* c = vecConvert(e, t, expl))
      return c;
  checkFloatCast(f, t, e->loc);
  if (e->k == EK::Float && t->isFloat())
    return fnum(fval(e), t, e->loc);
  if (e->k == EK::Int && t->isFloat())
    return intToFloatConst(e, t);
  if (e->k == EK::Float && t->isInt())
    return num(fval(e).trunc(), t, e->loc);
  if (cxx && t->kind == Type::Ptr && f->kind == Type::Ptr && t->elem->plain()->kind == Type::Struct && f->elem->plain()->kind == Type::Struct) {
    CStruct *to = (CStruct*)t->elem->plain()->sd, *from = (CStruct*)f->elem->plain()->sd;
    if (to != from && isBaseOf(to, from)) {
      if (!expl)
        cxxCheckBase(from, to, e->loc);
      return cxxToBase(e, to, e->loc, true);
    }
    if (expl && to != from && isBaseOf(from, to))
      return cxxToDerived(e, to, e->loc, true);
  }
  if (t->kind == Type::Void)
    return nullptr;
  // (a class has constructors and conversion functions, below)
  auto isClass = [&](Type* x) { return cxx && x->kind == Type::Struct && !cxxPlain((CStruct*)x->sd); };
  if (wideOf(t) && !isClass(f) && !complexElemOf(f))
    return toWide(e, t);
  if (wideOf(f) && !isClass(t) && !complexElemOf(t))
    return fromWide(e, t);
  if (Type* te = complexElemOf(t))
    return makeComplex(e, t, te, e->loc);
  if (Type* fe = complexElemOf(f)) {
    if (t->kind == Type::Bool)
      return isTrue(e);
    if (t->isNum() || wideOf(t))
      return cast(complexPart(e, fe, false, e->loc), t);
  }
  if (cxx && t->kind == Type::Struct && f->kind == Type::Struct && isBaseOf((CStruct*)t->sd, (CStruct*)f->sd)) {
    cxxCheckBase((CStruct*)f->sd, (CStruct*)t->sd, e->loc);
    if (isLval(e))
      return deref(cxxToBase(addrOf(e, types.ptr(f)), (CStruct*)t->sd, e->loc), e->loc);
    Vec<Stmt*> pre;
    Var* tmp = newVar(strtab.internf("__sl_%u", statics++), f, e->loc);
    tmp->mem = true;
    pre.push(let(tmp, e, e->loc));
    return seq(pre, deref(cxxToBase(addrOf(nameOf(tmp, e->loc), types.ptr(f)), (CStruct*)t->sd, e->loc), e->loc));
  }
  if (cxx && f->kind == Type::Struct)
    if (Expr* c = cxxTryConvOp(e, want, expl, e->loc))
      return c;
  return cxx && t->kind == Type::Struct ? cxxTryConvCtor(e, (CStruct*)t->sd, expl, e->loc) : nullptr;
}

Expr* CParser::castRep(Expr* e, Type* t) {
  e = cxxChosen(e, t);
  if (Expr* c = converted(e, t, true))
    return c;
  Type* f = e->ty->plain();
  t = t->plain();
  if (t->kind == Type::Void)
    return retypeVoid(e);
  if (cxx && t->kind == Type::Bool && findMemberPtr(e->ty))
    return isTrue(e);
  if (!isScalar(f) || !isScalar(t) || (f->isFloat() && isPtr(t)) || (isPtr(f) && t->isFloat()))
    cError(e->loc, "cannot convert %s to %s", tn(f), tn(t));
  if (t->kind == Type::Bool)
    return isTrue(e);
  if (e->k == EK::Int && !isPtr(t))
    return num(e->ival, t, e->loc);
  // _Bool and floats through int
  if (f->kind == Type::Bool && t->isFloat())
    e = retype(e, tint);
  if (isPtr(t) && isInt(f) && f->size() < types.ptrBytes)
    e = cast(e, f->sign ? tintptr() : tuintptr());
  return retype(e, t);
}

Expr* CParser::convert(Expr* e, Type* t, const char* what) {
  Expr* x = convertRep(e, t, what);
  return t->id.width ? typed(x, rv(e)->ty, t) : as(x, t);
}

// C11 6.2.7, as far as types are kept apart here; integers of either sign alike
bool CParser::compatible(Type* x, Type* y) const {
  Type *p = x->plain(), *q = y->plain();
  if (p->kind != q->kind)
    return false;
  switch (p->kind) {
  case Type::Int: return p->bits == q->bits && x->id.width == y->id.width;
  case Type::Ptr:
    return x->elem->isConst() == y->elem->isConst() && x->elem->vol == y->elem->vol && compatible(x->elem, y->elem);
  case Type::Array: return (!x->len || !y->len || x->len == y->len) && compatible(x->elem, y->elem);
  case Type::Fn:
    if (p == q)
      return true;
    if (!compatible(x->elem, y->elem))
      return false;
    if (noproto(x) || noproto(y))
      return true;
    for (u32 i = 0; i < x->params.n && x->params.n == y->params.n; i++)
      if (!compatible(x->params[i], y->params[i]))
        return false;
    return x->params.n == y->params.n;
  default: return p == q;
  }
}

// 6.5.16.1: warns where a pointer f becomes the pointer t of another type, or loses a qualifier
void CParser::checkPointers(Type* t, Type* f, const char* what, const Loc& l) {
  bool fns = t->kind == Type::Fn && f->kind == Type::Fn;
  Type *te = t->kind == Type::Ptr ? t->elem : t, *fe = f->kind == Type::Ptr ? f->elem : f;
  if (te->plain()->kind != Type::Void && fe->plain()->kind != Type::Void && !compatible(te, fe))
    warnAt(W_INCOMPATIBLE_POINTER, l, "%s: %s from the incompatible %s", what, tn(t), tn(f));
  else if (!fns && ((fe->isConst() && !te->isConst()) || (fe->vol && !te->vol)))
    warnAt(W_DISCARDED_QUALIFIERS, l, "%s: %s from a pointer to %s data", what, tn(t), fe->isConst() && !te->isConst() ? "const" : "volatile");
}

// 6.5.8, 6.5.9: comparisons other compilers only warn of, one with an integer as a pointer's
void CParser::comparePointers(Expr*& a, Expr*& b, const Loc& l) {
  if (isNullConst(a) || isNullConst(b))
    return;
  if (isPtr(a->ty) && isPtr(b->ty)) {
    Type *x = a->ty->kind == Type::Ptr ? a->ty->elem : a->ty, *y = b->ty->kind == Type::Ptr ? b->ty->elem : b->ty;
    Type *p = x->plain(), *q = y->plain();
    if (p->kind != Type::Void && q->kind != Type::Void && (!compatible(x, y) || (p->kind == Type::Int && p->sign != q->sign)))
      warnAt(W_DISTINCT_POINTERS, l, "comparison of the distinct pointer types %s and %s", tn(a->ty), tn(b->ty));
  } else if (isInt(a->ty) || isInt(b->ty)) {
    warnAt(W_POINTER_COMPARE, l, "comparison between pointer and integer");
    Expr*& n = isPtr(a->ty) ? b : a;
    n = cast(n, isPtr(a->ty) ? a->ty : b->ty);
  }
}

Expr* CParser::convertRep(Expr* e, Type* t, const char* what) {
  e = cxxChosen(e, t);
  if (cxx && t->plain()->kind == Type::Struct && e->ty->plain()->kind == Type::Array)
    if (Expr* c = cxxTryConvCtor(e, (CStruct*)t->plain()->sd, false, e->loc))
      return c;
  e = rv(e);
  Type *want = t, *f = e->ty->plain();
  t = t->plain();
  if (!cxx && isPtr(t) && isPtr(f) && want != e->ty && !isNullConst(e))
    checkPointers(want, e->ty, what, e->loc);
  if ((wideOf(t) && isPtr(f)) || (wideOf(f) && isPtr(t)))
    cError(e->loc, "%s: %s from %s needs a cast", what, tn(t), tn(f));
  if (Expr* c = converted(e, want, false))
    return c;
  if (t->kind == Type::Struct && ((CStruct*)t->sd)->transparent && std::string_view(what) == "argument" &&
      (isPtr(f) || isNullConst(e))) {
    CStruct* cs = (CStruct*)t->sd;
    for (u32 k = 0; k < cs->fields.n; k++) {
      Type* mt = cs->fields[k].ty->plain();
      if (isNullConst(e) || mt->elem->plain()->kind == Type::Void || f->elem->plain()->kind == Type::Void ||
          mt->elem->plain() == f->elem->plain()) {
        Expr* lit = mk(EK::StructLit, t, e->loc);
        Vec<Expr*> args;
        args.resize(cs->fields.n);
        args[k] = cast(e, cs->fields[k].ty);
        lit->args = A.slice(args);
        return lit;
      }
    }
  }
  if (t->kind == Type::Struct || f->kind == Type::Struct || f->kind == Type::Void || t->kind == Type::Void)
    cError(e->loc, "%s: expected %s, found %s", what, tn(t), tn(f));
  if ((isPtr(t) && !isPtr(f) && !isNullConst(e)) || (isPtr(f) && !isPtr(t) && t->kind != Type::Bool))
    cError(e->loc, "%s: %s from %s needs a cast", what, tn(t), tn(f));
  return cast(e, t);
}

Expr* CParser::binary(Tok op, Expr* a, Expr* b, const Loc& l) {
  if (cxx) {
    Expr* ops[] = {a, b};
    const char* name = tokToOpName(op);
    if (Expr* ov = name ? cxxOperator(name, ops, countof(ops), l, op) : nullptr)
      return ov;
    a = ops[0];
    b = ops[1];
    if (vecElemOf(a->ty) || vecElemOf(b->ty))
      return vecBinary(op, a, b, l);
    if ((op == T_EQ || op == T_NE) && memberPtrs.n && (findMemberPtr(a->ty) || findMemberPtr(b->ty))) {
      Expr* r = cxxMemberPtrEq(rv(a), rv(b), l);
      return op == T_EQ ? r : unary(T_BANG, r, l);
    }
    bool aSt = a->ty->plain()->kind == Type::Struct, bSt = b->ty->plain()->kind == Type::Struct;
    if (aSt != bSt && op != T_ANDAND && op != T_OROR) {  // those convert each operand to bool
      if (aSt) {
        if (Expr* cv = cxxTryConvOp(a, b->ty->unqual(), false, l))
          a = cv;
      } else {
        if (Expr* cv = cxxTryConvOp(b, a->ty->unqual(), false, l))
          b = cv;
      }
    }
  }
  if (vecElemOf(a->ty) || vecElemOf(b->ty))
    return vecBinary(op, a, b, l);
  if (cxx && (u16)op == C_SPACESHIP) {
    a = wideOf(a->ty) ? rv(a) : promote(a);
    b = wideOf(b->ty) ? rv(b) : promote(b);
    bool fp = a->ty->isFloat() || b->ty->isFloat();
    CStruct* ordS = cxxOrdering(fp ? "partial_ordering" : "strong_ordering", l);
    Vec<Stmt*> ss;
    Var* va = newVar(0, a->ty->unqual(), l);
    Var* vb = newVar(0, b->ty->unqual(), l);
    va->mem = a->ty->plain()->kind == Type::Struct;
    vb->mem = b->ty->plain()->kind == Type::Struct;
    ss.push(let(va, a, l));
    ss.push(let(vb, b, l));
    Var* res = newVar(0, ordS->ty, l);
    res->mem = true;
    Ent* none = fp ? cxxLookupInScope(ordS->scope, strtab.intern("unordered"), false) : nullptr;
    ss.push(let(res, none ? use(none, strtab.intern("unordered"), l) : zero(ordS->ty, l), l));
    Type* fty = ordS->fields.n ? ordS->fields[0].ty : types.ti8;
    Var* tmpV = newVar(0, fty, l);
    ss.push(let(tmpV, ordS->fields.n ? field(nameOf(res, l), fty, ordS->fields[0].off, l) : num(0, fty, l), l));
    Expr* lt = binary(T_LT, nameOf(va, l), nameOf(vb, l), l);
    Expr* gt = binary(T_GT, nameOf(va, l), nameOf(vb, l), l);
    Stmt* ifGt = mkS(SK::If, l);
    ifGt->e = gt;
    ifGt->then_ = store(nameOf(tmpV, l), num(1, fty, l));
    if (fp) {
      Stmt* ifEq = mkS(SK::If, l);
      ifEq->e = binary(T_EQ, nameOf(va, l), nameOf(vb, l), l);
      ifEq->then_ = store(nameOf(tmpV, l), num(0, fty, l));
      ifGt->else_ = ifEq;
    }
    Stmt* ifLt = mkS(SK::If, l);
    ifLt->e = lt;
    ifLt->then_ = store(nameOf(tmpV, l), num((u64)(i64)-1, fty, l));
    ifLt->else_ = ifGt;
    ss.push(ifLt);
    if (ordS->fields.n)
      ss.push(store(field(nameOf(res, l), fty, ordS->fields[0].off, l), nameOf(tmpV, l)));
    Expr* sr = seq(ss, nameOf(res, l));
    sr->cXval = true;
    return sr;
  }
  // (the other operand's floating type is the common one)
  if (wideOf(a->ty) && b->ty->isFloat() && op != T_ANDAND && op != T_OROR)
    a = cast(a, b->ty->unqual());
  else if (wideOf(b->ty) && a->ty->isFloat() && op != T_ANDAND && op != T_OROR)
    b = cast(b, a->ty->unqual());
  if ((wideOf(a->ty) || wideOf(b->ty)) && !complexElemOf(a->ty) && !complexElemOf(b->ty) && op != T_ANDAND && op != T_OROR) {
    bool ap = isPtr(a->ty) || a->ty->kind == Type::Array;
    bool bp = isPtr(b->ty) || b->ty->kind == Type::Array;
    if (!ap && !bp)
      return wideBinary(op, a, b, l);
    if (op == T_PLUS || (op == T_MINUS && ap && !bp)) {
      if (wideOf(a->ty))
        a = fromWide(a, tintptr());
      if (wideOf(b->ty))
        b = fromWide(b, tintptr());
    }
  }
  if ((complexElemOf(a->ty) || complexElemOf(b->ty)) && op != T_ANDAND && op != T_OROR)
    return complexBinary(op, a, b, l);
  Type* boolRes = cxx ? types.tbool : tint;
  if (op == T_ANDAND || op == T_OROR) {
    a = isTrue(a);
    bool dead = a->k == EK::Int && (op == T_ANDAND ? !a->ival : a->ival != 0);
    if (dead)
      unevalDepth++;
    b = isTrue(b);
    if (dead)
      unevalDepth--;
    if (a->k == EK::Int)
      return cast((a->ival != 0) == (op == T_ANDAND) ? b : a, boolRes);
    return cast(mkBin(op, a, b, types.tbool, l), boolRes);
  }
  a = promote(a);
  b = promote(b);
  bool rel = op == T_EQ || op == T_NE || op == T_LT || op == T_LE || op == T_GT || op == T_GE;
  if (isPtr(a->ty) || isPtr(b->ty)) {
    if (rel) {
      if (!cxx)
        comparePointers(a, b, l);
      if (!isPtr(a->ty) || (isPtr(b->ty) && isNullConst(a)))
        a = convert(a, b->ty, "comparison");
      else if (!isPtr(b->ty) || isNullConst(b))
        b = convert(b, a->ty, "comparison");
      i64 x, y;
      if (evalInt(a, x) && evalInt(b, y))
        return foldRel(op, x, y, true, l);
      return cast(mkBin(op, a, b, types.tbool, l), boolRes);
    }
    if (op == T_PLUS && isInt(a->ty))
      std::swap(a, b);
    if ((op == T_PLUS || op == T_MINUS) && isPtr(a->ty) && b->ty->isInt())
      return advance(a, b, op == T_MINUS, l);
    if (op == T_MINUS && isPtr(a->ty) && isPtr(b->ty)) {
      bool av = a->ty->kind == Type::Ptr && isVla(a->ty->elem);
      bool bv = b->ty->kind == Type::Ptr && isVla(b->ty->elem);
      if (av || bv) {
        auto vlaCompat = [&](auto& self, Type* x, Type* y) -> bool {
          x = x->plain();
          y = y->plain();
          if (x == y)
            return true;
          if ((isVla(x) || x->kind == Type::Array) && (isVla(y) || y->kind == Type::Array)) {
            if (!isVla(x) && !isVla(y) && x->len != y->len)
              return false;
            return self(self, x->elem, y->elem);
          }
          return x->kind == y->kind && x->size() == y->size() && x->sd == y->sd;
        };
        if (a->ty->kind != Type::Ptr || b->ty->kind != Type::Ptr || !vlaCompat(vlaCompat, a->ty->elem, b->ty->elem))
          cError(l, "the pointers point to different types");
        Type* t = tintptr();
        Expr* d = mkBin(T_MINUS, cast(a, t), cast(b, t), t, l);
        Type* vt = av ? a->ty->elem : b->ty->elem;
        Expr* q = mkBin(T_SLASH, d, cast(vlaSize(vt, l), t), t, l);
        q->exact = true;
        return q;
      }
      u64 es = stride(a->ty, l);
      if (es != stride(b->ty, l))
        cError(l, "the pointers point to different types");
      Type* t = tintptr();
      Expr* d = mkBin(T_MINUS, cast(a, t), cast(b, t), t, l);
      if (es <= 1)
        return ranked(d, ct.diff);
      Expr* q = mkBin(T_SLASH, d, num(es, t, l), t, l);
      q->exact = true;
      return ranked(q, ct.diff);
    }
    cError(l, "invalid operands %s and %s", tn(a->ty), tn(b->ty));
  }
  if (!a->ty->isNum() || !b->ty->isNum())
    cError(l, "invalid operands %s and %s", tn(a->ty), tn(b->ty));
  bool sh = op == T_SHL || op == T_SHR;
  Type* t = sh ? a->ty->unqual() : common(a->ty, b->ty);
  if (t->id.width) {
    Type* w = bitIntIn(t);
    Expr* r = binary(op, cast(cast(a, t), w), cast(sh ? b : cast(b, t), w), l);
    if (rel)
      return r;
    bool inside = op == T_SLASH || op == T_PERCENT || op == T_AMP || op == T_PIPE || op == T_CARET || op == T_SHR;
    return inside ? as(castRep(r, t), t) : cast(r, t);
  }
  u8 rank = arithRank(t, a, sh ? a : b);
  if (t->isFloat() || (sh && b->ty->isFloat())) {
    if (sh || op == T_PERCENT || op == T_AMP || op == T_PIPE || op == T_CARET)
      cError(l, "invalid operands %s and %s", tn(a->ty), tn(b->ty));
  }
  a = cast(a, t);
  b = cast(b, t);
  if (rel) {
    if (a->k == EK::Int && b->k == EK::Int)
      return foldRel(op, (i64)a->ival, (i64)b->ival, !t->sign, l);
    if (a->k == EK::Float && b->k == EK::Float) {
      int c = fval(a).cmp(fval(b));
      bool r = op == T_EQ ? !c : op == T_NE ? c != 0
                             : op == T_LT   ? c < 0
                             : op == T_LE   ? c <= 0
                             : op == T_GT   ? c == 1
                                            : c == 0 || c == 1;
      return num(r, boolRes, l);
    }
    return cast(mkBin(op, a, b, types.tbool, l), boolRes);
  }
  if (a->k == EK::Float && b->k == EK::Float) {
    Real x = fval(a), y = fval(b);
    return fnum(op == T_PLUS ? x + y : op == T_MINUS ? x - y
                                   : op == T_STAR    ? x * y
                                                     : x / y,
                t, l);
  }
  u64 r;
  Expr* e = a->k == EK::Int && b->k == EK::Int && foldInt(op, a->ival, b->ival, t, r) ? num(r, t, l) : mkBin(op, a, b, t, l);
  e->cRank = rank;
  return e;
}

Expr* CParser::once(Expr* e, Vec<Stmt*>& ss) {
  if (isBits(e)) {
    BitRef r = bitRefs[(u32)e->ival];
    if (!isPtr(r.base->ty)) {
      r.base = once(r.base, ss);
    } else if (r.base->k != EK::Name || (r.base->var->name && r.base->var != thisVar)) {
      Var* p = newVar(0, r.base->ty->unqual(), r.base->loc);
      ss.push(let(p, r.base, r.base->loc));
      r.base = nameOf(p, r.base->loc);
    }
    return bitRef(r, e);
  }
  if (e->k == EK::Name)
    return e;
  if (e->k == EK::Field && e->a->ty->kind != Type::Ptr) {
    Expr* b = once(e->a, ss);
    if (b == e->a)
      return e;
    Expr* f = mk(EK::Field, e->ty, e->loc);
    f->ival = e->ival;
    f->sym = e->sym;
    f->a = b;
    f->cRank = e->cRank;
    f->cConst = e->cConst;
    return f;
  }
  Var* p = newVar(0, ptrTo(e->ty), e->loc);
  ss.push(let(p, addrOf(e, p->ty), e->loc));
  Expr* d = deref(nameOf(p, e->loc), e->loc);
  d->cRank = e->cRank;
  d->cConst = e->cConst;
  return d;
}

Stmt* CParser::store(Expr* l, Expr* v) {
  Stmt* s = mkS(SK::Assign, l->loc);
  if (!isBits(l)) {
    s->lhs = l;
    s->e = v;
    return s;
  }
  BitRef r = bitRefs[(u32)l->ival];
  Vec<BitPart> ps;
  bitParts(r, true, ps);
  Vec<Stmt*> ss;
  r = bitRefs[(u32)once(l, ss)->ival];
  if (ps.n > 1) {
    Var* all = newVar(0, r.bits > 32 ? types.tu64 : types.tu32, l->loc);
    ss.push(let(all, cast(v, all->ty), l->loc));
    v = nameOf(all, l->loc);
  }
  for (const BitPart& p : ps) {
    Expr* unit = bitUnit(r, p, l->loc);
    Type *u = unit->ty->plain(), *wide = v->ty->plain()->bits > u->bits ? v->ty->plain() : u;
    if (!isInt(wide))
      wide = u;
    u64 mask = p.bits < 64 ? (1ull << p.bits) - 1 : ~0ull;
    Stmt* st = mkS(SK::Assign, l->loc);
    st->lhs = unit;
    st->e = cast(ps.n > 1 ? shift(T_SHR, v, p.pos) : v, u);
    if (p.bits < u->bits) {
      Expr* keep = mkBin(T_AMP, unit, num(~(mask << p.shift), u, l->loc), u, l->loc);
      Expr* put = shift(T_SHL, mkBin(T_AMP, st->e, num(mask, u, l->loc), u, l->loc), p.shift);
      st->e = mkBin(T_PIPE, keep, put, u, l->loc);
    }
    ss.push(st);
  }
  if (ss.n == 1)
    return ss[0];
  Stmt* b = mkS(SK::Block, l->loc);
  b->body = A.slice(ss);
  return b;
}

// the aligned units an access of r reads or writes: one where it can, else its bytes in
// the largest pieces. Only bit-fields next to it may share them where it writes: any
// other member is a memory location of its own (C11 3.14)
void CParser::bitParts(const BitRef& r, bool write, Vec<BitPart>& ps) {
  Type* st = isPtr(r.base->ty) ? r.base->ty->elem : r.base->ty;
  u32 align = st->align(), end = r.bit + r.bits;
  auto add = [&](u32 off, u32 n) {
    BitPart p;
    p.off = off;
    p.size = n;
    u32 from = off * 8 > r.bit ? off * 8 : r.bit, to = (off + n) * 8 < end ? (off + n) * 8 : end;
    p.bits = to - from;
    p.shift = T.bigEndian ? (off + n) * 8 - to : from - off * 8;
    p.pos = T.bigEndian ? end - to : from - r.bit;
    ps.push(p);
  };
  auto whole = [&](u32 lo, u64 hi) {
    for (u32 n : {r.size, 1u, 2u, 4u, 8u}) {
      u32 off = r.bit / (n * 8) * n;
      if (n <= align && end <= (off + n) * 8 && off >= lo && off + n <= hi)
        return add(off, n), true;
    }
    return false;
  };
  if (whole(r.lo, r.hi) || (!write && !r.vol && whole(0, st->sd->size)))
    return;
  for (u32 off = r.bit / 8, n; off * 8 < end; off += n) {
    n = align < 8 ? align : 8;
    while (off % n || (off + n) * 8 > alignUp(end, 8))
      n /= 2;
    add(off, n);
  }
}

// a union's field, so that it aliases the members it shares bytes with
Expr* CParser::bitUnit(const BitRef& r, const BitPart& p, const Loc& l) {
  Type* u = p.size == 1 ? types.tu8 : p.size == 2 ? types.tu16
                                  : p.size == 4   ? types.tu32
                                                  : types.tu64;
  return field(field(r.base, bitUnitUnion(p.size), p.off, l), r.vol ? types.volat(u) : u, 0, l);
}

// r's value of type t from the values of its units
Expr* CParser::bitValue(const BitRef& r, const Vec<BitPart>& ps, const Vec<Expr*>& units, Type* t, const Loc& l) {
  bool one = ps.n == 1, sign = t->plain()->sign;
  u32 n = (one ? ps[0].size * 8 : r.bits) > 32 ? 64 : 32;
  Type *ut = n == 64 ? types.tu64 : types.tu32, *vt = !sign ? ut : n == 64 ? types.ti64
                                                                           : types.ti32;
  if (one && (sign || ps[0].shift)) {
    Expr* x = shift(T_SHL, cast(units[0], ut), n - ps[0].shift - r.bits);
    return cast(shift(T_SHR, cast(x, vt), n - r.bits), t->unqual());
  }
  Expr* x = nullptr;
  for (u32 i = 0; i < ps.n; i++) {
    const BitPart& p = ps[i];
    Expr* v = shift(T_SHR, cast(units[i], ut), p.shift);
    if (p.bits + p.shift < p.size * 8)
      v = mkBin(T_AMP, v, num((1ull << p.bits) - 1, ut, l), ut, l);
    v = shift(T_SHL, v, p.pos);
    x = x ? mkBin(T_PIPE, x, v, ut, l) : v;
  }
  if (sign)
    x = shift(T_SHR, cast(shift(T_SHL, x, n - r.bits), vt), n - r.bits);
  return cast(x, t->unqual());
}

// l op= r of a bit-field in its place, where no bits from outside it reach it; null for others
Expr* CParser::bitUpdate(Tok op, Expr* l, Expr* r, bool post, const Loc& at_) {
  if (op != T_PLUS && op != T_MINUS && op != T_AMP && op != T_PIPE && op != T_CARET)
    return nullptr;
  Type* rt = r->ty->plain();
  const BitRef b = bitRefs[(u32)l->ival];
  Vec<BitPart> ps;
  bitParts(b, true, ps);
  bool isBool = l->ty->plain()->kind == Type::Bool;
  if (ps.n > 1 || !(isInt(rt) || rt->kind == Type::Bool) || (isBool && (op == T_PLUS || op == T_MINUS || !(rt->kind == Type::Bool || (r->k == EK::Int && r->ival < 2)))))
    return nullptr;
  const BitPart& p = ps[0];
  Vec<Stmt*> ss;
  Expr* unit = bitUnit(b, p, at_);
  Type* u = unit->ty->plain();
  u64 ones = p.bits < 64 ? (1ull << p.bits) - 1 : ~0ull;
  auto k = [&](u64 v) { return num(v, u, at_); };
  Expr *old = unit, *x = cast(rv(r), u);
  bool arith = op == T_PLUS || op == T_MINUS, top = p.shift + p.bits == u->bits;
  if (post || (arith && !top)) {
    Var* v = newVar(0, u, at_);
    ss.push(let(v, unit, at_));
    old = nameOf(v, at_);
  }
  if (!arith)
    x = x->k == EK::Int ? k(x->ival & ones) : mkBin(T_AMP, x, k(ones), u, at_);
  x = shift(T_SHL, x, p.shift);
  if (op == T_AMP)
    x = x->k == EK::Int ? k(x->ival | ~(ones << p.shift)) : mkBin(T_PIPE, x, k(~(ones << p.shift)), u, at_);
  x = cast(mkBin(op, old, x, u, at_), u);
  if (arith && !top)
    x = mkBin(T_PIPE, mkBin(T_AMP, old, k(~(ones << p.shift)), u, at_), mkBin(T_AMP, x, k(ones << p.shift), u, at_), u, at_);
  Var* v = newVar(0, u, at_);
  ss.push(let(v, x, at_));
  Stmt* st = mkS(SK::Assign, at_);
  st->lhs = unit;
  st->e = nameOf(v, at_);
  ss.push(st);
  Vec<Expr*> units;
  units.push(post ? old : nameOf(v, at_));
  Expr* e = bitValue(b, ps, units, l->ty, at_);
  e->cRank = l->cRank;
  return seq(ss, e);
}

Type* CParser::complexType(Type* elem, const Loc& l) {
  elem = elem->plain();
  for (u32 i = 0; i < complexKeys.n; i++)
    if (complexKeys[i] == elem)
      return complexVals[i];
  CStruct* cs = A.make<CStruct>();
  cs->name = strtab.internf("__complex_%u", complexKeys.n);
  cs->loc = l;
  cs->complexElem = elem;
  cs->complex = true;
  Type* ct = types.A.make<Type>();
  ct->kind = Type::Struct;
  ct->sd = cs;
  cs->ty = ct;
  u64 esz = elem->size(), eal = elem->align();
  Vec<Field> fs;
  Field f0, f1;
  f0.name = strtab.intern("__re");
  f0.ty = elem;
  f0.off = 0;
  f1.name = strtab.intern("__im");
  f1.ty = elem;
  f1.off = esz;
  fs.push(f0);
  fs.push(f1);
  cs->fields = A.slice(fs);
  Member_ m0, m1;
  m0.name = f0.name;
  m0.loc = l;
  m0.ty = elem;
  m0.off = 0;
  m0.field = 0;
  m1.name = f1.name;
  m1.loc = l;
  m1.ty = elem;
  m1.off = esz;
  m1.field = 1;
  cs->members.push(m0);
  cs->members.push(m1);
  cs->size = esz * 2;
  cs->align = eal;
  cs->state = 2;
  complexKeys.push(elem);
  complexVals.push(ct);
  return ct;
}

Expr* CParser::complexBinary(Tok op, Expr* a, Expr* b, const Loc& l) {
  Type* ae = complexElemOf(a->ty);
  Type* be = complexElemOf(b->ty);
  Type* ce = ae && be ? common(ae, be) : ae ? common(ae, b->ty->plain())
                                            : common(a->ty->plain(), be);
  Type* ct = complexType(ce, l);
  Vec<Stmt*> ss;
  // a real operand has no imaginary part (Annex G.5.1), which would give NaNs
  auto parts = [&](Expr* e, Type* own, Expr*& re, Expr*& im) {
    if (!complexConst(e, ce, re, im)) {
      Var* v = newVar(0, own ? ct : ce, l);
      v->mem = own != nullptr;
      ss.push(let(v, own ? makeComplex(e, ct, ce, l) : cast(rv(e), ce), l));
      re = own ? field(nameOf(v, l), ce, 0, l) : nameOf(v, l);
      im = own ? field(nameOf(v, l), ce, ce->size(), l) : nullptr;
    }
    if (!own)
      im = nullptr;
  };
  Expr *ar, *ai, *br, *bi, *rr = nullptr, *ri = nullptr;
  parts(a, ae, ar, ai);
  parts(b, be, br, bi);
  if (op == T_EQ || op == T_NE) {
    Expr* cr = isTrue(binary(op, ar, br, l));
    Expr* ci = isTrue(binary(op, ai ? ai : zero(ce, l), bi ? bi : zero(ce, l), l));
    Expr* res = binary(op == T_EQ ? T_ANDAND : T_OROR, cr, ci, l);
    return ss.n ? seq(ss, res) : res;
  }
  if (op == T_PLUS || op == T_MINUS) {
    rr = binary(op, ar, br, l);
    ri = ai && bi ? binary(op, ai, bi, l) : ai          ? ai
                                        : op == T_MINUS ? unary(T_MINUS, bi, l)
                                                        : bi;
  } else if (op == T_STAR && ai && bi) {
    rr = binary(T_MINUS, binary(T_STAR, ar, br, l), binary(T_STAR, ai, bi, l), l);
    ri = binary(T_PLUS, binary(T_STAR, ar, bi, l), binary(T_STAR, ai, br, l), l);
  } else if (op == T_STAR) {
    rr = binary(T_STAR, ar, br, l);
    ri = ai ? binary(T_STAR, ai, br, l) : binary(T_STAR, ar, bi, l);
  } else if (op == T_SLASH && !bi) {
    rr = binary(T_SLASH, ar, br, l);
    ri = binary(T_SLASH, ai, br, l);
  } else if (op == T_SLASH) {
    ai = ai ? ai : zero(ce, l);
    Expr* d = binary(T_PLUS, binary(T_STAR, br, br, l), binary(T_STAR, bi, bi, l), l);
    if (d->k != EK::Int && d->k != EK::Float) {
      Var* dv = newVar(0, ce, l);
      ss.push(let(dv, d, l));
      d = nameOf(dv, l);
    }
    rr = binary(T_SLASH, binary(T_PLUS, binary(T_STAR, ar, br, l), binary(T_STAR, ai, bi, l), l), d, l);
    ri = binary(T_SLASH, binary(T_MINUS, binary(T_STAR, ai, br, l), binary(T_STAR, ar, bi, l), l), d, l);
  } else {
    cError(l, "invalid complex operator");
  }
  return complexOf(ct, rr, ri, ss, l);
}

Expr* CParser::atomRmw(Tok op, Expr* p, Type* t, Expr* x, bool post, const Loc& at_) {
  Type* rt = atomRep(t);
  Vec<Stmt*> ss;
  Var* pv = newVar(0, types.ptr(rt), at_);
  ss.push(let(pv, retype(p, types.ptr(rt)), at_));
  Var* xv = newVar(0, x->ty->plain(), at_);
  ss.push(let(xv, x, at_));
  if (t->isInt() && x->ty->plain()->isInt() && (op == T_PLUS || op == T_MINUS || op == T_PIPE || op == T_AMP || op == T_CARET)) {
    Expr* val = cast(nameOf(xv, at_), t);
    if (op == T_MINUS)
      val = cast(unary(T_MINUS, val, at_), t);
    Builtin bi = op == T_PIPE ? BI_ATOMIC_OR : op == T_AMP ? BI_ATOMIC_AND
                                           : op == T_CARET ? BI_ATOMIC_XOR
                                                           : BI_ATOMIC_ADD;
    Var* old = newVar(0, t, at_);
    ss.push(let(old, atomCall(bi, t, retype(nameOf(pv, at_), types.ptr(t)), val, nullptr, at_), at_));
    return seq(ss, post ? nameOf(old, at_) : cast(binary(op, nameOf(old, at_), nameOf(xv, at_), at_), t));
  }
  // old = *p; do { nw = old op x; got = cas(p, old, nw); again = got != old; old = got; } while (again)
  Var *old = newVar(0, rt, at_), *nw = newVar(0, t, at_), *got = newVar(0, rt, at_), *again = newVar(0, types.tbool, at_);
  ss.push(let(old, deref(retype(nameOf(pv, at_), types.ptr(types.volat(rt))), at_), at_));
  ss.push(let(nw, nullptr, at_));
  ss.push(let(got, nullptr, at_));
  ss.push(let(again, nullptr, at_));
  Vec<Stmt*> body;
  Expr* ot = atomBits(nameOf(old, at_), t);
  Expr* v = op == T_TILDE ? unary(T_TILDE, binary(T_AMP, ot, nameOf(xv, at_), at_), at_) : binary(op, ot, nameOf(xv, at_), at_);
  body.push(store(nameOf(nw, at_), convert(v, t, "assignment")));
  body.push(store(nameOf(got, at_), atomCall(BI_ATOMIC_CMPXCHG, rt, nameOf(pv, at_), nameOf(old, at_), atomBits(nameOf(nw, at_), rt), at_)));
  body.push(store(nameOf(again, at_), binary(T_NE, nameOf(got, at_), nameOf(old, at_), at_)));
  body.push(store(nameOf(old, at_), nameOf(got, at_)));
  Stmt* b = mkS(SK::Block, at_);
  b->body = A.slice(body);
  Stmt* loop = mkS(SK::While, at_);
  loop->tail = true;
  loop->then_ = b;
  loop->e = nameOf(again, at_);
  ss.push(loop);
  return seq(ss, post ? atomBits(nameOf(old, at_), t) : nameOf(nw, at_));
}

// a __atomic_, __sync_ or __c11_atomic_ builtin: name without its prefix, op of fetch_OP
// (post) and OP_fetch, in __sync_ fetch_and_OP and OP_and_fetch
struct AtomicName {
  bool known = false, sync = false, c11 = false, post = false;
  Tok op = T_EOF;
  std::string_view name;
};
static AtomicName atomicName(std::string_view s) {
  AtomicName a;
  a.sync = s.substr(0, 7) == "__sync_";
  a.c11 = s.substr(0, 13) == "__c11_atomic_";
  if (!a.sync && !a.c11 && s.substr(0, 9) != "__atomic_")
    return a;
  const std::string_view n = a.name = s.substr(a.sync ? 7 : a.c11 ? 13
                                                                  : 9);
  static const struct {
    const char* name;
    Tok op;
  } ops[] = {{"add", T_PLUS}, {"sub", T_MINUS}, {"and", T_AMP}, {"or", T_PIPE}, {"xor", T_CARET}, {"nand", T_TILDE}};
  std::string_view pre = a.sync ? "fetch_and_" : "fetch_", suf = a.sync ? "_and_fetch" : "_fetch";
  for (auto& o : ops) {
    std::string_view on = o.name;
    if (n.size() == pre.size() + on.size() && n.substr(0, pre.size()) == pre && n.substr(pre.size()) == on)
      a.op = o.op, a.post = true;
    if (n.size() == on.size() + suf.size() && n.substr(0, on.size()) == on && n.substr(on.size()) == suf)
      a.op = o.op;
  }
  static const char* const atomicNames[] = {"load_n", "load", "store_n", "store", "exchange_n", "exchange", "compare_exchange_n", "compare_exchange", "test_and_set", "clear", "always_lock_free", "is_lock_free"};
  static const char* const syncNames[] = {"val_compare_and_swap", "bool_compare_and_swap", "lock_test_and_set", "lock_release"};
  a.known = (a.op != T_EOF && (!a.c11 || (a.post && (a.op == T_PLUS || a.op == T_MINUS)))) || (a.sync ? among(syncNames, n) : !a.c11 && among(atomicNames, n));
  return a;
}

// and the fences, which primary() reads
bool CParser::isFence(std::string_view s) { return s == "__atomic_thread_fence" || s == "__sync_synchronize" || s == "__atomic_signal_fence"; }
bool CParser::isAtomicBuiltin(std::string_view s) { return isFence(s) || atomicName(s).known; }

Expr* CParser::atomicBuiltin(std::string_view s, const Loc& l) {
  const AtomicName a = atomicName(s);
  if (!a.known)
    return nullptr;
  const bool sync = a.sync, c11 = a.c11, post = a.post;
  const Tok op = a.op;
  const std::string_view n = a.name;
  at++;
  expect(T_LPAREN);
  auto arg = [&]() {
    expect(T_COMMA);
    return assignment();
  };
  Vec<Stmt*> side;
  // a constant, or evaluated for its effects only
  auto evalSide = [&](Expr* e, i64 other) {
    i64 v = other;
    if (!evalInt(e, v)) {
      side.push(exprStmt(rv(e)));
      v = other;
    }
    return v;
  };
  auto order = [&]() {
    i64 mo = evalSide(arg(), MO_SEQ_CST);
    return mo >= 0 && mo < MO_COUNT ? (MemOrder)mo : MO_SEQ_CST;
  };
  auto done = [&](Expr* e) {
    expect(T_RPAREN);
    return side.n ? seq(side, e) : e;
  };
  if (n == "always_lock_free" || n == "is_lock_free") {
    Expr* szE = assignment();
    unevalDepth++;
    arg();
    unevalDepth--;
    bool hasAtom = (T.features & (FT_ATOMIC | FT_CAS)) != 0;
    u64 maxSz = T.wordBits() / 8;
    i64 sz = 0;
    if (evalInt(szE, sz)) {
      bool lf = hasAtom && sz > 0 && (u64)sz <= maxSz && !(sz & (sz - 1));
      return done(num(lf, types.tbool, l));
    }
    if (n == "always_lock_free")
      cError(szE->loc, "a size must be a constant expression");
    if (!hasAtom || unevalDepth) {
      if (!unevalDepth)
        side.push(effect(szE));
      return done(num(0, types.tbool, l));
    }
    Var* sv = newVar(0, tuintptr(), l);
    side.push(let(sv, convert(szE, tuintptr(), "size"), l));
    Expr* nz = binary(T_NE, nameOf(sv, l), num(0, tuintptr(), l), l);
    Expr* le = binary(T_LE, nameOf(sv, l), num(maxSz, tuintptr(), l), l);
    Expr* p2 = binary(T_EQ, binary(T_AMP, nameOf(sv, l), binary(T_MINUS, nameOf(sv, l), num(1, tuintptr(), l), l), l),
                      num(0, tuintptr(), l), l);
    return done(cast(binary(T_ANDAND, binary(T_ANDAND, nz, le, l), p2, l), types.tbool));
  }
  Expr* p = rv(assignment());
  if (!isPtr(p->ty))
    cError(p->loc, "expected pointer in atomic builtin");
  if (n == "test_and_set" || n == "clear")
    p = retype(p, types.ptr(types.tu8));
  Type* vt = p->ty->plain()->elem->plain();
  u64 vs = vt->size();
  bool word = (vt->isInt() || vt->kind == Type::Ptr || vt->kind == Type::Bool) && vs && vs <= 8 && !(vs & (vs - 1));
  bool scalar = word || vt->kind == Type::Fn || (vt->isFloat() && vs && vs <= 8 && !(vs & (vs - 1)));
  if (n == "load_n") {
    if (!scalar)
      cError(p->loc, "atomic builtin requires a scalar operand of 1, 2, 4 or 8 bytes");
    return done(atomLoad(p, vt, order(), l));
  }
  if (n == "store_n") {
    if (!scalar)
      cError(p->loc, "atomic builtin requires a scalar operand of 1, 2, 4 or 8 bytes");
    Expr* v = convert(arg(), vt, "argument");
    return done(atomStore(p, vt, v, order(), l));
  }
  if (n == "clear")
    return done(atomStore(p, vt, num(0, vt, l), order(), l));
  if (n == "lock_release") {
    if (!word)
      cError(p->loc, "atomic builtin requires an integer or pointer operand of 1, 2, 4 or 8 bytes");
    return done(atomStore(p, vt, num(0, vt, l), MO_RELEASE, l));
  }
  // the generic forms: values through pointers
  auto ptrArg = [&]() {
    Expr* e = rv(arg());
    if (!isPtr(e->ty))
      cError(e->loc, "expected pointer in __atomic_%.*s", (int)n.size(), n.data());
    needComplete(e->ty->plain()->elem, e->loc);
    return e;
  };
  auto val = [&]() { return deref(ptrArg(), l); };
  if (n == "load") {
    if (!scalar)
      cError(p->loc, "atomic builtin requires a scalar operand of 1, 2, 4 or 8 bytes");
    Expr* r = ptrArg();
    MemOrder mo = order();
    return done(retypeVoid(assign(deref(r, l), atomLoad(p, vt, mo, l), l)));
  }
  if (n == "store") {
    if (!scalar)
      cError(p->loc, "atomic builtin requires a scalar operand of 1, 2, 4 or 8 bytes");
    Expr* v = convert(val(), vt, "argument");
    return done(atomStore(p, vt, v, order(), l));
  }
  if (n == "exchange_n" || n == "exchange" || n == "lock_test_and_set" || n == "test_and_set") {
    if (n == "exchange_n" || n == "exchange" ? !scalar : !word)
      cError(p->loc, "atomic builtin requires a scalar operand of 1, 2, 4 or 8 bytes");
    Expr* v = n == "exchange" ? convert(val(), vt, "argument") : n == "test_and_set" ? num(1, vt, l)
                                                                                     : convert(arg(), vt, "argument");
    Expr* r = n == "exchange" ? ptrArg() : nullptr;
    if (!sync)
      order();
    Type* rt = vt->isFloat() ? atomRep(vt) : vt;
    Expr* x = atomCall(BI_ATOMIC_XCHG, rt, vt->isFloat() ? retype(p, types.ptr(rt)) : p, atomBits(v, rt), nullptr, l);
    if (vt->isFloat())
      x = atomBits(x, vt);
    if (r)
      return done(retypeVoid(assign(deref(r, l), x, l)));
    return done(n == "test_and_set" ? cast(x, types.tbool) : x);
  }
  if (n == "compare_exchange_n" || n == "compare_exchange") {
    if (!scalar)
      cError(p->loc, "atomic builtin requires a scalar operand of 1, 2, 4 or 8 bytes");
    Expr* ep = ptrArg();
    Expr* des = n == "compare_exchange" ? val() : convert(arg(), vt, "argument");
    evalSide(arg(), 0);  // weak
    order();
    order();
    // old = cas(p, *ep, des); if (old != *ep) *ep = old; old == *ep
    Type* rt = vt->isFloat() ? atomRep(vt) : vt;
    Vec<Stmt*> ss;
    Var* pv = newVar(0, types.ptr(rt), l);
    Var* ev = newVar(0, ep->ty->plain(), l);
    ss.push(let(pv, vt->isFloat() ? retype(p, types.ptr(rt)) : p, l));
    ss.push(let(ev, ep, l));
    Var* exp = newVar(0, rt, l);
    ss.push(let(exp, atomBits(convert(deref(nameOf(ev, l), l), vt, "argument"), rt), l));
    Var* old = newVar(0, rt, l);
    ss.push(let(old, atomCall(BI_ATOMIC_CMPXCHG, rt, nameOf(pv, l), nameOf(exp, l), atomBits(convert(des, vt, "argument"), rt), l), l));
    Var* ok = newVar(0, types.tbool, l);
    ss.push(let(ok, isTrue(binary(T_EQ, nameOf(old, l), nameOf(exp, l), l)), l));
    Stmt* ifs = mkS(SK::If, l);
    ifs->e = isTrue(binary(T_NE, nameOf(old, l), nameOf(exp, l), l));
    ifs->then_ = exprStmt(assign(deref(nameOf(ev, l), l), atomBits(nameOf(old, l), vt), l));
    ss.push(ifs);
    return done(seq(ss, nameOf(ok, l)));
  }
  if (!word)
    cError(p->loc, "atomic builtin requires an integer or pointer operand of 1, 2, 4 or 8 bytes");
  if (n == "val_compare_and_swap" || n == "bool_compare_and_swap") {
    Expr* exp = convert(arg(), vt, "argument");
    Expr* des = convert(arg(), vt, "argument");
    expect(T_RPAREN);
    Vec<Stmt*> ss;
    Var* ev = newVar(0, vt, l);
    ss.push(let(ev, exp, l));
    Expr* cas = atomCall(BI_ATOMIC_CMPXCHG, vt, p, nameOf(ev, l), des, l);
    return seq(ss, n == "bool_compare_and_swap" ? binary(T_EQ, cas, nameOf(ev, l), l) : cas);
  }
  // the fetch operations; pointers add and subtract bytes, unscaled (as
  // if of type uintptr_t), except __c11_atomic_'s elements
  Expr* v = arg();
  if (!sync)
    order();
  if (vt->kind == Type::Ptr) {
    Expr* d = convert(v, tintptr(), "argument");
    if (c11)
      d = binary(T_STAR, d, num(stride(vt, l), tintptr(), l), l);
    return done(cast(atomRmw(op, p, tuintptr(), d, post, l), vt));
  }
  return done(atomRmw(op, p, vt, convert(v, vt, "argument"), post, l));
}

Expr* CParser::assign(Expr* l, Expr* r, const Loc& at_) {
  modifiable(l);
  if (l->ty->atom)
    return atomicAssign(l, r, at_);
  // a constant literal needs no object of its own
  bool lit = r == constLit && l->ty->kind == Type::Struct;
  r = convert(r, l->ty, "assignment");
  if (l->k == EK::Name && l->var && l->var->restr) {
    // p += n keeps what p points into, another pointer's value does not
    Expr* x = r;
    while (x->k == EK::Cast || x->k == EK::AddrOf || x->k == EK::Index || (x->k == EK::Binary && (x->op == T_PLUS || x->op == T_MINUS)))
      x = x->a;
    l->var->restr = x->k == EK::Name && x->var == l->var;
  }
  Vec<Stmt*> ss;
  l = once(l, ss);
  if (l->ty->kind == Type::Struct || (cxx && !isBits(l))) {
    // a temporary is destroyed after it is copied
    if (cxx && !isLval(r) && cxxNeedsMemberDtor(l->ty->plain()) && l->ty->kind == Type::Struct)
      r = deref(addrOf(r, types.ptr(r->ty->plain())), at_);
    ss.push(store(partOf(l), lit ? constInit : r));
    ss.back()->ctor |= lit;
    ss.back()->loc = at_;
    if (!cxx && l->ty->vol) {
      // the value is not read again
      l = A.make<Expr>(*l);
      l->ty = l->ty->plain();
    }
    return seq(ss, l);
  }
  Var* v = newVar(0, l->ty->unqual(), at_);
  ss.push(let(v, r, at_));
  ss.push(store(l, nameOf(v, at_)));
  ss.back()->loc = at_;
  Expr* x = nameOf(v, at_);
  x->cRank = l->cRank;
  if (isBits(l)) {
    // the value is the one stored
    const BitRef& b = bitRefs[(u32)l->ival];
    u32 n = v->ty->kind == Type::Bool ? 0 : v->ty->bits;
    if (n > b.bits)
      x = cast(shift(T_SHR, cast(shift(T_SHL, cast(x, n > 32 ? types.tu64 : types.tu32), (n > 32 ? 64 : 32) - b.bits), v->ty->sign ? (n > 32 ? types.ti64 : types.ti32) : (n > 32 ? types.tu64 : types.tu32)), (n > 32 ? 64 : 32) - b.bits), v->ty);
  }
  return seq(ss, x);
}

Expr* CParser::update(Tok op, Expr* l, Expr* r, bool post, const Loc& at_) {
  modifiable(l);
  if (l->ty->atom)
    return atomicUpdate(op, l, r, post, at_);
  Vec<Stmt*> ss;
  // what r changes is changed before l is read (C++17 [expr.ass]p1; unspecified in C)
  if (hasEffects(r) && (isScalar((r = rv(r))->ty->plain()) || (vecElemOf(r->ty) && !vecPure(r)))) {
    u8 rank = r->cRank;
    Var* v = newVar(0, r->ty->unqual(), at_);
    ss.push(let(v, r, at_));
    r = nameOf(v, at_);
    r->cRank = rank;
  }
  l = once(l, ss);
  if (isBits(l))
    if (Expr* e = bitUpdate(op, l, r, post, at_))
      return ss.n ? seq(ss, e) : e;
  Expr* old = rv(l);
  if (post) {
    Var* v = newVar(0, l->ty->unqual(), at_);
    ss.push(let(v, old, at_));
    old = nameOf(v, at_);
    old->cRank = l->cRank;
  }
  Var* p = l->k == EK::Name && l->var && l->var->restr ? l->var : nullptr;
  Expr* x = assign(l, binary(op, old, r, at_), at_);
  if (p)
    p->restr = true;
  if (!post && !ss.n)
    return x;
  if (!post)
    return seq(ss, x);
  ss.push(exprStmt(x));
  dropValue(ss.back());
  Expr* pr = seq(ss, old);
  pr->cXval = true;
  return pr;
}

Expr* CParser::cxxBracedExpr(Type* rt, const Loc& l, Vec<Stmt*>* keep) {
  rt = rt->unqual();
  if (rt->kind == Type::Array)
    return cxxTempAggregate(rt, l);
  if (rt->kind == Type::Struct) {
    needComplete(rt, l);
    CStruct* cs = (CStruct*)rt->sd;
    if (isInitList(cs)) {
      expect(T_LBRACE);
      Vec<Expr*> args;
      cxxParseArgList(args, nullptr, nullptr, T_RBRACE);
      expect(T_RBRACE);
      return cxxListExpr(cs, args, l, keep);
    }
    if (!cs->hasUserCtor && !ctorBases(cs) && !(k() == T_LBRACE && k(1) == T_RBRACE && cs->defCtor && !cxxKeeps(rt)))
      return cxxTempAggregate(rt, l);
    expect(T_LBRACE);
    Vec<Expr*> args;
    cxxParseArgList(args, nullptr, nullptr, T_RBRACE);
    expect(T_RBRACE);
    return cxxTempConstruct(cs, args, l, true);
  }
  if (rt->kind == Type::Array)
    return cxxTempAggregate(rt, l);
  expect(T_LBRACE);
  Expr* e = cxxScalarArgs(T_RBRACE, rt, l);
  return e;
}

Expr* CParser::compound(Type* t, const Loc& l) {
  Vec<Stmt*> ss;
  Expr* init = initializer(t, l, &ss);
  bool whole = !ss.n;
  if (!fn) {
    Var* g = global(strtab.internf(".compound.%u", statics++), t, l);
    addGlobal(g, constant(init));
    return nameOf(g, l);
  }
  const bool vec = whole && vecElemOf(t) && isStaticConstExpr(init);
  if (cxx && vec)
    return init;
  CStruct* d = A.make<CStruct>();
  d->name = strtab.intern("compound");
  Vec<Field> fs;
  Field f;
  f.ty = t;
  fs.push(f);
  d->fields = A.slice(fs);
  d->size = t->size();
  d->align = t->align();
  d->state = 2;
  Type* w = types.A.make<Type>();
  w->kind = Type::Struct;
  w->sd = d;
  d->ty = w;
  Var* v = newVar(0, w, l);
  hoisted.push(let(v, nullptr, l));
  Expr* lit = mk(EK::StructLit, w, l);
  Vec<Expr*> one;
  one.push(init);
  lit->args = A.slice(one);
  Stmt* s = mkS(SK::Assign, l);
  s->lhs = nameOf(v, l);
  s->e = lit;
  ss.push(s);
  Var* p = newVar(0, types.ptr(w), l);
  ss.push(let(p, addrOf(nameOf(v, l), p->ty), l));
  Expr* o = deref(cast(seq(ss, nameOf(p, l)), types.ptr(t)), l);
  // what a vector's operations read
  if (vec)
    o->args = A.slice(one);
  if (whole && !cxx && isStaticConstExpr(init)) {
    constLit = o;
    constInit = init;
  }
  return o;
}

Expr* CParser::sizeofExpr(bool align) {
  Loc l = loc();
  at++;
  if (cxx && !align && accept(T_ELLIPSIS)) {
    expect(T_LPAREN);
    Sym nm = ident("parameter pack");
    expect(T_RPAREN);
    Ent* e = cxxLookupName(nm);
    if (e && e->k == Ent::Pack)
      return num(e->packElems ? e->packElems->n : 0, tuintptr(), l);
    if (e && e->k == Ent::ValPack)
      return num(e->valPack ? e->valPack->n : 0, tuintptr(), l);
    cError(l, "'%s' is not a parameter pack", S(nm));
  }
  Type* t;
  u32 from = at, al = 0;
  bool type = k() == T_LPAREN && isType(1) && !(cxx && cxxValueAt(1));
  if (type) {
    at++;
    t = typeName_();
    expect(T_RPAREN);
  }
  // (T){..} is a compound literal
  if (!type || (k() == T_LBRACE && !align)) {
    at = from;
    unevalDepth++;
    u32 savedThrowing = throwing;
    Expr* e = type ? castExpr() : unaryExpr();
    throwing = savedThrowing;
    unevalDepth--;
    if (isBits(e))
      cError(l, "sizeof of a bit-field");
    t = e->ty;
    if (e->k == EK::Name && !e->fn)
      al = e->var->align;
  }
  if (t->kind == Type::Void)
    return num(1, tuintptr(), l);
  if (t->kind != Type::Array || !align)
    needComplete(t, l);
  if (!align && isVla(t))
    return vlaSize(t, l);
  return num(!align ? t->size() : al > t->align() ? al
                                                  : t->align(),
             tuintptr(), l);
}

Expr* CParser::bitMember(Expr* e, const Member_& x, bool vol, const Loc& l) {
  BitRef r;
  r.base = e;
  r.bit = x.bit;
  r.bits = x.bits;
  r.size = (u32)x.ty->size();
  r.lo = x.runLo;
  r.hi = x.runHi;
  r.vol = vol || x.ty->vol;
  Expr* f = mk(EK::Field, x.ty, l);
  f->op = T_COLON;
  f->ival = bitRefs.n;
  f->a = e;
  bitRefs.push(r);
  return f;
}

// a union of a struct alone, passed as one
static Type* asUnion(Type* t) {
  StructDecl* d = types.A.make<StructDecl>();
  d->name = t->sd->name;
  d->isUnion = d->variadic = true;
  d->complex = t->sd->complex;
  d->wide = t->sd->wide;
  Vec<Field> fs;
  fs.add().ty = t->plain();
  d->fields = types.A.slice(fs);
  d->size = t->size();
  d->align = t->align();
  d->natAlign = t->sd->natAlign;
  d->reqAlign = t->sd->reqAlign;
  d->state = 2;
  Type* u = types.A.make<Type>();
  u->kind = Type::Struct;
  u->sd = d;
  return d->ty = u;
}

// the integer argument registers a call with the arguments ts and the result ret uses
static u32 intArgRegs(const Target& T, const Vec<Type*>& ts, Type* ret) {
  IRModule m;
  m.cc = T.cc;
  m.wordBits = T.wordBits();
  auto arg = [&](Type* t, AbiArg& a) {
    if (t->kind == Type::Struct && t->sd->transparent && t->sd->fields.n)
      t = t->sd->fields[0].ty;
    if (t->kind == Type::Struct)
      return abiAggregate(t->plain(), T.cc, a);
    a.size = t->kind == Type::Void ? 0 : (u32)t->size();
    a.ty = !a.size ? IT_VOID : t->isFloat()          ? (a.size == 4 ? IT_F32 : IT_F64)
                           : a.size * 8 > m.wordBits ? IT_I64
                                                     : IT_W;
  };
  Vec<AbiArg> args;
  for (Type* t : ts)
    arg(t, args.add());
  AbiArg r;
  arg(ret, r);
  AbiSig sig;
  abiSignature(m, args, r, sig);
  return sig.ngr;
}

void CParser::varArgs(Vec<Expr*>& av, Vec<Type*>& ts, u32 np, Type* ret, const Loc& l) {
  if (unevalDepth)
    return;
  for (u32 i = np; i < ts.n; i++)
    if (!vecAbi() && hasVec(ts[i]))
      cError(l, "an argument of %s in '...' is not supported yet", tn(ts[i]));
  // the structure o as an argument that is known to be one of '...'
  auto ofDots = [&](Expr*& o, Type*& t) {
    t = asUnion(t);
    Vec<Stmt*> ss;
    if (!isLval(o)) {
      Var* v = newVar(0, o->ty->plain(), l);
      v->mem = true;
      ss.push(let(v, o, l));
      o = nameOf(v, l);
    }
    o = deref(retype(addrOf(o, types.ptr(o->ty)), types.ptr(t)), l);
    if (ss.n)
      o = seq(ss, o);
  };
  if (T.cc == CC_SYSV_X64) {
    // (3.5.7: vectors above 16 bytes are on the stack)
    for (u32 i = np; i < ts.n; i++)
      if (ts[i]->size() > 16 && hasVec(ts[i]))
        ofDots(av[i], ts[i]);
    // al bounds the vector registers used (System V x86-64 ABI 3.5.7)
    u32 fp = 0;
    for (Type* t : ts)
      fp += t->kind == Type::Struct ? 2 : t->isFloat();
    av.push(num(fp < 8 ? fp : 8, types.tcount, l));
    ts.push(types.tcount);
    return;
  }
  if (!vaD || (T.macho && !T.syscallFn))
    cError(l, "calls of functions with '...' are not supported on %s yet", T.name);
  if (!vaD->words)
    return;
  for (u32 i = np; i < av.n; i++) {
    if (Type* ce = T.cc == CC_ALPHA ? complexElemOf(ts[i]) : nullptr; ce && ce->bits <= 64) {
      // GCC: two arguments, floats by reference
      Var* v = newVar(0, ts[i]->plain(), l);
      v->mem = true;
      Vec<Stmt*> ss;
      ss.push(let(v, av[i], l));
      for (u32 j = 0; j < 2; j++) {
        Expr* x = field(nameOf(v, l), ce, j * ce->size(), l);
        x = ce->isFloat() && ce->bits == 32 ? addrOf(x, types.ptr(ce)) : promote(x);
        av[i + j] = j ? x : seq(ss, x);
        ts[i + j] = x->ty;
        if (!j) {
          av.insert(i + 1, nullptr);
          ts.insert(i + 1, nullptr);
        }
      }
      i++;
      continue;
    }
    if (ts[i]->kind == Type::Struct)
      ofDots(av[i], ts[i]);
    if (vaD->tag)
      continue;
    if (ts[i]->isFloat() && ts[i]->bits > 64)
      ts[i] = types.tquadarg;
    else if (ts[i]->isFloat()) {
      Expr* b = mk(EK::Call, types.ti64, av[i]->loc);
      b->builtin = BI_BITCAST;
      Vec<Expr*> one;
      one.push(av[i]);
      b->args = A.slice(one);
      av[i] = b;
      ts[i] = types.ti64;
    }
  }
  if (T.wordBits() == 64)
    return;
  // one aligned to two words is in an even register and the next: another argument fills an odd one
  Vec<Expr*> av0 = std::move(av);
  Vec<Type*> ts0 = std::move(ts);
  av.clear();
  ts.clear();
  for (u32 i = 0; i < av0.n; i++) {
    if (i >= np && ts0[i]->align() >= 8 && ts0[i]->size() == 8 && intArgRegs(T, ts, ret) % 2) {
      av.push(num(0, types.ti32, l));
      ts.push(types.ti32);
    }
    av.push(av0[i]);
    ts.push(ts0[i]);
  }
}

Expr* CParser::use(Ent* e, Sym s, const Loc& l) {
  if (e->access)
    cxxCheckAccess(e->memberOf, e->memberOf, e->access, s, l);
  Expr* x = useOf(e, s, l);
  if (cxx)
    cxxNames(x, e);
  return x;
}

// the type decltype gives for e, or for (e) (9.2.9.6)
CParser::Entity CParser::cxxDecltype(Expr* e, bool paren) {
  if (e == cxxNamed.e && !paren)
    return cxxNamed;
  Entity r{e, e->ty, 0, e->cConst};
  Expr* o = e;
  while (!isLval(o) && (o->k == EK::Field || o->k == EK::Index) && !isPtr(o->a->ty))
    o = o->a;
  if (isFnLval(e)) {
    r.ty = fnTypeOf(e->ty);
    r.ref = !isFnName(e) || paren;
  } else if (o != e || (e->cXval && e->k != EK::Block && e->ty->kind != Type::Fn)) {
    r.ref = 2;
  } else {
    r.ref = isLval(e);
  }
  return r;
}

Expr* CParser::useOf(Ent* e, Sym s, const Loc& l) {
  Expr* x;
  if (e->k == Ent::Enum && e->arg) {
    if (const CxxFunc* f = e->arg->cf; f && f->member == MK_METHOD) {
      x = cxxMemberFnPtr(f, l);
      return x->ty == e->ty->unqual() ? x : convert(x, e->ty, "template argument");
    }
    x = A.make<Expr>(*e->arg->obj);
    x->loc = l;
    if (e->arg->refTo || isFnName(x))
      return e->arg->refTo ? x : retype(x, e->ty);
    return retype(x->ty->kind == Type::Array && x->ty->elem->plain() == e->ty->elem->plain() ? rv(x) : addrOf(x, types.ptr(full(x->ty, x->cConst))), e->ty);
  }
  if (e->k == Ent::Enum)
    return findMemberPtr(e->ty) && e->ty->plain()->kind == Type::Struct ? zero(e->ty, l) : num((u64)e->val, e->ty, l);
  if (e->k == Ent::Typedef)
    cError(l, "unexpected type name '%s'", S(s));
  if (e->k == Ent::Pack || e->k == Ent::ValPack)
    cError(l, "unexpanded parameter pack '%s'", S(s));
  if (e->k == Ent::Overload)
    return cxxFnNames(e, nullptr, s, l);
  if (e->k == Ent::Func_) {
    x = mk(EK::Name, e->ty->elem, l);
    x->fn = e->fn;
    addFunc(e->fn);
  } else if (!e->var) {
    if (cxx) {
      if (CxxClassTmpl* ct = entAsClassTmpl(e); ct && (k() == T_LPAREN || k() == T_LBRACE)) {
        const u32 open = at;
        bool braced = accept(T_LBRACE);
        if (!braced)
          expect(T_LPAREN);
        u16 endTok = braced ? T_RBRACE : T_RPAREN;
        Vec<Expr*> cargs;
        cxxParseArgList(cargs, nullptr, nullptr, endTok);
        expect(endTok);
        return cxxTempConstruct(cxxCtadDeduce(ct, cargs, braced ? open : 0, l), cargs, l, braced);
      }
    }
    cError(l, "cannot use '%s' as a value", S(s));
  } else if (u64 loff = 0; cxx && curClass && curClass->isLambda && thisVar && e->depth < fnBaseDepth &&
                           !e->var->global && e->var->name && cxxFindField(curClass, e->var->name, loff)) {
    return member(nameOf(thisVar, l), e->var->name, l);
  } else if (e->isRef) {
    Expr* p = cxxVarUse(e->var, l);
    p->sym = s;
    markUsed(e, l);
    Expr* d = deref(p, l);
    if (e->bits)
      d = bitMember(d, *e->bits, false, l);
    d->cConst = e->cnst;
    return d;
  } else if (isVla(e->ty)) {
    return mkVlaExpr(nameOf(e->var, l), e->ty, l);
  } else {
    x = cxxVarUse(e->var, l);
    x->ty = types.unconst(e->ty);
    x->cRank = e->rank;
    x->cConst = e->cnst || e->ty->isConst();
  }
  x->sym = s;
  markUsed(e, l);
  return x;
}

Expr* CParser::number(const CTok& t) {
  std::string_view s = S(t.s);
  const char* p = S(t.s);
  bool hex = s.size() > 1 && p[0] == '0' && (p[1] | 32) == 'x', bin = s.size() > 1 && p[0] == '0' && (p[1] | 32) == 'b';
  bool flt = false;
  // GNU C: an imaginary constant, its i or j among the other suffixes; C++'s operator "" takes it first
  if (size_t i = s.find_first_of("iIjJ"); i != s.npos && s.find_first_not_of("uUlLfFqQ", i + 1) == s.npos &&
                                          s.find_last_of("0123456789abcdefABCDEF.uUlLqQ", i) == i - 1) {
    Ent* op = cxx ? cxxLookupName(strtab.internf("operator\"\"%s", p + i)) : nullptr;
    if (!op || op->k != Ent::Overload) {
      CTok real = t;
      real.s = strtab.internf("%.*s%s", (int)i, p, p + i + 1);
      Expr* im = number(real);
      Vec<Stmt*> none;
      return complexOf(complexType(im->ty, t.loc), zero(im->ty, t.loc), im, none, t.loc);
    }
  }
  for (char c : s)
    flt |= c == '.' || (hex ? (c | 32) == 'p' : (c | 32) == 'e');
  char* e;
  if (flt) {
    double v = strtod(p, &e);
    std::string_view sfx = e;
    if (sfx == "l" || sfx == "L")
      return fnum(Real::parse(p), tldouble, t.loc);
    if (sfx == "f" || sfx == "F")
      return fnum(Real::of(strtof(p, &e)), types.tf32, t.loc);
    if (sfx == "f128" || sfx == "F128" || sfx == "q" || sfx == "Q") {
      checkFloat128(tfloat128, t.loc);
      return fnum(Real::parse(p), tfloat128, t.loc);
    }
    if (sfx.size()) {
      if (cxx) {
        Sym udlSym = strtab.internf("operator\"\"%.*s", (int)sfx.size(), sfx.data());
        if (Ent* ue = cxxLookupName(udlSym); ue && ue->k == Ent::Overload) {
          Vec<Expr*> args;
          Expr* a = fnum(Real::parse(p), tldouble, t.loc);  // [lex.ext]/4
          args.push(a);
          Vec<bool> lv, cs;
          lv.push(false);
          cs.push(false);
          Vec<CxxTmplArg> noExpl;
          Vec<CxxFunc*> cands;
          Vec<CxxFuncTmpl*> ftmpls;
          if (ue->overloads)
            for (CxxFunc* f : *ue->overloads)
              if (f->params.n == 1 && f->params[0].ty->plain()->isFloat())
                cands.push(f);
          if (ue->ftmpls)
            for (CxxFuncTmpl* ft : *ue->ftmpls)
              ftmpls.push(ft);
          if (CxxFunc* cf = cxxResolveCall(cands, ftmpls, noExpl, false, args, lv, cs, t.loc, S(udlSym), true))
            return cxxCallFunc(cf, nullptr, args, t.loc);
        }
      }
      cError(t.loc, "'%s' is no number", p);
    }
    return fnum(Real::of(v), types.tf64, t.loc);
  }
  errno = 0;
  const char* start = bin ? p + 2 : p;
  u64 v = strtoull(start, &e, bin ? 2 : 0);
  if (e == start)
    cError(t.loc, "'%s' is no number", p);
  if (errno)
    cError(t.loc, "'%s' is too large", p);
  char* sfxStart = e;
  bool u = false, badSfx = false;
  u32 l = 0;
  char lc = 0;
  // the suffixes of Microsoft's headers: i64, ui64 (and of 8 to 32 bits)
  if (T.pe) {
    std::string_view x = e;
    bool un = x.size() && (x[0] | 32) == 'u';
    x.remove_prefix(un);
    if (x.size() > 1 && (x[0] | 32) == 'i') {
      x.remove_prefix(1);
      if (x == "8" || x == "16" || x == "32" || x == "64") {
        u = un;
        l = x == "64" ? 2 : 0;
        e += strlen(e);
      }
    }
  }
  // C23: wb, the narrowest _BitInt with the value
  if (std::string_view x = e; !cxx && x.size() > 1) {
    bool un = (x[0] | 32) == 'u', back = !un && (x.back() | 32) == 'u';
    x = x.substr(un, x.size() - un - back);
    if (x == "wb" || x == "WB") {
      u32 n = !(un || back);
      for (u64 r = v; r; r >>= 1)
        n++;
      n = n < 2 && !(un || back) ? 2 : n ? n
                                         : 1;
      if (n > BITINT_MAX)
        cError(t.loc, "'%s' is too large", p);
      return num(v, bitInt(n, !(un || back)), t.loc);
    }
  }
  for (; *e; e++)
    if ((*e | 32) == 'u') {
      if (u) {
        badSfx = true;
        break;
      }
      u = true;
    } else if ((*e | 32) == 'l') {
      if (l == 2 || (l == 1 && (*e != lc || (e[-1] | 32) != 'l'))) {
        badSfx = true;
        break;
      }
      lc = *e;
      l++;
    } else {
      badSfx = true;
      break;
    }
  if (badSfx) {
    if (cxx && *sfxStart) {
      Sym udlSym = strtab.internf("operator\"\"%s", sfxStart);
      if (Ent* ue = cxxLookupName(udlSym); ue && ue->k == Ent::Overload) {
        // 1. Prefer non-template integer literal operator: operator""suf(unsigned long long)
        Vec<CxxFunc*> intCands;
        if (ue->overloads)
          for (CxxFunc* f : *ue->overloads)
            if (f->params.n == 1 && f->params[0].ty->plain()->isInt())
              intCands.push(f);
        if (intCands.n) {
          Vec<Expr*> args;
          Expr* a = num(v, tullong, t.loc);
          args.push(a);
          Vec<bool> lv, cs;
          lv.push(false);
          cs.push(false);
          Vec<CxxTmplArg> noExpl;
          Vec<CxxFuncTmpl*> noTmpls;
          if (CxxFunc* cf = cxxResolveCall(intCands, noTmpls, noExpl, false, args, lv, cs, t.loc, S(udlSym), true))
            return cxxCallFunc(cf, nullptr, args, t.loc);
        }
        // 2. Literal operator template: template<char... Digits> operator""suf()
        if (ue->ftmpls && ue->ftmpls->n) {
          Vec<CxxTmplArg> dargs;
          for (const char* q = p; q < sfxStart; q++) {
            if (*q == '\'')
              continue;
            CxxTmplArg da;
            da.isType = false;
            da.val = (i64)(i8)*q;
            da.valTy = tchar;
            dargs.push(da);
          }
          Vec<CxxFunc*> noCands;
          Vec<CxxFuncTmpl*> ftmpls;
          for (CxxFuncTmpl* ft : *ue->ftmpls)
            ftmpls.push(ft);
          Vec<Expr*> noArgs;
          Vec<bool> noLv, noCs;
          if (CxxFunc* cf = cxxResolveCall(noCands, ftmpls, dargs, true, noArgs, noLv, noCs, t.loc, S(udlSym), true))
            return cxxCallFunc(cf, nullptr, noArgs, t.loc);
        }
      }
    }
    cError(t.loc, "'%s' is no number", p);
  }
  bool dec = p[0] != '0';
  Type* cand[] = {tint, tuint, tlong, tulong, tllong, tullong};
  for (u32 i = l > 1 ? 4 : l * 2; i < countof(cand); i++) {
    Type* c = cand[i];
    if ((u && c->sign) || (!u && dec && !c->sign))
      continue;
    if (c->bits == 64 ? !c->sign || (i64)v >= 0 : v >> (c->bits - c->sign) == 0) {
      Expr* r = num(v, c, t.loc);
      r->cRank = i >= 4 ? 2 : i >= 2 ? 1
                                     : 0;
      return r;
    }
  }
  Expr* r = num(v, tullong, t.loc);
  r->cRank = 2;
  return r;
}

// the element type of the wide string n tokens ahead, null for one of char
Type* CParser::wideString(u32 n) {
  Type* t = nullptr;
  for (; k(n) == T_STR; n++) {
    const char* p = S(peek(n).s);
    if (p[0] == 'L')
      t = twchar;
    else if (p[0] == 'u' && p[1] != '8')
      t = tchar16;
    else if (p[0] == 'U')
      t = tchar32;
  }
  return t;
}

// its elements without the zero at the end
void CParser::wideElems(Type* et, Vec<u32>& out) {
  for (; k() == T_STR; at++) {
    const char* p = S(peek().s);
    while (*p && *p != '"')
      p++;
    if (*p == '"')
      p++;
    while (*p && *p != '"') {
      bool unit = *p == '\\' && (p[1] | 32) != 'u';
      u32 c = cWideChar(p);
      if (et->bits == 16 && c > 0xffff && !unit) {
        // UTF-16 surrogates
        out.push(0xd800 + ((c - 0x10000) >> 10));
        c = 0xdc00 + ((c - 0x10000) & 0x3ff);
      }
      out.push(c);
    }
  }
}

Expr* CParser::string() {
  Loc l = loc();
  if (Type* et = wideString(0)) {
    Vec<u32> cs;
    wideElems(et, cs);
    cs.push(0u);
    Vec<Expr*> elems;
    for (u32 c : cs)
      elems.push(num(c, et, l));
    Type* arrTy = types.array(et, elems.n);
    Expr* lit = mk(EK::ArrayLit, arrTy, l);
    lit->args = A.slice(elems);
    Var* g = global(strtab.internf(".wstr.%u", statics++), arrTy, l);
    g->mut = false;
    g->value = lit;
    addGlobal(g, lit);
    Expr* ws = nameOf(g, l);
    ws->cConst = cxx;
    return et == twchar ? ranked(ws, ct.wchar) : ws;
  }
  StrBuf b;
  Type* et = tchar;
  u8 rank = 3;
  for (; k() == T_STR; at++) {
    const char* p = S(peek().s);
    if ((cxx ? cxxStd >= 2020 : c23) && *p == 'u') {
      et = tchar8;
      rank = cxx ? 3 : 0;
    }
    while (*p && *p != '"')
      p++;
    if (*p == '"')
      p++;
    while (*p && *p != '"')
      if (*p == '\\') {
        bool uni = p[1] == 'u' || p[1] == 'U';
        u32 c = cEscape(p);
        if (uni)
          cPutUtf8(b, c);
        else
          b.put((char)c);
      } else {
        b.put(*p++);
      }
  }
  Expr* e = mk(EK::Str, types.array(et, b.size() + 1), l);
  e->sym = b.intern();
  e->cRank = rank;
  e->cConst = cxx;
  if (cxx && k() == T_IDENT && !key()) {
    Sym udlName = strtab.internf("operator\"\"%s", S(peek().s));
    if (Ent* oe = cxxLookupName(udlName); oe && oe->k == Ent::Overload) {
      at++;
      Vec<Expr*> uargs;
      Vec<bool> ulv, ucs;
      uargs.push(e);
      ulv.push(true);
      ucs.push(true);
      uargs.push(num(b.size(), tuintptr(), l));
      ulv.push(false);
      ucs.push(false);
      static const Vec<CxxFuncTmpl*> noTmpls;
      Vec<CxxTmplArg> noExpl;
      CxxFunc* cf = cxxResolveCall(*oe->overloads, oe->ftmpls ? *oe->ftmpls : noTmpls, noExpl, false, uargs, ulv, ucs, l, S(udlName));
      return cxxCallFunc(cf, nullptr, uargs, l);
    }
  }
  return e;
}

bool CParser::strInit(Type* t, Init* i) {
  if (t->kind != Type::Array || !t->elem->isInt())
    return false;
  // "..", also in parentheses (GNU C), in braces
  u32 brace = k() == T_LBRACE, par = 0, j = brace;
  for (; k(j) == T_LPAREN; j++)
    par++;
  if (k(j) != T_STR)
    return false;
  Type* et = wideString(j);
  if (et ? t->elem->bits != et->bits : !isChar(t->elem))
    return false;
  while (k(j) == T_STR)
    j++;
  for (u32 n = 0; n < par; n++)
    if (k(j++) != T_RPAREN)
      return false;
  if (brace ? !(k(j) == T_RBRACE || (k(j) == T_COMMA && k(j + 1) == T_RBRACE)) : !(k(j) == T_COMMA || k(j) == T_SEMI || k(j) == T_RBRACE || k(j) == T_RPAREN))
    return false;
  at += brace + par;
  i->all();
  Loc l = loc();
  Vec<u32> cs;
  if (et) {
    wideElems(et, cs);
  } else {
    Expr* s = string();
    const char* str = S(s->sym);
    for (u32 c = 0; c < strtab.len(s->sym); c++)
      cs.push((u8)str[c]);
  }
  at += par;
  if (brace) {
    accept(T_COMMA);
    expect(T_RBRACE);
  }
  u32 n = cs.n;
  if (t->len && n > t->len) {
    if (cxx)
      cError(l, "the string is longer than its array");
    warnAt(W_EXCESS_INIT, l, "the string is longer than its array");
    cs.resize(n = (u32)t->len);
  }
  if (!t->len || n < t->len)
    cs.push(0u);
  for (u32 c = 0; c < cs.n; c++)
    subInit(i, c)->e = num(cs[c], t->elem->unqual(), l);
  return true;
}

// at (T){..} for a value of type T: moves to its braces, which say the same
bool CParser::literalBraces(Type*& t) {
  if (cxx || k() != T_LPAREN || !isType(1))
    return false;
  u32 from = at, open = skipGroup(at);
  for (u32 j = at; j < open; j++)
    if (toks[j].k == T_LBRACE)
      return false;
  if (toks[open].k != T_LBRACE)
    return false;
  u16 next = toks[skipGroup(open)].k;
  if (next != T_COMMA && next != T_SEMI && next != T_RBRACE)
    return false;
  at++;
  Type* x = typeName_()->plain();
  at = open;
  if (t->kind == Type::Array && x->kind == Type::Array && x->elem->plain() == t->elem->plain() && !isVla(x) &&
      (!t->len || !x->len || t->len == x->len)) {
    if (!t->len)
      t = types.array(t->elem, x->len);
    return true;
  }
  if (t->kind == Type::Struct && x == t->plain())
    return true;
  at = from;
  return false;
}

void CParser::initOf(Type* t, Init* i) {
  Depth _d(*this, loc());
  if (t->kind == Type::Struct)
    literalBraces(t);
  if (strInit(t, i))
    return;
  bool parts = (t->kind == Type::Array || t->kind == Type::Struct) && !findMemberPtr(t) && !wideOf(t);
  auto value = [&] {
    if (k() == C_EMBED)
      return embedByte();
    if (initValue.e && initValue.from == at) {
      at = initValue.end;
      Expr* e = initValue.e;
      initValue = {};
      return e;
    }
    return assignment();
  };
  if (accept(T_LBRACE)) {
    i->all();
    if (complexElemOf(t) && k() != T_RBRACE && k() != T_LBRACE && k() != T_DOT && k() != C_EMBED) {
      // a complex value, else its parts
      const u32 from = at;
      Expr* e = value();
      if (complexElemOf(e->ty)) {
        i->e = convert(e, t, "initializer");
        accept(T_COMMA);
        expect(T_RBRACE);
        return;
      }
      if (!cxx)
        initValue = {from, at, e};
      at = from;
    }
    if (parts) {
      if (cxx && t->kind == Type::Struct) {
        needComplete(t, loc());
        if (((CStruct*)t->sd)->hasUserCtor || ctorBases((CStruct*)t->sd)) {
          at--;
          Vec<Stmt*> made;
          i->e = cxxBracedExpr(t, loc(), extendInit ? &made : nullptr);
          i->e = cxxInPlace(made, i->e, loc());
          return;
        }
      }
      if (cxx && t->kind == Type::Struct && k() != T_RBRACE && k() != T_DOT && k() != T_LBRACE) {
        bool isPackElem = false;
        {
          u32 ps = at, par = 0, ang = 0;
          while (ps < toks.n) {
            u16 tk = toks[ps].k;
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
              else if (tk == T_ELLIPSIS && ang == 0 && ps + 1 < toks.n &&
                       (toks[ps + 1].k == T_COMMA || toks[ps + 1].k == T_RBRACE)) {
                isPackElem = true;
                break;
              }
            }
            ps++;
          }
        }
        if (!isPackElem) {
          u32 sv = at;
          Expr* e = assignment();
          if (e->ty->plain() == t->plain() && (k() == T_RBRACE || (k() == T_COMMA && k(1) == T_RBRACE))) {
            accept(T_COMMA);
            i->e = rv(e);
            expect(T_RBRACE);
            return;
          }
          at = sv;
        }
      }
      SaveVal<bool> all(oneInit, false);
      u32 dots = cxx ? cxxFindTop(T_ELLIPSIS, at, toks.n) : 0;
      while (dots && toks[dots].k == T_ELLIPSIS && kwAt(dots - 1) == K_sizeof)
        dots = cxxFindTop(T_ELLIPSIS, dots + 1, toks.n);
      if (dots && toks[dots].k == T_ELLIPSIS)
        initExpanded(t, i);
      else
        initList(t, i, 0, true);
    } else if (k() == T_RBRACE) {
      i->e = zero(t, loc());
    } else {
      initOf(t, i);
      for (bool first = true; (embedOff || accept(T_COMMA)) && k() != T_RBRACE; first = false)
        excessInit(first);
    }
    expect(T_RBRACE);
    return;
  }
  if (!parts || complexElemOf(t)) {
    i->all();
    i->e = convert(value(), t, "initializer");
    return;
  }
  // without braces the values are its parts', the others keep what they have (6.7.9p19)
  if (t->kind == Type::Struct && k() != C_EMBED) {
    // a value of the struct, else of its first member
    u32 from = at;
    Expr* e = value();
    if (e->ty->plain() == t->plain()) {
      i->all();
      i->e = e;
      return;
    }
    if ((cxx && ((CStruct*)t->sd)->hasUserCtor) || (vecElemOf(t) && vecElemOf(e->ty))) {
      i->all();
      i->e = convert(e, t, "initializer");
      return;
    }
    if (cxx && e->ty->plain()->kind == Type::Struct) {
      if (Expr* c = isBaseOf((CStruct*)t->plain()->sd, (CStruct*)e->ty->plain()->sd) ? convert(e, t, "initializer") : cxxTryConvOp(e, t->plain(), false, loc())) {
        i->all();
        i->e = c;
        return;
      }
    }
    if (!cxx)
      initValue = {from, at, e};
    at = from;
  }
  initList(t, i, 0, false);
  initValue = {};
}

// an initializer without an object
void CParser::excessInit(bool first) {
  if (cxx)
    cError(loc(), "too many initializers");
  if (first)
    warnAt(W_EXCESS_INIT, loc(), "too many initializers");
  if (k() == T_LBRACE) {
    skipBraces();
    return;
  }
  unevalDepth++;
  assignment();
  unevalDepth--;
}

// from subobject n on; within the braces of an object around it, or after a
// designator (n > 0), it ends where t does
void CParser::initList(Type* t, Init* i, u32 n, bool braces) {
  u32 max = numSubs(t);
  if (n && t->kind == Type::Struct && t->sd->isUnion)
    max = n;
  for (bool first = !n;; first = false) {
    if (k() == T_RBRACE)
      return;
    if (embedOff) {
      if (!braces && n >= max)
        return;
    } else if (!first) {
      if ((!braces && oneInit) || k() != T_COMMA || (!braces && (n >= max || k(1) == T_DOT || k(1) == T_LBRACK || k(1) == T_RBRACE)))
        return;
      at++;
      if (k() == T_RBRACE)
        return;
    }
    if (k() == C_EMBED && n < max && t->kind == Type::Array && t->elem->plain()->kind == Type::Int) {
      const u32 some = std::min(strtab.len(peek().s) - embedOff, max - n);
      addBytes(i, Init::Bytes{t->elem->unqual(), loc(), peek().s, n, embedOff, some});
      pastEmbed(some);
      n += some;
      continue;
    }
    if (braces && (k() == T_DOT || (k() == T_LBRACK && (!cxx || (t->kind == Type::Array && !isLambda()))))) {
      n = designator(t, i) + 1;
    } else {
      while (cxx && t->kind == Type::Struct && n < max && !takesInit(((CStruct*)t->sd)->members[n]))
        n++;
      if (n >= max) {
        excessInit(n++ == max);
        continue;
      }
      initPart(t, i, n);
      n++;
    }
    if (t->kind == Type::Struct && t->sd->isUnion)
      max = n;
  }
}

// the next initializer for part n
void CParser::initPart(Type* t, Init* i, u32 n) {
  if (t->kind == Type::Struct && t->sd->isUnion)
    setUnion(i, n);
  if (cxx && t->kind == Type::Struct && ((CStruct*)t->sd)->members[n].isRef) {
    const Member_& mb = ((CStruct*)t->sd)->members[n];
    Vec<Stmt*> made;
    Expr* to = cxxBindRef(k() == T_LBRACE ? cxxBracedExpr(mb.ty, loc()) : assignment(), mb.ty, mb.isConst, made, loc(), mb.isRvalRef, extendInit);
    subInit(i, n)->e = cxxInPlace(made, to, loc());
  } else {
    initOf(subType(t, n), subInit(i, n));
  }
}

// a list with expansions, whose elements also fill parts without braces of their own ([dcl.init.aggr]/15): one by one
void CParser::initExpanded(Type* t, Init* i) {
  struct Open {
    Type* t;
    Init* i;
    u32 n;
    bool next() {
      const bool st = t->kind == Type::Struct;
      while (st && n < numSubs(t) && !takesInit(((CStruct*)t->sd)->members[n]))
        n++;
      return n < (st && t->sd->isUnion && i->which >= 0 ? 0 : numSubs(t));
    }
  };
  Vec<Open> open;
  open.push(Open{t, i, 0});
  auto one = [&] {
    CtadGuard ctadGuard{*this, ctadInit, ctadLams.n};  // a lambda is another one per element
    while (!open.back().next() && open.n > 1)
      open.pop();
    Open o = open.back();
    if (!o.next())
      cError(loc(), "too many initializers");
    open.back().n++;
    const bool braced = k() == T_LBRACE;
    {
      SaveVal<bool> only(oneInit, true);
      initPart(o.t, o.i, o.n);
    }
    while (!braced) {
      o = Open{subType(o.t, o.n), subInit(o.i, o.n), 0};
      if (o.i->whole || o.i->e || !o.i->sub.n || !o.next())
        break;
      open.push(Open{o.t, o.i, o.n + 1});
    }
  };
  while (k() != T_RBRACE) {
    if (!cxxExpansion(cxxFindTop(T_COMMA, at, toks.n), one))
      one();
    if (!accept(T_COMMA))
      return;
  }
}

u32 CParser::designator(Type* t, Init* i) {
  u32 n = 0, to;
  if (accept(T_LBRACK)) {
    if (t->kind != Type::Array)
      cError(loc(), "an index into %s", tn(t));
    i64 v = constInt("an index");
    i64 hi = v;
    if (accept(T_ELLIPSIS))
      hi = constInt("an index");
    if (v < 0 || hi < v || (u64)hi >= numSubs(t))
      cError(loc(), "the index is outside the array");
    n = (u32)v;
    to = (u32)hi;
    expect(T_RBRACK);
  } else {
    expect(T_DOT);
    Loc l = loc();
    Sym s = ident("a member's name");
    Vec<const Member_*> path;
    if (t->kind != Type::Struct || !findMember(t, s, path))
      cError(l, "%s has no member '%s'", tn(t), S(s));
    n = (u32)(path[0] - ((CStruct*)t->sd)->members.p);
    to = n;
    if (t->sd->isUnion)
      setUnion(i, n);
    // a member of an anonymous one
    if (path.n > 1)
      at -= 2;
  }
  Type* st = subType(t, n);
  bool deeper = k() == T_DOT || k() == T_LBRACK;
  Init* x = to == n ? subInit(i, n) : A.make<Init>();
  u32 last = 0;
  if (deeper) {
    last = designator(st, x);
  } else {
    if (!cxx || k() != T_LBRACE)
      expect(T_ASSIGN);
    if (to == n)
      initPart(t, i, n);
    else
      initOf(st, x);
  }
  if (to > n) {
    hoistInit(x);
    for (u32 j = n; j <= to; j++)
      mergeInit(subInit(i, j), x);
  }
  // the list goes on after the part of the part named last
  if (deeper)
    initList(st, subInit(i, to), last + 1, false);
  return to;
}

// the parts of i given after its value, into the object lv
void CParser::overrides(Expr* lv, Type* t, Init* i, const Loc& l) {
  if (i->bytes)
    for (const Init::Bytes& b : *i->bytes)
      splitBytes(i, b, false);
  i->order();
  for (const Init::Part& p : i->sub) {
    u32 n = p.at;
    Init* s = p.i;
    if (t->kind == Type::Struct && t->sd->isUnion && i->which != (i32)n)
      continue;
    Type* st = subType(t, n);
    Expr* part;
    if (t->kind == Type::Array) {
      part = index(lv, num(n, tintptr(), l), l);
    } else {
      const Member_& x = ((CStruct*)t->sd)->members[n];
      part = x.bits ? bitMember(lv, x, false, l) : field(lv, st, x.off, l);
    }
    if (s->whole || s->e) {
      Expr* v = literal(st, s, l);
      initPre.push(store(part, v ? v : zero(st, l)));
    } else {
      overrides(part, st, s, l);
    }
  }
}

Expr* CParser::literal(Type* t, Init* i, const Loc& l) {
  if (!i)
    return nullptr;
  auto object = [&](Expr* e) {
    Var* v = newVar(0, t->plain(), l);
    v->mem = true;
    const bool parts = cxxOmits(e);
    initPre.push(let(v, parts ? nullptr : e, l));
    if (parts)
      cxxInitAs(nameOf(v, l), e, l, initPre);
    return nameOf(v, l);
  };
  if (i->e) {
    if (!i->sub.n)
      return i->e;
    Expr* v = object(i->e);
    overrides(v, t, i, l);
    return v;
  }
  if (t->kind == Type::Array) {
    if (!t->len && i->len && !flexInit)
      cError(l, "only a static object initializes its flexible array member");
    Expr* e = mk(EK::ArrayLit, t, l);
    Vec<Expr*> es;
    Vec<Sym> places;
    i->order();
    const bool sparse = i->bytes || (!cxx && i->len / 2 > i->sub.n);
    Vec<Init::Bytes> runs;
    if (i->bytes)
      for (const Init::Bytes& b : *i->bytes)
        runs.push(b);
    u32 r = 0;
    // the bytes up to element 'to', without its own
    auto bytesTo = [&](u32 to) {
      while (r < runs.n && runs[r].at <= to) {
        Init::Bytes& b = runs[r];
        const u32 some = std::min(b.n, to - b.at), past = std::min(b.n, some + 1);
        if (some) {
          Expr* x = mk(EK::Str, types.array(types.tu8, some), b.loc);
          x->sym = b.s;
          x->ival = b.off;
          es.push(x);
          places.push(b.at);
        }
        b.at += past;
        b.off += past;
        b.n -= past;
        if (b.n)
          break;
        r++;
      }
    };
    for (const Init::Part& s : i->sub) {
      bytesTo(s.at);
      while (!sparse && es.n < s.at)
        es.push(zero(t->elem, l));
      Expr* x = literal(t->elem, s.i, l);
      es.push(x ? x : zero(t->elem, l));
      if (sparse)
        places.push(s.at);
    }
    bytesTo(UINT32_MAX);
    e->names = A.slice(places);
    while (es.n && es.n < t->len && hasMemberPtr(t->elem))
      es.push(zero(t->elem, l));
    e->args = A.slice(es);
    return e;
  }
  if (t->kind != Type::Struct)
    return nullptr;
  CStruct* d = (CStruct*)t->sd;
  Expr* e = zero(t, l);
  bool flex = flexInit;
  Vec<Pair<const Member_*, Expr*>> late;  // bit-fields with values of run time, and bases
  Vec<Sym> byObj;                         // members whose default initializers use others
  const bool keeps = cxx && cxxKeeps(t);
  i->order();
  for (u32 n = 0; n < (cxx && !d->isUnion ? d->members.n : i->len); n++) {
    const Member_& x = d->members[n];
    flexInit = flex && n + 1 == d->members.n;
    Expr* v = literal(x.ty, i->find(n), l);
    flexInit = flex;
    if (!v && cxx && !d->isUnion && x.defInitTok) {
      if (x.isRef || d->hasVptr || cxxInitUsesObj(d, x)) {
        if (!i->sub.n && !keeps)
          return zero(t, l);  // the default constructor's work
        byObj.push(n);
        continue;
      }
      MemberInitScope scope(*this, d, x);
      SaveVal<Loc> site(srcLocSite, srcLocSite.line ? srcLocSite : l);
      if (accept(T_ASSIGN)) {
        if (k() == T_LBRACE || x.ty->kind == Type::Array) {
          Type* mty = x.ty;
          v = initializer(mty, l);
        } else {
          v = convert(assignment(), x.ty, "member initializer");
        }
      } else if (k() == T_LBRACE) {
        Type* mty = x.ty;
        v = initializer(mty, l);
      }
    }
    if (!v && cxx && !d->isUnion && !x.isRef && cxxImplicitInit(x.ty))
      v = literal(x.ty, A.make<Init>(), l);
    if (!v || (d->isUnion && i->which != (i32)n))
      continue;
    // a base (without tail padding), or an empty [[no_unique_address]] member: no field
    if (x.isBase || (x.overlaps && x.field < 0)) {
      if (x.isBase && v->k != EK::StructLit && ((CStruct*)x.ty->plain()->sd)->nonTrivial)
        cError(l, "the base class '%s' needs braces around its initializer", S(x.ty->plain()->sd->name));
      if (x.field < 0 ? hasEffects(v) : v->k != EK::StructLit) {
        late.push(makePair(&x, v));
      } else if (x.field >= 0) {
        Expr* p = mk(EK::StructLit, d->fields[(u32)x.field].ty, l);
        p->args = v->args;
        p->args.n = p->ty->sd->fields.n;
        e->args[(u32)x.field] = p;
      }
      continue;
    }
    if (!x.bits) {
      e->args[(u32)x.field] = v;
      continue;
    }
    v = fold(v);
    if (v->k != EK::Int) {
      late.push(makePair(&x, v));
      continue;
    }
    if (d->isUnion) {
      Type* u = d->fields[(u32)x.field].ty;
      e->args[(u32)x.field] = num((v->ival & (~0ull >> (64 - x.bits))) << (T.bigEndian ? u->bits - x.bits : 0), u, l);
      continue;
    }
    for (u32 b = 0; b < x.bits; b++) {
      // memory order: from the low bits on little endian, else the high ones
      u32 pos = x.bit + b;
      u64 on = T.bigEndian ? v->ival >> (x.bits - 1 - b) & 1 : v->ival >> b & 1;
      for (u32 f = 0; f < d->fields.n; f++)
        if (!S(d->fields[f].name)[0] && d->fields[f].off == pos / 8) {
          if (!e->args[f])
            e->args[f] = num(0, types.tu8, l);
          e->args[f]->ival |= on << (T.bigEndian ? 7 - pos % 8 : pos % 8);
        }
    }
  }
  e->names = A.slice(byObj);
  if (byObj.n)
    e->ival = extendInit + 2 * staticTemps;
  if (!late.n)
    return e;
  Expr* v = object(e);
  for (auto& b : late)
    if (b.first->bits)
      initPre.push(store(bitMember(v, *b.first, false, l), b.second));
    else if (b.first->field < 0)
      initPre.push(effect(b.second));
    else
      initPre.push(store(partOf(field(v, b.first->ty, b.first->off, l)), rv(b.second)));
  return v;
}

// the pointers to data members that a literal does not name are null, not 0
void CParser::nullMembers(Expr* e) {
  Type* t = e->ty->plain();
  if ((e->k != EK::ArrayLit && e->k != EK::StructLit) || (t->kind == Type::Struct && ((CStruct*)t->sd)->isUnion))
    return;
  Vec<Expr*> es;
  es.resize(e->k == EK::ArrayLit ? (u32)t->len : t->sd->fields.n);
  for (u32 i = 0; i < es.n; i++) {
    es[i] = i < e->args.n ? e->args[i] : nullptr;
    Type* m = e->k == EK::ArrayLit ? t->elem : t->sd->fields[i].ty;
    if (es[i])
      nullMembers(es[i]);
    else if (hasMemberPtr(m))
      es[i] = zero(m, e->loc);
  }
  e->args = A.slice(es);
}

Expr* CParser::initializer(Type*& t, const Loc& l, Vec<Stmt*>* pre) {
  if (!(t->kind == Type::Array && !t->len))
    needComplete(t, l);
  u32 preMark = initPre.n;
  Init* i = A.make<Init>();
  bool flex = flexInit;
  flexInit = false;
  u32 par = 0;
  while (k(par) == T_LPAREN)
    par++;
  if (t->kind == Type::Array && !literalBraces(t) && k() != T_LBRACE && k(par) != T_STR)
    cError(loc(), "an array's initializer needs braces");
  initOf(t, i);
  if (t->kind == Type::Array && !t->len) {
    if (!i->len)
      cError(l, "an array without elements");
    t = types.array(t->elem, i->len);
  }
  flexInit = flex && t->kind == Type::Struct;
  Expr* e = literal(t, i, l);
  flexInit = false;
  if (!e)
    e = zero(t, l);
  if (cxx && memberPtrs.n && hasMemberPtr(t))
    nullMembers(e);
  if (initPre.n > preMark) {
    if (pre) {
      for (u32 k = preMark; k < initPre.n; k++)
        pre->push(initPre[k]);
    } else {
      Vec<Stmt*> ss;
      for (u32 k = preMark; k < initPre.n; k++)
        ss.push(initPre[k]);
      e = seq(ss, e);
    }
    initPre.n = preMark;
  }
  return e;
}

// does the default initializer of d's member x name non-static members?
bool CParser::cxxInitUsesObj(CStruct* d, const Member_& x) const {
  for (u32 i = x.defInitTok; i < x.defInitEnd; i++) {
    u16 before = toks[i - 1].k;
    Sym s = toks[i].s;
    if (toks[i].k != T_IDENT || before == T_DOT || before == C_ARROW || before == C_DCOLON)
      continue;
    if ((s < kw.n && kw[s] == K_this) || cxxFieldAt(d, s).m)
      return true;
    for (const CStruct* c = d; c; c = c->cxxBase)
      for (const CxxFunc* f : c->methods)
        if (f->name == s && f->member == MK_METHOD)
          return true;
  }
  return false;
}

// the value of an object of static storage 'T x;', null unless T's implicit
// constructor only applies constants
Expr* CParser::cxxDefaultConst(Type* t, const Loc& l) {
  if (!cxxImplicitInit(t) || cxxNeedsMemberDtor(t->plain()))
    return nullptr;
  u32 mark = initPre.n;
  Expr* e = literal(t, A.make<Init>(), l);
  bool dyn = initPre.n > mark;
  initPre.n = mark;
  return dyn || cxxOmits(e) ? nullptr : tryConstant(e);
}

Func* CParser::declareFunc(Declor& d, const Spec& sp) {
  Type* ft = d.ty->elem;
  Ent* old = get(names, d.name);
  if (old && old->k == Ent::Func_ && old->ty != d.ty && !noproto(old->ty->elem) && !noproto(ft))
    cError(d.loc, "'%s' is declared with another type", S(d.name));
  Func* f = nullptr;
  bool stat = sp.store == K_static || (old && old->k == Ent::Func_ && !old->fn->pub) || inlineOnly(d.name);
  if (old && old->k == Ent::Func_)
    f = old->fn;
  Sym link = d.name;
  Spec lsp = sp;
  while (key() == K___attribute__ || key() == K___asm__ || (cxx && k() == T_LBRACK && k(1) == T_LBRACK))
    if (key() == K___asm__)
      link = asmName(link);
    else
      attributes(&lsp);
  u8 hooks = (old && old->k == Ent::Func_ ? old->hooks : 0) | (lsp.ctor ? 1 : 0) | (lsp.dtor ? 2 : 0) | (lsp.weak ? Ent::HOOK_WEAK : 0);
  if (f && link != d.name && link != f->name) {
    if (stat || f->checked || ext(f->name)->used)
      cError(d.loc, "'%s' is named '%s' too late", S(d.name), S(link));
    f = nullptr;
  }
  Extern* x = stat ? nullptr : ext(link);
  if (!f && x && x->fn) {
    f = x->fn;
    // rivr's function, or the one of another file; another C name for a symbol
    // from outside can have a type of its own (glibc's nexttoward: nextafter)
    if (f->ty != ft && !sameAbi(f->ty, f->variadic ? fixedPart(ft) : ft)) {
      if (link == d.name || f->checked)
        cError(d.loc, "'%s' is defined with another type", S(link));
      f = nullptr;
    }
  }
  if (!f) {
    f = A.make<Func>();
    f->name = link;
    f->loc = d.loc;
    f->pub = !stat;
  }
  if (lsp.weak && (stat || hooks & Ent::HOOK_DEFINED))
    cError(d.loc, "weak requires an external function declaration");
  f->weak |= lsp.weak && !f->checked;
  fnAttrs(f, lsp, d);
  if (std::string_view(S(link)) == "__jit_debug_register_code")
    f->noinline = true;
  if (x && !x->fn) {
    if (x->var)
      cError(d.loc, "'%s' is a variable elsewhere", S(link));
    x->fn = f;
  }
  if (!f->checked && (!f->ty || noproto(f->ty))) {
    f->ty = ft->code();
    f->ret = f->ty->elem;
  }
  if (!cxx) {
    Type* rt = ft->elem;
    f->retRank = rt == sp.ty->plain() || (rt->kind == Type::Ptr && rt->elem->plain() == sp.ty->plain()) ? sp.rank : 0;
  }
  Ent* e = bind(d.name, Ent::Func_, noproto(ft) && old && old->k == Ent::Func_ ? old->ty : d.ty, d.loc);
  e->fn = f;
  e->hooks = hooks;
  return f;
}

void CParser::define(Declor& d, const Spec& sp) {
  Func* f = declareFunc(d, sp);
  Ent* self = get(names, d.name);
  bool weak = self->hooks & Ent::HOOK_WEAK, again = self->hooks & Ent::HOOK_DEFINED;
  self->hooks |= Ent::HOOK_DEFINED;
  noWeakDef(weak, d.loc);
  Extern* x = f->pub ? ext(f->name) : nullptr;
  if (f->checked && x && !again && (weak || f->weak)) {
    // of the files compiled together a strong definition is used, else the first
    if (weak) {
      f = A.make<Func>();
      f->name = d.name;
      f->index = ~0u;
      f->used = true;
    }
    f->vars.clear();
    weak = false;
  } else if (f->checked || (x && x->defined))
    cError(d.loc, "redefinition of '%s'", S(d.name));
  // Microsoft's compilers define an inline function wherever it is used, one copy linked
  f->weak = weak || (T.pe && f->pub && sp.inl);
  f->replaceable = weak && object;
  if (x)
    x->defined = true;
  Type* ft = d.ty->elem;
  if (ft->elem->kind != Type::Void)
    needComplete(ft->elem, d.loc);
  checkReturnAbi(ft->elem, d.loc);
  noFloat16(ft, d.loc);
  if (variadic(ft)) {
    if (!vaD)
      cError(d.loc, "definitions of functions with '...' are not supported yet");
    f->variadic = true;
    ft = fixedPart(ft);
  }
  if (noproto(ft)) {
    ft = oldStyleType(d, ft, d.params.n ? self->ty->elem : ft);
    noFloat16(ft, d.loc);
  }
  if (f->pub)
    noVecAbi(ft, d.loc);
  // calls read before went through the type without a prototype
  f->ty = ft;
  f->ret = ft->elem;
  f->loc = d.loc;
  f->checked = true;
  f->inlineHint = sp.inl || sp.alwaysInline;
  f->softInline = !sp.alwaysInline;
  f->alwaysInline = sp.alwaysInline;
  addFunc(f);
  addHooks(f, get(names, d.name)->hooks, d.loc);
  fn = f;
  jumps = false;
  labels.clear();
  gotos.clear();
  vmOuter.clear();
  vmCur = 0;
  hoisted.clear();
  bitRefs.clear();
  u32 mark = enter();
  fnBaseDepth = depth;
  Vec<Param> ps;
  Vec<Stmt*> ss, lens;
  const bool oldStyle = noproto(d.ty->elem);
  for (Param_& p : d.params) {
    needComplete(p.ty, p.loc);
    checkFloat128(p.ty, p.loc);
    if (p.lenTok) {
      std::swap(at, p.lenTok);
      if (Expr* e = rv(assignment()); hasEffects(e))
        lens.push(effect(e));
      std::swap(at, p.lenTok);
    }
    Var* v = p.var;
    v->id = fn->vars.n;
    v->mem = p.ty->kind == Type::Struct || p.ty->vol;
    fn->vars.push(v);
    if (Type* passed = oldStyle ? ft->params[ps.n] : p.ty; !isPtr(passed) && passed->plain() != p.ty->plain()) {
      v->param = false;
      Var* w = newVar(0, passed, p.loc);
      w->param = true;
      ss.push(let(v, cast(nameOf(w, p.loc), p.ty), p.loc));
      v = w;
    }
    Param q;
    q.name = p.name;
    q.loc = p.loc;
    q.var = v;
    ps.push(q);
    if (p.name)
      bindParam(p);
  }
  f->params = A.slice(ps);
  for (Stmt* s : lens)
    ss.push(s);
  for (Param_& p : d.params)
    materializeVla(p.ty, ss, p.loc);
  Stmt* body = block(false);
  leave(mark);
  for (Stmt* h : hoisted)
    ss.push(h);
  for (Stmt* s : body->body)
    ss.push(s);
  // 5.1.2.2.3 for main; elsewhere the value is not used by the caller
  if (f->ret->kind != Type::Void) {
    Stmt* r = mkS(SK::Return, body->end);
    r->e = std::string_view(S(f->name)) == "main" ? num(0, f->ret, body->end) : zero(f->ret, body->end);
    ss.push(r);
  }
  gotoTable(ss, body->end);
  body->body = A.slice(ss);
  f->body = body;
  for (LabelRef& r : labels)
    if (!r.defined)
      cError(r.loc, "the label '%s' is not defined", S(r.name));
  for (LabelRef& r : labels)
    for (u32 g = 0; r.vm && g < gotos.n; g++) {
      u32 vm = gotos[g].vm;
      while (gotos[g].label == r.label && vm > r.vm)
        vm = vmOuter[vm - 1];
      if (gotos[g].label == r.label && vm != r.vm)
        cError(gotos[g].loc, "a jump into the scope of a variable-length type");
    }
  if (noVla.line)
    cError(noVla, "variable-length arrays are not supported on this target yet");
  // a jump may enter any block, so variables are in memory until the
  // optimizer gives them values again
  if (jumps)
    for (Var* v : f->vars)
      v->mem = true;
  fn = nullptr;
  vlaTypes.clear();
}

// 'goto *p' (GNU C): p is the number of a label whose address is taken, one
// switch at the function's end jumps to it
void CParser::gotoTable(Vec<Stmt*>& ss, const Loc& l) {
  if (!gotoTarget)
    return;
  if (fn->ret->kind == Type::Void)
    ss.push(mkS(SK::Return, l));
  ss.push(gotoLabel);
  Stmt* s = mkS(SK::Switch, l);
  s->e = nameOf(gotoTarget, l);
  Vec<Case> cases;
  auto add = [&](Slice<Expr*> labels, Stmt* st) {
    Case c;
    c.loc = l;
    c.labels = labels;
    Vec<Stmt*> one;
    one.push(st);
    c.body = mkS(SK::Block, l);
    c.body->body = A.slice(one);
    cases.push(c);
  };
  for (LabelRef& r : labels)
    if (r.number) {
      Vec<Expr*> v;
      v.push(num(r.number, tuintptr(), l));
      add(A.slice(v), jump(r.label, l));
    }
  Expr* none = mk(EK::Call, types.tvoid, l);
  none->builtin = BI_UNREACHABLE;
  add({}, exprStmt(none));
  s->cases = A.slice(cases);
  ss.push(s);
  gotoTarget = nullptr;
}

void CParser::declaration(Vec<Stmt*>* out) {
  while (acceptKey(K___extension__)) {
  }
  Spec leadAttr;
  attributes(&leadAttr);
  if (key() == K__Static_assert || key() == K_static_assert) {
    staticAssert();
    return;
  }
  if (!out && key() == K___asm__) {
    cAsmStmt(loc(), nullptr);
    return;
  }
  if (cxx && !out && key() == K_template) {
    if (k(1) == T_LT)
      cxxParseTemplateDecl(false, 0);
    else
      cxxExplicitInst();
    return;
  }
  if (Vec<CxxTmplParam> none; cxx && !out && cxxGuide(curNs, none, 0, loc()))
    return;
  if (cxx && (key() == K_namespace || (!out && key() == K_inline && key(1) == K_namespace))) {
    cxxNamespace(out);
    return;
  }
  if (cxx && key() == K_using) {
    cxxUsing(out);
    return;
  }
  if (cxx && !out && cxxAutoParams()) {
    cxxParseTemplateDecl(false, 0);
    return;
  }
  if (cxx && !out && key() == K_extern && key(1) == K_template) {
    at += 2;
    while (at < toks.n && k() != T_SEMI)
      at++;
    expect(T_SEMI);
    return;
  }
  if (cxx && !out && key() == K_extern && k(1) == T_STR) {
    cxxExternC();
    return;
  }
  // Out-of-line constructor or destructor definition: [inline|constexpr] Cls::Cls(...) or Cls::~Cls()
  if (cxx && !out) {
    u32 ctorSave = at;
    bool ctorInl = false, ctorCexpr = false, ctorExpl = false;
    while (key() == K_inline || key() == K_constexpr || key() == K_consteval || key() == K_constinit ||
           key() == K_explicit || key() == K___attribute__ ||
           (k() == T_LBRACK && k(1) == T_LBRACK)) {
      if (key() == K_inline) {
        ctorInl = true;
        at++;
      } else if (key() == K_constexpr || key() == K_consteval) {
        ctorCexpr = true;
        ctorInl = true;
        at++;
      } else if (key() == K_explicit) {
        ctorExpl = true;
        at++;
      } else if (key() == K_constinit) {
        at++;
      } else {
        attributes();
      }
    }
    CxxScope* qsc = nullptr;
    u32 nextOff = 0;
    if (peekScopePrefix(0, qsc, nextOff) && qsc->isClass && qsc->cls) {
      (void)ctorInl;
      (void)ctorCexpr;
      (void)ctorExpl;
      CStruct* cls = qsc->cls;
      if (k(nextOff) == T_TILDE && k(nextOff + 1) == T_IDENT && peek(nextOff + 1).s == cls->name) {
        Loc dl = loc();
        at += nextOff + 2;
        Declor dc;
        dc.name = cls->name;
        dc.loc = dl;
        dc.isDtor = true;
        CStruct* savedCls = curClass;
        curClass = cls;
        dc.ty = suffix(types.tvoid, &dc.params, false, false, false, &dc);
        curClass = savedCls;
        if (!cls->dtorFn)
          cError(dl, "destructor '%s::~%s' was not declared in class", S(cls->name), S(cls->name));
        if ((ctorInl || ctorCexpr) && cls->dtorFn->fn && cls->dtorFn->fn->pub)
          cls->dtorFn->fn->weak = true;
        if (accept(T_ASSIGN)) {
          if (acceptKey(K_default)) {
            expect(T_SEMI);
            cxxEmitDefaultedFn(cls, cls->dtorFn);
            return;
          }
          if (acceptKey(K_delete)) {
            expect(T_SEMI);
            cls->dtorFn->isDeleted = true;
            cls->dtor = nullptr;
            return;
          }
        }
        cxxDefineFunc(cls->dtorFn, false);
        return;
      }
      if (key(nextOff) == K_operator && isType(nextOff + 1)) {
        Loc ol = loc();
        at += nextOff + 1;
        CStruct* savedCls = curClass;
        curClass = cls;
        Declor dc;
        dc.loc = ol;
        cxxConvDeclor(dc);
        curClass = savedCls;
        Spec osp;
        osp.inl = ctorInl;
        osp.isConstexpr = ctorCexpr;
        osp.isExplicit = ctorExpl;
        CxxFunc* cf = cxxDeclareFunc(dc, osp, cls->scope, cls, MK_METHOD, 0);
        cf->isConvOp = true;
        cxxDefineFunc(cf, false);
        return;
      }
      if (k(nextOff) == T_IDENT && peek(nextOff).s == cls->name && k(nextOff + 1) == T_LPAREN) {
        Loc cl = loc();
        at += nextOff + 1;
        Declor dc;
        dc.name = cls->name;
        dc.loc = cl;
        CStruct* savedCls = curClass;
        curClass = cls;
        CxxScope* in = cls->scope;
        while (in && in->isClass)
          in = in->parent;
        {
          SaveVal<CxxScope*> ns(curNs, in ? in : curNs);
          dc.ty = suffix(types.tvoid, &dc.params, false, false, false, &dc);
        }
        curClass = savedCls;
        Spec csp;
        csp.inl = ctorInl;
        csp.isConstexpr = ctorCexpr;
        csp.isExplicit = ctorExpl;
        CxxFunc* cf = cxxDeclareFunc(dc, csp, cls->scope, cls, MK_CTOR, 0);
        cf->loc = dc.loc;
        if (accept(T_ASSIGN)) {
          if (acceptKey(K_default)) {
            expect(T_SEMI);
            cxxEmitDefaultedFn(cls, cf);
            return;
          }
          if (acceptKey(K_delete)) {
            expect(T_SEMI);
            cf->isDeleted = true;
            return;
          }
        }
        bool alreadyUsed = cf->fn && cf->fn->pub && ext(cf->fn->name)->used;
        if (inOutOfLineReplay && !cf->defined && !alreadyUsed) {
          cf->outer = replayOuter;
          if (k() == T_COLON)
            cf->initListTok = at;
          else
            cf->bodyTok = at;
          if (cf->fn && cf->fn->pub)
            cf->fn->weak = true;
          cxxSkipDeclOrBody();
          return;
        }
        cxxDefineFunc(cf, k() == T_COLON);
        return;
      }
    }
    at = ctorSave;
  }
  Spec sp = leadAttr;
  Vec<LateAccess> late;
  {
    SaveVal<Vec<LateAccess>*> sl(lateAccess, cxx && !out ? &late : nullptr);
    specifiers(sp);
  }
  if (inExternCDecl && !out && !sp.store)
    sp.store = K_extern;
  if (accept(T_SEMI))
    return;
  // C++17 structured bindings: [const] auto [&|&&] [a, b, ...] = expr;
  if (cxx && out && sp.isAuto) {
    u32 sbSave = at;
    bool sbRef = false, sbRval = false;
    if (accept(T_ANDAND)) {
      sbRef = true;
      sbRval = true;
    } else if (accept(T_AMP)) {
      sbRef = true;
    }
    if (accept(T_LBRACK)) {
      Loc sbl = loc();
      Vec<Sym> bnames;
      do {
        bnames.push(ident("structured binding name"));
      } while (accept(T_COMMA));
      expect(T_RBRACK);
      Expr* ie = nullptr;
      if (accept(T_ASSIGN))
        ie = assignment();
      else if (accept(T_LPAREN)) {
        ie = assignment();
        expect(T_RPAREN);
      } else if (accept(T_LBRACE)) {
        ie = assignment();
        expect(T_RBRACE);
      } else {
        cError(loc(), "structured binding requires an initializer");
      }
      expect(T_SEMI);
      cxxStructuredBinding(bnames, ie, sbRef, sp.cnst, sbl, *out);
      (void)sbRval;
      return;
    }
    at = sbSave;
  }
  for (bool first = true;; first = false) {
    Declor d;
    Spec dsp = sp;
    d.attrs = &dsp;
    d.oldStyle = first && !out && !cxx && !c23;
    declarator(sp.ty, sp.cnst, d, sp.isRef, sp.isRvalRef);
    if (first && late.n)
      cxxCheckLate(late, d.qualScope ? d.qualScope->cls : nullptr);
    if (!d.name)
      cError(d.loc, "expected a name, found '%s'", S(peek().s));
    if (d.params.n && !d.params[0].ty) {
      if (!isFnType(d.ty) || sp.store == K_typedef)
        cError(d.params[0].loc, "expected a type, found '%s'", S(d.params[0].name));
      oldStyleParams(d);
    }
    if (sp.store == K_typedef) {
      d.asType();
      Spec tsp = dsp;
      attributes(&tsp);
      d.ty = typedefType(d.ty, tsp, d.loc);
      if (out && vlaTypes.n && variablyModified(d.ty)) {
        vmScope();
        materializeVla(d.ty, *out, d.loc);
      }
      if (cxx && d.ty->plain() == sp.ty->plain() && d.ty->plain()->kind == Type::Struct) {
        CStruct* cs = (CStruct*)d.ty->plain()->sd;
        if (std::string_view(S(cs->name)) == "anonymous") {
          cs->name = d.name;
          if (cs->scope)
            cs->scope->name = d.name;
        }
      }
      Ent* td = nullptr;
      if (cxx && !out && curNs != globalNs) {
        td = A.make<Ent>();
        td->k = Ent::Typedef;
        td->ty = d.ty;
        td->depth = depth;
        td->loc = d.loc;
      } else {
        td = bind(d.name, Ent::Typedef, d.ty, d.loc);
      }
      td->cnst = d.cnst;
      td->isRef = d.isRef;
      td->isRvalRef = d.isRvalRef;
      if (d.ty == sp.ty || ((d.ty->kind == Type::Ptr || d.ty->kind == Type::Array) && sp.ty && d.ty->elem->plain() == sp.ty->plain()))
        td->rank = sp.rank;
      if (tsp.mode)
        td->rank = modeRank(tsp);
      cxxRecordScope(d.name, td, false);
    } else if (isFnType(d.ty) && !d.toFn) {
      if (sp.tls)
        cError(d.loc, "'_Thread_local' cannot be applied to a function");
      Spec lsp = dsp;
      if (cxx) {
        Sym asmLink = 0;
        while (key() == K___attribute__ || key() == K___asm__ || (k() == T_LBRACK && k(1) == T_LBRACK))
          if (key() == K___asm__)
            asmLink = asmName(d.name);
          else
            attributes(&lsp);
        CxxScope* fsc = d.qualScope ? d.qualScope : curNs;
        CStruct* owner = (d.qualScope && d.qualScope->isClass) ? d.qualScope->cls : nullptr;
        u8 mk = owner ? MK_METHOD : MK_NONE;
        CxxFunc* cf = cxxDeclareFunc(d, lsp, fsc, owner, mk, 0);
        if (sp.isAuto && !d.hasTrailingRet)
          cf->autoRet = true;
        if (asmLink && cf->fn) {
          cf->mangled = asmLink;
          cf->fn->name = asmLink;
        }
        if (out && !owner)
          cxxBindBlockFn(cf, d.loc);
        if (first && !out && k() == T_ASSIGN && key(1) == K_delete) {
          cf->isDeleted = true;
          at += 2;
          expect(T_SEMI);
          return;
        }
        if (first && !out && k() == T_ASSIGN && key(1) == K_default && cf->owner) {
          at += 2;
          expect(T_SEMI);
          cxxEmitDefaultedFn(cf->owner, cf);
          return;
        }
        if (first && !out && k() == T_LBRACE) {
          bool alreadyUsed = cf->fn && cf->fn->pub && ext(cf->fn->name)->used;
          if (inOutOfLineReplay && cf->owner && cf->owner->tmpl && !cf->isVirtual && !cf->defined && !alreadyUsed) {
            cf->outer = replayOuter;
            cf->bodyTok = at;
            if (cf->fn && cf->fn->pub)
              cf->fn->weak = true;
            skipBraces();
            return;
          }
          // glibc's two of memchr and others for one symbol
          if (lsp.gnuInline && cf->fn && (cf->fn->checked || (cf->fn->pub && ext(cf->fn->name)->defined)))
            return skipBraces();
          cxxDefineFunc(cf, false);
          return;
        }
      } else {
        if (first && !out)
          attributes(&lsp);
        if (first && !out && k() == T_LBRACE) {
          if (inlineSkipped(d.name) && lsp.inl && lsp.gnuInline) {
            declareFunc(d, lsp);
            skipBraces();
          } else {
            define(d, lsp);
          }
          return;
        }
        declareFunc(d, lsp);
      }
    } else {
      if (sp.isConstexpr)
        d.cnst = true;
      variable(d, dsp, out);
    }
    if (!accept(T_COMMA))
      break;
  }
  expect(T_SEMI);
}

// f(&name) at the end of its scope
void CParser::cleanup(Sym name, Sym f, const Loc& l, Vec<Stmt*>& out) {
  Ent* g = get(names, f);
  if (!g || g->k != Ent::Func_)
    cError(l, "'%s' is not a function", S(f));
  Expr *fe = use(g, f, l), *v = use(get(names, name), name, l), *c = mk(EK::Call, fe->ty->elem, l);
  if (fe->ty->params.n != 1 || variadic(fe->ty) || noproto(fe->ty))
    cError(l, "'%s' has to take one pointer", S(f));
  taken(v);
  Vec<Expr*> one;
  one.push(convert(addrOf(v, types.ptr(v->ty)), fe->ty->params[0], "argument"));
  c->fn = fe->fn;
  c->args = A.slice(one);
  Stmt* def = mkS(SK::Defer, l);
  def->then_ = effect(c);
  out.push(def);
}

void CParser::variable(Declor& d, const Spec& sp, Vec<Stmt*>* out) {
  bool named = key() == K___asm__;
  Sym link = asmName(d.name, sp.store == K_register);
  CxxScope* around = nullptr;  // C++: the namespace of a variable that a function declares extern
  if (d.instLink) {
    link = d.instLink;
  } else if (cxx && (!out || sp.store == K_extern)) {
    CxxScope* vsc = d.qualScope ? d.qualScope : curNs;
    if (out) {
      while (vsc && vsc->isClass)
        vsc = vsc->parent;
      around = vsc;
    }
    if (!named)
      link = mangleGlobal(d.name, vsc, d.ty);
  }
  Spec lsp = sp;
  attributes(&lsp);
  d.ty = vecOn(d.ty);
  checkFloat128(d.ty, d.loc);
  Expr* autoInit = nullptr;
  if (!cxx && sp.isAuto) {
    if (d.ty != sp.ty || !accept(T_ASSIGN))
      cError(d.loc, "'%s' of an inferred type has to be a name with an initializer", S(d.name));
    autoInit = rv(assignment());
    d.ty = autoInit->ty->plain();
    lsp.rank = autoInit->cRank;
    lsp.ty = d.ty;
  }
  // an object of constant value, so that one in memory serves all calls
  if (!cxx && sp.isConstexpr && !lsp.store)
    lsp.store = K_static;
  CtadGuard ctadGuard{*this, ctadInit, ctadLams.n};
  ctadInit = cxx && sp.ctadTmpl;
  if (cxx && sp.ctadTmpl && d.ty->kind == Type::Void) {
    d.ty = cxxCtadOf(sp.ctadTmpl, d.loc)->ty;
    lsp.isAuto = false;
  }
  if (d.ty->kind == Type::Void && !d.toFn && !(cxx && sp.isAuto))
    cError(d.loc, "'%s' is void", S(d.name));
  if (out && lsp.store != K_extern) {
    if (lsp.weak)
      cError(d.loc, "'%s' is weak but not external", S(d.name));
    const u32 from = out->n;
    localVar(d, lsp, *out, autoInit);
    if (Ent* e = cxx && lsp.isConstexpr ? get(names, d.name) : nullptr; e && e->k == Ent::Var_ && !e->var->global)
      cxxConstVar(e->var, *out, from);
    if (lsp.cleanup && lsp.store != K_static)
      cleanup(d.name, lsp.cleanup, d.loc, *out);
    if (named && lsp.store != K_static)
      get(names, d.name)->var->section = link;  // its register, for asm statements
    else if (named)
      cError(d.loc, "a symbol name for the static variable '%s' in a function is not supported", S(d.name));
    return;
  }
  if (named && sp.store == K_register)
    cError(d.loc, "global register variables are not supported");
  if (cxx && !d.isRef)
    cxxCheckAbstract(d.ty, d.loc);
  if (cxx && !out && d.ty == tdeclauto && k() == T_ASSIGN) {
    const u32 from = ++at;
    autoInit = assignment();
    cxxDeclAuto(d, autoInit, inParens(from));
    if (d.isRef) {
      autoInit = nullptr;
      at = from - 1;
    }
  }
  // a reference is a pointer
  Type* rt = cxx && d.isRef ? d.ty : nullptr;
  if (rt)
    d.ty = types.ptr(rt);
  const bool mangled = cxx && !named && link != d.name;
  // constexpr alone makes no object inline but the members of classes ([dcl.constexpr]/1)
  const bool inl = lsp.selectAny || (cxx && (sp.inlObj || (sp.inl && (d.instLink || (d.qualScope && d.qualScope->isClass)))));
  bool stat = lsp.store == K_static || (mangled && isInAnonNs(around)) ||
              (cxx && !out &&
               (isInAnonNs(d.qualScope ? d.qualScope : curNs) ||
                ((d.cnst || sp.isConstexpr) && !rt && sp.store != K_extern && !inl && !d.instLink &&
                 !(d.qualScope && d.qualScope->isClass))));
  bool init = autoInit || k() == T_ASSIGN;
  if (cxx && !out && !rt && sp.isAuto && d.ty->kind == Type::Void && (init || k() == T_LPAREN || k() == T_LBRACE)) {
    const u16 open = toks[at++].k;
    autoInit = rv(assignment());
    if (open != T_ASSIGN)
      expect(open == T_LPAREN ? T_RPAREN : T_RBRACE);
    init = true;
    d.ty = cxxAutoType(d.ty, autoInit->ty->unqual(), d.loc);
  }
  CxxScope* vsc = cxx && !out ? (d.qualScope ? d.qualScope : curNs) : nullptr;
  Ent* old = d.instLink ? nullptr : (cxx && !out && vsc) ? vsc->findEnt(d.name)
                                                         : get(names, d.name);
  // that namespace's, not one further out ([basic.link])
  if (around && around != globalNs) {
    if (Ent* own = around->findEnt(d.name))
      old = own;
    else if (old && old->depth <= 1 && !(old->k == Ent::Var_ && old->var->name == link))
      old = nullptr;
  }
  Extern* x = nullptr;
  Var* v = nullptr;
  if (old && old->k == Ent::Var_ && old->var->global && (old->depth == depth || out || (cxx && vsc))) {
    v = old->var;
    if (cxx && sp.store != K_static && v->pub)
      stat = false;
    else
      stat |= !v->pub;
    if (named && link != v->name) {
      Extern* o = v->pub ? ext(v->name) : nullptr;
      if (!o || o->used || o->defined || o->tentative)
        cError(d.loc, "'%s' is named '%s' too late", S(d.name), S(link));
      v = nullptr;
    }
  }
  // static ones are completed at the end of their file too
  x = stat ? (v ? old->stat : nullptr) : ext(link);
  if (stat && !x && mangled)  // of an unnamed namespace, declared before by a function in it
    if (Ent* e = globalNs->findEnt(link); e && e->k == Ent::Var_)
      x = e->stat;
  if (!v && x)
    v = x->var;
  if (!v) {
    v = global(link, d.ty, d.loc);
    v->pub = !stat;
    v->weak = !stat && inl;
    v->tls = lsp.tls;
    v->mut = !(d.cnst || rt) || d.ty->anyVol();
    v->manifest = !cxx && sp.isConstexpr;
  } else if (v->tls != lsp.tls) {
    cError(d.loc, "conflicting '_Thread_local' declaration of '%s'", S(d.name));
  } else if (!stat && inl) {
    v->weak = true;
  }
  // (the wrapper of a constinit one is for the other objects where they do not know that it needs none)
  if (lsp.isTlsClass && (!lsp.isConstinit || (object && (T.pe || T.macho) && (sp.store != K_extern || init))))
    cxxTlsVar(v);
  if (!x) {
    x = A.make<Extern>();
    x->name = link;
    statObjs.push(x);
  }
  if (x->fn)
    cError(d.loc, "'%s' is a function elsewhere", S(link));
  x->var = v;
  if (v->ty->kind == Type::Array && !v->ty->len && d.ty->kind == Type::Array)
    v->ty = d.ty;
  bool here = !cxx && old && old->var == v;  // declared in this file, whose struct types are not another file's
  if ((!(d.ty->kind == Type::Array && !d.ty->len) && d.ty->size() != v->ty->size()) || (here && !compatible(d.ty, v->ty)))
    cError(d.loc, "'%s' is declared with another type", S(d.name));
  // the type as declared here, with the length known from before
  Ent* e = nullptr;
  if (d.instLink || (cxx && !out && vsc && (vsc->isClass || vsc != globalNs))) {
    if (old) {
      e = old;
    } else {
      e = A.make<Ent>();
      e->k = Ent::Var_;
      e->ty = d.ty->kind == Type::Array && !d.ty->len ? v->ty : d.ty;
      e->depth = depth;
      e->loc = d.loc;
      e->var = v;
      e->cnst = d.cnst;
      if (d.instLink)
        d.instEnt = e;
      else
        vsc->setEnt(d.name, e, vsc->isClass ? 0 : declares());
    }
  } else {
    e = bind(d.name, Ent::Var_, d.ty->kind == Type::Array && !d.ty->len ? v->ty : d.ty, d.loc);
    e->var = v;
    e->cnst = d.cnst;
    if (cxx && !out)
      cxxRecordScope(d.name, e, false);
  }
  if (d.ty == sp.ty || ((d.ty->kind == Type::Ptr || d.ty->kind == Type::Array) && sp.ty && d.ty->elem->plain() == sp.ty->plain()))
    e->rank = sp.rank;
  if (stat)
    e->stat = x;
  if (stat && around && !old)
    globalNs->setEnt(link, e, 0);
  if (lsp.align > v->align)
    v->align = lsp.align;
  if (lsp.section)
    v->section = lsp.section;
  if (lsp.weak || (old && old->k == Ent::Var_ && old->hooks & Ent::HOOK_WEAK)) {
    if (stat)
      cError(d.loc, "'%s' is weak but not external", S(d.name));
    e->hooks |= Ent::HOOK_WEAK;
    if (!x->before) {
      v->weak = v->replaceable = true;
      v->value = nullptr;
    } else if (init) {  // that one is used
      Var* unused = A.make<Var>();
      *unused = *v;
      v = unused;
      x = A.make<Extern>();
    }
  }
  if (sp.store != K_extern || init)
    x->tentative = true;
  v->keep |= lsp.selectAny;
  struct ExitGuard {
    CParser& p;
    Var* v;
    Extern* x;
    Loc l;
    u32 from, vars;
    bool cnst, cexpr;
    u16 prio;
    ~ExitGuard() {
      if (v) {
        if (cexpr)
          p.cxxConstGlobal(v, x, from, vars);
        p.cxxInitFn(v, from, vars, cnst, l);
        p.cxxAtExit(v, l, p.globalInits(x));
        p.cxxInitOnce(v, from, l);
        p.cxxInitLate(v, from);
        p.cxxTlsInit(v, from, vars, x->elsewhere, l);
        if (prio != Func::LAST_PRIORITY && p.cxxGlobalInits.n > from) {
          Func* f = p.cxxTakeInits(from, vars, l);
          f->ctorPrio = prio;
          p.addHooks(f, 1, l);
        }
      }
    }
  } eg{*this, cxx && !out && (sp.store != K_extern || init) ? v : nullptr, x, d.loc, cxxGlobalInits.n, cxxGlobalInitVars.n, d.cnst && !d.ty->anyVol(), sp.isConstexpr, lsp.initPrio};
  struct QualInitGuard {
    CParser& p;
    CxxScope* sns;
    CStruct* scls;
    ~QualInitGuard() {
      p.curNs = sns;
      p.curClass = scls;
    }
  } qig{*this, curNs, curClass};
  if (cxx && !out && d.qualScope) {
    if (d.qualScope->isClass && d.qualScope->cls) {
      curClass = d.qualScope->cls;
      CxxScope* ns = d.qualScope->parent;
      while (ns && ns->isClass)
        ns = ns->parent;
      if (ns)
        curNs = ns;
    } else {
      curNs = d.qualScope;
    }
  }
  if (rt) {
    e->ty = rt;
    e->isRef = true;
    e->isRvalRef = d.isRvalRef;
    if (k() == T_ASSIGN || k() == T_LPAREN || k() == T_LBRACE) {
      if (x->defined)
        cError(d.loc, "redefinition of '%s'", S(d.name));
      Vec<Stmt*> pre;
      Expr* p = cxxStaticRef(d, e->ty, nullptr, sp.isAuto, pre);
      v->ty = types.ptr(e->ty);
      x->init = pre.n ? nullptr : tryConstant(p);
      x->defined = x->init;
      v->mut = !x->init;
      if (!x->init)
        cxxDynInit(v, p, pre, globalInits(x));
    } else if (sp.store != K_extern) {
      cError(d.loc, "reference '%s' must be initialized", S(d.name));
    }
    return;
  }
  // [depr.static.constexpr]: the member is defined in its class
  if (cxx && !out && old && sp.isConstexpr && d.qualScope && d.qualScope->isClass && !init && k() == T_SEMI)
    return;
  // T x{a, ..} or T x = {a, ..} of an aggregate
  auto aggregate = [&](CStruct* cs, u32 i) {
    return !autoInit && !cs->hasUserCtor && !cs->hasVptr && !cs->base && k(i) == T_LBRACE && (k(i + 1) != T_RBRACE || cxxKeeps(cs->ty));
  };
  if (cxx && !out && sp.store != K_extern && !init && d.ty->plain()->kind == Type::Struct) {
    needComplete(d.ty, d.loc);
    CStruct* cs = (CStruct*)d.ty->plain()->sd;
    bool hasArgs = k() == T_LPAREN || k() == T_LBRACE;
    Expr* c = hasArgs || x->defined ? nullptr : cxxDefaultConst(d.ty, d.loc);
    if (!c && !hasArgs && sp.isConstexpr && !cxxNeedsMemberCtor(d.ty))
      c = zero(d.ty, d.loc);
    if (c) {
      x->init = c;
      x->defined = true;
      v->mut = !d.cnst || d.ty->anyVol();
      if (!v->mut)
        v->value = c;
      return;
    }
    if (!aggregate(cs, 0) && (hasArgs || cxxHasInit(cs))) {
      Vec<Expr*> cargs;
      bool fromBraced = false;
      if (accept(T_LPAREN)) {
        cxxParseArgList(cargs, nullptr, nullptr, T_RPAREN);
        expect(T_RPAREN);
      } else if (accept(T_LBRACE)) {
        fromBraced = true;
        cxxParseArgList(cargs, nullptr, nullptr, T_RBRACE);
        expect(T_RBRACE);
      }
      v->mut = true;
      x->tentative = true;
      cxxConstructVar(v, cargs, d.loc, globalInits(x), fromBraced);
      return;
    }
  }
  if (cxx && !out && sp.store != K_extern && init && d.ty->plain()->kind == Type::Struct) {
    needComplete(d.ty, d.loc);
    CStruct* cs = (CStruct*)d.ty->plain()->sd;
    if (!aggregate(cs, 1) && (cs->hasUserCtor || cs->defCtor || cs->hasVptr)) {
      if (!autoInit)
        at++;
      v->mut = true;
      x->tentative = true;
      if (!autoInit && k() == T_LBRACE) {
        at++;
        Vec<Expr*> cargs;
        cxxParseArgList(cargs, nullptr, nullptr, T_RBRACE);
        expect(T_RBRACE);
        cxxConstructVar(v, cargs, d.loc, globalInits(x), true);
      } else {
        Expr* ie = autoInit ? autoInit : assignment();
        Vec<Expr*> cargs;
        cargs.push(ie);
        cxxConstructVar(v, cargs, d.loc, globalInits(x), false, true);
      }
      return;
    }
  }
  if (cxx && !out && sp.store != K_extern && !init && d.ty->kind == Type::Array && k() != T_LBRACE && cxxNeedsMemberCtor(d.ty)) {
    needComplete(d.ty, d.loc);
    v->mut = true;
    x->tentative = true;
    cxxConstructMember(d.ty, nameOf(v, d.loc), globalInits(x), d.loc);
    return;
  }
  if (init || (cxx && (k() == T_LPAREN || k() == T_LBRACE))) {
    bool parenInit = !init && accept(T_LPAREN);
    bool braceInit = !init && !parenInit && k() == T_LBRACE;
    if (!parenInit && !braceInit && !autoInit)
      at++;
    if (x->defined && !lsp.selectAny)
      cError(d.loc, "redefinition of '%s'", S(d.name));
    Type* t = d.ty;
    Vec<Stmt*> pre;
    bool dynInit = false;
    auto set = [&](Expr* raw) {
      v->ty = e->ty = t;
      if (cxx && (!v->tls || v->tlsGet) && (pre.n || cxxOmits(raw) || !(x->init = tryConstant(raw)))) {
        dynInit = true;
        cxxDynInit(v, raw, pre, globalInits(x));
      } else if (!x->init) {
        x->init = constant(raw);
      }
    };
    flexInit = !autoInit;
    if (braceInit) {
      set(cxxStaticInit(t, d.loc, pre));
    } else {
      set(autoInit ? autoInit : cxx ? cxxStaticInit(t, d.loc, pre)
                                    : initializer(t, d.loc));
      if (parenInit)
        expect(T_RPAREN);
    }
    x->defined = !dynInit;
    v->ty = e->ty = t;
    v->mut = !d.cnst || t->anyVol() || dynInit;
    v->loc = d.loc;
    if ((d.cnst || sp.isConstexpr) && !t->anyVol() && x->init &&
        (x->init->k == EK::Int || x->init->k == EK::Float || x->init->k == EK::Str ||
         x->init->k == EK::ArrayLit || x->init->k == EK::StructLit || (cxx && sp.isConstexpr && !v->pub)) &&
        !v->replaceable)
      v->value = x->init;
  }
}

void CParser::localVar(Declor& d, const Spec& sp, Vec<Stmt*>& out, Expr* autoInit) {
  if (isVla(d.ty)) {
    if (sp.store == K_static)
      cError(d.loc, "variable-length array cannot be static");
    if (sp.tls)
      cError(d.loc, "variable-length array cannot be '_Thread_local'");
    if (k() == T_ASSIGN)
      cError(d.loc, "variable-length array cannot have an initializer");
    if (!T.stackOps && !noVla.line)
      noVla = d.loc;
    vmScope();
    materializeVla(d.ty, out, d.loc);
    Var* spVar = newVar(strtab.internf("__vla_sp_%u", statics++), types.ptr(types.tvoid), d.loc);
    Expr* saveCall = mk(EK::Call, types.ptr(types.tvoid), d.loc);
    saveCall->builtin = BI_STACK_SAVE;
    out.push(let(spVar, saveCall, d.loc));
    Expr* restCall = mk(EK::Call, types.tvoid, d.loc);
    restCall->builtin = BI_STACK_RESTORE;
    Vec<Expr*> rargs;
    rargs.push(nameOf(spVar, d.loc));
    restCall->args = A.slice(rargs);
    Stmt* def = mkS(SK::Defer, d.loc);
    def->then_ = exprStmt(restCall);
    out.push(def);
    Var* v = newVar(d.name, types.ptr(types.tu8), d.loc);
    Expr* allocCall = mk(EK::Call, types.ptr(types.tu8), d.loc);
    allocCall->builtin = BI_ALLOCA;
    Vec<Expr*> aargs;
    aargs.push(vlaSize(d.ty, d.loc));
    allocCall->args = A.slice(aargs);
    out.push(let(v, allocCall, d.loc));
    Ent* e = bind(d.name, Ent::Var_, d.ty, d.loc);
    e->var = v;
    return;
  }
  if (vlaTypes.n && variablyModified(d.ty))
    vmScope();
  materializeVla(d.ty, out, d.loc);
  if (cxx && sp.isAuto && !autoInit) {
    // C++11 auto variable type deduction
    Expr* ie = nullptr;
    const u32 from = at + 1;
    if (accept(T_ASSIGN)) {
      if (k() == T_LBRACE) {
        // an initializer_list, its elements in this scope
        at++;
        Vec<Expr*> args;
        cxxParseArgList(args, nullptr, nullptr, T_RBRACE);
        expect(T_RBRACE);
        if (sp.store == K_static)
          cError(d.loc, "'static auto' of an initializer list is not supported yet");
        ie = cxxListExpr(cxxListClass(args, d.loc), args, d.loc, &out);
      } else {
        ie = assignment();
      }
    } else if (accept(T_LPAREN)) {
      ie = assignment();
      expect(T_RPAREN);
    } else if (accept(T_LBRACE)) {
      ie = assignment();
      expect(T_RBRACE);
    } else {
      cError(d.loc, "'auto' variable '%s' requires an initializer", S(d.name));
    }
    const bool declAuto = d.ty == tdeclauto;
    if (declAuto) {
      cxxDeclAuto(d, ie, inParens(from));
    } else if (d.isRef) {
      if (d.isRvalRef && (isLval(ie) || isFnLval(ie)))
        d.isRvalRef = false;
      if (d.ty->kind == Type::Void)
        d.cnst |= ie->cConst;
    } else if (ie->ty->kind == Type::Array) {
      ie = rv(ie);
    }
    if (!declAuto)
      d.ty = cxxAutoType(d.ty, d.isRef && isFnLval(ie) ? fnTypeOf(ie->ty) : ie->ty->unqual(), d.loc);
    if (!d.isRef)
      needComplete(d.ty, d.loc);
    if (d.isRef && sp.store != K_static) {
      Expr* rptr = cxxBindRef(ie, d.ty, d.cnst, out, d.loc, d.isRvalRef, true);
      Var* v = newVar(d.name, full(d.ty, d.cnst, true, d.isRvalRef), d.loc);
      v->mut = false;
      v->align = sp.align;
      Ent* e = bind(d.name, Ent::Var_, d.ty, d.loc);
      e->var = v;
      e->isRef = true;
      e->isRvalRef = d.isRvalRef;
      e->cnst = d.cnst;
      out.push(let(v, rptr, d.loc));
      return;
    }
    if (sp.store == K_static) {
      localVar(d, sp, out, ie);
      return;
    }
    Var* v = newVar(d.name, d.ty, d.loc);
    v->mut = !d.cnst;
    v->align = sp.align;
    Ent* e = bind(d.name, Ent::Var_, d.ty, d.loc);
    e->var = v;
    e->cnst = d.cnst;
    if (d.ty->plain()->kind == Type::Struct) {
      CStruct* cs = (CStruct*)d.ty->plain()->sd;
      v->mem = true;
      if (!cs->copyCtor && !cs->moveCtor && !cxxMadeIn(ie)) {
        out.push(let(v, rv(ie), d.loc));
      } else {
        out.push(let(v, nullptr, d.loc));
        Vec<Expr*> args;
        args.push(ie);
        cxxConstructVar(v, args, d.loc, out);
      }
      cxxDeferDestroy(v, d.loc, out);
      return;
    }
    Expr* iv = rv(ie);
    if (d.cnst || sp.isConstexpr) {
      Expr* fi = foldConst(iv);
      if (fi->k == EK::Int || fi->k == EK::Float)
        v->value = fi;
    }
    out.push(let(v, iv, d.loc));
    return;
  }
  if (sp.store == K_static || (cxx && sp.tls)) {
    bool weakLocal = cxx && fn && fn->pub && (fn->weak || fn->inlineHint);
    Sym vSym = 0, gSym = 0;
    if (weakLocal) {
      std::string_view fnm = S(fn->name);
      if (fnm.size() >= 2 && fnm[0] == '_' && fnm[1] == 'Z')
        fnm = fnm.substr(2);
      std::string_view vnm = S(d.name);
      auto makeLocalSym = [&](const char* pfx, u32 disc) {
        StrBuf b;
        b.put(pfx).put(fnm).put('E').putU64(vnm.size()).put(vnm);
        if (disc)
          b.put('_').putU64(disc - 1);
        return b.intern();
      };
      u32 disc = 0;
      for (;;) {
        vSym = makeLocalSym("_ZZ", disc);
        bool exists = false;
        for (Stmt* gl : m.globals)
          if (gl->var && gl->var->name == vSym) {
            exists = true;
            break;
          }
        if (!exists)
          break;
        disc++;
      }
      gSym = makeLocalSym("_ZGVZ", disc);
    } else {
      vSym = strtab.internf("%s.%u", S(d.name), statics++);
      gSym = strtab.internf("__guard.%u", statics++);
    }
    Var* v = global(vSym, d.isRef ? types.ptr(full(d.ty, d.cnst)) : d.ty, d.loc);
    v->pub = weakLocal;
    v->weak = weakLocal;
    v->tls = sp.tls;
    v->mut = !d.cnst || d.ty->anyVol();
    Ent* e = bind(d.name, Ent::Var_, d.ty, d.loc);
    e->var = v;
    e->cnst = d.cnst;
    if (d.ty == sp.ty || ((d.ty->kind == Type::Ptr || d.ty->kind == Type::Array) && sp.ty && d.ty->elem->plain() == sp.ty->plain()))
      e->rank = sp.rank;
    // gs when control first passes here, the object v destroyed at exit
    const bool locked = cxx && !v->tls && m.statics != Module::NoLock;
    auto guard = [&]() {
      // of one size wherever a weak one is defined, 64 bits by the Itanium C++ ABI and 32 by Arm's
      Type* wide = T.name == std::string_view("arm") ? types.tu32 : types.tu64;
      Var* g = global(gSym, locked || (weakLocal && !v->tls) ? wide : types.tbool, d.loc);
      g->pub = g->weak = weakLocal;
      g->tls = v->tls;
      addGlobal(g, nullptr);
      return g;
    };
    auto once = [&](Var* g, Vec<Stmt*>& gs) {
      if (cxx && sp.isConstexpr && cxxConstVar(v, gs, 0))
        return;
      cxxAtExit(v, d.loc, gs, locked);
      if (locked)
        return cxxLocked(g, gs, d.loc, out);
      // its first byte says that it is done
      Type* pb = types.ptr(types.tbool);
      auto done = [&] { return g->ty == types.tbool ? nameOf(g, d.loc) : deref(retype(addrOf(nameOf(g, d.loc), types.ptr(g->ty)), pb), d.loc); };
      gs.push(store(done(), num(1, types.tbool, d.loc)));
      Stmt* gb = mkS(SK::Block, d.loc);
      gb->body = A.slice(gs);
      Stmt* ifs = mkS(SK::If, d.loc);
      ifs->e = unary(T_BANG, done(), d.loc);
      ifs->then_ = gb;
      out.push(ifs);
    };
    if (d.isRef) {
      Vec<Stmt*> gs;
      Expr* p = cxxStaticRef(d, d.ty, autoInit, false, gs);
      e->ty = d.ty;
      e->isRef = true;
      e->isRvalRef = d.isRvalRef;
      e->cnst = d.cnst;
      v->mut = gs.n || !isStaticConstExpr(p);
      addGlobal(v, v->mut ? nullptr : constant(p));
      if (v->mut) {
        gs.push(store(nameOf(v, d.loc), p));
        once(guard(), gs);
      }
      return;
    }
    if (cxx && d.ty->plain()->kind == Type::Struct) {
      needComplete(d.ty, d.loc);
      CStruct* cs = (CStruct*)d.ty->plain()->sd;
      bool hasInit = autoInit || k() == T_ASSIGN || k() == T_LPAREN || k() == T_LBRACE;
      if (Expr* c = hasInit ? nullptr : cxxDefaultConst(d.ty, d.loc)) {
        v->align = sp.align;
        addGlobal(v, c);
        return;
      }
      if (cs->hasUserCtor || (!hasInit && (cs->defCtor || cs->hasVptr))) {
        v->mut = true;
        v->align = sp.align;
        addGlobal(v, nullptr);
        Vec<Stmt*> gs;
        Var* g = guard();
        Vec<Expr*> args;
        bool fromBraced = false, copy = false;
        if (autoInit) {
          args.push(autoInit);
        } else if (accept(T_LPAREN)) {
          cxxParseArgList(args, nullptr, nullptr, T_RPAREN);
          expect(T_RPAREN);
        } else if (accept(T_LBRACE)) {
          fromBraced = true;
          cxxParseArgList(args, nullptr, nullptr, T_RBRACE);
          expect(T_RBRACE);
        } else if (accept(T_ASSIGN)) {
          if (accept(T_LBRACE)) {
            fromBraced = true;
            cxxParseArgList(args, nullptr, nullptr, T_RBRACE);
            expect(T_RBRACE);
          } else {
            args.push(assignment());
            copy = true;
          }
        }
        cxxConstructVar(v, args, d.loc, gs, fromBraced, copy);
        once(g, gs);
        return;
      }
    }
    if (cxx && d.ty->kind == Type::Array && k() != T_ASSIGN && k() != T_LBRACE && cxxNeedsMemberCtor(d.ty)) {
      needComplete(d.ty, d.loc);
      v->mut = true;
      addGlobal(v, nullptr);
      Vec<Stmt*> gs;
      Var* g = guard();
      cxxConstructMember(d.ty, nameOf(v, d.loc), gs, d.loc);
      once(g, gs);
      return;
    }
    Expr* init = nullptr;
    bool dynInit = false;
    Vec<Stmt*> initPre;
    if (autoInit || accept(T_ASSIGN) || (cxx && k() == T_LBRACE)) {
      flexInit = !autoInit;
      Expr* raw = autoInit ? autoInit : cxx ? cxxStaticInit(d.ty, d.loc, initPre)
                                            : initializer(d.ty, d.loc);
      v->ty = e->ty = d.ty;
      v->mut = !d.cnst || d.ty->anyVol();
      if (cxx && (initPre.n || cxxOmits(raw) || !isStaticConstExpr(raw))) {
        dynInit = true;
        v->mut = true;
        init = raw;
      } else {
        init = constant(raw);
        v->manifest = !cxx && sp.isConstexpr;
        if ((d.cnst || sp.isConstexpr) && !d.ty->anyVol() && (init->k == EK::Int || v->manifest))
          v->value = init;
      }
    }
    needComplete(v->ty, d.loc);
    v->align = sp.align;
    if (dynInit || (cxx && cxxNeedsMemberDtor(v->ty->plain()))) {
      addGlobal(v, dynInit ? nullptr : init);
      Vec<Stmt*> gs;
      Var* g = guard();
      if (!dynInit) {
        once(g, gs);
        return;
      }
      cxxDynInit(v, init, initPre, gs);
      once(g, gs);
    } else {
      addGlobal(v, init);
    }
    return;
  }
  if (sp.tls)
    cError(d.loc, "block-scope '_Thread_local' variable must be 'static' or 'extern'");
  if (cxx && d.isRef) {
    if (k() != T_ASSIGN && k() != T_LPAREN && k() != T_LBRACE)
      cError(d.loc, "reference '%s' must be initialized", S(d.name));
    Expr* ie = cxxRefInit(d.ty);
    Expr* rptr = cxxBindRef(ie, d.ty, d.cnst, out, d.loc, d.isRvalRef, true);
    Var* v = newVar(d.name, full(d.ty, d.cnst, true, d.isRvalRef), d.loc);
    v->mut = false;
    v->align = sp.align;
    Ent* e = bind(d.name, Ent::Var_, d.ty, d.loc);
    e->var = v;
    e->isRef = true;
    e->isRvalRef = d.isRvalRef;
    e->cnst = d.cnst;
    out.push(let(v, rptr, d.loc));
    return;
  }
  if (cxx && !d.isRef)
    cxxCheckAbstract(d.ty, d.loc);
  Var* v = newVar(d.name, d.ty, d.loc);
  v->mut = !d.cnst;
  v->align = sp.align;
  Ent* e = bind(d.name, Ent::Var_, d.ty, d.loc);
  e->var = v;
  e->cnst = d.cnst;
  if (d.ty == sp.ty || ((d.ty->kind == Type::Ptr || d.ty->kind == Type::Array) && sp.ty && d.ty->elem->plain() == sp.ty->plain()))
    e->rank = sp.rank;
  if (cxx && d.ty->plain()->kind == Type::Struct) {
    needComplete(d.ty, d.loc);
    CStruct* cs = (CStruct*)d.ty->plain()->sd;
    v->mem = true;
    if (accept(T_LPAREN)) {
      Vec<Expr*> args;
      cxxParseArgList(args, nullptr, nullptr, T_RPAREN);
      expect(T_RPAREN);
      out.push(let(v, nullptr, d.loc));
      cxxConstructVar(v, args, d.loc, out);
    } else if (k() == T_LBRACE) {
      if (!cs->hasUserCtor) {
        Expr* init = cxxNamedInit(d.ty, d.loc, out);
        letInit(v, init, d.loc, out);
      } else {
        at++;
        Vec<Expr*> args;
        cxxParseArgList(args, nullptr, nullptr, T_RBRACE);
        expect(T_RBRACE);
        out.push(let(v, nullptr, d.loc));
        cxxConstructVar(v, args, d.loc, out, true);
      }
    } else if (accept(T_ASSIGN)) {
      if (k() == T_LBRACE) {
        if (cs->hasUserCtor) {
          at++;
          Vec<Expr*> args;
          cxxParseArgList(args, nullptr, nullptr, T_RBRACE);
          expect(T_RBRACE);
          out.push(let(v, nullptr, d.loc));
          cxxConstructVar(v, args, d.loc, out, true);
        } else {
          Expr* init = cxxNamedInit(d.ty, d.loc, out);
          letInit(v, init, d.loc, out);
        }
      } else {
        Expr* ie = assignment();
        if (ie->ty->plain() == cs->ty && !cs->copyCtor && !cs->moveCtor && !cxxMadeIn(ie)) {
          out.push(let(v, rv(ie), d.loc));
        } else {
          out.push(let(v, nullptr, d.loc));
          Vec<Expr*> args;
          args.push(ie);
          cxxConstructVar(v, args, d.loc, out, false, true);
        }
      }
    } else {
      out.push(let(v, nullptr, d.loc));
      if (cxxHasInit(cs)) {
        Vec<Expr*> none;
        cxxConstructVar(v, none, d.loc, out);
      }
    }
    cxxDeferDestroy(v, d.loc, out);
    return;
  }
  if (cxx && d.ty->plain()->kind == Type::Array && k() != T_ASSIGN && k() != T_LBRACE &&
      (cxxNeedsMemberCtor(d.ty->plain()) || cxxNeedsMemberDtor(d.ty->plain()))) {
    needComplete(d.ty, d.loc);
    v->mem = true;
    out.push(let(v, nullptr, d.loc));
    if (cxxNeedsMemberCtor(d.ty->plain()))
      cxxConstructMember(d.ty->plain(), nameOf(v, d.loc), out, d.loc);
    cxxDeferDestroy(v, d.loc, out);
    return;
  }
  Expr* init = nullptr;
  if (autoInit) {
    init = autoInit;
  } else if (accept(T_ASSIGN)) {
    init = cxxNamedInit(d.ty, d.loc, out);
    v->ty = e->ty = d.ty;
  } else if (cxx && accept(T_LPAREN)) {
    init = cxxScalarArgs(T_RPAREN, d.ty, d.loc);
  } else if (cxx && k() == T_LBRACE && k(1) != T_LBRACE && isScalar(d.ty)) {
    at++;
    init = cxxScalarArgs(T_RBRACE, d.ty, d.loc);
  } else if (cxx && k() == T_LBRACE) {
    init = cxxNamedInit(d.ty, d.loc, out);
    v->ty = e->ty = d.ty;
  }
  if (init && (d.cnst || sp.isConstexpr) && !d.ty->anyVol()) {
    Expr* fi = foldConst(init);
    if (fi->k == EK::Int)
      v->value = fi;
  }
  needComplete(d.ty, d.loc);
  letInit(v, init, d.loc, out);
  if (v->ty->plain()->kind == Type::Array)
    cxxDeferDestroy(v, d.loc, out);
}

// [stmt.ambig]: whether the parentheses at token i, after a type, hold a declarator
bool CParser::cxxDeclarator(u32 i) const {
  const u32 end = skipGroup(i++);
  for (u32 star = i;; i = star + 1) {
    star = memberStar(i);
    const u16 t = toks[star].k;
    if (t != T_STAR && t != T_AMP && t != T_ANDAND && t != T_LPAREN && !(toks[i - 1].k == T_STAR && (kwAt(i) == K_const || kwAt(i) == K_volatile)))
      break;
  }
  if (toks[i].k != T_IDENT || kwAt(i))
    return false;
  for (i++; i < end - 1; i = toks[i].k == T_RPAREN ? i + 1 : skipGroup(i))
    if (toks[i].k != T_RPAREN && toks[i].k != T_LPAREN && toks[i].k != T_LBRACK)
      return false;
  const u16 n = toks[end].k;
  return n == T_ASSIGN || n == T_SEMI || n == T_COMMA || n == T_LPAREN || n == T_LBRACK || n == T_LBRACE;
}

// the arguments of a scalar's direct initialization up to end: one or, by a pack, none
Expr* CParser::cxxScalarArgs(u16 end, Type* t, const Loc& l) {
  Vec<Expr*> args;
  cxxParseArgList(args, nullptr, nullptr, end);
  expect((Tok)end);
  if (args.n > 1)
    cError(l, "%u initializers of %s", args.n, tn(t));
  return args.n ? cxxDirect(args[0], t) : zero(t, l);
}

// a declaration i tokens ahead, not an expression that begins with a type
bool CParser::declAt(u32 i) {
  while (key(i) == K___extension__)
    i++;
  i = pastAttributes(i);  // a statement's too: fallthrough
  bool isDecl = (isType(i) && !(key(i) == K_NONE && k(i + 1) == T_COLON)) ||
                key(i) == K__Static_assert || key(i) == K_static_assert ||
                (cxx && (key(i) == K_using || key(i) == K_namespace));
  if (cxx && isDecl && key(i) != K_static_assert && key(i) != K__Static_assert &&
      key(i) != K_using && key(i) != K_namespace) {
    // Distinguish 'T(args)...' or 'T{args}...' temporary/functional-cast expression from declaration
    u32 after = 0;
    if (cxxLookupTypeAt(i, &after) &&
        (k(after) == T_LPAREN || k(after) == T_LBRACE ||
         k(after) == T_DOT || k(after) == C_ARROW))
      isDecl = k(after) == T_LPAREN && cxxDeclarator(at + after) && (memberStar(at + after + 1) > at + after + 1 || !cxxLookupTypeAt(after + 1));
  }
  return isDecl;
}

Stmt* CParser::block(bool scope) {
  Stmt* b = mkS(SK::Block, loc());
  expect(T_LBRACE);
  u32 mark = scope ? enter() : 0, outerLabels = localLabels.n, outerVm = vmCur;
  Vec<Stmt*> ss;
  while (acceptKey(K___label__)) {
    do {
      Sym s = ident("a label");
      localLabels.push(Pair<Sym, Sym>{s, strtab.internf("%s.%u", S(s), statics++)});
    } while (accept(T_COMMA));
    expect(T_SEMI);
  }
  while (k() != T_RBRACE) {
    if (at >= toks.n)
      cError(b->loc, "'{' without '}'");
    u32 skipAttr = 0;
    if (cxx) {
      while (k(skipAttr) == T_LBRACK && k(skipAttr + 1) == T_LBRACK) {
        u32 d = 2;
        skipAttr += 2;
        while (d && k(skipAttr) != T_EOF) {
          if (k(skipAttr) == T_LBRACK)
            d++;
          else if (k(skipAttr) == T_RBRACK)
            d--;
          skipAttr++;
        }
      }
    }
    bool isDecl = declAt(skipAttr);
    if (cxx && !isDecl && k(skipAttr) == T_IDENT && !key(skipAttr) && k(skipAttr + 1) == T_IDENT &&
        !key(skipAttr + 1) && (k(skipAttr + 2) == T_LBRACE || k(skipAttr + 2) == T_LPAREN)) {
      if (Ent* cte = cxxLookupName(peek(skipAttr).s))
        if (cte->k == Ent::ClassTmpl) {
          at += skipAttr;
          Loc dl = loc();
          at++;  // template name
          Sym vname = ident("variable name");
          bool braced = accept(T_LBRACE);
          if (!braced)
            expect(T_LPAREN);
          Vec<Expr*> cargs;
          cxxParseArgList(cargs, nullptr, nullptr, braced ? T_RBRACE : T_RPAREN);
          expect(braced ? T_RBRACE : T_RPAREN);
          expect(T_SEMI);
          Vec<CxxTmplArg> targs;
          for (Expr* a : cargs) {
            CxxTmplArg ta;
            ta.isType = true;
            ta.ty = rv(a)->ty->unqual();
            targs.push(ta);
          }
          CStruct* cs = instantiateClassTmpl(cte->ctmpl, targs, dl);
          Var* v = newVar(vname, cs->ty, dl);
          v->mut = true;
          Ent* ve = bind(vname, Ent::Var_, cs->ty, dl);
          ve->var = v;
          ss.push(let(v, nullptr, dl));
          if (braced && !cs->hasUserCtor && !cs->hasVptr && cargs.n) {
            for (u32 fi = 0; fi < cargs.n && fi < cs->members.n; fi++) {
              const Member_& mb = cs->members[fi];
              if (!mb.name && mb.isBit)
                continue;
              ss.push(store(memberField(nameOf(v, dl), mb, dl), convert(cargs[fi], mb.ty, "initializer")));
            }
          } else {
            cxxConstruct(cs, addrOf(nameOf(v, dl), types.ptr(cs->ty)), cargs, dl, ss, false, braced);
          }
          cxxDeferDestroy(v, dl, ss);
          continue;
        }
    }
    if (isDecl)
      declaration(&ss);
    else
      statement(ss);
  }
  b->end = loc();
  at++;
  localLabels.resize(outerLabels);
  vmCur = outerVm;
  if (scope)
    leave(mark);
  b->body = A.slice(ss);
  return b;
}

void CParser::statement(Vec<Stmt*>& out) {
  Depth _d(*this, loc());
  Loc l = loc();
  attributes();
  if (k() == T_LBRACE) {
    out.push(block());
    return;
  }
  if (accept(T_SEMI))
    return;
  if (k() == T_IDENT && !key() && k(1) == T_COLON) {
    LabelRef& r = labelRef(peek().s, l);
    if (r.defined)
      cError(l, "the label '%s' is already defined", S(r.name));
    r.defined = true;
    r.vm = vmCur;
    r.label->loc = l;
    out.push(r.label);
    at += 2;
    attributes();
    if (k() != T_RBRACE) {
      if (declAt(0))
        declaration(&out);
      else
        statement(out);
    }
    return;
  }
  // C11 6.8.4p3, 6.8.5p5: a scope of their own, for tags in the condition
  struct Scope {
    CParser& p;
    bool on;
    u32 mark = on ? p.enter() : 0;
    ~Scope() {
      if (on)
        p.leave(mark);
    }
  } scope{*this, !cxx && (key() == K_if || key() == K_while || key() == K_do || key() == K_switch)};
  switch (key()) {
  case K__Static_assert:
  case K_static_assert:
    staticAssert();
    return;
  case K_if: {
    // C++23 if [!] consteval { ... } [else { ... }]
    if (cxx && (key(1) == K_consteval || (k(1) == T_BANG && key(2) == K_consteval))) {
      bool neg = k(1) == T_BANG;
      at += neg ? 3 : 2;
      Stmt* s = mkS(SK::If, l);
      s->e = neg ? unary(T_BANG, constEval(l), l) : constEval(l);
      s->then_ = one();
      if (acceptKey(K_else))
        s->else_ = one();
      out.push(s);
      return;
    }
    // C++17 if constexpr (cond)
    if (cxx && key(1) == K_constexpr) {
      at += 2;
      expect(T_LPAREN);
      u32 mark = enter();
      Vec<Stmt*> pre;
      if (cxxHasTopSemiInParen())
        initStatement(pre);
      const bool cv = constCond("if constexpr condition");
      expect(T_RPAREN);
      if (cv) {
        pre.push(one());
        if (acceptKey(K_else))
          cxxSkipStmt();
      } else {
        cxxSkipStmt();
        if (acceptKey(K_else))
          pre.push(one());
      }
      leave(mark);
      if (pre.n == 1) {
        out.push(pre[0]);
      } else if (pre.n > 1) {
        Stmt* b = mkS(SK::Block, l);
        b->body = A.slice(pre);
        out.push(b);
      }
      return;
    }
    // C++17 if (init; cond) or C++98 if (T x = expr)
    if (cxx && k(1) == T_LPAREN) {
      u32 save = at;
      at += 2;
      bool hasInit = cxxHasTopSemiInParen();
      bool cd = !hasInit && isCxxCondDecl();
      at = save;
      if (hasInit || cd) {
        at++;
        expect(T_LPAREN);
        u32 mark = enter();
        Vec<Stmt*> ss;
        if (hasInit)
          initStatement(ss);
        Stmt* s = mkS(SK::If, l);
        s->e = isCxxCondDecl() ? cxxCondDecl(ss) : isTrue(expr());
        expect(T_RPAREN);
        s->then_ = one();
        if (acceptKey(K_else))
          s->else_ = one();
        leave(mark);
        ss.push(s);
        Stmt* b = mkS(SK::Block, l);
        b->body = A.slice(ss);
        out.push(b);
        return;
      }
    }
    Stmt* root = mkS(SK::If, l);
    Stmt* s = root;
    for (;;) {
      at++;
      s->e = condition();
      s->then_ = one();
      if (!acceptKey(K_else))
        break;
      if (key() == K_if) {
        if (cxx && (key(1) == K_constexpr || (k(1) == T_LPAREN && [&]() {
                      u32 sv = at;
                      at += 2;
                      bool sp = cxxHasTopSemiInParen() || isCxxCondDecl();
                      at = sv;
                      return sp;
                    }()))) {
          Vec<Stmt*> es;
          statement(es);
          if (es.n == 1)
            s->else_ = es[0];
          else if (es.n > 1) {
            Stmt* b = mkS(SK::Block, loc());
            b->body = A.slice(es);
            s->else_ = b;
          }
          break;
        }
        Stmt* next = mkS(SK::If, loc());
        s->else_ = next;
        s = next;
        continue;
      }
      s->else_ = one();
      break;
    }
    out.push(root);
    return;
  }
  case K_while: {
    if (cxx && k(1) == T_LPAREN) {
      u32 save = at;
      at += 2;
      bool cd = isCxxCondDecl();
      at = save;
      if (cd) {
        at++;
        expect(T_LPAREN);
        u32 mark = enter();
        Vec<Stmt*> lb;
        Expr* cond = cxxCondDecl(lb);
        expect(T_RPAREN);
        Stmt* s = mkS(SK::While, l);
        s->e = num(1, types.tbool, l);
        s->then_ = untilNot(cond, lb, loopBody());
        leave(mark);
        out.push(s);
        return;
      }
    }
    at++;
    Stmt* s = mkS(SK::While, l);
    s->e = condition();
    s->then_ = loopBody();
    out.push(s);
    return;
  }
  case K_do: {
    at++;
    Stmt* s = mkS(SK::While, l);
    s->tail = true;  // tested after the body
    s->then_ = loopBody();
    if (!acceptKey(K_while))
      cError(loc(), "expected 'while' after the body of 'do'");
    s->e = condition();
    expect(T_SEMI);
    out.push(s);
    return;
  }
  case K_try:
    if (cxx) {
      cxxTryStmt(l, out);
      return;
    }
    break;
  case K_for: {
    at++;
    expect(T_LPAREN);
    // C++11 range-based for: for (decl : range) body
    if (cxx) {
      u32 colonPos = cxxFindRangeColon();
      if (colonPos) {
        cxxRangeFor(l, colonPos, out);
        return;
      }
    }
    u32 mark = enter();
    Vec<Stmt*> ss;
    initStatement(ss);
    // C++20 range-based for with init-statement: for (init; decl : range) body
    if (cxx) {
      u32 colonPos = cxxFindRangeColon();
      if (colonPos) {
        cxxRangeFor(l, colonPos, ss);
        leave(mark);
        Stmt* b = mkS(SK::Block, l);
        b->body = A.slice(ss);
        out.push(b);
        return;
      }
    }
    Stmt* s = mkS(SK::While, l);
    Vec<Stmt*> decl;  // a condition that declares: made in each round
    const bool cd = isCxxCondDecl();
    Expr* cond = cd ? cxxCondDecl(decl) : k() == T_SEMI ? num(1, types.tbool, l)
                                                        : isTrue(expr());
    s->e = cd ? num(1, types.tbool, l) : cond;
    expect(T_SEMI);
    if (k() != T_RPAREN)
      s->else_ = effect(expr());
    expect(T_RPAREN);
    if (cd && s->else_) {
      // the step is in the scope of what the condition declares: behind a loop of one round
      Stmt* once = mkS(SK::While, l);
      once->tail = true;
      once->e = num(0, types.tbool, l);
      once->then_ = loopBody(s);
      s->then_ = untilNot(cond, decl, once, s->else_);
      s->else_ = nullptr;
    } else {
      Stmt* body = loopBody();
      s->then_ = cd ? untilNot(cond, decl, body) : body;
    }
    leave(mark);
    ss.push(s);
    Stmt* b = mkS(SK::Block, l);
    b->body = A.slice(ss);
    out.push(b);
    return;
  }
  case K_switch: switchStmt(out); return;
  case K_case:
  case K_default: {
    Sw* sw = nullptr;
    for (u32 i = ctl.n; i-- > 0 && !sw;)
      sw = ctl[i];
    if (!sw)
      cError(l, "'%s' outside a switch", S(peek().s));
    typename Sw::Item it{nullptr, nullptr, mkS(SK::Label, l)};
    if (acceptKey(K_case)) {
      auto value = [&]() {
        if (!wideOf(sw->ty))
          return num((u64)constInt("a case"), sw->ty, l);
        const Loc at_ = loc();
        Expr* c = tryConstant(cast(rv(conditional()), sw->ty));
        if (!c || c->k != EK::StructLit)
          cError(at_, "a case has to be an integer constant");
        return c;
      };
      it.lo = value();
      if (accept(T_ELLIPSIS))
        it.hi = value();
    } else {
      at++;
      for (auto& o : sw->items)
        if (!o.lo)
          cError(l, "a second 'default'");
    }
    expect(T_COLON);
    if (sw->vm != vmCur)
      cError(l, "the switch jumps into the scope of a variable-length type");
    sw->items.push(it);
    out.push(it.label);
    if (k() != T_RBRACE) {
      if (declAt(0))
        declaration(&out);
      else
        statement(out);
    }
    return;
  }
  case K_break: {
    at++;
    expect(T_SEMI);
    if (!ctl.n)
      cError(l, "'break' outside a loop or switch");
    Stmt* s = mkS(SK::Break, l);
    if (ctl.back())
      ctl.back()->breaks.push(s);
    else
      s->then_ = breakTo;
    out.push(s);
    return;
  }
  case K_continue: {
    at++;
    expect(T_SEMI);
    bool in = false;
    for (Sw* c : ctl)
      in |= !c;
    if (!in)
      cError(l, "'continue' outside a loop");
    out.push(mkS(SK::Continue, l));
    return;
  }
  case K_goto: {
    at++;
    if (!cxx && accept(T_STAR)) {
      Expr* e = cast(expr(), tuintptr());
      if (!gotoTarget) {
        gotoTarget = newVar(0, tuintptr(), l);
        gotoLabel = mkS(SK::Label, l);
        hoisted.push(let(gotoTarget, nullptr, l));
        jumps = true;
      }
      out.push(store(nameOf(gotoTarget, l), e));
      out.push(jump(gotoLabel, l));
      expect(T_SEMI);
      return;
    }
    Sym s = ident("a label");
    out.push(jump(labelRef(s, l).label, l));
    gotos.push(GotoAt{out.back()->then_, vmCur, l});
    expect(T_SEMI);
    return;
  }
  case K_return: {
    at++;
    Stmt* s = mkS(SK::Return, l);
    Var* local = nullptr;
    if (k() != T_SEMI) {
      if (cxx && k() == T_LBRACE && fn->ret->kind != Type::Void) {
        Type* rt = fn->ret->unqual();
        if (rt->kind == Type::Struct) {
          needComplete(rt, l);
          CStruct* cs = (CStruct*)rt->sd;
          if (!cs->hasUserCtor) {
            Expr* lit = initializer(rt, l, &out);
            if (cs->nonTrivial) {
              s->e = mk(EK::Call, types.ptr(cs->ty), l);
              s->e->builtin = BI_SRET_ADDR;
              cxxInitAs(deref(s->e, l), lit, l, out);
            } else {
              Var* tmp = newVar(strtab.internf("__ret_%u", statics++), rt, l);
              tmp->mem = true;
              letInit(tmp, lit, l, out);
              s->e = nameOf(tmp, l);
            }
          } else {
            at++;
            Vec<Expr*> args;
            cxxParseArgList(args, nullptr, nullptr, T_RBRACE);
            expect(T_RBRACE);
            if (cs->nonTrivial) {
              Expr* sr = mk(EK::Call, types.ptr(cs->ty), l);
              sr->builtin = BI_SRET_ADDR;
              cxxConstruct(cs, sr, args, l, out, false, true);
              s->e = sr;
            } else {
              s->e = cxxTempConstruct(cs, args, l, true);
            }
          }
        } else {
          at++;
          Expr* e = k() == T_RBRACE ? zero(rt, l) : convert(assignment(), rt, "return");
          expect(T_RBRACE);
          s->e = e;
        }
      } else {
        // C++17 guaranteed copy elision for `return T(args);` / `return T{args};`
        bool directPrval = false;
        if (cxx && fn->ret->plain()->kind == Type::Struct && ((CStruct*)fn->ret->plain()->sd)->nonTrivial &&
            !(curCxxFn && (curCxxFn->retRef || curCxxFn->autoRet)) && isType()) {
          TokPos rp = savePos();
          Spec rsp;
          specifiers(rsp);
          Type* ct = rsp.ty;
          if (ct && ct->plain() == fn->ret->plain() && (k() == T_LPAREN || k() == T_LBRACE)) {
            bool braced = k() == T_LBRACE;
            u32 closeIdx = at;
            skipBalanced(braced ? T_LBRACE : T_LPAREN, braced ? T_RBRACE : T_RPAREN, braced ? "}" : ")");
            if (k() == T_SEMI) {
              at = closeIdx + 1;
              Vec<Expr*> args;
              cxxParseArgList(args, nullptr, nullptr, braced ? T_RBRACE : T_RPAREN);
              expect(braced ? T_RBRACE : T_RPAREN);
              CStruct* cs = (CStruct*)ct->plain()->sd;
              Expr* sr = mk(EK::Call, types.ptr(cs->ty), l);
              sr->builtin = BI_SRET_ADDR;
              cxxConstruct(cs, sr, args, l, out, false, braced);
              s->e = sr;
              directPrval = true;
            }
          }
          if (!directPrval)
            restorePos(rp);
        }
        if (!directPrval) {
          const u32 from = at;
          Expr* e = expr();
          if (cxx && curCxxFn)
            e = cxxChosen(e, curCxxFn->retTy);
          if (cxx && curCxxFn && curCxxFn->autoRet) {
            Declor d;
            if (curCxxFn->retTy == tdeclauto) {
              cxxDeclAuto(d, e, inParens(from));
              curCxxFn->retRef = d.isRef;
              curCxxFn->retRvalRef = d.isRvalRef;
              curCxxFn->retConst = d.cnst;
            } else if (curCxxFn->retRef) {
              if (curCxxFn->retRvalRef && isLval(e) && !e->cXval)
                curCxxFn->retRvalRef = false;
              if (curCxxFn->retTy->kind == Type::Void)
                curCxxFn->retConst |= e->cConst;
            } else if (e->ty->kind == Type::Array || isFnType(e->ty)) {
              e = rv(e);
            }
            curCxxFn->retTy = d.ty ? d.ty->unqual() : cxxAutoType(curCxxFn->retTy, e->ty->unqual(), l);
            fn->ret = retTy(curCxxFn);
            fn->ty = types.fn(fn->ret, fn->ty->params);
            curCxxFn->autoRet = false;
          }
          // [class.copy.elision]: a converting constructor can also move from a
          // named local. Before C++23, retry as an lvalue if resolution fails.
          if (cxx && cxxStd >= 2011 && fn->ret->plain()->kind == Type::Struct && !(curCxxFn && curCxxFn->retRef) &&
              e->ty->plain()->kind == Type::Struct && e->ty->plain() != fn->ret->plain() && !e->ty->vol &&
              isLval(e) && cxxLocalObj(e)) {
            CxxParam p;
            p.ty = fn->ret->plain();
            e->cXval = true;
            if (cxxStd < 2023 && !cxxUserConv(e, false, e->cConst, p).conv)
              e->cXval = false;
          }
          if (!cxx && fn->ret->kind == Type::Void && e->ty->kind != Type::Void)
            cError(l, "a value returned from a void function");
          if (fn->ret->kind == Type::Void)
            out.push(effect(e));
          else if (cxx && curCxxFn && curCxxFn->retRef)
            s->e = cxxBindRef(e, curCxxFn->retTy, curCxxFn->retConst, out, l, curCxxFn->retRvalRef);
          else if (cxx && fn->ret->plain()->kind == Type::Struct &&
                   ((CStruct*)fn->ret->plain()->sd)->nonTrivial) {
            CStruct* cs = (CStruct*)fn->ret->plain()->sd;
            if (e->k == EK::Call && e->ty->plain() == cs->ty) {
              // C++17 guaranteed copy elision: construct directly in caller's sret via retCall()
              s->e = e;
            } else {
              if (e->ty->plain() == fn->ret->plain() && cxxLocalObj(e) && !e->cConst &&
                  cs->moveCtor && !cs->moveCtor->isDeleted)
                e->cXval = true;
              Expr* sr = mk(EK::Call, types.ptr(cs->ty), l);
              sr->builtin = BI_SRET_ADDR;
              Stmt* copy = mkS(SK::Block, l);
              Vec<Stmt*> ccs;
              cxxCopyConstruct(cs, sr, e, l, ccs);
              copy->body = A.slice(ccs);
              out.push(copy);
              s->e = sr;
              if (e->k == EK::Name && e->var && !e->var->global && !e->var->param && e->ty->plain() == cs->ty)
                local = e->var;
              if (local)
                namedReturn(local, copy, s);
            }
          } else if (cxx && fn->ret->plain()->kind == Type::Struct && e->ty->plain() == fn->ret->plain() &&
                     (((CStruct*)fn->ret->plain()->sd)->moveCtor || ((CStruct*)fn->ret->plain()->sd)->copyCtor)) {
            CStruct* cs = (CStruct*)fn->ret->plain()->sd;
            if (e->k == EK::Name && e->var && !e->var->global && !e->cConst && cs->moveCtor && !cs->moveCtor->isDeleted)
              e->cXval = true;
            Var* rtmp = newVar(strtab.internf("__ret_%u", statics++), cs->ty, l);
            rtmp->mem = true;
            out.push(let(rtmp, nullptr, l));
            Vec<Expr*> rargs;
            rargs.push(e);
            cxxConstruct(cs, addrOf(nameOf(rtmp, l), types.ptr(cs->ty)), rargs, l, out);
            s->e = nameOf(rtmp, l);
          } else {
            // with the qualifiers that the function's own type has lost
            Type* want = cxx && curCxxFn && curCxxFn->retTy->plain() == fn->ret->plain() ? curCxxFn->retTy : fn->ret;
            s->e = as(convert(e, want, "return"), fn->ret);
          }
        }
      }
    } else if (fn->ret->kind != Type::Void) {
      if (!cxx)
        warnAt(W_RETURN_MISMATCH, l, "'return' without a value in a function that returns %s", tn(fn->ret));
      s->e = zero(fn->ret, l);
    }
    if (!local)
      namedReturn(nullptr, nullptr, s);
    expect(T_SEMI);
    out.push(s);
    return;
  }
  case K___asm__: {
    cAsmStmt(l, &out);
    return;
  }
  default: break;
  }
  Expr* e = expr();
  out.push(valueDepth == depth && k(1) == T_RBRACE ? exprStmt(rv(e)) : effect(e));
  expect(T_SEMI);
}

void CParser::switchStmt(Vec<Stmt*>& out) {
  Loc l = loc();
  at++;
  expect(T_LPAREN);
  u32 initMark = 0;
  bool hasInit = cxx && cxxHasTopSemiInParen();
  Vec<Stmt*> initStmts;
  if (hasInit) {
    initMark = enter();
    initStatement(initStmts);
  }
  const bool decl = isCxxCondDecl();
  if (decl && !hasInit)
    initMark = enter();
  hasInit |= decl;
  Expr* e = decl ? cxxCondVar(initStmts) : expr();
  e = promote(cxx ? cxxScalarOf(e) : e);
  expect(T_RPAREN);
  const bool wide = wideOf(e->ty);
  if (!e->ty->isInt() && !wide)
    cError(l, "a switch on %s", tn(e->ty));
  Sw sw;
  sw.ty = e->ty->id.width ? e->ty->unqual() : e->ty->plain();
  sw.vm = vmCur;
  ctl.push(&sw);
  Stmt* body = one();
  ctl.pop();
  // the words of a case's value, ordered as numbers
  struct Key {
    u64 hi, lo;
    bool operator<(const Key& o) const { return hi != o.hi ? hi < o.hi : lo < o.lo; }
  };
  struct Range {
    Key first, last;
    const Expr* at;
  };
  const u64 bias = (u64)(wide ? wideOf(sw.ty) == 1 : sw.ty->sign) << 63;
  auto key = [&](const Expr* x) {
    return wide ? Key{x->args[!T.bigEndian]->ival ^ bias, x->args[T.bigEndian]->ival} : Key{x->ival ^ bias, 0};
  };
  Vec<Range> seen;
  for (auto& i : sw.items)
    if (i.lo) {
      seen.push(Range{key(i.lo), key(i.hi ? i.hi : i.lo), i.lo});
      if (seen.back().last < seen.back().first)
        cError(i.lo->loc, "an empty range");
    }
  msort(seen, [](const Range& a, const Range& b) { return a.first < b.first; });
  for (u32 i = 1; i < seen.n; i++)
    if (!(seen[i - 1].last < seen[i].first)) {
      if (wide)
        cError(seen[i].at->loc, "this case is there twice");
      cError(l, sw.ty->sign ? "the case %lld is there twice" : "the case %llu is there twice", (long long)seen[i].at->ival);
    }
  Stmt* s = mkS(SK::Switch, l);
  s->e = e;
  Vec<Case> cases;
  auto label = [&](const typename Sw::Item& i) {
    if (!i.hi)
      return i.lo;
    return mkBin(T_DOTDOT, i.lo, i.hi, sw.ty, i.lo->loc);
  };
  if (!wide && plainCases(sw, body)) {
    // groups of labels, each with its statements
    Slice<Stmt*> b = body->body;
    for (u32 i = 0, at_ = 0; i < b.n;) {
      Case c;
      c.loc = b[i]->loc;
      Vec<Expr*> ls;
      bool def = false;
      for (; i < b.n && b[i]->k == SK::Label; i++, at_++)
        if (sw.items[at_].lo)
          ls.push(label(sw.items[at_]));
        else
          def = true;
      if (!def)
        c.labels = A.slice(ls);
      Vec<Stmt*> ss;
      for (; i < b.n && b[i]->k != SK::Label; i++)
        ss.push(b[i]);
      c.body = mkS(SK::Block, c.loc);
      c.body->body = A.slice(ss);
      cases.push(c);
    }
    s->cases = A.slice(cases);
    if (hasInit) {
      leave(initMark);
      initStmts.push(s);
      Stmt* ib = mkS(SK::Block, l);
      ib->body = A.slice(initStmts);
      out.push(ib);
    } else {
      out.push(s);
    }
    return;
  }
  // any other form: jumps into the body
  jumps = true;
  Stmt* end = mkS(SK::Label, l);
  bool def = false;
  Vec<Stmt*> tests;  // of a wide value, one after the other
  Expr* v = wide ? nameOf(wideVar(rv(e), tests), l) : nullptr;
  auto test = [&](Tok op, Expr* x) { return wideBinary(op, v, x, l); };
  auto to = [&](Stmt* target, Expr* x) {
    if (wide && x) {
      Stmt* i = mkS(SK::If, l);
      i->e = x->k == EK::Binary ? binary(T_ANDAND, test(T_GE, x->a), test(T_LE, x->b), l) : test(T_EQ, x);
      i->then_ = jump(target, l);
      tests.push(i);
      return;
    }
    Case c;
    c.loc = l;
    if (x) {
      Vec<Expr*> ls;
      ls.push(x);
      c.labels = A.slice(ls);
    }
    c.body = jump(target, l);
    cases.push(c);
  };
  for (auto& i : sw.items) {
    to(i.label, i.lo ? label(i) : nullptr);
    def |= !i.lo;
  }
  if (!def)
    to(end, nullptr);
  s->cases = A.slice(cases);
  if (wide) {  // (the only case left is the default)
    tests.push(cases[0].body);
    s = mkS(SK::Block, l);
    s->body = A.slice(tests);
  }
  for (Stmt* b : sw.breaks) {
    b->k = SK::Goto;
    b->then_ = end;
  }
  if (hasInit) {
    leave(initMark);
    initStmts.push(s);
    initStmts.push(body);
    initStmts.push(end);
    Stmt* ib = mkS(SK::Block, l);
    ib->body = A.slice(initStmts);
    out.push(ib);
  } else {
    out.push(s);
    out.push(body);
    out.push(end);
  }
}

Ent* CParser::cxxEnsureOverloadEnt(CxxScope* sc, Sym name, const Loc& l) {
  Ent* e = sc ? sc->findEnt(name) : get(names, name);
  if (e && e->k == Ent::Overload)
    return e;
  if (e && e->k == Ent::Func_) {
    // Promote existing single C/rivr function into an overload set
    CxxFunc* cf = A.make<CxxFunc>();
    cf->fn = e->fn;
    cf->name = name;
    cf->mangled = e->fn->name;
    cf->scope = sc ? sc : globalNs;
    cf->isExternC = true;
    Type* ft = e->ty->elem;
    cf->retTy = ft->elem;
    cf->isVariadic = variadic(ft);
    u32 np = ft->params.n - (cf->isVariadic || noproto(ft));
    for (u32 i = 0; i < np; i++) {
      CxxParam p;
      p.ty = ft->params[i];
      cf->params.push(p);
    }
    Ent* ov = A.make<Ent>();
    ov->k = Ent::Overload;
    ov->depth = e->depth;
    ov->loc = l;
    ov->overloads = A.make<Vec<CxxFunc*>>();
    ov->overloads->push(cf);
    if (sc)
      sc->setEnt(name, ov);
    if (!sc || sc == globalNs) {
      if (names.n <= name)
        names.resize(name + 1);
      undo.push(Undo{name, false, names[name]});
      names[name] = ov;
    }
    return ov;
  }
  Ent* ov = A.make<Ent>();
  ov->k = Ent::Overload;
  ov->depth = depth;
  ov->loc = l;
  ov->overloads = A.make<Vec<CxxFunc*>>();
  if (sc)
    sc->setEnt(name, ov);
  if (!sc || sc == globalNs) {
    if (names.n <= name)
      names.resize(name + 1);
    undo.push(Undo{name, false, names[name]});
    names[name] = ov;
  }
  return ov;
}

// the instance std::name<args>, null if there is none that is complete
CStruct* CParser::cxxStdInst(const char* name, Vec<CxxTmplArg>& args, const Loc& l) {
  CxxScope* std = cxxLookupScopeIn(globalNs, strtab.intern("std"));
  const Ent* t = std ? cxxLookupInScope(std, strtab.intern(name), false) : nullptr;
  if (!t || t->k != Ent::ClassTmpl)
    return nullptr;
  CStruct* c = instantiateClassTmpl(t->ctmpl, args, l);
  return complete(c->ty) ? c : nullptr;
}

bool CParser::cxxTupleSize(Type* t, u64& n, const Loc& l) {
  Vec<CxxTmplArg> args;
  args.push(CxxTmplArg());
  args[0].isType = true;
  part(args[0], t);
  CStruct* c = cxxStdInst("tuple_size", args, l);
  const Ent* v = c ? cxxLookupInScope(c->scope, strtab.intern("value"), false) : nullptr;
  const Expr* e = v && v->k == Ent::Var_ && v->var ? v->var->value : nullptr;
  if (!v || (v->k != Ent::Enum && !(e && e->k == EK::Int)))
    return false;
  n = e ? (u64)e->ival : (u64)v->val;
  return true;
}

// has d members, or a base class of it?
bool CParser::cxxHasFields(const CStruct* d) const {
  for (const Member_& m : d->members)
    if (!isSynthMember(m.name))
      return true;
  for (const CStruct::BaseSub& b : d->cxxBases)
    if (cxxHasFields(b.base))
      return true;
  return false;
}

void CParser::cxxStructuredBinding(const Vec<Sym>& bnames, Expr* ie, bool sbRef, bool sbConst, const Loc& sbl,
                                   Vec<Stmt*>& out) {
  Type* ity = ie->ty->unqual();
  sbConst |= ie->cConst && (sbRef || ity->kind == Type::Array);
  Expr* baseObj = nullptr;
  if (sbRef && isLval(ie)) {
    Var* pv = newVar(strtab.internf("__sb_%u", statics++), types.ptr(ity), sbl);
    out.push(let(pv, addrOf(ie, types.ptr(ity)), sbl));
    baseObj = deref(nameOf(pv, sbl), sbl);
  } else {
    Var* bv = newVar(strtab.internf("__sb_%u", statics++), ity, sbl);
    bv->mem = true;
    if (ity->kind == Type::Struct) {
      CStruct* cs = (CStruct*)ity->sd;
      if (cs->copyCtor || cs->moveCtor) {
        out.push(let(bv, nullptr, sbl));
        Vec<Expr*> args;
        args.push(ie);
        cxxConstruct(cs, addrOf(nameOf(bv, sbl), types.ptr(ity)), args, sbl, out);
      } else {
        out.push(let(bv, rv(ie), sbl));
      }
      cxxDeferDestroy(bv, sbl, out);
    } else if (ity->kind == Type::Array) {
      letInit(bv, ie, sbl, out);
      cxxDeferDestroy(bv, sbl, out);
    } else {
      out.push(let(bv, rv(ie), sbl));
    }
    baseObj = nameOf(bv, sbl);
  }
  if (ity->kind == Type::Array) {
    if (bnames.n != ity->len)
      cError(sbl, "structured binding count does not match array length");
    for (u32 bi = 0; bi < bnames.n; bi++) {
      Expr* el = index(baseObj, num(bi, types.ti64, sbl), sbl);
      Var* rv_ = newVar(bnames[bi], types.ptr(ity->elem->unqual()), sbl);
      rv_->mut = false;
      out.push(let(rv_, addrOf(el, types.ptr(ity->elem->unqual())), sbl));
      Ent* be = bind(bnames[bi], Ent::Var_, types.unconst(ity->elem), sbl);
      be->var = rv_;
      be->isRef = be->isBinding = true;
      be->cnst = sbConst || ity->elem->isConst();
    }
  } else if (u64 n = 0; ity->kind == Type::Struct && cxxTupleSize(full(ity, sbConst), n, sbl)) {
    // std::tuple_size<E> is complete: the elements are references to what get<i>(e) gives
    if (bnames.n != n)
      cError(sbl, "structured binding count does not match the tuple size of '%s'", tn(ity));
    const bool isRval = !(sbRef && isLval(ie));
    Expr* obj = A.make<Expr>(*baseObj);
    obj->cConst = sbConst;
    obj->cXval = isRval;
    const Sym getSym = strtab.intern("get");
    Vec<CxxFunc*> ms, fs;
    Vec<CxxFuncTmpl*> mts, fts;
    cxxCollectMethods((CStruct*)ity->sd, getSym, ms, &mts);
    cxxCollectFreeOps(getSym, ity, nullptr, fs, &fts);
    for (u32 i = 0; i < bnames.n; i++) {
      Vec<CxxTmplArg> targs, expl;
      expl.push(CxxTmplArg());
      expl[0].isType = false;
      expl[0].val = i;
      expl[0].valTy = tuintptr();
      targs.push(expl[0]);
      targs.push(CxxTmplArg());
      targs[1].isType = true;
      part(targs[1], full(ity, sbConst));
      CStruct* el = cxxStdInst("tuple_element", targs, sbl);
      const Ent* t = el ? cxxLookupInScope(el->scope, strtab.intern("type"), false) : nullptr;
      if (!t || t->k != Ent::Typedef)
        cError(sbl, "no type 'std::tuple_element<%u, %s>::type'", i, tn(ity));
      Vec<Expr*> args;
      Vec<bool> lv, cs;
      Expr* ge;
      if (mts.n) {
        CxxFunc* gf = cxxResolveCall({}, mts, expl, true, args, lv, cs, sbl, "get", false, sbConst, false, isRval);
        ge = cxxCallFunc(gf, addrOf(baseObj, types.ptr(full(ity, sbConst))), args, sbl);
      } else {
        args.push(obj);
        lv.push(!isRval);
        cs.push(sbConst);
        ge = cxxCallFunc(cxxResolveCall({}, fts, expl, true, args, lv, cs, sbl, "get"), nullptr, args, sbl);
      }
      const bool rval = t->isRef ? t->isRvalRef : !isLval(ge);
      Expr* p = cxxBindRef(ge, t->ty, t->cnst, out, sbl, rval, true);
      Var* v = newVar(bnames[i], full(t->ty, t->cnst, true, rval), sbl);
      v->mut = false;
      out.push(let(v, p, sbl));
      Ent* be = bind(bnames[i], Ent::Var_, t->ty, sbl);
      be->var = v;
      be->isRef = true;
      be->isRvalRef = t->isRvalRef;
      be->isBinding = !t->isRef;
      be->cnst = t->cnst;
    }
  } else if (ity->kind == Type::Struct) {
    // the members, all of it or of one base class
    CStruct* cs = (CStruct*)ity->sd;
    Vec<const Member_*> flds;
    for (CStruct* in = cs; in;) {
      for (const Member_& mb : in->members)
        if (!isSynthMember(mb.name))
          flds.push(&mb);
      CStruct* next = nullptr;
      for (const CStruct::BaseSub& b : in->cxxBases)
        if (cxxHasFields(b.base)) {
          if (flds.n || next)
            cError(sbl, "cannot decompose '%s': it and its base classes have members", tn(ity));
          next = b.base;
        }
      if ((in = next))
        cs = next;
    }
    if (bnames.n != flds.n)
      cError(sbl, "structured binding count does not match member count of '%s'", tn(ity));
    Expr* bptr = convert(addrOf(baseObj, types.ptr(ity)), types.ptr(cs->ty), "structured binding");
    for (u32 bi = 0; bi < bnames.n; bi++) {
      const Member_* mb = flds[bi];
      Type* fty = mb->ty->unqual();
      Expr* fptr = bptr;
      if (!mb->isBit) {
        Expr* fl = field(bptr, mb->isRef ? types.ptr(fty) : fty, mb->off, sbl);
        fptr = mb->isRef ? rv(fl) : addrOf(fl, types.ptr(fty));
      }
      Var* rv_ = newVar(bnames[bi], fptr->ty, sbl);
      rv_->mut = false;
      out.push(let(rv_, fptr, sbl));
      Ent* be = bind(bnames[bi], Ent::Var_, fty, sbl);
      be->var = rv_;
      be->isRef = true;
      be->isBinding = !mb->isRef;
      be->bits = mb->isBit ? mb : nullptr;
      be->cnst = mb->isRef ? mb->isConst : (sbConst && !mb->isMutable) || mb->isConst;
    }
  } else {
    cError(sbl, "cannot decompose type %s in structured binding", tn(ity));
  }
}

bool CParser::sfinaeTypeName(u32 tokPos, CxxScope* scope, Type** outTy, bool* isRefOut, bool* isConstOut,
                             bool* isRvalRefOut, TypeForm form) {
  return sfinae([&] { *outTy = parseTypeAtNoThrow(tokPos, scope, isRefOut, isConstOut, isRvalRefOut, form); });
}

void CParser::cxxSplitAngleArgs(u32 ltPos, Vec<Pair<u32, u32>>& out) const {
  if (ltPos >= toks.n || toks[ltPos].k != T_LT)
    return;
  u32 i = ltPos + 1;
  u32 start = i;
  u32 ang = 1, par = 0;
  while (i < toks.n && ang > 0) {
    u16 tk = toks[i].k;
    if (tk == T_LPAREN || tk == T_LBRACK || tk == T_LBRACE)
      par++;
    else if ((tk == T_RPAREN || tk == T_RBRACK || tk == T_RBRACE) && par > 0)
      par--;
    else if (par == 0) {
      if (tk == T_LT)
        ang++;
      else if (tk == T_GT) {
        ang--;
        if (ang == 0) {
          if (i > start)
            out.push(makePair(start, i));
          return;
        }
      } else if (tk == T_SHR) {
        if (ang <= 2) {
          if (i > start)
            out.push(makePair(start, i));
          return;
        }
        ang -= 2;
      } else if (tk == T_COMMA && ang == 1) {
        out.push(makePair(start, i));
        start = i + 1;
      }
    }
    i++;
  }
}

bool CParser::tryEvalNonTypePattern(u32 s, CxxScope* scope, CxxTmplArg& out) {
  return sfinae([&] {
    curNs = scope;
    at = s;
    cxxValueArg(out, nullptr, false);
  });
}

bool CParser::cxxIsTypeTraitName(std::string_view tr) {
  if (tr.size() < 8 || tr[0] != '_' || tr[1] != '_')
    return false;
  static const char* const ts[] = {
      "__is_same",
      "__is_same_as",
      "__is_base_of",
      "__is_class",
      "__is_pointer",
      "__is_function",
      "__is_array",
      "__is_reference",
      "__is_lvalue_reference",
      "__is_rvalue_reference",
      "__is_const",
      "__is_enum",
      "__is_union",
      "__is_empty",
      "__is_polymorphic",
      "__is_abstract",
      "__is_final",
      "__is_pod",
      "__is_trivial",
      "__is_standard_layout",
      "__is_literal_type",
      "__is_aggregate",
      "__is_trivially_copyable",
      "__is_trivially_destructible",
      "__is_trivially_constructible",
      "__is_trivially_assignable",
      "__has_nothrow_constructor",
      "__has_nothrow_copy",
      "__has_nothrow_assign",
      "__has_trivial_constructor",
      "__has_trivial_copy",
      "__has_trivial_assign",
      "__has_trivial_destructor",
      "__has_virtual_destructor",
      "__has_unique_object_representations",
      "__is_constructible",
      "__is_assignable",
      "__is_nothrow_constructible",
      "__is_nothrow_assignable",
      "__is_convertible",
  };
  for (const char* x : ts)
    if (tr == x)
      return true;
  return false;
}

void CParser::cxxSetSig(CxxFunc* cf, const Declor& d) {
  Type* ft = d.ty->elem;
  cf->isVariadic = variadic(ft);
  cf->retRef = d.isRef;
  cf->retRvalRef = d.isRvalRef;
  cf->retConst = d.cnst;
  cf->retTy = types.unconst(d.isRef ? ft->elem->elem : ft->elem);
  for (const Param_& p : d.params) {
    CxxParam cp;
    cp.name = p.name;
    cp.packName = p.packName;
    cp.ty = p.ty;
    cp.isRef = p.isRef;
    cp.isRvalRef = p.isRvalRef;
    cp.isConst = p.isConst;
    cp.defStart = p.defStart;
    cp.defEnd = p.defEnd;
    cp.loc = p.loc;
    cf->params.push(cp);
  }
}

CxxFunc* CParser::cxxMakeTmplFunc(Declor& d, const Spec& sp, CxxScope* sc, CStruct* owner, u8 member, u8 access, CxxFuncTmpl* ft,
                                  const Vec<CxxTmplArg>& args, Sym tmplKey) {
  CxxFunc* cf = A.make<CxxFunc>();
  cf->name = d.name;
  cf->scope = sc ? sc : curNs;
  cf->owner = owner;
  cf->member = member;
  cf->access = access;
  cf->isVirtual = sp.isVirtual;
  cf->isPure = d.isPure;
  cf->isConstMethod = d.isConstMethod;
  cf->isVolatileMethod = d.isVolatileMethod;
  cf->nothrow = d.noexc ? 2 : 0;
  cf->noexcTok = d.noexc ? 0 : d.noexcTok;
  cf->refQual = d.refQual;
  cf->isConstexpr = sp.isConstexpr;
  cf->isExplicit = sp.isExplicit;
  cf->isExternC = false;
  cf->isTmplInst = true;
  cf->tmplArgsMangled = tmplKey;
  cf->loc = d.loc;
  for (Sym ep : d.emptyPacks)
    cf->emptyPacks.push(ep);
  cxxSetSig(cf, d);
  cf->isConvOp = ft->isConvOp;
  cf->tmpl = ft;
  cf->outer = ft->outer;
  for (const CxxTmplArg& t : args)
    cf->tmplArgs.push(t);
  cxxTmplSig(ft);
  cf->mangled = mangleFunc(cf);
  bool isStat = sp.store == K_static || isInAnonNs(cf->scope);
  if (owner && member == MK_STATIC)
    isStat = isInAnonNs(owner->scope);
  for (const CxxTmplArg& a : args)
    isStat |= cxxInternal(a);
  Vec<Type*> astParams;
  if (owner && member != MK_STATIC)
    astParams.push(types.ptr(owner->ty));
  for (const CxxParam& cp : cf->params)
    astParams.push(argTy(cp));
  if (cf->isVariadic)
    astParams.push(tdots);
  Type* astRet = retTy(cf);
  Type* astFt = types.fn(astRet, astParams);
  Extern* x = isStat ? nullptr : ext(cf->mangled);
  Func* f = x ? x->fn : internalFns.find(cf->mangled);
  if (!f) {
    f = A.make<Func>();
    f->name = cf->mangled;
    f->loc = d.loc;
    f->pub = !isStat;
    f->weak = !isStat;
    f->ty = astFt;
    f->ret = astRet;
    f->inlineHint = sp.inl || sp.alwaysInline;
    f->softInline = !sp.alwaysInline;
    f->alwaysInline = sp.alwaysInline;
    if (x)
      x->fn = f;
    else
      internalFns.set(cf->mangled, f);
  }
  fnAttrs(f, sp, d);
  cf->hooks = (sp.ctor ? 1 : 0) | (sp.dtor ? 2 : 0);
  cf->fn = f;
  return cf;
}

const char* CParser::tokToOpName(u16 op) {
  switch (op) {
  case C_ARROW: return "operator->*";
  case T_PLUS: return "operator+";
  case T_MINUS: return "operator-";
  case T_STAR: return "operator*";
  case T_SLASH: return "operator/";
  case T_PERCENT: return "operator%";
  case T_EQ: return "operator==";
  case T_NE: return "operator!=";
  case T_LT: return "operator<";
  case T_LE: return "operator<=";
  case T_GT: return "operator>";
  case T_GE: return "operator>=";
  case (Tok)C_SPACESHIP: return "operator<=>";
  case T_SHL: return "operator<<";
  case T_SHR: return "operator>>";
  case T_AMP: return "operator&";
  case T_PIPE: return "operator|";
  case T_ANDAND: return "operator&&";
  case T_OROR: return "operator||";
  case T_CARET: return "operator^";
  case T_TILDE: return "operator~";
  case T_BANG: return "operator!";
  case T_PLUSEQ: return "operator+=";
  case T_MINUSEQ: return "operator-=";
  case T_STAREQ: return "operator*=";
  case T_SLASHEQ: return "operator/=";
  case T_PERCENTEQ: return "operator%=";
  case T_AMPEQ: return "operator&=";
  case T_PIPEEQ: return "operator|=";
  case T_CARETEQ: return "operator^=";
  case T_SHLEQ: return "operator<<=";
  case T_SHREQ: return "operator>>=";
  default: return nullptr;
  }
}

Expr* CParser::cxxAllocCall(Expr* sz, const Loc& l) {
  // 1. If rivr std.alloc's 'alloc' is linked and no 'malloc' is defined, call alloc(i64)
  Extern* xmalloc = ext(strtab.intern("malloc"));
  Extern* xalloc = ext(strtab.intern("alloc"));
  if (!xmalloc->defined && !xmalloc->fn && xalloc->defined && xalloc->fn) {
    addFunc(xalloc->fn);
    xalloc->used = true;
    Vec<Expr*> args;
    args.push(cast(sz, types.ti64));
    Expr* c = mk(EK::Call, xalloc->fn->ret, l);
    c->fn = xalloc->fn;
    c->args = A.slice(args);
    return retype(c, types.ptr(types.tvoid));
  }
  // 2. Call malloc(size_t)
  if (!xmalloc->fn) {
    Func* f = A.make<Func>();
    f->name = strtab.intern("malloc");
    f->loc = l;
    f->pub = true;
    Vec<Type*> ps;
    ps.push(tuintptr());
    f->ty = types.fn(types.ptr(types.tvoid), ps);
    f->ret = types.ptr(types.tvoid);
    xmalloc->fn = f;
  }
  addFunc(xmalloc->fn);
  if (!xmalloc->used)
    xmalloc->useLoc = l;
  xmalloc->used = true;
  Vec<Expr*> args;
  args.push(cast(sz, tuintptr()));
  Expr* c = mk(EK::Call, types.ptr(types.tvoid), l);
  c->fn = xmalloc->fn;
  c->args = A.slice(args);
  return c;
}

Stmt* CParser::cxxFreeCall(Expr* ptr, const Loc& l) {
  Extern* xfree = ext(strtab.intern("free"));
  if (!xfree->fn) {
    Func* f = A.make<Func>();
    f->name = strtab.intern("free");
    f->loc = l;
    f->pub = true;
    Vec<Type*> ps;
    ps.push(types.ptr(types.tvoid));
    f->ty = types.fn(types.tvoid, ps);
    f->ret = types.tvoid;
    xfree->fn = f;
  }
  addFunc(xfree->fn);
  if (!xfree->used)
    xfree->useLoc = l;
  xfree->used = true;
  Type* pty = xfree->fn->ty->params.n ? xfree->fn->ty->params[0] : types.ptr(types.tvoid);
  Vec<Expr*> args;
  args.push(retype(ptr, pty));
  Expr* c = mk(EK::Call, types.tvoid, l);
  c->fn = xfree->fn;
  c->args = A.slice(args);
  return exprStmt(c);
}

void CParser::cxxNamespace(bool local) {
  bool isInline = acceptKey(K_inline);
  at++;  // consume 'namespace'
  attributes();
  bool isAnon = k() == T_LBRACE;
  // all unnamed ones of a namespace are one ([namespace.unnamed])
  Sym nm = isAnon ? strtab.intern("_A0") : ident("a namespace name");
  attributes();
  // Namespace alias: namespace foo = bar::baz;
  if (!isAnon && accept(T_ASSIGN)) {
    CxxScope* sc = nullptr;
    u32 nextOff = 0;
    if (peekScopePrefix(0, sc, nextOff))
      at += nextOff;
    Sym tnm = ident("a namespace name");
    CxxScope* target = sc ? cxxLookupScopeIn(sc, tnm) : cxxLookupScope(tnm);
    if (!target)
      cError(loc(), "unknown namespace '%s'", S(tnm));
    CxxScope* in = curNs;
    if (local)
      blockUsedNs.push(makePair(depth, in = A.make<CxxScope>()));
    in->subNs.set(nm, target);
    expect(T_SEMI);
    return;
  }
  if (local)
    cError(loc(), "a namespace definition in a block");
  CxxScope* saved = curNs;
  auto pushNs = [&](Sym name, bool anon, bool inl) {
    CxxScope* ns = getOrMakeNs(curNs, name, anon);
    if (inl)
      ns->isInline = true;
    if (anon || inl) {
      bool seen = false;
      for (CxxScope* u : curNs->usedNs)
        seen |= u == ns;
      if (!seen)
        curNs->usedNs.push(ns);
    }
    curNs = ns;
  };
  pushNs(nm, isAnon, isInline);
  // C++17 nested namespace: namespace a::b::inline c { ... }
  while (!isAnon && accept(C_DCOLON)) {
    bool subInl = acceptKey(K_inline);
    Sym subNm = ident("a namespace name");
    attributes();
    pushNs(subNm, false, subInl);
  }
  expect(T_LBRACE);
  while (at < toks.n && !accept(T_RBRACE))
    if (!accept(T_SEMI))
      declaration(nullptr);
  curNs = saved;
}

u32 CParser::cxxFindRangeColon() const {
  u32 i = at, par = 0, brk = 0, brc = 0, qm = 0;
  while (i < toks.n) {
    u16 tk = toks[i].k;
    if (tk == T_LPAREN)
      par++;
    else if (tk == T_RPAREN) {
      if (par == 0)
        return 0;
      par--;
    } else if (tk == T_LBRACK)
      brk++;
    else if (tk == T_RBRACK && brk > 0)
      brk--;
    else if (tk == T_LBRACE)
      brc++;
    else if (tk == T_RBRACE && brc > 0)
      brc--;
    else if (par == 0 && brk == 0 && brc == 0) {
      if (tk == T_SEMI)
        return 0;
      if (tk == C_QUEST)
        qm++;
      else if (tk == T_COLON) {
        if (qm)
          qm--;
        else
          return i;
      }
    }
    i++;
  }
  return 0;
}

// what the file's declarations say of its inline functions (6.7.4p7): whether a
// definition is an external one depends on those after it
void CParser::inlineNames(bool gnu89) {
  inlineKinds.clear();
  bool any = false;
  for (at = 0; !cxx && !any && at < toks.n; at++)
    any = key() == K_inline;
  if (!any)
    return;
  for (at = 0; at < toks.n;) {
    bool stat = false, ext = false, inl = false, gnu = gnu89, init = false, def = false, old = false;
    Vec<Sym> fns;
    while (at < toks.n && !def && (old || k() != T_SEMI)) {
      u8 w = key();
      stat |= w == K_static;
      ext |= w == K_extern;
      inl |= w == K_inline;
      if (w == K___attribute__) {
        u32 from = ++at;
        skipParens();
        for (; from < at; from++)
          gnu |= toks[from].k == T_IDENT && (toks[from].s == symGnuInline || toks[from].s == symGnuInline_);
      } else if (w == K_struct || w == K_union || w == K_enum) {
        for (at++; key() == K___attribute__;) {
          at++;
          skipParens();
        }
        at += k() == T_IDENT && !key();
        if (k() == T_LBRACE)
          skipBraces();
      } else if (k() == T_LPAREN) {
        skipParens();
        // declarations of parameters, a definition behind them
        old |= fns.n && !init && k() == T_IDENT && key() != K___attribute__ && key() != K___asm__;
      } else if (k() == T_LBRACE) {
        def = !init;
        skipBraces();
      } else {
        init = k() == T_ASSIGN || (init && k() != T_COMMA);
        if (k() == T_IDENT && !w && k(1) == T_LPAREN && !init && !old)
          fns.push(peek().s);
        at++;
      }
    }
    at += !def;
    for (Sym f : fns) {
      while (inlineKinds.n <= f)
        inlineKinds.push(u8(0));
      inlineKinds[f] |= stat                  ? IN_STATIC
                        : gnu && inl && ext   ? (def ? IN_GNU : 0)
                        : inl && !ext && !gnu ? (def ? IN_DEF : 0)
                                              : IN_EXTERN | (def ? IN_REAL : 0);
    }
  }
}

void CParser::file(const char* path, std::string_view defs, const Vec<const char*>& dirs,
                   const Vec<const char*>& includes, u32 cStd, bool isCpp) {
  nextFile(isCpp);
  c23 = !isCpp && cStd >= 2023;
  setLang(isCpp);
  globalNs = A.make<CxxScope>();
  srcLocImplTy = nullptr;
  fnLocalSeq.clear();
  fnSets.clear();
  pmfBound.clear();
  cxxTypeInfos.clear();
  cxxExtGlobals.clear();
  thunks.clear();
  internalFns.clear();
  curNs = globalNs;
  curClass = nullptr;
  curCxxFn = nullptr;
  thisVar = nullptr;
  externCDepth = 0;
  toks.clear();
  at = lastDecl = 0;
  packs.clear();
  Vec<const char*> pre;
  for (const char* i : includes)
    pre.push(i);
  if (cxx && m.statics == Module::OwnLock)
    pre.push("__guard.h");
  cPreprocess(path, defs, dirs, pre, toks, packs, T, c23, cxx);
  // exceptions: known before the first constructor (but not for 'throw()')
  bool eh = m.foreignThrows;
  for (; cxx && !eh && at < toks.n; at++)
    eh = key() == K_try || (key() == K_throw && !(k(1) == T_LPAREN && k(2) == T_RPAREN));
  if (cxx) {
    if (eh && m.exceptions)
      cxxEnableEh();
    cxxFnTries();
  }
  inlineNames(cStd < 1999);
  at = 0;
  u32 mark = enter();
  // C23 H.2.3's, which headers may declare themselves
  const struct {
    const char* name;
    Type* ty;
  } floats[] = {{"_Float32", types.tf32}, {"_Float64", types.tf64}, {"_Float32x", types.tf64}, {"_Float64x", tldouble}};
  for (auto& f : floats)
    if (!cxx)
      bind(strtab.intern(f.name), Ent::Typedef, f.ty, Loc());
  while (at < toks.n)
    if (!accept(T_SEMI)) {
      declaration(nullptr);
      regparmTaken();
    }
  if (cxx) {
    cxxDefinePending(nullptr);
    for (u32 i = 0; i < cxxEndBodies.n; i++) {  // (each may add more)
      cxxDefineBody(cxxEndBodies[i]);
      cxxDefinePending(nullptr);
    }
  }
  if (tlsInitFn)
    cxxTlsInitBody();
  cxxLateInits();
  if (cxxGlobalInits.n) {
    Loc gl;
    Func* initFn = A.make<Func>();
    initFn->name = strtab.internf("__cxx_global_init_%u", statics++);
    initFn->loc = gl;
    initFn->pub = false;
    Vec<Type*> noP;
    initFn->ty = types.fn(types.tvoid, noP);
    initFn->ret = types.tvoid;
    initFn->checked = true;
    Stmt* blk = mkS(SK::Block, gl);
    blk->body = A.slice(cxxGlobalInits);
    initFn->body = blk;
    initFn->vars = std::move(cxxGlobalInitVars);
    cxxGlobalInitVars.clear();
    cxxGlobalInits.clear();
    addFunc(initFn);
    addHooks(initFn, 1, gl);
  }
  if (vecAttr.line)
    cError(vecAttr, "'vector_size' is not supported here");
  leave(mark);
  for (Extern* x : statObjs)
    finish(x);
  statObjs.clear();
}

}  // namespace rivr_c

void cCompile(const Vec<const char*>& paths, const Target& T, const Vec<const char*>& dirs,
              const Vec<const char*>& defines, const Vec<const char*>& includes, bool object, Module& m,
              bool allowUndef, u32 cStd, const Vec<u8>* isCxx, u32 cxxStd) {
  rivr_c::CParser p(T, m, object, allowUndef);
  p.cxxStd = cxxStd;
  m.object = object;
  auto mkDefs = [&](bool isCpp) {
    StrBuf d;
    cPredefine(T, d, cStd, isCpp, cxxStd);
    for (std::string_view x : defines) {
      if (x.size() > 1 && x[0] == '-') {
        d.put("- ").put(x.substr(1)).put('\n');
        continue;
      }
      size_t eq = x.find('=');
      d.put(x.substr(0, eq)).put(' ').put(eq == std::string_view::npos ? std::string_view("1") : x.substr(eq + 1)).put('\n');
    }
    return d;
  };
  StrBuf dC, dCxx;
  for (u32 i = 0; i < paths.n; i++) {
    bool isCpp = isCxx && i < isCxx->n && (*isCxx)[i] != 0;
    StrBuf& d = isCpp ? dCxx : dC;
    if (!d.size())
      d = mkDefs(isCpp);
    p.file(paths[i], d.sv(), dirs, includes, cStd, isCpp);
  }
  p.finishAll();
}
