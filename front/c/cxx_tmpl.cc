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
          p.valEnumScope = sp.enumScope;
          p.valRank = sp.rank;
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
              bool isRef = false, isConst = false, isRvalRef = false;
              u8 rk = 0;
              a.ty = typeName_(&rk, &isRef, &isConst, &isRvalRef, &a.ptrConst, &a.enumScope);
              a.cnst = isConst;
              a.isRef = isRef;
              a.isRvalRef = isRvalRef;
              a.rank = rk;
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
                  e = num((u64)cv, e->ty->plain(), e->loc);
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
      bool isRef = false, isConst = false, isRvalRef = false;
      u8 rk = 0;
      a.ty = typeName_(&rk, &isRef, &isConst, &isRvalRef, &a.ptrConst, &a.enumScope);
      a.cnst = isConst;
      a.isRef = isRef;
      a.isRvalRef = isRvalRef;
      a.rank = rk;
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
          e = num((u64)cv, e->ty->plain(), e->loc);
      }
      if (e->k != EK::Int)
        cError(e->loc, "non-type template argument must be an integer constant");
      a.val = (i64)e->ival;
      Type* vty = e->ty;
      a.rank = e->cRank;
      if (expectedParams && idx < expectedParams->n) {
        if ((*expectedParams)[idx].valTy) {
          vty = (*expectedParams)[idx].valTy;
          a.enumScope = (*expectedParams)[idx].valEnumScope;
          a.rank = (*expectedParams)[idx].valRank;
        } else if ((*expectedParams)[idx].depTyParam) {
          for (u32 j = 0; j < idx && j < args.n; j++)
            if ((*expectedParams)[j].name == (*expectedParams)[idx].depTyParam && args[j].isType) {
              vty = args[j].ty;
              a.enumScope = args[j].enumScope;
              a.rank = args[j].rank;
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
    e->ptrConst = arg.ptrConst;
    e->isRef = arg.isRef;
    e->isRvalRef = arg.isRvalRef;
    e->rank = arg.rank;
    e->enumScope = arg.enumScope;
    e->isTmplParam = true;
  } else {
    Ent* e = bind(name, Ent::Enum, arg.valTy ? arg.valTy : types.ti32, l);
    e->val = arg.val;
    e->enumScope = arg.enumScope;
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
    bool isRef = false, isConst = false, isRvalRef = false;
    u8 rk = 0;
    a.ty = typeName_(&rk, &isRef, &isConst, &isRvalRef, &a.ptrConst, &a.enumScope);
    a.cnst = isConst;
    a.isRef = isRef;
    a.isRvalRef = isRvalRef;
    a.rank = rk;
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
    a.valTy = p.valTy ? p.valTy : e->ty;
    a.rank = p.valTy ? p.valRank : e->cRank;
    a.enumScope = p.valEnumScope;
  }
  leave(mark);
  curClass = savedCls;
  curNs = savedNs;
  restorePos(savedPos);
  return a;
}

bool CParser::cxxMatchPattern(u32 pStart, u32 pEnd, CxxTmplArg actual, const Vec<CxxTmplParam>& tparams,
                              Vec<bool>& bound, Vec<CxxTmplArg>& deduced, CxxScope* scope, bool isFuncParam) {
  CxxTmplArg origActual = actual;
  u32 s = pStart, e = pEnd;
  if (s >= e)
    return false;
  // Strip '= default' for function parameters
  if (isFuncParam) {
    u32 par = 0, ang = 0;
    for (u32 i = s; i < e; i++) {
      u16 tk = toks[i].k;
      if (tk == T_LPAREN || tk == T_LBRACK)
        par++;
      else if ((tk == T_RPAREN || tk == T_RBRACK) && par > 0)
        par--;
      else if (par == 0) {
        if (tk == T_LT)
          ang++;
        else if (tk == T_GT && ang > 0)
          ang--;
        else if (tk == T_ASSIGN && ang == 0) {
          e = i;
          break;
        }
      }
    }
  }
  if (s >= e)
    return false;

  // Non-type argument matching
  if (!actual.isType) {
    if (e - s == 1 && toks[s].k == T_IDENT) {
      i32 idx = cxxFindTmplParam(toks[s].s, tparams);
      if (idx >= 0 && !tparams[idx].isType) {
        if (bound[idx])
          return deduced[idx].val == actual.val;
        bound[idx] = true;
        deduced[idx] = actual;
        if (tparams[idx].valTy) {
          deduced[idx].valTy = tparams[idx].valTy;
          deduced[idx].rank = tparams[idx].valRank;
        }
        return true;
      }
    }
    i64 pv = 0;
    return tryEvalNonTypePattern(s, scope, pv) && pv == actual.val;
  }

  // Strip leading cv/typename qualifiers
  auto kwAt = [&](u32 idx) -> u8 {
    if (idx >= toks.n || toks[idx].k != T_IDENT || toks[idx].s >= kw.n)
      return K_NONE;
    return kw[toks[idx].s];
  };
  bool patConst = false, patVol = false;
  while (s < e && (kwAt(s) == K_const || kwAt(s) == K_volatile || kwAt(s) == K_typename)) {
    if (kwAt(s) == K_const)
      patConst = true;
    else if (kwAt(s) == K_volatile)
      patVol = true;
    s++;
  }
  if (s >= e)
    return false;

  // Check function type / function pointer pattern: <ret> ( * [name] ) ( <params> ) or <ret> ( <params> ),
  // or a member function's <ret> ( <class> :: * [name] ) ( <params> ) [const]
  const MemberPtrInfo* memFn = findMemberPtr(actual.ty);
  if (memFn && !isFnType(memFn->elem))
    memFn = nullptr;
  if (memFn && isFuncParam && e >= s + 3 && kwAt(e - 1) == K_const && toks[e - 2].k == T_RPAREN)
    e--;
  if (e >= s + 3 && toks[e - 1].k == T_RPAREN) {
    Type* fpt = actual.ty->plain();
    bool isFnPtr = (fpt->kind == Type::Ptr || fpt->kind == Type::Void) && fpt->elem && fpt->elem->plain()->kind == Type::Fn;
    if (memFn)
      fpt = memFn->elem->elem;
    else if (isFnPtr)
      fpt = fpt->elem->plain();
    if (fpt->kind == Type::Fn) {
      // Find matching '(' for the trailing parameter list '(...)'
      u32 par = 0, pOpen = e;
      for (u32 i = e; i-- > s;) {
        if (toks[i].k == T_RPAREN)
          par++;
        else if (toks[i].k == T_LPAREN) {
          if (--par == 0) {
            pOpen = i;
            break;
          }
        }
      }
      u32 retEnd = 0;
      if ((isFuncParam || memFn) && pOpen > s + 2 && toks[pOpen - 1].k == T_RPAREN) {
        u32 ptrOpen = pOpen - 1;
        while (ptrOpen > s && toks[ptrOpen].k != T_LPAREN)
          ptrOpen--;
        if (ptrOpen > s && !memFn && toks[ptrOpen + 1].k == T_STAR)
          retEnd = ptrOpen;
        if (memFn) {
          u32 dc = pOpen;
          while (dc > ptrOpen && toks[dc].k != C_DCOLON)
            dc--;
          CxxTmplArg clsArg;
          clsArg.isType = true;
          clsArg.ty = memFn->cls->ty;
          if (dc == ptrOpen || !cxxMatchPattern(ptrOpen + 1, dc, clsArg, tparams, bound, deduced, scope, false))
            return false;
          retEnd = ptrOpen;
        }
      } else if (!isFuncParam && !memFn && pOpen > s && pOpen < e) {
        retEnd = pOpen;
      }
      if (retEnd > s) {
        CxxTmplArg retArg;
        retArg.isType = true;
        retArg.ty = fpt->elem;
        if (!cxxMatchPattern(s, retEnd, retArg, tparams, bound, deduced, scope, true))
          return false;
        // Split parameter patterns inside (pOpen + 1, e - 1)
        Vec<Pair<u32, u32>> ppats;
        u32 ps = pOpen + 1, pdepth = 0, ang = 0;
        for (u32 i = ps; i < e - 1; i++) {
          u16 tk = toks[i].k;
          if (tk == T_LPAREN || tk == T_LBRACK)
            pdepth++;
          else if ((tk == T_RPAREN || tk == T_RBRACK) && pdepth)
            pdepth--;
          else if (!pdepth && tk == T_LT)
            ang++;
          else if (!pdepth && tk == T_GT && ang)
            ang--;
          else if (!pdepth && !ang && tk == T_COMMA) {
            ppats.push(makePair(ps, i));
            ps = i + 1;
          }
        }
        if (ps < e - 1)
          ppats.push(makePair(ps, e - 1));
        if (e - ps > 3 && toks[e - 2].k == T_ELLIPSIS && toks[e - 3].k == T_ELLIPSIS)
          return false;
        bool hasPackParam = ppats.n && toks[ppats.back().second - 1].k == T_ELLIPSIS;
        u32 fixedN = hasPackParam ? ppats.n - 1 : ppats.n;
        if (fpt->params.n < fixedN || (!hasPackParam && fpt->params.n != fixedN))
          return false;
        for (u32 j = 0; j < fixedN; j++) {
          CxxTmplArg parg;
          parg.isType = true;
          parg.ty = fpt->params[j];
          if (!cxxMatchPattern(ppats[j].first, ppats[j].second, parg, tparams, bound, deduced, scope, true))
            return false;
        }
        if (hasPackParam) {
          u32 ps0 = ppats.back().first, pe0 = ppats.back().second - 1;
          if (pe0 > ps0 && toks[ps0].k == T_IDENT) {
            i32 pidx = cxxFindTmplParam(toks[ps0].s, tparams);
            if (pidx >= 0 && tparams[pidx].isPack) {
              CxxTmplArg pk;
              pk.isType = true;
              pk.isPack = true;
              pk.packElems = A.make<Vec<CxxTmplArg>>();
              for (u32 j = fixedN; j < fpt->params.n; j++) {
                CxxTmplArg ea;
                ea.isType = true;
                ea.ty = fpt->params[j];
                pk.packElems->push(ea);
              }
              bound[pidx] = true;
              deduced[pidx] = pk;
            }
          }
        }
        return true;
      }
    }
  }

  // Check array reference pattern: <elem> ( & [name] ) [ <N> ]
  if (isFuncParam && e >= s + 6 && toks[e - 1].k == T_RBRACK) {
    u32 lb = e - 1;
    while (lb > s && toks[lb].k != T_LBRACK)
      lb--;
    if (lb > s + 2 && toks[lb - 1].k == T_RPAREN) {
      u32 lp = lb - 1;
      while (lp > s && toks[lp].k != T_LPAREN)
        lp--;
      if (lp > s && toks[lp + 1].k == T_AMP) {
        Type* aty = actual.ty->plain();
        if (aty->kind != Type::Array)
          return false;
        CxxTmplArg elemArg;
        elemArg.isType = true;
        elemArg.ty = aty->elem;
        elemArg.cnst = actual.cnst;
        elemArg.rank = actual.rank;
        bool elemMentions = false;
        for (u32 ti = s; ti < lp; ti++)
          if (toks[ti].k == T_IDENT && cxxFindTmplParam(toks[ti].s, tparams) >= 0)
            elemMentions = true;
        if (elemMentions && !cxxMatchPattern(s, lp, elemArg, tparams, bound, deduced, scope, false))
          return false;
        CxxTmplArg lenArg;
        lenArg.isType = false;
        lenArg.val = (i64)aty->len;
        lenArg.valTy = tuintptr();
        return cxxMatchPattern(lb + 1, e - 1, lenArg, tparams, bound, deduced, scope, false);
      }
    }
  }

  // Check array pattern: <elem> [ <N> ] or <elem> [ ]
  if (!isFuncParam && e >= s + 3 && toks[e - 1].k == T_RBRACK) {
    u32 lb = e - 1;
    while (lb > s && toks[lb].k != T_LBRACK)
      lb--;
    if (lb > s && toks[lb].k == T_LBRACK) {
      Type* aty = actual.ty->plain();
      if (aty->kind != Type::Array || actual.isRef)
        return false;
      if (lb + 1 == e - 1) {
        if (aty->len != 0)
          return false;
      } else {
        if (aty->len == 0)
          return false;
        CxxTmplArg lenArg;
        lenArg.isType = false;
        lenArg.val = (i64)aty->len;
        lenArg.valTy = tuintptr();
        if (!cxxMatchPattern(lb + 1, e - 1, lenArg, tparams, bound, deduced, scope, false))
          return false;
      }
      CxxTmplArg elemArg;
      elemArg.isType = true;
      elemArg.ty = aty->elem;
      elemArg.cnst = actual.cnst;
      elemArg.rank = actual.rank;
      return cxxMatchPattern(s, lb, elemArg, tparams, bound, deduced, scope, false);
    }
  }

  // Pointer-to-member pattern: <T> <C> :: * [name]
  if (isFuncParam && e >= s + 5 && toks[e - 1].k == T_IDENT && kwAt(e - 1) == K_NONE && toks[e - 2].k == T_STAR && toks[e - 3].k == C_DCOLON)
    e--;
  if (e >= s + 4 && toks[e - 1].k == T_STAR && toks[e - 2].k == C_DCOLON) {
    const MemberPtrInfo* mi = findMemberPtr(actual.ty);
    if (!mi || !mi->cls)
      return false;
    CxxTmplArg elemArg;
    elemArg.isType = true;
    elemArg.ty = mi->elem;
    CxxTmplArg clsArg;
    clsArg.isType = true;
    clsArg.ty = mi->cls->ty;
    return cxxMatchPattern(s, e - 3, elemArg, tparams, bound, deduced, scope, false) &&
           cxxMatchPattern(e - 3, e - 2, clsArg, tparams, bound, deduced, scope, false);
  }

  // Strip trailing parameter name (for function parameters)
  if (isFuncParam && e > s + 1 && toks[e - 1].k == T_IDENT) {
    u8 kwk = toks[e - 1].s < kw.n ? kw[toks[e - 1].s] : (u8)K_NONE;
    if (kwk == K_NONE)
      e--;
  }

  // Check trailing '&' or '&&' (reference) — only when angle brackets in [s, e) are balanced
  auto hasUnclosedAngle = [&](u32 a, u32 b) -> bool {
    u32 ang = 0;
    for (u32 k = a; k < b; k++)
      if (toks[k].k == T_LT)
        ang++;
      else if (toks[k].k == T_GT && ang)
        ang--;
      else if (toks[k].k == T_SHR && ang)
        ang = ang >= 2 ? ang - 2 : 0;
    return ang > 0;
  };
  bool isRef = false, isRvalRef = false;
  if (!hasUnclosedAngle(s, e)) {
    while (e > s) {
      if (toks[e - 1].k == T_ANDAND) {
        isRef = true;
        isRvalRef = true;
        e--;
      } else if (toks[e - 1].k == T_AMP) {
        isRef = true;
        isRvalRef = false;
        e--;
      } else if (toks[e - 1].k == T_IDENT && toks[e - 1].s < kw.n && (kw[toks[e - 1].s] == K_const || kw[toks[e - 1].s] == K_volatile)) {
        if (kw[toks[e - 1].s] == K_const)
          patConst = true;
        else
          patVol = true;
        e--;
      } else {
        break;
      }
    }
  }
  if (s >= e)
    return false;

  if (!isFuncParam) {
    if (isRef) {
      if (!actual.isRef || actual.isRvalRef != isRvalRef)
        return false;
      actual.isRef = false;
      actual.isRvalRef = false;
    } else if (actual.isRef) {
      // Pattern without '&' can still match a bare template type parameter T (binding T to U&/U&&)
      if (!(e - s == 1 && toks[s].k == T_IDENT && cxxFindTmplParam(toks[s].s, tparams) >= 0))
        return false;
    }
  }

  // Decay array argument for non-reference function parameters
  if (isFuncParam && !isRef && actual.ty->plain()->kind == Type::Array) {
    actual.ty = types.ptr(actual.ty->plain()->elem);
    actual.ptrConst = actual.cnst;
    actual.cnst = false;
  }

  // Peel trailing '*' pointers
  u32 ptrs = 0;
  if (!hasUnclosedAngle(s, e)) {
    while (e > s) {
      if (toks[e - 1].k == T_STAR) {
        ptrs++;
        e--;
      } else if (toks[e - 1].k == T_IDENT && toks[e - 1].s < kw.n && (kw[toks[e - 1].s] == K_const || kw[toks[e - 1].s] == K_volatile)) {
        e--;
      } else {
        break;
      }
    }
  }
  for (u32 i = 0; i < ptrs; i++) {
    Type* pt = actual.ty->plain();
    if (pt->kind != Type::Ptr)
      return false;
    actual.ty = pt->elem;
    if (i + 1 < ptrs)
      actual.rank = 0;
  }
  // Strip trailing const again (e.g. `const T*`)
  while (e > s && toks[e - 1].k == T_IDENT && toks[e - 1].s < kw.n &&
         (kw[toks[e - 1].s] == K_const || kw[toks[e - 1].s] == K_volatile)) {
    if (kw[toks[e - 1].s] == K_const)
      patConst = true;
    else if (kw[toks[e - 1].s] == K_volatile)
      patVol = true;
    e--;
  }
  if (s >= e)
    return false;

  if (ptrs == 1) {
    if (patConst) {
      if (!isFuncParam && !actual.ptrConst)
        return false;
      actual.cnst = false;
    } else {
      actual.cnst = actual.ptrConst;
    }
    actual.ptrConst = false;
  }

  if (!isFuncParam && patConst && !ptrs && !isRef) {
    if (!actual.cnst)
      return false;
    actual.cnst = false;
  }
  if (!isFuncParam && patVol && !ptrs && !isRef) {
    if (!actual.ty->vol)
      return false;
    actual.ty = actual.ty->plain();
  }

  // Single identifier: template type param or concrete type
  if (e - s == 1 && toks[s].k == T_IDENT) {
    i32 idx = cxxFindTmplParam(toks[s].s, tparams);
    if (idx >= 0 && tparams[idx].isType) {
      CxxTmplArg cand = actual;
      if (isFuncParam) {
        if (isRvalRef && !patConst && !ptrs && actual.isRef) {
          // Forwarding reference U&& with lvalue argument -> deduce U = T& (preserving const)
          cand.isRef = true;
          cand.isRvalRef = false;
        } else {
          cand.isRef = false;
          cand.isRvalRef = false;
          if ((!isRef && !ptrs) || patConst)
            cand.cnst = false;
        }
      }
      if (bound[idx]) {
        if (!cxxTmplArgEq(deduced[idx], cand))
          return false;
        if (!deduced[idx].rank && cand.rank)
          deduced[idx].rank = cand.rank;
        return true;
      }
      bound[idx] = true;
      deduced[idx] = cand;
      return true;
    }
  }

  // Class template pattern: [::] [ns::]* ClsTmpl < A1, A2, ... >
  {
    u32 i = s;
    CxxScope* qsc = nullptr;
    if (i < e && toks[i].k == C_DCOLON) {
      qsc = globalNs;
      i++;
    }
    while (i + 1 < e && toks[i].k == T_IDENT && toks[i + 1].k == C_DCOLON) {
      if (qsc) {
        qsc = cxxLookupScopeIn(qsc, toks[i].s);
      } else {
        for (CxxScope* sc = scope; sc && !qsc; sc = sc->parent)
          qsc = cxxLookupScopeIn(sc, toks[i].s);
        if (!qsc)
          qsc = cxxLookupScope(toks[i].s);
      }
      if (!qsc)
        break;
      i += 2;
    }
    if (i + 1 < e && toks[i].k == T_IDENT && toks[i + 1].k == T_LT) {
      u32 afterAng = skipAngleBrackets(i + 1);
      if (afterAng == e || (e < toks.n && toks[e].k == T_SHR && afterAng == e + 1)) {
        CxxClassTmpl* ct = nullptr;
        i32 tmplParamIdx = -1;
        if (!qsc) {
          i32 pi = cxxFindTmplParam(toks[i].s, tparams);
          if (pi >= 0 && tparams[pi].isTmplTmpl)
            tmplParamIdx = pi;
        }
        Ent* ae = nullptr;
        if (tmplParamIdx < 0) {
          if (qsc) {
            Ent* qe = cxxLookupInScope(qsc, toks[i].s, false);
            if (qe && qe->k == Ent::AliasTmpl)
              ae = qe;
            else
              ct = cxxLookupClassTmpl(qsc, toks[i].s);
          } else {
            for (CxxScope* sc = scope; sc && !ct && !ae; sc = sc->parent)
              if (Ent* se = cxxLookupInScope(sc, toks[i].s, false); se && se->k == Ent::AliasTmpl)
                ae = se;
              else
                ct = cxxLookupClassTmpl(sc, toks[i].s);
            if (!ct && !ae) {
              ct = cxxLookupClassTmpl(nullptr, toks[i].s);
              if (!ct)
                ae = cxxLookupName(toks[i].s);
            }
          }
        }
        // Alias template pattern: Alias<A1, ...> where Alias = ClsTmpl<...>
        if (!ct && tmplParamIdx < 0) {
          if (ae && ae->k == Ent::AliasTmpl && ae->atmpl && actual.ty->plain()->kind == Type::Struct) {
            CxxAliasTmpl* atm = ae->atmpl;
            CStruct* cs = (CStruct*)actual.ty->plain()->sd;
            u32 r = atm->rhsTok;
            CxxScope* rqsc = nullptr;
            if (r < toks.n && toks[r].k == C_DCOLON) {
              rqsc = globalNs;
              r++;
            }
            while (r + 1 < toks.n && toks[r].k == T_IDENT && toks[r + 1].k == C_DCOLON) {
              rqsc = rqsc ? cxxLookupScopeIn(rqsc, toks[r].s)
                          : ([&]() {
                              CxxScope* f = nullptr;
                              for (CxxScope* sc = atm->scope; sc && !f; sc = sc->parent)
                                f = cxxLookupScopeIn(sc, toks[r].s);
                              return f ? f : cxxLookupScope(toks[r].s);
                            })();
              if (!rqsc)
                break;
              r += 2;
            }
            if (r + 1 < toks.n && toks[r].k == T_IDENT && toks[r + 1].k == T_LT) {
              CxxClassTmpl* rct = rqsc ? cxxLookupClassTmpl(rqsc, toks[r].s) : nullptr;
              if (!rct && !rqsc) {
                for (CxxScope* sc = atm->scope; sc && !rct; sc = sc->parent)
                  rct = cxxLookupClassTmpl(sc, toks[r].s);
                if (!rct)
                  rct = cxxLookupClassTmpl(nullptr, toks[r].s);
              }
              if (rct && cs->tmpl == rct) {
                Vec<Pair<u32, u32>> callArgs, rhsArgs;
                cxxSplitAngleArgs(i + 1, callArgs);
                cxxSplitAngleArgs(r + 1, rhsArgs);
                if (rhsArgs.n <= cs->tmplArgs.n) {
                  bool ok = true;
                  for (u32 rk = 0; rk < rhsArgs.n && ok; rk++) {
                    u32 rs = rhsArgs[rk].first, re = rhsArgs[rk].second;
                    if (re == rs + 1 && toks[rs].k == T_IDENT) {
                      i32 ap = cxxFindTmplParam(toks[rs].s, atm->params);
                      if (ap >= 0 && (u32)ap < callArgs.n) {
                        if (!cxxMatchPattern(callArgs[ap].first, callArgs[ap].second, cs->tmplArgs[rk], tparams,
                                             bound, deduced, scope, false))
                          ok = false;
                      }
                    }
                  }
                  if (ok)
                    return true;
                }
              }
            }
          }
        }
        if (ct || tmplParamIdx >= 0) {
          Type* aty = actual.ty->plain();
          if (isFuncParam && aty->kind == Type::Void)
            return true;
          if (aty->kind != Type::Struct)
            return false;
          CStruct* cs = (CStruct*)aty->sd;
          Vec<Pair<u32, u32>> patArgs;
          cxxSplitAngleArgs(i + 1, patArgs);
          bool hasPatPack = patArgs.n && patArgs.back().second > patArgs.back().first &&
                            toks[patArgs.back().second - 1].k == T_ELLIPSIS;
          u32 fixedN = hasPatPack ? patArgs.n - 1 : patArgs.n;
          auto tryMatchCS = [&](CStruct* cand) -> bool {
            if (!cand || (tmplParamIdx < 0 && cand->tmpl != ct))
              return false;
            if (hasPatPack ? (cand->tmplArgs.n < fixedN) : (patArgs.n > cand->tmplArgs.n))
              return false;
            Vec<bool> sb;
            Vec<CxxTmplArg> sd;
            for (u32 k = 0; k < bound.n; k++) {
              sb.push(bound[k]);
              sd.push(deduced[k]);
            }
            for (u32 k = 0; k < fixedN; k++)
              if (!cxxMatchPattern(patArgs[k].first, patArgs[k].second, cand->tmplArgs[k], tparams, bound, deduced, scope, false)) {
                for (u32 j = 0; j < sb.n; j++) {
                  bound[j] = sb[j];
                  deduced[j] = sd[j];
                }
                return false;
              }
            if (hasPatPack) {
              u32 ps = patArgs.back().first, pe = patArgs.back().second - 1;
              i32 pidx = (pe == ps + 1 && toks[ps].k == T_IDENT) ? cxxFindTmplParam(toks[ps].s, tparams) : -1;
              if (pidx < 0 || !tparams[pidx].isPack) {
                for (u32 j = 0; j < sb.n; j++) {
                  bound[j] = sb[j];
                  deduced[j] = sd[j];
                }
                return false;
              }
              CxxTmplArg pk;
              pk.isType = tparams[pidx].isType;
              pk.isPack = true;
              pk.packElems = A.make<Vec<CxxTmplArg>>();
              for (u32 j = fixedN; j < cand->tmplArgs.n; j++)
                pk.packElems->push(cand->tmplArgs[j]);
              bound[pidx] = true;
              deduced[pidx] = pk;
            }
            return true;
          };
          if (tmplParamIdx >= 0) {
            if (!cs->tmpl)
              return false;
            Ent* te = A.make<Ent>();
            te->k = Ent::ClassTmpl;
            te->ctmpl = cs->tmpl;
            CxxTmplArg targ;
            targ.isType = true;
            targ.tmplEnt = te;
            if (bound[tmplParamIdx] && !cxxTmplArgEq(deduced[tmplParamIdx], targ))
              return false;
            bound[tmplParamIdx] = true;
            deduced[tmplParamIdx] = targ;
            if (!tryMatchCS(cs))
              return false;
          } else {
            Vec<CStruct*> cands;
            if (cs->tmpl == ct)
              cands.push(cs);
            if (isFuncParam) {
              auto collectBases = [&](auto&& self, CStruct* cur) -> void {
                for (const CStruct::BaseSub& bs : cur->cxxBases) {
                  if (bs.base->tmpl == ct)
                    cands.push(bs.base);
                  self(self, bs.base);
                }
              };
              collectBases(collectBases, cs);
            }
            bool matched = false;
            for (CStruct* cand : cands)
              if (tryMatchCS(cand)) {
                matched = true;
                break;
              }
            if (!matched)
              return false;
          }
          return true;
        }
      }
    }
  }

  // Non-dependent type: for function params, let overload ranking check convertibility
  if (isFuncParam)
    return true;
  // C++ [temp.deduct.type]/5.1: qualified name depending on an unbound template param (T::member) is non-deduced
  for (u32 qi = s; qi + 1 < e; qi++)
    if (toks[qi].k == T_IDENT && toks[qi + 1].k == C_DCOLON) {
      i32 pidx = cxxFindTmplParam(toks[qi].s, tparams);
      if (pidx >= 0 && !bound[pidx])
        return true;
    }
  for (u32 qi = s; qi < e; qi++)
    if (toks[qi].k == T_IDENT) {
      i32 pidx = cxxFindTmplParam(toks[qi].s, tparams);
      if (pidx >= 0 && !bound[pidx])
        return false;
    }
  // For partial specialization, evaluate concrete or SFINAE-dependent type with already-deduced params bound
  u32 mark = enter();
  for (u32 j = 0; j < tparams.n; j++)
    if (bound[j])
      cxxBindTmplArg(tparams[j].name, deduced[j], tparams[j].loc);
  Type* cty = nullptr;
  bool cRef = false, cConst = false, cRval = false;
  bool ok = sfinaeTypeName(pStart, scope, &cty, &cRef, &cConst, &cRval);
  leave(mark);
  if (!ok || !cty)
    return false;
  return cty->plain() == origActual.ty->plain() && cRef == origActual.isRef && cRval == origActual.isRvalRef &&
         cConst == origActual.cnst;
}

Expr* CParser::cxxEvalTypeTrait(std::string_view tr, const Loc& l) {
  at++;  // consume trait name
  expect(T_LPAREN);
  bool isRef = false, isConst = false, isRval = false, ptrConst1 = false, isRef2 = false, isConst2 = false,
       isRval2 = false, ptrConst2 = false;
  u8 rk1 = 0, rk2 = 0;
  CxxScope* esc1 = nullptr;
  Type* ty = typeName_(&rk1, &isRef, &isConst, &isRval, &ptrConst1, &esc1, true);
  accept(T_ELLIPSIS);
  Type* ty2 = nullptr;
  CxxScope* esc2 = nullptr;
  Vec<CxxTmplArg> allTraitArgs;
  auto skipOrParseTraitArg = [&](Type*& outTy, u8* rk, bool* ir, bool* ic, bool* irv, bool* ipc, CxxScope** esc) {
    if (k() == T_IDENT && !key() && k(1) == T_ELLIPSIS) {
      Ent* pe = cxxLookupName(peek().s);
      if (pe && pe->k == Ent::Pack) {
        at += 2;
        if (pe->packElems) {
          for (const CxxTmplArg& ea : *pe->packElems)
            if (ea.isType)
              allTraitArgs.push(ea);
          if (pe->packElems->n && (*pe->packElems)[0].isType) {
            outTy = (*pe->packElems)[0].ty;
            if (rk)
              *rk = (*pe->packElems)[0].rank;
            if (ir)
              *ir = (*pe->packElems)[0].isRef;
            if (ic)
              *ic = (*pe->packElems)[0].cnst;
            if (irv)
              *irv = (*pe->packElems)[0].isRvalRef;
            if (ipc)
              *ipc = (*pe->packElems)[0].ptrConst;
            if (esc)
              *esc = (*pe->packElems)[0].enumScope;
          }
        }
        return;
      }
    }
    u8 lrk = 0;
    bool lir = false, lic = false, lirv = false, lipc = false;
    CxxScope* lesc = nullptr;
    outTy = typeName_(&lrk, &lir, &lic, &lirv, &lipc, &lesc, true);
    accept(T_ELLIPSIS);
    if (rk)
      *rk = lrk;
    if (ir)
      *ir = lir;
    if (ic)
      *ic = lic;
    if (irv)
      *irv = lirv;
    if (ipc)
      *ipc = lipc;
    if (esc)
      *esc = lesc;
    CxxTmplArg ta;
    ta.isType = true;
    ta.ty = outTy;
    ta.rank = lrk;
    ta.isRef = lir;
    ta.cnst = lic;
    ta.isRvalRef = lirv;
    ta.ptrConst = lipc;
    ta.enumScope = lesc;
    allTraitArgs.push(ta);
  };
  if (accept(T_COMMA)) {
    skipOrParseTraitArg(ty2, &rk2, &isRef2, &isConst2, &isRval2, &ptrConst2, &esc2);
    while (accept(T_COMMA)) {
      Type* dummy = nullptr;
      skipOrParseTraitArg(dummy, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
    }
  }
  u32 extraArgs = allTraitArgs.n > 1 ? allTraitArgs.n - 1 : 0;
  expect(T_RPAREN);
  Type* p = ty->plain();
  CStruct* cs = p->kind == Type::Struct && !findMemberPtr(p) ? (CStruct*)p->sd : nullptr;
  auto normRank = [&](Type* t, u8 rk) -> u8 {
    if (!rk && t->kind == Type::Int && t->bits == 64 && types.ptrBytes == 8 && !T.pe)
      return 1;
    return rk;
  };
  bool res = false;
  if (tr == "__is_same" || tr == "__is_same_as")
    res = ty2 && p == ty2->plain() && isRef == isRef2 && isConst == isConst2 && isRval == isRval2 &&
          ptrConst1 == ptrConst2 &&
          (p->kind != Type::Int || (normRank(p, rk1) == normRank(ty2->plain(), rk2) && esc1 == esc2)) &&
          (p->kind != Type::Ptr || normRank(p->elem->plain(), rk1) == normRank(ty2->plain()->elem->plain(), rk2));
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
    res = !isRef && (p->ed != nullptr || esc1 != nullptr);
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
    if (cs && cs->state != 2 && cs->tmpl && (cs->tmpl->hasBody || cs->tmpl->specs.n) && !cs->instantiating)
      needComplete(ty, l);
    if (isRef) {
      if (!ty2)
        res = false;
      else if (!isRval)
        res = isConst || (isRef2 && !isRval2 && !isConst2);
      else
        res = (!isRef2 || isRval2) && (isConst || !isConst2);
    } else {
      res = !cs || !cs->isAbstract;
      if (res && cs && !ty2) {
        if (cs->defCtor)
          res = !cs->defCtor->isDeleted;
        else if (cs->hasUserCtor) {
          res = false;
          for (CxxFunc* c : cs->ctors)
            if ((!c->params.n || c->params[0].defStart) && !c->isDeleted) {
              res = true;
              break;
            }
        }
      } else if (res && cs && ty2 && !extraArgs && ty2->plain() != p) {
        Type* p2 = ty2->plain();
        Expr* dummy = mk(EK::Name, p2, l);
        dummy->cRank = rk2;
        dummy->cConst = isConst2;
        dummy->cPtrConst = ptrConst2;
        bool ok = cxxHasConvCtor(cs, dummy, isRef2 && !isRval2, isConst2, true);
        if (!ok && p2->kind == Type::Struct)
          ok = cxxHasConvOp((CStruct*)p2->sd, p, true);
        res = ok;
      } else if (res && cs && allTraitArgs.n >= 2) {
        Vec<Expr*> synArgs;
        Vec<bool> lv, csv;
        for (const CxxTmplArg& ta : allTraitArgs) {
          Expr* da = mk(EK::Name, ta.ty->plain(), l);
          da->cRank = ta.rank;
          da->cConst = ta.cnst;
          da->cPtrConst = ta.ptrConst;
          if (ta.enumScope)
            setExprEnum(da, ta.enumScope->name);
          synArgs.push(da);
          lv.push(ta.isRef && !ta.isRvalRef);
          csv.push(ta.cnst);
        }
        Vec<CxxTmplArg> noExpl;
        CxxFunc* cf = cxxResolveCall(cs->ctors, cs->ctorTmpls, noExpl, false, synArgs, lv, csv, l, S(cs->name), true);
        res = cf && !cf->isDeleted;
      } else if (res && !cs && ty2 && !extraArgs && ty2->plain()->kind == Type::Struct && !findMemberPtr(ty2)) {
        res = cxxHasConvOp((CStruct*)ty2->plain()->sd, p, p->kind == Type::Bool);
      }
    }
  } else if (tr == "__is_assignable" || tr == "__is_nothrow_assignable") {
    res = isRef && !isConst;
    if (res && cs && ty2) {
      if (cs->state != 2 && cs->tmpl && (cs->tmpl->hasBody || cs->tmpl->specs.n) && !cs->instantiating)
        needComplete(ty, l);
      Type* p2 = ty2->plain();
      Vec<CxxFunc*> mcands;
      Vec<CxxFuncTmpl*> mftmpls;
      cxxCollectMethods(cs, strtab.intern("operator="), mcands, &mftmpls);
      if (mcands.n || mftmpls.n) {
        Expr* dummy = mk(EK::Name, p2, l);
        dummy->cRank = rk2;
        dummy->cConst = isConst2;
        dummy->cPtrConst = ptrConst2;
        Vec<Expr*> margs;
        margs.push(dummy);
        Vec<bool> lv, csv;
        lv.push(isRef2 && !isRval2);
        csv.push(isConst2);
        Vec<CxxTmplArg> noExpl;
        CxxFunc* cf = cxxResolveCall(mcands, mftmpls, noExpl, false, margs, lv, csv, l, "operator=", true);
        res = cf && !cf->isDeleted;
      } else if (p2 != p) {
        res = false;
      } else {
        for (const Member_& mb : cs->members)
          if (!isSynthMember(mb.name) && (mb.isConst || mb.isRef)) {
            res = false;
            break;
          }
      }
    } else if (res && !cs && ty2 && ty2->plain()->kind == Type::Struct && !findMemberPtr(ty2)) {
      res = cxxHasConvOp((CStruct*)ty2->plain()->sd, p, false);
    }
  } else if (tr == "__is_convertible") {
    Type* p2 = ty2 ? ty2->plain() : nullptr;
    bool convCtor = false;
    if (p2 && p2->kind == Type::Struct && p != p2 && !findMemberPtr(p2)) {
      Expr* dummy = mk(EK::Name, p, l);
      dummy->cRank = rk1;
      dummy->cConst = isConst;
      convCtor = cxxHasConvCtor((CStruct*)p2->sd, dummy, isRef && !isRval, isConst, false);
    }
    if (!convCtor && p2 && p->kind == Type::Struct && p != p2 && !findMemberPtr(p))
      convCtor = cxxHasConvOp((CStruct*)p->sd, p2, false);
    if (p2 && (findMemberPtr(p) || findMemberPtr(p2)))
      res = p == p2 || convCtor || p2->kind == Type::Bool;
    else
      res = p2 && (p == p2 || ((p->isNum() || p->kind == Type::Bool) && (p2->isNum() || p2->kind == Type::Bool)) ||
                   (p->kind == Type::Ptr && p2->kind == Type::Bool) ||
                   (p->kind == Type::Ptr && p2->kind == Type::Ptr &&
                    (p2->elem->plain()->kind == Type::Void || p->elem->plain()->kind == Type::Void)) ||
                   (p->kind == Type::Array && p2->kind == Type::Ptr &&
                    (p->elem->plain() == p2->elem->plain() || p2->elem->plain()->kind == Type::Void)) ||
                   (p->kind == Type::Struct && p2->kind == Type::Struct && isBaseOf((CStruct*)p2->sd, (CStruct*)p->sd)) ||
                   (p->kind == Type::Ptr && p2->kind == Type::Ptr && p->elem->plain()->kind == Type::Struct &&
                    p2->elem->plain()->kind == Type::Struct &&
                    isBaseOf((CStruct*)p2->elem->plain()->sd, (CStruct*)p->elem->plain()->sd)) ||
                   (p->kind == Type::Struct && cxxHasConvOp((CStruct*)p->sd, p2, false)) || convCtor);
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
  u8 rk = 0;
  bool isRef = false, isCnst = false, isRval = false, ptrCnst = false;
  CxxScope* esc = nullptr;
  Type* ty = typeName_(&rk, &isRef, &isCnst, &isRval, &ptrCnst, &esc);
  leave(mark);
  curClass = savedCls;
  curNs = savedNs;
  restorePos(savedPos);
  Ent* e = A.make<Ent>();
  e->k = Ent::Typedef;
  e->ty = ty;
  e->cnst = isCnst;
  e->ptrConst = ptrCnst;
  e->isRef = isRef;
  e->isRvalRef = isRval;
  e->rank = rk;
  e->enumScope = esc;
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

// the enum of a call's argument, its name looked up from here, then from sc
CxxScope* CParser::cxxArgEnum(Expr* e, CxxScope* sc) {
  Sym es = getExprEnum(e);
  if (!es && e->k == EK::Int && e->sym)
    es = e->sym;
  if (!es)
    return nullptr;
  if (Ent* te = cxxLookupTag(es); te && te->enumScope)
    return te->enumScope;
  if (CxxScope* esc = cxxLookupScope(es))
    return esc;
  for (; sc; sc = sc->parent) {
    if (Ent* te = cxxLookupInScope(sc, es, true); te && te->enumScope)
      return te->enumScope;
    if (CxxScope* esc = sc->findSubNs(es))
      return esc;
  }
  return nullptr;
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
  // Split ft's parameter list into top-level comma-separated token ranges
  Vec<Pair<u32, u32>> paramRanges;
  bool isVar = false;
  u32 i = ft->paramStartTok;
  u32 start = i;
  u32 par = 0, ang = 0;
  while (i < ft->paramEndTok) {
    u16 tk = toks[i].k;
    if (tk == T_LPAREN || tk == T_LBRACK || tk == T_LBRACE)
      par++;
    else if ((tk == T_RPAREN || tk == T_RBRACK || tk == T_RBRACE) && par > 0)
      par--;
    else if (par == 0) {
      if (tk == T_LT)
        ang++;
      else if (tk == T_GT && ang > 0)
        ang--;
      else if (tk == T_SHR && ang > 0)
        ang = ang >= 2 ? ang - 2 : 0;
      else if (tk == T_COMMA && ang == 0) {
        if (i > start)
          paramRanges.push(makePair(start, i));
        start = i + 1;
      }
    }
    i++;
  }
  if (i > start) {
    if (i - start == 1 && toks[start].k == T_ELLIPSIS)
      isVar = true;
    else if (!(i - start == 1 && toks[start].k == T_IDENT && toks[start].s < kw.n && kw[toks[start].s] == K_void))
      paramRanges.push(makePair(start, i));
  }
  // Check if last parameter range is a pack expansion (contains top-level '...')
  bool hasPackParam = false;
  u32 packEllipsisPos = 0;
  if (packIdx >= 0 && paramRanges.n) {
    auto& last = paramRanges.back();
    u32 lp = 0, la = 0;
    for (u32 j = last.first; j < last.second; j++) {
      u16 tk = toks[j].k;
      if (tk == T_LPAREN || tk == T_LBRACK)
        lp++;
      else if ((tk == T_RPAREN || tk == T_RBRACK) && lp)
        lp--;
      else if (!lp && tk == T_LT)
        la++;
      else if (!lp && tk == T_GT && la)
        la--;
      else if (!lp && tk == T_SHR && la)
        la = la >= 2 ? la - 2 : 0;
      else if (!lp && !la && tk == T_ELLIPSIS) {
        hasPackParam = true;
        packEllipsisPos = j;
        break;
      }
    }
  }
  // Count required parameters (those without '=' and not a pack param)
  u32 fixedParamCount = hasPackParam ? paramRanges.n - 1 : paramRanges.n;
  Vec<Pair<u32, u32>> declParamRanges;
  if (ft->declParamStart && ft->declParamStart < ft->declParamEnd) {
    u32 ps = ft->declParamStart, p = 0, a = 0;
    for (u32 j = ft->declParamStart; j < ft->declParamEnd; j++) {
      u16 tk = toks[j].k;
      if (tk == T_LPAREN || tk == T_LBRACK || tk == T_LBRACE)
        p++;
      else if ((tk == T_RPAREN || tk == T_RBRACK || tk == T_RBRACE) && p > 0)
        p--;
      else if (p == 0) {
        if (tk == T_LT)
          a++;
        else if (tk == T_GT && a > 0)
          a--;
        else if (tk == T_SHR && a > 0)
          a = a >= 2 ? a - 2 : 0;
        else if (tk == T_COMMA && a == 0) {
          declParamRanges.push(makePair(ps, j));
          ps = j + 1;
        }
      }
    }
    if (ps < ft->declParamEnd)
      declParamRanges.push(makePair(ps, ft->declParamEnd));
  }
  auto rangeHasDef = [&](u32 s, u32 e) -> bool {
    u32 p2 = 0, a2 = 0;
    for (u32 j = s; j < e; j++) {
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
        else if (tk == T_ASSIGN && a2 == 0)
          return true;
      }
    }
    return false;
  };
  u32 minParams = 0;
  for (u32 k = 0; k < fixedParamCount; k++) {
    bool hasDef = rangeHasDef(paramRanges[k].first, paramRanges[k].second);
    if (!hasDef && k < declParamRanges.n)
      hasDef = rangeHasDef(declParamRanges[k].first, declParamRanges[k].second);
    if (!hasDef)
      minParams = k + 1;
  }
  if (args.n < minParams || (args.n > fixedParamCount && !isVar && !hasPackParam))
    return false;
  Vec<bool> explBound;
  explBound.resize(ft->params.n);
  for (u32 i = 0; i < ft->params.n; i++)
    explBound[i] = bound[i];
  bool allExplicit = true;
  for (u32 k = 0; k < ft->params.n; k++)
    if (!bound[k])
      allExplicit = false;
  u32 nmatch = args.n < fixedParamCount ? args.n : fixedParamCount;
  if (!allExplicit) {
    u32 ownerMark = 0;
    CStruct* ownerCls = ft->owner ? ft->owner : ft->friendClass;
    CStruct* savedCls = curClass;
    if (ownerCls)
      curClass = ownerCls;
    bool hasOwnerB = ownerCls && ownerCls->tmplBindings.n;
    if (hasOwnerB) {
      ownerMark = enter();
      for (const auto& b : ownerCls->tmplBindings)
        cxxBindTmplArg(b.first, b.second, ownerCls->loc);
    }
    bool okMatch = true;
    u32 abAutoIdx = 0;
    for (u32 k = 0; k < nmatch; k++) {
      if (ft->isAbbrevTmpl) {
        bool hasAuto = false, hasRef = false, hasRvalRef = false;
        for (u32 ti = paramRanges[k].first; ti < paramRanges[k].second; ti++)
          if (toks[ti].k == T_IDENT && toks[ti].s < kw.n && kw[toks[ti].s] == K_auto)
            hasAuto = true;
          else if (toks[ti].k == T_AMP)
            hasRef = true;
          else if (toks[ti].k == T_ANDAND)
            hasRvalRef = true;
        if (hasAuto && abAutoIdx < ft->params.n) {
          CxxTmplArg actual;
          actual.isType = true;
          actual.ty = args[k]->ty->plain();
          actual.rank = args[k]->cRank;
          actual.cnst = (hasRef || hasRvalRef) ? (bool)args[k]->cConst : false;
          actual.ptrConst = args[k]->cPtrConst;
          actual.isRef = hasRvalRef ? isLval(args[k]) : false;
          bound[abAutoIdx] = true;
          outDeduced[abAutoIdx] = actual;
          abAutoIdx++;
          continue;
        }
      }
      // C++ [temp.deduct.call]: non-dependent / non-deduced parameter types do not participate in deduction
      bool mentionsParam = false;
      for (u32 ti = paramRanges[k].first; ti < paramRanges[k].second && !mentionsParam; ti++) {
        if (toks[ti].k == T_IDENT && ti + 1 < paramRanges[k].second && toks[ti + 1].k == T_LT) {
          std::string_view sv = S(toks[ti].s);
          if (sv == "type_identity_t" || sv == "__type_identity_t") {
            ti = skipAngleBrackets(ti + 1) - 1;
            continue;
          }
        }
        if (toks[ti].k == T_IDENT)
          for (u32 pi = 0; pi < ft->params.n; pi++)
            if (!explBound[pi] && ft->params[pi].name && ft->params[pi].name == toks[ti].s) {
              mentionsParam = true;
              break;
            }
      }
      if (!mentionsParam)
        continue;
      Type* listTy = nullptr;
      if (isBraces(args[k])) {
        // [temp.deduct.call]/1: an array or initializer_list parameter from equal elements
        bool arr = false, il = false;
        for (u32 ti = paramRanges[k].first; ti < paramRanges[k].second; ti++) {
          arr |= toks[ti].k == T_LBRACK;
          il |= toks[ti].k == T_IDENT && std::string_view(S(toks[ti].s)) == "initializer_list";
        }
        if (!arr && !il)
          continue;
        Vec<Expr*> es;
        cxxBraceElems(args[k], es);
        bool same = es.n;
        for (Expr* e : es)
          same &= !isBraces(e) && rv(e)->ty->plain() == rv(es[0])->ty->plain();
        if (!same)
          continue;
        listTy = il ? cxxListClass(es, args[k]->loc)->ty : types.array(rv(es[0])->ty->plain(), es.n);
      }
      CxxTmplArg actual;
      actual.isType = true;
      actual.ty = listTy ? listTy : args[k]->ty->plain();
      actual.rank = args[k]->cRank;
      actual.cnst = args[k]->cConst;
      actual.ptrConst = args[k]->cPtrConst;
      actual.isRef = isLval(args[k]);
      actual.enumScope = cxxArgEnum(args[k], ft->scope);
      if (!cxxMatchPattern(paramRanges[k].first, paramRanges[k].second, actual, ft->params, bound, outDeduced, ft->scope, true)) {
        okMatch = false;
        break;
      }
    }
    if (hasOwnerB)
      leave(ownerMark);
    curClass = savedCls;
    if (!okMatch)
      return false;
  }
  if (hasPackParam && packIdx >= 0 && !bound[packIdx]) {
    bound[packIdx] = true;
    outDeduced[packIdx].isPack = true;
    outDeduced[packIdx].packElems = A.make<Vec<CxxTmplArg>>();
    u32 pStart = paramRanges.back().first;
    for (u32 k = fixedParamCount; k < args.n; k++) {
      CxxTmplArg actual;
      actual.isType = true;
      actual.ty = args[k]->ty->plain();
      actual.rank = args[k]->cRank;
      actual.cnst = args[k]->cConst;
      actual.ptrConst = args[k]->cPtrConst;
      actual.isRef = isLval(args[k]);
      actual.enumScope = cxxArgEnum(args[k], ft->scope);
      Vec<bool> pb;
      Vec<CxxTmplArg> pd;
      pb.resize(ft->params.n);
      pd.resize(ft->params.n);
      if (!cxxMatchPattern(pStart, packEllipsisPos, actual, ft->params, pb, pd, ft->scope, true) || !pb[packIdx])
        return false;
      outDeduced[packIdx].packElems->push(pd[packIdx]);
    }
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
        a.ty = args[i]->ty->plain();
        a.rank = args[i]->cRank;
        a.ptrConst = args[i]->cPtrConst;
        ta.push(a);
      }
      return instantiateClassTmpl(ct, ta, l, false);
    }
    if (allTypes && reqParams == 1 && args.n > ct->params.n) {
      Vec<CxxTmplArg> ta;
      CxxTmplArg a;
      a.isType = true;
      a.ty = args[0]->ty->plain();
      a.rank = args[0]->cRank;
      a.ptrConst = args[0]->cPtrConst;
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
    Type* retAst = ft->lamRetRef ? types.ptr(retTy->plain()) : retTy->plain();
    d.isOp = true;
    if (at) {
      at--;
      d.ty = suffix(retAst, &d.params, d.cnst, false, d.isRef, &d);
    } else {
      d.ty = fnTypeOf(types.fn(retAst, {}));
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
    d.name = strtab.internf("operator %s", typeName(convTy->plain()));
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
                Type* et = pkPtr ? types.ptr(ea.ty->plain()) : ea.ty->plain();
                bool eRef = pkRef || ea.isRef;
                bool eRval = pkRval && !ea.isRef ? true : (pkRef ? false : ea.isRvalRef);
                bool eCnst = pkConst || ea.cnst;
                Sym elemName = pName ? strtab.internf("%s_%u", S(pName), pi) : strtab.internf("__rpk_%u", pi);
                Var* v = newVar(elemName, eRef ? types.ptr(et) : et, l);
                Ent* ee = bind(elemName, Ent::Var_, et, l);
                ee->var = v;
                ee->isRef = eRef;
                ee->isRvalRef = eRval;
                ee->cnst = eCnst;
                ee->ptrConst = ea.ptrConst;
                ee->rank = ea.rank;
                ee->enumScope = ea.enumScope;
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
          Type* pt = pd.ty->plain();
          Var* v = newVar(pd.name, pd.isRef ? types.ptr(pt) : pt, pd.loc);
          Ent* e = bind(pd.name, Ent::Var_, pt, pd.loc);
          e->var = v;
          e->isRef = pd.isRef;
          e->isRvalRef = pd.isRvalRef;
          e->cnst = pd.cnst;
          e->ptrConst = pd.ptrConst || (psp.ptrConst && pd.ty == psp.ty);
          e->rank = (pd.ty == psp.ty || ((pd.ty->kind == Type::Ptr || pd.ty->kind == Type::Array) && psp.ty &&
                                         pd.ty->elem->plain() == psp.ty->plain()))
                        ? psp.rank
                        : 0;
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
            ea.ty = e->ty->plain();
            ea.cnst = e->cConst;
            ea.ptrConst = e->cPtrConst;
            ea.rank = e->cRank;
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
  bool retConst = sp.cnst, retRef = false, ptrConst = false;
  for (;;) {
    if (accept(T_STAR)) {
      ptrConst = retConst;
      retTy = ptrTo(retTy);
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
  d.ptrConst = ptrConst;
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
