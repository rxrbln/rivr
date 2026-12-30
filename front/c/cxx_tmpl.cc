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
        d += toks[i - 1].k != C_NUM && toks[i - 1].k != T_RPAREN && !cxxValueTok(i - 1);  // else less than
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
  CStruct* cls = cf->bodyClass();
  TokPos savedPos = savePos();
  CxxScope* savedNs = curNs;
  if (cls && cls->tmpl)
    curNs = cls->tmpl->scope;
  u32 mark = cxxEnter(cls ? cls->scope : cf->scope, cf->outer);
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

static bool cxxTakesParens(u16 kw) {
  return kw == K_decltype || kw == K___decltype || kw == K_alignas || kw == K_explicit || kw == K_noexcept || kw == K___attribute__;
}

// a type constraint [ns::]Concept[<args>]
bool CParser::cxxTypeConstraint(CxxTmplParam& p) {
  const TokPos sv = savePos();
  CxxScope* sc = nullptr;
  u32 off = 0;
  if (peekScopePrefix(0, sc, off))
    at += off;
  Ent* e = k() != T_IDENT || key() ? nullptr : sc ? cxxLookupInScope(sc, peek().s, false)
                                                  : cxxLookupName(peek().s);
  if (!e || e->k != Ent::VarTmpl || !e->vtmpl || e->vtmpl->typeTok) {
    restorePos(sv);
    return false;
  }
  p.conceptTmpl = e->vtmpl;
  at++;
  if (k() == T_LT) {
    p.conceptArgsStart = at;
    at = skipAngleBrackets(at);
  }
  return true;
}

// the parameter list '(' of the function declared here if a parameter's type has an auto, else 0
u32 CParser::cxxAutoParams() {
  for (u32 i = at; i < toks.n; i++) {
    const u16 tk = toks[i].k, kk = kwAt(i);
    if (tk == T_SEMI || tk == T_LBRACE || tk == T_RBRACE || tk == T_ASSIGN)
      return 0;
    if (kk == K_operator) {
      i++;
    } else if (cxxTakesParens(kk) && toks[i + 1].k == T_LPAREN) {
      i = skipGroup(i + 1) - 1;
    } else if (tk == T_LPAREN || tk == T_LBRACK) {
      const u32 end = skipGroup(i) - 1;
      for (u32 j = i + 1; tk == T_LPAREN && j < end; j++)
        if (toks[j].k == T_ASSIGN)
          j = cxxFindTop(T_COMMA, j + 1, end);
        else if (toks[j].k == T_LPAREN || toks[j].k == T_LBRACE)
          j = skipGroup(j) - 1;
        else if (toks[j].k == T_IDENT && (kwAt(j) == K_auto || invented.find(toks[j].s)))
          return i;
      i = end;
    }
  }
  return 0;
}

// the parameters [Concept] auto [..] x of the list at token open: each auto of an invented template parameter's
// type, named in place of it (also for the next instance of an enclosing template)
bool CParser::cxxInventParams(u32 open, Vec<CxxTmplParam>& params) {
  const u32 n = params.n, end = skipGroup(open) - 1;
  for (u32 s = open + 1, e; s < end; s = e + 1) {
    e = cxxFindTop(T_COMMA, s, end);
    for (u32 i = s, stop = cxxFindTop(T_ASSIGN, s, e); i < stop; i++) {
      if (toks[i].k == T_LPAREN)
        i = skipGroup(i) - 1;
      if (toks[i].k != T_IDENT)
        continue;
      if (kwAt(i) == K_auto) {
        CxxTmplParam p;
        p.name = strtab.internf("__auto_%u", i);
        p.loc = toks[i].loc;
        const TokPos sv = savePos();
        at = s;
        attributes();
        while (acceptKey(K_const) || acceptKey(K_volatile)) {
        }
        cxxTypeConstraint(p);
        restorePos(sv);
        u32 to = i + 1;
        while (toks[to].k == T_AMP || toks[to].k == T_ANDAND || toks[to].k == T_STAR || kwAt(to) == K_const)
          to++;
        p.isPack = toks[to].k == T_ELLIPSIS;
        toks[i].s = p.name;
        invented.set(p.name, A.make<CxxTmplParam>(p));
      }
      if (CxxTmplParam* p = invented.find(toks[i].s))
        params.push(*p);
    }
  }
  return params.n > n;
}

// to the end of a parameter's type (or '=' there) or default argument; a '>>' that ends the
// arguments in it too is half taken
void CParser::skipTmplParam(const Vec<CxxTmplParam>& params, bool type) {
  for (u32 ang = 0; at < toks.n; at++) {
    const u16 tk = k();
    if (tk == T_LPAREN || tk == T_LBRACK || tk == T_LBRACE) {
      at = skipGroup(at) - 1;
    } else if (tk == T_LT) {
      // less than after a value
      const i32 p = toks[at - 1].k == T_IDENT ? cxxFindTmplParam(toks[at - 1].s, params) : -1;
      ang += toks[at - 1].k == T_IDENT && (p >= 0 ? params[(u32)p].isTmplTmpl : !cxxValueTok(at - 1));
    } else if (tk == T_GT || tk == T_SHR) {
      const u32 n = 1 + (tk == T_SHR);
      if (!ang)
        return;
      if (ang < n) {
        pendingGt = true;
        at++;
        return;
      }
      ang -= n;
    } else if (!ang && (tk == T_COMMA || (type && tk == T_ASSIGN))) {
      return;
    }
  }
}

void CParser::parseTemplateParams(Vec<CxxTmplParam>& params) {
  expect(T_LT);
  if (atTemplateGt()) {
    consumeTemplateGt();
    return;
  }
  // the name behind the type at 'from'
  auto lastName = [&](u32 from) -> Sym {
    const u32 i = at - 1 - pendingGt;
    return i > from + 1 && toks[i].k == T_IDENT && !kwAt(i) && toks[i - 1].k != C_DCOLON ? toks[i].s : 0;
  };
  for (;;) {
    CxxTmplParam p;
    p.loc = loc();
    if (acceptKey(K_template)) {
      Vec<CxxTmplParam> sub;
      parseTemplateParams(sub);
      p.sub = A.make<Vec<CxxTmplParam>>(std::move(sub));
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
      p.depTypeStart = p.typeTok = at;
      at++;
      p.isType = false;
      skipTmplParam(params, true);
      p.name = lastName(p.typeTok);
    } else if (acceptKey(K_typename) || acceptKey(K_class)) {
      p.isType = true;
      if (accept(T_ELLIPSIS))
        p.isPack = true;
      if (!pendingGt && k() == T_IDENT && !key())
        p.name = toks[at++].s;
    } else if (cxxTypeConstraint(p)) {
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
            if ((k(1) == T_IDENT && k(2) != C_DCOLON) || k(1) == T_ASSIGN || k(1) == T_COMMA || k(1) == T_ELLIPSIS || k(1) == T_GT)
              p.depTyParam = toks[at++].s;
            else
              p.typeTok = at;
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
          p.depTypeStart = p.typeTok = at;
          skipTmplParam(params, true);
          p.name = lastName(p.typeTok);
        } else {
          p.typeTok = at;
        }
      }
      if (p.typeTok && !p.depTypeStart) {
        const u32 start = at = p.typeTok, mark = cxxBindUnique(params);
        Spec sp;
        Declor d;
        specifiers(sp);
        declarator(sp.ty, sp.cnst, d, sp.isRef, sp.isRvalRef);
        leave(mark);
        p.valTy = isFnType(d.ty) ? d.ty->elem : d.ty;
        p.isRef = d.isRef;
        p.name = d.name;
        bool dep = false;
        for (u32 t = start; t < at; t++)
          dep |= toks[t].k == T_IDENT && toks[t].s != p.name && cxxFindTmplParam(toks[t].s, params) >= 0;
        if (dep)
          p.valTy = nullptr;
        else
          p.typeTok = 0;
      }
      if (accept(T_ELLIPSIS))
        p.isPack = true;
      if (!pendingGt && !p.name && k() == T_IDENT && !key())
        p.name = toks[at++].s;
    }
    if (accept(T_ASSIGN)) {
      p.defStart = at;
      skipTmplParam(params, false);
      p.defEnd = at;
    }
    params.push(p);
    if (!pendingGt && accept(T_COMMA))
      continue;
    consumeTemplateGt();
    break;
  }
}

// the name of a template as an argument
bool CParser::cxxTmplNameArg(CxxTmplArg& a) {
  CxxScope* qsc = nullptr;
  u32 off = 0;
  const bool qual = peekScopePrefix(0, qsc, off);
  off = qual ? off : 0;
  off += qual && key(off) == K_template;
  if (k(off) != T_IDENT || key(off) || k(off + 1) == T_LT)
    return false;
  Ent* te = qual ? cxxLookupInScope(qsc, peek(off).s, false) : cxxLookupName(peek(off).s);
  if (!te || (te->k != Ent::AliasTmpl && te->k != Ent::ClassTmpl))
    return false;
  at += off + 1;
  a.tmplEnt = te;
  return a.isType = true;
}

void CParser::parseTemplateArgs(Vec<CxxTmplArg>& args, const Vec<CxxTmplParam>* expectedParams) {
  expect(T_LT);
  if (atTemplateGt()) {
    consumeTemplateGt();
    return;
  }
  auto paramIsType = [&](u32 i) -> bool {
    // [temp.arg]/2: a type-id, but not T{...} or T(value)
    auto typeId = [&] {
      u32 n = 0;
      bool split = false;  // the '>' of T<...> closes these arguments, too
      if (!isType() || !cxxLookupTypeAt(0, &n, &split) || split)
        return isType();
      return k(n) != T_LBRACE && (k(n) != T_LPAREN || k(n + 1) != T_IDENT || isType(n + 1) || !cxxValueTok(at + n + 1));
    };
    if (!expectedParams || !expectedParams->n)
      return typeId();
    for (u32 j = 0; j < expectedParams->n && j <= i; j++)
      if ((*expectedParams)[j].isPack)
        return (*expectedParams)[j].isType;
    return i < expectedParams->n ? (*expectedParams)[i].isType : typeId();
  };
  do {
    const u32 s = at, end = cxxTmplArgEnd(at);
    if (std::string_view(S(toks[s].s)) == "__integer_pack" && toks[s].k == T_IDENT && k(1) == T_LPAREN && toks[end - 1].k == T_ELLIPSIS) {
      at += 2;
      const i64 n = constInt("__integer_pack");
      at = end;
      Type* it = nullptr;
      if (expectedParams && expectedParams->n) {
        const CxxTmplParam& ep = (*expectedParams)[expectedParams->n - 1];
        const Ent* te = !ep.valTy && ep.depTyParam ? cxxLookupName(ep.depTyParam) : nullptr;
        it = te ? te->ty : ep.valTy;
      }
      for (i64 i = 0; i < n; i++) {
        CxxTmplArg a;
        a.isType = false;
        a.val = i;
        a.valTy = it ? it : tuintptr();
        args.push(a);
      }
      continue;
    }
    auto one = [&](u32 e, bool dots) {
      CxxTmplArg a;
      const u32 idx = args.n;
      a.isType = true;
      // the name of a template, for a parameter that is one or that is not known
      if ((expectedParams && idx < expectedParams->n ? (*expectedParams)[idx].isTmplTmpl : !expectedParams && !cxxLookupTypeAt(0)) && cxxTmplNameArg(a)) {
        args.push(a);
        return;
      }
      if (!paramIsType(idx)) {
        a.isType = false;
        if (!depSig || !cxxDepArg(e, a, dots)) {
          bool isRef = false;
          Type* want = expectedParams ? cxxValueType(*expectedParams, idx, args, isRef) : nullptr;
          cxxValueArg(a, want, isRef);
        }
        args.push(a);
        return;
      }
      SaveVal<bool> in(inTmplArg, false);
      part(a, types.bare(typeId()));
      if (dots && depSig && cxxDependent(a))
        a.ty = cxxDots(full(a.ty, a.cnst, a.isRef, a.isRvalRef)), a.cnst = a.isRef = a.isRvalRef = false;
      args.push(a);
    };
    if (cxxExpansion(end, [&] { pendingGt = false; one(end - 1, true); }))
      pendingGt = false;
    else
      one(end, false);
  } while (!pendingGt && accept(T_COMMA));
  consumeTemplateGt();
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
    Ent* e = bind(name, Ent::Enum, arg.valTy ? arg.valTy : tint, l);
    e->val = arg.val;
    if (arg.obj)
      e->arg = A.make<CxxTmplArg>(arg);
    e->isTmplParam = true;
  }
}

// the defaults of an earlier declaration, which may name its parameters differently
void CParser::takeDefaults(Vec<CxxTmplParam>& to, const Vec<CxxTmplParam>& from) {
  Vec<Sym>* names = nullptr;
  for (u32 i = 0; i < to.n && i < from.n; i++) {
    if (to[i].defStart || !from[i].defStart)
      continue;
    if (!names) {
      names = A.make<Vec<Sym>>();
      for (const CxxTmplParam& p : from)
        names->push(p.name);
    }
    to[i].defStart = from[i].defStart;
    to[i].defEnd = from[i].defEnd;
    to[i].defNames = from[i].defNames ? from[i].defNames : names;
  }
}

CxxTmplArg CParser::cxxEvalTmplDefault(const CxxTmplParam& p, const Vec<CxxTmplParam>& prevParams, const Vec<CxxTmplArg>& prevArgs, CxxScope* sc) {
  TokPos savedPos = savePos();
  CxxScope* savedNs = curNs;
  CStruct* savedCls = curClass;
  curClass = sc && sc->isClass ? sc->cls : nullptr;
  curNs = sc;
  u32 mark = cxxEnter(sc);
  for (u32 i = 0; i < prevArgs.n && i < prevParams.n; i++)
    cxxBindTmplArg(p.defNames && i < p.defNames->n ? (*p.defNames)[i] : prevParams[i].name, prevArgs[i], prevParams[i].loc);
  at = p.defStart;
  pendingGt = false;
  CxxTmplArg a;
  if (p.isType) {
    if (!p.isTmplTmpl || !cxxTmplNameArg(a)) {
      a.isType = true;
      inTmplArg = false;
      part(a, typeId());
    }
  } else if (!depSig || !cxxDepArg(p.defEnd, a)) {
    bool isRef = false;
    u32 i = 0;
    while (i < prevParams.n && &prevParams[i] != &p)
      i++;
    Type* want = i < prevParams.n ? cxxValueType(prevParams, i, prevArgs, isRef) : p.valTy;
    if (want && want->kind == Type::Void)
      want = nullptr;
    cxxValueArg(a, want, i < prevParams.n ? isRef : p.isRef);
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

// behind the attributes at i
u32 CParser::skipAttrs(u32 i) const {
  while (kwAt(i) == K___attribute__ || (toks[i].k == T_LBRACK && toks[i + 1].k == T_LBRACK))
    i = skipGroup(i);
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

// does token i name a variable or a constant? then no '<' of arguments follows
bool CParser::cxxValueTok(u32 i) const {
  if (toks[i].k != T_IDENT || (i && (toks[i - 1].k == C_DCOLON || toks[i - 1].k == T_DOT || toks[i - 1].k == C_ARROW)))
    return false;
  for (u32 v = 0; declValues && v < declValues->n; v++)
    if ((*declValues)[v] == toks[i].s)
      return true;
  SaveVal<u32> look(lookAt, i);
  const Ent* e = cxxLookupName(toks[i].s);
  return e && (e->k == Ent::Var_ || e->k == Ent::Enum || e->k == Ent::ValPack);
}

// the end of the template argument at i
u32 CParser::cxxTmplArgEnd(u32 i) const {
  for (u32 ang = 0; i < toks.n; i++) {
    const u16 x = toks[i].k;
    if (x == T_LPAREN || x == T_LBRACK || x == T_LBRACE) {
      i = skipGroup(i) - 1;
    } else if (x == T_LT) {
      ang += toks[i - 1].k == T_IDENT && !cxxValueTok(i - 1);
    } else if (x == T_GT || x == T_SHR) {
      const u32 n = 1 + (x == T_SHR);
      if (ang < n)
        break;
      ang -= n;
    } else if (x == T_COMMA && !ang) {
      break;
    }
  }
  return i;
}

// the first token tk from i on outside of brackets, or where the group or [i, e) ends
u32 CParser::cxxFindTop(u16 tk, u32 i, u32 e) const {
  u32 ang = 0;
  for (; i < e; i++) {
    u16 x = toks[i].k;
    if (x == tk && !ang)
      return i;
    if (x == T_LPAREN || x == T_LBRACK || x == T_LBRACE)
      i = skipGroup(i) - 1;
    else if (x == T_RPAREN || x == T_RBRACK || x == T_RBRACE)
      return i;
    else if (x == T_LT && i && toks[i - 1].k == T_IDENT && !cxxValueTok(i - 1))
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

// the auto parameter's name behind the constraint at token i, else i
u32 CParser::cxxSkipConstraint(u32 i) const {
  const u32 n = invented.count && toks[i].k == T_IDENT && !kwAt(i) ? skipQualified(i) : i;
  return n < toks.n && toks[n].k == T_IDENT && invented.find(toks[n].s) ? n : i;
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
      s = skipQualified(cxxSkipConstraint(s));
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
  if (d.order && !p.isPack && cxxUniquePack(a))
    return false;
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
  return e > s + 1 && cxxFindTop(T_ELLIPSIS, s, e) == e - 1 ? e - 1 : 0;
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
  // packs of the class around the template are known
  Packs outer;
  u32 mark = cxxEnter(d.scope);
  const bool known = cxxPacksIn(s, e, outer);
  leave(mark);
  if (known && args.n - from != outer.n)
    return false;
  for (u32 i = from; !packs.n && i < args.n; i++) {
    mark = cxxEnterElem(outer, i - from, toks[s].loc);
    const bool ok = call ? cxxMatchPattern(s, e, args[i], d.params, d.bound, d.args, d.scope, true)
                         : cxxMatchArg(s, e, args[i], d, param);
    leave(mark);
    if (!ok)
      return false;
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
    TmplDeduct one{d.params, bound, got, d.scope, d.order};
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
  return packs.n || known;
}

// [temp.arg.template]: may the template te be the argument of p?
bool CParser::cxxTmplFits(const CxxTmplParam& p, const Ent* te) {
  const Vec<CxxTmplParam>* of = !te ? nullptr : te->k == Ent::AliasTmpl ? &te->atmpl->params
                                            : te->ctmpl                 ? &te->ctmpl->params
                                                                        : nullptr;
  if (!p.sub || !of)
    return true;
  auto same = [](const CxxTmplParam& a, const CxxTmplParam& b) { return a.isType == b.isType && a.isTmplTmpl == b.isTmplTmpl; };
  u32 j = 0;
  for (const CxxTmplParam& s : *p.sub) {
    if (s.isPack) {
      while (j < of->n && same(s, (*of)[j]))
        j++;
      return j == of->n;
    }
    if (j == of->n || !same(s, (*of)[j]))
      return false;
    j += !(*of)[j].isPack;
  }
  return j == of->n || (*of)[j].isPack || (*of)[j].defStart;
}

bool CParser::cxxMatchArg(u32 s, u32 e, const CxxTmplArg& a, TmplDeduct& d, bool param) {
  i32 idx = e - s == 1 && toks[s].k == T_IDENT ? cxxFindTmplParam(toks[s].s, d.params) : -1;
  if (a.tmplEnt || !a.isType) {
    if (idx >= 0)
      return d.params[(u32)idx].isTmplTmpl == (a.tmplEnt != nullptr) && cxxTmplFits(d.params[(u32)idx], a.tmplEnt) && cxxBindParam(d, (u32)idx, a);
    if (a.tmplEnt) {
      SaveVal<u32> look(lookAt, s);
      Ent* te = cxxLookupInScope(d.scope, toks[s].s, false);
      return e - s == 1 && te && te->ctmpl == a.tmplEnt->ctmpl && te->atmpl == a.tmplEnt->atmpl;
    }
    CxxTmplArg v;
    u32 mark = cxxBindDeduced(d);
    bool ok = tryEvalNonTypePattern(s, d.scope, v) && cxxTmplArgEq(v, a);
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
  for (u32 i = ops.n; t && i-- > 0;) {
    const Op& o = ops[i];
    bool cnst = t->id.cnst, vol = t->vol;
    if (o.k == T_AMP || o.k == T_ANDAND) {
      if (t->id.ref != (o.k == T_AMP ? 1 : 2))
        return nullptr;
      t = t->elem;
      param = d.order == TmplDeduct::Params;  // its cv does not count
      continue;
    }
    if (!param && ((o.cnst != cnst && (cnst || !relax)) || (o.vol != vol && (vol || !relax))))
      return nullptr;
    param = false;
    if (o.k == C_DCOLON) {
      const MemberPtrInfo* mi = findMemberPtr(t);
      bool top = false, dep = false;
      for (u32 q = o.s; q < o.e; q++)
        dep |= toks[q].k == T_IDENT && cxxFindTmplParam(toks[q].s, d.params) >= 0;
      if (!mi || !mi->cls || (dep && !cxxMatchBase(o.s, o.e, mi->cls->ty, d, false, top)))
        return nullptr;
      if (!dep) {
        CxxScope* sc = nullptr;
        u32 off = 0;
        if (!peekScopePrefix(o.s - at, sc, off) || sc != mi->cls->scope)
          return nullptr;
      }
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

// where the name of the template in '[::] [ns::]* Tmpl < A1, A2, ... >' at s is; out: the scope it is in
u32 CParser::cxxTmplNameAt(u32 i, u32 e, CxxScope* scope, CxxScope*& qsc) const {
  if (toks[i].k == C_DCOLON) {
    qsc = globalNs;
    i++;
  }
  for (; i + 1 < e && toks[i].k == T_IDENT && toks[i + 1].k == C_DCOLON; i += 2) {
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
  }
  return i;
}

// the template of the name at token i, in qsc or else from scope on
Ent* CParser::cxxTmplEnt(u32 i, CxxScope* qsc, CxxScope* scope) const {
  SaveVal<u32> look(lookAt, i);
  const Sym s = toks[i].s;
  Ent* te = nullptr;
  for (CxxScope* sc = qsc ? qsc : scope; sc && !te; sc = qsc ? nullptr : sc->parent) {
    te = cxxLookupInScope(sc, s, false);
    if (!te || (te->k != Ent::AliasTmpl && !entAsClassTmpl(te)))
      te = cxxLookupInScope(sc, s, true);
  }
  return te || qsc ? te : cxxLookupName(s);
}

// [temp.deduct.type]/5: whether a parameter from ps, not one that is given, can be
// deduced from the type in [s, e)
bool CParser::cxxDeduces(u32 s, u32 e, const Vec<CxxTmplParam>& ps, const Vec<bool>* given, CxxScope* scope) const {
  auto isParam = [&](u32 i) {
    i32 p = toks[i].k == T_IDENT ? cxxFindTmplParam(toks[i].s, ps) : -1;
    return p >= 0 && !(given && (*given)[(u32)p]);
  };
  for (; s < e; s++) {
    if (u8 kk = kwAt(s); kk == K_decltype || kk == K_sizeof) {
      s = skipGroup(s + 1) - 1;
      continue;
    }
    if (toks[s].k != T_IDENT && toks[s].k != C_DCOLON)
      continue;
    u32 end = skipQualified(s), last = s;
    if (end > s && toks[end - 1].k == C_DCOLON)
      end--;  // the class of 'A::*'
    for (u32 i = s; i < end; i++)
      if (toks[i].k == T_LT)
        i = skipAngleBrackets(i) - 1;
      else if (toks[i].k == C_DCOLON)
        last = i + 1;
    bool of = false;
    for (u32 i = s; i < last; i++)
      of |= isParam(i);
    if (!of && isParam(last))
      return true;
    if (const Pair<u32, u32> m = cxxMemberTypedef(s, end); m.first && cxxDeduces(m.first, m.second, ps, given, scope))
      return true;
    if (!of && last + 1 < end && toks[last + 1].k == T_LT) {
      CxxScope* qsc = nullptr;
      u32 at_ = cxxTmplNameAt(s, end, scope, qsc);
      const Ent* te = at_ == last ? cxxTmplEnt(last, qsc, scope) : nullptr;
      Vec<Pair<u32, u32>> args;
      cxxSplitAngleArgs(last + 1, args);
      for (u32 k = 0; k < args.n; k++) {
        if (!cxxDeduces(args[k].first, args[k].second, ps, given, scope))
          continue;
        if (!te || te->k != Ent::AliasTmpl)
          return true;
        // [temp.alias]/2: of an alias where what it stands for deduces its parameter
        const CxxAliasTmpl* al = te->atmpl;
        Vec<bool> others;
        for (u32 i = 0; i < al->params.n; i++)
          others.push(i != k && !al->params[i].isPack);
        if (cxxDeduces(al->rhsTok, cxxFindTop(T_SEMI, al->rhsTok, toks.n), al->params, &others, al->scope))
          return true;
      }
    }
    if (end > s)
      s = end - 1;
  }
  return false;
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
  s = cxxSkipConstraint(s);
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
  if (const Pair<u32, u32> m = cxxMemberTypedef(s, e); m.first)
    return cxxMatchType(m.first, m.second, t, d, relax, param);
  CxxScope* qsc = nullptr;
  u32 i = cxxTmplNameAt(s, e, d.scope, qsc);
  if (i + 1 < e && toks[i].k == T_IDENT && toks[i + 1].k == T_LT && skipAngleBrackets(i + 1) >= e) {
    i32 tt = qsc ? -1 : cxxFindTmplParam(toks[i].s, d.params);
    if (tt >= 0 && !d.params[(u32)tt].isTmplTmpl)
      tt = -1;
    Ent* te = tt < 0 ? cxxTmplEnt(i, qsc, d.scope) : nullptr;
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
      // its default arguments have to exist for these
      if (deduced && at_->params.n > pats.n && at_->params[pats.n].defStart && !depSig) {
        while (args.n > pats.n)
          args.pop();
        if (!sfinae([&] {
              while (args.n < at_->params.n && at_->params[args.n].defStart)
                args.push(cxxEvalTmplDefault(at_->params[args.n], at_->params, args, at_->scope));
            }))
          return false;
      }
      // (the alias of a type that is not deduced is not either)
      for (u32 q = s; !deduced && q < e; q++)
        if (i32 pi = toks[q].k == T_IDENT ? cxxFindTmplParam(toks[q].s, d.params) : -1; pi >= 0)
          lateMatches += deduced = !d.bound[(u32)pi];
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
        TmplDeduct one{d.params, bound, args, d.scope, d.order ? TmplDeduct::Args : TmplDeduct::Not};
        if (tt >= 0) {
          CxxTmplArg a;
          a.isType = true;
          a.tmplEnt = A.make<Ent>();
          a.tmplEnt->k = Ent::ClassTmpl;
          a.tmplEnt->ctmpl = cs->tmpl;
          if (!cxxTmplFits(d.params[(u32)tt], a.tmplEnt) || !cxxBindParam(one, (u32)tt, a))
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
        leftOut += tt >= 0 ? cs->tmplArgs.n - std::min(given.n, cs->tmplArgs.n) : 0;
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
  for (u32 q = s; relax && q < e; q++)
    if (toks[q].k == T_IDENT && cxxFindTmplParam(toks[q].s, d.params) >= 0)
      return true;
  // [temp.deduct.type]/5: T:: in front of a name is not deduced
  for (u32 q = s, last = e; q < e; q++)
    if (i32 pi = toks[q].k == T_IDENT ? cxxFindTmplParam(toks[q].s, d.params) : -1; pi >= 0 && !d.bound[(u32)pi]) {
      while (last > q && toks[last - 1].k != C_DCOLON)
        last--;
      lateMatches++;
      return last > q;
    }
  u32 mark = cxxBindDeduced(d);
  Type* c = nullptr;
  bool cRef = false, cConst = false, cRval = false;
  bool ok = sfinaeTypeName(from, d.scope, &c, &cRef, &cConst, &cRval, Specifiers);
  leave(mark);
  if (!ok || !c)
    return false;
  if (param && !cRef)
    return (c->kind == Type::Array ? types.ptr(full(c, cConst)->elem) : isFnType(c) ? c->elem
                                                                                    : c->unqual()) == all->unqual();
  return full(c, cConst, cRef, cRval) == (relax && cConst ? full(all, true) : all);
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
  // a parameter of a member typedef's type, which may be a reference
  if (const Pair<u32, u32> m = cxxMemberTypedef(s, ds); m.first && (ds == e || (ds + 1 == e && toks[ds].k == T_IDENT)))
    return cxxMatchPattern(m.first, m.second, actual, tparams, bound, deduced, scope, true);
  Type* t = full(actual.ty->unqual(), actual.cnst);
  if (!ref) {
    // [temp.deduct.call]/2: decayed, without cv at the top
    t = actual.ty->kind == Type::Array ? types.ptr(t->elem) : isFnType(actual.ty) ? actual.ty->elem
                                                                                  : actual.ty->unqual();
    return cxxMatchType(s, e, t, d, true, true);
  }
  if (actual.ty->vol)
    t = full(actual.ty, actual.cnst);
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
  CxxParam p;
  p.ty = to.ty;
  p.isRef = to.isRef;
  p.isRvalRef = to.isRvalRef;
  p.isConst = to.cnst;
  auto byConvFn = [&]() {
    Conv second;
    CxxFunc* f = cxxConvFn(args[0], lv[0], cs[0], p, direct, second);
    return f && f->usable();
  };
  CStruct* c = !to.isRef && to.ty->kind == Type::Struct ? (CStruct*)to.ty->sd : nullptr;
  if (!to.isRef && (isFnType(to.ty) || (to.ty->kind == Type::Array && (args.n || !to.ty->len))))
    return false;
  if (c) {
    Loc l = args.n ? args[0]->loc : loc();
    if (c->state != 2 && (c->deferredBodyTok || (c->tmpl && (c->tmpl->hasBody || c->tmpl->specs.n))) && !c->instantiating)
      needComplete(to.ty, l);
    if (c->isAbstract || (c->dtorFn && !c->dtorFn->usable()))
      return false;
    if (args.n == 1 && args[0]->ty->kind == Type::Struct &&
        isBaseOf(c, (CStruct*)args[0]->ty->sd)) {
      CxxFunc* f = !lv[0] && !cs[0] && c->moveCtor ? c->moveCtor : c->copyCtor;
      return !f || f->usable();
    }
    if (args.n == 1 && args[0]->ty->kind == Type::Struct && byConvFn())
      return true;
    if (!args.n && !c->hasUserCtor)
      return !c->defCtor || c->defCtor->usable();
    CxxFunc* f = cxxResolveCtor(c, args, lv, cs, l, !direct);
    return f && f->usable();
  }
  if (args.n != 1)
    return !args.n && !to.isRef;
  if (direct && args[0]->ty->kind == Type::Struct && byConvFn())
    return true;
  Conv s = cxxConvSeq(args[0], lv[0], cs[0], p);
  return (s.kind && !(s.conv && !s.conv->usable())) ||
         (direct && !to.isRef && to.ty->kind == Type::Bool && isNullptr(args[0]->ty));
}

bool CParser::cxxTrivial(Type* t, u32 what) {
  t = t->plain();
  while (t->kind == Type::Array)
    t = t->elem;
  if (t->kind != Type::Struct)
    return true;
  const CStruct* c = cxxClassOf(t);
  auto user = [](const CxxFunc* f) { return f && !f->isDefaulted && !f->isImplicit; };
  auto provided = [&](const CxxFunc* f) { return user(f) && !f->isDeleted; };
  if (((what & TrivDtor) && c->dtorFn && (user(c->dtorFn) || c->dtorFn->isVirtual)) ||
      ((what & TrivCopy) && (provided(c->copyCtor) || provided(c->moveCtor))) ||
      ((what & TrivAssign) && (provided(c->copyAssign) || provided(c->moveAssign))) ||
      ((what & ~TrivDtor) && c->isPolymorphic))
    return false;
  if (what & TrivCtor) {
    bool def = !c->hasUserCtor;
    for (const CxxFunc* f : c->ctors)
      def |= !f->params.n && f->isDefaulted;
    if (!def)
      return false;
  }
  for (const CStruct::BaseSub& bs : c->cxxBases)
    if (!cxxTrivial(bs.base->ty, what))
      return false;
  for (const Member_& mb : c->members)
    if (!isSynthMember(mb.name) && (((what & TrivCtor) && mb.defInitTok) || (!mb.isRef && !cxxTrivial(mb.ty, what))))
      return false;
  return true;
}

// the built-in type traits that are types: what they do to T, in this order
enum : u8 { TT_BASE = 1,  // of an enum
            TT_UNREF = 2,
            TT_UNPTR = 4,
            TT_DECAY = 8,  // of arrays and functions
            TT_UNCV = 16,
            TT_PTR = 32,
            TT_LREF = 64,
            TT_RREF = 128 };
static u8 typeTransform(std::string_view n) {
  static const struct {
    const char* name;
    u8 what;
  } ts[] = {
      {"__underlying_type", TT_BASE | TT_UNCV},
      {"__remove_reference", TT_UNREF},
      {"__remove_reference_t", TT_UNREF},
      {"__remove_cv", TT_UNCV},
      {"__remove_cvref", TT_UNREF | TT_UNCV},
      {"__remove_pointer", TT_UNPTR},
      {"__decay", TT_UNREF | TT_DECAY | TT_UNCV},
      {"__add_pointer", TT_UNREF | TT_PTR},
      {"__add_lvalue_reference", TT_LREF},
      {"__add_rvalue_reference", TT_RREF},
  };
  for (const auto& t : ts)
    if (n == t.name)
      return t.what;
  return 0;
}

// what the built-in type trait at n does, 0: none is there
u8 CParser::cxxTypeTransform(u32 n) const {
  return cxx && k(n) == T_IDENT && k(n + 1) == T_LPAREN && S(peek(n).s)[0] == '_' ? typeTransform(S(peek(n).s)) : 0;
}

CxxTmplArg CParser::cxxTransform(CxxTmplArg a, u8 what) {
  if ((what & TT_BASE) && a.ty->unqual()->ed)
    a.ty = enumOf(a.ty->unqual())->under;
  if (what & TT_UNREF)
    a.isRef = a.isRvalRef = false;
  if (Type* p = a.ty->unqual(); (what & TT_UNPTR) && !a.isRef && isPtr(p) && !isNullptr(p) && !findMemberPtr(p))
    part(a, p->kind == Type::Fn ? fnTypeOf(p) : p->elem);
  const bool array = (what & TT_DECAY) && a.ty->kind == Type::Array;
  if (array || ((what & TT_DECAY) && isFnType(a.ty)) || (what & TT_PTR)) {
    Type* t = full(a.ty, a.cnst);
    a.ty = array ? types.ptr(t->elem) : ptrTo(t);
    a.cnst = false;
  }
  if ((what & TT_UNCV) && !a.isRef)
    a.cnst = false, a.ty = a.ty->unqual();
  if ((what & (TT_LREF | TT_RREF)) && (a.ty->kind != Type::Void || a.ty->elem)) {
    a.isRvalRef = (what & TT_RREF) && (!a.isRef || a.isRvalRef);
    a.isRef = true;
  }
  return a;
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
  // GNU C++'s names: of a default constructor, a copy and an assignment of an lvalue
  if (tr == "__has_nothrow_constructor" || tr == "__has_nothrow_copy" || tr == "__has_nothrow_assign") {
    if (targs[0].isRef)
      return num(tr == "__has_nothrow_copy", types.tbool, l);
    while (targs[0].ty->kind == Type::Array)
      part(targs[0], targs[0].ty->elem);
    const bool assign = tr == "__has_nothrow_assign";
    if (tr != "__has_nothrow_constructor") {
      CxxTmplArg from = targs[0];
      from.cnst = from.isRef = true;
      from.isRvalRef = false;
      targs.push(from);
    }
    targs[0].isRef |= assign;
    tr = assign ? "__is_nothrow_assignable" : "__is_nothrow_constructible";
  }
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
    res = !isRef && cs && !cs->isUnion && !cxxPlain(cs);
  else if (tr == "__is_union")
    res = !isRef && cs && cs->isUnion;
  else if (tr == "__is_enum")
    res = !isRef && p->ed != nullptr;
  else if (tr == "__is_pointer")
    res = !isRef && isPtr(p) && !isNullptr(p) && !findMemberPtr(p);
  else if (tr == "__is_function")
    res = !isRef && isFnType(p);
  else if (tr == "__is_array")
    res = !isRef && p->kind == Type::Array;
  else if (tr == "__is_reference")
    res = isRef;
  else if (tr == "__is_lvalue_reference")
    res = isRef && !a0.isRvalRef;
  else if (tr == "__is_rvalue_reference")
    res = isRef && a0.isRvalRef;
  else if (tr == "__is_const")
    res = !isRef && a0.cnst;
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
  else if (tr == "__has_trivial_copy")
    res = isRef || cxxTrivial(ty, TrivCopy);
  else if (tr == "__is_trivially_copyable")
    res = !isRef && cxxTrivial(ty, TrivDtor | TrivCopy | TrivAssign);
  else if (tr == "__is_trivially_destructible" || tr == "__has_trivial_destructor")
    res = isRef || cxxTrivial(ty, TrivDtor);
  else if (tr == "__has_trivial_constructor")
    res = !isRef && cxxTrivial(ty, TrivCtor);
  else if (tr == "__has_trivial_assign")
    res = !isRef && !a0.cnst && cxxTrivial(ty, TrivAssign);
  else if (tr == "__is_trivial" || tr == "__is_pod" || tr == "__is_literal_type")
    res = !isRef && cxxTrivial(ty, TrivDtor | TrivCopy | TrivAssign | TrivCtor);
  else if (tr == "__is_standard_layout")
    res = !isRef && (!cs || !cs->isPolymorphic);
  else if (tr == "__is_aggregate")
    res = !isRef && (p->kind == Type::Array || (cs && !cs->hasUserCtor && !cs->isPolymorphic));
  else if (tr == "__has_unique_object_representations")
    res = !isRef && (p->kind == Type::Int || p->kind == Type::Bool || p->kind == Type::Ptr);
  else if (std::string_view ctor = "__is_trivially_constructible"; tr == ctor || tr == "__is_constructible" || tr == "__is_nothrow_constructible") {
    Vec<Expr*> args;
    for (u32 i = 1; i < targs.n; i++)
      args.push(cxxDeclval(targs[i], l));
    res = cxxConstructible(a0, args, true);
    if (tr == "__is_nothrow_constructible")
      res = res && cxxNothrowInit(a0, args, l);
    if (tr == ctor && cs && !isRef)
      res = res && targs.n < 3 && (!a1 || ty2->unqual() == p) && cxxTrivial(p, (a1 ? TrivCopy : TrivCtor) | TrivDtor);
  } else if (std::string_view assign = "__is_trivially_assignable"; tr == assign || tr == "__is_assignable" || tr == "__is_nothrow_assignable") {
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
        res = cf && cf->usable();
      }
      // the implicit one, which is trivial
      if (!res && !cs->copyAssign && !cs->moveAssign) {
        CxxParam cp;
        cp.ty = to.ty;
        cp.isRef = cp.isConst = true;
        res = !a0.cnst && !(cs->moveCtor && !cs->moveCtor->isImplicit) &&
              cxxConvSeq(args[0], isLval(v), v->cConst, cp).kind;
        for (const Member_& mb : cs->members)
          res &= isSynthMember(mb.name) || !(mb.isConst || mb.isRef);
      }
    } else {
      res = isRef && !a0.isRvalRef && !a0.cnst && cxxConstructible(to, args, false);
    }
    if (tr == assign && cs)
      res = res && ty2->unqual() == p && cxxTrivial(p, TrivAssign);
    if (res && tr == "__is_nothrow_assignable")
      res = cxxQuiet([&] {
        Expr* o = cxxDeclval(a0, l);
        Expr* ops[2] = {o, v};
        if (!cxxOperator("operator=", ops, countof(ops), l, T_ASSIGN) && !cs)
          convert(v, p, "assignment");
      });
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
  u32 mark = cxxEnter(at_->scope);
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
  if (at_->reqTok && !depSig && !cxxEvalRequiresClause(at_->reqTok, at_->scope, nullptr, nullptr, at_->loc)) {
    leave(mark);
    curClass = savedCls;
    curNs = savedNs;
    restorePos(savedPos);
    cError(l, "constraints not satisfied for alias template '%s'", S(at_->name));
  }
  at = at_->attrTok;
  pendingGt = false;
  inTmplArg = false;
  Spec sp;
  sp.store = K_typedef;
  attributes(&sp);
  at = at_->rhsTok;
  bool isRef = false, isCnst = false, isRval = false;
  Type* ty = typedefType(typeName_(nullptr, &isRef, &isCnst, &isRval), sp, at_->loc);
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
  u32 mark = cxxEnter(curClass ? curClass->scope : scope);
  for (u32 i = 0; i < params.n && i < deduced.n; i++)
    cxxBindTmplArg(params[i].name, deduced[i], l);
  bool ok = true;
  auto checkOne = [&](const CxxTmplParam& tp, const CxxTmplArg& arg) -> bool {
    Vec<CxxTmplArg> cargs;
    cargs.push(arg);
    if (tp.conceptArgsStart) {
      at = tp.conceptArgsStart;
      pendingGt = false;
      parseTemplateArgs(cargs, &tp.conceptTmpl->params);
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

void CParser::cxxVarArgs(const CxxVarTmpl* vt, Vec<CxxTmplArg>& args, const Loc& l) {
  bool hasPack = vt->params.n && vt->params[vt->params.n - 1].isPack;
  if (!hasPack && args.n > vt->params.n)
    cError(l, "too many template arguments for variable template '%s'", S(vt->name));
  while (args.n < vt->params.n && !vt->params[args.n].isPack) {
    const CxxTmplParam& p = vt->params[args.n];
    if (!p.defStart)
      cError(l, "too few template arguments for variable template '%s'", S(vt->name));
    args.push(cxxEvalTmplDefault(p, vt->params, args, vt->scope));
  }
  cxxTypeValues(vt->params, args);
}

Ent* CParser::instantiateVarTmpl(CxxVarTmpl* vt, Vec<CxxTmplArg>& args, const Loc& l) {
  bool hasPack = vt->params.n && vt->params[vt->params.n - 1].isPack;
  cxxVarArgs(vt, args, l);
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
  SavedFnState sv(*this);
  curNs = cxxNamespaceOf(vt->scope);
  curClass = vt->scope && vt->scope->isClass ? vt->scope->cls : nullptr;
  if (!vt->typeTok)
    fn = sv.fn;
  CxxBinds chosenBindings;
  CxxVarSpec* chosenSpec = cxxPickSpec(vt->specs, vt->params, vt->scope, args, key, chosenBindings, l);
  u32 mark = cxxEnter(vt->scope, vt->outer);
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
  Ent* e;
  if (!vt->typeTok) {
    e = A.make<Ent>();
    e->k = Ent::Enum;
    e->ty = types.tbool;
    e->val = (i64)cxxConceptValue(vt->initTok, types.tbool, l)->ival;
    e->loc = l;
  } else {
    Spec sp;
    Declor d;
    at = chosenSpec ? chosenSpec->typeTok : vt->typeTok;
    specifiers(sp);
    declarator(sp.ty, sp.cnst, d, sp.isRef, sp.isRvalRef);
    at = chosenSpec ? chosenSpec->initTok : vt->initTok;
    if (sp.store == K_static && vt->scope->isClass)
      sp.store = K_NONE;
    if (k() == T_SEMI && vt->scope->isClass && !sp.inl && !vt->defined) {
      sp.store = K_extern;
      Vec<CxxTmplArg>* as = A.make<Vec<CxxTmplArg>>();
      for (const CxxTmplArg& a : args)
        as->push(a);
      vt->declared.push(as);
    }
    sp.inl = true;
    d.loc = vt->loc;
    e = cxxDefineVarInst(vt, args, d, sp);
  }
  leave(mark);
  activeVarTmpls.pop();
  vt->instMap.set(key, e);
  return e;
}

// the value of a concept's definition at tok: false where the substitution fails
Expr* CParser::cxxConceptValue(u32 tok, Type* t, const Loc& l) {
  Expr* volatile iv = nullptr;
  return sfinae([&] {
    at = tok;
    iv = foldConst(assignment());
  })
             ? iv
             : num(0, t, l);
}

Sym CParser::mangleVarInst(const CxxVarTmpl* vt, const Vec<CxxTmplArg>& args) const {
  StrBuf b;
  MangleSubs subs;
  const bool nested = vt->scope && vt->scope != globalNs && !mangleIsDirectStd(vt->scope);
  b.put(nested ? "_ZN" : "_Z");
  mangleTmplName(b, vt->scope, vt->name, &subs, 0);
  b.put('I');
  for (u32 i = 0; i < vt->params.n; i++) {
    const bool pack = vt->params[i].isPack;
    if (pack)
      b.put('J');
    for (u32 j = i; j < args.n && (j == i || pack); j++)
      mangleTmplArgOne(b, args[j], &subs);
    if (pack)
      b.put('E');
  }
  b.put('E');
  if (nested)
    b.put('E');
  return b.intern();
}

// the instance or explicit specialization of vt that d declares, at its initializer
Ent* CParser::cxxDefineVarInst(CxxVarTmpl* vt, const Vec<CxxTmplArg>& args, Declor& d, Spec& sp) {
  if (sp.isConstexpr)
    d.cnst = true;
  d.name = vt->name;
  d.qualScope = vt->scope;
  d.instLink = mangleVarInst(vt, args);
  for (const CxxTmplArg& a : args)
    if (cxxInternal(a))
      sp.store = sp.store == K_extern ? sp.store : (u8)K_static;
  variable(d, sp, nullptr);
  return d.instEnt;
}

bool CParser::cxxPacksIn(u32 s, u32 e, Packs& p) const {
  for (u32 i = s; i < e; i++) {
    u16 tk = toks[i].k;
    u32 end = 0;
    if (kwAt(i) == K_sizeof && i + 2 < e && toks[i + 1].k == T_ELLIPSIS)
      i = skipGroup(i + 2) - 1;
    else if (tk == T_LPAREN || tk == T_LBRACK || tk == T_LBRACE)
      end = skipGroup(i);
    else if (tk == T_LT && i > s && toks[i - 1].k == T_IDENT)
      end = skipAngleBrackets(i);
    if (end && (end <= e || (end == e + 1 && toks[e].k == T_SHR))) {
      // what has a '...' of its own is not expanded again
      Vec<Pair<u32, u32>> parts;
      cxxSplitList(i + 1, std::min(end - 1, e), parts);
      for (const auto& x : parts)
        if (x.first < x.second && !cxxPackEnd(x.first, x.second) && !(tk == T_LPAREN && cxxFold(i)))
          cxxPacksIn(x.first, x.second, p);
      i = end - 1;
      continue;
    }
    if (tk != T_IDENT || kwAt(i))
      continue;
    Ent* pe = cxxLookupName(toks[i].s);
    if (pe && pe->ofPack)
      pe = pe->ofPack;
    if (!pe || (pe->k != Ent::Pack && pe->k != Ent::ValPack))
      continue;
    bool dup = false;
    for (const auto& x : p.names)
      dup |= x.first == toks[i].s;
    if (dup)
      continue;
    u32 len = pe->k == Ent::Pack ? (pe->packElems ? pe->packElems->n : 0) : pe->valPack ? pe->valPack->n
                                                                                        : 0;
    if (!p.names.n)
      p.n = len;
    else if (len != p.n)
      cError(toks[i].loc, "pack expansion contains parameter packs of different lengths");
    p.names.push(makePair(toks[i].s, pe));
  }
  return p.names.n;
}

// a scope with the elements i of the packs
u32 CParser::cxxEnterElem(const Packs& p, u32 i, const Loc& l) {
  u32 mark = enter();
  for (const auto& x : p.names) {
    if (x.second->k == Ent::Pack) {
      if (i < (x.second->packElems ? x.second->packElems->n : 0))
        cxxBindTmplArg(x.first, (*x.second->packElems)[i], l);
      else
        continue;
    } else if (i < x.second->valPack->n) {
      undo.push(Undo{x.first, false, names[x.first]});
      names[x.first] = (*x.second->valPack)[i];
    } else {
      continue;
    }
    names[x.first]->ofPack = x.second;
  }
  return mark;
}

// the class template whose name, maybe qualified, ends at token i
CxxClassTmpl* CParser::cxxClassTmplAt(u32 i) const {
  u32 s = i;
  while (s >= 2 && toks[s - 1].k == C_DCOLON && toks[s - 2].k == T_IDENT && !kwAt(s - 2))
    s -= 2;
  SaveVal<u32> look(lookAt, i);
  if (s == i)
    return cxxLookupClassTmpl(nullptr, toks[i].s);
  CxxScope* qsc = nullptr;
  Ent* e = cxxTmplNameAt(s, i + 2, curClass ? curClass->scope : curNs, qsc) == i ? cxxTmplEnt(i, qsc, nullptr) : nullptr;
  return e ? entAsClassTmpl(e) : nullptr;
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
    const Vec<CxxTmplArg>& args = inst->tmplArgs;
    for (u32 i = 0; i < om->params.n; i++) {
      if (!om->params[i].isPack || (i < args.n && args[i].isPack)) {
        if (i >= args.n)
          return;
        boundArgs.push(args[i]);
        continue;
      }
      CxxTmplArg pk;
      pk.isType = om->params[i].isType;
      pk.isPack = true;
      pk.packElems = A.make<Vec<CxxTmplArg>>();
      for (u32 j = i; j < args.n; j++)
        pk.packElems->push(args[j]);
      boundArgs.push(pk);
    }
  }
  SavedFnState sv(*this, true, true);
  bool savedReplay = inOutOfLineReplay;
  CStruct* savedReplayClass = replayClass;
  inOutOfLineReplay = true;
  SaveVal<bool> ms(inMemberSpec, false);
  replayClass = inst;
  const CxxBinds* savedOuter = replayOuter;
  CxxBinds binds;
  bool renamed = false;
  for (u32 i = 0; i < om->params.n && i < boundArgs.n; i++) {
    bool same = false;
    for (const auto& b : inst->tmplBindings)
      same |= b.first == om->params[i].name && cxxTmplArgEq(b.second, boundArgs[i]);
    renamed |= !same;
    binds.push(makePair(om->params[i].name, boundArgs[i]));
  }
  curNs = om->scope;

  u32 mark = cxxEnter(om->scope, &binds);
  replayOuter = renamed ? A.make<CxxBinds>(std::move(binds)) : nullptr;
  at = om->startTok;
  declaration(nullptr);
  leave(mark);
  inOutOfLineReplay = savedReplay;
  replayClass = savedReplayClass;
  replayOuter = savedOuter;
}

bool CParser::cxxEvalRequiresClause(u32 reqTok, CxxScope* sc, const Vec<CxxTmplParam>* params,
                                    const Vec<CxxTmplArg>* args, const Loc& l) {
  volatile bool holds = false;
  return sfinae([&] {
           curNs = sc;
           if (sc && sc->isClass)
             curClass = sc->cls;
           if (params && args)
             for (u32 i = 0; i < params->n && i < args->n; i++)
               cxxBindTmplArg((*params)[i].name, (*args)[i], l);
           at = reqTok;
           holds = constCond("requires clause");
         }) &&
         holds;
}

// the type of the value parameter i with the arguments before it, null: any (auto)
Type* CParser::cxxValueType(const Vec<CxxTmplParam>& ps, u32 i, const Vec<CxxTmplArg>& args, bool& isRef) {
  if (!ps.n)
    return nullptr;
  const CxxTmplParam& p = ps[i < ps.n ? i : ps.n - 1];
  isRef = p.isRef;
  if (p.valTy)
    return p.valTy->kind == Type::Void ? nullptr : p.valTy;
  if (p.depTyParam) {
    i32 j = cxxFindTmplParam(p.depTyParam, ps);
    if (j < 0 || (u32)j >= args.n || !args[(u32)j].isType || args[(u32)j].isPack)
      return nullptr;
    isRef = args[(u32)j].isRef;
    return args[(u32)j].ty;
  }
  Type* t = nullptr;
  if (p.typeTok)
    sfinae([&] {
      for (u32 j = 0; j < args.n && j < i && j < ps.n; j++)
        cxxBindTmplArg(ps[j].name, args[j], p.loc);
      Spec sp;
      Declor d;
      at = p.typeTok;
      pendingGt = inTmplArg = false;
      specifiers(sp);
      declarator(sp.ty, sp.cnst, d, sp.isRef, sp.isRvalRef);
      t = isFnType(d.ty) ? d.ty->elem : d.ty;
      isRef = d.isRef;
    });
  return t;
}

// [temp.arg.nontype]: the constant expression here, for a parameter of the type want
void CParser::cxxValueArg(CxxTmplArg& a, Type* want, bool isRef) {
  const bool saved = inTmplArg;
  inTmplArg = true;
  SaveVal<u32> su(unevalDepth, 0u);  // a constant is evaluated
  Expr* e = assignment();
  inTmplArg = saved;
  a.isType = false;
  if (want && fnSetOf(e))
    e = cxxChosen(e, isFnType(want) ? want->elem : want);
  if (want && e->ty->plain()->kind == Type::Struct && !isRef)
    if (Expr* c = cxxTryConvOp(e, want, false, e->loc))
      e = c;
  if (const MemberPtrInfo* to = findMemberPtr(want ? want : e->ty); to && isFnType(to->elem)) {
    if (const CxxFunc* f = e->k == EK::StructLit && e->fn ? namedFns.find(e->fn->name) : nullptr) {
      a.cf = f;
      a.obj = mk(EK::Name, f->fn->ty, e->loc);
      a.obj->fn = f->fn;
    } else if (const Expr* p = e->k == EK::StructLit ? pmfPart(e, 0, e->loc) : e; p->k != EK::Null && (p->k != EK::Int || p->ival)) {
      cError(e->loc, "a template argument that is no pointer to a member function");
    }
    a.valTy = to->ty;
    return;
  }
  Expr* o = isRef || isFnName(e) ? e : fold(e);
  while (o->k == EK::Cast && (o->ty->kind == Type::Ptr || o->ty->kind == Type::Fn || findMemberPtr(o->ty)))
    o = o->a;
  const bool addr = o->k == EK::AddrOf || (o->k == EK::Index && isRef);
  if (o->k == EK::AddrOf)
    o = o->a;
  if (o->k == EK::Name && (o->fn || (o->var && o->var->global && (addr || isRef || e->ty->kind == Type::Array)))) {
    a.obj = o;
    a.cf = o->fn ? namedFns.find(o->fn->name) : nullptr;
    a.refTo = isRef;
    a.valTy = want ? want : e->ty->unqual();
    return;
  }
  e = foldConst(e);
  if (e->k == EK::Null)
    e = num(0, e->ty, e->loc);
  if (e->k != EK::Int)
    cError(e->loc, "non-type template argument must be an integer constant");
  a.val = (i64)e->ival;
  a.valTy = want ? want->unqual() : e->ty;
}

// a value has the type of its parameter
void CParser::cxxTypeValues(const Vec<CxxTmplParam>& ps, Vec<CxxTmplArg>& args) {
  for (u32 i = 0; i < args.n && ps.n; i++) {
    if (args[i].isType && !args[i].isPack)
      continue;
    bool isRef = false;
    Type* t = cxxValueType(ps, i, args, isRef);
    auto set = [&](CxxTmplArg& a) {
      if (!a.isType && !a.isPack && t && a.valTy != tdep)
        a.valTy = t->unqual();
    };
    set(args[i]);
    for (u32 j = 0; args[i].isPack && args[i].packElems && j < args[i].packElems->n; j++)
      set((*args[i].packElems)[j]);
  }
}

CStruct* CParser::instantiateClassTmpl(CxxClassTmpl* ct, Vec<CxxTmplArg>& args, const Loc& l, bool fwdOnly) {
  bool hasPack = (ct->params.n && ct->params[ct->params.n - 1].isPack) || ct->uniq;
  if (!hasPack && args.n > ct->params.n)
    cError(l, "too many template arguments for class template '%s'", S(ct->name));
  while (args.n < ct->params.n && !ct->params[args.n].isPack) {
    const CxxTmplParam& p = ct->params[args.n];
    if (!p.defStart)
      cError(l, "too few template arguments for class template '%s'", S(ct->name));
    args.push(cxxEvalTmplDefault(p, ct->params, args, ct->scope));
  }
  cxxTypeValues(ct->params, args);
  Sym key = mangleTmplArgs(args);
  CStruct* existing = ct->instMap.find(key);
  if (existing && (fwdOnly || complete(existing->ty) || existing->instantiating))
    return existing;
  bool dep = false;
  for (u32 i = 0; depSig && i < args.n; i++)
    dep |= cxxDependent(args[i]);
  fwdOnly |= dep;

  CxxBinds chosenBindings;
  CxxClassSpec* chosenSpec = dep ? nullptr : cxxPickSpec(ct->specs, ct->params, ct->scope, args, key, chosenBindings, l);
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
  SaveVal<bool> instGuard(d->instantiating, true);
  d->name = ct->name;
  d->tmplArgsMangled = key;
  d->tmpl = ct;
  if (dep) {
    d->uniq = CStruct::UniqInst;
    d->state = 2;
  }
  d->isTmplSpec = chosenSpec != nullptr;
  d->isExplSpec = chosenSpec && !chosenSpec->params.n;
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
    if (dep)
      ct->instMap.set(key, d);
    else
      ct->addInst(key, d);
  }

  u32 bodyTok = chosenSpec ? chosenSpec->bodyTok : (ct->hasBody ? ct->defTok : 0);
  if (!bodyTok || fwdOnly)
    return d;

  bool trackedSfinae = !existing && cSfinaeJmp != nullptr;
  if (trackedSfinae)
    sfinaeInsts.push(makePair(ct, d));

  SavedFnState sv(*this, true, true);
  curNs = ct->scope;

  u32 mark = cxxEnter(d->scope);
  openInsts.push(makePair(d, depth));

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
  cxxDefinePending(d);
  return d;
}

// the parameters declared in the tokens [s, e)
void CParser::cxxParamPats(u32 s, u32 e, Vec<Pair<u32, u32>>& out, bool& isVar) const {
  cxxSplitList(s, e, out);
  for (Pair<u32, u32>& p : out) {
    p.first = skipAttrs(p.first);
    for (u32 i = p.first; i < p.second; i++)
      if (skipAttrs(i) >= p.second)
        p.second = i;
  }
  if (!out.n || out.back().second != out.back().first + 1)
    return;
  bool dots = toks[out.back().first].k == T_ELLIPSIS;
  isVar |= dots;
  if (dots || (out.n == 1 && kwAt(s) == K_void))
    out.pop();
}

// the tokens of the return type of ft's declaration
Pair<u32, u32> CParser::cxxRetPat(const CxxFuncTmpl* ft) const {
  u32 s = ft->paramEndTok + 1, e = cxxFindTop(T_SEMI, s, cxxFindTop(T_LBRACE, s, toks.n));
  if (u32 t = cxxFindTop(C_ARROW, s, e); t < e)
    return makePair(t + 1, e);
  for (s = ft->declTok; kwAt(s) == K_inline || kwAt(s) == K_static || kwAt(s) == K_constexpr || kwAt(s) == K_extern || kwAt(s) == K_friend;)
    s++;
  e = ft->paramStartTok - 1;
  return makePair(s, e > s ? e - 1 : s);
}

bool CParser::cxxDeduceFuncTmpl(CxxFuncTmpl* ft, const Vec<CxxTmplArg>& explicitArgs, const Vec<Expr*>& args,
                                Vec<CxxTmplArg>& outDeduced, Type* fty) {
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
  // [temp.arg.explicit]: a type for a type, a value for a value
  auto fits = [&](const CxxTmplParam& p, const CxxTmplArg& a) { return a.isPack || p.isTmplTmpl || (p.isType == a.isType && !a.tmplEnt); };
  for (u32 i = 0; i < explicitArgs.n; i++)
    if (!fits(ft->params[packIdx >= 0 && i > (u32)packIdx ? (u32)packIdx : i], explicitArgs[i]))
      return false;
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
  // packs of the class are known parameters
  Vec<Pair<u32, u32>> known;
  for (const Pair<u32, u32>& p : pats) {
    const u32 end = cxxPackEnd(p.first, p.second);
    u32 n = 1;
    bool fixed = end && cxxClassPack(ft, p, n);
    // [temp.deduct.call]/1: one that is not the last has the elements given
    if (end && !fixed && p.second != pats.back().second) {
      fixed = true;
      n = 0;
      for (u32 t = p.first; !n && t < end; t++)
        if (i32 i = toks[t].k == T_IDENT ? cxxFindTmplParam(toks[t].s, ft->params) : -1; i >= 0 && outDeduced[(u32)i].packElems)
          n = outDeduced[(u32)i].packElems->n;
    }
    for (u32 i = 0; i < (fixed ? n : 1); i++)
      known.push(makePair(p.first, fixed ? end : p.second));
  }
  pats = std::move(known);
  u32 dots = pats.n ? cxxPackEnd(pats.back().first, pats.back().second) : 0;
  u32 fixed = pats.n - (dots != 0), minParams = 0;
  auto hasDef = [&](const Vec<Pair<u32, u32>>& ps, u32 k) {
    return k < ps.n && cxxFindTop(T_ASSIGN, ps[k].first, ps[k].second) < ps[k].second;
  };
  for (u32 k = 0; k < fixed; k++)
    if (!hasDef(pats, k) && !hasDef(decl, k))
      minParams = k + 1;
  if (fty) {
    // [temp.deduct.decl], [temp.deduct.funcaddr]: from a function type, void: from none
    if (fty->kind == Type::Fn) {
      Vec<CxxTmplArg> ps;
      for (Type* p : fty->params)
        if (p != tdots) {
          CxxTmplArg a;
          part(a, types.bare(p));
          ps.push(a);
        }
      for (auto& p : pats)
        p.second = cxxFindTop(T_ASSIGN, p.first, p.second);
      TmplDeduct d{ft->params, bound, outDeduced, ft->scope};
      if (fty->params.n - ps.n != isVar || !cxxMatchArgs(pats, ps, d, true))
        return false;
      bool all = true;
      for (u32 k = 0; k < ft->params.n; k++)
        all &= k < bound.n && bound[k];
      if (!all) {
        Vec<Pair<u32, u32>> ret;
        Vec<CxxTmplArg> to;
        CxxTmplArg a;
        ret.push(cxxRetPat(ft));
        part(a, types.bare(fty->elem));
        to.push(a);
        cxxMatchArgs(ret, to, d, false);
      }
    }
  } else if (args.n < minParams || (args.n > fixed && !isVar && !dots))
    return false;
  Vec<bool> explBound;
  for (bool x : bound)
    explBound.push(x);
  if (!fty) {
    CStruct *ownerCls = ft->owner ? ft->owner : ft->friendClass, *savedCls = curClass;
    u32 mark = cxxEnter(ownerCls ? ownerCls->scope : ft->scope, ft->outer);
    if (ownerCls)
      curClass = ownerCls;
    Vec<CxxTmplArg> actuals;
    auto actual = [&](Expr* a) {
      CxxTmplArg x;
      x.isType = true;
      x.ty = a->ty->vol ? a->ty : a->ty->unqual();
      x.cnst = a->cConst;
      x.isRef = isLval(a);
      if (isFnLval(a)) {
        x.ty = fnTypeOf(a->ty);
        x.isRef = true;
      }
      return x;
    };
    for (Expr* a : args)
      actuals.push(actual(a));
    // [temp.deduct.call]/1: a braced list against [s, e): std::initializer_list<P> or P[N]
    auto matchList = [&](auto& self, Expr* list, u32 s, u32 e) -> bool {
      const Vec<Expr*>& es = cxxListElems(list);
      u32 ps = 0, pe = 0;
      for (u32 t = s; t < e && (toks[t].k == T_IDENT || toks[t].k == C_DCOLON); t++)
        if (toks[t].k == T_IDENT && toks[t + 1].k == T_LT && std::string_view(S(toks[t].s)) == "initializer_list") {
          ps = t + 2;
          pe = skipAngleBrackets(t + 1) - 1;
        }
      if (u32 arr = cxxFindTop(T_LBRACK, s, e); !ps && arr < e && es.n) {
        ps = s;
        pe = cxxFindTop(T_LPAREN, s, arr);
        CxxTmplArg n;
        n.isType = false;
        n.val = es.n;
        n.valTy = tuintptr();
        for (u32 p = 0; p < ft->params.n; p++)
          if (toks[arr + 1].k == T_IDENT && ft->params[p].name == toks[arr + 1].s) {
            if (bound[p] && !cxxTmplArgEq(outDeduced[p], n))
              return false;
            bound[p] = true;
            outDeduced[p] = n;
          }
      }
      // elements of a type that is known are converted to it
      if (ps && !cxxDeduces(ps, pe, ft->params, &explBound, ft->scope))
        return true;
      for (u32 i = 0; ps && i < es.n; i++)
        if (isBraces(es[i]) ? !self(self, es[i], ps, pe)
                            : !cxxMatchPattern(ps, pe, actual(es[i]), ft->params, bound, outDeduced, ft->scope, true))
          return false;
      return true;
    };
    // [temp.deduct.call]/6: the one function of a set that matches
    auto matchSet = [&](const FnSet& set, u32 s, u32 e) -> bool {
      if (set.expl || set.e->ftmpls)
        return true;
      const CxxFunc* one = nullptr;
      u32 found = 0;
      auto match = [&](const CxxFunc* f, Vec<bool>& b, Vec<CxxTmplArg>& d) {
        CxxTmplArg x;
        x.isType = true;
        x.ty = f->member == MK_METHOD ? memberPtrType(f->owner, fnTypeOf(fnTy(f))) : fnTypeOf(fnTy(f));
        x.isRef = f->member != MK_METHOD;
        return cxxMatchPattern(s, e, x, ft->params, b, d, ft->scope, true);
      };
      for (const CxxFunc* f : *set.e->overloads) {
        Vec<bool> b;
        Vec<CxxTmplArg> d;
        for (u32 i = 0; i < bound.n; i++) {
          b.push(bound[i]);
          d.push(outDeduced[i]);
        }
        if (match(f, b, d)) {
          found++;
          one = f;
        }
      }
      return found > 1 || (found && match(one, bound, outDeduced));
    };
    bool ok = true;
    for (u32 k = 0; ok && k < args.n && k < fixed; k++) {
      u32 s = pats[k].first, e = pats[k].second;
      // [temp.deduct.call]/1, [temp.arg.explicit]/7: only parameters that
      // mention what is still to be deduced
      bool mentions = cxxDeduces(s, cxxFindTop(T_ASSIGN, s, e), ft->params, &explBound, ft->scope);
      if (mentions && isBraces(args[k]))
        ok = matchList(matchList, args[k], s, e);
      else if (const FnSet* set = mentions ? fnSetOf(args[k]) : nullptr)
        ok = matchSet(*set, s, e);
      else if (mentions)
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
  return cxxFillDefaultArgs(ft, bound, outDeduced);
}

// the default arguments of the parameters left; false: without one, or not valid
bool CParser::cxxFillDefaultArgs(CxxFuncTmpl* ft, Vec<bool>& bound, Vec<CxxTmplArg>& outDeduced) {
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
      if (!sfinae([&] {
            if (ft->params[k].depTypeStart) {
              // the type of the parameter, e.g. enable_if_t<..., bool> = true
              SaveVal<CStruct*> cls(curClass, ft->owner);
              SaveVal<CxxScope*> ns(curNs, ft->scope);
              const u32 mark = cxxEnter(ft->owner ? ft->owner->scope : ft->scope, ft->outer);
              for (u32 j = 0; j < prevA.n; j++)
                cxxBindTmplArg(prevP[j].name, prevA[j], prevP[j].loc);
              at = ft->params[k].depTypeStart;
              Spec dsp;
              specifiers(dsp);
              leave(mark);
            }
            outDeduced[k] = cxxEvalTmplDefault(ft->params[k], prevP, prevA, ft->owner ? ft->owner->scope : ft->scope);
          }))
        return false;
      bound[k] = true;
    }
  }
  return true;
}

// template <...> [explicit[(expr)]] ClassName(...) -> ClassName<...>;
bool CParser::cxxGuide(CxxScope* sc, Vec<CxxTmplParam>& params, u32 reqTok, const Loc& l) {
  const u32 decl = at;
  if (acceptKey(K_explicit) && k() == T_LPAREN)
    skipParens();
  CxxClassTmpl* ct = k() == T_IDENT && !key() && k(1) == T_LPAREN ? entAsClassTmpl(cxxLookupName(peek().s)) : nullptr;
  const u32 open = at + 1;
  if (!ct || k(skipGroup(open) - at) != C_ARROW) {
    at = decl;
    return false;
  }
  CxxFuncTmpl* g = A.make<CxxFuncTmpl>();
  g->name = ct->name;
  g->guideOf = ct;
  g->scope = sc;
  g->params = std::move(params);
  g->reqTok = reqTok;
  g->paramStartTok = open + 1;
  g->paramEndTok = skipGroup(open) - 1;
  g->declTok = g->paramEndTok + 2;
  g->loc = l;
  ct->guides.push(g);
  at = cxxFindTop(T_SEMI, g->declTok, toks.n);
  expect(T_SEMI);
  return true;
}

// [over.match.class.deduct]/1.1: from the constructors that the primary template's definition declares
void CParser::cxxCtorGuides(CxxClassTmpl* ct) {
  if (ct->ctorGuides || !ct->defTok)
    return;
  ct->ctorGuides = true;
  SavedFnState sv(*this);
  curNs = ct->scope;
  at = cxxFindTop(T_LBRACE, ct->defTok, toks.n);
  const u32 end = skipGroup(at) - 1;
  at++;
  while (at < end) {
    const u32 decl = at;
    Vec<CxxTmplParam> own;
    u32 reqTok = 0;
    if (acceptKey(K_template) && k() == T_LT) {
      parseTemplateParams(own);
      reqTok = key() == K_requires ? at + 1 : 0;
      cxxSkipRequiresClause();
    }
    attributes();
    while (key() == K_explicit || key() == K_constexpr || key() == K_inline || key() == K_consteval)
      if (at++; toks[at - 1].s < kw.n && kwAt(at - 1) == K_explicit && k() == T_LPAREN)
        skipParens();
    if ((key() == K_public || key() == K_protected || key() == K_private) && k(1) == T_COLON) {
      at += 2;
      continue;
    }
    if (accept(T_SEMI))
      continue;
    const u32 semi = cxxFindTop(T_SEMI, at, end);
    if (key() == K_using && k(2) == T_ASSIGN && !own.n && (semi > at + 4 || peek(3).s != peek(1).s))
      ct->memberTypes.set(peek(1).s, makePair(at + 3, semi));
    else if (key() == K_typedef && toks[semi - 1].k == T_IDENT)
      ct->memberTypes.set(toks[semi - 1].s, makePair(at + 1, semi - 1));
    if (k() == T_IDENT && peek().s == ct->name && k(1) == T_LPAREN) {
      CxxFuncTmpl* g = A.make<CxxFuncTmpl>();
      g->name = ct->name;
      g->guideOf = ct;
      g->ctorGuide = true;
      g->scope = ct->scope;
      for (const CxxTmplParam& p : ct->params)
        g->params.push(p);
      for (const CxxTmplParam& p : own)
        g->params.push(p);
      g->reqTok = reqTok;
      g->loc = loc();
      g->declTok = decl;
      g->paramStartTok = at + 2;
      g->paramEndTok = skipGroup(at + 1) - 1;
      ct->guides.push(g);
    }
    cxxSkipDeclOrBody();
  }
}

// the arguments for ct where its parameters are bound to those
void CParser::cxxClassArgs(const CxxClassTmpl* ct, const Vec<CxxTmplArg>& bound, Vec<CxxTmplArg>& args) const {
  for (u32 i = 0; i < ct->params.n && i < bound.n; i++)
    if (ct->params[i].isPack && bound[i].isPack)
      for (const CxxTmplArg& a : *bound[i].packElems)
        args.push(a);
    else
      args.push(bound[i]);
}

// the function that stands for the guide ft with these arguments, its result the class
CxxFunc* CParser::cxxGuideFunc(CxxFuncTmpl* ft, const Vec<CxxTmplArg>& args, const Loc& l) {
  CxxFunc* cf = nullptr;
  bool ok = sfinae([&] {
    curNs = ft->scope;
    curClass = nullptr;
    for (u32 i = 0; i < ft->params.n && i < args.n; i++)
      cxxBindTmplArg(ft->params[i].name, args[i], l);
    if (!cxxCheckParamConcepts(ft->params, args, ft->scope, ft->loc) ||
        (ft->reqTok && !cxxEvalRequiresClause(ft->reqTok, ft->scope, nullptr, nullptr, ft->loc)))
      return;
    CStruct* d = nullptr;
    if (ft->ctorGuide) {
      Vec<CxxTmplArg> cargs;
      cxxClassArgs(ft->guideOf, args, cargs);
      d = instantiateClassTmpl(ft->guideOf, cargs, l);
      curClass = d;
    }
    Spec sp;
    Declor dc;
    dc.name = ft->name;
    dc.loc = ft->loc;
    cxxTmplDeclor(ft, sp, dc, l);
    CxxFunc* f = A.make<CxxFunc>();
    f->name = ft->name;
    f->scope = ft->scope;
    f->loc = ft->loc;
    f->isTmplInst = true;
    f->tmpl = ft;
    cxxSetSig(f, dc);
    f->retTy = d ? d->ty : nullptr;
    if (!d) {
      at = ft->declTok;
      const u32 mark = enter();
      cxxBindParams(dc.params, dc.emptyPacks);
      f->retTy = typeName_();
      leave(mark);
    }
    if (f->retTy->plain()->kind == Type::Struct)
      cf = f;
  });
  return ok ? cf : nullptr;
}

// [over.match.class.deduct]/1.5, C++20: the members of an aggregate from its initializers
CStruct* CParser::cxxCtadAggregate(CxxClassTmpl* ct, const Vec<Expr*>& args, const Loc& l) {
  if (!ct->defTok || toks[ct->defTok].k != T_LBRACE)
    return nullptr;
  Vec<bool> bound;
  Vec<CxxTmplArg> deduced;
  bound.resize(ct->params.n);
  deduced.resize(ct->params.n);
  SavedFnState sv(*this);
  curNs = ct->scope;
  const u32 end = skipGroup(ct->defTok) - 1;
  at = ct->defTok + 1;
  for (u32 n = 0; at < end && n < args.n;) {
    const u32 s = at, e = cxxFindTop(T_SEMI, s, end), kwd = key();
    at = e + 1;
    if (kwd == K_static || kwd == K_using || kwd == K_typedef || kwd == K_template || kwd == K_friend || e == s)
      continue;
    u32 nm = e;
    for (u16 t : {T_ASSIGN, T_LBRACE, T_LBRACK, T_COLON})
      nm = std::min(nm, cxxFindTop(t, s, e));
    if (cxxFindTop(T_LPAREN, s, nm) < nm || cxxFindTop(T_COMMA, s, nm) < nm || nm < s + 2 || toks[--nm].k != T_IDENT)
      return nullptr;
    CxxTmplArg a;
    a.ty = args[n]->ty->unqual();
    if (toks[nm + 1].k == T_LBRACK || isBraces(args[n++]))
      continue;
    if (cxxDeduces(s, nm, ct->params, nullptr, ct->scope) &&
        !cxxMatchPattern(s, nm, a, ct->params, bound, deduced, ct->scope, true))
      return nullptr;
  }
  Vec<CxxTmplArg> given, cargs;
  for (u32 i = 0; i < ct->params.n && (bound[i] || !ct->params[i].defStart); i++) {
    if (!bound[i])
      return nullptr;
    given.push(deduced[i]);
  }
  cxxClassArgs(ct, given, cargs);
  return instantiateClassTmpl(ct, cargs, l);
}

// the class that ct stands for in an initialization with args; brace: the token of their '{' or 0
CStruct* CParser::cxxCtadDeduce(CxxClassTmpl* ct, const Vec<Expr*>& args, u32 brace, const Loc& l) {
  // of an object of an instance or of a class derived from one: that
  CStruct* one = args.n == 1 && args[0]->ty->kind == Type::Struct ? (CStruct*)args[0]->ty->sd : nullptr;
  auto instance = [&](auto& self, CStruct* c) -> CStruct* {
    if (c->tmpl == ct)
      return c;
    cxxComplete(c, l);
    for (const CStruct::BaseSub& b : c->cxxBases)
      if (CStruct* r = self(self, b.base))
        return r;
    return nullptr;
  };
  if (one)
    if (CStruct* r = instance(instance, one))
      return r;
  cxxCtorGuides(ct);
  // [over.match.list]: first the constructors that take the braces as one list
  for (u32 phase = brace && args.n ? 0 : 1; phase < 2; phase++) {
    Vec<Expr*> list;
    if (!phase) {
      Expr* x = mk(EK::Block, types.tvoid, l);
      x->ival = brace;
      list.push(x);
    }
    const Vec<Expr*>& as = phase ? args : list;
    for (Expr* a : as)
      if (isBraces(a))
        cxxListElems(a);
    Vec<CxxFunc*> cands;
    Vec<CxxTmplArg> none, deduced;
    for (u32 i = 0; i < ct->guides.n; i++) {
      CxxFuncTmpl* g = ct->guides[i];
      SaveVal<const CxxClassTmpl*> in(guideClass, g->ctorGuide ? ct : nullptr);
      const bool ok = cxxDeduceFuncTmpl(g, none, as, deduced);
      guideClass = nullptr;
      CxxFunc* f = ok ? cxxGuideFunc(g, deduced, l) : nullptr;
      if (f && (phase || (f->params.n && initListElem(f->params[0].ty) && (f->params.n == 1 || f->params[1].defStart))))
        cands.push(f);
    }
    Vec<bool> lv, cs;
    for (Expr* a : as) {
      lv.push(isLval(a));
      cs.push(bool(a->cConst));
    }
    if (cands.n)
      if (CxxFunc* f = cxxResolveOverload(cands, as, lv, cs, l, S(ct->name), true))
        return (CStruct*)f->retTy->plain()->sd;
  }
  if (brace && args.n)
    if (CStruct* r = cxxCtadAggregate(ct, args, l))
      return r;
  if (!args.n) {
    Vec<CxxTmplArg> none;
    return instantiateClassTmpl(ct, none, l);
  }
  cError(l, "cannot deduce the template arguments of '%s'", S(ct->name));
}

// at the initializer of a declaration: '(..)', '{..}', '= ..' or none
CStruct* CParser::cxxCtadOf(CxxClassTmpl* ct, const Loc& l) {
  TokPos sv = savePos();
  Vec<Expr*> args;
  const bool assign = accept(T_ASSIGN);
  const u32 brace = k() == T_LBRACE ? at : 0;
  if (brace || (!assign && k() == T_LPAREN)) {
    at++;
    const u16 end = brace ? T_RBRACE : T_RPAREN;
    cxxParseArgList(args, nullptr, nullptr, end);
    expect(end);
  } else if (assign) {
    args.push(assignment());
  }
  CStruct* c = cxxCtadDeduce(ct, args, brace, l);
  restorePos(sv);
  return c;
}

// the declaration of ft with the arguments now bound
void CParser::cxxTmplDeclor(const CxxFuncTmpl* ft, Spec& sp, Declor& d, const Loc& l) {
  if (ft->guideOf) {
    at = ft->paramStartTok - 1;
    d.ty = suffix(types.tvoid, &d.params, false, false, false, &d);
    return;
  }
  if (!ft->isConvOp && !(ft->owner && ft->name == ft->owner->name)) {
    specifiers(sp);
    declarator(sp.ty, sp.cnst, d, sp.isRef, sp.isRvalRef);
    if (!isFnType(d.ty))
      cError(l, "expected function template definition for '%s'", S(ft->name));
    return;
  }
  attributes();
  for (;; attributes()) {
    if (key() == K_explicit && k(1) == T_LPAREN) {
      at += 2;
      i64 ev = 1;
      Expr* ee = expr();
      evalInt(ee, ev);
      sp.isExplicit = ev != 0;
      expect(T_RPAREN);
      continue;
    }
    sp.isExplicit |= key() == K_explicit;
    sp.isVirtual |= key() == K_virtual;
    if (key() == K_inline || key() == K_constexpr || key() == K_consteval)
      sp.inl = true;
    else if (key() != K_explicit && key() != K_virtual)
      break;
    at++;
  }
  if (ft->isConvOp) {
    d.loc = loc();
    acceptKey(K_operator);
    cxxConvDeclor(d);
    return;
  }
  CxxScope* qsc = nullptr;
  u32 qoff = 0;
  if (peekScopePrefix(0, qsc, qoff))
    at += qoff;
  d.loc = loc();
  at++;  // the class name
  d.name = ft->name;
  d.ty = suffix(types.tvoid, &d.params, false, false, false, &d);
}

CxxFunc* CParser::instantiateFuncTmpl(CxxFuncTmpl* ft, const Vec<CxxTmplArg>& given, const Loc& l, bool sfinaeSig,
                                      bool deferBody) {
  bool uneval = unevalDepth != 0;
  Vec<CxxTmplArg> args;
  for (const CxxTmplArg& a : given)
    args.push(a);
  cxxTypeValues(ft->params, args);
  Sym key = mangleTmplArgs(args);
  if (CxxFunc* cached = ft->instMap.find(key)) {
    if (!deferBody && !uneval && !cached->defined && (cached->bodyTok || cached->initListTok))
      cxxDefineAtEnd(cached);
    if (deferBody || uneval || cached->defined || cached->isSpec)
      return cached;
  }

  SavedFnState sv(*this, true, true);
  CStruct* ownerCls = ft->owner ? ft->owner : ft->friendClass;
  curClass = ownerCls;
  curNs = ft->scope;

  u32 mark = cxxEnter(ownerCls ? ownerCls->scope : ft->scope, ft->outer);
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

  at = ft->declTok;
  CxxFunc* cf = nullptr;
  if (ft->isGenericLambda) {
    Spec sp;
    Declor d;
    d.loc = ft->loc;
    volatile u32 end = 0;
    if (!sfinae([&] {
          at = ft->declTok;
          cxxLambdaDeclor(d, sp);
          end = at;
        })) {
      leave(mark);
      return nullptr;
    }
    cf = cxxMakeTmplFunc(d, sp, ft->scope, ft->owner, MK_METHOD, ft->access, ft, args, key);
    cf->autoRet = !d.hasTrailingRet;
    ft->addInst(key, cf);
    at = end;
    cxxDefineFunc(cf, false);
  } else {
    Spec sp;
    Declor d;
    if (sfinaeSig) {
      volatile u32 end = 0;
      if (!sfinae([&] {
            cxxTmplDeclor(ft, sp, d, l);
            end = at;
          })) {
        leave(mark);
        return nullptr;
      }
      at = end;
    } else {
      cxxTmplDeclor(ft, sp, d, l);
    }
    const bool ctor = ft->owner && !ft->isConvOp && ft->name == ft->owner->name;
    u8 mk = ctor ? MK_CTOR : ft->owner ? ((sp.store == K_static || ft->isStatic) ? MK_STATIC : MK_METHOD)
                                       : MK_NONE;
    cf = cxxMakeTmplFunc(d, sp, ft->scope, ft->owner, mk, ft->access, ft, args, key);
    cf->friendClass = ft->friendClass;
    cf->definedInClass = ft->friendClass != nullptr;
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
    if (sp.isAuto && !d.hasTrailingRet && cf->retTy->kind == Type::Void)
      cf->autoRet = true;
    // Cache before compiling body so recursive template calls resolve to cf
    ft->addInst(key, cf);
    if (k() == T_ASSIGN && this->key(1) == K_delete) {
      cf->isDeleted = true;
    } else if (k() == T_LBRACE || (ctor && k() == T_COLON)) {
      (k() == T_COLON ? cf->initListTok : cf->bodyTok) = at;
      if (!deferBody && (!uneval || cf->autoRet))
        cxxDefineFunc(cf, k() == T_COLON);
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
  const u32 s = at + 1, body = toks[s].k == T_LPAREN ? skipGroup(s) : s, end = skipGroup(body);
  const bool ok = sfinae([&] {
    at = s;
    unevalDepth++;
    if (at < body) {
      Declor d;
      suffix(types.tvoid, &d.params, false, false, false, &d);
      cxxBindParams(d.params, d.emptyPacks);
    }
    expect(T_LBRACE);
    for (; at < end - 1; expect(T_SEMI)) {
      if (acceptKey(K_typename)) {
        typeName_();
      } else if (acceptKey(K_requires)) {
        SaveVal<u32> su(unevalDepth, 0u);
        if (!constCond("nested requirement"))
          cError(l, "nested requirement not satisfied");
      } else if (k() == T_LBRACE) {
        const bool mustQuiet = kwAt(skipGroup(at)) == K_noexcept;
        at++;
        Expr* e = nullptr;
        if (mustQuiet ? !cxxQuiet([&] { e = expr(); }) : !(e = expr()))
          cError(l, "the expression may throw");
        CxxTmplArg t;
        t.isType = true;
        cxxDeclAuto(t, e, true);
        expect(T_RBRACE);
        acceptKey(K_noexcept);
        if (accept(C_ARROW)) {
          CxxScope* qsc = nullptr;
          u32 off = 0;
          if (peekScopePrefix(0, qsc, off))
            at += off;
          const Sym nm = ident("a concept");
          const Ent* c = qsc ? cxxLookupInScope(qsc, nm, false) : cxxLookupName(nm);
          if (!c || c->k != Ent::VarTmpl || c->vtmpl->typeTok)
            cError(l, "'%s' is no concept", S(nm));
          Vec<CxxTmplArg> args;
          args.push(t);
          if (k() == T_LT)
            parseTemplateArgs(args, &c->vtmpl->params);
          const Ent* v = instantiateVarTmpl(c->vtmpl, args, l);
          if (v->k != Ent::Enum || !v->val)
            cError(l, "compound requirement constraint not satisfied");
        }
      } else {
        expr();
      }
    }
  });
  at = end;
  return num(ok, types.tbool, l);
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

// does the list at 'open' name one of the template parameters?
bool CParser::cxxNamesAny(u32 open, const Vec<CxxTmplParam>& params) const {
  for (u32 i = open, end = skipAngleBrackets(open); i < end; i++)
    for (const CxxTmplParam& p : params)
      if (toks[i].k == T_IDENT && toks[i].s == p.name)
        return true;
  return false;
}

// a definition from start on of a member of ct<open ...>, for its instances
void CParser::cxxOutMember(CxxClassTmpl* ct, u32 open, Vec<CxxTmplParam>& params, CxxScope* sc, u32 start, const Loc& l) {
  CxxOutOfLineMember* om = A.make<CxxOutOfLineMember>();
  om->specArgsStart = open;
  Vec<Pair<u32, u32>> args;
  cxxSplitAngleArgs(open, args);
  om->isPartialSpec = args.n != params.n;
  for (u32 i = 0; i < args.n && !om->isPartialSpec; i++) {
    const u32 s = args[i].first, e = args[i].second;
    om->isPartialSpec = e - s != 1 + (toks[e - 1].k == T_ELLIPSIS) || toks[s].k != T_IDENT || toks[s].s != params[i].name;
  }
  om->params = std::move(params);
  om->scope = sc;
  om->startTok = at = start;
  om->loc = l;
  cxxSkipDeclOrBody();
  om->endTok = at;
  if (!ct)
    return;
  ct->outMembers.push(om);
  for (u32 i = 0; i < ct->instances.n; i++)
    if (ct->instances[i].second->state == 2)
      cxxReplayOutOfLineMember(om, ct->instances[i].second);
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
  if ((k(1) != T_LT || !cxxNamesAny(at + 1, params)) && peekScopePrefix(0, qsc, qoff)) {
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
      cxxOutMember(ct, angStart, params, sc, clsStart, l);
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
  // not one of a base class or a used namespace ([basic.scope.hiding])
  const CxxScope* in = ct ? ct->scope : nullptr;
  while (in && in != sc && in->isInline)
    in = in->parent;
  if (!ct || in != sc) {
    ct = A.make<CxxClassTmpl>();
    ct->name = name;
    ct->scope = sc;
    ct->loc = l;
    Ent* e = A.make<Ent>();
    e->k = Ent::ClassTmpl;
    e->ctmpl = ct;
    e->depth = depth;
    e->loc = l;
    sc->setEnt(name, e, inClass ? 0 : declares());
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
        takeDefaults(params, ct->params);
      ct->params = std::move(params);
      ct->what = what;
      ct->isClass = what == K_class;
      ct->isFinal = isFinal;
    }
    return;
  }
  if (ct->params.n == params.n)
    takeDefaults(params, ct->params);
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

// defined here, also without a use
void CParser::cxxInstFunc(CxxFunc* cf) {
  if (!cf || cf->isDeleted || cf->isPure || cf->isImplicit || cf->isDefaulted || !(cf->defined || cf->bodyTok || cf->initListTok))
    return;
  cxxEnsureFuncDefined(cf);
  if (cf->fn)
    cf->fn->weak = false;
}

// a member of a class template's instance declared with 'template <>': not the template's
void CParser::cxxSpecFunc(CxxFunc* cf, bool inl) {
  cf->bodyTok = cf->initListTok = 0;
  cf->defined = false;
  for (Func* f : {cf->fn, cf->partFn})
    if (f) {
      f->weak = f->pub && inl;
      f->checked = false;
      f->body = nullptr;
      if (f->pub)
        ext(f->name)->defined = false;
    }
}

void CParser::cxxInstVar(Var* v) {
  if (v->pub && isDefined(ext(v->name)))
    v->keep = true;
}

// the class c's members, of its nested classes too ([temp.explicit]/11)
void CParser::cxxInstClass(CStruct* c, const Loc& l) {
  for (const Vec<CxxFunc*>* fs : {&c->ctors, &c->methods})
    for (u32 i = 0; i < fs->n; i++)
      if (CxxFunc* f = (*fs)[i]; f->owner == c && (!f->reqTok || cxxEvalRequiresClause(f->reqTok, c->scope, nullptr, nullptr, l)))
        cxxInstFunc(f);
  cxxInstFunc(c->dtorFn);
  for (const auto& s : c->scope->entries.tab)
    if (s.key && s.val->var)
      cxxInstVar(s.val->var);
  for (const auto& s : c->scope->tags.tab)
    if (s.key && s.val->ty && s.val->ty->plain()->kind == Type::Struct)
      if (CStruct* in = cxxClassOf(s.val->ty); in->scope && in->scope->parent == c->scope && in->state == 2)
        cxxInstClass(in, l);
}

// 'template' declaration ([temp.explicit])
void CParser::cxxExplicitInst() {
  Loc l = loc();
  at++;
  if (key() != K_class && key() != K_struct && key() != K_union) {
    cxxParseTemplateExplicitSpec(curNs, false, 0, l, true);
    return;
  }
  at++;
  attributes();
  u32 after = 0;
  Ent* e = cxxLookupTypeAt(0, &after);
  if (!e || !e->ty || e->ty->plain()->kind != Type::Struct)
    cError(loc(), "expected a class template's specialization");
  at += after;
  CStruct* c = (CStruct*)e->ty->plain()->sd;
  needComplete(c->ty, l);
  expect(T_SEMI);
  cxxInstClass(c, l);
}

void CParser::cxxParseTemplateExplicitSpec(CxxScope* sc, bool inClass, u8 access, const Loc& l, bool inst) {
  while (key() == K_template && k(1) == T_LT && k(2) == T_GT)  // of a member template of a specialization
    at += 3;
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
        if (inst)
          cxxInstFunc(cf);
        else if (cf)
          cxxSpecFunc(cf, false);
        if (accept(T_SEMI))
          return;
        if (cf && (k() == T_LBRACE || k() == T_COLON)) {
          cxxDefineFunc(cf, k() == T_COLON);
          return;
        }
        cxxSkipDeclOrBody();
        return;
      }
    }
  }
  Spec sp;
  specifiers(sp);
  Vec<CxxTmplArg> explArgs;
  Declor d;
  d.tmplArgs = &explArgs;
  declarator(sp.ty, sp.cnst, d, sp.isRef, sp.isRvalRef);
  const Loc nl = d.loc;
  const Sym nm = d.name;
  if (!nm)
    cError(nl, "expected the name of a specialization");
  CxxScope* fsc = d.qualScope ? d.qualScope : sc;
  CStruct* owner = d.qualScope && d.qualScope->isClass ? d.qualScope->cls : (inClass ? curClass : nullptr);
  Ent* ve = cxxLookupInScope(fsc, nm, false);
  CxxVarTmpl* vt = ve && ve->k == Ent::VarTmpl ? ve->vtmpl : nullptr;
  if (!isFnType(d.ty)) {
    if (vt) {
      cxxVarArgs(vt, explArgs, nl);
      if (inst) {
        cxxInstVar(instantiateVarTmpl(vt, explArgs, nl)->var);
      } else {
        sp.inl |= d.cnst || sp.isConstexpr;
        vt->instMap.set(mangleTmplArgs(explArgs), cxxDefineVarInst(vt, explArgs, d, sp));
      }
      expect(T_SEMI);
      return;
    }
    if (owner) {
      // of a static data member of a class template: instead of the instance's initializer
      if (ve && ve->k == Ent::Enum)
        cError(nl, "specialization of the constant '%s'", S(nm));
      if (inst && ve && ve->var)
        cxxInstVar(ve->var);
      if (!inst && k() != T_SEMI) {
        if (ve && ve->var) {
          Extern* x = ext(ve->var->name);
          x->defined = false;
          x->init = nullptr;
          ve->var->value = nullptr;
          ve->var->weak = ve->var->ofTmpl = false;
        }
        variable(d, sp, nullptr);
      }
      expect(T_SEMI);
      return;
    }
    cError(nl, "expected function specialization for '%s'", S(nm));
  }
  Ent* ov = cxxLookupInScope(fsc, nm, false);
  if (fsc && fsc->isClass && fsc->cls && (!ov || ov->k != Ent::Overload || !ov->ftmpls || !ov->ftmpls->n)) {
    // Explicit specialization of a member function of a class template:
    // template<> ret Cls<Args>::method(...) { ... }
    CxxFunc* cf = cxxDeclareFunc(d, sp, fsc, fsc->cls, sp.store == K_static ? MK_STATIC : MK_METHOD, 0);
    if (inst)
      cxxInstFunc(cf);
    else
      cxxSpecFunc(cf, sp.inl || sp.isConstexpr);
    if (inst || k() != T_LBRACE)
      expect(T_SEMI);
    else
      cxxDefineFunc(cf, false);
    return;
  }
  if (!ov || ov->k != Ent::Overload || !ov->ftmpls || !ov->ftmpls->n)
    cError(nl, "no function template '%s' to specialize", S(nm));
  // [temp.expl.spec]: the most specialized template that its type fits
  Type* ft = d.ty->elem;
  CxxFuncTmpl* targetFt = nullptr;
  const Vec<Expr*> noArgs;
  Vec<CxxTmplArg> args;
  for (CxxFuncTmpl* t : *ov->ftmpls) {
    Vec<CxxTmplArg> as;
    if (cxxDeduceFuncTmpl(t, explArgs, noArgs, as, ft) && (!targetFt || cxxOrder(t, targetFt, ft->params.n) < 0)) {
      targetFt = t;
      args = std::move(as);
    }
  }
  if (!targetFt)
    cError(nl, "no function template '%s' has this specialization", S(nm));
  if (inst) {
    expect(T_SEMI);
    cxxInstFunc(instantiateFuncTmpl(targetFt, args, l));
    return;
  }
  Sym key = mangleTmplArgs(args);
  u8 mk = owner ? (sp.store == K_static || targetFt->isStatic ? MK_STATIC : MK_METHOD) : MK_NONE;
  // its default arguments are the template's
  u32 from = targetFt->declParamStart ? targetFt->declParamStart : targetFt->paramStartTok;
  const u32 end = targetFt->declParamStart ? targetFt->declParamEnd : targetFt->paramEndTok;
  for (Param_& p : d.params) {
    const u32 next = cxxFindTop(T_COMMA, from, end), def = cxxFindTop(T_ASSIGN, from, next);
    if (def < next && !p.defStart) {
      p.defStart = def + 1;
      p.defEnd = next;
    }
    from = next + 1;
  }
  CxxFunc* cf = cxxMakeTmplFunc(d, sp, fsc, owner, mk, access, targetFt, args, key);
  cf->isSpec = true;
  targetFt->addInst(key, cf);
  if (k() == T_LBRACE)
    cxxDefineFunc(cf, false);
  else
    expect(T_SEMI);
  return;
}

// where the '<' is that token i closes
u32 CParser::cxxAngleStart(u32 i) const {
  u32 open = toks[i].k == T_SHR ? 2 : 1;
  while (i-- > 0 && open)
    open += toks[i].k == T_SHR ? 2 : toks[i].k == T_GT ? 1
                                 : toks[i].k == T_LT   ? -1
                                                       : 0;
  return i + 1;
}

// template <...> [static] [constexpr] Type name [= expr];, of a specialization name<..>, of a member A::name
bool CParser::cxxVarTemplate(CxxScope* sc, Vec<CxxTmplParam>& params, u32 reqTok, bool inClass, const Loc& l) {
  u32 end = at, nameEnd = 0;
  while (end < toks.n) {
    u16 tk = toks[end].k, kwd = kwAt(end);
    if (tk == T_ASSIGN || tk == T_LBRACE || tk == T_SEMI)
      break;
    if (kwd == K_operator || (tk == T_LPAREN && !(end > at && cxxTakesParens(kwAt(end - 1)))))
      return false;
    if (tk == T_LBRACK && end > at && toks[end - 1].k == T_IDENT)
      nameEnd = end;
    end = tk == T_LPAREN || tk == T_LBRACK                       ? skipGroup(end)
          : tk == T_LT && end > at && toks[end - 1].k == T_IDENT ? skipAngleBrackets(end)
                                                                 : end + 1;
  }
  if (!nameEnd)
    nameEnd = end;
  if (end >= toks.n || nameEnd < at + 2)
    return false;
  const u32 start = at;
  u32 nm = nameEnd - 1;
  const bool spec = toks[nm].k == T_GT || toks[nm].k == T_SHR;
  if (spec)
    nm = cxxAngleStart(nm) - 1;
  if (nm <= at || toks[nm].k != T_IDENT || kwAt(nm))
    return false;
  // the scope that qualifies the name
  u32 q = nm;
  while (q > at && toks[q - 1].k == C_DCOLON) {
    q--;
    if (q > at && (toks[q - 1].k == T_GT || toks[q - 1].k == T_SHR))
      q = cxxAngleStart(q - 1);
    if (q > at && toks[q - 1].k == T_IDENT && !kwAt(q - 1))
      q--;
  }
  Ent* ve = nullptr;
  if (q < nm) {
    CxxScope* qsc = nullptr;
    u32 off = 0;
    if (peekScopePrefix(q - at, qsc, off))
      ve = qsc->findEnt(toks[nm].s);
  } else if (spec) {
    ve = cxxLookupInScope(sc, toks[nm].s, false);
    if (!ve)
      ve = cxxLookupName(toks[nm].s);
  }
  CxxVarTmpl* vt = ve && ve->k == Ent::VarTmpl ? ve->vtmpl : nullptr;
  if ((q < nm || spec) && !vt)
    cError(toks[nm].loc, "'%s' is not a variable template", S(toks[nm].s));
  at = cxxFindTop(T_SEMI, end, toks.n);
  expect(T_SEMI);
  if (spec) {
    CxxVarSpec* vsp = A.make<CxxVarSpec>();
    vsp->params = std::move(params);
    vsp->reqTok = reqTok;
    vsp->specArgsStart = nm + 1;
    vsp->specArgsEnd = nameEnd;
    vsp->typeTok = start;
    vsp->initTok = end;
    vsp->loc = l;
    vt->specs.push(vsp);
    return true;
  }
  const bool member = vt;
  if (!vt)
    vt = A.make<CxxVarTmpl>();
  if (!member || !vt->defined) {
    vt->params = std::move(params);
    vt->typeTok = start;
    vt->initTok = end;
    vt->loc = toks[nm].loc;
    vt->defined = member;
    vt->outer = inOutOfLineReplay ? replayOuter : nullptr;
  }
  if (member) {
    TokPos sv = savePos();
    for (Vec<CxxTmplArg>* a : vt->declared) {
      vt->instMap.set(mangleTmplArgs(*a), nullptr);
      instantiateVarTmpl(vt, *a, vt->loc);
    }
    vt->declared.clear();
    restorePos(sv);
    return true;
  }
  vt->name = toks[nm].s;
  vt->scope = sc;
  cxxBindVarTmpl(vt, inClass);
  return true;
}

void CParser::cxxBindVarTmpl(CxxVarTmpl* vt, bool inClass) {
  Ent* e = A.make<Ent>();
  e->k = Ent::VarTmpl;
  e->vtmpl = vt;
  e->depth = depth;
  e->loc = vt->loc;
  vt->scope->setEnt(vt->name, e, inClass ? 0 : declares());
  if (!inClass && vt->scope == globalNs) {
    if (names.n <= vt->name)
      names.resize(vt->name + 1);
    undo.push(Undo{vt->name, false, names[vt->name]});
    names[vt->name] = e;
  }
}

// behind token i of a declaration's type, with its template arguments or the operand of decltype
u32 CParser::cxxSkipOperand(u32 i) const {
  const u8 kk = kwAt(i);
  if (toks[i].k != T_IDENT || i + 1 >= toks.n)
    return i + 1;
  if (toks[i + 1].k == T_LPAREN && (kk == K_decltype || kk == K___decltype || kk == K___typeof__ || kk == K_alignas || kk == K___attribute__))
    return skipGroup(i + 1);
  const u32 e = toks[i + 1].k == T_LT && !kk ? skipAngleBrackets(i + 1) : toks.n;
  return e < toks.n ? e : i + 1;
}

// a declaration with 'friend' among its first specifiers and attributes
bool CParser::cxxFriendDecl() const {
  for (u32 i = at; i < toks.n;) {
    const u8 kk = kwAt(i);
    if (kk == K_constexpr || kk == K_consteval || kk == K_inline)
      i++;
    else if ((toks[i].k == T_LBRACK && toks[i + 1].k == T_LBRACK) || (kk == K___attribute__ && toks[i + 1].k == T_LPAREN))
      i = skipGroup(i + (kk != K_NONE));
    else
      return kk == K_friend;
  }
  return false;
}

// template <...> declaration, or an abbreviated function template (cxxAutoParams)
void CParser::cxxParseTemplateDecl(bool inClass, u8 access) {
  Loc l = loc();
  Vec<CxxTmplParam> params;
  if (acceptKey(K_template))
    parseTemplateParams(params);
  Vec<Sym> values;
  for (const CxxTmplParam& p : params)
    if (!p.isType)
      values.push(p.name);
  SaveVal<const Vec<Sym>*> sv(declValues, &values);
  attributes();
  u32 reqTok = key() == K_requires ? at + 1 : 0;
  cxxSkipRequiresClause();
  CxxScope* sc = inClass ? curClass->scope : curNs;

  // a member template of an explicit specialization
  if (!inClass && !params.n && key() == K_template && k(1) == T_LT && k(2) != T_GT) {
    SaveVal<bool> ss(inMemberSpec, true);
    return cxxParseTemplateDecl(false, access);
  }

  // 0. Friend class/function template inside class body
  CStruct* friendCls = nullptr;
  if (inClass && cxxFriendDecl()) {
    acceptKey(K_friend);
    if (key() == K_class || key() == K_struct || key() == K_union) {
      cxxFriendName(curClass);
      accept(T_SEMI);
      return;
    }
    friendCls = curClass;
    sc = cxxNamespaceOf(curNs);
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
    cxxBindVarTmpl(vt, inClass);
    return;
  }

  // 0b. C++17 deduction guide
  if (cxxGuide(sc, params, reqTok, l))
    return;
  // 0. Alias template: template <...> using Name = Type;
  if (key() == K_using) {
    at++;
    Sym name = ident("alias template name");
    CxxAliasTmpl* atm = A.make<CxxAliasTmpl>();
    atm->attrTok = at;
    at = skipAttrs(at);
    expect(T_ASSIGN);
    atm->name = name;
    atm->scope = sc;
    atm->params = std::move(params);
    atm->rhsTok = at;
    atm->reqTok = reqTok;
    atm->loc = l;
    at = cxxFindTop(T_SEMI, at, toks.n);
    expect(T_SEMI);
    Ent* e = A.make<Ent>();
    e->k = Ent::AliasTmpl;
    e->atmpl = atm;
    e->depth = depth;
    e->loc = l;
    sc->setEnt(name, e, inClass ? 0 : declares());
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
        CxxClassTmpl* cand = cxxClassTmplAt(scan);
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
      scan = cxxSkipOperand(scan);
    }
    cxxSkipDeclOrBody();
    if (outCt)
      cxxOutMember(outCt, outAngStart, params, sc, innerTmplStart, l);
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
      if ((tk == T_LPAREN || tk == T_ASSIGN || tk == T_SEMI || tk == T_LBRACK) && par == 0) {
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
              cxxOutMember(outCt, lastAngStart, params, sc, at, l);
              return;
            }
          }
        }
        break;
      }
      if (tk == T_IDENT && scan + 1 < toks.n && toks[scan + 1].k == T_LT) {
        CxxClassTmpl* cand = cxxClassTmplAt(scan);
        if (cand && cxxNamesAny(scan + 1, params)) {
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
      scan = cxxSkipOperand(scan);
    }
  }

  // the type of each auto parameter is one more template parameter
  if (const u32 open = cxxAutoParams())
    cxxInventParams(open, params);

  // 2b. Variable template: template <...> [static] [constexpr] Type name = expr;
  if (params.n > 0 && cxxVarTemplate(sc, params, reqTok, inClass, l))
    return;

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
  u32 paramStart = 0, paramEnd = 0, nameTok = 0;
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
    // the name is inside: void (*f(T))(int), int (T::*f(T))(int)
    u32 in = scan + 1;
    for (u32 q; toks[scan].k == T_LPAREN && in + 1 < toks.n && toks[in].k == T_IDENT; in = q + 1)
      if (q = toks[in + 1].k == T_LT ? skipAngleBrackets(in + 1) : in + 1; q >= toks.n || toks[q].k != C_DCOLON)
        break;
    if (toks[scan].k == T_LPAREN && in < toks.n && (toks[in].k == T_STAR || (in == scan + 1 && (toks[in].k == T_AMP || toks[in].k == T_ANDAND)))) {
      scan++;
      continue;
    }
    if (toks[scan].k == T_LPAREN) {
      // a name in parentheses: bool (isnan)(T)
      const bool wrapped = scan > declTok && scan + 3 < toks.n && toks[scan + 1].k == T_IDENT && toks[scan + 2].k == T_RPAREN && toks[scan + 3].k == T_LPAREN;
      scan += 3 * wrapped;
      // Check token(s) immediately before '(' (skipping any [[attr]] between name and '(')
      u32 nEnd = scan - wrapped;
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
      nameTok = std::min(opScan, nEnd - 1);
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
  declares();
  ft->pos = inClass ? 0 : paramStart;
  CxxScope* ftScope = sc;
  CStruct* ftOwner = inClass ? curClass : nullptr;
  if (!inClass && paramStart > declTok + 1) {
    // Check for out-of-line member function template: ret Cls::member(...)
    u32 qpos = nameTok;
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
      } else if (qsc) {
        ftScope = qsc;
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
  if (friendCls)
    friendCls->friends.push(fnName);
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
  ft->outer = inOutOfLineReplay ? replayOuter : nullptr;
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
  bool hidden = false;
  if (isCtorTmpl) {
    targetList = &ftOwner->ctorTmpls;
  } else {
    if (friendCls && !ftOwner) {
      hidden = true;
      if (Ent* e = ftScope->findEnt(fnName); e && e->k == Ent::Overload && e->ftmpls)
        for (CxxFuncTmpl* ex : *e->ftmpls)
          hidden &= ex->params.n != ft->params.n || !cxxSameParams(ex, ft);
    }
    Ent* ov = cxxEnsureOverloadEnt(hidden ? cxxFriends(ftScope) : ftScope, fnName, l);
    if (!ov->ftmpls)
      ov->ftmpls = A.make<Vec<CxxFuncTmpl*>>();
    targetList = ov->ftmpls;
  }
  if (ftHasBody) {
    for (CxxFuncTmpl* ex : *targetList) {
      bool exHasBody = ex->endTok > ex->declTok && toks[ex->endTok - 1].k == T_RBRACE;
      if ((!exHasBody || inMemberSpec || ex->isSpec) && ex->params.n == ft->params.n && ex->owner == ft->owner) {
        if (!cxxSameParams(ex, ft))
          continue;
        if (ex->isSpec && !inMemberSpec)
          return;
        ex->isSpec = inMemberSpec;
        takeDefaults(ft->params, ex->params);
        if (!ex->declParamStart) {
          ex->declParamStart = ex->paramStartTok;
          ex->declParamEnd = ex->paramEndTok;
        }
        ex->params = std::move(ft->params);
        ex->declTok = ft->declTok;
        ex->paramStartTok = ft->paramStartTok;
        ex->paramEndTok = ft->paramEndTok;
        ex->endTok = ft->endTok;
        ex->outer = ft->outer;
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
              if (!icf || icf->defined || icf->isSpec)
                continue;
              for (u32 bi = 0; bi < ex->params.n && bi < icf->tmplBindings.n; bi++)
                icf->tmplBindings[bi].first = ex->params[bi].name;
              icf->outer = ex->outer;
              Declor d;
              const u32 mark = cxxEnter(ex->owner ? ex->owner->scope : ex->scope, ex->outer);
              for (const auto& b : icf->tmplBindings)
                cxxBindTmplArg(b.first, b.second, ex->loc);
              if (sfinae([&] {
                    Spec sp;
                    curNs = ex->scope;
                    curClass = ex->owner;
                    at = ex->declTok;
                    cxxTmplDeclor(ex, sp, d, ex->loc);
                  }))
                cxxTakeNames(icf, d.params, d.emptyPacks);
              leave(mark);
              icf->bodyTok = bpos;
              if (cpos)
                icf->initListTok = cpos;
              if (icf->fn && (!icf->fn->pub || ext(icf->fn->name)->used))
                cxxDefineAtEnd(icf);
            }
          }
        }
        return;
      }
    }
  }
  targetList->push(ft);
  if (isCtorTmpl || hidden)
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

void CParser::cxxDefineTmplFuncBody(CxxFunc* cf) {
  if (!cf || cf->defined || (!cf->bodyTok && !cf->initListTok) || (unevalDepth && !cf->autoRet))
    return;
  SavedFnState sv(*this, true, true);
  CStruct* ownerCls = cf->bodyClass();
  curClass = ownerCls;
  curNs = cf->scope;
  u32 mark = cxxEnter(ownerCls ? ownerCls->scope : cf->scope, cf->outer);
  for (const auto& b : cf->tmplBindings)
    cxxBindTmplArg(b.first, b.second, cf->loc);
  at = cf->initListTok ? cf->initListTok : cf->bodyTok;
  SaveVal<u32> su(unevalDepth, cf->autoRet ? 0u : unevalDepth);
  cxxDefineFunc(cf, cf->initListTok != 0);
  leave(mark);
}

CxxFunc* CParser::cxxResolveCall(const Vec<CxxFunc*>& nonTmpls, const Vec<CxxFuncTmpl*>& ftmpls,
                                 const Vec<CxxTmplArg>& explicitArgs, bool hasExplicitArgs,
                                 const Vec<Expr*>& args, const Vec<bool>& lv, const Vec<bool>& cs,
                                 const Loc& l, const char* name, bool allowFail, bool objConst,
                                 bool objVol, bool objRval, bool implicit) {
  Vec<CxxFunc*> allCands;
  if (!hasExplicitArgs)
    for (CxxFunc* cf : nonTmpls)
      allCands.push(cf);
  for (Expr* a : args)
    if (isBraces(a))
      cxxListElems(a);
  bool sfinae = allowFail || (ftmpls.n + nonTmpls.n > 1) || cSfinaeJmp != nullptr;
  cxxAddInstances(ftmpls, explicitArgs, args, l, sfinae, implicit, allCands);
  CxxFunc* best = cxxResolveOverload(allCands, args, lv, cs, l, name, allowFail, objConst, objVol, objRval, implicit);
  // (a constructor by its call: this may be a candidate's conversion)
  if (best && best->member != MK_CTOR && best->isTmplInst && !best->defined && best->bodyTok)
    cxxDefineAtEnd(best);
  return best;
}

}  // namespace rivr_c
