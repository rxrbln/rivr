// rivr - C/C++ front end (templates, deduction, instantiation and concepts)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "parse_priv.h"

namespace rivr_c {

u32 CParser::skipAngleBrackets(u32 i) const {
  if (i >= toks.n || toks[i].k != T_LT)
    return i;
  i++;
  u32 d = 1, paren = 0;
  while (i < toks.n && d > 0) {
    u16 tk = toks[i].k;
    if (tk == T_LPAREN || tk == T_LBRACK)
      paren++;
    else if ((tk == T_RPAREN || tk == T_RBRACK) && paren > 0)
      paren--;
    else if (paren == 0) {
      if (tk == T_LT)
        d++;
      else if (tk == T_GT)
        d--;
      else if (tk == T_SHR) {
        if (d >= 2)
          d -= 2;
        else
          d = 0;
      }
    }
    i++;
  }
  return i;
}

void CParser::cxxInstantiateClassTmplMethod(CxxFunc* cf) {
  CStruct* cls = cf->owner ? cf->owner : cf->friendClass;
  TokPos savedPos = savePos();
  CxxScope* savedNs = curNs;
  if (cls && cls->tmpl)
    curNs = cls->tmpl->scope;
  u32 mark = enter();
  if (cls) {
    Vec<Sym> boundNames;
    for (CxxScope* sc = cls->scope; sc; sc = sc->parent)
      if (sc->isClass && sc->cls && sc->cls->tmplBindings.n)
        for (const auto& b : sc->cls->tmplBindings) {
          bool dup = false;
          for (Sym ex : boundNames)
            if (ex == b.first) {
              dup = true;
              break;
            }
          if (!dup) {
            boundNames.push(b.first);
            cxxBindTmplArg(b.first, b.second, sc->cls->loc);
          }
        }
  }
  at = cf->initListTok ? cf->initListTok : cf->bodyTok;
  pendingGt = false;
  inTmplArg = false;
  u32 savedUneval = unevalDepth;
  if (cf->autoRet)
    unevalDepth = 0;
  cxxDefineFunc(cf, cf->initListTok != 0);
  unevalDepth = savedUneval;
  leave(mark);
  curNs = savedNs;
  restorePos(savedPos);
}

// a generic lambda's parameter [Concept] auto [..] x, its auto at token i:
// of an invented template parameter's type, named in place of the auto (also
// for the next instance of an enclosing template)
bool CParser::cxxInventParam(u32 i, Vec<CxxTmplParam>& params) {
  Sym s = toks[i].s;
  if (s < kw.n && kw[s] == K_auto) {
    CxxTmplParam p;
    p.name = strtab.internf("__auto_%u", i);
    p.loc = toks[i].loc;
    Ent* c = toks[i - 1].k == T_IDENT ? cxxLookupName(toks[i - 1].s) : nullptr;
    if (c && c->k == Ent::VarTmpl && c->vtmpl && c->vtmpl->typeTok == 0) {
      p.conceptTmpl = c->vtmpl;
      toks[i - 1].s = strtab.intern("__extension__");
    }
    u32 n = i + 1;
    while (toks[n].k == T_AMP || toks[n].k == T_ANDAND || toks[n].k == T_STAR ||
           (toks[n].k == T_IDENT && toks[n].s < kw.n && kw[toks[n].s] == K_const))
      n++;
    p.isPack = toks[n].k == T_ELLIPSIS;
    toks[i].s = p.name;
    invented.set(p.name, A.make<CxxTmplParam>(p));
    s = p.name;
  }
  CxxTmplParam* p = invented.find(s);
  if (p)
    params.push(*p);
  return p;
}
void CParser::parseTemplateParams(Vec<CxxTmplParam>& params) {
  expect(T_LT);
  if (atTemplateGt()) {
    consumeTemplateGt();
    return;
  }
  for (;;) {
    CxxTmplParam p;
    p.loc = loc();
    if (acceptKey(K_template)) {
      Vec<CxxTmplParam> sub;
      parseTemplateParams(sub);
      if (!acceptKey(K_class) && !acceptKey(K_typename))
        cError(loc(), "expected 'class' or 'typename'");
      p.isType = true;
      p.isTmplTmpl = true;
      if (accept(T_ELLIPSIS))
        p.isPack = true;
      if (!pendingGt && k() == T_IDENT && !key())
        p.name = toks[at++].s;
    } else if (key() == K_typename &&
               !(k(1) == T_ELLIPSIS || k(1) == T_COMMA || k(1) == T_ASSIGN || k(1) == T_GT || k(1) == T_SHR ||
                 (k(1) == T_IDENT && !key(1) && k(2) != T_LT && k(2) != C_DCOLON))) {
      // Dependent non-type template parameter: template <..., typename enable_if<...>::type = true>
      p.depTypeStart = at;
      at++;
      p.isType = false;
      p.valTy = types.tbool;
      u32 ang = 0, par = 0;
      while (at < toks.n) {
        u16 tk = k();
        if (tk == T_LPAREN || tk == T_LBRACK)
          par++;
        else if ((tk == T_RPAREN || tk == T_RBRACK) && par > 0)
          par--;
        else if (par == 0) {
          if (tk == T_LT)
            ang++;
          else if (tk == T_GT) {
            if (ang == 0)
              break;
            ang--;
          } else if (tk == T_SHR) {
            if (ang == 0)
              break;
            if (ang == 1) {
              pendingGt = true;
              at++;
              break;
            }
            ang -= 2;
          } else if ((tk == T_COMMA || tk == T_ASSIGN) && ang == 0) {
            break;
          }
        }
        at++;
      }
    } else if (acceptKey(K_typename) || acceptKey(K_class)) {
      p.isType = true;
      if (accept(T_ELLIPSIS))
        p.isPack = true;
      if (!pendingGt && k() == T_IDENT && !key())
        p.name = toks[at++].s;
    } else if (cxx && [&]() -> bool {
                 // C++20 type-constraint template parameter: template <[::] [ns::] Concept [<args>] [...] Name>
                 TokPos sv = savePos();
                 CxxScope* csc = nullptr;
                 u32 nextOff = 0;
                 if (peekScopePrefix(0, csc, nextOff))
                   at += nextOff;
                 if (k() == T_IDENT && !key()) {
                   Ent* ce = csc ? cxxLookupInScope(csc, peek().s, false) : cxxLookupName(peek().s);
                   if (ce && ce->k == Ent::VarTmpl && ce->vtmpl && ce->vtmpl->typeTok == 0) {
                     p.conceptTmpl = ce->vtmpl;
                     at++;
                     if (k() == T_LT) {
                       p.conceptArgsStart = at;
                       at = skipAngleBrackets(at);
                     }
                     return true;
                   }
                 }
                 restorePos(sv);
                 return false;
               }()) {
      p.isType = true;
      if (accept(T_ELLIPSIS))
        p.isPack = true;
      if (!pendingGt && k() == T_IDENT && !key())
        p.name = toks[at++].s;
    } else {
      p.isType = false;
      // Dependent non-type template parameter whose type is an earlier type param: template <typename T, T V>
      bool isDep = false;
      if (k() == T_IDENT && !key()) {
        for (const CxxTmplParam& prev : params)
          if (prev.isType && prev.name && prev.name == peek().s) {
            p.depTyParam = prev.name;
            at++;
            isDep = true;
            break;
          }
      }
      if (!isDep) {
        bool isDepQual = k() == T_IDENT && !key() && k(1) == T_LT;
        if (!isDepQual && k() == T_IDENT && !key() && k(1) == C_DCOLON) {
          u32 q = 0;
          while (k(q) == T_IDENT && k(q + 1) == C_DCOLON)
            q += 2;
          isDepQual = (k(q) == T_IDENT && k(q + 1) == T_LT) || !cxxLookupTypeAt(0);
        }
        if (isDepQual) {
          // Dependent template-id non-type parameter: e.g. __enable_if_t<..., bool> = true
          p.depTypeStart = at;
          p.valTy = types.tbool;
          u32 ang = 0, par = 0;
          while (at < toks.n) {
            u16 tk = k();
            if (tk == T_LPAREN || tk == T_LBRACK)
              par++;
            else if ((tk == T_RPAREN || tk == T_RBRACK) && par > 0)
              par--;
            else if (par == 0) {
              if (tk == T_LT)
                ang++;
              else if (tk == T_GT) {
                if (ang == 0)
                  break;
                ang--;
              } else if (tk == T_SHR) {
                if (ang == 0)
                  break;
                if (ang == 1) {
                  pendingGt = true;
                  at++;
                  break;
                }
                ang -= 2;
              } else if ((tk == T_COMMA || tk == T_ASSIGN) && ang == 0) {
                break;
              }
            }
            at++;
          }
        } else {
          Spec sp;
          specifiers(sp);
          p.valTy = sp.ty;
          while (accept(T_STAR) || accept(T_AMP)) {
            p.valTy = ptrTo(p.valTy);
            while (key() == K_const || key() == K_volatile)
              at++;
          }
          if (k() == T_IDENT && !key() && k(1) == C_DCOLON && k(2) == T_STAR) {
            at += 3;
            p.valTy = tuintptr();
          }
        }
      }
      if (accept(T_ELLIPSIS))
        p.isPack = true;
      if (!pendingGt && k() == T_IDENT && !key())
        p.name = toks[at++].s;
    }
    bool closedByShr = false;
    if (accept(T_ASSIGN)) {
      p.defStart = at;
      u32 ang = 0, par = 0;
      while (at < toks.n) {
        u16 tk = k();
        if (tk == T_LPAREN || tk == T_LBRACK)
          par++;
        else if ((tk == T_RPAREN || tk == T_RBRACK) && par > 0)
          par--;
        else if (par == 0) {
          if (tk == T_LT)
            ang++;
          else if (tk == T_GT) {
            if (ang == 0)
              break;
            ang--;
          } else if (tk == T_SHR) {
            if (ang == 0)
              break;
            if (ang == 1) {
              at++;
              closedByShr = true;
              break;
            }
            ang -= 2;
          } else if (tk == T_COMMA && ang == 0) {
            break;
          }
        }
        at++;
      }
      p.defEnd = at;
    }
    params.push(p);
    if (closedByShr)
      break;
    if (!pendingGt && accept(T_COMMA))
      continue;
    consumeTemplateGt();
    break;
  }
}

void CParser::parseTemplateArgs(Vec<CxxTmplArg>& args, const Vec<CxxTmplParam>* expectedParams) {
  expect(T_LT);
  if (atTemplateGt()) {
    consumeTemplateGt();
    return;
  }
  auto paramIsType = [&](u32 i) -> bool {
    if (!expectedParams || !expectedParams->n)
      return isType();
    for (u32 j = 0; j < expectedParams->n && j <= i; j++)
      if ((*expectedParams)[j].isPack)
        return (*expectedParams)[j].isType;
    return i < expectedParams->n ? (*expectedParams)[i].isType : isType();
  };
  for (u32 idx = 0;; idx++) {
    // Check for pack expansion: <pattern>...
    {
      u32 scan = at, ang = 0, par = 0;
      u32 ellPos = 0;
      while (scan < toks.n) {
        u16 tk = toks[scan].k;
        if (tk == T_LPAREN || tk == T_LBRACK)
          par++;
        else if ((tk == T_RPAREN || tk == T_RBRACK) && par > 0)
          par--;
        else if (par == 0) {
          if (tk == T_LT)
            ang++;
          else if (tk == T_GT) {
            if (ang == 0)
              break;
            ang--;
          } else if (tk == T_SHR) {
            if (ang == 0)
              break;
            if (ang == 1)
              break;
            ang -= 2;
          } else if (tk == T_COMMA && ang == 0) {
            break;
          }
        }
        scan++;
      }
      if (ang == 0 && scan > at && toks[scan - 1].k == T_ELLIPSIS)
        ellPos = scan - 1;
      if (ellPos) {
        if (toks[at].k == T_IDENT && std::string_view(S(toks[at].s)) == "__integer_pack" &&
            at + 1 < ellPos && toks[at + 1].k == T_LPAREN) {
          at += 2;
          i64 n = constInt("__integer_pack");
          expect(T_RPAREN);
          expect(T_ELLIPSIS);
          Type* it = nullptr;
          if (expectedParams && expectedParams->n) {
            const CxxTmplParam& ep = (*expectedParams)[expectedParams->n - 1];
            if (ep.valTy)
              it = ep.valTy;
            else if (ep.depTyParam)
              if (Ent* te = cxxLookupName(ep.depTyParam))
                it = te->ty;
          }
          if (!it)
            it = tuintptr();
          for (i64 ii = 0; ii < n; ii++) {
            CxxTmplArg a;
            a.isType = false;
            a.val = ii;
            a.valTy = it;
            args.push(a);
          }
          if (!accept(T_COMMA)) {
            consumeTemplateGt();
            return;
          }
          continue;
        }
        Vec<Pair<Sym, Ent*>> packs;
        u32 packLen = 0;
        bool foundPack = false;
        for (u32 p = at; p < ellPos; p++) {
          if (toks[p].k == T_IDENT && !(toks[p].s < kw.n && kw[toks[p].s])) {
            Ent* pe = cxxLookupName(toks[p].s);
            if (pe && pe->k == Ent::Pack) {
              bool dup = false;
              for (const auto& x : packs)
                if (x.first == toks[p].s) {
                  dup = true;
                  break;
                }
              if (!dup) {
                packs.push(makePair(toks[p].s, pe));
                if (!foundPack) {
                  packLen = pe->packElems ? pe->packElems->n : 0;
                  foundPack = true;
                }
              }
            }
          }
        }
        if (foundPack) {
          u32 patStart = at;
          for (u32 pi = 0; pi < packLen; pi++) {
            TokPos saved = savePos();
            u32 mark = enter();
            for (const auto& pk : packs)
              if (pk.second->packElems && pi < pk.second->packElems->n)
                cxxBindTmplArg(pk.first, (*pk.second->packElems)[pi], toks[patStart].loc);
            at = patStart;
            pendingGt = false;
            CxxTmplArg a;
            u32 aidx = args.n;
            bool wantType = paramIsType(aidx);
            if (wantType) {
              a.isType = true;
              bool savedInTmpl = inTmplArg;
              inTmplArg = false;
              part(a, typeId());
              inTmplArg = savedInTmpl;
            } else {
              a.isType = false;
              bool savedInTmpl = inTmplArg;
              inTmplArg = true;
              Expr* e = fold(assignment());
              inTmplArg = savedInTmpl;
              if (e->k != EK::Int && isInt(e->ty)) {
                i64 cv = 0;
                if (cxxEvalConstExpr(e, cv))
                  e = num((u64)cv, e->ty->unqual(), e->loc);
              }
              if (e->k != EK::Int)
                cError(e->loc, "non-type template argument must be an integer constant");
              a.val = (i64)e->ival;
              a.valTy = e->ty;
            }
            leave(mark);
            restorePos(saved);
            args.push(a);
          }
          at = ellPos + 1;
          if (!pendingGt && accept(T_COMMA))
            continue;
          consumeTemplateGt();
          break;
        }
      }
    }
    CxxTmplArg a;
    bool wantType = paramIsType(idx);
    if (wantType) {
      a.isType = true;
      // Template-template argument: bare alias/class template name when parameter expects a template-template arg (or not a type)
      {
        bool wantTmpl = (expectedParams && idx < expectedParams->n)
                            ? (*expectedParams)[idx].isTmplTmpl
                            : (!expectedParams && !cxxLookupTypeAt(0));
        CxxScope* qsc = nullptr;
        u32 nextOff = 0;
        bool hasQ = peekScopePrefix(0, qsc, nextOff);
        u32 nmOff = hasQ ? nextOff : 0;
        if (wantTmpl && k(nmOff) == T_IDENT && !key(nmOff) && k(nmOff + 1) != T_LT) {
          Ent* te = hasQ ? cxxLookupInScope(qsc, peek(nmOff).s, false) : cxxLookupName(peek(nmOff).s);
          if (te && (te->k == Ent::AliasTmpl || te->k == Ent::ClassTmpl)) {
            at += nmOff + 1;
            a.tmplEnt = te;
            args.push(a);
            if (!pendingGt && accept(T_COMMA))
              continue;
            consumeTemplateGt();
            break;
          }
        }
      }
      bool savedInTmpl = inTmplArg;
      inTmplArg = false;
      part(a, typeId());
      inTmplArg = savedInTmpl;
    } else {
      a.isType = false;
      bool savedInTmpl = inTmplArg;
      inTmplArg = true;
      Expr* e = fold(assignment());
      inTmplArg = savedInTmpl;
      if (e->k != EK::Int && e->ty->plain()->kind == Type::Struct) {
        Type* want = (expectedParams && idx < expectedParams->n && (*expectedParams)[idx].valTy)
                         ? (*expectedParams)[idx].valTy
                         : types.tbool;
        if (Expr* cv = cxxTryConvOp(e, want, false, e->loc))
          e = fold(cv);
      }
      if (e->k != EK::Int && isInt(e->ty)) {
        i64 cv = 0;
        if (cxxEvalConstExpr(e, cv))
          e = num((u64)cv, e->ty->unqual(), e->loc);
      }
      if (e->k != EK::Int)
        cError(e->loc, "non-type template argument must be an integer constant");
      a.val = (i64)e->ival;
      Type* vty = e->ty;
      if (expectedParams && idx < expectedParams->n) {
        if ((*expectedParams)[idx].valTy) {
          if ((*expectedParams)[idx].valTy->kind != Type::Void)
            vty = (*expectedParams)[idx].valTy;
        } else if ((*expectedParams)[idx].depTyParam) {
          for (u32 j = 0; j < idx && j < args.n; j++)
            if ((*expectedParams)[j].name == (*expectedParams)[idx].depTyParam && args[j].isType) {
              vty = args[j].ty;
              break;
            }
        }
      }
      a.valTy = vty;
    }
    args.push(a);
    if (!pendingGt && accept(T_COMMA))
      continue;
    consumeTemplateGt();
    break;
  }
}

void CParser::cxxBindTmplArg(Sym name, const CxxTmplArg& arg, const Loc& l) {
  if (!name)
    return;
  if (arg.isPack) {
    Ent* e = bind(name, Ent::Pack, types.tvoid, l);
    e->packElems = arg.packElems;
    e->isTmplParam = true;
  } else if (arg.tmplEnt) {
    Ent* e = bind(name, arg.tmplEnt->k, types.tvoid, l);
    e->atmpl = arg.tmplEnt->atmpl;
    e->ctmpl = arg.tmplEnt->ctmpl;
    e->isTmplParam = true;
  } else if (arg.isType) {
    Ent* e = bind(name, Ent::Typedef, arg.ty, l);
    e->cnst = arg.cnst;
    e->isRef = arg.isRef;
    e->isRvalRef = arg.isRvalRef;
    e->isTmplParam = true;
  } else {
    Ent* e = bind(name, Ent::Enum, arg.valTy ? arg.valTy : types.ti32, l);
    e->val = arg.val;
    e->isTmplParam = true;
  }
}

CxxTmplArg CParser::cxxEvalTmplDefault(const CxxTmplParam& p, const Vec<CxxTmplParam>& prevParams, const Vec<CxxTmplArg>& prevArgs, CxxScope* sc, CStruct* owner) {
  TokPos savedPos = savePos();
  CxxScope* savedNs = curNs;
  CStruct* savedCls = curClass;
  curClass = owner;
  curNs = sc;
  u32 mark = enter();
  if (owner && owner->tmplBindings.n)
    for (const auto& b : owner->tmplBindings)
      cxxBindTmplArg(b.first, b.second, owner->loc);
  for (u32 i = 0; i < prevArgs.n && i < prevParams.n; i++)
    cxxBindTmplArg(prevParams[i].name, prevArgs[i], prevParams[i].loc);
  at = p.defStart;
  pendingGt = false;
  CxxTmplArg a;
  if (p.isType) {
    a.isType = true;
    inTmplArg = false;
    part(a, typeId());
  } else {
    a.isType = false;
    inTmplArg = true;
    Expr* e = fold(assignment());
    if (e->k != EK::Int && isInt(e->ty)) {
      i64 cv = 0;
      if (cxxEvalConstExpr(e, cv))
        e = num((u64)cv, e->ty->plain(), e->loc);
    }
    if (e->k != EK::Int)
      cError(p.loc, "default non-type template argument must be an integer constant");
    a.val = (i64)e->ival;
    a.valTy = p.valTy && p.valTy->kind != Type::Void ? p.valTy : e->ty;
  }
  leave(mark);
  curClass = savedCls;
  curNs = savedNs;
  restorePos(savedPos);
  return a;
}

// --- a declared type, as its tokens, against a type ([temp.deduct.type]) ---

u32 CParser::skipGroup(u32 i) const {
  u32 d = 0;
  for (; i < toks.n; i++) {
    u16 tk = toks[i].k;
    if (tk == T_LPAREN || tk == T_LBRACK || tk == T_LBRACE)
      d++;
    else if ((tk == T_RPAREN || tk == T_RBRACK || tk == T_RBRACE) && !--d)
      return i + 1;
  }
  return i;
}

// behind the name [::] A [<...>] :: B ... at i; at 'A::' of 'A::*' behind the '::'
u32 CParser::skipQualified(u32 i) const {
  if (toks[i].k == C_DCOLON)
    i++;
  while (i < toks.n && toks[i].k == T_IDENT) {
    if (++i < toks.n && toks[i].k == T_LT)
      i = skipAngleBrackets(i);
    if (i >= toks.n || toks[i].k != C_DCOLON)
      break;
    if (kwAt(++i) == K_template)
      i++;
  }
  return i;
}

// the first token of kind tk in [i, e) outside of brackets, else e
u32 CParser::cxxFindTop(u16 tk, u32 i, u32 e) const {
  u32 ang = 0;
  for (; i < e; i++) {
    u16 x = toks[i].k;
    if (x == tk && !ang)
      return i;
    if (x == T_LPAREN || x == T_LBRACK || x == T_LBRACE)
      i = skipGroup(i) - 1;
    else if (x == T_LT)
      ang++;
    else if (x == T_GT || x == T_SHR)
      ang -= x == T_SHR && ang > 1 ? 2 : ang ? 1
                                             : 0;
  }
  return e;
}

void CParser::cxxSplitList(u32 s, u32 e, Vec<Pair<u32, u32>>& out) const {
  while (s < e) {
    u32 c = cxxFindTop(T_COMMA, s, e);
    out.push(makePair(s, c));
    s = c + 1;
  }
}

// the end of the specifiers of the declaration in [s, e)
u32 CParser::cxxDeclStart(u32 s, u32 e) const {
  bool named = false, builtin = false;
  while (s < e) {
    u8 kk = kwAt(s);
    if (kk == K_const || kk == K_volatile || kk == K_typename || kk == K_struct || kk == K_class || kk == K_union ||
        kk == K_enum) {
      s++;
    } else if (!named && (kk == K_decltype || kk == K___typeof__ || kk == K___decltype)) {
      s = skipGroup(s + 1);
      named = true;
    } else if (!named && kk && kk != K_operator && kk != K_this) {
      s++;
      builtin = true;
    } else if (!named && !builtin && (toks[s].k == T_IDENT || toks[s].k == C_DCOLON)) {
      s = skipQualified(s);
      named = true;
    } else {
      break;
    }
  }
  return s < e ? s : e;
}

// a declarator in parentheses at s, not a list of parameters
bool CParser::cxxNested(u32 s) const {
  if (toks[s].k != T_LPAREN || s + 1 >= toks.n || kwAt(s + 1))
    return false;
  u16 tk = toks[s + 1].k;
  if (tk != T_IDENT && tk != C_DCOLON)
    return tk == T_STAR || tk == T_AMP || tk == T_ANDAND || cxxNested(s + 1);
  u32 q = skipQualified(s + 1);
  return toks[q].k == T_STAR && toks[q - 1].k == C_DCOLON;
}

// 1 for a declarator of an lvalue reference, 2 of an rvalue reference
u32 CParser::cxxDeclRef(u32 s, u32 e) const {
  u32 ref = 0;
  for (; s < e; s++) {
    u16 tk = toks[s].k;
    if (tk == T_AMP || tk == T_ANDAND)
      ref = tk == T_AMP ? 1 : 2;
    else if (tk == T_LBRACK || (tk == T_LPAREN && !cxxNested(s)))
      return 0;
    else if (tk == T_STAR || tk == T_LPAREN)
      ref = 0;
    else if (tk == T_RPAREN)
      return ref;
  }
  return ref;
}

bool CParser::cxxBindParam(TmplDeduct& d, u32 i, CxxTmplArg a) {
  const CxxTmplParam& p = d.params[i];
  if (!a.isType && p.valTy && p.valTy->kind != Type::Void)
    a.valTy = p.valTy;
  if (d.bound[i])
    return cxxTmplArgEq(d.args[i], a);
  d.bound[i] = true;
  d.args[i] = a;
  return true;
}

// patterns, the last one maybe an expansion, against arguments
bool CParser::cxxMatchArgs(const Vec<Pair<u32, u32>>& pats, const Vec<CxxTmplArg>& args, TmplDeduct& d, bool param) {
  u32 dots = pats.n ? cxxPackEnd(pats[pats.n - 1].first, pats[pats.n - 1].second) : 0;
  u32 fixed = pats.n - (dots != 0);
  if (args.n < fixed || (!dots && args.n != fixed))
    return false;
  for (u32 i = 0; i < fixed; i++)
    if (!cxxMatchArg(pats[i].first, pats[i].second, args[i], d, param))
      return false;
  return !dots || cxxMatchPack(pats[pats.n - 1].first, dots, args, fixed, d, param, false);
}

// the '...' of the expansion [s, e), a name may follow it
u32 CParser::cxxPackEnd(u32 s, u32 e) const {
  if (e > s && toks[e - 1].k == T_IDENT)
    e--;
  return e > s + 1 && toks[e - 1].k == T_ELLIPSIS ? e - 1 : 0;
}

// an expansion against args from there on, of a call or of types and values.
// The elements an unbound pack already has were given explicitly
bool CParser::cxxMatchPack(u32 s, u32 e, const Vec<CxxTmplArg>& args, u32 from, TmplDeduct& d, bool param, bool call) {
  Vec<u32> packs;
  Vec<CxxTmplArg> lists;
  for (u32 i = 0; i < d.params.n; i++)
    for (u32 t = s; d.params[i].isPack && t < e; t++)
      if (toks[t].k == T_IDENT && toks[t].s == d.params[i].name) {
        CxxTmplArg l;
        l.isPack = true;
        l.isType = d.params[i].isType;
        l.packElems = A.make<Vec<CxxTmplArg>>();
        packs.push(i);
        lists.push(l);
        break;
      }
  for (u32 i = from; i < args.n && packs.n; i++) {
    Vec<bool> bound;
    Vec<CxxTmplArg> got;
    for (u32 j = 0; j < d.bound.n; j++) {
      bound.push(d.bound[j] && !d.params[j].isPack);
      got.push(d.args[j]);
    }
    bool given = false;
    for (u32 p : packs)
      if (const Vec<CxxTmplArg>* x = d.args[p].packElems; call && x && i - from < x->n) {
        given = bound[p] = true;
        got[p] = (*x)[i - from];
      }
    TmplDeduct one{d.params, bound, got, d.scope};
    if (!given && !(call ? cxxMatchPattern(s, e, args[i], d.params, bound, got, d.scope, true)
                         : cxxMatchArg(s, e, args[i], one, param)))
      return false;
    for (u32 j = 0; j < packs.n; j++) {
      if (!bound[packs[j]])
        return false;
      lists[j].packElems->push(got[packs[j]]);
    }
  }
  for (u32 j = 0; j < packs.n; j++) {
    if (const Vec<CxxTmplArg>* x = d.args[packs[j]].packElems; call && x && x->n > lists[j].packElems->n)
      return false;
    if (d.bound[packs[j]] && !cxxTmplArgEq(d.args[packs[j]], lists[j]))
      return false;
    d.bound[packs[j]] = true;
    d.args[packs[j]] = lists[j];
  }
  return packs.n;
}

bool CParser::cxxMatchArg(u32 s, u32 e, const CxxTmplArg& a, TmplDeduct& d, bool param) {
  i32 idx = e - s == 1 && toks[s].k == T_IDENT ? cxxFindTmplParam(toks[s].s, d.params) : -1;
  if (a.tmplEnt || !a.isType) {
    if (idx >= 0)
      return d.params[(u32)idx].isTmplTmpl == (a.tmplEnt != nullptr) && cxxBindParam(d, (u32)idx, a);
    if (a.tmplEnt) {
      Ent* te = cxxLookupInScope(d.scope, toks[s].s, false);
      return e - s == 1 && te && te->ctmpl == a.tmplEnt->ctmpl && te->atmpl == a.tmplEnt->atmpl;
    }
    i64 v = 0;
    u32 mark = cxxBindDeduced(d);
    bool ok = tryEvalNonTypePattern(s, d.scope, v) && v == a.val;
    leave(mark);
    return ok;
  }
  return cxxMatchType(s, e, full(a.ty, a.cnst, a.isRef, a.isRvalRef), d, false, param);
}

u32 CParser::cxxBindDeduced(const TmplDeduct& d) {
  u32 mark = enter();
  for (u32 i = 0; i < d.params.n; i++)
    if (d.bound[i])
      cxxBindTmplArg(d.params[i].name, d.args[i], d.params[i].loc);
  return mark;
}

bool CParser::cxxMatchType(u32 s, u32 e, Type* t, TmplDeduct& d, bool relax, bool param) {
  u32 ds = cxxDeclStart(s, e);
  t = cxxMatchDeclarator(ds, e, t, d, relax, param);
  return t && cxxMatchBase(s, ds, t, d, relax, param);
}

// t without what the declarator in [s, e) adds to the type of its specifiers, null
// where they differ. relax: t may gain cv ([temp.deduct.call]/4), param: t is what
// a parameter's type was adjusted to, until something is taken off
Type* CParser::cxxMatchDeclarator(u32 s, u32 e, Type* t, TmplDeduct& d, bool relax, bool& param) {
  struct Op {
    u16 k;
    u32 s, e;
    bool cnst, vol;
  };
  Vec<Op> ops;
  for (; s < e; s++) {
    u16 tk = toks[s].k;
    u8 kk = kwAt(s);
    if (tk == T_STAR || tk == T_AMP || tk == T_ANDAND) {
      ops.push(Op{tk, 0, 0, false, false});
    } else if (kk) {
      if (ops.n && kk == K_const)
        ops.back().cnst = true;
      else if (ops.n && kk == K_volatile)
        ops.back().vol = true;
    } else if (tk == T_IDENT || tk == C_DCOLON) {
      u32 c = skipQualified(s);
      if (c >= e || toks[c].k != T_STAR)
        break;
      ops.push(Op{C_DCOLON, s, c - 1, false, false});
      s = c;
    } else {
      break;
    }
  }
  if (s < e && cxxNested(s)) {
    u32 c = skipGroup(s);
    t = cxxMatchDeclarator(s + 1, c - 1, t, d, relax, param);
    s = c;
  } else if (s < e && toks[s].k == T_IDENT) {
    s++;
  }
  while (t && s < e && (toks[s].k == T_LBRACK || toks[s].k == T_LPAREN)) {
    u32 c = skipGroup(s);
    if (toks[s].k == T_LBRACK) {
      if (param && t->kind == Type::Ptr) {
        t = t->elem;
      } else {
        CxxTmplArg len;
        len.isType = false;
        len.valTy = tuintptr();
        if (t->kind != Type::Array)
          return nullptr;
        len.val = (i64)t->len;
        if (c == s + 2 ? t->len != 0 : !t->len || !cxxMatchArg(s + 1, c - 1, len, d, false))
          return nullptr;
        t = t->elem;
      }
      s = c;
    } else {
      if (param && t->kind == Type::Fn)
        t = fnTypeOf(t->unqual());
      if (!isFnType(t))
        return nullptr;
      Type* f = t->elem;
      Vec<Pair<u32, u32>> pats;
      Vec<CxxTmplArg> args;
      cxxSplitList(s + 1, c - 1, pats);
      if (pats.n == 1 && pats[0].second == pats[0].first + 1 && kwAt(pats[0].first) == K_void)
        pats.clear();
      bool dots = pats.n && pats.back().second == pats.back().first + 1 && toks[pats[pats.n - 1].first].k == T_ELLIPSIS;
      if (dots)
        pats.pop();
      for (Type* p : f->params)
        if (p != tdots) {
          args.push(CxxTmplArg());
          part(args.back(), p);
          args.back().isType = true;
        }
      u8 quals = 0;
      for (s = c; s < e; s++) {
        u8 kk = kwAt(s);
        if (kk == K_noexcept && s + 1 < e && toks[s + 1].k == T_LPAREN) {
          CxxTmplArg nx;
          nx.val = (f->id.quals & FQ_NOEXCEPT) != 0;
          nx.isType = false;
          nx.valTy = types.tbool;
          c = skipGroup(s + 1);
          if (!cxxMatchArg(s + 2, c - 1, nx, d, false))
            return nullptr;
          quals |= f->id.quals & FQ_NOEXCEPT;
          s = c - 1;
        } else {
          quals |= kk == K_const           ? FQ_CONST
                   : kk == K_volatile      ? FQ_VOLATILE
                   : kk == K_noexcept      ? FQ_NOEXCEPT
                   : toks[s].k == T_AMP    ? FQ_LREF
                   : toks[s].k == T_ANDAND ? FQ_RREF
                                           : 0;
        }
      }
      if (relax && (f->id.quals & FQ_NOEXCEPT))
        quals |= FQ_NOEXCEPT;
      relax = false;
      if (dots != variadic(f) || quals != f->id.quals || !cxxMatchArgs(pats, args, d, true))
        return nullptr;
      t = f->elem;
    }
    param = false;
  }
  for (u32 i = ops.n; t && i-- > 0; param = false) {
    const Op& o = ops[i];
    bool cnst = t->id.cnst, vol = t->vol;
    if (o.k == T_AMP || o.k == T_ANDAND) {
      if (t->id.ref != (o.k == T_AMP ? 1 : 2))
        return nullptr;
      t = t->elem;
      continue;
    }
    if (!param && ((o.cnst != cnst && (cnst || !relax)) || (o.vol != vol && (vol || !relax))))
      return nullptr;
    if (o.k == C_DCOLON) {
      const MemberPtrInfo* mi = findMemberPtr(t);
      bool top = false;
      if (!mi || !mi->cls || !cxxMatchBase(o.s, o.e, mi->cls->ty, d, false, top))
        return nullptr;
      t = mi->elem;
    } else if (t->kind == Type::Fn) {
      t = fnTypeOf(t->unqual());
    } else if (t->kind == Type::Ptr && !t->id.ref && !isNullptr(t)) {
      t = t->elem;
    } else {
      return nullptr;
    }
  }
  return t;
}

// t against the specifiers in [s, e)
bool CParser::cxxMatchBase(u32 s, u32 e, Type* t, TmplDeduct& d, bool relax, bool param) {
  u32 from = s;
  Type* all = t;
  bool cnst = false, vol = false;
  for (;; s++) {
    u8 kk = kwAt(s);
    if (s >= e || (kk != K_const && kk != K_volatile && kk != K_typename && kk != K_struct && kk != K_class))
      break;
    cnst |= kk == K_const;
    vol |= kk == K_volatile;
  }
  for (; e > s && (kwAt(e - 1) == K_const || kwAt(e - 1) == K_volatile); e--)
    (kwAt(e - 1) == K_const ? cnst : vol) = true;
  if (s >= e)
    return false;
  if (!relax && !param && ((cnst && !t->isConst()) || (vol && !t->vol)))
    return false;
  if (vol && t->vol)
    t = full(t->unqual(), t->isConst());
  if (cnst)
    t = types.unconst(t);
  if (e - s == 1 && toks[s].k == T_IDENT)
    if (i32 i = cxxFindTmplParam(toks[s].s, d.params); i >= 0 && d.params[(u32)i].isType) {
      CxxTmplArg a;
      a.isType = true;
      part(a, t);
      return cxxBindParam(d, (u32)i, a);
    }
  // [::] [ns::]* Tmpl < A1, A2, ... >
  u32 i = s;
  CxxScope* qsc = nullptr;
  if (toks[i].k == C_DCOLON) {
    qsc = globalNs;
    i++;
  }
  for (; i + 1 < e && toks[i].k == T_IDENT && toks[i + 1].k == C_DCOLON; i += 2) {
    if (qsc) {
      qsc = cxxLookupScopeIn(qsc, toks[i].s);
    } else {
      for (CxxScope* sc = d.scope; sc && !qsc; sc = sc->parent)
        qsc = cxxLookupScopeIn(sc, toks[i].s);
      if (!qsc)
        qsc = cxxLookupScope(toks[i].s);
    }
    if (!qsc)
      break;
  }
  if (i + 1 < e && toks[i].k == T_IDENT && toks[i + 1].k == T_LT && skipAngleBrackets(i + 1) >= e) {
    i32 tt = qsc ? -1 : cxxFindTmplParam(toks[i].s, d.params);
    if (tt >= 0 && !d.params[(u32)tt].isTmplTmpl)
      tt = -1;
    Ent* te = nullptr;
    if (tt < 0) {
      for (CxxScope* sc = qsc ? qsc : d.scope; sc && !te; sc = qsc ? nullptr : sc->parent) {
        te = cxxLookupInScope(sc, toks[i].s, false);
        if (!te || (te->k != Ent::AliasTmpl && !entAsClassTmpl(te)))
          te = cxxLookupInScope(sc, toks[i].s, true);
      }
      if (!te && !qsc)
        te = cxxLookupName(toks[i].s);
    }
    CxxClassTmpl* ct = te ? entAsClassTmpl(te) : nullptr;
    Vec<Pair<u32, u32>> pats;
    cxxSplitAngleArgs(i + 1, pats);
    if (!ct && te && te->k == Ent::AliasTmpl) {
      // [temp.alias]/2: what the alias stands for, its parameters deduced first
      CxxAliasTmpl* at_ = te->atmpl;
      Vec<bool> bound;
      Vec<CxxTmplArg> args;
      bound.resize(at_->params.n);
      args.resize(at_->params.n);
      TmplDeduct ad{at_->params, bound, args, at_->scope};
      u32 rhs = at_->rhsTok;
      while (rhs < toks.n && toks[rhs].k != T_SEMI)
        rhs++;
      if (!cxxMatchType(at_->rhsTok, rhs, t, ad, relax, param))
        return false;
      bool deduced = true;
      for (u32 k = 0; k < at_->params.n && k < pats.n; k++) {
        if (at_->params[k].isPack && bound[k]) {
          Vec<Pair<u32, u32>> rest;
          for (u32 r = k; r < pats.n; r++)
            rest.push(pats[r]);
          if (!cxxMatchArgs(rest, *args[k].packElems, d, false))
            return false;
          break;
        }
        deduced &= bound[k];
        if (bound[k] && !cxxMatchArg(pats[k].first, pats[k].second, args[k], d, false))
          return false;
      }
      if (deduced || relax)
        return true;
    } else if (ct || tt >= 0) {
      if (t->kind != Type::Struct || (t->isConst() && !relax && !param))
        return false;
      Vec<CStruct*> cands;
      cands.push((CStruct*)t->sd);
      if (CStruct* cs = cands[0]; relax && ct && cs->tmpl != ct && cs->state != 2 &&
                                  (cs->deferredBodyTok || (cs->tmpl && (cs->tmpl->hasBody || cs->tmpl->specs.n))))
        needComplete(t, toks[s].loc);
      // [temp.deduct.call]/4.3: or a base class of an argument
      for (u32 c = 0; relax && ct && c < cands.n && cands[0]->tmpl != ct; c++)
        for (const CStruct::BaseSub& bs : cands[c]->cxxBases)
          cands.push(bs.base);
      for (CStruct* cs : cands) {
        if (!cs->tmpl || (ct && cs->tmpl != ct))
          continue;
        Vec<bool> bound;
        Vec<CxxTmplArg> args, given;
        for (u32 k = 0; k < d.bound.n; k++) {
          bound.push(d.bound[k]);
          args.push(d.args[k]);
        }
        TmplDeduct one{d.params, bound, args, d.scope};
        if (tt >= 0) {
          CxxTmplArg a;
          a.isType = true;
          a.tmplEnt = A.make<Ent>();
          a.tmplEnt->k = Ent::ClassTmpl;
          a.tmplEnt->ctmpl = cs->tmpl;
          if (!cxxBindParam(one, (u32)tt, a))
            continue;
        }
        bool expand = pats.n && cxxPackEnd(pats[pats.n - 1].first, pats[pats.n - 1].second), ok = true;
        for (u32 k = 0; k < cs->tmplArgs.n && (expand || k < pats.n); k++)
          given.push(cs->tmplArgs[k]);
        // arguments left out are the default ones
        for (u32 k = given.n; ok && k < cs->tmplArgs.n; k++) {
          Vec<CxxTmplArg> prev;
          for (u32 j = 0; j < k; j++)
            prev.push(cs->tmplArgs[j]);
          ok = k < cs->tmpl->params.n && cs->tmpl->params[k].defStart &&
               cxxTmplArgEq(cxxEvalTmplDefault(cs->tmpl->params[k], cs->tmpl->params, prev, cs->tmpl->scope),
                            cs->tmplArgs[k]);
        }
        if (!ok || !cxxMatchArgs(pats, given, one, false))
          continue;
        for (u32 k = 0; k < d.bound.n; k++) {
          d.bound[k] = bound[k];
          d.args[k] = args[k];
        }
        return true;
      }
      return false;
    }
  }
  // an argument may be converted to a type that takes no part in the deduction
  if (relax)
    return true;
  // [temp.deduct.type]/5: T:: in front of a name is not deduced
  for (u32 q = s, last = e; q < e; q++)
    if (i32 pi = toks[q].k == T_IDENT ? cxxFindTmplParam(toks[q].s, d.params) : -1; pi >= 0 && !d.bound[(u32)pi]) {
      while (last > q && toks[last - 1].k != C_DCOLON)
        last--;
      return last > q;
    }
  u32 mark = cxxBindDeduced(d);
  Type* c = nullptr;
  bool cRef = false, cConst = false, cRval = false;
  bool ok = sfinaeTypeName(from, d.scope, &c, &cRef, &cConst, &cRval, true);
  leave(mark);
  if (!ok || !c)
    return false;
  if (param && !cRef)
    return (c->kind == Type::Array ? types.ptr(full(c, cConst)->elem) : isFnType(c) ? c->elem
                                                                                    : c->unqual()) == all->unqual();
  return full(c, cConst, cRef, cRval) == all;
}

bool CParser::cxxMatchPattern(u32 s, u32 e, CxxTmplArg actual, const Vec<CxxTmplParam>& tparams, Vec<bool>& bound,
                              Vec<CxxTmplArg>& deduced, CxxScope* scope, bool isFuncParam) {
  TmplDeduct d{tparams, bound, deduced, scope};
  if (s >= e)
    return false;
  if (!isFuncParam)
    return cxxMatchArg(s, e, actual, d, false);
  if (u32 def = cxxFindTop(T_ASSIGN, s, e); def < e)
    e = def;
  // an overloaded function: its parameter takes no part in the deduction
  if (actual.ty->kind == Type::Void && !actual.ty->elem)
    return true;
  u32 ds = cxxDeclStart(s, e), ref = cxxDeclRef(ds, e);
  Type* t = full(actual.ty->unqual(), actual.cnst);
  if (!ref) {
    // [temp.deduct.call]/2: decayed, without cv at the top
    t = actual.ty->kind == Type::Array ? types.ptr(t->elem) : isFnType(actual.ty) ? actual.ty->elem
                                                                                  : actual.ty->unqual();
    return cxxMatchType(s, e, t, d, true, true);
  }
  if (actual.ty->vol)
    t = full(actual.ty, actual.cnst);
  if (u32 c = ds; t->kind == Type::Fn) {
    while (c < e && toks[c].k != T_LPAREN)
      c++;
    if (c < e && cxxNested(c) && skipGroup(c) < e && toks[skipGroup(c)].k == T_LPAREN)
      t = fnTypeOf(t);
  }
  i32 idx = ref == 2 && ds == s + 1 && toks[ds].k == T_ANDAND ? cxxFindTmplParam(toks[s].s, tparams) : -1;
  if (idx >= 0 && actual.isRef && tparams[(u32)idx].isType) {
    // a forwarding reference to an lvalue
    actual.isRvalRef = false;
    return cxxBindParam(d, (u32)idx, actual);
  }
  return cxxMatchType(s, e, types.ref(t, ref == 2), d, true, false);
}

// an operand of the type a, std::declval<a>()
Expr* CParser::cxxDeclval(const CxxTmplArg& a, const Loc& l) {
  Expr* e = mk(a.isRef ? EK::Deref : EK::Call, a.ty->unqual(), l);
  if (a.ty->vol)
    e->ty = a.ty;
  if (isFnType(e->ty) && a.isRef) {
    e->k = EK::Name;
    e->ty = e->ty->elem;
  } else if (a.isRef) {
    e->a = mk(EK::Null, types.ptr(e->ty), l);
  }
  e->cXval = a.isRvalRef;
  e->cConst = a.cnst;
  return e;
}

// [meta.rel], [meta.unary.prop]: 'to x = from;', or 'to x(args...);' where direct
bool CParser::cxxConstructible(const CxxTmplArg& to, const Vec<Expr*>& args, bool direct) {
  auto isVoid = [](const CxxTmplArg& a) { return !a.isRef && a.ty->kind == Type::Void && !a.ty->elem; };
  if (isVoid(to))
    return false;
  Vec<bool> lv, cs;
  for (Expr* a : args) {
    if (a->ty->kind == Type::Void && !a->ty->elem)
      return false;
    lv.push(isLval(a));
    cs.push((bool)a->cConst);
  }
  CStruct* c = !to.isRef && to.ty->kind == Type::Struct ? (CStruct*)to.ty->sd : nullptr;
  if (!to.isRef && (isFnType(to.ty) || (to.ty->kind == Type::Array && (args.n || !to.ty->len))))
    return false;
  if (c) {
    Loc l = args.n ? args[0]->loc : loc();
    if (c->state != 2 && (c->deferredBodyTok || (c->tmpl && (c->tmpl->hasBody || c->tmpl->specs.n))) && !c->instantiating)
      needComplete(to.ty, l);
    if (c->isAbstract || (c->dtorFn && c->dtorFn->isDeleted))
      return false;
    if (args.n == 1 && args[0]->ty->kind == Type::Struct &&
        isBaseOf(c, (CStruct*)args[0]->ty->sd)) {
      CxxFunc* f = !lv[0] && !cs[0] && c->moveCtor ? c->moveCtor : c->copyCtor;
      return !f || !f->isDeleted;
    }
    if (args.n == 1 && args[0]->ty->kind == Type::Struct && cxxHasConvOp((CStruct*)args[0]->ty->sd, to.ty, direct))
      return true;
    if (!args.n && !c->hasUserCtor)
      return !c->defCtor || !c->defCtor->isDeleted;
    if (!direct)
      return cxxHasConvCtor(c, args[0], lv[0], cs[0], false);
    Vec<CxxTmplArg> none;
    CxxFunc* f = cxxResolveCall(c->ctors, c->ctorTmpls, none, false, args, lv, cs, l, S(c->name), true);
    return f && !f->isDeleted;
  }
  if (args.n != 1)
    return !args.n && !to.isRef;
  if (direct && args[0]->ty->kind == Type::Struct && cxxHasConvOp((CStruct*)args[0]->ty->sd, to.ty, true))
    return true;
  CxxParam p;
  p.ty = to.ty;
  p.isRef = to.isRef;
  p.isRvalRef = to.isRvalRef;
  p.isConst = to.cnst;
  return cxxRankArg(args[0], lv[0], cs[0], p) >= 0 ||
         (direct && !to.isRef && to.ty->kind == Type::Bool && isNullptr(args[0]->ty));
}

Expr* CParser::cxxEvalTypeTrait(std::string_view tr, const Loc& l) {
  at++;  // consume trait name
  expect(T_LPAREN);
  Vec<CxxTmplArg> targs;
  do {
    Ent* pe = k() == T_IDENT && !key() && k(1) == T_ELLIPSIS ? cxxLookupName(peek().s) : nullptr;
    if (pe && pe->k == Ent::Pack) {
      at += 2;
      if (pe->packElems)
        for (const CxxTmplArg& a : *pe->packElems)
          targs.push(a);
      continue;
    }
    targs.push(typeArg());
    accept(T_ELLIPSIS);
  } while (accept(T_COMMA));
  expect(T_RPAREN);
  if (!targs.n)
    cError(l, "%.*s needs a type", (int)tr.size(), tr.data());
  const CxxTmplArg &a0 = targs[0], *a1 = targs.n > 1 ? &targs[1] : nullptr;
  const bool isRef = a0.isRef, isRef2 = a1 && a1->isRef;
  Type *ty = a0.ty, *ty2 = a1 ? a1->ty : nullptr, *p = ty->unqual();
  CStruct* cs = p->kind == Type::Struct && !findMemberPtr(p) ? (CStruct*)p->sd : nullptr;
  bool res = false;
  if (tr == "__is_same" || tr == "__is_same_as")
    res = a1 && cxxTmplArgEq(a0, *a1);
  else if (tr == "__is_base_of") {
    if (!isRef && !isRef2 && cs && ty2 && ty2->plain()->kind == Type::Struct) {
      auto tryComplete = [&](CStruct* s) {
        if (s->state == 2 || s->instantiating)
          return;
        if (s->deferredBodyTok)
          needComplete(s->ty, l);
        else if (s->tmpl && (s->tmpl->hasBody || s->tmpl->specs.n)) {
          Vec<CxxTmplArg> ta;
          for (const CxxTmplArg& a : s->tmplArgs)
            ta.push(a);
          instantiateClassTmpl(s->tmpl, ta, l);
        }
      };
      tryComplete(cs);
      tryComplete((CStruct*)ty2->plain()->sd);
      res = isBaseOf(cs, (CStruct*)ty2->plain()->sd);
    }
  } else if (tr == "__is_class")
    res = !isRef && cs && !cs->isUnion;
  else if (tr == "__is_union")
    res = !isRef && cs && cs->isUnion;
  else if (tr == "__is_enum")
    res = !isRef && p->ed != nullptr;
  else if (tr == "__is_empty")
    res = !isRef && cs && !cs->isUnion && !cs->isPolymorphic && !cs->fields.n;
  else if (tr == "__is_polymorphic")
    res = !isRef && cs && cs->isPolymorphic;
  else if (tr == "__is_abstract")
    res = !isRef && cs && cs->isAbstract;
  else if (tr == "__is_final")
    res = !isRef && cs && cs->isFinal;
  else if (tr == "__has_virtual_destructor")
    res = !isRef && cs && cs->dtorFn && cs->dtorFn->isVirtual;
  else if (tr == "__is_trivially_copyable" || tr == "__has_trivial_copy")
    res = !isRef && cxxIsTriviallyCopyable(ty);
  else if (tr == "__is_trivially_destructible" || tr == "__has_trivial_destructor")
    res = isRef || cxxIsTriviallyDestructible(ty);
  else if (tr == "__is_trivially_constructible" || tr == "__has_trivial_constructor")
    res = !isRef && cxxIsTriviallyConstructible(ty);
  else if (tr == "__is_trivially_assignable" || tr == "__has_trivial_assign")
    res = !isRef && cxxIsTriviallyCopyable(ty);
  else if (tr == "__is_trivial" || tr == "__is_pod" || tr == "__is_literal_type")
    res = !isRef && cxxIsTriviallyCopyable(ty) && cxxIsTriviallyConstructible(ty);
  else if (tr == "__is_standard_layout")
    res = !isRef && (!cs || !cs->isPolymorphic);
  else if (tr == "__is_aggregate")
    res = !isRef && (p->kind == Type::Array || (cs && !cs->hasUserCtor && !cs->isPolymorphic));
  else if (tr == "__has_unique_object_representations")
    res = !isRef && (p->kind == Type::Int || p->kind == Type::Bool || p->kind == Type::Ptr);
  else if (tr == "__is_constructible" || tr == "__is_nothrow_constructible") {
    Vec<Expr*> args;
    for (u32 i = 1; i < targs.n; i++)
      args.push(cxxDeclval(targs[i], l));
    res = cxxConstructible(a0, args, true);
  } else if (tr == "__is_assignable" || tr == "__is_nothrow_assignable") {
    Expr* v = cxxDeclval(*a1, l);
    CxxTmplArg to;
    to.isType = true;
    to.ty = p;
    Vec<Expr*> args;
    args.push(v);
    if (cs) {
      if (cs->state != 2 && cs->tmpl && (cs->tmpl->hasBody || cs->tmpl->specs.n) && !cs->instantiating)
        needComplete(ty, l);
      Vec<CxxFunc*> mcands;
      Vec<CxxFuncTmpl*> mftmpls;
      cxxCollectMethods(cs, strtab.intern("operator="), mcands, &mftmpls);
      if (mcands.n || mftmpls.n) {
        Vec<bool> lv, csv;
        lv.push(isLval(v));
        csv.push((bool)v->cConst);
        Vec<CxxTmplArg> noExpl;
        CxxFunc* cf = cxxResolveCall(mcands, mftmpls, noExpl, false, args, lv, csv, l, "operator=", true, a0.cnst);
        res = cf && !cf->isDeleted;
      } else {
        res = !a0.cnst && cxxConstructible(to, args, false);
        for (const Member_& mb : cs->members)
          res &= isSynthMember(mb.name) || !(mb.isConst || mb.isRef);
      }
    } else {
      res = isRef && !a0.isRvalRef && !a0.cnst && cxxConstructible(to, args, false);
    }
  } else if (tr == "__is_convertible") {
    auto isVoid = [](const CxxTmplArg& a) { return !a.isRef && a.ty->kind == Type::Void && !a.ty->elem; };
    Vec<Expr*> args;
    args.push(cxxDeclval(a0, l));
    res = a1 && (isVoid(*a1) ? isVoid(a0) : cxxConstructible(*a1, args, false));
  }
  return num(res ? 1 : 0, types.tbool, l);
}

Ent* CParser::instantiateAliasTmpl(CxxAliasTmpl* at_, Vec<CxxTmplArg>& args, const Loc& l) {
  bool hasPack = at_->params.n && at_->params[at_->params.n - 1].isPack;
  if (!hasPack && args.n > at_->params.n)
    cError(l, "too many template arguments for alias template '%s'", S(at_->name));
  while (args.n < at_->params.n && !at_->params[args.n].isPack) {
    const CxxTmplParam& p = at_->params[args.n];
    if (!p.defStart)
      cError(l, "too few template arguments for alias template '%s'", S(at_->name));
    args.push(cxxEvalTmplDefault(p, at_->params, args, at_->scope));
  }
  TokPos savedPos = savePos();
  CxxScope* savedNs = curNs;
  CStruct* savedCls = curClass;
  curNs = at_->scope;
  curClass = at_->scope && at_->scope->isClass ? at_->scope->cls : nullptr;
  u32 mark = enter();
  for (u32 i = 0; i < at_->params.n; i++) {
    if (at_->params[i].isPack) {
      CxxTmplArg pk;
      pk.isType = at_->params[i].isType;
      pk.isPack = true;
      pk.packElems = A.make<Vec<CxxTmplArg>>();
      for (u32 j = i; j < args.n; j++)
        pk.packElems->push(args[j]);
      cxxBindTmplArg(at_->params[i].name, pk, at_->loc);
    } else {
      cxxBindTmplArg(at_->params[i].name, args[i], at_->loc);
    }
  }
  if (at_->reqTok && !cxxEvalRequiresClause(at_->reqTok, at_->scope, nullptr, nullptr, at_->loc)) {
    leave(mark);
    curClass = savedCls;
    curNs = savedNs;
    restorePos(savedPos);
    cError(l, "constraints not satisfied for alias template '%s'", S(at_->name));
  }
  at = at_->rhsTok;
  pendingGt = false;
  inTmplArg = false;
  bool isRef = false, isCnst = false, isRval = false;
  Type* ty = typeName_(nullptr, &isRef, &isCnst, &isRval);
  leave(mark);
  curClass = savedCls;
  curNs = savedNs;
  restorePos(savedPos);
  Ent* e = A.make<Ent>();
  e->k = Ent::Typedef;
  e->ty = ty;
  e->cnst = isCnst;
  e->isRef = isRef;
  e->isRvalRef = isRval;
  e->loc = l;
  return e;
}

bool CParser::cxxCheckParamConcepts(const Vec<CxxTmplParam>& params, const Vec<CxxTmplArg>& deduced, CxxScope* scope,
                                    const Loc& l, CStruct* ownerCls) {
  bool any = false;
  for (u32 i = 0; i < params.n && i < deduced.n; i++)
    if (params[i].conceptTmpl)
      any = true;
  if (!any)
    return true;
  TokPos sv = savePos();
  CxxScope* savedNs = curNs;
  CStruct* savedCls = curClass;
  curNs = scope;
  curClass = ownerCls ? ownerCls : (scope && scope->isClass ? scope->cls : nullptr);
  u32 mark = enter();
  if (curClass && curClass->tmplBindings.n)
    for (const auto& b : curClass->tmplBindings)
      cxxBindTmplArg(b.first, b.second, curClass->loc);
  for (u32 i = 0; i < params.n && i < deduced.n; i++)
    cxxBindTmplArg(params[i].name, deduced[i], l);
  bool ok = true;
  auto checkOne = [&](const CxxTmplParam& tp, const CxxTmplArg& arg) -> bool {
    Vec<CxxTmplArg> cargs;
    cargs.push(arg);
    if (tp.conceptArgsStart) {
      at = tp.conceptArgsStart;
      pendingGt = false;
      Vec<CxxTmplArg> extra;
      parseTemplateArgs(extra, &tp.conceptTmpl->params);
      for (const CxxTmplArg& x : extra)
        cargs.push(x);
    }
    Ent* cr = instantiateVarTmpl(tp.conceptTmpl, cargs, l);
    return cr && cr->k == Ent::Enum && cr->val != 0;
  };
  for (u32 i = 0; i < params.n && i < deduced.n && ok; i++) {
    if (!params[i].conceptTmpl)
      continue;
    if (deduced[i].isPack) {
      if (deduced[i].packElems)
        for (const CxxTmplArg& pe : *deduced[i].packElems)
          if (!checkOne(params[i], pe)) {
            ok = false;
            break;
          }
    } else if (!checkOne(params[i], deduced[i])) {
      ok = false;
    }
  }
  leave(mark);
  curNs = savedNs;
  curClass = savedCls;
  restorePos(sv);
  return ok;
}

Ent* CParser::instantiateVarTmpl(CxxVarTmpl* vt, Vec<CxxTmplArg>& args, const Loc& l) {
  bool hasPack = vt->params.n && vt->params[vt->params.n - 1].isPack;
  if (!hasPack && args.n > vt->params.n)
    cError(l, "too many template arguments for variable template '%s'", S(vt->name));
  while (args.n < vt->params.n && !vt->params[args.n].isPack) {
    const CxxTmplParam& p = vt->params[args.n];
    if (!p.defStart)
      cError(l, "too few template arguments for variable template '%s'", S(vt->name));
    args.push(cxxEvalTmplDefault(p, vt->params, args, vt->scope));
  }
  Sym key = mangleTmplArgs(args);
  if (Ent* cached = vt->instMap.find(key))
    return cached;
  for (const auto& act : activeVarTmpls)
    if (act.first == vt && act.second == key) {
      Ent* e = A.make<Ent>();
      e->k = Ent::Enum;
      e->ty = types.tbool;
      e->val = 0;
      e->loc = l;
      return e;
    }
  activeVarTmpls.push(makePair(vt, key));
  struct VarTmplGuard {
    Vec<Pair<CxxVarTmpl*, Sym>>& v;
    ~VarTmplGuard() { v.pop(); }
  } vtGuard{activeVarTmpls};
  TokPos savedPos = savePos();
  CxxScope* savedNs = curNs;
  CStruct* savedCls = curClass;
  curNs = vt->scope;
  curClass = vt->scope && vt->scope->isClass ? vt->scope->cls : nullptr;
  // Match full specializations first (cached), then partial specializations of variable templates
  CxxVarSpec* chosenSpec = nullptr;
  Vec<Pair<Sym, CxxTmplArg>> chosenBindings;
  for (CxxVarSpec* vsp : vt->specs) {
    if (vsp->params.n != 0)
      continue;
    if (!vsp->fullSpecKey) {
      TokPos saved = savePos();
      at = vsp->specArgsStart;
      pendingGt = false;
      Vec<CxxTmplArg> spArgs;
      parseTemplateArgs(spArgs, &vt->params);
      restorePos(saved);
      while (spArgs.n < vt->params.n && vt->params[spArgs.n].defStart)
        spArgs.push(cxxEvalTmplDefault(vt->params[spArgs.n], vt->params, spArgs, vt->scope));
      vsp->fullSpecKey = mangleTmplArgs(spArgs);
    }
    if (vsp->fullSpecKey == key) {
      chosenSpec = vsp;
      break;
    }
  }
  for (CxxVarSpec* vsp : vt->specs) {
    if (chosenSpec || vsp->params.n == 0)
      continue;
    Vec<Pair<u32, u32>> patArgs;
    cxxSplitAngleArgs(vsp->specArgsStart, patArgs);
    if (patArgs.n != args.n)
      continue;
    Vec<bool> bound;
    Vec<CxxTmplArg> deduced;
    bound.resize(vsp->params.n);
    deduced.resize(vsp->params.n);
    bool matched = true;
    for (u32 i = 0; i < patArgs.n; i++)
      if (!cxxMatchPattern(patArgs[i].first, patArgs[i].second, args[i], vsp->params, bound, deduced, vt->scope, false)) {
        matched = false;
        break;
      }
    if (!matched)
      continue;
    for (u32 i = 0; i < vsp->params.n; i++)
      if (!bound[i]) {
        matched = false;
        break;
      }
    if (matched && !cxxCheckParamConcepts(vsp->params, deduced, vt->scope, l))
      matched = false;
    if (matched) {
      chosenSpec = vsp;
      chosenBindings.clear();
      for (u32 i = 0; i < vsp->params.n; i++)
        chosenBindings.push(makePair(vsp->params[i].name, deduced[i]));
      break;
    }
  }
  u32 mark = enter();
  if (curClass && curClass->tmplBindings.n)
    for (const auto& b : curClass->tmplBindings)
      cxxBindTmplArg(b.first, b.second, curClass->loc);
  if (chosenSpec) {
    for (const auto& b : chosenBindings)
      cxxBindTmplArg(b.first, b.second, chosenSpec->loc);
  } else {
    u32 fixedN = hasPack ? vt->params.n - 1 : vt->params.n;
    for (u32 i = 0; i < fixedN; i++)
      cxxBindTmplArg(vt->params[i].name, args[i], vt->loc);
    if (hasPack) {
      CxxTmplArg pk;
      pk.isPack = true;
      pk.packElems = A.make<Vec<CxxTmplArg>>();
      for (u32 i = fixedN; i < args.n; i++)
        pk.packElems->push(args[i]);
      cxxBindTmplArg(vt->params[fixedN].name, pk, vt->loc);
    }
  }
  Spec sp;
  if (vt->typeTok) {
    at = vt->typeTok;
    pendingGt = false;
    inTmplArg = false;
    specifiers(sp);
  } else {
    sp.ty = types.tbool;
    sp.isConstexpr = true;
    sp.cnst = true;
  }
  u32 itok = chosenSpec ? chosenSpec->initTok : vt->initTok;
  Expr* iv = nullptr;
  if (itok) {
    at = itok;
    pendingGt = false;
    inTmplArg = false;
    if (!vt->typeTok) {
      // C++20 concept: substitution failure evaluates to false
      u32 savedParseDepth = parseDepth;
      u32 savedDepth = depth;
      u32 savedBlockUsedNs = blockUsedNs.n;
      u32 instMark = sfinaeInsts.n;
      u32 savedUneval = unevalDepth;
      u32 smark = enter();
      jmp_buf jb;
      jmp_buf* prevJmp = cSfinaeJmp;
      cSfinaeJmp = &jb;
      volatile bool ok = false;
      if (setjmp(jb) == 0) {
        iv = fold(assignment());
        ok = true;
      }
      cSfinaeJmp = prevJmp;
      unevalDepth = savedUneval;
      parseDepth = savedParseDepth;
      if (!ok) {
        rollbackSfinaeInsts(instMark);
        iv = num(0, types.tbool, l);
      } else {
        sfinaeInsts.resize(instMark);
      }
      leave(smark);
      depth = savedDepth;
      blockUsedNs.resize(savedBlockUsedNs);
    } else if (accept(T_LBRACE)) {
      iv = k() == T_RBRACE ? zero(sp.ty, l) : fold(assignment());
      expect(T_RBRACE);
    } else {
      iv = fold(assignment());
    }
  } else {
    iv = zero(sp.ty, l);
  }
  leave(mark);
  curClass = savedCls;
  curNs = savedNs;
  restorePos(savedPos);
  Ent* e = A.make<Ent>();
  if ((sp.cnst || sp.isConstexpr) && iv->k == EK::Int) {
    e->k = Ent::Enum;
    e->ty = sp.ty;
    e->val = (i64)iv->ival;
    e->loc = l;
  } else {
    StrBuf nm;
    nm.put("_Z");
    if (vt->scope && vt->scope != globalNs) {
      nm.put('N');
      mangleScopeChain(nm, vt->scope);
      mangleNamePart(nm, S(vt->name));
      nm.put(S(key)).put('E');
    } else {
      mangleNamePart(nm, S(vt->name));
      nm.put(S(key));
    }
    Var* gv = global(nm.intern(), sp.ty, l);
    gv->pub = false;
    gv->mut = !(sp.cnst || sp.isConstexpr);
    Expr* civ = constant(iv);
    if ((sp.cnst || sp.isConstexpr) &&
        (civ->k == EK::Int || civ->k == EK::Float || civ->k == EK::StructLit || civ->k == EK::ArrayLit))
      gv->value = civ;
    addGlobal(gv, civ);
    e->k = Ent::Var_;
    e->ty = sp.ty;
    e->cnst = sp.cnst || sp.isConstexpr;
    e->var = gv;
    e->loc = l;
  }
  vt->addInst(key, e);
  return e;
}

void CParser::cxxReplayOutOfLineMember(CxxOutOfLineMember* om, CStruct* inst) {
  if (om->isPartialSpec != inst->isTmplSpec)
    return;
  Vec<CxxTmplArg> boundArgs;
  if (om->isPartialSpec) {
    Vec<Pair<u32, u32>> patArgs;
    cxxSplitAngleArgs(om->specArgsStart, patArgs);
    if (patArgs.n != inst->tmplArgs.n)
      return;
    Vec<bool> bound;
    bound.resize(om->params.n);
    for (u32 i = 0; i < bound.n; i++)
      bound[i] = false;
    boundArgs.resize(om->params.n);
    for (u32 i = 0; i < patArgs.n; i++)
      if (!cxxMatchPattern(patArgs[i].first, patArgs[i].second, inst->tmplArgs[i], om->params, bound, boundArgs,
                           om->scope, false))
        return;
    for (u32 i = 0; i < bound.n; i++)
      if (!bound[i])
        return;
  } else {
    if (om->params.n != inst->tmplArgs.n)
      return;
    for (u32 i = 0; i < inst->tmplArgs.n; i++)
      boundArgs.push(inst->tmplArgs[i]);
  }
  SavedFnState sv(*this, true, true);
  bool savedReplay = inOutOfLineReplay;
  CStruct* savedReplayClass = replayClass;
  inOutOfLineReplay = true;
  replayClass = inst;
  curNs = om->scope;

  u32 mark = enter();
  for (u32 i = 0; i < om->params.n && i < boundArgs.n; i++)
    cxxBindTmplArg(om->params[i].name, boundArgs[i], om->params[i].loc);
  at = om->startTok;
  declaration(nullptr);
  leave(mark);
  inOutOfLineReplay = savedReplay;
  replayClass = savedReplayClass;
}

bool CParser::cxxEvalRequiresClause(u32 reqTok, CxxScope* sc, const Vec<CxxTmplParam>* params,
                                    const Vec<CxxTmplArg>* args, const Loc& l) {
  TokPos savedP = savePos();
  CxxScope* savedNs = curNs;
  CStruct* savedCls = curClass;
  Func* savedFn = fn;
  CxxFunc* savedCxxFn = curCxxFn;
  Var* savedThis = thisVar;
  bool savedThisConst = thisConst;
  u32 savedFnBaseDepth = fnBaseDepth;
  curNs = sc;
  u32 savedParseDepth = parseDepth;
  u32 savedBlockUsedNs = blockUsedNs.n;
  u32 savedUneval = unevalDepth;
  u32 instMark = sfinaeInsts.n;
  u32 smark = enter();
  u32 enterDepth = depth;
  if (params && args)
    for (u32 i = 0; i < params->n && i < args->n; i++)
      cxxBindTmplArg((*params)[i].name, (*args)[i], l);
  jmp_buf jb;
  jmp_buf* prevJmp = cSfinaeJmp;
  cSfinaeJmp = &jb;
  volatile bool reqOk = false;
  if (setjmp(jb) == 0) {
    at = reqTok;
    pendingGt = false;
    inTmplArg = false;
    reqOk = constInt("requires clause") != 0;
  }
  cSfinaeJmp = prevJmp;
  curClass = savedCls;
  fn = savedFn;
  curCxxFn = savedCxxFn;
  thisVar = savedThis;
  thisConst = savedThisConst;
  fnBaseDepth = savedFnBaseDepth;
  unevalDepth = savedUneval;
  parseDepth = savedParseDepth;
  if (!reqOk) {
    rollbackSfinaeInsts(instMark);
    depth = enterDepth;
    blockUsedNs.resize(savedBlockUsedNs);
  } else {
    sfinaeInsts.resize(instMark);
  }
  leave(smark);
  curNs = savedNs;
  restorePos(savedP);
  return reqOk;
}

CStruct* CParser::instantiateClassTmpl(CxxClassTmpl* ct, Vec<CxxTmplArg>& args, const Loc& l, bool fwdOnly) {
  bool hasPack = ct->params.n && ct->params[ct->params.n - 1].isPack;
  if (!hasPack && args.n > ct->params.n)
    cError(l, "too many template arguments for class template '%s'", S(ct->name));
  while (args.n < ct->params.n && !ct->params[args.n].isPack) {
    const CxxTmplParam& p = ct->params[args.n];
    if (!p.defStart)
      cError(l, "too few template arguments for class template '%s'", S(ct->name));
    args.push(cxxEvalTmplDefault(p, ct->params, args, ct->scope));
  }
  Sym key = mangleTmplArgs(args);
  CStruct* existing = ct->instMap.find(key);
  if (existing && (fwdOnly || complete(existing->ty) || existing->instantiating))
    return existing;

  // Match specializations: full specializations first, then partial specializations
  CxxClassSpec* chosenSpec = nullptr;
  Vec<Pair<Sym, CxxTmplArg>> chosenBindings;
  for (CxxClassSpec* sp : ct->specs) {
    if (sp->params.n != 0)
      continue;
    if (!sp->fullSpecKey) {
      TokPos saved = savePos();
      CxxScope* savedNs = curNs;
      curNs = ct->scope;
      at = sp->specArgsStart;
      pendingGt = false;
      Vec<CxxTmplArg> spArgs;
      parseTemplateArgs(spArgs, &ct->params);
      curNs = savedNs;
      restorePos(saved);
      while (spArgs.n < ct->params.n && ct->params[spArgs.n].defStart)
        spArgs.push(cxxEvalTmplDefault(ct->params[spArgs.n], ct->params, spArgs, ct->scope));
      sp->fullSpecKey = mangleTmplArgs(spArgs);
    }
    if (sp->fullSpecKey == key) {
      chosenSpec = sp;
      break;
    }
  }
  if (!chosenSpec) {
    i32 bestScore = -1;
    for (CxxClassSpec* sp : ct->specs) {
      if (sp->params.n == 0)
        continue;
      Vec<Pair<u32, u32>> patArgs;
      cxxSplitAngleArgs(sp->specArgsStart, patArgs);
      bool hasPatPack = false;
      if (patArgs.n && patArgs.back().second > patArgs.back().first &&
          toks[patArgs.back().second - 1].k == T_ELLIPSIS) {
        u32 ang = 0;
        for (u32 ti = patArgs.back().first; ti + 1 < patArgs.back().second; ti++)
          if (toks[ti].k == T_LT)
            ang++;
          else if (toks[ti].k == T_GT && ang)
            ang--;
          else if (toks[ti].k == T_SHR && ang)
            ang = ang >= 2 ? ang - 2 : 0;
        hasPatPack = ang == 0;
      }
      u32 fixedN = hasPatPack ? patArgs.n - 1 : patArgs.n;
      if (hasPatPack) {
        if (args.n < fixedN)
          continue;
      } else {
        if (patArgs.n > args.n)
          continue;
        bool defOk = true;
        for (u32 i = patArgs.n; i < args.n; i++)
          if (i >= ct->params.n || !ct->params[i].defStart)
            defOk = false;
        if (!defOk)
          continue;
      }
      Vec<bool> bound;
      Vec<CxxTmplArg> deduced;
      bound.resize(sp->params.n);
      deduced.resize(sp->params.n);
      bool ok = true;
      for (u32 i = 0; i < fixedN; i++) {
        if (!cxxMatchPattern(patArgs[i].first, patArgs[i].second, args[i], sp->params, bound, deduced, ct->scope, false)) {
          ok = false;
          break;
        }
      }
      if (ok && hasPatPack) {
        u32 ps = patArgs.back().first, pe = patArgs.back().second - 1;
        i32 pidx = (pe == ps + 1 && toks[ps].k == T_IDENT) ? cxxFindTmplParam(toks[ps].s, sp->params) : -1;
        if (pidx >= 0 && sp->params[pidx].isPack) {
          CxxTmplArg pk;
          pk.isType = sp->params[pidx].isType;
          pk.isPack = true;
          pk.packElems = A.make<Vec<CxxTmplArg>>();
          for (u32 j = fixedN; j < args.n; j++)
            pk.packElems->push(args[j]);
          bound[pidx] = true;
          deduced[pidx] = pk;
        } else {
          ok = false;
        }
      }
      if (ok) {
        for (u32 i = 0; i < sp->params.n; i++)
          if (!bound[i]) {
            ok = false;
            break;
          }
      }
      if (ok && sp->reqTok)
        ok = cxxEvalRequiresClause(sp->reqTok, ct->scope, &sp->params, &deduced, sp->loc);
      if (ok && !cxxCheckParamConcepts(sp->params, deduced, ct->scope, sp->loc))
        ok = false;
      if (ok) {
        bool hasConcept = false;
        for (const CxxTmplParam& tp : sp->params)
          if (tp.conceptTmpl)
            hasConcept = true;
        // Specificity score: non-pack beats pack; concrete/structured pattern args beat bare template params
        i32 score = (hasPatPack ? 0 : 100) + ((sp->reqTok || hasConcept) ? 50 : 0);
        for (u32 i = 0; i < fixedN; i++) {
          u32 ps = patArgs[i].first, pe = patArgs[i].second;
          if (pe - ps > 1 || toks[ps].k != T_IDENT || cxxFindTmplParam(toks[ps].s, sp->params) < 0)
            score += 10;
        }
        if (score > bestScore) {
          bestScore = score;
          chosenSpec = sp;
          chosenBindings.clear();
          for (u32 i = 0; i < sp->params.n; i++)
            chosenBindings.push(makePair(sp->params[i].name, deduced[i]));
        }
      }
    }
  }
  if (!chosenSpec)
    for (u32 i = 0; i < ct->params.n; i++) {
      if (ct->params[i].isPack) {
        CxxTmplArg pk;
        pk.isType = ct->params[i].isType;
        pk.isPack = true;
        pk.packElems = A.make<Vec<CxxTmplArg>>();
        for (u32 j = i; j < args.n; j++)
          pk.packElems->push(args[j]);
        chosenBindings.push(makePair(ct->params[i].name, pk));
      } else {
        chosenBindings.push(makePair(ct->params[i].name, args[i]));
      }
    }

  if (!existing) {
    if (CStruct* found = ct->instMap.find(key)) {
      if (fwdOnly || complete(found->ty) || found->instantiating)
        return found;
      existing = found;
    }
  }
  if (!chosenSpec && !ct->hasBody && existing)
    return existing;
  CStruct* d = existing ? existing : A.make<CStruct>();
  d->instantiating = true;
  d->name = ct->name;
  d->tmplArgsMangled = key;
  d->tmpl = ct;
  d->isTmplSpec = chosenSpec != nullptr;
  if (!existing)
    for (const CxxTmplArg& a : args)
      d->tmplArgs.push(a);
  d->tmplBindings.clear();
  {
    Vec<CStruct*> enc;
    for (CxxScope* esc = ct->scope; esc && esc->isClass && esc->cls; esc = esc->parent)
      enc.push(esc->cls);
    for (i32 ei = (i32)enc.n - 1; ei >= 0; ei--)
      for (const auto& b : enc[(u32)ei]->tmplBindings)
        d->tmplBindings.push(b);
  }
  for (const auto& b : chosenBindings)
    d->tmplBindings.push(b);
  d->loc = chosenSpec ? chosenSpec->loc : ct->loc;
  d->isUnion = (chosenSpec ? chosenSpec->what : ct->what) == K_union;
  d->isClass = chosenSpec ? chosenSpec->isClass : ct->isClass;
  d->isFinal = chosenSpec ? chosenSpec->isFinal : ct->isFinal;

  if (!existing) {
    Type* t = types.A.make<Type>();
    t->kind = Type::Struct;
    t->sd = d;
    d->ty = t;

    d->scope = A.make<CxxScope>();
    d->scope->name = d->name;
    d->scope->isClass = true;
    d->scope->cls = d;
    d->scope->parent = ct->scope;
    for (const CxxTmplArg& x : args)
      d->scope->internal |= cxxInternal(x);

    Ent* se = A.make<Ent>();
    se->k = Ent::Tag;
    se->ty = t;
    se->tag = d->isUnion ? K_union : (d->isClass ? K_class : K_struct);
    se->loc = d->loc;
    d->selfEnt = se;
    // Injected-class-name inside class scope
    d->scope->setTag(d->name, se);

    // Cache before parsing body so self-references resolve to this instance
    ct->addInst(key, d);
  }

  u32 bodyTok = chosenSpec ? chosenSpec->bodyTok : (ct->hasBody ? ct->defTok : 0);
  if (!bodyTok || fwdOnly) {
    d->instantiating = false;
    return d;
  }

  bool trackedSfinae = !existing && cSfinaeJmp != nullptr;
  if (trackedSfinae)
    sfinaeInsts.push(makePair(ct, d));

  SavedFnState sv(*this, true, true);
  curNs = ct->scope;

  u32 mark = enter();
  for (const auto& b : d->tmplBindings)
    cxxBindTmplArg(b.first, b.second, d->loc);

  Spec bsp;
  at = chosenSpec ? chosenSpec->attrTok : ct->attrTok;
  if (at)
    classAttrs(bsp);
  at = bodyTok;
  if (accept(T_COLON))
    cxxParseBaseList(d);
  cxxClassBody(d, bsp);

  leave(mark);

  // Replay out-of-line member definitions for template instances (primary and partial specializations)
  {
    u32 nOut = ct->outMembers.n;
    for (u32 omi = 0; omi < nOut; omi++)
      cxxReplayOutOfLineMember(ct->outMembers[omi], d);
  }

  if (trackedSfinae && sfinaeInsts.n && sfinaeInsts.back().first == ct && sfinaeInsts.back().second == d)
    sfinaeInsts.pop();
  d->instantiating = false;
  return d;
}

// the parameters declared in the tokens [s, e)
void CParser::cxxParamPats(u32 s, u32 e, Vec<Pair<u32, u32>>& out, bool& isVar) const {
  cxxSplitList(s, e, out);
  if (!out.n || out.back().second != out.back().first + 1)
    return;
  bool dots = toks[out.back().first].k == T_ELLIPSIS;
  isVar |= dots;
  if (dots || (out.n == 1 && kwAt(s) == K_void))
    out.pop();
}

// [temp.deduct.call]/1: the type of {..} for an array or initializer_list
// parameter at s..e, if its elements have one type
bool CParser::cxxListActual(u32 s, u32 e, const Expr* arg, CxxTmplArg& x) {
  bool arr = false, il = false;
  for (; s < e; s++) {
    arr |= toks[s].k == T_LBRACK;
    il |= toks[s].k == T_IDENT && std::string_view(S(toks[s].s)) == "initializer_list";
  }
  if (!arr && !il)
    return false;
  Vec<Expr*> es;
  cxxBraceElems(arg, es);
  bool same = es.n;
  for (Expr* a : es)
    same &= !isBraces(a) && rv(a)->ty->unqual() == rv(es[0])->ty->unqual();
  if (same)
    x.ty = il ? cxxListClass(es, arg->loc)->ty : types.array(rv(es[0])->ty->unqual(), es.n);
  return same;
}

bool CParser::cxxDeduceFuncTmpl(CxxFuncTmpl* ft, const Vec<CxxTmplArg>& explicitArgs, const Vec<Expr*>& args,
                                Vec<CxxTmplArg>& outDeduced) {
  i32 packIdx = -1;
  for (u32 i = 0; i < ft->params.n; i++)
    if (ft->params[i].isPack)
      packIdx = (i32)i;
  if (packIdx < 0 && explicitArgs.n > ft->params.n)
    return false;
  Vec<bool> bound;
  outDeduced.clear();
  bound.resize(ft->params.n);
  outDeduced.resize(ft->params.n);
  for (u32 i = 0; i < explicitArgs.n && i < ft->params.n; i++) {
    if (ft->params[i].isPack) {
      bound[i] = true;
      outDeduced[i].isPack = true;
      outDeduced[i].packElems = A.make<Vec<CxxTmplArg>>();
      for (u32 j = i; j < explicitArgs.n; j++)
        outDeduced[i].packElems->push(explicitArgs[j]);
      break;
    }
    bound[i] = true;
    outDeduced[i] = explicitArgs[i];
  }
  bool isVar = false;
  Vec<Pair<u32, u32>> pats, decl;
  cxxParamPats(ft->paramStartTok, ft->paramEndTok, pats, isVar);
  cxxParamPats(ft->declParamStart, ft->declParamEnd, decl, isVar);
  u32 dots = pats.n && packIdx >= 0 ? cxxPackEnd(pats.back().first, pats.back().second) : 0;
  u32 fixed = pats.n - (dots != 0), minParams = 0;
  auto hasDef = [&](const Vec<Pair<u32, u32>>& ps, u32 k) {
    return k < ps.n && cxxFindTop(T_ASSIGN, ps[k].first, ps[k].second) < ps[k].second;
  };
  for (u32 k = 0; k < fixed; k++)
    if (!hasDef(pats, k) && !hasDef(decl, k))
      minParams = k + 1;
  if (args.n < minParams || (args.n > fixed && !isVar && !dots))
    return false;
  Vec<bool> explBound;
  for (bool x : bound)
    explBound.push(x);
  {
    u32 mark = enter(), abAutoIdx = 0;
    CStruct *ownerCls = ft->owner ? ft->owner : ft->friendClass, *savedCls = curClass;
    if (ownerCls) {
      curClass = ownerCls;
      for (const auto& b : ownerCls->tmplBindings)
        cxxBindTmplArg(b.first, b.second, ownerCls->loc);
    }
    Vec<CxxTmplArg> actuals;
    for (Expr* a : args) {
      CxxTmplArg x;
      x.isType = true;
      x.ty = a->ty->vol ? a->ty : a->ty->unqual();
      x.cnst = a->cConst;
      x.isRef = isLval(a);
      actuals.push(x);
    }
    bool ok = true;
    for (u32 k = 0; ok && k < args.n && k < fixed; k++) {
      u32 s = pats[k].first, e = pats[k].second;
      if (ft->isAbbrevTmpl) {
        bool hasAuto = false;
        for (u32 t = s; t < e; t++)
          hasAuto |= kwAt(t) == K_auto;
        if (hasAuto && abAutoIdx < ft->params.n) {
          u32 ref = cxxDeclRef(s, e);
          CxxTmplArg x = actuals[k];
          x.cnst &= ref != 0;
          x.isRef &= ref == 2;
          bound[abAutoIdx] = true;
          outDeduced[abAutoIdx++] = x;
          continue;
        }
      }
      // [temp.deduct.call]/1, [temp.arg.explicit]/7: only parameters that
      // mention what is still to be deduced
      bool mentions = false;
      for (u32 t = s; t < e && !mentions; t++)
        if (toks[t].k == T_IDENT)
          for (u32 p = 0; p < ft->params.n; p++)
            mentions |= !explBound[p] && ft->params[p].name && ft->params[p].name == toks[t].s;
      if (mentions && (!isBraces(args[k]) || cxxListActual(s, e, args[k], actuals[k])))
        ok = cxxMatchPattern(s, e, actuals[k], ft->params, bound, outDeduced, ft->scope, true);
    }
    if (ok && dots) {
      bool given = bound[(u32)packIdx];
      bound[(u32)packIdx] = false;
      TmplDeduct d{ft->params, bound, outDeduced, ft->scope};
      ok = cxxMatchPack(pats.back().first, dots, actuals, fixed, d, false, true);
      bound[(u32)packIdx] |= given;
    }
    leave(mark);
    curClass = savedCls;
    if (!ok)
      return false;
  }
  // Fill default template arguments for any remaining unbound parameters
  for (u32 k = 0; k < ft->params.n; k++) {
    if (!bound[k]) {
      if (ft->params[k].isPack) {
        bound[k] = true;
        outDeduced[k].isPack = true;
        outDeduced[k].packElems = A.make<Vec<CxxTmplArg>>();
        continue;
      }
      if (!ft->params[k].defStart)
        return false;
      Vec<CxxTmplParam> prevP;
      Vec<CxxTmplArg> prevA;
      for (u32 j = 0; j < k; j++) {
        prevP.push(ft->params[j]);
        prevA.push(outDeduced[j]);
      }
      {
        SavedFnState sv(*this, true, false);
        u32 savedParseDepth = parseDepth;
        u32 savedDepth = depth;
        u32 savedBlockUsedNs = blockUsedNs.n;
        u32 savedUneval = unevalDepth;
        u32 instMark = sfinaeInsts.n;
        u32 smark = enter();
        TokPos savedP = savePos();
        CxxScope* savedNs = curNs;
        CStruct* savedCls = curClass;
        jmp_buf jb;
        jmp_buf* prevJmp = cSfinaeJmp;
        cSfinaeJmp = &jb;
        volatile bool ok = false;
        if (setjmp(jb) == 0) {
          if (ft->params[k].depTypeStart) {
            // SFINAE-check dependent non-type template parameter type (e.g. __enable_if_t<..., bool> = true)
            curClass = ft->owner;
            curNs = ft->scope;
            u32 tmark = enter();
            if (ft->owner && ft->owner->tmplBindings.n)
              for (const auto& b : ft->owner->tmplBindings)
                cxxBindTmplArg(b.first, b.second, ft->owner->loc);
            for (u32 j = 0; j < prevA.n; j++)
              cxxBindTmplArg(prevP[j].name, prevA[j], prevP[j].loc);
            at = ft->params[k].depTypeStart;
            pendingGt = false;
            inTmplArg = false;
            Spec dsp;
            specifiers(dsp);
            leave(tmark);
            curClass = savedCls;
            curNs = savedNs;
            restorePos(savedP);
          }
          outDeduced[k] = cxxEvalTmplDefault(ft->params[k], prevP, prevA, ft->scope, ft->owner);
          ok = true;
        } else {
          curClass = savedCls;
          curNs = savedNs;
          restorePos(savedP);
        }
        cSfinaeJmp = prevJmp;
        unevalDepth = savedUneval;
        parseDepth = savedParseDepth;
        if (!ok)
          rollbackSfinaeInsts(instMark);
        else
          sfinaeInsts.resize(instMark);
        leave(smark);
        depth = savedDepth;
        blockUsedNs.resize(savedBlockUsedNs);
        if (!ok)
          return false;
      }
      bound[k] = true;
    }
  }
  return true;
}

CStruct* CParser::cxxCtadDeduce(CxxClassTmpl* ct, const Vec<Expr*>& args, const Loc& l) {
  Vec<CxxTmplArg> noExpl;
  for (volatile u32 gi = 0; gi < ct->guides.n; gi++) {
    CxxFuncTmpl* g = ct->guides[gi];
    Vec<CxxTmplArg> deduced;
    if (!cxxDeduceFuncTmpl(g, noExpl, args, deduced))
      continue;
    TokPos saved = savePos();
    CxxScope* savedNs = curNs;
    CStruct* savedCls = curClass;
    u32 savedParseDepth = parseDepth, savedDepth = depth, savedBlockUsedNs = blockUsedNs.n;
    u32 instMark = sfinaeInsts.n;
    u32 mark = enter();
    curNs = g->scope;
    curClass = g->scope && g->scope->isClass ? g->scope->cls : nullptr;
    for (u32 i = 0; i < g->params.n && i < deduced.n; i++)
      if (g->params[i].name)
        cxxBindTmplArg(g->params[i].name, deduced[i], l);
    at = g->declTok;
    u32 savedUneval = unevalDepth;
    pendingGt = false;
    jmp_buf jb;
    jmp_buf* prevJmp = cSfinaeJmp;
    cSfinaeJmp = &jb;
    Type* volatile retTy = nullptr;
    if (setjmp(jb) == 0)
      retTy = typeName_();
    cSfinaeJmp = prevJmp;
    unevalDepth = savedUneval;
    parseDepth = savedParseDepth;
    Type* rt = retTy;
    if (!rt || rt->plain()->kind != Type::Struct)
      rollbackSfinaeInsts(instMark);
    else
      sfinaeInsts.resize(instMark);
    leave(mark);
    depth = savedDepth;
    blockUsedNs.resize(savedBlockUsedNs);
    curNs = savedNs;
    curClass = savedCls;
    restorePos(saved);
    if (rt && rt->plain()->kind == Type::Struct)
      return (CStruct*)rt->plain()->sd;
  }
  // Implicit CTAD fallback when no explicit deduction guide matched (e.g. std::lock_guard g { mtx })
  if (args.n && ct->params.n) {
    u32 reqParams = 0;
    bool allTypes = true;
    for (const CxxTmplParam& tp : ct->params) {
      if (!tp.isType)
        allTypes = false;
      if (!tp.defStart && !tp.isPack)
        reqParams++;
    }
    if (allTypes && args.n >= reqParams && (args.n <= ct->params.n || ct->params.back().isPack)) {
      Vec<CxxTmplArg> ta;
      for (u32 i = 0; i < args.n; i++) {
        CxxTmplArg a;
        a.isType = true;
        a.ty = args[i]->ty->unqual();
        ta.push(a);
      }
      return instantiateClassTmpl(ct, ta, l, false);
    }
    if (allTypes && reqParams == 1 && args.n > ct->params.n) {
      Vec<CxxTmplArg> ta;
      CxxTmplArg a;
      a.isType = true;
      a.ty = args[0]->ty->unqual();
      ta.push(a);
      return instantiateClassTmpl(ct, ta, l, false);
    }
  }
  return nullptr;
}

CxxFunc* CParser::instantiateFuncTmpl(CxxFuncTmpl* ft, const Vec<CxxTmplArg>& args, const Loc& l, bool sfinaeSig,
                                      bool deferBody) {
  bool uneval = unevalDepth != 0;
  Sym key = mangleTmplArgs(args);
  if (CxxFunc* cached = ft->instMap.find(key)) {
    if (!deferBody && !uneval && !cached->defined && (cached->bodyTok || cached->initListTok))
      cxxDefineTmplFuncBody(cached);
    if (deferBody || uneval || cached->defined)
      return cached;
  }

  SavedFnState sv(*this, true, true);
  CStruct* ownerCls = ft->owner ? ft->owner : ft->friendClass;
  curClass = ownerCls;
  curNs = ft->scope;

  u32 mark = enter();
  // If member or friend template of a class template instance, bind enclosing class's template args first
  if (ownerCls && ownerCls->tmplBindings.n)
    for (const auto& b : ownerCls->tmplBindings)
      cxxBindTmplArg(b.first, b.second, ownerCls->loc);
  for (u32 i = 0; i < ft->params.n && i < args.n; i++)
    cxxBindTmplArg(ft->params[i].name, args[i], ft->params[i].loc);

  if (!cxxCheckParamConcepts(ft->params, args, ft->scope, ft->loc, ownerCls)) {
    leave(mark);
    return nullptr;
  }
  if (ft->reqTok && !cxxEvalRequiresClause(ft->reqTok, ft->scope, nullptr, nullptr, ft->loc)) {
    leave(mark);
    return nullptr;
  }

  const Vec<CxxTmplArg>* savedAbArgs = abbrevAutoArgs;
  u32 savedAbIdx = abbrevAutoIdx;
  if (ft->isAbbrevTmpl) {
    abbrevAutoArgs = &args;
    abbrevAutoIdx = 0;
  }
  struct AbbrevGuard {
    CParser& p;
    const Vec<CxxTmplArg>* sa;
    u32 si;
    ~AbbrevGuard() {
      p.abbrevAutoArgs = sa;
      p.abbrevAutoIdx = si;
    }
  } abGuard{*this, savedAbArgs, savedAbIdx};
  at = ft->declTok;
  CxxFunc* cf = nullptr;
  if (ft->isGenericLambda) {
    at = ft->paramStartTok;
    Declor d;
    d.name = ft->name;
    d.loc = ft->loc;
    d.isConstMethod = !ft->lamMutable;
    d.isRef = ft->lamRetRef;
    d.cnst = ft->lamRetConst;
    Type* retTy = ft->lamRetTy ? ft->lamRetTy : types.tvoid;
    d.isOp = true;
    if (at) {
      at--;
      d.ty = suffix(retTy, &d.params, d.cnst, false, d.isRef, &d);
    } else {
      d.ty = fnTypeOf(types.fn(full(retTy, d.cnst, d.isRef), {}));
    }
    Spec sp;
    sp.inl = true;
    cf = cxxMakeTmplFunc(d, sp, ft->scope, ft->owner, MK_METHOD, ft->access, key, args);
    if (!ft->lamRetTy)
      cf->autoRet = true;
    ft->addInst(key, cf);
    at = ft->declTok;
    cxxDefineFunc(cf, false);
  } else if (ft->isConvOp) {
    Spec sp;
    while (this->key() == K_explicit || this->key() == K_inline || this->key() == K_constexpr ||
           this->key() == K_consteval || this->key() == K_virtual) {
      sp.isExplicit |= this->key() == K_explicit;
      sp.inl |= this->key() == K_inline || this->key() == K_constexpr || this->key() == K_consteval;
      sp.isVirtual |= this->key() == K_virtual;
      at++;
    }
    Loc cl = loc();
    acceptKey(K_operator);
    bool rRef = false, rCnst = false, rRval = false;
    Type* convTy = typeName_(nullptr, &rRef, &rCnst, &rRval);
    Declor d;
    d.name = strtab.internf("operator %s", typeName(convTy->unqual()));
    d.loc = cl;
    d.isOp = true;
    d.isRef = rRef;
    d.isRvalRef = rRval;
    d.cnst = rCnst;
    d.ty = suffix(convTy, &d.params, rCnst, false, rRef, &d, rRval);
    cf = cxxMakeTmplFunc(d, sp, ft->scope, ft->owner, MK_METHOD, ft->access, key, args);
    cf->isConvOp = true;
    ft->addInst(key, cf);
    if (k() == T_LBRACE)
      cxxDefineFunc(cf, false);
  } else if (ft->owner && ft->name == ft->owner->name) {
    // Templated constructor
    Spec sp;
    Declor d;
    auto parseCtorSig = [&]() {
      attributes();
      while (this->key() == K_explicit || this->key() == K_inline || this->key() == K_constexpr ||
             this->key() == K_consteval) {
        if (this->key() == K_explicit) {
          sp.isExplicit = true;
          at++;
          if (k() == T_LPAREN) {
            at++;
            i64 ev = 1;
            Expr* ee = expr();
            evalInt(ee, ev);
            sp.isExplicit = ev != 0;
            expect(T_RPAREN);
          }
          attributes();
          continue;
        }
        sp.inl |= this->key() == K_inline || this->key() == K_constexpr || this->key() == K_consteval;
        at++;
        attributes();
      }
      CxxScope* qsc = nullptr;
      u32 qoff = 0;
      if (peekScopePrefix(0, qsc, qoff))
        at += qoff;
      Loc cl = loc();
      at++;  // consume class name
      d.name = ft->name;
      d.loc = cl;
      d.ty = suffix(types.tvoid, &d.params, false, false, false, &d);
    };
    if (sfinaeSig) {
      u32 savedParseDepth = parseDepth;
      u32 savedDepth = depth;
      u32 savedBlockUsedNs = blockUsedNs.n;
      u32 savedUneval = unevalDepth;
      u32 instMark = sfinaeInsts.n;
      u32 smark = enter();
      jmp_buf jb;
      jmp_buf* prevJmp = cSfinaeJmp;
      cSfinaeJmp = &jb;
      volatile bool ok = false;
      if (setjmp(jb) == 0) {
        parseCtorSig();
        ok = true;
      }
      cSfinaeJmp = prevJmp;
      unevalDepth = savedUneval;
      parseDepth = savedParseDepth;
      if (!ok) {
        rollbackSfinaeInsts(instMark);
        leave(smark);
        depth = savedDepth;
        blockUsedNs.resize(savedBlockUsedNs);
        leave(mark);
        return nullptr;
      }
      sfinaeInsts.resize(instMark);
      leave(smark);
    } else {
      parseCtorSig();
    }
    cf = cxxMakeTmplFunc(d, sp, ft->scope, ft->owner, MK_CTOR, ft->access, key, args);
    for (u32 i = 0; i < ft->params.n; i++) {
      if (ft->params[i].isPack) {
        if (i < args.n && args[i].isPack) {
          cf->tmplBindings.push(makePair(ft->params[i].name, args[i]));
          continue;
        }
        CxxTmplArg pk;
        pk.isType = ft->params[i].isType;
        pk.isPack = true;
        pk.packElems = A.make<Vec<CxxTmplArg>>();
        for (u32 j = i; j < args.n; j++)
          pk.packElems->push(args[j]);
        cf->tmplBindings.push(makePair(ft->params[i].name, pk));
        break;
      }
      if (i < args.n)
        cf->tmplBindings.push(makePair(ft->params[i].name, args[i]));
    }
    u32 specSc = 0;
    for (u32 ti = ft->paramStartTok; ti < ft->paramEndTok; ti++)
      if (toks[ti].k == T_LT || toks[ti].k == T_STAR || toks[ti].k == T_LBRACK)
        specSc++;
    u32 conSc = 0, nonPack = 0;
    for (const CxxTmplParam& tp : ft->params) {
      if (tp.conceptTmpl)
        conSc++;
      if (!tp.isPack)
        nonPack++;
    }
    cf->tmplSpecScore = conSc * 256 + specSc * 16 +
                        (ft->params.n && ft->params.back().isPack ? nonPack
                                                                  : (16 + (ft->params.n < 16 ? (16 - ft->params.n) : 0)));
    ft->addInst(key, cf);
    if (this->key() == K_requires)
      cxxSkipRequiresClause();
    if (k() == T_ASSIGN && this->key(1) == K_delete) {
      cf->isDeleted = true;
    } else if (k() == T_COLON || k() == T_LBRACE) {
      if (k() == T_COLON)
        cf->initListTok = at;
      else
        cf->bodyTok = at;
      if (!deferBody && !uneval)
        cxxDefineFunc(cf, k() == T_COLON);
    }
  } else {
    Spec sp;
    Declor d;
    if (sfinaeSig) {
      u32 savedParseDepth = parseDepth;
      u32 savedDepth = depth;
      u32 savedBlockUsedNs = blockUsedNs.n;
      u32 savedUneval = unevalDepth;
      u32 instMark = sfinaeInsts.n;
      u32 smark = enter();
      jmp_buf jb;
      jmp_buf* prevJmp = cSfinaeJmp;
      cSfinaeJmp = &jb;
      volatile bool ok = false;
      if (setjmp(jb) == 0) {
        specifiers(sp);
        declarator(sp.ty, sp.cnst, d, sp.isRef, sp.isRvalRef);
        if (!isFnType(d.ty))
          cError(l, "expected function template definition for '%s'", S(ft->name));
        ok = true;
      }
      cSfinaeJmp = prevJmp;
      unevalDepth = savedUneval;
      parseDepth = savedParseDepth;
      if (!ok) {
        rollbackSfinaeInsts(instMark);
        leave(smark);
        depth = savedDepth;
        blockUsedNs.resize(savedBlockUsedNs);
        leave(mark);
        return nullptr;
      }
      sfinaeInsts.resize(instMark);
      leave(smark);
    } else {
      specifiers(sp);
      declarator(sp.ty, sp.cnst, d, sp.isRef, sp.isRvalRef);
      if (!isFnType(d.ty))
        cError(l, "expected function template definition for '%s'", S(ft->name));
    }
    u8 mk = ft->owner ? ((sp.store == K_static || ft->isStatic) ? MK_STATIC : MK_METHOD) : MK_NONE;
    cf = cxxMakeTmplFunc(d, sp, ft->scope, ft->owner, mk, ft->access, key, args);
    cf->friendClass = ft->friendClass;
    if (ft->declParamStart && ft->declParamStart < ft->declParamEnd) {
      u32 pi = 0, p2 = 0, a2 = 0;
      for (u32 j = ft->declParamStart; j < ft->declParamEnd && pi < cf->params.n; j++) {
        u16 tk = toks[j].k;
        if (tk == T_LPAREN || tk == T_LBRACK || tk == T_LBRACE)
          p2++;
        else if ((tk == T_RPAREN || tk == T_RBRACK || tk == T_RBRACE) && p2 > 0)
          p2--;
        else if (p2 == 0) {
          if (tk == T_LT)
            a2++;
          else if (tk == T_GT && a2 > 0)
            a2--;
          else if (tk == T_SHR && a2 > 0)
            a2 = a2 >= 2 ? a2 - 2 : 0;
          else if (tk == T_ASSIGN && a2 == 0 && !cf->params[pi].defStart)
            cf->params[pi].defStart = j + 1;
          else if (tk == T_COMMA && a2 == 0)
            pi++;
        }
      }
    }
    for (u32 i = 0; i < ft->params.n; i++) {
      if (ft->params[i].isPack) {
        if (i < args.n && args[i].isPack) {
          cf->tmplBindings.push(makePair(ft->params[i].name, args[i]));
          continue;
        }
        CxxTmplArg pk;
        pk.isType = ft->params[i].isType;
        pk.isPack = true;
        pk.packElems = A.make<Vec<CxxTmplArg>>();
        for (u32 j = i; j < args.n; j++)
          pk.packElems->push(args[j]);
        cf->tmplBindings.push(makePair(ft->params[i].name, pk));
        break;
      }
      if (i < args.n)
        cf->tmplBindings.push(makePair(ft->params[i].name, args[i]));
    }
    u32 specSc = 0;
    for (u32 ti = ft->paramStartTok; ti < ft->paramEndTok; ti++)
      if (toks[ti].k == T_LT || toks[ti].k == T_STAR || toks[ti].k == T_LBRACK)
        specSc++;
    u32 conSc = 0, nonPack = 0;
    for (const CxxTmplParam& tp : ft->params) {
      if (tp.conceptTmpl)
        conSc++;
      if (!tp.isPack)
        nonPack++;
    }
    cf->tmplSpecScore = conSc * 256 + specSc * 16 +
                        (ft->params.n && ft->params.back().isPack ? nonPack
                                                                  : (16 + (ft->params.n < 16 ? (16 - ft->params.n) : 0)));
    if (sp.isAuto && !d.hasTrailingRet && cf->retTy->plain() == types.tvoid)
      cf->autoRet = true;
    // Cache before compiling body so recursive template calls resolve to cf
    ft->addInst(key, cf);
    if (k() == T_ASSIGN && this->key(1) == K_delete) {
      cf->isDeleted = true;
    } else if (k() == T_LBRACE) {
      cf->bodyTok = at;
      if (!deferBody && (!uneval || cf->autoRet))
        cxxDefineFunc(cf, false);
    }
  }

  leave(mark);
  return cf;
}

void CParser::cxxSkipDeclOrBody() {
  while (at < toks.n && k() != T_SEMI && k() != T_LBRACE)
    if (key() == K_requires) {
      cxxSkipRequiresClause();
    } else if (k() == T_LPAREN) {
      skipParens();
    } else if (k() == T_COLON && k(1) != C_DCOLON) {
      // Skip constructor member initializer list (which may contain braced initializers)
      at++;
      while (at < toks.n && k() != T_SEMI) {
        if (k() == T_LPAREN) {
          skipParens();
          if (!accept(T_COMMA))
            break;
        } else if (k() == T_LBRACE) {
          skipBraces();
          if (!accept(T_COMMA))
            break;
        } else if (k() == T_LT) {
          at = skipAngleBrackets(at);
        } else {
          at++;
        }
      }
    } else {
      at++;
    }
  if (k() == T_LBRACE)
    skipBraces();
  else
    accept(T_SEMI);
}

Expr* CParser::cxxRequiresExpr(const Loc& l) {
  at++;  // consume 'requires'
  u32 bodyMark = enter();
  volatile bool ok = true;
  u32 savedParseDepth = parseDepth;
  u32 savedDepth = depth;
  u32 savedBlockUsedNs = blockUsedNs.n;
  u32 instMark = sfinaeInsts.n;
  unevalDepth++;
  if (accept(T_LPAREN)) {
    if (k() != T_RPAREN) {
      for (;;) {
        // Check for parameter pack: [const] Pack [*|&|&&] ... [name]
        u32 pkOff = 0;
        bool pkConst = false;
        while (key(pkOff) == K_const || key(pkOff) == K_volatile) {
          if (key(pkOff) == K_const)
            pkConst = true;
          pkOff++;
        }
        if (k(pkOff) == T_IDENT && !key(pkOff)) {
          Ent* pe = cxxLookupName(peek(pkOff).s);
          if (pe && pe->k == Ent::Pack && pe->packElems) {
            u32 after = pkOff + 1;
            bool pkPtr = false, pkRef = false, pkRval = false;
            while (k(after) == T_STAR || k(after) == T_AMP || k(after) == T_ANDAND ||
                   key(after) == K_const || key(after) == K_volatile) {
              if (k(after) == T_STAR)
                pkPtr = true;
              else if (k(after) == T_AMP)
                pkRef = true;
              else if (k(after) == T_ANDAND) {
                pkRef = true;
                pkRval = true;
              } else if (key(after) == K_const)
                pkConst = true;
              after++;
            }
            if (k(after) == T_ELLIPSIS) {
              at += after + 1;
              Sym pName = (k() == T_IDENT && !key()) ? toks[at++].s : 0;
              Vec<Ent*>* vp = A.make<Vec<Ent*>>();
              for (u32 pi = 0; pi < pe->packElems->n; pi++) {
                const CxxTmplArg& ea = (*pe->packElems)[pi];
                if (!ea.isType)
                  continue;
                bool eRef = pkRef || ea.isRef;
                Type* et = pkPtr ? types.ptr(full(ea.ty, pkConst || ea.cnst)) : ea.ty;
                Sym elemName = pName ? strtab.internf("%s_%u", S(pName), pi) : strtab.internf("__rpk_%u", pi);
                Var* v = newVar(elemName, eRef ? types.ptr(et) : et, l);
                Ent* ee = bind(elemName, Ent::Var_, et, l);
                ee->var = v;
                ee->isRef = eRef;
                ee->isRvalRef = pkRval && !ea.isRef ? true : (pkRef ? false : ea.isRvalRef);
                ee->cnst = !pkPtr && (pkConst || ea.cnst);
                vp->push(ee);
              }
              if (pName) {
                Ent* vpe = bind(pName, Ent::ValPack, types.tvoid, l);
                vpe->valPack = vp;
              }
              if (!accept(T_COMMA))
                break;
              continue;
            }
          }
        }
        Spec psp;
        specifiers(psp);
        Declor pd;
        paramDeclarator(psp.ty, psp.cnst, pd, psp.isRef, psp.isRvalRef);
        if (pd.name) {
          Var* v = newVar(pd.name, pd.isRef ? types.ptr(pd.ty) : pd.ty, pd.loc);
          Ent* e = bind(pd.name, Ent::Var_, pd.ty, pd.loc);
          e->var = v;
          e->isRef = pd.isRef;
          e->isRvalRef = pd.isRvalRef;
          e->cnst = pd.cnst;
        }
        if (!accept(T_COMMA))
          break;
      }
    }
    expect(T_RPAREN);
  }
  expect(T_LBRACE);
  u32 endBrace = at;
  {
    u32 d = 1;
    while (endBrace < toks.n && d > 0) {
      d += toks[endBrace].k == T_LBRACE;
      d -= toks[endBrace].k == T_RBRACE;
      endBrace++;
    }
  }
  u32 savedUneval = unevalDepth;
  jmp_buf jb;
  jmp_buf* prevJmp = cSfinaeJmp;
  cSfinaeJmp = &jb;
  if (setjmp(jb) == 0) {
    while (at < toks.n && k() != T_RBRACE) {
      if (acceptKey(K_typename)) {
        typeName_();
        expect(T_SEMI);
      } else if (acceptKey(K_requires)) {
        i64 cv = constInt("nested requirement");
        expect(T_SEMI);
        if (!cv)
          cError(l, "nested requirement not satisfied");
      } else if (accept(T_LBRACE)) {
        Expr* e = expr();
        expect(T_RBRACE);
        acceptKey(K_noexcept);
        if (accept(C_ARROW)) {
          CxxScope* qsc = nullptr;
          u32 nextOff = 0;
          if (peekScopePrefix(0, qsc, nextOff))
            at += nextOff;
          if (k() == T_IDENT && !key()) {
            Sym cnm = toks[at++].s;
            Ent* ce = qsc ? cxxLookupInScope(qsc, cnm, false) : cxxLookupName(cnm);
            Vec<CxxTmplArg> cargs;
            CxxTmplArg ea;
            ea.isType = true;
            ea.ty = e->ty->unqual();
            ea.cnst = e->cConst;
            ea.isRef = isLval(e) || (e->cXval && e->k == EK::Deref);
            ea.isRvalRef = e->cXval && e->k == EK::Deref;
            cargs.push(ea);
            if (k() == T_LT) {
              Vec<CxxTmplArg> extra;
              parseTemplateArgs(extra, (ce && ce->k == Ent::VarTmpl) ? &ce->vtmpl->params : nullptr);
              for (const CxxTmplArg& x : extra)
                cargs.push(x);
            }
            if (ce && ce->k == Ent::VarTmpl && ce->vtmpl && ce->vtmpl->typeTok == 0) {
              Ent* cr = instantiateVarTmpl(ce->vtmpl, cargs, l);
              if (!cr || cr->k != Ent::Enum || !cr->val)
                cError(l, "compound requirement constraint not satisfied");
            }
          }
          while (at < toks.n && k() != T_SEMI) {
            if (k() == T_LT) {
              at = skipAngleBrackets(at);
              continue;
            }
            at++;
          }
        }
        expect(T_SEMI);
      } else {
        expr();
        expect(T_SEMI);
      }
    }
  } else {
    ok = false;
  }
  cSfinaeJmp = prevJmp;
  unevalDepth = savedUneval - 1;
  parseDepth = savedParseDepth;
  if (!ok) {
    rollbackSfinaeInsts(instMark);
    depth = savedDepth;
    blockUsedNs.resize(savedBlockUsedNs);
  }
  leave(bodyMark);
  at = endBrace;
  return num(ok ? 1 : 0, types.tbool, l);
}

void CParser::cxxSkipRequiresClause() {
  if (!acceptKey(K_requires))
    return;
  for (;;) {
    if (accept(T_LPAREN)) {
      u32 p = 1;
      while (at < toks.n && p > 0) {
        p += k() == T_LPAREN;
        p -= k() == T_RPAREN;
        at++;
      }
    } else if (key() == K_requires) {
      at++;
      if (k() == T_LPAREN)
        skipParens();
      if (k() == T_LBRACE)
        skipBraces();
    } else {
      accept(T_BANG);
      accept(C_DCOLON);
      while (at < toks.n) {
        if (k() == T_IDENT && (!key() || key() == K_true || key() == K_false)) {
          at++;
          if (k() == T_LT)
            at = skipAngleBrackets(at);
          if (k() == T_LPAREN)
            skipParens();
          if (accept(C_DCOLON))
            continue;
          break;
        }
        break;
      }
    }
    if (!accept(T_ANDAND) && !accept(T_OROR))
      break;
  }
}

void CParser::cxxParseTemplateClassDecl(Vec<CxxTmplParam>& params, u32 reqTok, CxxScope* sc, bool inClass, const Loc& l) {
  u32 clsStart = at;
  u8 what = key();
  at++;
  u32 attrTok = at;
  attributes();
  while (key() == K_alignas) {
    at++;
    skipParens();
    attributes();
  }
  CxxScope* qsc = nullptr;
  u32 qoff = 0;
  if (k(1) != T_LT && peekScopePrefix(0, qsc, qoff)) {
    sc = qsc;
    at += qoff;
  }
  Sym name = ident("template class name");
  if (k() == T_LT) {
    u32 angStart = at;
    u32 afterAng = skipAngleBrackets(at);
    if (afterAng < toks.n && toks[afterAng].k == C_DCOLON) {
      // Out-of-line nested class definition: template <...> class Cls<T>::Nested { ... };
      CxxClassTmpl* ct = cxxLookupClassTmpl(sc, name);
      if (!ct)
        ct = cxxLookupClassTmpl(nullptr, name);
      CxxOutOfLineMember* om = A.make<CxxOutOfLineMember>();
      om->specArgsStart = angStart;
      Vec<Pair<u32, u32>> aargs;
      cxxSplitAngleArgs(angStart, aargs);
      if (aargs.n != params.n) {
        om->isPartialSpec = true;
      } else {
        for (u32 ai = 0; ai < aargs.n; ai++) {
          u32 as = aargs[ai].first, ae = aargs[ai].second;
          if (ae > as && toks[ae - 1].k == T_ELLIPSIS)
            ae--;
          if (ae != as + 1 || toks[as].k != T_IDENT || toks[as].s != params[ai].name) {
            om->isPartialSpec = true;
            break;
          }
        }
      }
      om->params = std::move(params);
      om->scope = sc;
      om->startTok = clsStart;
      om->loc = l;
      at = clsStart;
      cxxSkipDeclOrBody();
      om->endTok = at;
      if (ct) {
        ct->outMembers.push(om);
        for (u32 ii = 0; ii < ct->instances.n; ii++)
          if (ct->instances[ii].second->state == 2)
            cxxReplayOutOfLineMember(om, ct->instances[ii].second);
      }
      return;
    }
    // Explicit or partial specialization: template <...> class Name<...> { ... };
    CxxClassTmpl* ct = cxxLookupClassTmpl(sc, name);
    if (!ct)
      cError(l, "no class template '%s' to specialize", S(name));
    CxxClassSpec* sp = A.make<CxxClassSpec>();
    sp->params = std::move(params);
    sp->specArgsStart = at;
    at = skipAngleBrackets(at);
    sp->specArgsEnd = at;
    sp->reqTok = reqTok;
    sp->what = what;
    sp->isClass = what == K_class;
    sp->loc = l;
    if (isCtxKey("final")) {
      sp->isFinal = true;
      at++;
    }
    if (accept(T_SEMI))
      return;
    sp->bodyTok = at;
    sp->attrTok = attrTok;
    while (at < toks.n && k() != T_LBRACE && k() != T_SEMI) {
      if (key() == K_requires) {
        at++;
        if (k() == T_LPAREN)
          skipParens();
        if (k() == T_LBRACE)
          skipBraces();
        continue;
      }
      if (k() == T_LPAREN) {
        skipParens();
        continue;
      }
      at++;
    }
    if (k() == T_LBRACE)
      skipBraces();
    sp->endTok = at;
    accept(T_SEMI);
    ct->specs.push(sp);
    return;
  }
  // Primary class template
  bool isFinal = false;
  if (isCtxKey("final")) {
    isFinal = true;
    at++;
  }
  CxxClassTmpl* ct = cxxLookupClassTmpl(sc, name);
  if (!ct) {
    ct = A.make<CxxClassTmpl>();
    ct->name = name;
    ct->scope = sc;
    ct->loc = l;
    Ent* e = A.make<Ent>();
    e->k = Ent::ClassTmpl;
    e->ctmpl = ct;
    e->depth = depth;
    e->loc = l;
    sc->setEnt(name, e);
    if (!inClass && sc == globalNs) {
      if (names.n <= name)
        names.resize(name + 1);
      undo.push(Undo{name, false, names[name]});
      names[name] = e;
    }
  }
  if (accept(T_SEMI)) {
    if (!ct->hasBody) {
      if (ct->params.n == params.n)
        for (u32 i = 0; i < params.n; i++)
          if (!params[i].defStart && ct->params[i].defStart) {
            params[i].defStart = ct->params[i].defStart;
            params[i].defEnd = ct->params[i].defEnd;
          }
      ct->params = std::move(params);
      ct->what = what;
      ct->isClass = what == K_class;
      ct->isFinal = isFinal;
    }
    return;
  }
  if (ct->params.n == params.n)
    for (u32 i = 0; i < params.n; i++)
      if (!params[i].defStart && ct->params[i].defStart) {
        params[i].defStart = ct->params[i].defStart;
        params[i].defEnd = ct->params[i].defEnd;
      }
  ct->params = std::move(params);
  ct->what = what;
  ct->isClass = what == K_class;
  ct->isFinal = isFinal;
  ct->defTok = at;
  ct->attrTok = attrTok;
  u32 par = 0;
  while (at < toks.n && (par || (k() != T_LBRACE && k() != T_SEMI))) {
    if (k() == T_LPAREN)
      par++;
    else if (k() == T_RPAREN && par)
      par--;
    at++;
  }
  if (k() == T_LBRACE)
    skipBraces();
  ct->endTok = at;
  ct->hasBody = true;
  accept(T_SEMI);
  return;
}

void CParser::cxxParseTemplateExplicitSpec(CxxScope* sc, bool inClass, u8 access, const Loc& l) {
  // Explicit specialization of class template constructor/destructor: template<> Cls<T>::~Cls();
  {
    CxxScope* cdQsc = nullptr;
    u32 cdOff = 0;
    if (peekScopePrefix(0, cdQsc, cdOff) && cdQsc->isClass && cdQsc->cls) {
      CStruct* cls = cdQsc->cls;
      bool isDtorSpec = k(cdOff) == T_TILDE && k(cdOff + 1) == T_IDENT && peek(cdOff + 1).s == cls->name;
      bool isCtorSpec = !isDtorSpec && k(cdOff) == T_IDENT && peek(cdOff).s == cls->name && k(cdOff + 1) == T_LPAREN;
      if (isDtorSpec || isCtorSpec) {
        Loc cdl = loc();
        at += cdOff + (isDtorSpec ? 2 : 1);
        Declor dc;
        dc.name = cls->name;
        dc.loc = cdl;
        dc.isDtor = isDtorSpec;
        CStruct* savedCls = curClass;
        curClass = cls;
        dc.ty = suffix(types.tvoid, &dc.params, false, false, false, &dc);
        curClass = savedCls;
        Spec csp;
        CxxFunc* cf = isDtorSpec ? cls->dtorFn : cxxDeclareFunc(dc, csp, cls->scope, cls, MK_CTOR, 0);
        if (accept(T_SEMI))
          return;
        if (cf && k() == T_LBRACE) {
          cxxDefineFunc(cf, false);
          return;
        }
        cxxSkipDeclOrBody();
        return;
      }
    }
  }
  Spec sp;
  specifiers(sp);
  Type* retTy = sp.ty;
  bool retConst = sp.cnst, retRef = sp.isRef;
  for (;;) {
    if (accept(T_STAR)) {
      retTy = types.ptr(full(retTy, retConst));
      retConst = false;
      while (key() == K_const || key() == K_volatile || key() == K_restrict) {
        if (key() == K_const)
          retConst = true;
        at++;
      }
      continue;
    }
    if (accept(T_AMP)) {
      retRef = true;
      continue;
    }
    break;
  }
  CxxScope* qsc = nullptr;
  u32 nextOff = 0;
  if (peekScopePrefix(0, qsc, nextOff))
    at += nextOff;
  CxxScope* fsc = qsc ? qsc : sc;
  CStruct* owner = (qsc && qsc->isClass) ? qsc->cls : (inClass ? curClass : nullptr);
  Loc nl = loc();
  Sym nm = key() == K_operator ? parseOperatorName() : ident("function template specialization name");
  if (Ent* specEnt = cxxLookupInScope(fsc, nm, false);
      specEnt && specEnt->k == Ent::VarTmpl && specEnt->vtmpl && k() == T_LT) {
    Vec<CxxTmplArg> vargs;
    parseTemplateArgs(vargs, &specEnt->vtmpl->params);
    if (accept(T_ASSIGN)) {
      Expr* iv = fold(assignment());
      expect(T_SEMI);
      Sym key = mangleTmplArgs(vargs);
      Ent* ve = A.make<Ent>();
      ve->k = Ent::Var_;
      ve->ty = retTy;
      ve->cnst = retConst;
      Var* v = newVar(strtab.internf("%s_%s", S(nm), S(key)), retTy, nl);
      v->global = true;
      v->value = iv;
      ve->var = v;
      specEnt->vtmpl->addInst(key, ve);
      return;
    }
  }
  Vec<CxxTmplArg> explArgs;
  if (k() == T_LT)
    parseTemplateArgs(explArgs);
  Declor d;
  d.name = nm;
  d.loc = nl;
  d.qualScope = qsc;
  d.isRef = retRef;
  CStruct* savedCls = curClass;
  if (owner)
    curClass = owner;
  d.ty = suffix(retTy, &d.params, retConst, false, retRef, &d);
  curClass = savedCls;
  d.cnst = retConst;
  if (!isFnType(d.ty)) {
    Ent* ov = cxxLookupInScope(fsc, nm, false);
    if (ov && ov->k == Ent::VarTmpl && (k() == T_ASSIGN || k() == T_LBRACE)) {
      Expr* iv = nullptr;
      if (accept(T_ASSIGN)) {
        iv = fold(assignment());
      } else {
        expect(T_LBRACE);
        iv = k() != T_RBRACE ? fold(assignment()) : num(0, d.ty, nl);
        expect(T_RBRACE);
      }
      expect(T_SEMI);
      Sym key = mangleTmplArgs(explArgs);
      Ent* e = A.make<Ent>();
      if ((sp.cnst || sp.isConstexpr) && iv->k == EK::Int) {
        e->k = Ent::Enum;
        e->ty = d.ty;
        e->val = (i64)iv->ival;
        e->loc = nl;
      } else {
        e->k = Ent::Var_;
        e->ty = d.ty;
        e->cnst = sp.cnst || sp.isConstexpr;
        e->loc = nl;
      }
      ov->vtmpl->addInst(key, e);
      return;
    }
    if (owner) {
      // Explicit specialization of a static data member of a class template
      if (accept(T_ASSIGN))
        cxxSkipDeclOrBody();
      else
        accept(T_SEMI);
      return;
    }
    cError(nl, "expected function specialization for '%s'", S(nm));
  }
  Ent* ov = cxxLookupInScope(fsc, nm, false);
  if (fsc && fsc->isClass && fsc->cls && (!ov || ov->k != Ent::Overload || !ov->ftmpls || !ov->ftmpls->n)) {
    // Explicit specialization of a member function of a class template:
    // template<> ret Cls<Args>::method(...) { ... }
    CxxFunc* cf = cxxDeclareFunc(d, sp, fsc, fsc->cls, sp.store == K_static ? MK_STATIC : MK_METHOD, 0);
    if (k() == T_LBRACE) {
      if (cf->defined) {
        cf->defined = false;
        cf->fn->checked = false;
        cf->fn->body = nullptr;
        if (Extern* x = cf->fn->pub ? ext(cf->fn->name) : nullptr)
          x->defined = false;
      }
      cxxDefineFunc(cf, false);
    } else {
      accept(T_SEMI);
    }
    return;
  }
  if (!ov || ov->k != Ent::Overload || !ov->ftmpls || !ov->ftmpls->n)
    cError(nl, "no function template '%s' to specialize", S(nm));
  CxxFuncTmpl* targetFt = (*ov->ftmpls)[0];
  for (CxxFuncTmpl* ft : *ov->ftmpls)
    if (ft->params.n == explArgs.n) {
      targetFt = ft;
      break;
    }
  Sym key = mangleTmplArgs(explArgs);
  u8 mk = owner ? (sp.store == K_static ? MK_STATIC : MK_METHOD) : MK_NONE;
  CxxFunc* cf = cxxMakeTmplFunc(d, sp, fsc, owner, mk, access, key, explArgs);
  targetFt->addInst(key, cf);
  if (k() == T_LBRACE)
    cxxDefineFunc(cf, false);
  else
    expect(T_SEMI);
  return;
}

void CParser::cxxParseTemplateDecl(bool inClass, u8 access) {
  Loc l = loc();
  at++;  // consume 'template'
  Vec<CxxTmplParam> params;
  parseTemplateParams(params);
  attributes();
  u32 reqTok = key() == K_requires ? at + 1 : 0;
  cxxSkipRequiresClause();
  CxxScope* sc = inClass ? curClass->scope : curNs;

  // 0. Friend class/function template inside class body
  CStruct* friendCls = nullptr;
  if (inClass && acceptKey(K_friend)) {
    if (key() == K_class || key() == K_struct || key() == K_union) {
      while (at < toks.n && k() != T_SEMI)
        at++;
      accept(T_SEMI);
      return;
    }
    friendCls = curClass;
    sc = curNs;
    inClass = false;
  }

  // 0a. C++20 concept: template <...> concept Name = constraint-expr;
  if (acceptKey(K_concept)) {
    Sym name = ident("concept name");
    expect(T_ASSIGN);
    CxxVarTmpl* vt = A.make<CxxVarTmpl>();
    vt->name = name;
    vt->scope = sc;
    vt->params = std::move(params);
    vt->typeTok = 0;
    vt->initTok = at;
    vt->loc = l;
    u32 nest = 0;
    while (at < toks.n && (nest || k() != T_SEMI)) {
      if (k() == T_LPAREN || k() == T_LBRACK || k() == T_LBRACE)
        nest++;
      else if ((k() == T_RPAREN || k() == T_RBRACK || k() == T_RBRACE) && nest > 0)
        nest--;
      at++;
    }
    expect(T_SEMI);
    Ent* e = A.make<Ent>();
    e->k = Ent::VarTmpl;
    e->vtmpl = vt;
    e->depth = depth;
    e->loc = l;
    sc->setEnt(name, e);
    if (!inClass && sc == globalNs) {
      if (names.n <= name)
        names.resize(name + 1);
      undo.push(Undo{name, false, names[name]});
      names[name] = e;
    }
    return;
  }

  // 0b. C++17 deduction guide: template <...> [explicit[(expr)]] ClassName(...) -> ClassName<...>;
  {
    u32 sv = at;
    if (key() == K_explicit) {
      at++;
      if (k() == T_LPAREN)
        skipParens();
    }
    if (k() == T_IDENT && !key() && k(1) == T_LPAREN) {
      if (Ent* ce = cxxLookupName(peek().s))
        if (CxxClassTmpl* gct = entAsClassTmpl(ce)) {
          u32 pStart = at + 2;
          at++;
          skipParens();
          u32 pEnd = at - 1;
          if (accept(C_ARROW)) {
            CxxFuncTmpl* g = A.make<CxxFuncTmpl>();
            g->name = gct->name;
            g->scope = sc;
            g->params = std::move(params);
            g->reqTok = reqTok;
            g->paramStartTok = pStart;
            g->paramEndTok = pEnd;
            g->declTok = at;  // target type after '->'
            g->loc = l;
            gct->guides.push(g);
            while (at < toks.n && k() != T_SEMI)
              at++;
            accept(T_SEMI);
            return;
          }
        }
    }
    at = sv;
  }
  // 0. Alias template: template <...> using Name = Type;
  if (key() == K_using) {
    at++;
    Sym name = ident("alias template name");
    attributes();
    expect(T_ASSIGN);
    CxxAliasTmpl* atm = A.make<CxxAliasTmpl>();
    atm->name = name;
    atm->scope = sc;
    atm->params = std::move(params);
    atm->rhsTok = at;
    atm->reqTok = reqTok;
    atm->loc = l;
    u32 par = 0, ang = 0;
    while (at < toks.n && (par || ang || k() != T_SEMI)) {
      u16 tk = k();
      if (tk == T_LPAREN || tk == T_LBRACK)
        par++;
      else if ((tk == T_RPAREN || tk == T_RBRACK) && par > 0)
        par--;
      else if (par == 0) {
        if (tk == T_LT)
          ang++;
        else if (tk == T_GT && ang > 0)
          ang--;
        else if (tk == T_SHR && ang > 0)
          ang = ang >= 2 ? ang - 2 : 0;
      }
      at++;
    }
    expect(T_SEMI);
    Ent* e = A.make<Ent>();
    e->k = Ent::AliasTmpl;
    e->atmpl = atm;
    e->depth = depth;
    e->loc = l;
    sc->setEnt(name, e);
    if (!inClass && sc == globalNs) {
      if (names.n <= name)
        names.resize(name + 1);
      undo.push(Undo{name, false, names[name]});
      names[name] = e;
    }
    return;
  }

  // 1. Class template (primary, explicit specialization, or partial specialization)
  if (key() == K_class || key() == K_struct || key() == K_union) {
    cxxParseTemplateClassDecl(params, reqTok, sc, inClass, l);
    return;
  }

  // 2. Out-of-line member definition of a class template:
  //    template <typename T> [template <...>] [ret] [ns::]Cls<T>::member(...) { ... }
  if (!inClass && params.n > 0 && key() == K_template) {
    u32 innerTmplStart = at;
    at++;
    Vec<CxxTmplParam> innerParams;
    parseTemplateParams(innerParams);
    u32 scan = at;
    CxxClassTmpl* outCt = nullptr;
    u32 outAngStart = 0;
    while (scan < toks.n && toks[scan].k != T_LBRACE && toks[scan].k != T_SEMI && toks[scan].k != T_LPAREN) {
      if (toks[scan].k == T_IDENT && scan + 1 < toks.n && toks[scan + 1].k == T_LT) {
        CxxClassTmpl* cand = cxxLookupClassTmpl(nullptr, toks[scan].s);
        if (cand) {
          u32 afterAng = skipAngleBrackets(scan + 1);
          if (afterAng < toks.n && toks[afterAng].k == C_DCOLON) {
            outCt = cand;
            outAngStart = scan + 1;
            scan = afterAng + 1;
            continue;
          }
        }
      }
      scan++;
    }
    cxxSkipDeclOrBody();
    if (outCt) {
      CxxOutOfLineMember* om = A.make<CxxOutOfLineMember>();
      om->specArgsStart = outAngStart;
      if (outAngStart) {
        Vec<Pair<u32, u32>> aargs;
        cxxSplitAngleArgs(outAngStart, aargs);
        if (aargs.n != params.n) {
          om->isPartialSpec = true;
        } else {
          for (u32 ai = 0; ai < aargs.n; ai++) {
            u32 as = aargs[ai].first, ae = aargs[ai].second;
            if (ae > as && toks[ae - 1].k == T_ELLIPSIS)
              ae--;
            if (ae != as + 1 || toks[as].k != T_IDENT || toks[as].s != params[ai].name) {
              om->isPartialSpec = true;
              break;
            }
          }
        }
      }
      om->params = std::move(params);
      om->scope = sc;
      om->startTok = innerTmplStart;
      om->endTok = at;
      om->loc = l;
      outCt->outMembers.push(om);
      for (u32 ii = 0; ii < outCt->instances.n; ii++)
        if (outCt->instances[ii].second->state == 2)
          cxxReplayOutOfLineMember(om, outCt->instances[ii].second);
    }
    return;
  }
  if (!inClass && !inOutOfLineReplay && params.n > 0) {
    u32 scan = at;
    CxxClassTmpl* outCt = nullptr;
    u32 lastTmplEnd = 0;
    u32 lastAngStart = 0;
    u32 par = 0;
    while (scan < toks.n && toks[scan].k != T_LBRACE) {
      u16 tk = toks[scan].k;
      if ((tk == T_LPAREN || tk == T_ASSIGN || tk == T_SEMI) && par == 0) {
        // Check if the member name before '(' or '=' was preceded by ClsTmpl<...>::
        if (outCt && lastTmplEnd) {
          u32 j = lastTmplEnd;
          if (j < scan && toks[j].k == C_DCOLON) {
            j++;
            while (j + 1 < scan && toks[j].k == T_IDENT && toks[j + 1].k == C_DCOLON)
              j += 2;
            // Remaining tokens [j, scan) must be member name / ~Cls / operator...
            bool isMem = false;
            if (j < scan) {
              if (toks[j].k == T_TILDE && j + 2 == scan)
                isMem = true;
              else if (toks[j].k == T_IDENT && toks[j].s < kw.n && kw[toks[j].s] == K_operator)
                isMem = true;
              else if (toks[j].k == T_IDENT && j + 1 == scan)
                isMem = true;
            }
            if (isMem) {
              CxxOutOfLineMember* om = A.make<CxxOutOfLineMember>();
              om->specArgsStart = lastAngStart;
              if (lastAngStart) {
                Vec<Pair<u32, u32>> aargs;
                cxxSplitAngleArgs(lastAngStart, aargs);
                if (aargs.n != params.n) {
                  om->isPartialSpec = true;
                } else {
                  for (u32 ai = 0; ai < aargs.n; ai++) {
                    u32 as = aargs[ai].first, ae = aargs[ai].second;
                    if (ae > as && toks[ae - 1].k == T_ELLIPSIS)
                      ae--;
                    if (ae != as + 1 || toks[as].k != T_IDENT || toks[as].s != params[ai].name) {
                      om->isPartialSpec = true;
                      break;
                    }
                  }
                }
              }
              om->params = std::move(params);
              om->scope = sc;
              om->startTok = at;
              om->loc = l;
              cxxSkipDeclOrBody();
              om->endTok = at;
              outCt->outMembers.push(om);
              for (u32 ii = 0; ii < outCt->instances.n; ii++)
                if (outCt->instances[ii].second->state == 2)
                  cxxReplayOutOfLineMember(om, outCt->instances[ii].second);
              return;
            }
          }
        }
        break;
      }
      if (tk == T_IDENT && scan + 1 < toks.n && toks[scan + 1].k == T_LT) {
        CxxClassTmpl* cand = cxxLookupClassTmpl(nullptr, toks[scan].s);
        if (cand) {
          u32 afterAng = skipAngleBrackets(scan + 1);
          if (afterAng < toks.n && toks[afterAng].k == C_DCOLON) {
            outCt = cand;
            lastAngStart = scan + 1;
            lastTmplEnd = afterAng;
            scan = afterAng + 1;
            continue;
          }
        }
      }
      scan++;
    }
  }

  // 2b. Variable template: template <...> [static] [constexpr] Type name = expr;
  if (params.n > 0) {
    u32 scan = at;
    u32 eqPos = 0;
    u32 par = 0, ang = 0;
    bool sawParen = false;
    while (scan < toks.n && toks[scan].k != T_LBRACE && toks[scan].k != T_SEMI) {
      u16 tk = toks[scan].k;
      if (tk == T_LPAREN) {
        if (par == 0 && ang == 0)
          sawParen = true;
        par++;
      } else if (tk == T_RPAREN && par > 0) {
        par--;
      } else if (par == 0) {
        if (tk == T_LT && !(scan > at && toks[scan - 1].k == T_IDENT && toks[scan - 1].s < kw.n && kw[toks[scan - 1].s] == K_operator))
          ang++;
        else if (tk == T_GT && ang > 0)
          ang--;
        else if (tk == T_SHR && ang > 0)
          ang = ang >= 2 ? ang - 2 : 0;
        else if (tk == T_ASSIGN && ang == 0) {
          eqPos = scan;
          break;
        }
      }
      scan++;
    }
    if (!sawParen && !eqPos && scan < toks.n && toks[scan].k == T_LBRACE && scan > at &&
        toks[scan - 1].k == T_IDENT) {
      Sym name = toks[scan - 1].s;
      CxxVarTmpl* vt = A.make<CxxVarTmpl>();
      vt->name = name;
      vt->scope = sc;
      vt->params = std::move(params);
      vt->typeTok = at;
      vt->initTok = 0;
      vt->loc = l;
      at = scan;
      skipBraces();
      accept(T_SEMI);
      Ent* e = A.make<Ent>();
      e->k = Ent::VarTmpl;
      e->vtmpl = vt;
      e->depth = depth;
      e->loc = l;
      sc->setEnt(name, e);
      if (!inClass && sc == globalNs) {
        if (names.n <= name)
          names.resize(name + 1);
        undo.push(Undo{name, false, names[name]});
        names[name] = e;
      }
      return;
    }
    if (eqPos && !sawParen && eqPos > at && (toks[eqPos - 1].k == T_GT || toks[eqPos - 1].k == T_SHR)) {
      // Partial specialization of variable template: template<...> Type name<pat...> = expr;
      u32 angEnd = eqPos - 1;
      u32 angStart = angEnd;
      u32 angD = toks[angEnd].k == T_SHR ? 2 : 1;
      while (angStart > at && angD > 0) {
        angStart--;
        if (toks[angStart].k == T_GT)
          angD++;
        else if (toks[angStart].k == T_SHR)
          angD += 2;
        else if (toks[angStart].k == T_LT)
          angD--;
      }
      CxxVarTmpl* vt = nullptr;
      if (angStart > at && toks[angStart - 1].k == T_IDENT) {
        Ent* ve = cxxLookupInScope(sc, toks[angStart - 1].s, false);
        if (!ve)
          ve = cxxLookupName(toks[angStart - 1].s);
        if (ve && ve->k == Ent::VarTmpl)
          vt = ve->vtmpl;
      }
      at = eqPos + 1;
      u32 vnest = 0;
      while (at < toks.n && (vnest || k() != T_SEMI)) {
        if (k() == T_LPAREN || k() == T_LBRACK || k() == T_LBRACE)
          vnest++;
        else if ((k() == T_RPAREN || k() == T_RBRACK || k() == T_RBRACE) && vnest > 0)
          vnest--;
        at++;
      }
      expect(T_SEMI);
      if (vt) {
        CxxVarSpec* vsp = A.make<CxxVarSpec>();
        vsp->params = std::move(params);
        vsp->specArgsStart = angStart;
        vsp->specArgsEnd = eqPos;
        vsp->initTok = eqPos + 1;
        vsp->loc = l;
        vt->specs.push(vsp);
      }
      return;
    }
    u32 nameEnd = eqPos ? eqPos : (!sawParen && scan < toks.n && toks[scan].k == T_SEMI ? scan : 0);
    if (nameEnd && !sawParen && nameEnd > at && toks[nameEnd - 1].k == T_IDENT &&
        !(toks[nameEnd - 1].s < kw.n && kw[toks[nameEnd - 1].s] == K_operator)) {
      Sym name = toks[nameEnd - 1].s;
      CxxVarTmpl* vt = A.make<CxxVarTmpl>();
      vt->name = name;
      vt->scope = sc;
      vt->params = std::move(params);
      vt->typeTok = at;
      vt->initTok = eqPos ? eqPos + 1 : 0;
      vt->loc = l;
      at = eqPos ? eqPos + 1 : nameEnd;
      if (eqPos) {
        u32 vnest = 0;
        while (at < toks.n && (vnest || k() != T_SEMI)) {
          if (k() == T_LPAREN || k() == T_LBRACK || k() == T_LBRACE)
            vnest++;
          else if ((k() == T_RPAREN || k() == T_RBRACK || k() == T_RBRACE) && vnest > 0)
            vnest--;
          at++;
        }
      }
      expect(T_SEMI);
      Ent* e = A.make<Ent>();
      e->k = Ent::VarTmpl;
      e->vtmpl = vt;
      e->depth = depth;
      e->loc = l;
      sc->setEnt(name, e);
      if (!inClass && sc == globalNs) {
        if (names.n <= name)
          names.resize(name + 1);
        undo.push(Undo{name, false, names[name]});
        names[name] = e;
      }
      return;
    }
  }

  // 3. Explicit function template specialization: template <> ret name<args>(params) { ... }
  if (params.n == 0) {
    cxxParseTemplateExplicitSpec(sc, inClass, access, l);
    return;
  }

  // 4. Primary function template (free or member)
  u32 declTok = at;
  // Locate function name and parameter list '( ... )'
  u32 scan = at;
  Sym fnName = 0;
  u32 paramStart = 0, paramEnd = 0;
  while (scan < toks.n && toks[scan].k != T_LBRACE && toks[scan].k != T_SEMI) {
    if (toks[scan].k == T_IDENT && toks[scan].s < kw.n &&
        (kw[toks[scan].s] == K_explicit || kw[toks[scan].s] == K_decltype || kw[toks[scan].s] == K___decltype ||
         kw[toks[scan].s] == K___typeof__ || kw[toks[scan].s] == K_alignas || kw[toks[scan].s] == K___attribute__) &&
        scan + 1 < toks.n && toks[scan + 1].k == T_LPAREN) {
      u32 p = 1;
      scan += 2;
      while (scan < toks.n && p > 0) {
        p += toks[scan].k == T_LPAREN;
        p -= toks[scan].k == T_RPAREN;
        scan++;
      }
      continue;
    }
    if (toks[scan].k == T_LT &&
        !(scan > declTok && toks[scan - 1].k == T_IDENT && toks[scan - 1].s < kw.n && kw[toks[scan - 1].s] == K_operator)) {
      scan = skipAngleBrackets(scan);
      continue;
    }
    if (toks[scan].k == T_LPAREN) {
      // Check token(s) immediately before '(' (skipping any [[attr]] between name and '(')
      u32 nEnd = scan;
      while (nEnd > declTok + 1 && toks[nEnd - 1].k == T_RBRACK && toks[nEnd - 2].k == T_RBRACK) {
        u32 bd = 2;
        nEnd -= 2;
        while (nEnd > declTok && bd > 0) {
          nEnd--;
          if (toks[nEnd].k == T_RBRACK)
            bd++;
          else if (toks[nEnd].k == T_LBRACK)
            bd--;
        }
      }
      bool isConvOpTmpl = false;
      u32 opScan = declTok;
      while (opScan < nEnd && !(toks[opScan].k == T_IDENT && toks[opScan].s < kw.n && kw[toks[opScan].s] == K_operator))
        opScan++;
      if (opScan < nEnd) {
        u32 afterOp = opScan + 1;
        bool symOp = afterOp < toks.n &&
                     (toks[afterOp].k != T_IDENT ||
                      (toks[afterOp].s < kw.n && (kw[toks[afterOp].s] == K_new || kw[toks[afterOp].s] == K_delete)));
        if (symOp) {
          TokPos saved = savePos();
          at = opScan;
          fnName = parseOperatorName();
          attributes();
          if (at > scan && k() == T_LPAREN)
            scan = at;
          restorePos(saved);
        } else {
          isConvOpTmpl = true;
          fnName = strtab.intern("operator$");
        }
      } else if (nEnd > declTok && toks[nEnd - 1].k == T_IDENT) {
        fnName = toks[nEnd - 1].s;
      }
      (void)isConvOpTmpl;
      paramStart = scan + 1;
      u32 p = 1;
      u32 j = scan + 1;
      while (j < toks.n && p > 0) {
        p += toks[j].k == T_LPAREN;
        p -= toks[j].k == T_RPAREN;
        if (p == 0)
          break;
        j++;
      }
      paramEnd = j;
      break;
    }
    scan++;
  }
  if (!fnName || !paramStart) {
    if (scan < toks.n && toks[scan].k == T_SEMI) {
      at = scan + 1;
      return;
    }
    cError(l, "expected function template name and parameter list");
  }
  cxxSkipDeclOrBody();
  CxxFuncTmpl* ft = A.make<CxxFuncTmpl>();
  CxxScope* ftScope = sc;
  CStruct* ftOwner = inClass ? curClass : nullptr;
  if (!inClass && paramStart > declTok + 1) {
    // Check for out-of-line member function template: ret Cls::member(...)
    u32 qpos = paramStart - 2;
    if (qpos > declTok && toks[qpos - 1].k == C_DCOLON) {
      u32 qstart = qpos - 1;
      while (qstart > declTok && toks[qstart].k == C_DCOLON) {
        qstart--;
        if (toks[qstart].k == T_GT || toks[qstart].k == T_SHR) {
          u32 ang = toks[qstart].k == T_SHR ? 2 : 1;
          while (qstart > declTok && ang > 0) {
            qstart--;
            if (toks[qstart].k == T_GT)
              ang++;
            else if (toks[qstart].k == T_LT)
              ang--;
          }
          if (qstart > declTok)
            qstart--;
        }
        if (qstart > declTok && toks[qstart - 1].k == C_DCOLON)
          qstart--;
        else
          break;
      }
      TokPos sv = savePos();
      at = qstart;
      CxxScope* qsc = nullptr;
      u32 qoff = 0;
      if (peekScopePrefix(0, qsc, qoff) && qsc->isClass && qsc->cls) {
        ftScope = qsc;
        ftOwner = qsc->cls;
      } else if (inOutOfLineReplay && replayClass && toks[qstart].k == T_IDENT && toks[qstart].s == replayClass->name) {
        ftScope = replayClass->scope;
        ftOwner = replayClass;
      }
      restorePos(sv);
    }
  }
  bool ftHasBody = at > declTok && toks[at - 1].k == T_RBRACE;
  ft->name = fnName;
  ft->scope = ftScope;
  ft->owner = ftOwner;
  ft->friendClass = ftHasBody ? friendCls : nullptr;
  for (u32 ti = declTok; ti < paramStart; ti++)
    if (toks[ti].k == T_IDENT && toks[ti].s < kw.n && kw[toks[ti].s] == K_static)
      ft->isStatic = true;
  ft->access = access;
  ft->params = std::move(params);
  ft->declTok = declTok;
  ft->reqTok = reqTok;
  ft->paramStartTok = paramStart;
  ft->paramEndTok = paramEnd;
  ft->endTok = at;
  ft->loc = l;
  bool isCtorTmpl = ftOwner && fnName == ftOwner->name;
  if (isCtorTmpl && inClass) {
    ftOwner->ctorTmpls.push(ft);
    ftOwner->hasUserCtor = true;
    return;
  }
  if (inClass && curClass && std::string_view(S(fnName)) == "operator$") {
    ft->isConvOp = true;
    curClass->convOpTmpls.push(ft);
    return;
  }
  Vec<CxxFuncTmpl*>* targetList = nullptr;
  if (isCtorTmpl) {
    targetList = &ftOwner->ctorTmpls;
  } else {
    Ent* ov = cxxEnsureOverloadEnt(ftScope, fnName, l);
    if (!ov->ftmpls)
      ov->ftmpls = A.make<Vec<CxxFuncTmpl*>>();
    targetList = ov->ftmpls;
  }
  if (ftHasBody) {
    auto countTopCommas = [&](u32 s, u32 e) -> u32 {
      u32 c = 0, p = 0, ang = 0;
      for (u32 i = s; i < e; i++) {
        u16 tk = toks[i].k;
        if (tk == T_LPAREN)
          p++;
        else if (tk == T_RPAREN && p)
          p--;
        else if (tk == T_LT)
          ang++;
        else if (tk == T_GT && ang)
          ang--;
        else if (tk == T_COMMA && !p && !ang)
          c++;
      }
      return c;
    };
    auto lastTypeIdent = [&](u32 s, u32 e) -> Sym {
      u32 lastComma = s;
      u32 p = 0, ang = 0;
      for (u32 i = s; i < e; i++) {
        u16 tk = toks[i].k;
        if (tk == T_LPAREN)
          p++;
        else if (tk == T_RPAREN && p)
          p--;
        else if (tk == T_LT)
          ang++;
        else if (tk == T_GT && ang)
          ang--;
        else if (tk == T_COMMA && !p && !ang)
          lastComma = i + 1;
      }
      Sym id = 0;
      for (u32 i = lastComma; i < e; i++)
        if (toks[i].k == T_IDENT && !(toks[i].s < kw.n && kw[toks[i].s]))
          id = toks[i].s;
      return id;
    };
    u32 ftCommas = countTopCommas(ft->paramStartTok, ft->paramEndTok);
    Sym ftLastId = lastTypeIdent(ft->paramStartTok, ft->paramEndTok);
    for (CxxFuncTmpl* ex : *targetList) {
      bool exHasBody = ex->endTok > ex->declTok && toks[ex->endTok - 1].k == T_RBRACE;
      if (!exHasBody && ex->params.n == ft->params.n && ex->owner == ft->owner) {
        bool sameKinds = true;
        for (u32 i = 0; i < ft->params.n; i++)
          if (ex->params[i].isType != ft->params[i].isType)
            sameKinds = false;
        if (!sameKinds || countTopCommas(ex->paramStartTok, ex->paramEndTok) != ftCommas)
          continue;
        Sym exLastId = lastTypeIdent(ex->paramStartTok, ex->paramEndTok);
        if (exLastId && ftLastId && exLastId != ftLastId &&
            !(ftLastId == exLastId) &&
            std::string_view(S(exLastId)).find("_tag") != std::string_view::npos &&
            std::string_view(S(ftLastId)).find("_tag") != std::string_view::npos)
          continue;
        for (u32 i = 0; i < ft->params.n; i++)
          if (!ft->params[i].defStart && ex->params[i].defStart) {
            ft->params[i].defStart = ex->params[i].defStart;
            ft->params[i].defEnd = ex->params[i].defEnd;
          }
        if (!ex->declParamStart) {
          ex->declParamStart = ex->paramStartTok;
          ex->declParamEnd = ex->paramEndTok;
        }
        ex->params = std::move(ft->params);
        ex->declTok = ft->declTok;
        ex->paramStartTok = ft->paramStartTok;
        ex->paramEndTok = ft->paramEndTok;
        ex->endTok = ft->endTok;
        if (ex->instances.n) {
          u32 bpos = ex->paramEndTok + 1;
          u32 cpos = 0;
          u32 bpar = 0;
          while (bpos < ex->endTok && toks[bpos].k != T_LBRACE) {
            if (toks[bpos].k == T_LPAREN)
              bpar++;
            else if (toks[bpos].k == T_RPAREN && bpar)
              bpar--;
            else if (isCtorTmpl && !cpos && !bpar && toks[bpos].k == T_COLON)
              cpos = bpos;
            bpos++;
          }
          if (bpos < ex->endTok && toks[bpos].k == T_LBRACE) {
            for (auto& inst : ex->instances) {
              CxxFunc* icf = inst.second;
              if (!icf || icf->defined)
                continue;
              for (u32 bi = 0; bi < ex->params.n && bi < icf->tmplBindings.n; bi++)
                icf->tmplBindings[bi].first = ex->params[bi].name;
              // Copy parameter names from the out-of-line definition
              u32 pi = 0, pStart = ex->paramStartTok, pp = 0, pa = 0;
              for (u32 ti = ex->paramStartTok; ti <= ex->paramEndTok && pi < icf->params.n; ti++) {
                bool atEnd = (ti == ex->paramEndTok) || (pp == 0 && pa == 0 && toks[ti].k == T_COMMA);
                if (atEnd) {
                  Sym pnm = 0;
                  for (u32 j = pStart; j < ti; j++) {
                    if (toks[j].k == T_ASSIGN)
                      break;
                    if (toks[j].k == T_IDENT && !(toks[j].s < kw.n && kw[toks[j].s]))
                      pnm = toks[j].s;
                  }
                  if (pnm)
                    icf->params[pi].name = pnm;
                  pi++;
                  pStart = ti + 1;
                } else {
                  u16 tk = toks[ti].k;
                  if (tk == T_LPAREN)
                    pp++;
                  else if (tk == T_RPAREN && pp)
                    pp--;
                  else if (tk == T_LT)
                    pa++;
                  else if (tk == T_GT && pa)
                    pa--;
                }
              }
              icf->bodyTok = bpos;
              if (cpos)
                icf->initListTok = cpos;
              if (icf->fn && (!icf->fn->pub || ext(icf->fn->name)->used))
                cxxDefineTmplFuncBody(icf);
            }
          }
        }
        return;
      }
    }
  }
  targetList->push(ft);
  if (isCtorTmpl)
    return;
  for (CxxScope* psc = ftScope; psc && psc->isInline && psc->parent; psc = psc->parent) {
    Ent* existing = psc->parent->findEnt(ft->name);
    if (existing && existing->k != Ent::Overload && existing->k != Ent::Func_)
      continue;
    Ent* pov = cxxEnsureOverloadEnt(psc->parent, ft->name, l);
    if (!pov->ftmpls)
      pov->ftmpls = A.make<Vec<CxxFuncTmpl*>>();
    bool dup = false;
    for (CxxFuncTmpl* ex : *pov->ftmpls)
      if (ex == ft)
        dup = true;
    if (!dup)
      pov->ftmpls->push(ft);
  }
}

void CParser::cxxSkipStmt() {
  attributes();
  if (k() == T_LBRACE) {
    skipBraces();
    return;
  }
  if (key() == K_if) {
    at++;
    if (key() == K_constexpr)
      at++;
    if (k() == T_LPAREN)
      skipParens();
    cxxSkipStmt();
    if (acceptKey(K_else))
      cxxSkipStmt();
    return;
  }
  if (key() == K_for || key() == K_while || key() == K_switch) {
    at++;
    if (k() == T_LPAREN)
      skipParens();
    cxxSkipStmt();
    return;
  }
  if (key() == K_do) {
    at++;
    cxxSkipStmt();
    if (acceptKey(K_while) && k() == T_LPAREN)
      skipParens();
    accept(T_SEMI);
    return;
  }
  while (at < toks.n && k() != T_SEMI && k() != T_RBRACE)
    if (k() == T_LPAREN)
      skipParens();
    else if (k() == T_LBRACE)
      skipBraces();
    else
      at++;
  accept(T_SEMI);
}

}  // namespace rivr_c
