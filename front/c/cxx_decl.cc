// rivr - C/C++ front end (classes, special members, vtables, RTTI, exceptions and mangling)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "parse_priv.h"

namespace rivr_c {

const char* CParser::mangleOpCode(std::string_view op, bool unary) {
  if (op == "operator+")
    return unary ? "ps" : "pl";
  if (op == "operator-")
    return unary ? "ng" : "mi";
  if (op == "operator*")
    return unary ? "de" : "ml";
  if (op == "operator/")
    return "dv";
  if (op == "operator%")
    return "rm";
  if (op == "operator==")
    return "eq";
  if (op == "operator!=")
    return "ne";
  if (op == "operator<")
    return "lt";
  if (op == "operator<=")
    return "le";
  if (op == "operator>")
    return "gt";
  if (op == "operator>=")
    return "ge";
  if (op == "operator<=>")
    return "ss";
  if (op == "operator[]")
    return "ix";
  if (op == "operator()")
    return "cl";
  if (op == "operator=")
    return "aS";
  if (op == "operator+=")
    return "pL";
  if (op == "operator-=")
    return "mI";
  if (op == "operator*=")
    return "mL";
  if (op == "operator/=")
    return "dV";
  if (op == "operator%=")
    return "rM";
  if (op == "operator&=")
    return "aN";
  if (op == "operator|=")
    return "oR";
  if (op == "operator^=")
    return "eO";
  if (op == "operator<<=")
    return "lS";
  if (op == "operator>>=")
    return "rS";
  if (op == "operator&&")
    return "aa";
  if (op == "operator||")
    return "oo";
  if (op == "operator,")
    return "cm";
  if (op == "operator++")
    return "pp";
  if (op == "operator--")
    return "mm";
  if (op == "operator!")
    return "nt";
  if (op == "operator~")
    return "co";
  if (op == "operator->")
    return "pt";
  if (op == "operator->*")
    return "pm";
  if (op == "operator<<")
    return "ls";
  if (op == "operator>>")
    return "rs";
  if (op == "operator&")
    return unary ? "ad" : "an";
  if (op == "operator|")
    return "or";
  if (op == "operator^")
    return "eo";
  if (op == "operator new")
    return "nw";
  if (op == "operator new[]")
    return "na";
  if (op == "operator delete")
    return "dl";
  if (op == "operator delete[]")
    return "da";
  return nullptr;
}

// the name of a template, a substitution of its own; uniq: of a template template parameter
void CParser::mangleTmplName(StrBuf& b, CxxScope* parent, Sym name, MangleSubs* subs, u32 uniq) const {
  StrBuf key;
  if (CStruct::isParam(uniq)) {
    mangleParam(key, uniq);
  } else {
    mangleScopeChain(key, parent, nullptr, false);
    mangleNamePart(key, S(name));
  }
  Sym ks = key.intern();
  if (i32 idx = subs ? subs->find(ks) : -1; idx >= 0) {
    MangleSubs::emitRef(b, (u32)idx);
    return;
  }
  if (CStruct::isParam(uniq)) {
    b.put(S(ks));
  } else {
    mangleScopeChain(b, parent, subs, false);
    mangleNamePart(b, S(name));
  }
  if (subs)
    subs->add(ks);
}

// c in place of what depends on a template parameter
bool CParser::mangleUniq(StrBuf& b, const CStruct* c, MangleSubs* subs) const {
  if (!CStruct::isParam(c->uniq) && c->uniq != CStruct::UniqText && c->uniq != CStruct::UniqDots)
    return false;
  StrBuf key;
  if (CStruct::isParam(c->uniq)) {
    mangleParam(key, c->uniq);
  } else if (c->uniq == CStruct::UniqDots) {
    key.put("Dp");
    mangleType(key, c->dots);
  } else {
    key.put(S(c->name));
  }
  Sym ks = key.intern();
  // (a placeholder type is as a builtin one)
  if (!subs || S(ks) == std::string_view("Da") || S(ks) == std::string_view("Dc")) {
    b.put(S(ks));
    return true;
  }
  if (i32 idx = subs->find(ks); idx >= 0) {
    MangleSubs::emitRef(b, (u32)idx);
    return true;
  }
  if (c->uniq == CStruct::UniqDots) {
    b.put("Dp");
    mangleType(b, c->dots, subs);
  } else {
    b.put(S(ks));
  }
  subs->add(ks);
  return true;
}

void CParser::mangleScopeChain(StrBuf& b, CxxScope* sc, MangleSubs* subs, bool isLast) const {
  if (!sc || sc == globalNs)
    return;
  if (mangleIsDirectStd(sc)) {
    b.put("St");
    return;
  }
  if (sc->isClass && sc->cls) {
    if (mangleUniq(b, sc->cls, subs))
      return;
    if (const char* abbr = mangleStdClassAbbr(sc->cls)) {
      b.put(abbr);
      return;
    }
  }
  // Check substitution for non-final prefix (and full class when referenced as type)
  if (subs && !isLast) {
    StrBuf key;
    mangleScopeChain(key, sc, nullptr, false);
    Sym ks = key.intern();
    i32 idx = subs->find(ks);
    if (idx >= 0) {
      MangleSubs::emitRef(b, (u32)idx);
      return;
    }
    if (sc->isClass && sc->cls && mangleIsStdAllocator(sc->cls)) {
      b.put("Sa");
      if (sc->cls->isInst()) {
        mangleTmplArgsTo(b, sc->cls, subs);
        subs->add(ks);
      }
      return;
    }
    if (sc->isClass && sc->cls && sc->cls->isInst()) {
      mangleTmplName(b, sc->parent, sc->name, subs, sc->cls->tmpl ? sc->cls->tmpl->uniq : 0);
      mangleTmplArgsTo(b, sc->cls, subs);
    } else {
      mangleScopeChain(b, sc->parent, subs, false);
      mangleNamePart(b, S(sc->name));
    }
    if (sc->isClass && sc->cls && sc->cls->localId)
      b.put("_L").putU64(sc->cls->localId);
    subs->add(ks);
    return;
  }
  if (sc->isClass && sc->cls && mangleIsStdAllocator(sc->cls)) {
    b.put("Sa");
    if (sc->cls->isInst())
      mangleTmplArgsTo(b, sc->cls, subs);
    return;
  }
  if (subs && sc->isClass && sc->cls && sc->cls->isInst()) {
    mangleTmplName(b, sc->parent, sc->name, subs, sc->cls->tmpl ? sc->cls->tmpl->uniq : 0);
    mangleTmplArgsTo(b, sc->cls, subs);
    return;
  }
  mangleScopeChain(b, sc->parent, subs, false);
  mangleNamePart(b, S(sc->name));
  if (sc->isClass && sc->cls && sc->cls->isInst())
    mangleTmplArgsTo(b, sc->cls, subs);
  if (sc->isClass && sc->cls && sc->cls->localId)
    b.put("_L").putU64(sc->cls->localId);
  else if (sc->localId)
    b.put("_L").putU64(sc->localId);
}

void CParser::mangleFnType(StrBuf& b, Type* f, MangleSubs* subs) const {
  if (f->id.quals & FQ_VOLATILE)
    b.put('V');
  if (f->id.quals & FQ_CONST)
    b.put('K');
  if (f->id.quals & FQ_NOEXCEPT)
    b.put("Do");
  b.put('F');
  mangleType(b, f->elem, subs);
  for (Type* p : f->params)
    if (p == tdots)
      b.put('z');
    else
      mangleType(b, p, subs);
  if (!f->params.n)
    b.put('v');
  if (f->id.quals & (FQ_LREF | FQ_RREF))
    b.put(f->id.quals & FQ_LREF ? 'R' : 'O');
  b.put('E');
}

// Itanium C++ ABI 5.1.5: t's encoding; without subs the complete one, their key
void CParser::mangleType(StrBuf& b, Type* t, MangleSubs* subs) const {
  bool isFn = t->kind == Type::Void && t->elem, cv = t->vol || t->id.vol || t->id.cnst;
  const MemberPtrInfo* mi = findMemberPtr(t);
  bool simple = !cv && ((t->isNum() && !t->ed && !mi) || t->kind == Type::Bool || (t->kind == Type::Void && !isFn) ||
                        t->id.rank == 6 || wideOf(t));
  Sym ks = 0;
  if (subs && !simple && (cv || mi || t->kind != Type::Struct || complexElemOf(t) || vecElemOf(t))) {
    StrBuf key;
    mangleType(key, t, nullptr);
    ks = key.intern();
    if (i32 idx = subs->find(ks); idx >= 0) {
      MangleSubs::emitRef(b, (u32)idx);
      return;
    }
  }
  struct Added {
    MangleSubs* subs;
    Sym& ks;
    ~Added() {
      if (ks)
        subs->add(ks);
    }
  } added{subs, ks};
  if (cv) {
    if (t->vol || t->id.vol)
      b.put('V');
    if (t->id.cnst)
      b.put('K');
    mangleType(b, t->unqual(), subs);
    return;
  }
  if (CxxScope* es = enumScopeOf(t)) {
    if (!es->parent || es->parent == globalNs || mangleIsDirectStd(es->parent)) {
      mangleScopeChain(b, es, subs, true);
    } else {
      b.put('N');
      mangleScopeChain(b, es, subs, true);
      b.put('E');
    }
    return;
  }
  if (t->id.rank == 6) {
    b.put("Dn");
    return;
  }
  if (t->kind == Type::Ptr) {
    b.put(t->id.ref == 1 ? 'R' : t->id.ref ? 'O'
                                           : 'P');
    mangleType(b, t->elem, subs);
    return;
  }
  if (t->kind == Type::Fn) {
    b.put('P');
    if (subs) {
      mangleType(b, fnTypeOf(t), subs);
      return;
    }
  }
  if (isFn || t->kind == Type::Fn) {
    mangleFnType(b, isFn ? t->elem : t, subs);
    return;
  }
  if (t->kind == Type::Bool) {
    b.put('b');
    return;
  }
  if (t->kind == Type::Float) {
    // the 128-bit one where the ABI had one of 64 bits before
    const bool wide = T.longDouble == RF_IBM || (T.longDouble == RF_QUAD && (T.cc == CC_ALPHA || T.cc == CC_SPARC32));
    b.put(t->plain() == tldouble ? wide ? "g" : "e" : t->bits == 32 ? "f"
                                                  : t->bits == 64   ? "d"
                                                                    : "DF16_");
    return;
  }
  if (mi) {
    b.put('M');
    if (mi->cls)
      mangleType(b, mi->cls->ty, subs);
    else
      b.put('v');
    if (subs && isFnType(mi->elem)) {
      // the type of a member function of this class is a substitution of its own
      mangleFnType(b, mi->elem->elem, subs);
      subs->entries.push(0);
    } else {
      mangleType(b, mi->elem, subs);
    }
    return;
  }
  if (t->kind == Type::Int) {
    static const char* const sized[][2] = {{"h", "a"}, {"t", "s"}, {"j", "i"}, {"y", "x"}};
    static const char* const ranked[][2] = {{"m", "l"}, {"y", "x"}, {"c", "c"}};
    static const char* const chars[] = {"Du", "Ds", "Di"};
    u32 size = t->bits == 8 ? 0 : t->bits == 16 ? 1
                              : t->bits == 32   ? 2
                                                : 3,
        rk = t->id.rank;
    b.put(rk == 5 ? "w" : rk == 4 ? chars[size]
                      : rk        ? ranked[rk - 1][t->sign]
                                  : sized[size][t->sign]);
    return;
  }
  if (t->kind == Type::Array) {
    b.put('A');
    if (t->len >= depLen)
      b.put(S(depVals[(u32)(t->len - depLen)]));
    else if (t->len)
      b.putU64(t->len);
    b.put('_');
    mangleType(b, t->elem, subs);
    return;
  }
  if (t->kind == Type::Struct) {
    CStruct* cs = (CStruct*)t->sd;
    if (cs->wide) {
      b.put(cs->wide == 1 ? 'n' : 'o');
      return;
    }
    if (cs->vecElem) {
      b.put("Dv").putU64(t->size() / cs->vecElem->size()).put('_');
      mangleType(b, cs->vecElem, subs);
      return;
    }
    if (cs->complexElem) {
      b.put('C');
      mangleType(b, cs->complexElem, subs);
      return;
    }
    if (const char* abbr = mangleStdClassAbbr(cs)) {
      b.put(abbr);
      return;
    }
    if (mangleUniq(b, cs, subs))
      return;
    CxxScope* in = cs->scope ? cs->scope->parent : nullptr;
    bool isStd = mangleIsDirectStd(in), alloc = mangleIsStdAllocator(cs),
         nested = !cs->localId && !alloc && in && in != globalNs && !isStd;
    if (subs) {
      StrBuf key;
      if (nested)
        mangleScopeChain(key, cs->scope, nullptr, false);
      else
        mangleType(key, t, nullptr);
      ks = key.intern();
      if (i32 idx = subs->find(ks); idx >= 0) {
        ks = 0;
        MangleSubs::emitRef(b, (u32)idx);
        return;
      }
    }
    if (cs->localId) {
      StrBuf lbuf;
      lbuf.put('L').putU64(cs->localId).put('_').put(S(cs->name));
      mangleNamePart(b, lbuf.c_str());
    } else if (nested) {
      b.put('N');
      mangleScopeChain(b, cs->scope, subs, true);
      b.put('E');
    } else if (alloc) {
      b.put("Sa");
    } else if (cs->isInst()) {
      mangleTmplName(b, in, cs->name, subs, cs->tmpl ? cs->tmpl->uniq : 0);
    } else {
      if (isStd)
        b.put("St");
      mangleNamePart(b, S(cs->name));
    }
    if (!cs->localId && !nested && cs->isInst())
      mangleTmplArgsTo(b, cs, subs);
    if (ks) {
      subs->add(ks);
      ks = 0;
    }
    return;
  }
  b.put('v');
}

static bool scopeHasCxx11(const CxxScope* sc) {
  for (; sc; sc = sc->parent)
    if (sc->name && std::string_view(S(sc->name)) == "__cxx11")
      return true;
  return false;
}

static bool typeHasCxx11(Type* t) {
  if (!t)
    return false;
  t = t->plain();
  while (t->kind == Type::Ptr || t->kind == Type::Array)
    t = t->elem->plain();
  if (t->kind != Type::Struct || !t->sd)
    return false;
  CStruct* cs = (CStruct*)t->sd;
  if (scopeHasCxx11(cs->scope))
    return true;
  for (const CxxTmplArg& a : cs->tmplArgs)
    if (a.isType && typeHasCxx11(a.ty))
      return true;
  return false;
}

// a name in sc of something of type t whose tag no part of the name shows
static bool needsCxx11Tag(Type* t, const CxxScope* sc) {
  if (!typeHasCxx11(t) || scopeHasCxx11(sc))
    return false;
  for (; sc && sc->isClass && sc->cls; sc = sc->parent)
    if (typeHasCxx11(sc->cls->ty))
      return false;
  return true;
}

Sym CParser::mangleGlobal(Sym name, CxxScope* sc, Type* t) const {
  const char* tag = needsCxx11Tag(t, sc) ? "B5cxx11" : "";
  if (externCDepth || ((!sc || sc == globalNs) && !*tag))
    return name;
  StrBuf b;
  if (!sc || sc == globalNs) {
    b.put("_Z");
    mangleNamePart(b, S(name));
    return b.put(tag).intern();
  }
  if ((!sc->parent || sc->parent == globalNs) && !sc->isClass && std::string_view(S(sc->name)) == "std") {
    b.put("_ZSt");
    mangleNamePart(b, S(name));
    return b.put(tag).intern();
  }
  b.put("_ZN");
  mangleScopeChain(b, sc);
  mangleNamePart(b, S(name));
  b.put(tag).put('E');
  return b.intern();
}

// variant of a constructor or destructor: 1 complete object, 2 base class part
Sym CParser::mangleFunc(const CxxFunc* cf, char variant) const {
  if (cf->isExternC || (!cf->owner && (!cf->scope || cf->scope == globalNs) && std::string_view(S(cf->name)) == "main"))
    return cf->name;
  StrBuf b;
  MangleSubs subs;
  mangleFuncTo(b, cf, variant, subs);
  return b.intern();
}

void CParser::mangleFuncTo(StrBuf& b, const CxxFunc* cf, char variant, MangleSubs& subs) const {
  std::string_view nm = S(cf->name);
  b.put("_Z");
  bool directStd = !cf->owner && cf->scope && mangleIsDirectStd(cf->scope);
  bool nested = !directStd && (cf->owner || (cf->scope && cf->scope != globalNs));
  if (directStd) {
    b.put("St");
  } else if (nested) {
    b.put('N');
    if (cf->isVolatileMethod)
      b.put('V');
    if (cf->isConstMethod)
      b.put('K');
    if (cf->refQual == 1)
      b.put('R');
    else if (cf->refQual == 2)
      b.put('O');
    mangleScopeChain(b, cf->owner ? cf->owner->scope : cf->scope, &subs, false);
  }
  bool unaryOp = (cf->member == MK_METHOD && cf->params.n == 0) || (!cf->owner && cf->params.n == 1);
  const u32 nameAt = (u32)std::string_view(b.c_str()).size();
  // a template's function has the types of its template
  const CxxFunc* sig = cf->tmpl && cf->tmpl->sig ? cf->tmpl->sig : cf;
  const bool conv = !mangleOpCode(nm, unaryOp) && (cf->isConvOp || nm.substr(0, 9) == "operator "),
             special = cf->member == MK_CTOR || cf->member == MK_DTOR || conv;
  if (cf->member == MK_CTOR)
    b.put('C').put(variant);
  else if (cf->member == MK_DTOR)
    b.put('D').put(variant);
  else if (const char* oc = mangleOpCode(nm, unaryOp))
    b.put(oc);
  else if (std::string_view lit = "operator\"\""; nm.substr(0, lit.size()) == lit) {
    b.put("li");
    size_t pos = nm.find_first_not_of(' ', lit.size());
    if (pos != std::string_view::npos)
      mangleNamePart(b, nm.substr(pos));
  } else if (conv) {
    b.put("cv");
    mangleType(b, full(sig->retTy, sig->retConst, sig->retRef, sig->retRvalRef), &subs);
  } else {
    mangleNamePart(b, nm);
  }
  // Itanium C++ ABI: propagate [abi:cxx11] ("B5cxx11") from return type when not already in scope/params
  if (!cf->tmpl && cf->member != MK_CTOR && cf->member != MK_DTOR && needsCxx11Tag(cf->retTy, cf->owner ? cf->owner->scope : cf->scope)) {
    bool inParam = false;
    for (const CxxParam& p : cf->params)
      inParam |= typeHasCxx11(p.ty);
    if (!inParam)
      b.put("B5cxx11");
  }
  if (cf->tmpl) {
    if (Sym t = cf->tmpl->sig ? 0 : cf->tmpl->sigText) {
      b.put('B');
      mangleNamePart(b, S(t));
    }
    StrBuf key;
    mangleScopeChain(key, cf->owner ? cf->owner->scope : cf->scope);
    key.put(b.c_str() + nameAt);
    subs.add(key.intern());
    mangleTmplArgsTo(b, cf->tmplArgs, &subs, &cf->tmpl->params);
  }
  if (nested)
    b.put('E');
  if (cf->tmpl && !special)
    mangleType(b, full(sig->retTy, sig->retConst, sig->retRef, sig->retRvalRef), &subs);
  if (!sig->params.n && !cf->isVariadic) {
    b.put('v');
  } else {
    for (const CxxParam& p : sig->params)
      mangleType(b, p.isRef ? full(p.ty, p.isConst, true, p.isRvalRef) : p.ty->unqual(), &subs);
    if (cf->isVariadic)
      b.put('z');
  }
}

// [special]: the member function f as one of its class
void CParser::cxxSpecial(CxxFunc* f) {
  CStruct* d = f->owner;
  auto fits = [&] { return !f->reqTok || cxxEvalRequiresClause(f->reqTok, d->scope, nullptr, nullptr, f->loc); };
  const bool one = f->params.n && f->params[0].isRef && f->params[0].ty->plain() == d->ty &&
                   (f->params.n == 1 || f->params[1].defStart);
  if (f->member == MK_CTOR) {
    if ((!f->params.n || f->params[0].defStart) && fits())
      d->defCtor = f;
    if (one && fits()) {
      f->isCopyCtor = !f->params[0].isRvalRef;
      (f->isCopyCtor ? d->copyCtor : d->moveCtor) = f;
    }
  } else if (f->member != MK_DTOR && one && f->name == strtab.intern("operator=") && fits()) {
    (f->params[0].isRvalRef ? d->moveAssign : d->copyAssign) = f;
  }
}

CxxFunc* CParser::cxxDeclareFunc(Declor& d, const Spec& sp, CxxScope* sc, CStruct* owner, u8 member, u8 access, bool friend_) {
  Type* ft = d.ty->elem;
  // [class.free]: static also without the word
  if (std::string_view n = S(d.name); owner && (n.substr(0, 12) == "operator new" || n.substr(0, 15) == "operator delete"))
    member = MK_STATIC;
  CxxFunc* cand = A.make<CxxFunc>();
  if (!owner)
    cand->pos = declares();
  cand->name = d.name;
  cand->scope = sc ? sc : curNs;
  cand->owner = owner;
  cand->member = member;
  cand->access = access;
  cand->isVirtual = sp.isVirtual;
  cand->isPure = d.isPure;
  cand->isConstMethod = d.isConstMethod;
  cand->isVolatileMethod = d.isVolatileMethod;
  cand->refQual = d.refQual;
  cand->isConstexpr = sp.isConstexpr;
  cand->isExplicit = sp.isExplicit;
  cand->isExternC = !owner && (externCDepth > 0 || (cand->scope == globalNs && std::string_view(S(d.name)) == "main"));
  cand->isVariadic = variadic(ft);
  for (Sym s : d.emptyPacks)
    cand->emptyPacks.push(s);
  CxxTmplArg ret;
  part(ret, ft->elem);
  cand->retRef = ret.isRef;
  cand->retRvalRef = ret.isRvalRef;
  cand->retConst = d.cnst || ret.cnst;
  cand->retTy = ret.ty;
  if (sp.isAuto && !d.hasTrailingRet)
    cand->autoRet = true;
  cand->reqTok = d.reqTok;
  cand->nothrow = d.noexc ? 2 : 0;
  cand->noexcTok = d.noexc ? 0 : d.noexcTok;
  cand->loc = d.loc;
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
    cand->params.push(cp);
  }
  // declared by the name of a function type
  for (u32 i = 0; !d.params.n && i < ft->params.n && ft->params[i] != tdots; i++) {
    CxxTmplArg a;
    part(a, ft->params[i]);
    CxxParam cp;
    cp.ty = a.ty;
    cp.isRef = a.isRef;
    cp.isRvalRef = a.isRvalRef;
    cp.isConst = a.cnst;
    cp.loc = d.loc;
    cand->params.push(cp);
  }
  // in the namespaces around an inline one too
  auto expose = [&](CxxFunc* f) {
    for (CxxScope* psc = f->scope; psc && psc->isInline && psc->parent; psc = psc->parent) {
      Ent* existing = psc->parent->findEnt(d.name);
      if (existing && existing->k != Ent::Overload && existing->k != Ent::Func_)
        continue;
      Ent* pov = cxxEnsureOverloadEnt(psc->parent, d.name, d.loc);
      bool dup = false;
      for (CxxFunc* ex : *pov->overloads)
        if (ex == f)
          dup = true;
      if (!dup)
        pov->overloads->push(f);
    }
  };
  // [dcl.fct.default]/4, with those of earlier declarations
  auto defaults = [&](const CxxFunc* f) {
    for (u32 i = 1; i < f->params.n; i++)
      if (f->params[i - 1].defStart && !f->params[i].defStart && !f->params[i].packName)
        cError(d.loc, "missing default argument on parameter %u of '%s'", i + 1, S(d.name));
  };
  // Check existing overload with identical signature
  Vec<CxxFunc*>* list = nullptr;
  bool hidden = false;
  if (owner) {
    if (member == MK_CTOR)
      list = &owner->ctors;
    else if (member == MK_DTOR) {
      if (owner->dtorFn) {
        if ((sp.inl || sp.isConstexpr) && owner->dtorFn->fn && owner->dtorFn->fn->pub)
          owner->dtorFn->fn->weak = true;
        return owner->dtorFn;
      }
    } else {
      Ent* ov = cxxEnsureOverloadEnt(owner->scope, d.name, d.loc);
      list = ov->overloads;
    }
  } else {
    CxxScope* ns = cand->scope;
    auto among = [&](const Vec<CxxFunc*>* fs) {
      u32 i = 0;
      while (fs && i < fs->n && !cxxSameSig((*fs)[i], cand))
        i++;
      return fs && i < fs->n ? (i32)i : -1;
    };
    Ent* e = ns->findEnt(d.name);
    if (!friend_ || (e && (e->k == Ent::Overload || e->k == Ent::Func_)))
      list = cxxEnsureOverloadEnt(ns, d.name, d.loc)->overloads;
    if (friend_ && among(list) < 0) {
      list = cxxEnsureOverloadEnt(cxxFriends(ns), d.name, d.loc)->overloads;
      hidden = true;
    } else if (Ent* f = !friend_ && ns->friends ? ns->friends->findEnt(d.name) : nullptr) {
      if (i32 i = among(f->overloads); i >= 0) {
        expose((*f->overloads)[(u32)i]);
        list->push((*f->overloads)[(u32)i]);
        f->overloads->erase((u32)i);
      }
    }
  }
  if (list) {
    for (u32 at = 0; at < list->n; at++) {
      CxxFunc* ex = (*list)[at];
      if (cxxSameSig(ex, cand)) {
        // [namespace.udecl]/14: hides a base class's that a using-declaration names
        if (owner && ex->owner != owner) {
          if (member != MK_CTOR)
            list->erase(at--);
          continue;
        }
        // Merge default arguments & parameter names
        for (u32 i = 0; i < ex->params.n; i++) {
          if (!ex->params[i].defStart && cand->params[i].defStart) {
            ex->params[i].defStart = cand->params[i].defStart;
            ex->params[i].defEnd = cand->params[i].defEnd;
          }
          if (!ex->params[i].isRef)
            ex->params[i].isConst = cand->params[i].isConst;
        }
        cxxTakeNames(ex, cand->params, cand->emptyPacks);
        defaults(ex);
        if (owner)
          cxxSpecial(ex);
        if (ex->fn)
          fnAttrs(ex->fn, sp, d);
        ex->pos = std::min(ex->pos, cand->pos);
        ex->weakAttr |= sp.weak;
        ex->hooks |= (sp.ctor ? 1 : 0) | (sp.dtor ? 2 : 0);
        if ((sp.inl || sp.isConstexpr || sp.weak) && ex->fn && ex->fn->pub)
          ex->fn->weak = true;
        return ex;
      }
    }
  }
  defaults(cand);
  cand->mangled = mangleFunc(cand);
  if (cand->reqTok && list) {
    for (CxxFunc* ex : *list)
      if (ex->mangled == cand->mangled) {
        cand->mangled = strtab.internf("%s.r%u", S(cand->mangled), cand->reqTok);
        break;
      }
  }
  bool isStat = sp.store == K_static || isInAnonNs(cand->scope);
  if (owner && member == MK_STATIC)
    isStat = isInAnonNs(owner->scope);
  for (const CxxParam& cp : cand->params)
    isStat |= !cand->isExternC && cxxInternal(cp.ty);
  // Build AST function type (prepend 'this' pointer for non-static methods/ctors/dtors)
  Vec<Type*> astParams;
  if (owner && member != MK_STATIC)
    astParams.push(types.ptr(owner->ty));
  for (const CxxParam& cp : cand->params)
    astParams.push(cxxByHiddenPtr(cp) ? types.ptr(cp.ty->plain()) : cp.ty->plain());
  if (cand->isVariadic)
    astParams.push(tdots);
  Type* astRet = cand->retRef ? types.ptr(cand->retTy->plain()) : cand->retTy->plain();
  Type* astFt = types.fn(astRet, astParams);
  Extern* x = isStat ? nullptr : ext(cand->mangled);
  Func* f = x ? x->fn : internalFns.find(cand->mangled);
  if (f) {
    // with this file's types
    if (!f->checked) {
      f->ty = astFt;
      f->ret = astRet;
    }
  } else {
    f = A.make<Func>();
    f->name = cand->mangled;
    f->loc = d.loc;
    f->pub = !isStat;
    f->weak = !isStat && (sp.inl || sp.isConstexpr || (owner && cxxOfTmpl(owner->scope)));
    f->ty = astFt;
    f->ret = astRet;
    f->inlineHint = sp.inl || sp.alwaysInline;
    f->softInline = !sp.alwaysInline;
    f->noinline = std::string_view(S(cand->mangled)) == "__jit_debug_register_code";
    if (x)
      x->fn = f;
    else
      internalFns.set(cand->mangled, f);
  }
  fnAttrs(f, sp, d);
  f->weak |= sp.weak && !isStat;
  cand->weakAttr = sp.weak;
  cand->hooks = (sp.ctor ? 1 : 0) | (sp.dtor ? 2 : 0);
  cand->fn = f;
  if (list)
    list->push(cand);
  if (!owner && !hidden)
    expose(cand);
  if (owner) {
    if (member == MK_DTOR) {
      if (!cand->reqTok || cxxEvalRequiresClause(cand->reqTok, owner->scope, nullptr, nullptr, cand->loc)) {
        owner->dtorFn = cand;
        owner->dtorPos = owner->methods.n;
        owner->dtor = cand->isDeleted ? nullptr : cand->fn;
      }
    } else if (member != MK_CTOR) {
      owner->methods.push(cand);
    } else {
      owner->hasUserCtor = true;
    }
    cxxSpecial(cand);
  }
  return cand;
}

// [dcl.init]/16.7: a scalar's direct initialization, by explicit conversion functions too
Expr* CParser::cxxDirect(Expr* e, Type* t) {
  Expr* c = e->ty->plain()->kind == Type::Struct && t->plain()->kind != Type::Struct ? cxxTryConvOp(e, t, true, e->loc) : nullptr;
  return convert(c ? c : e, t, "initializer");
}

// ref: [dcl.init.ref]/5.1.2, only a function whose lvalue the reference binds to
Expr* CParser::cxxTryConvOp(Expr* e, Type* to, bool allowExplicit, const Loc& l, const CxxParam* ref) {
  to = to->unqual();
  CStruct* from = (CStruct*)e->ty->plain()->sd;
  needComplete(from->ty, l);
  CxxParam p;
  p.ty = to;
  Conv second;
  CxxFunc* best = cxxConvFn(e, isLval(e), e->cConst, ref ? *ref : p, allowExplicit, second);
  if (!best || (ref && !(best->retRef && !best->retRvalRef && (best->retTy->unqual() == to || cxxDerives(best->retTy, to)))))
    return nullptr;
  Vec<Stmt*> pre;
  Expr* thisPtr = isLval(e) ? addrOf(e, types.ptr(from->ty)) : cxxBindRef(e, from->ty, true, pre, l);
  Vec<Expr*> none;
  Expr* res = cxxCallFunc(best, thisPtr, none, l);
  if (ref)
    return pre.n ? seq(pre, res) : res;
  if (res->k == EK::Int && !from->fields.n)
    return cast(res, to);
  if (res->ty->unqual() != to)
    res = cast(rv(res), to);
  return pre.n ? seq(pre, res) : res;
}

// what other compilers' objects expect of the one that defines the member cf, if it is not
// inline: a constructor or destructor for a base class part too, and the class's vtable
void CParser::cxxDefinedHere(CxxFunc* cf) {
  CStruct* d = cf->owner;
  if (!d || !cf->fn->pub || cf->fn->weak)
    return;
  if ((cf->member == MK_CTOR || cf->member == MK_DTOR) && !d->vbases.n)
    cf->fn->alias = mangleFunc(cf, '2');
  if (cf->partFn)
    cf->partFn->weak = false;
  if (!cf->isVirtual || !d->cxxVtable)
    return;
  if (cf == d->keyFn)
    cxxEmitVtable(d);
  if (cf->member == MK_DTOR)
    cxxDeletingDtor(cf)->weak = false;
  cxxEmitThunks(cf);
}

// whether m, a member of s or an anonymous part of it, has an initializer in inits
static bool isNamed(const Member_& m, const Vec<CParser::CxxMemInit>& inits) {
  if (m.name) {
    for (const CParser::CxxMemInit& mi : inits)
      if (!mi.cls && mi.name == m.name)
        return true;
    return false;
  }
  if (m.ty->plain()->kind == Type::Struct)
    for (const Member_& x : ((CStruct*)m.ty->plain()->sd)->members)
      if (isNamed(x, inits))
        return true;
  return false;
}

// whether the member m of the union u is the one that inits, else a default initializer, make active
bool CParser::cxxInitializes(const CStruct* u, const Member_& m, const Vec<CxxMemInit>& inits) {
  if (isNamed(m, inits))
    return true;
  for (const Member_& x : u->members)
    if (isNamed(x, inits))
      return false;
  return true;
}

// the member mb of obj, or those of an anonymous one, by inits, default initializers and constructors
void CParser::cxxInitMember(const Member_& mb, Expr* obj, bool inUnion, const Vec<CxxMemInit>& inits, Vec<Stmt*>& out, const Loc& l) {
  Type* t = mb.ty->plain();
  if (!mb.name) {
    if (mb.isBit || t->kind != Type::Struct)
      return;
    const CStruct* anon = (CStruct*)t->sd;
    Expr* part = field(obj, mb.ty, mb.off, l);
    for (const Member_& x : anon->members)
      if (!anon->isUnion || cxxInitializes(anon, x, inits))
        cxxInitMember(x, part, inUnion || anon->isUnion, inits, out, l);
    return;
  }
  const CxxMemInit* found = nullptr;
  for (const CxxMemInit& mi : inits)
    if (!mi.cls && mi.name == mb.name) {
      found = &mi;
      break;
    }
  Expr* fld = memberField(obj, mb, l);
  if (found) {
    if (mb.isRef) {
      if (found->args.n != 1)
        cError(found->loc, "reference member '%s' requires one initializer", S(mb.name));
      Expr* rptr = cxxBindRef(found->args[0], mb.ty, mb.isConst, out, found->loc, mb.isRvalRef);
      out.push(store(fld, rptr));
    } else if (mb.ty->plain()->kind == Type::Struct) {
      if (!found->args.n)
        cxxValueInit((CStruct*)mb.ty->plain()->sd, addrOf(fld, types.ptr(mb.ty->plain())), found->loc, out);
      cxxConstruct((CStruct*)mb.ty->plain()->sd, addrOf(fld, types.ptr(mb.ty->plain())), const_cast<Vec<Expr*>&>(found->args), found->loc, out, mb.overlaps, found->braced);
    } else if (mb.ty->plain()->kind == Type::Array) {
      Expr* lit = mk(EK::ArrayLit, t->unqual(), found->loc);
      if (found->tok) {
        TokPos sv = savePos();
        at = found->tok;
        Type* aty = mb.ty;
        lit = initializer(aty, found->loc, &out);
        restorePos(sv);
      } else {
        Vec<Expr*> es;
        for (Expr* a : found->args)
          es.push(t->elem->plain()->kind == Type::Struct ? a : convert(a, t->elem, "member initializer"));
        lit->args = A.slice(es);
      }
      cxxInitAs(fld, lit, found->loc, out);
    } else {
      Expr* iv = found->args.n ? cxxDirect(found->args[0], mb.ty) : zero(mb.ty, found->loc);
      out.push(store(fld, iv));
    }
  } else if (mb.defInitTok) {
    cxxEmitMemberDefInit(mb, fld, out, l);
  } else if (!inUnion && !mb.isRef && (t->kind == Type::Struct || t->kind == Type::Array)) {
    cxxConstructMember(t, fld, out, l);
  }
}

void CParser::cxxDefineFunc(CxxFunc* cf, bool hasInitList) {
  // of glibc's headers: declared, so that only its use is an error
  bool f128 = noFloat128(cf->retTy->plain());
  for (const CxxParam& p : cf->params)
    f128 |= noFloat128(p.ty->plain());
  if (f128 && cf->fn->weak && !cf->owner)
    return cxxSkipDeclOrBody();
  Func* f = cxxPartFn(cf);
  if (f->pub)
    noVecAbi(f->ty, cf->loc);
  Extern* x = f->pub ? ext(f->name) : nullptr;
  if (cf->defined || f->checked || (x && x->defined))
    cError(cf->loc, "redefinition of '%s'", S(cf->name));
  if (cf->weakAttr) {
    if (!object || T.pe || T.macho)
      cError(cf->loc, "weak definitions require ELF object output");
    f->replaceable = object;
  }
  cf->defined = true;
  if (x)
    x->defined = true;
  Type* ft = f->ty;
  if (cf->isVariadic) {
    if (!vaD)
      cError(cf->loc, "definitions of functions with '...' are not supported yet");
    f->variadic = true;
    f->ty = ft = fixedPart(ft);
  }
  f->checked = true;
  if (m.emitEhFrame)
    f->nothrow = cf->fn->nothrow = cxxNothrow(cf);
  addFunc(f);
  addHooks(f, cf->hooks, cf->loc);
  cxxDefinedHere(cf);
  SavedFnState sv(*this, false, true);
  SaveVal<CStruct*> conv(inConvCtorFor, nullptr);

  fn = f;
  curCxxFn = cf;
  curClass = cf->bodyClass();
  thisVar = nullptr;
  thisConst = cf->isConstMethod;
  if (cf->scope) {
    CxxScope* ns = cf->scope;
    while (ns && ns->isClass)
      ns = ns->parent;
    if (ns)
      curNs = ns;
  }

  if (f->ret->kind == Type::Struct)  // [dcl.fct.def.general]/2
    needComplete(f->ret->plain(), cf->loc);
  u32 mark = enter();
  fnBaseDepth = depth;
  Vec<Param> ps;
  if (cf->owner && cf->member != MK_STATIC) {
    Type* thisTy = types.ptr(full(cf->isVolatileMethod ? types.volat(cf->owner->ty) : cf->owner->ty, cf->isConstMethod));
    Var* tv = newVar(strtab.intern("this"), thisTy, cf->loc);
    tv->param = true;
    tv->mut = false;
    thisVar = tv;
    Param q;
    q.name = tv->name;
    q.loc = cf->loc;
    q.var = tv;
    ps.push(q);
  }
  Vec<Stmt*> prologue;
  if (f != cf->fn)
    cxxVttParam(cf, ps, prologue);
  bool refreshFnTy = false;
  for (const CxxParam& cp : cf->params) {
    bool byPtr = cxxByHiddenPtr(cp);
    if (byPtr && !cp.isRef)
      refreshFnTy = true;
    Type* pty = byPtr ? types.ptr(cp.ty) : cp.ty->unqual();
    needComplete(pty, cp.loc);
    checkFloat128(pty, cp.loc);
    Var* v = newVar(cp.name, pty, cp.loc);
    v->param = true;
    v->mut = byPtr ? false : !cp.isConst;
    Param q;
    q.name = cp.name;
    q.loc = cp.loc;
    q.var = v;
    ps.push(q);
    if (cp.name) {
      Ent* e = bind(cp.name, Ent::Var_, cp.ty, cp.loc);
      e->var = v;
      e->isRef = byPtr;
      e->isRvalRef = cp.isRvalRef;
      e->cnst = cp.isConst;
      if (cp.packName)
        cxxBindPack(cp.packName, e, cp.loc);
    }
  }
  for (Sym ep : cf->emptyPacks)
    cxxBindPack(ep, nullptr, cf->loc);
  f->params = A.slice(ps);
  if (refreshFnTy && f->ty) {
    Vec<Type*> fpt;
    for (const Param& q : ps)
      fpt.push(q.var->ty);
    if (cf->isVariadic)
      fpt.push(tdots);
    f->ty = types.fn(f->ret, fpt);
  }
  if (f != cf->fn)
    cxxWholeFn(cf);

  // the body, and the handlers around it, the bases and the members
  Stmt* fnTry = nullptr;
  auto readBody = [&]() {
    if (!((cf->member == MK_CTOR || cf->member == MK_DTOR) && k() == T_LBRACE && key(1) == K_try && toks[at + 1].noexp))
      return block(false);
    at += 2;
    cxxEnableEh();
    u32 outerTry = tryDepth;
    tryDepth = depth + 1;
    Stmt* b = block();
    tryDepth = outerTry;
    fnTry = cxxHandlers(b->loc, b, true);
    expect(T_RBRACE);
    return b;
  };
  auto setBody = [&](Stmt* b) {
    f->body = b;
    if (!fnTry)
      return;
    f->body = mkS(SK::Block, b->loc);
    f->body->end = b->end;
    Vec<Stmt*> one;
    one.push(fnTry);
    f->body->body = A.slice(one);
  };

  if (cf->member == MK_CTOR && cf->owner) {
    // Parse optional member initializer list: : Base(args), m1(v1), ...
    Vec<CxxMemInit> minits;
    if (hasInitList && accept(T_COLON)) {
      auto one = [&] {
        CxxMemInit mi;
        mi.loc = loc();
        cxxMemInitName(cf->owner, mi);
        u64 off = 0;
        const Member_* mb = mi.cls ? nullptr : cxxFindField(cf->owner, mi.name, off);
        mi.braced = k() == T_LBRACE;
        if (mi.braced && mb && !mb->isRef && mb->ty->plain()->kind == Type::Array) {
          mi.tok = at;
          mi.braced = false;
          skipBraces();
        } else {
          if (!accept(T_LBRACE))
            expect(T_LPAREN);
          cxxParseArgList(mi.args, nullptr, nullptr, mi.braced ? T_RBRACE : T_RPAREN);
          expect(mi.braced ? T_RBRACE : T_RPAREN);
        }
        minits.push(std::move(mi));
      };
      do {
        const u32 open = std::min(cxxFindTop(T_LPAREN, at, toks.n), cxxFindTop(T_LBRACE, at, toks.n));
        if (!cxxExpansion(open < toks.n && toks[skipGroup(open)].k == T_ELLIPSIS ? skipGroup(open) + 1 : at, one))
          one();
      } while (accept(T_COMMA));
    }
    // Check for C++11 delegating constructor: : ClassName(args)
    bool isDelegating = minits.n == 1 && minits[0].cls == cf->owner;
    Var* ctorOk = nullptr;
    bool emptyCtorBody = k() == T_LBRACE && k(1) == T_RBRACE;
    u32 lastMayThrow = 0;
    {
      u32 idx = 0;
      for (const CStruct::BaseSub& bs : cf->owner->cxxBases) {
        if (bs.isVirtual)
          continue;
        idx++;
        if (cxxHasInit(bs.base))
          lastMayThrow = idx;
      }
      if (!cf->owner->isUnion)
        for (const Member_& mb : cf->owner->members) {
          if (!mb.name || isSynthMember(mb.name))
            continue;
          idx++;
          Type* mt = mb.ty->plain();
          if (mt->kind == Type::Struct || mt->kind == Type::Array)
            lastMayThrow = idx;
          else
            for (const CxxMemInit& mi : minits)
              if (!mi.cls && mi.name == mb.name) {
                for (Expr* a : mi.args)
                  if (a && a->k != EK::Int && a->k != EK::Bool && a->k != EK::Float && a->k != EK::Null &&
                      a->k != EK::Name && a->k != EK::Str)
                    lastMayThrow = idx;
                break;
              }
        }
      if (!emptyCtorBody)
        lastMayThrow = idx + 1;
    }
    if (m.emitEhFrame) {
      bool anyDtor = isDelegating && cf->owner->dtorFn && !emptyCtorBody;
      u32 idx = 0;
      if (wholeVar && !isDelegating)
        for (const CStruct::VBase& v : cf->owner->vbases)
          anyDtor |= v.base->dtorFn != nullptr;
      for (const CStruct::BaseSub& bs : cf->owner->cxxBases) {
        if (bs.isVirtual)
          continue;
        idx++;
        if (!isDelegating && bs.base->dtorFn && idx < lastMayThrow)
          anyDtor = true;
      }
      if (!anyDtor && !isDelegating && !cf->owner->isUnion)
        for (const Member_& mb : cf->owner->members) {
          if (!mb.name || isSynthMember(mb.name))
            continue;
          idx++;
          if (!mb.isRef && cxxNeedsMemberDtor(mb.ty->plain()) && idx < lastMayThrow) {
            anyDtor = true;
            break;
          }
        }
      if (anyDtor) {
        ctorOk = newVar(strtab.internf("__ctor_ok_%u", statics++), types.tbool, cf->loc);
        prologue.push(let(ctorOk, num(0, types.tbool, cf->loc), cf->loc));
      }
    }
    u32 subobjIdx = 0;
    auto pushCtorEhDefer = [&](Stmt* dtorStmt) {
      if (!ctorOk || subobjIdx >= lastMayThrow)
        return;
      Stmt* cond = mkS(SK::If, cf->loc);
      cond->e = unary(T_BANG, nameOf(ctorOk, cf->loc), cf->loc);
      cond->then_ = dtorStmt;
      Stmt* def = mkS(SK::Defer, cf->loc);
      def->then_ = cond;
      prologue.push(def);
    };
    auto delegateVtt = [&]() {
      Expr* v = nameOf(vttVar, cf->loc);
      return wholeVar ? select(nameOf(wholeVar, cf->loc), mk(EK::Null, vttVar->ty, cf->loc), v, cf->loc) : v;
    };
    if (isDelegating) {
      // (a class with virtual bases: the target constructs them too if this one does)
      cxxConstruct(cf->owner, nameOf(thisVar, cf->loc), minits[0].args, minits[0].loc, prologue, vttVar != nullptr,
                   minits[0].braced, vttVar ? delegateVtt() : nullptr);
      // the object is complete: an exception of the body destroys it
      if (cf->owner->dtorFn) {
        Stmt* undo = cxxDestruct(cf->owner, nameOf(thisVar, cf->loc), cf->loc, false, vttVar ? nameOf(vttVar, cf->loc) : nullptr);
        if (wholeVar) {
          Vec<Stmt*> ds;
          ds.push(cxxDestruct(cf->owner, nameOf(thisVar, cf->loc), cf->loc, false));
          Stmt* s = ifWhole(ds, cf->loc);
          s->else_ = undo;
          undo = s;
        }
        pushCtorEhDefer(undo);
      }
    } else {
      // 1. Construct base class subobjects
      auto construct = [&](CStruct* base, Expr* ptr, Expr* vtt, Vec<Stmt*>& to) {
        Vec<Expr*> none;
        const CxxMemInit* found = nullptr;
        for (const CxxMemInit& mi : minits)
          if (mi.cls == base)
            found = &mi;
        if (found && !found->args.n)
          cxxValueInit(base, ptr, cf->loc, to);
        if (found || cxxHasInit(base))
          cxxConstruct(base, ptr, found ? const_cast<Vec<Expr*>&>(found->args) : none, cf->loc, to, true, found && found->braced, vtt);
      };
      if (wholeVar)
        for (CStruct* v : cxxVbaseOrder(cf->owner)) {
          Vec<Stmt*> vs, ds;
          auto ptr = [&]() { return cxxPtrAdjust(nameOf(thisVar, cf->loc), types.ptr(v->ty), (i64)cxxVbaseOff(cf->owner, v), cf->loc); };
          construct(v, ptr(), cxxSubVtt(cf->owner, v, true, cf->loc), vs);
          if (vs.n)
            prologue.push(ifWhole(vs, cf->loc));
          if (v->dtorFn && ctorOk) {
            ds.push(cxxDestruct(v, ptr(), cf->loc, false, cxxSubVtt(cf->owner, v, true, cf->loc)));
            pushCtorEhDefer(ifWhole(ds, cf->loc));
          }
        }
      for (const CStruct::BaseSub& bs : cf->owner->cxxBases) {
        if (bs.isVirtual)
          continue;
        construct(bs.base, cxxPartPtr(cf->owner, bs, thisVar, cf->loc), cxxSubVtt(cf->owner, bs.base, false, cf->loc), prologue);
        subobjIdx++;
        if (bs.base->dtorFn)
          pushCtorEhDefer(cxxDestruct(bs.base, cxxPartPtr(cf->owner, bs, thisVar, cf->loc), cf->loc, false,
                                      cxxSubVtt(cf->owner, bs.base, false, cf->loc)));
      }
      // 2. Initialize vtable pointers
      cxxInitVptrs(cf->owner, thisVar, prologue, cf->loc);
      // 3. Initialize members in declaration order
      for (const Member_& mb : cf->owner->members) {
        if ((mb.name && isSynthMember(mb.name)) || (cf->owner->isUnion && !cxxInitializes(cf->owner, mb, minits)))
          continue;
        cxxInitMember(mb, nameOf(thisVar, cf->loc), cf->owner->isUnion, minits, prologue, cf->loc);
        if (!mb.name)
          continue;
        subobjIdx++;
        if (ctorOk && !cf->owner->isUnion && !mb.isRef && cxxNeedsMemberDtor(mb.ty->plain())) {
          Vec<Stmt*> ds;
          cxxDestructMember(mb.ty->plain(), field(nameOf(thisVar, cf->loc), mb.ty, mb.off, cf->loc), ds, cf->loc);
          Stmt* db = mkS(SK::Block, cf->loc);
          db->body = A.slice(ds);
          pushCtorEhDefer(db);
        }
      }
    }
    if (ctorOk) {
      // Mark construction complete before normal returns or fallthrough
      Stmt* body = readBody();
      leave(mark);
      auto markReturns = [&](auto& self, Stmt* s) -> void {
        if (!s)
          return;
        if (s->k == SK::Block) {
          Vec<Stmt*> nb;
          bool changed = false;
          for (Stmt* x : s->body) {
            if (x->k == SK::Return) {
              nb.push(store(nameOf(ctorOk, x->loc), num(1, types.tbool, x->loc)));
              changed = true;
            } else {
              self(self, x);
            }
            nb.push(x);
          }
          if (changed)
            s->body = A.slice(nb);
          return;
        }
        auto wrapRet = [&](Stmt*& ch) {
          if (ch && ch->k == SK::Return) {
            Vec<Stmt*> nb;
            nb.push(store(nameOf(ctorOk, ch->loc), num(1, types.tbool, ch->loc)));
            nb.push(ch);
            Stmt* blk = mkS(SK::Block, ch->loc);
            blk->body = A.slice(nb);
            ch = blk;
          } else {
            self(self, ch);
          }
        };
        wrapRet(s->then_);
        wrapRet(s->else_);
        if (s->k == SK::Switch)
          for (Case& c : s->cases)
            wrapRet(c.body);
        else if (s->k == SK::Try)
          for (CatchClause& c : s->catches)
            wrapRet(c.body);
      };
      markReturns(markReturns, body);
      Vec<Stmt*> ss;
      for (Stmt* h : hoisted)
        ss.push(h);
      for (Stmt* p : prologue)
        ss.push(p);
      for (Stmt* s : body->body)
        ss.push(s);
      ss.push(store(nameOf(ctorOk, body->end), num(1, types.tbool, body->end)));
      body->body = A.slice(ss);
      setBody(body);
      for (LabelRef& r : labels)
        if (!r.defined)
          cError(r.loc, "the label '%s' is not defined", S(r.name));
      if (jumps)
        for (Var* v : f->vars)
          v->mem = true;
      return;
    }
  } else if (cf->member == MK_DTOR && cf->owner) {
    // C++ [class.cdtor]/4: reset vptrs to this class before running dtor body
    cxxInitVptrs(cf->owner, thisVar, prologue, cf->loc);
    // Defer base dtors first, then member dtors in declaration order (LIFO runs members reverse, then bases reverse)
    for (const CStruct::BaseSub& bs : cf->owner->cxxBases)
      if (bs.base->dtorFn && !bs.isVirtual) {
        Stmt* def = mkS(SK::Defer, cf->loc);
        def->then_ = cxxDestruct(bs.base, cxxPartPtr(cf->owner, bs, thisVar, cf->loc), cf->loc, false, cxxSubVtt(cf->owner, bs.base, false, cf->loc));
        prologue.push(def);
      }
    if (!cf->owner->isUnion)
      for (const Member_& mb : cf->owner->members) {
        if (isSynthMember(mb.name) || mb.isRef)
          continue;
        if (cxxNeedsMemberDtor(mb.ty->plain())) {
          Expr* fld = field(nameOf(thisVar, cf->loc), mb.ty, mb.off, cf->loc);
          Stmt* def = mkS(SK::Defer, cf->loc);
          Vec<Stmt*> ds;
          cxxDestructMember(mb.ty->plain(), fld, ds, cf->loc);
          Stmt* db = mkS(SK::Block, cf->loc);
          db->body = A.slice(ds);
          def->then_ = db;
          prologue.push(def);
        }
      }
  }

  Stmt* body = readBody();
  leave(mark);
  Vec<Stmt*> ss;
  for (Stmt* h : hoisted)
    ss.push(h);
  for (Stmt* p : prologue)
    ss.push(p);
  for (Stmt* s : body->body)
    ss.push(s);
  if (f->ret->kind != Type::Void) {
    Stmt* r = mkS(SK::Return, body->end);
    r->e = std::string_view(S(f->name)) == "main" ? num(0, f->ret, body->end) : zero(f->ret, body->end);
    ss.push(r);
  }
  body->body = A.slice(ss);
  setBody(body);
  for (LabelRef& r : labels)
    if (!r.defined)
      cError(r.loc, "the label '%s' is not defined", S(r.name));
  if (jumps)
    for (Var* v : f->vars)
      v->mem = true;
}

CParser::MemberInitScope::MemberInitScope(CParser& p_, CStruct* c, const Member_& x)
    : p(p_), pos(p_.savePos()), cls(p_.curClass), ns(p_.curNs), mark(p_.cxxEnter(c ? c->scope : nullptr)) {
  p.fnBaseDepth = p.depth;
  p.curClass = c;
  CxxScope* sc = c ? c->scope : nullptr;
  while (sc && sc->isClass)
    sc = sc->parent;
  if (sc)
    p.curNs = sc;
  p.at = x.defInitTok;
  p.pendingGt = p.inTmplArg = false;
}
void CParser::cxxEmitMemberDefInit(const Member_& mb, Expr* fld, Vec<Stmt*>& out, const Loc& l) {
  MemberInitScope scope(*this, curClass, mb);
  if (accept(T_ASSIGN)) {
    if (mb.isRef) {
      out.push(store(fld, cxxBindRef(assignment(), mb.ty, mb.isConst, out, l, mb.isRvalRef)));
    } else if (k() == T_LBRACE) {
      if (mb.ty->plain()->kind == Type::Struct && ((CStruct*)mb.ty->plain()->sd)->hasUserCtor) {
        at++;
        Vec<Expr*> args;
        cxxParseArgList(args, nullptr, nullptr, T_RBRACE);
        expect(T_RBRACE);
        cxxConstruct((CStruct*)mb.ty->plain()->sd, addrOf(fld, types.ptr(mb.ty->plain())), args, l, out, mb.overlaps, true);
      } else {
        Type* mty = mb.ty;
        Expr* lit = initializer(mty, l, &out);
        cxxInitAs(fld, lit, l, out);
      }
    } else if (mb.ty->plain()->kind == Type::Struct) {
      CStruct* ms = (CStruct*)mb.ty->plain()->sd;
      Expr* iv = assignment();
      if (iv->ty->plain() == ms->ty && !ms->copyCtor && !ms->moveCtor) {
        out.push(store(mb.overlaps ? partOf(fld) : fld, rv(iv)));
      } else {
        Vec<Expr*> args;
        args.push(iv);
        cxxConstruct(ms, addrOf(fld, types.ptr(ms->ty)), args, l, out, mb.overlaps);
      }
    } else {
      out.push(store(fld, convert(assignment(), mb.ty, "member initializer")));
    }
  } else if (k() == T_LBRACE) {
    if (mb.ty->plain()->kind == Type::Struct && ((CStruct*)mb.ty->plain()->sd)->hasUserCtor) {
      at++;
      Vec<Expr*> args;
      cxxParseArgList(args, nullptr, nullptr, T_RBRACE);
      expect(T_RBRACE);
      cxxConstruct((CStruct*)mb.ty->plain()->sd, addrOf(fld, types.ptr(mb.ty->plain())), args, l, out, false, true);
    } else {
      Type* mty = mb.ty;
      Expr* lit = initializer(mty, l, &out);
      cxxInitAs(fld, lit, l, out);
    }
  }
}

// the default constructor, or the one that passes its parameters to that of the
// class byBase, 'by' [class.inhctor.init]
void CParser::cxxEmitSynthCtorBody(CStruct* d, CxxFunc* cf, CxxFunc* by, CStruct* byBase) {
  Func* f = cxxPartFn(cf);
  f->checked = true;
  cf->defined = true;
  if (f->pub) {
    Extern* x = ext(f->name);
    x->fn = f;
    x->defined = true;
  }
  addFunc(f);
  Func* savedFn = fn;
  CStruct* savedCls = curClass;
  Var* savedThis = thisVar;
  fn = f;
  curClass = d;
  Var* tv = newVar(strtab.intern("this"), types.ptr(d->ty), d->loc);
  tv->param = true;
  tv->mut = false;
  thisVar = tv;
  Vec<Param> fps;
  Param q;
  q.name = tv->name;
  q.loc = d->loc;
  q.var = tv;
  fps.push(q);
  Vec<Stmt*> ss, parts;
  VttScope vs(*this);
  if (f != cf->fn)
    cxxVttParam(cf, fps, ss);
  Vec<Expr*> given;
  if (by)
    for (const CxxParam& p : by->params) {
      bool ptr = cxxByHiddenPtr(p);
      Var* v = newVar(strtab.internf("__arg_%u", statics++), ptr ? types.ptr(p.ty->unqual()) : p.ty->unqual(), d->loc);
      v->param = true;
      q.name = v->name;
      q.var = v;
      fps.push(q);
      Expr* e = nameOf(v, d->loc);
      if (ptr)
        e = deref(e, d->loc);
      e->cXval = !p.isRef || p.isRvalRef;
      e->cConst = p.isConst;
      given.push(e);
    }
  f->params = A.slice(fps);
  if (f != cf->fn)
    cxxWholeFn(cf);
  Vec<CStruct*> virt;
  if (wholeVar)
    virt = cxxVbaseOrder(d);
  // what the exception of a later base or member destroys
  Var* built = nullptr;
  if (m.emitEhFrame && !d->isUnion) {
    u32 throws = 0;
    for (CStruct* v : virt) {
      Vec<Stmt*> ds;
      if (v->dtorFn)
        ds.push(cxxDestruct(v, cxxPtrAdjust(nameOf(tv, d->loc), types.ptr(v->ty), (i64)cxxVbaseOff(d, v), d->loc), d->loc, false, cxxSubVtt(d, v, true, d->loc)));
      parts.push(ds.n ? ifWhole(ds, d->loc) : nullptr);
      throws = parts.n - 1;
    }
    for (const CStruct::BaseSub& bs : d->cxxBases) {
      if (bs.isVirtual)
        continue;
      parts.push(bs.base->dtorFn ? cxxDestruct(bs.base, cxxPartPtr(d, bs, tv, d->loc), d->loc, false, cxxSubVtt(d, bs.base, false, d->loc)) : nullptr);
      throws = parts.n - 1;
    }
    for (const Member_& mb : d->members) {
      Vec<Stmt*> ds;
      if (mb.name && !isSynthMember(mb.name) && !mb.isRef)
        cxxDestructMember(mb.ty->plain(), field(nameOf(tv, d->loc), mb.ty, mb.off, d->loc), ds, d->loc);
      Stmt* b = mkS(SK::Block, d->loc);
      b->body = A.slice(ds);
      parts.push(ds.n ? b : nullptr);
      if (mb.defInitTok || (!mb.isRef && cxxNeedsMemberCtor(mb.ty->plain())))
        throws = parts.n - 1;
    }
    parts.resize(throws);
    built = cxxUndoParts(parts, SK::If, d->loc, ss);
  }
  u64 done = 0;
  auto next = [&]() {
    if (done++ < parts.n && built)
      ss.push(store(nameOf(built, d->loc), num(done, tuintptr(), d->loc)));
  };
  auto construct = [&](CStruct* b, Expr* ptr, Expr* vtt, Vec<Stmt*>& to) {
    Vec<Expr*> none;
    if (b == byBase) {
      // a class parameter is passed on, not copied
      cxxDefineUsed(by);
      CxxFunc pass;
      pass.fn = by->fn;
      pass.partFn = cxxPartFn(by);
      pass.name = by->name;
      pass.owner = by->owner;
      pass.member = MK_CTOR;
      pass.retTy = types.tvoid;
      pass.defined = true;
      for (const CxxParam& p : by->params) {
        pass.params.push(p);
        if (!p.isRef && cxxByHiddenPtr(p))
          pass.params.back().isRef = pass.params.back().isRvalRef = true;
      }
      to.push(exprStmt(cxxCallFunc(&pass, ptr, given, d->loc, true, vtt)));
    } else if (cxxHasInit(b))
      cxxConstruct(b, ptr, none, d->loc, to, true, false, vtt);
  };
  for (CStruct* v : virt) {
    Vec<Stmt*> to;
    construct(v, cxxPtrAdjust(nameOf(tv, d->loc), types.ptr(v->ty), (i64)cxxVbaseOff(d, v), d->loc), cxxSubVtt(d, v, true, d->loc), to);
    if (to.n)
      ss.push(ifWhole(to, d->loc));
    next();
  }
  for (const CStruct::BaseSub& bs : d->cxxBases) {
    if (bs.isVirtual)
      continue;
    construct(bs.base, cxxPartPtr(d, bs, tv, d->loc), cxxSubVtt(d, bs.base, false, d->loc), ss);
    next();
  }
  cxxInitVptrs(d, tv, ss, d->loc);
  for (const Member_& mb : d->members) {
    struct Next {
      decltype(next)& f;
      ~Next() { f(); }
    } after{next};
    if (!mb.name || !isSynthMember(mb.name))
      cxxInitMember(mb, nameOf(tv, d->loc), d->isUnion, {}, ss, d->loc);
  }
  if (built)
    ss.push(store(nameOf(built, d->loc), num(0, tuintptr(), d->loc)));
  Stmt* b = mkS(SK::Block, d->loc);
  b->body = A.slice(ss);
  f->body = b;
  thisVar = savedThis;
  curClass = savedCls;
  fn = savedFn;
}

// the constructor of d that is inherited from a base class, 'by' is that one
CxxFunc* CParser::cxxInheritCtor(CStruct* d, CxxFunc* by) {
  if (by->owner == d)
    return by;
  for (const auto& p : d->inherited)
    if (p.first == by)
      return p.second;
  CStruct* base = nullptr;
  for (const CStruct::BaseSub& b : d->cxxBases)
    if (b.base == by->owner || isBaseOf(by->owner, b.base))
      base = b.base;
  if (by->isVariadic || !base)
    cError(d->loc, "inheriting this constructor of '%s' is not supported", S(by->owner->name));
  CxxFunc* direct = cxxInheritCtor(base, by);
  CxxFunc* cf = A.make<CxxFunc>();
  cf->name = d->name;
  cf->scope = d->scope;
  cf->owner = d;
  cf->member = MK_CTOR;
  cf->retTy = types.tvoid;
  cf->loc = d->loc;
  cf->mangled = strtab.internf("%s_inherited_%u", S(d->name), statics++);
  Vec<Type*> ps;
  ps.push(types.ptr(d->ty));
  for (const CxxParam& p : by->params) {
    cf->params.push(p);
    ps.push(argTy(p));
  }
  Func* f = cf->fn = A.make<Func>();
  f->name = cf->mangled;
  f->loc = d->loc;
  f->pub = false;
  f->inlineHint = true;
  f->ty = types.fn(types.tvoid, ps);
  f->ret = types.tvoid;
  d->inherited.push(makePair(by, cf));
  SavedFnState sv(*this, true, true);
  u32 mark = enter();
  fnBaseDepth = depth;
  cxxEmitSynthCtorBody(d, cf, direct, base);
  leave(mark);
  return cf;
}

// [class.default.ctor]/2: is the implicit default constructor of d deleted?
bool CParser::cxxNoDefault(CStruct* d) {
  auto none = [&](CStruct* c) {
    if (c->defCtor || !c->hasUserCtor)
      return c->defCtor && c->defCtor->isDeleted;
    return !cxxResolveCall(c->ctors, c->ctorTmpls, {}, false, {}, {}, {}, d->loc, S(c->name), true);
  };
  for (const CStruct::BaseSub& b : d->cxxBases)
    if (none(b.base))
      return true;
  bool given = false, bad = false;
  for (const Member_& m : d->members) {
    Type* t = m.ty->plain();
    while (t->kind == Type::Array)
      t = t->elem->plain();
    if ((m.name && isSynthMember(m.name)) || m.isBase)
      continue;
    given |= m.defInitTok != 0;
    if (!m.defInitTok)
      bad |= m.isRef || (t->kind != Type::Struct ? m.isConst && !m.isBit : d->isUnion ? cxxNeedsMemberCtor(t)
                                                                                      : none(cxxClassOf(t)));
  }
  return bad && !(d->isUnion && given);
}

void CParser::cxxEmitDefaultedFn(CStruct* d, CxxFunc* cf) {
  SaveVal<CStruct*> cls(curClass, d);
  SaveVal<u32> su(unevalDepth, 0u);
  cf->defined = true;
  if (m.emitEhFrame)
    cxxPartFn(cf)->nothrow = cf->fn->nothrow = cxxNothrow(cf);
  cxxDefinedHere(cf);
  if (cf->member == MK_CTOR && !cf->params.n) {
    cxxEmitSynthCtorBody(d, cf);
    return;
  }
  Func* f = cxxPartFn(cf);
  f->checked = true;
  cf->defined = true;
  if (f->pub) {
    Extern* x = ext(f->name);
    x->fn = f;
    x->defined = true;
  }
  addFunc(f);
  Func* savedFn = fn;
  fn = f;
  Vec<Param> fps;
  Var* tv = nullptr;
  if (cf->owner) {
    tv = newVar(strtab.intern("this"), types.ptr(d->ty), cf->loc);
    tv->param = true;
    tv->mut = false;
    Param q;
    q.name = tv->name;
    q.loc = cf->loc;
    q.var = tv;
    fps.push(q);
  }
  Vec<Stmt*> ss;
  VttScope vs(*this);
  if (f != cf->fn)
    cxxVttParam(cf, fps, ss);
  Var* other = nullptr;
  Var* p0 = nullptr;
  Var* p1 = nullptr;
  for (const CxxParam& cp : cf->params) {
    Type* pty = cxxByHiddenPtr(cp) ? types.ptr(cp.ty) : cp.ty->unqual();
    Var* v = newVar(cp.name ? cp.name : strtab.internf("__o%u", fps.n), pty, cp.loc);
    v->param = true;
    v->mut = false;
    Param pq;
    pq.name = v->name;
    pq.loc = cp.loc;
    pq.var = v;
    fps.push(pq);
    if (!other)
      other = v;
    if (!p0)
      p0 = v;
    else if (!p1)
      p1 = v;
  }
  f->params = A.slice(fps);
  if (f != cf->fn)
    cxxWholeFn(cf);
  Var *lhsV = cf->owner ? tv : p0, *rhsV = cf->owner ? other : p1;
  Tok cmp = cxxCompareOf(cf->name);
  if (cmp && lhsV && rhsV) {
    auto part = [&](Var* v) { return v->ty->kind == Type::Ptr ? nameOf(v, cf->loc) : addrOf(nameOf(v, cf->loc), types.ptr(d->ty)); };
    Expr* lhs = part(lhsV);
    cxxEmitCompare(d, cf, cmp, lhs, part(rhsV), ss);
  } else if (cf->member == MK_DTOR) {
    cxxInitVptrs(d, tv, ss, cf->loc);
    if (!d->isUnion)
      for (u32 i = d->members.n; i-- > 0;) {
        const Member_& mb = d->members[i];
        if (isSynthMember(mb.name) || mb.isRef)
          continue;
        if (cxxNeedsMemberDtor(mb.ty->plain())) {
          Expr* fld = field(nameOf(tv, cf->loc), mb.ty, mb.off, cf->loc);
          cxxDestructMember(mb.ty->plain(), fld, ss, cf->loc);
        }
      }
    for (u32 i = d->cxxBases.n; i-- > 0;) {
      const CStruct::BaseSub& bs = d->cxxBases[i];
      if (bs.base->dtorFn && !bs.isVirtual)
        ss.push(cxxDestruct(bs.base, cxxPartPtr(d, bs, tv, cf->loc), cf->loc, false, cxxSubVtt(d, bs.base, false, cf->loc)));
    }
  } else if (other && (cf->member == MK_CTOR || cf->name == strtab.intern("operator="))) {
    bool isAssign = cf->name == strtab.intern("operator=");
    bool isMove = cf->params.n >= 1 && cf->params[0].isRvalRef;
    cxxEmitCopyOrMoveMembers(d, tv, other, isMove, isAssign, ss, cf->loc);
    if (isAssign) {
      Stmt* rs = mkS(SK::Return, cf->loc);
      rs->e = nameOf(tv, cf->loc);
      ss.push(rs);
    }
  }
  Stmt* b = mkS(SK::Block, cf->loc);
  b->body = A.slice(ss);
  f->body = b;
  fn = savedFn;
}

Stmt* CParser::countUp(Var* i, Expr* n, Vec<Stmt*>& body, const Loc& l) {
  body.push(store(nameOf(i, l), mkBin(T_PLUS, nameOf(i, l), num(1, i->ty, l), i->ty, l)));
  Stmt* wh = mkS(SK::While, l);
  wh->e = mkBin(T_LT, nameOf(i, l), n, types.tbool, l);
  wh->then_ = mkS(SK::Block, l);
  wh->then_->body = A.slice(body);
  return wh;
}

// == != < <= > >= <=> by the name of its operator function, else 0
Tok CParser::cxxCompareOf(Sym name) {
  static const Tok ops[] = {T_EQ, T_NE, T_LT, T_LE, T_GT, T_GE, (Tok)C_SPACESHIP};
  for (Tok t : ops)
    if (name == strtab.intern(tokToOpName(t)))
      return t;
  return (Tok)0;
}

// the class of std that a built-in <=> gives
CStruct* CParser::cxxOrdering(const char* name, const Loc& l) {
  CxxScope* stdSc = cxxLookupScopeIn(globalNs, strtab.intern("std"));
  Sym s = strtab.intern(name);
  Ent* e = stdSc ? cxxLookupInScope(stdSc, s, true) : nullptr;
  if (!e && stdSc)
    e = cxxLookupInScope(stdSc, s, false);
  if (!e || !e->ty || e->ty->plain()->kind != Type::Struct)
    cError(l, "'<=>' requires <compare>");
  return (CStruct*)e->ty->plain()->sd;
}

// a <=> b, null where a class has none
Expr* CParser::cxxThreeWay(Expr* a, Expr* b, const Loc& l) {
  a->cConst = b->cConst = true;
  if (a->ty->kind != Type::Struct)
    return binary((Tok)C_SPACESHIP, a, b, l);
  Expr* ops[] = {a, b};
  return cxxOperator("operator<=>", ops, countof(ops), l, C_SPACESHIP);
}

// the bases and members that a defaulted comparison of d compares, elements for arrays
template <class F>
void CParser::cxxCompared(CStruct* d, Expr* lhs, Expr* rhs, const Loc& l, F each) {
  for (const CStruct::BaseSub& bs : d->cxxBases) {
    Expr* a = deref(cxxToBase(lhs, bs.base, l), l);
    each(bs.base->ty, a, deref(cxxToBase(rhs, bs.base, l), l));
  }
  for (const Member_& mb : d->members)
    if (mb.name && !isSynthMember(mb.name) && !mb.isRef) {
      Expr* a = memberField(lhs, mb, l);
      each(mb.ty->plain(), a, memberField(rhs, mb, l));
    }
}

// [class.compare]: the body of the defaulted comparison cf of d
void CParser::cxxEmitCompare(CStruct* d, CxxFunc* cf, Tok op, Expr* lhs, Expr* rhs, Vec<Stmt*>& ss) {
  const Loc& l = cf->loc;
  Stmt* ret = mkS(SK::Return, l);
  if (op != T_EQ && op != (Tok)C_SPACESHIP) {
    Expr* a = deref(lhs, l);
    if (op == T_NE)
      ret->e = unary(T_BANG, isTrue(binary(T_EQ, a, deref(rhs, l), l)), l);
    else if (Expr* c = cxxThreeWay(a, deref(rhs, l), l))
      ret->e = isTrue(binary(op, c, num(0, types.ti32, l), l));
    else
      cError(l, "the defaulted '%s' of '%s' is deleted: there is no '<=>'", S(cf->name), S(d->name));
    ss.push(ret);
    return;
  }
  Type* order = nullptr;
  if (op != T_EQ) {
    if (cf->autoRet) {
      static const char* const names[] = {"partial_ordering", "weak_ordering", "strong_ordering"};
      u32 least = countof(names) - 1;
      cxxCompared(d, lhs, rhs, l, [&](Type* t, Expr* a, Expr* b) {
        for (; t->kind == Type::Array; t = t->elem->plain()) {
          a = index(a, num(0, tuintptr(), l), l);
          b = index(b, num(0, tuintptr(), l), l);
        }
        Expr* e = cxxThreeWay(a, b, l);
        if (!e)
          cError(l, "the defaulted '<=>' of '%s' is deleted: %s has none", S(d->name), tn(t));
        u32 k = 0;
        while (k < least && e->ty->plain() != cxxOrdering(names[k], l)->ty)
          k++;
        least = k;
      });
      cf->retTy = cxxOrdering(names[least], l)->ty;
      cf->autoRet = false;
      fn->ret = retTy(cf);
      fn->ty = types.fn(fn->ret, fn->ty->params);
    }
    order = cf->retTy->plain();
  }
  cxxCompared(d, lhs, rhs, l, [&](Type* t, Expr* a, Expr* b) { cxxEmitCompared(t, order, a, b, ss, l); });
  ret->e = order ? converted(cxxThreeWay(num(0, types.ti32, l), num(0, types.ti32, l), l), order, true) : num(1, types.tbool, l);
  ss.push(ret);
}

// return where a and b differ, by their <=> if there is an 'order' to return
void CParser::cxxEmitCompared(Type* t, Type* order, Expr* a, Expr* b, Vec<Stmt*>& ss, const Loc& l) {
  if (t->kind == Type::Array) {
    Var* iv = newVar(strtab.internf("__eq_%u", statics++), tuintptr(), l);
    ss.push(let(iv, num(0, tuintptr(), l), l));
    Vec<Stmt*> body;
    a = index(a, nameOf(iv, l), l);
    cxxEmitCompared(t->elem->plain(), order, a, index(b, nameOf(iv, l), l), body, l);
    ss.push(countUp(iv, num(t->len, tuintptr(), l), body, l));
    return;
  }
  a->cConst = b->cConst = true;
  Stmt* s = mkS(SK::If, l);
  s->then_ = mkS(SK::Return, l);
  if (Expr* c = order ? cxxThreeWay(a, b, l) : nullptr) {
    Var* v = newVar(0, c->ty->unqual(), l);
    v->mem = true;
    ss.push(let(v, c, l));
    s->e = isTrue(binary(T_NE, nameOf(v, l), num(0, types.ti32, l), l));
    s->then_->e = converted(nameOf(v, l), order, true);
  } else {
    s->e = unary(T_BANG, isTrue(binary(T_EQ, a, b, l)), l);
    // [class.spaceship]/1: by == and <, of a partial order unordered if neither is less
    if (order) {
      const bool part = order == cxxOrdering("partial_ordering", l)->ty;
      Type* ty = part ? types.tf64 : types.ti32;
      Expr* more = part ? select(isTrue(binary(T_LT, b, a, l)), fnum(Real::of(1, true), ty, l), fnum(Real::special(Real::NaN), ty, l), l) : num((u64)-1, ty, l);
      Expr* less = isTrue(binary(T_LT, a, b, l));
      c = select(less, part ? fnum(Real::of((u64)1), ty, l) : num(1, ty, l), more, l);
      s->then_->e = converted(cxxThreeWay(cast(num(0, types.ti32, l), ty), c, l), order, true);
    } else
      s->then_->e = num(0, types.tbool, l);
  }
  ss.push(s);
}

void CParser::cxxEmitCopyOrMoveOne(Type* t, Expr* dst, Expr* src, bool isMove, bool isAssign, Vec<Stmt*>& ss, const Loc& l,
                                   Expr* vtt) {
  if (t->kind == Type::Array) {
    if (cxxTrivial(t, isAssign ? TrivAssign : TrivCopy)) {
      ss.push(store(dst, src));
      return;
    }
    Type* et = t->elem->plain();
    if (t->len <= 8) {
      for (u64 i = 0; i < t->len; i++)
        cxxEmitCopyOrMoveOne(et, index(dst, num(i, tuintptr(), l), l), index(src, num(i, tuintptr(), l), l), isMove,
                             isAssign, ss, l);
    } else {
      Var* iv = newVar(strtab.internf("__ci_%u", statics++), tuintptr(), l);
      ss.push(let(iv, num(0, tuintptr(), l), l));
      Vec<Stmt*> body;
      cxxEmitCopyOrMoveOne(et, index(dst, nameOf(iv, l), l), index(src, nameOf(iv, l), l), isMove, isAssign, body,
                           l);
      ss.push(countUp(iv, num(t->len, tuintptr(), l), body, l));
    }
    return;
  }
  if (t->kind == Type::Struct) {
    CStruct* ms = (CStruct*)t->sd;
    CxxFunc* op = nullptr;
    if (isAssign)
      op = (isMove && ms->moveAssign && !ms->moveAssign->isDeleted) ? ms->moveAssign
           : (ms->copyAssign && !ms->copyAssign->isDeleted)         ? ms->copyAssign
                                                                    : nullptr;
    else
      op = (isMove && ms->moveCtor && !ms->moveCtor->isDeleted) ? ms->moveCtor
           : (ms->copyCtor && !ms->copyCtor->isDeleted)         ? ms->copyCtor
                                                                : nullptr;
    if (op) {
      if (isMove)
        src->cXval = true;
      Vec<Expr*> args;
      args.push(src);
      ss.push(effect(cxxCallFunc(op, addrOf(dst, types.ptr(ms->ty)), args, l, true, vtt)));
      return;
    }
    if (ms->isEmptyClass)
      return;
  }
  ss.push(store(partOf(dst), rv(src)));
}

void CParser::cxxEmitCopyOrMoveMembers(CStruct* d, Var* tv, Var* other, bool isMove, bool isAssign, Vec<Stmt*>& ss, const Loc& l) {
  if (d->isUnion) {
    if (!d->isEmptyClass)
      ss.push(store(deref(nameOf(tv, l), l), rv(deref(nameOf(other, l), l))));
    return;
  }
  if (!isAssign)
    cxxVbaseInits(d, tv, ss, l, [&](CStruct* v, Expr* ptr, Expr* vtt, Vec<Stmt*>& to) {
      cxxEmitCopyOrMoveOne(v->ty, deref(ptr, l), deref(cxxToBase(nameOf(other, l), v, l), l), isMove, false, to, l, vtt);
    });
  for (const CStruct::BaseSub& bs : d->cxxBases) {
    if (bs.isVirtual && !isAssign)
      continue;
    Expr* db = deref(cxxPartPtr(d, bs, tv, l), l);
    Expr* sb = deref(cxxPartPtr(d, bs, other, l), l);
    cxxEmitCopyOrMoveOne(bs.base->ty, db, sb, isMove, isAssign, ss, l, isAssign ? nullptr : cxxSubVtt(d, bs.base, false, l));
  }
  for (const Member_& mb : d->members) {
    if (mb.name ? S(mb.name)[0] == '.' : mb.isBit)
      continue;
    if (mb.isRef) {
      if (!isAssign) {
        Type* pt = types.ptr(mb.ty->unqual());
        ss.push(store(field(nameOf(tv, l), pt, mb.off, l), rv(field(nameOf(other, l), pt, mb.off, l))));
      }
      continue;
    }
    Expr* df = memberField(nameOf(tv, l), mb, l);
    Expr* sf = memberField(nameOf(other, l), mb, l);
    cxxEmitCopyOrMoveOne(mb.ty->plain(), df, sf, isMove, isAssign, ss, l);
  }
  if (!isAssign)
    cxxInitVptrs(d, tv, ss, l);
}

void CParser::cxxEmitSynthCopyOrMove(CStruct* d, bool isMove, bool isAssign, bool isDeleted) {
  CxxFunc* cf = A.make<CxxFunc>();
  cf->name = isAssign ? strtab.intern("operator=") : d->name;
  cf->scope = d->scope;
  cf->owner = d;
  cf->member = isAssign ? MK_METHOD : MK_CTOR;
  cf->retTy = isAssign ? d->ty : types.tvoid;
  cf->retRef = isAssign;
  cf->isImplicit = true;
  cf->isDeleted = isDeleted;
  cf->loc = d->loc;
  CxxParam p;
  p.name = strtab.intern("__o");
  p.ty = d->ty;
  p.isRef = true;
  p.isRvalRef = isMove;
  p.isConst = !isMove;
  cf->params.push(p);
  cf->mangled = mangleFunc(cf);
  Vec<Type*> ps;
  ps.push(types.ptr(d->ty));
  ps.push(types.ptr(d->ty));
  Type* astRet = isAssign ? types.ptr(d->ty) : types.tvoid;
  Func* f = A.make<Func>();
  f->name = cf->mangled;
  f->loc = d->loc;
  f->pub = !isInAnonNs(d->scope);
  f->weak = f->pub;
  f->ty = types.fn(astRet, ps);
  f->ret = astRet;
  cf->fn = f;
  if (isAssign) {
    if (isMove)
      d->moveAssign = cf;
    else
      d->copyAssign = cf;
    d->methods.push(cf);
    if (d->scope) {
      Ent* oe = d->scope->findEnt(cf->name);
      if (!oe) {
        oe = A.make<Ent>();
        oe->k = Ent::Overload;
        oe->loc = d->loc;
        oe->overloads = A.make<Vec<CxxFunc*>>();
        d->scope->setEnt(cf->name, oe);
      }
      if (!oe->overloads)
        oe->overloads = A.make<Vec<CxxFunc*>>();
      oe->overloads->push(cf);
    }
  } else {
    if (isMove)
      d->moveCtor = cf;
    else
      d->copyCtor = cf;
    d->ctors.push(cf);
  }
  if (!isDeleted)
    cf->isDefaulted = true;
}

void CParser::cxxSynthesizeSpecialMembers(CStruct* d) {
  if (d->isUnion)
    return;
  bool hadUserCopy = d->copyCtor || d->copyAssign;
  bool hadUserMove = d->moveCtor || d->moveAssign;
  bool hadUserDtor = d->dtorFn && !d->dtorFn->isImplicit;
  bool anyConstOrRef = false;
  bool needMoveCtor = false, delMoveCtor = false;
  bool needMoveAssign = false, delMoveAssign = false;
  bool needCopyCtor = false, delCopyCtor = false;
  bool needCopyAssign = false, delCopyAssign = false;
  auto scan = [&](Type* ty) {
    if (cxxNeedsMemberMoveCtor(ty))
      needMoveCtor = true;
    if (cxxHasDeletedMoveCtor(ty))
      delMoveCtor = true;
    if (cxxNeedsMemberMoveAssign(ty))
      needMoveAssign = true;
    if (cxxHasDeletedMoveAssign(ty))
      delMoveAssign = true;
    if (cxxNeedsMemberCopyCtor(ty))
      needCopyCtor = true;
    if (cxxHasDeletedCopyCtor(ty))
      delCopyCtor = true;
    if (cxxNeedsMemberCopyAssign(ty))
      needCopyAssign = true;
    if (cxxHasDeletedCopyAssign(ty))
      delCopyAssign = true;
  };
  // a virtual pointer is not copied
  needMoveCtor = needMoveAssign = needCopyCtor = needCopyAssign = d->hasVptr;
  for (const CStruct::BaseSub& bs : d->cxxBases)
    scan(bs.base->ty);
  for (const Member_& mb : d->members) {
    if (isSynthMember(mb.name))
      continue;
    if (mb.isRef) {
      anyConstOrRef = true;
      continue;
    }
    if (mb.isConst)
      anyConstOrRef = true;
    scan(mb.ty->plain());
  }
  if (!hadUserCopy && !hadUserMove && !hadUserDtor) {
    if (needMoveCtor && !delMoveCtor)
      cxxEmitSynthCopyOrMove(d, true, false, false);
    if (needMoveAssign && !delMoveAssign && !anyConstOrRef)
      cxxEmitSynthCopyOrMove(d, true, true, false);
  }
  if (!d->copyCtor && !hadUserMove) {
    if (delCopyCtor)
      cxxEmitSynthCopyOrMove(d, false, false, true);
    else if (needCopyCtor)
      cxxEmitSynthCopyOrMove(d, false, false, false);
  }
  if (!d->copyAssign && !hadUserMove) {
    if (delCopyAssign || (needCopyAssign && anyConstOrRef))
      cxxEmitSynthCopyOrMove(d, false, true, true);
    else if (needCopyAssign)
      cxxEmitSynthCopyOrMove(d, false, true, false);
  }
}

// the local variable or parameter by value that e names
Var* CParser::cxxLocalObj(Expr* e) const {
  if (e->k == EK::Name && e->var && !e->var->global)
    return e->var;
  if (e->k == EK::Deref && e->a->k == EK::Name && e->a->var && e->a->var->param && curCxxFn)
    for (const CxxParam& cp : curCxxFn->params)
      if (cp.name == e->a->var->name && !cp.isRef)
        return e->a->var;
  return nullptr;
}

Expr* CParser::cxxThrowExpr(const Loc& l) {
  cxxNeedEh(l);
  throwing++;
  if (k() == T_SEMI || k() == T_RPAREN || k() == T_COMMA || k() == T_COLON || k() == T_RBRACE) {
    Func* rth = cxxEhFn("__cxa_rethrow", types.tvoid, {}, l);
    Vec<Expr*> none;
    return cxxCallDirectFn(rth, none, l);
  }
  Expr* e = assignment();
  if (e->ty->kind == Type::Array || isFnType(e->ty))
    e = rv(e);
  Type* et = e->ty->unqual();
  Type* pvoid = types.ptr(types.tvoid);
  Func* allocFn = cxxEhFn("__cxa_allocate_exception", pvoid, {tuintptr()}, l, true);
  Func* throwFn = cxxEhFn("__cxa_throw", types.tvoid, {pvoid, pvoid, pvoid}, l);
  Vec<Stmt*> ss;
  Var* pv = newVar(strtab.internf("__ex_%u", statics++), pvoid, l);
  Vec<Expr*> aargs;
  aargs.push(num(et->size() ? et->size() : 1, tuintptr(), l));
  ss.push(let(pv, cxxCallDirectFn(allocFn, aargs, l), l));
  if (et->kind == Type::Struct) {
    CStruct* cs = (CStruct*)et->sd;
    // a local object that ends with the try block is moved
    if (Var* o = cxxLocalObj(e); o && !e->cConst && cs->moveCtor && !cs->moveCtor->isDeleted)
      if (Ent* v = get(names, o->name); v && v->k == Ent::Var_ && v->var == o && v->depth >= tryDepth)
        e->cXval = true;
    Vec<Expr*> cargs;
    cargs.push(e);
    cxxConstruct(cs, retype(nameOf(pv, l), types.ptr(et)), cargs, l, ss);
  } else {
    ss.push(store(deref(retype(nameOf(pv, l), types.ptr(et)), l), rv(e)));
  }
  Var* zti = cxxTypeInfoGlobal(et, l);
  Expr* ztiAddr = mk(EK::Addr, pvoid, l);
  ztiAddr->var = zti;
  Expr* dtorArg = mk(EK::Null, pvoid, l);
  if (et->kind == Type::Struct && ((CStruct*)et->sd)->dtorFn) {
    CxxFunc* df = ((CStruct*)et->sd)->dtorFn;
    cxxEnsureFuncDefined(df);
    Expr* da = mk(EK::Addr, pvoid, l);
    da->fn = df->fn;
    dtorArg = da;
  }
  Vec<Expr*> targs;
  targs.push(nameOf(pv, l));
  targs.push(ztiAddr);
  targs.push(dtorArg);
  return seq(ss, cxxCallDirectFn(throwFn, targs, l));
}

// 'try : inits { } catch ...' as a function's body [except.pre]/4 becomes
// ': inits { try { } catch ... }', this 'try' marked for constructors and destructors
void CParser::cxxFnTries() {
  auto ofFunction = [&](u32 i) {
    if (!i || toks[i].k != T_IDENT || toks[i].s >= kw.n || kw[toks[i].s] != K_try)
      return false;
    CTok p = toks[--i];
    if (p.k == T_RPAREN) {
      for (u32 n = 0; i; i--) {
        n += toks[i].k == T_RPAREN;
        if (toks[i].k == T_LPAREN && !--n)
          break;
      }
      p = toks[i ? i - 1 : 0];
    }
    u8 w = p.k == T_IDENT && p.s < kw.n ? kw[p.s] : 0;
    return p.k != T_SEMI && p.k != T_LBRACE && p.k != T_RBRACE && p.k != T_COLON && p.k != T_RBRACK && w != K_else && w != K_do &&
           w != K_if && w != K_constexpr && w != K_for && w != K_while && w != K_switch;
  };
  enum : u8 { Moved = 1,
              Body = 2,
              End = 4 };
  Vec<u8> marks;
  u32 savedAt = at;
  for (u32 i = 0; i < toks.n; i++) {
    if (!ofFunction(i))
      continue;
    at = i + 1;
    if (accept(T_COLON))
      do {
        while (at < toks.n && k() != T_LPAREN && k() != T_LBRACE)
          at = k() == T_LT ? skipAngleBrackets(at) : at + 1;
        k() == T_LPAREN ? skipParens() : skipBraces();
        accept(T_ELLIPSIS);
      } while (accept(T_COMMA));
    if (!marks.n)
      marks.resize(toks.n + 1);
    marks[i] |= Moved;
    marks[at] |= Body;
    skipBraces();
    while (acceptKey(K_catch)) {
      skipParens();
      skipBraces();
    }
    marks[at] |= End;
  }
  at = savedAt;
  if (!marks.n)
    return;
  Vec<CTok> out;
  auto put = [&](u32 i, u16 kind, std::string_view s) {
    CTok t = toks[i];
    t.k = kind;
    t.s = strtab.intern(s);
    t.noexp = kind == T_IDENT;
    out.push(t);
  };
  for (u32 i = 0; i < toks.n; i++) {
    if (marks[i] & End)
      put(i - 1, T_RBRACE, "}");
    if (marks[i] & Body) {
      put(i, T_LBRACE, "{");
      put(i, T_IDENT, "try");
    }
    if (!(marks[i] & Moved))
      out.push(toks[i]);
  }
  toks = std::move(out);
}

void CParser::cxxTryStmt(const Loc& l, Vec<Stmt*>& out) {
  at++;  // consume 'try'
  cxxNeedEh(l);
  u32 outerTry = tryDepth;
  tryDepth = depth + 1;
  Stmt* tryBody = block();
  tryDepth = outerTry;
  out.push(cxxHandlers(l, tryBody, false));
}

// the handlers of a try block, 'rethrow' at the end of each
Stmt* CParser::cxxHandlers(const Loc& l, Stmt* tryBody, bool rethrow) {
  Func* endCatchFn = cxxEhFn("__cxa_end_catch", types.tvoid, {}, l);
  Vec<CatchClause> catches;
  while (acceptKey(K_catch)) {
    expect(T_LPAREN);
    CatchClause cc;
    cc.loc = loc();
    Vec<Stmt*> cbStmts;
    // Defer __cxa_end_catch() so it always runs on normal exit, return, break, continue, or throw
    Vec<Expr*> noArgs;
    Stmt* endDef = mkS(SK::Defer, cc.loc);
    endDef->then_ = exprStmt(cxxCallDirectFn(endCatchFn, noArgs, cc.loc));
    cbStmts.push(endDef);
    u32 mark = enter();
    if (accept(T_ELLIPSIS)) {
      expect(T_RPAREN);
      cc.typeInfo = nullptr;
      cc.ptrVar = nullptr;
    } else {
      Spec sp;
      specifiers(sp);
      Declor d;
      paramDeclarator(sp.ty, sp.cnst, d, sp.isRef, sp.isRvalRef);
      expect(T_RPAREN);
      Type* ct = d.ty->unqual();
      if (ct->kind == Type::Array)
        ct = types.ptr(full(ct, d.cnst)->elem);
      cc.typeInfo = cxxTypeInfoGlobal(ct, cc.loc);
      Var* pv = newVar(strtab.internf("__ehp_%u", statics++), types.ptr(types.tvoid), cc.loc);
      pv->mem = true;
      cc.ptrVar = pv;
      if (d.name) {
        if (d.isRef) {
          Var* rv_ = newVar(d.name, types.ptr(ct), d.loc);
          rv_->mem = true;
          cbStmts.push(let(rv_, retype(nameOf(pv, cc.loc), types.ptr(ct)), d.loc));
          Ent* e = bind(d.name, Ent::Var_, ct, d.loc);
          e->var = rv_;
          e->isRef = true;
          e->cnst = d.cnst;
        } else if (ct->kind == Type::Ptr) {
          // Itanium ABI: for catch (T* p), __cxa_begin_catch returns the T* value directly
          Var* lv = newVar(d.name, ct, d.loc);
          lv->mem = true;
          cbStmts.push(let(lv, retype(nameOf(pv, cc.loc), ct), d.loc));
          Ent* e = bind(d.name, Ent::Var_, ct, d.loc);
          e->var = lv;
          e->cnst = d.cnst;
        } else if (ct->kind == Type::Struct) {
          CStruct* cs = (CStruct*)ct->sd;
          Var* lv = newVar(d.name, ct, d.loc);
          lv->mem = true;
          cbStmts.push(let(lv, nullptr, d.loc));
          Vec<Expr*> cargs;
          cargs.push(deref(retype(nameOf(pv, cc.loc), types.ptr(ct)), cc.loc));
          cxxConstruct(cs, addrOf(nameOf(lv, d.loc), types.ptr(ct)), cargs, d.loc, cbStmts);
          if (cs->dtorFn) {
            Stmt* dd = mkS(SK::Defer, d.loc);
            dd->then_ = cxxDestruct(cs, addrOf(nameOf(lv, d.loc), types.ptr(ct)), d.loc, false);
            cbStmts.push(dd);
          }
          Ent* e = bind(d.name, Ent::Var_, ct, d.loc);
          e->var = lv;
          e->cnst = d.cnst;
        } else {
          Var* lv = newVar(d.name, ct, d.loc);
          lv->mem = true;
          cbStmts.push(let(lv, deref(retype(nameOf(pv, cc.loc), types.ptr(ct)), cc.loc), d.loc));
          Ent* e = bind(d.name, Ent::Var_, ct, d.loc);
          e->var = lv;
          e->cnst = d.cnst;
        }
      }
    }
    cbStmts.push(block());
    leave(mark);
    if (rethrow)
      cbStmts.push(exprStmt(cxxCallDirectFn(cxxEhFn("__cxa_rethrow", types.tvoid, {}, cc.loc), noArgs, cc.loc)));
    Stmt* cb = mkS(SK::Block, cc.loc);
    cb->body = A.slice(cbStmts);
    cc.body = cb;
    catches.push(cc);
  }
  if (!catches.n)
    cError(l, "expected 'catch' after 'try' block");
  Stmt* ts = mkS(SK::Try, l);
  ts->then_ = tryBody;
  ts->catches = A.slice(catches);
  return ts;
}

Expr* CParser::cxxTypeidExpr(const Loc& l) {
  cxxEnableEh();
  at++;  // consume 'typeid'
  expect(T_LPAREN);
  Type* tiTy = nullptr;
  if (CxxScope* stdSc = cxxLookupScopeIn(globalNs, strtab.intern("std")))
    if (Ent* te = cxxLookupInScope(stdSc, strtab.intern("type_info"), true))
      tiTy = te->ty;
  if (!tiTy)
    tiTy = types.tvoid;
  Expr* tiPtr = nullptr;
  if (isType()) {
    bool isRef = false, isConst = false;
    Type* t = typeName_(nullptr, &isRef, &isConst);
    Var* zti = cxxTypeInfoGlobal(t, l);
    tiPtr = mk(EK::Addr, types.ptr(tiTy), l);
    tiPtr->var = zti;
  } else {
    TokPos exprStart = savePos();
    unevalDepth++;
    Expr* e = expr();
    unevalDepth--;
    Type* et = e->ty->plain();
    if (et->kind == Type::Struct && ((CStruct*)et->sd)->isPolymorphic && isLval(e)) {
      // C++ [expr.typeid]/3: glvalue of polymorphic class type is evaluated
      restorePos(exprStart);
      e = expr();
      et = e->ty->plain();
      Vec<Stmt*> ss;
      Expr* objPtr = addrOf(e, types.ptr(et));
      Var* pv = newVar(strtab.internf("__tid_%u", statics++), types.ptr(et), l);
      ss.push(let(pv, objPtr, l));
      if (e->k == EK::Deref) {
        Func* badTid = cxxEhFn("__cxa_bad_typeid", types.tvoid, {}, l);
        throwing++;
        Expr* btCall = mk(EK::Call, types.tvoid, l);
        btCall->fn = badTid;
        Stmt* chk = mkS(SK::If, l);
        chk->e = unary(T_BANG, isTrue(nameOf(pv, l)), l);
        chk->then_ = exprStmt(btCall);
        ss.push(chk);
      }
      Expr* vp = deref(retype(nameOf(pv, l), types.ptr(types.ptr(types.ptr(tiTy)))), l);
      tiPtr = seq(ss, deref(advance(vp, num((u64)(i64)-1, tintptr(), l), false, l), l));
    } else {
      Var* zti = cxxTypeInfoGlobal(e->ty, l);
      tiPtr = mk(EK::Addr, types.ptr(tiTy), l);
      tiPtr->var = zti;
    }
  }
  expect(T_RPAREN);
  Expr* r = deref(tiPtr, l);
  r->cConst = true;
  return r;
}

void CParser::cxxClassBody(CStruct* d, Spec& sp) {
  d->state = 1;
  if (!d->scope) {
    d->scope = A.make<CxxScope>();
    d->scope->name = d->name;
    d->scope->isClass = true;
    d->scope->cls = d;
    d->scope->parent = curClass ? curClass->scope : curNs;
  }
  CStruct* savedCls = curClass;
  curClass = d;
  u8& curAccess = d->scope->access;  // 0=public, 1=protected, 2=private
  curAccess = d->isClass ? 2 : 0;
  SaveVal<Vec<LateAccess>*> sl(lateAccess, nullptr);
  d->pack = packHere();
  expect(T_LBRACE);

  // Pass 1: collect fields, nested types, static members, and method/ctor/dtor declarations
  Vec<Member_>& dataMembers = *A.make<Vec<Member_>>();
  d->pending = &dataMembers;
  Vec<CxxFunc*> deferredBodies;
  Vec<CxxFunc*> defaultedFns;
  Vec<ThreeWay> threeWays;  // the defaulted <=>
  Vec<u32> deferredAsserts;
  while (!accept(T_RBRACE)) {
    if (at >= toks.n)
      cError(d->loc, "'{' without '}' in class '%s'", S(d->name));
    while (acceptKey(K___extension__)) {
    }
    Spec asp;
    attributes(&asp);
    if (accept(T_SEMI))
      continue;
    if (key() == K_static_assert || key() == K__Static_assert) {
      deferredAsserts.push(at);
      at++;
      if (k() == T_LPAREN)
        skipParens();
      expect(T_SEMI);
      continue;
    }
    if (key() == K_template) {
      cxxParseTemplateDecl(true, curAccess);
      continue;
    }
    if (key() == K_using) {
      cxxUsing(nullptr);
      continue;
    }
    if ((key() == K_public || key() == K_protected || key() == K_private) && k(1) == T_COLON) {
      curAccess = key() == K_public ? 0 : key() == K_protected ? 1
                                                               : 2;
      at += 2;
      continue;
    }
    if (cxxFriendDecl()) {
      if (key() == K_friend)
        at++;
      // Check if this is a friend function declaration/definition (not class/struct/union/template)
      bool isInlineFn = false, isDeclFn = false;
      if (key() != K_class && key() != K_struct && key() != K_union && key() != K_template) {
        u32 s = at;
        bool sawPar = false, op = false, qualified = false;  // or f<..>, a specialization
        while (s < toks.n && toks[s].k != T_SEMI && toks[s].k != T_LBRACE) {
          const bool isOp = toks[s].k == T_IDENT && toks[s].s < kw.n && kw[toks[s].s] == K_operator;
          if (!sawPar && !op && (isOp || toks[s].k == T_LPAREN)) {
            u32 name = isOp ? s : s - 1;
            for (u32 a = 0; name > at && (a || toks[name].k == T_GT); name--) {
              a += toks[name].k == T_GT;
              a -= toks[name].k == T_LT;
            }
            qualified = (name > at && toks[name - 1].k == C_DCOLON) || (!isOp && (toks[s - 1].k == T_GT || toks[s - 1].k == T_SHR));
          }
          op |= isOp;
          sawPar |= toks[s].k == T_LPAREN;
          s++;
        }
        isInlineFn = sawPar && s < toks.n && toks[s].k == T_LBRACE;
        isDeclFn = sawPar && !qualified && s < toks.n && toks[s].k == T_SEMI;
      }
      if (isInlineFn || isDeclFn) {
        Spec fsp;
        specifiers(fsp);
        if (isInlineFn)
          fsp.inl = true;
        Declor fdc;
        declarator(fsp.ty, fsp.cnst, fdc, fsp.isRef, fsp.isRvalRef);
        if (isFnType(fdc.ty) && fdc.name) {
          CxxFunc* cf = cxxDeclareFunc(fdc, fsp, cxxNamespaceOf(curNs), nullptr, MK_NONE, 0, true);
          d->friends.push(cf->name);
          cf->manyFriends |= cf->friendClass && cf->friendClass != d;
          if (!cf->friendClass || k() == T_LBRACE)
            cf->friendClass = d;
          cf->definedInClass |= k() == T_LBRACE || k() == T_ASSIGN;
          if (k() == T_LBRACE) {
            if (cf->fn && cf->fn->pub)
              cf->fn->weak = true;
            cf->bodyTok = at;
            skipBraces();
            deferredBodies.push(cf);
          } else if (k() == T_ASSIGN && (key(1) == K_default || key(1) == K_delete)) {
            bool isDel = key(1) == K_delete;
            at += 2;
            expect(T_SEMI);
            if (isDel)
              cf->isDeleted = true;
            else {
              cf->isDefaulted = true;
              if (cf->fn && cf->fn->pub)
                cf->fn->weak = true;
              if (cf->name == strtab.intern("operator<=>"))
                threeWays.push(ThreeWay{std::move(fdc), cf});
            }
          } else {
            accept(T_SEMI);
          }
          continue;
        }
      }
      cxxFriendName(d);
      if (k() == T_LBRACE)
        skipBraces();
      else
        accept(T_SEMI);
      continue;
    }
    // Check for destructor: [virtual] ~Cls()
    bool dtorVirtual = false;
    u32 save = at;
    while (key() == K_virtual || key() == K_inline || key() == K_constexpr) {
      dtorVirtual |= key() == K_virtual;
      at++;
    }
    if (k() == T_TILDE && k(1) == T_IDENT && peek(1).s == d->name) {
      Loc dl = loc();
      at += 2;
      Declor dc;
      dc.name = d->name;
      dc.loc = dl;
      dc.isDtor = true;
      dc.ty = suffix(types.tvoid, &dc.params, false, false, false, &dc);
      Spec dsp = asp;
      attributes(&dsp);
      dsp.isVirtual = dtorVirtual;
      CxxFunc* cf = cxxDeclareFunc(dc, dsp, d->scope, d, MK_DTOR, curAccess);
      if (k() == T_ASSIGN && (key(1) == K_default || key(1) == K_delete)) {
        bool isDel = key(1) == K_delete;
        at += 2;
        expect(T_SEMI);
        if (isDel)
          cf->isDeleted = true;
        else {
          cf->isDefaulted = true;
          defaultedFns.push(cf);
        }
      } else if (k() == T_LBRACE) {
        cf->bodyTok = at;
        skipBraces();
        deferredBodies.push(cf);
      } else {
        expect(T_SEMI);
      }
      continue;
    }
    // Check for constructor: [explicit] [inline] [constexpr] Cls(...)
    at = save;
    bool ctorExplicit = false, ctorInline = false, ctorVirtual = false;
    while (key() == K_explicit || key() == K_inline || key() == K_constexpr || key() == K_consteval ||
           key() == K_virtual || key() == K___attribute__ || (k() == T_LBRACK && k(1) == T_LBRACK)) {
      if (key() == K___attribute__ || (k() == T_LBRACK && k(1) == T_LBRACK)) {
        attributes();
        continue;
      }
      if (key() == K_explicit) {
        ctorExplicit = true;
        at++;
        if (k() == T_LPAREN) {
          at++;
          i64 ev = 1;
          Expr* ee = expr();
          evalInt(ee, ev);
          ctorExplicit = ev != 0;
          expect(T_RPAREN);
        }
        continue;
      }
      ctorInline |= key() == K_inline || key() == K_constexpr || key() == K_consteval;
      ctorVirtual |= key() == K_virtual;
      at++;
    }
    // Check for conversion operator: [explicit] [inline] [constexpr] [virtual] operator Type() [const]
    if (key() == K_operator) {
      Loc ol = loc();
      at++;
      Declor dc;
      dc.loc = ol;
      cxxConvDeclor(dc);
      Spec osp = asp;
      attributes(&osp);
      osp.isExplicit = ctorExplicit;
      osp.inl = ctorInline;
      osp.isVirtual = ctorVirtual;
      CxxFunc* cf = cxxDeclareFunc(dc, osp, d->scope, d, MK_METHOD, curAccess);
      cf->isConvOp = true;
      d->convOps.push(cf);
      if (k() == T_ASSIGN && (key(1) == K_default || key(1) == K_delete)) {
        bool isDel = key(1) == K_delete;
        at += 2;
        expect(T_SEMI);
        if (isDel)
          cf->isDeleted = true;
      } else if (k() == T_LBRACE) {
        cf->bodyTok = at;
        skipBraces();
        deferredBodies.push(cf);
      } else {
        expect(T_SEMI);
      }
      continue;
    }
    if (k() == T_IDENT && peek().s == d->name && k(1) == T_LPAREN) {
      // Check for C++20 abbreviated constructor template: Cls([Concept<...>] auto x, ...)
      u32 abAutoCnt = 0;
      {
        u32 ps = at + 2, p2 = 0, a2 = 0;
        while (ps < toks.n && (p2 || toks[ps].k != T_RPAREN)) {
          u16 tk = toks[ps].k;
          if (tk == T_LPAREN || tk == T_LBRACK)
            p2++;
          else if ((tk == T_RPAREN || tk == T_RBRACK) && p2)
            p2--;
          else if (!p2) {
            if (tk == T_LT)
              a2++;
            else if (tk == T_GT && a2)
              a2--;
            else if (tk == T_SHR && a2)
              a2 = a2 >= 2 ? a2 - 2 : 0;
            else if (!a2 && tk == T_IDENT && toks[ps].s < kw.n && kw[toks[ps].s] == K_auto)
              abAutoCnt++;
          }
          ps++;
        }
      }
      if (abAutoCnt) {
        Loc cl = loc();
        CxxFuncTmpl* ft = A.make<CxxFuncTmpl>();
        ft->name = d->name;
        ft->scope = d->scope;
        ft->owner = d;
        ft->access = curAccess;
        ft->isAbbrevTmpl = true;
        ft->declTok = save;
        ft->paramStartTok = at + 2;
        at++;
        skipParens();
        ft->paramEndTok = at - 1;
        while (key() == K_noexcept || key() == K_requires) {
          if (key() == K_noexcept) {
            at++;
            if (k() == T_LPAREN)
              skipParens();
          } else {
            ft->reqTok = at + 1;
            cxxSkipRequiresClause();
          }
        }
        cxxSkipDeclOrBody();
        ft->endTok = at;
        ft->loc = cl;
        for (u32 ai = 0; ai < abAutoCnt; ai++) {
          CxxTmplParam tp;
          tp.isType = true;
          tp.name = strtab.internf("__ab%u", ai);
          tp.loc = cl;
          ft->params.push(tp);
        }
        d->ctorTmpls.push(ft);
        d->hasUserCtor = true;
        continue;
      }
      Loc cl = loc();
      at++;
      Declor dc;
      dc.name = d->name;
      dc.loc = cl;
      dc.ty = suffix(types.tvoid, &dc.params, false, false, false, &dc);
      Spec csp = asp;
      attributes(&csp);
      csp.isExplicit = ctorExplicit;
      csp.inl = ctorInline;
      CxxFunc* cf = cxxDeclareFunc(dc, csp, d->scope, d, MK_CTOR, curAccess);
      if (k() == T_ASSIGN && (key(1) == K_default || key(1) == K_delete)) {
        bool isDel = key(1) == K_delete;
        at += 2;
        expect(T_SEMI);
        if (isDel)
          cf->isDeleted = true;
        else {
          cf->isDefaulted = true;
          defaultedFns.push(cf);
        }
      } else if (k() == T_COLON || k() == T_LBRACE) {
        if (k() == T_COLON) {
          cf->initListTok = at;
          while (at < toks.n) {
            if (k() == T_LPAREN) {
              skipParens();
            } else if (k() == T_LBRACE) {
              u32 bSave = at;
              skipBraces();
              if (k() == T_COMMA || k() == T_LBRACE || k() == T_ELLIPSIS)
                continue;
              at = bSave;
              break;
            } else {
              at++;
            }
          }
        }
        cf->bodyTok = at;
        skipBraces();
        deferredBodies.push(cf);
      } else {
        expect(T_SEMI);
      }
      continue;
    }
    at = save;
    Spec sp = asp;
    specifiers(sp);
    if (accept(T_SEMI)) {
      // Anonymous struct or union member: union { ... };
      if (sp.ty && sp.ty->kind == Type::Struct && std::string_view(S(((CStruct*)sp.ty->sd)->name)) == "anonymous") {
        Member_ mb;
        mb.name = 0;
        mb.loc = loc();
        mb.ty = sp.ty;
        mb.access = curAccess;
        dataMembers.push(mb);
      }
      continue;
    }
    if (sp.store == K_typedef) {
      do {
        Declor dc;
        Spec tsp = sp;
        dc.attrs = &tsp;
        declarator(sp.ty, sp.cnst, dc, sp.isRef, sp.isRvalRef);
        dc.asType();
        attributes(&tsp);
        dc.ty = typedefType(dc.ty, tsp, dc.loc);
        if (dc.ty->plain() == sp.ty->plain() && dc.ty->plain()->kind == Type::Struct) {
          CStruct* cs = (CStruct*)dc.ty->plain()->sd;
          if (std::string_view(S(cs->name)) == "anonymous") {
            cs->name = dc.name;
            if (cs->scope)
              cs->scope->name = dc.name;
          }
        }
        Ent* td = A.make<Ent>();
        td->k = Ent::Typedef;
        td->ty = dc.ty;
        td->cnst = dc.cnst;
        td->isRef = dc.isRef;
        td->isRvalRef = dc.isRvalRef;
        td->loc = dc.loc;
        d->scope->setEnt(dc.name, td);
      } while (accept(T_COMMA));
      expect(T_SEMI);
      continue;
    }
    bool first = true;
    for (;; first = false) {
      Declor dc;
      Spec msp = sp;
      dc.attrs = &msp;
      if (k() != T_COLON)
        declarator(sp.ty, sp.cnst, dc, sp.isRef, sp.isRvalRef);
      else
        dc.ty = sp.ty, dc.loc = loc();
      if (isFnType(dc.ty) && !dc.toFn) {
        u8 mk = sp.store == K_static ? MK_STATIC : MK_METHOD;
        attributes(&msp);
        CxxFunc* cf = cxxDeclareFunc(dc, msp, d->scope, d, mk, curAccess);
        if (first && k() == T_ASSIGN && (key(1) == K_default || key(1) == K_delete)) {
          bool isDel = key(1) == K_delete;
          at += 2;
          expect(T_SEMI);
          if (isDel)
            cf->isDeleted = true;
          else {
            cf->isDefaulted = true;
            defaultedFns.push(cf);
            if (cf->name == strtab.intern("operator<=>"))
              threeWays.push(ThreeWay{std::move(dc), cf});
          }
          break;
        }
        if (first && k() == T_LBRACE) {
          if (cf->fn && cf->fn->pub)
            cf->fn->weak = true;
          cf->bodyTok = at;
          skipBraces();
          deferredBodies.push(cf);
          break;
        }
        if (!accept(T_COMMA)) {
          expect(T_SEMI);
          break;
        }
        continue;
      }
      if (sp.store == K_static) {
        // Static data member
        attributes(&msp);
        dc.ty = vecOn(dc.ty);
        dc.cnst |= sp.isConstexpr && !dc.isRef;
        Sym link = mangleGlobal(dc.name, d->scope, dc.ty);
        Type* rt = dc.isRef ? dc.ty->plain() : nullptr;
        if (rt)
          dc.ty = types.ptr(rt);
        Var* gv = global(link, dc.ty, dc.loc);
        gv->align = msp.align;
        gv->pub = !isInAnonNs(d->scope);
        gv->ofTmpl = cxxOfTmpl(d->scope);
        gv->weak = gv->pub && (sp.inl || sp.isConstexpr || (dc.cnst && k() == T_ASSIGN) || gv->ofTmpl);
        gv->mut = !dc.cnst || dc.ty->anyVol();
        gv->tls = msp.tls;
        if (msp.isTlsClass && !msp.isConstinit)
          cxxTlsVar(gv);
        Extern* x = gv->pub ? ext(link) : nullptr;
        if (x && !x->var)
          x->var = gv;
        Ent* e = A.make<Ent>();
        e->k = Ent::Var_;
        e->ty = rt ? rt : dc.ty;
        e->isRef = dc.isRef;
        e->isRvalRef = dc.isRvalRef;
        e->cnst = dc.cnst;
        e->var = gv;
        e->loc = dc.loc;
        d->scope->setEnt(dc.name, e);
        u32 initMark = cxxGlobalInits.n, varMark = cxxGlobalInitVars.n;
        if (accept(T_ASSIGN) || k() == T_LBRACE) {
          Vec<Stmt*> pre;
          Expr* raw = rt          ? cxxStaticRef(dc, rt, nullptr, sp.isAuto, pre)
                      : sp.isAuto ? rv(assignment())
                                  : cxxStaticInit(dc.ty, dc.loc, pre);
          if (rt)
            e->ty = rt;
          else if (sp.isAuto)
            dc.ty = cxxAutoType(dc.ty, raw->ty->unqual(), dc.loc);
          gv->ty = dc.ty;
          if (!rt)
            e->ty = dc.ty;
          Expr* iv = pre.n || cxxOmits(raw) ? nullptr : tryConstant(raw);
          if (iv) {
            if (!rt && dc.cnst && iv->k == EK::Int)
              gv->value = iv;
            if (x) {
              x->init = iv;
              x->defined = true;
              x->tentative = true;
            } else {
              addGlobal(gv, iv);
            }
          } else {
            gv->mut = true;
            if (x)
              x->tentative = true;
            else
              addGlobal(gv, nullptr);
            cxxDynInit(gv, raw, pre, globalInits(x));
          }
          if (sp.isConstexpr)
            cxxConstGlobal(gv, x, initMark, varMark);
          cxxAtExit(gv, dc.loc, globalInits(x));
        } else if (sp.inl) {
          if (x)
            x->tentative = true;
          else
            addGlobal(gv, nullptr);
          if (cxxNeedsMemberCtor(dc.ty->plain())) {
            needComplete(dc.ty, dc.loc);
            gv->mut = true;
            cxxConstructMember(dc.ty->plain(), nameOf(gv, dc.loc), globalInits(x), dc.loc);
          }
          cxxAtExit(gv, dc.loc, globalInits(x));
        }
        cxxInitOnce(gv, initMark, dc.loc);
        cxxInitLate(gv, initMark);
        if (sp.inl || cxxGlobalInits.n > initMark)
          cxxTlsInit(gv, initMark, varMark, x && x->elsewhere, dc.loc);
        if (!accept(T_COMMA)) {
          expect(T_SEMI);
          break;
        }
        continue;
      }
      // Non-static data member
      Member_ mb;
      mb.name = dc.name;
      mb.loc = dc.loc;
      mb.ty = dc.ty;
      mb.isRef = dc.isRef;
      mb.isConst = dc.cnst;
      mb.isMutable = sp.isMutable;
      mb.access = curAccess;
      if (accept(T_COLON)) {
        i64 w = constInt("a bit-field's width");
        mb.isBit = true;
        mb.bits = (u32)w;
      } else if (!mb.isRef) {
        if (!(mb.ty->plain()->kind == Type::Array && mb.ty->plain()->len == 0))
          needComplete(mb.ty, dc.loc);
        cxxCheckAbstract(mb.ty, dc.loc);
      }
      attributes(&msp);
      mb.ty = vecOn(mb.ty);
      mb.align = msp.align;
      mb.packed = msp.packed;
      mb.overlaps = msp.overlaps && !mb.isBit;
      mb.isRvalRef = dc.isRvalRef;
      if (k() == T_ASSIGN || k() == T_LBRACE) {
        mb.defInitTok = at;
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
        mb.defInitEnd = at;
      }
      dataMembers.push(mb);
      if (!accept(T_COMMA)) {
        expect(T_SEMI);
        break;
      }
    }
  }

  attributes(&sp);

  // Check if implicit destructor is needed (before vtable, so virtual dtor slot is updated)
  bool needSynthDtor = false;
  bool baseVirtDtor = false;
  for (const CStruct::BaseSub& bs : d->cxxBases) {
    if (bs.base->dtorFn) {
      needSynthDtor = true;
      if (bs.base->dtorFn->isVirtual)
        baseVirtDtor = true;
    }
  }
  if (!needSynthDtor)
    for (const Member_& mb : dataMembers)
      if (!mb.isRef && cxxNeedsMemberDtor(mb.ty->plain()))
        needSynthDtor = true;

  // Build vtable first (determines isPolymorphic, ownsVptr, isAbstract, cxxVtable)
  // Temporarily populate d->members with dataMembers for synth dtor if needed later
  if (!d->dtorFn && (needSynthDtor || baseVirtDtor)) {
    // Reserve dtorFn placeholder so vtable gets the slot; emit body after layout
    CxxFunc* cf = A.make<CxxFunc>();
    cf->name = d->name;
    cf->scope = d->scope;
    cf->owner = d;
    cf->member = MK_DTOR;
    cf->retTy = types.tvoid;
    cf->isImplicit = true;
    cf->isVirtual = baseVirtDtor;
    d->dtorPos = d->methods.n;
    cf->loc = d->loc;
    cf->mangled = mangleFunc(cf);
    Vec<Type*> ps;
    ps.push(types.ptr(d->ty));
    Func* f = A.make<Func>();
    f->name = cf->mangled;
    f->loc = d->loc;
    f->pub = !isInAnonNs(d->scope);
    f->weak = f->pub;
    f->ty = types.fn(types.tvoid, ps);
    f->ret = types.tvoid;
    cf->fn = f;
    d->dtorFn = cf;
    d->dtor = f;
  }

  // [class.compare.default]/4: a defaulted <=> declares a defaulted ==
  bool hasEq = threeWays.n && d->scope->findEnt(strtab.intern("operator=="));
  for (Sym f : d->friends)
    hasEq |= f == strtab.intern("operator==");
  for (u32 i = 0; i < threeWays.n && !hasEq; i++) {
    Declor& dc = threeWays[i].d;
    const CxxFunc* by = threeWays[i].cf;
    Spec eq;
    eq.isConstexpr = eq.inl = true;
    eq.isVirtual = by->isVirtual;
    dc.name = strtab.intern("operator==");
    dc.ty = types.ptr(types.fn(types.tbool, dc.ty->elem->params));
    dc.hasTrailingRet = false;
    dc.cnst = false;
    CxxFunc* cf = by->owner ? cxxDeclareFunc(dc, eq, d->scope, d, MK_METHOD, by->access)
                            : cxxDeclareFunc(dc, eq, by->scope, nullptr, MK_NONE, 0, true);
    if (!by->owner) {
      d->friends.push(cf->name);
      cf->friendClass = d, cf->definedInClass = true;
    }
    cf->isDefaulted = true;
    if (cf->owner)
      defaultedFns.push(cf);
  }

  cxxMarkVirtual(d);
  d->pending = nullptr;
  cxxLayoutClass(d, dataMembers, sp);
  cxxAssignVslots(d);
  d->keyFn = cxxKeyFn(d);
  cxxEmitVtable(d);
  d->state = 2;
  if (deferredAsserts.n) {
    u32 savedAt = at;
    for (u32 ap : deferredAsserts) {
      at = ap;
      staticAssert();
    }
    at = savedAt;
  }

  // Now emit implicit dtor body if we created a placeholder
  if (d->dtorFn && d->dtorFn->isImplicit && !d->dtorFn->defined)
    cxxEmitDefaultedFn(d, d->dtorFn);

  // Emit implicit default ctor if needed
  bool anyBaseDefCtor = false;
  for (const CStruct::BaseSub& bs : d->cxxBases)
    if (cxxHasInit(bs.base))
      anyBaseDefCtor = true;
  // inherited constructors do not replace it, those with an own one's parameters are hidden
  bool ownCtor = false;
  for (const CxxFunc* c : d->ctors)
    ownCtor |= c->owner == d;
  for (const CxxFuncTmpl* c : d->ctorTmpls)
    ownCtor |= c->owner == d;
  u32 kept = 0;
  for (u32 i = 0; i < d->ctors.n; i++) {
    bool hidden = false;
    for (const CxxFunc* o : d->ctors)
      hidden |= o->owner == d && d->ctors[i]->owner != d && cxxSameSig(o, d->ctors[i]);
    hidden |= !ownCtor && !d->ctors[i]->params.n;
    if (!hidden)
      d->ctors[kept++] = d->ctors[i];
  }
  d->ctors.resize(kept);
  bool needSynthCtor = !ownCtor && (d->hasVptr || d->hasUserCtor || anyBaseDefCtor);
  if (!needSynthCtor && !ownCtor)
    for (const Member_& mb : dataMembers) {
      if (mb.defInitTok || (!mb.isRef && cxxNeedsMemberCtor(mb.ty->plain())))
        needSynthCtor = true;
      if (!mb.name && mb.ty->plain()->kind == Type::Struct)
        for (const Member_& sub : ((CStruct*)mb.ty->plain()->sd)->members)
          if (sub.defInitTok)
            needSynthCtor = true;
    }
  if (d->dtorFn && d->dtorFn->isDeleted)
    d->dtor = nullptr;
  if (needSynthCtor)
    cxxEmitSynthCtor(d);
  else if (d->defCtor && d->defCtor->isDefaulted && d->defCtor->owner == d)
    d->defCtor->isDeleted |= cxxNoDefault(d);
  cxxSynthesizeSpecialMembers(d);
  if ((d->dtorFn && (d->dtorFn->isVirtual || (!d->dtorFn->isDefaulted && !d->dtorFn->isImplicit))) ||
      (d->copyCtor && !d->copyCtor->isDefaulted && !d->copyCtor->isImplicit) ||
      (d->moveCtor && !d->moveCtor->isDefaulted && !d->moveCtor->isImplicit))
    d->nonTrivial = true;
  d->nonTrivial |= d->hasVptr;
  for (const CStruct::BaseSub& bs : d->cxxBases)
    if (bs.base->nonTrivial)
      d->nonTrivial = true;
  for (const Member_& mb : dataMembers)
    if (!mb.isRef && mb.ty->plain()->kind == Type::Struct && mb.ty->plain()->sd->nonTrivial)
      d->nonTrivial = true;
  for (CxxFunc* cf : deferredBodies)
    if (cf->fn && cf->fn->pub)
      cf->fn->weak = true;
  for (CxxFunc* df : defaultedFns) {
    if (df->fn && df->fn->pub)
      df->fn->weak = true;
    if (df->isVirtual)
      cxxEmitDefaultedFn(d, df);
  }

  // Pass 2: parse deferred inline method/ctor/dtor bodies
  // For nested classes, defer until the outermost enclosing class is complete.
  // For class template instances, lazily instantiate non-virtual methods on first use (C++ [temp.inst]/2),
  // also of the classes in it
  const bool ofTmpl = d->tmpl || (!d->localId && cxxOfTmpl(d->scope));
  // [temp.point]/8: the virtual ones may use a class that has this one as a base
  for (CxxFunc* cf : deferredBodies)
    if (ofTmpl && cf->isVirtual && !cf->autoRet && !cf->defined && !cf->atEnd) {
      cf->atEnd = true;
      cxxEndBodies.push(cf);
    }
  if (savedCls && savedCls->state != 2) {
    for (CxxFunc* cf : deferredBodies) {
      if (cf->defined || cf->atEnd || (ofTmpl && !cf->isVirtual) ||
          (!cf->isVirtual && !cf->isConstexpr && !cf->autoRet && cf->member == MK_METHOD && cf->fn && cf->fn->weak))
        continue;
      cxxPendingBodies.push(cf);
    }
  } else {
    u32 savedAt = at;
    for (CxxFunc* cf : deferredBodies) {
      if (cf->defined || cf->atEnd || (ofTmpl && !cf->isVirtual) ||
          (!cf->isVirtual && !cf->isConstexpr && !cf->autoRet && cf->member == MK_METHOD && cf->fn && cf->fn->weak))
        continue;
      at = cf->initListTok ? cf->initListTok : cf->bodyTok;
      u32 savedUneval = unevalDepth;
      if (cf->autoRet)
        unevalDepth = 0;
      cxxDefineFunc(cf, cf->initListTok != 0);
      unevalDepth = savedUneval;
    }
    cxxDefinePending(d);
    at = savedAt;
  }
  curClass = savedCls;
  curAccess = 0;
}

// to the end of a friend declaration that declares nothing here, for d's list
void CParser::cxxFriendName(CStruct* d) {
  Sym s = 0;
  for (u32 nest = 0; at < toks.n && k() != T_SEMI && k() != T_LBRACE && (nest || k() != T_LPAREN); at++)
    if (k() == T_LT)
      nest++;
    else if (nest && (k() == T_GT || k() == T_SHR))
      nest -= k() == T_SHR && nest > 1 ? 2 : 1;
    else if (k() == T_IDENT && !nest)
      s = peek().s;
  while (at < toks.n && k() != T_SEMI && k() != T_LBRACE)
    at++;
  if (!s)
    return;
  d->friends.push(s);
  if (Ent* e = cxxLookupName(s); e && e->k == Ent::Typedef && e->ty && e->ty->plain()->kind == Type::Struct)
    d->friends.push(e->ty->plain()->sd->name);
}

// are the classes around the member cf complete (its body may use all of them)?
bool CParser::cxxClassesDone(const CxxFunc* cf) {
  CStruct* cls = cf->bodyClass();
  for (CxxScope* sc = cls ? cls->scope : nullptr; sc; sc = sc->parent)
    if (sc->isClass && sc->cls && sc->cls->state != 2)
      return false;
  return true;
}

// the member functions that waited for the classes around them: d, just
// complete, or null at the end of the file. What tries whether d can be formed
// defines only its own
void CParser::cxxDefinePending(const CStruct* d) {
  if (d && cxxInstOpen())
    return;
  CStruct* savedCls = curClass;
  u32 savedAt = at;
  bool all = !d || !cSfinaeJmp;
  for (bool done = true; done && cxxPendingBodies.n;) {
    Vec<CxxFunc*> batch = std::move(cxxPendingBodies);
    cxxPendingBodies.clear();
    done = false;
    for (CxxFunc* cf : batch) {
      if (cf->defined)
        continue;
      CStruct* cls = cf->bodyClass();
      bool own = all;
      for (CxxScope* sc = cls ? cls->scope : nullptr; sc && !own; sc = sc->parent)
        own = sc->cls == d;
      if (!own || !cxxClassesDone(cf)) {
        cxxPendingBodies.push(cf);
        continue;
      }
      cxxDefineBody(cf);
      done = true;
    }
  }
  curClass = savedCls;
  at = savedAt;
}

// an implicit destructor of the complete class d
void CParser::cxxAddDtor(CStruct* d) {
  CxxFunc* dcf = A.make<CxxFunc>();
  dcf->name = d->name;
  dcf->scope = d->scope;
  dcf->owner = d;
  dcf->member = MK_DTOR;
  dcf->retTy = types.tvoid;
  dcf->isImplicit = true;
  dcf->loc = d->loc;
  dcf->mangled = mangleFunc(dcf);
  Vec<Type*> dps;
  dps.push(types.ptr(d->ty));
  Func* df = A.make<Func>();
  df->name = dcf->mangled;
  df->loc = d->loc;
  df->pub = false;
  df->ty = types.fn(types.tvoid, dps);
  df->ret = types.tvoid;
  dcf->fn = df;
  d->dtorFn = dcf;
  d->dtor = df;
  cxxEmitDefaultedFn(d, dcf);
  addFunc(df);
}

// a temporary e that initializes a d is the object itself (C++17's copy elision)
bool CParser::cxxInitFrom(CStruct* d, Expr* objPtr, Expr* e, const Loc& l, Vec<Stmt*>& to, bool isBaseSubobj, Expr* vtt) {
  // with deferred statements (the arguments' destructors) in a block of its own
  Vec<Stmt*> out;
  struct Give {
    CParser& p;
    Vec<Stmt*>&out, &to;
    Loc l;
    ~Give() {
      bool own = false;
      for (Stmt* s : out)
        own |= s->k == SK::Defer;
      if (own) {
        to.push(p.mkS(SK::Block, l));
        to.back()->body = p.A.slice(out);
      } else {
        for (Stmt* s : out)
          to.push(s);
      }
    }
  } give{*this, out, to, l};
  if (e->ty->plain() != d->ty)
    return false;
  if (e->k == EK::StructLit) {
    cxxInitAs(deref(objPtr, l), e, l, out);
    return true;
  }
  auto self = [&]() { return isBaseSubobj ? partOf(deref(objPtr, l)) : deref(objPtr, l); };
  if (e->k == EK::Call && !e->builtin) {
    // the function writes a whole object
    if (isBaseSubobj && d->partTy && (d->copyCtor || d->moveCtor))
      return false;
    out.push(initStore(self(), e));
    return true;
  }
  if (e->k != EK::Block || !e->st || !e->st->body.n || !e->st->tail)
    return false;
  Slice<Stmt*> body = e->st->body;
  if (body[body.n - 1]->k != SK::Expr || !body[body.n - 1]->e)
    return false;
  Expr* v = body[body.n - 1]->e;
  auto construct = [&](Expr* x, Vec<Stmt*>& to) {
    Vec<Expr*> one;
    one.push(x);
    cxxConstruct(d, objPtr, one, l, to, isBaseSubobj, false, vtt);
  };
  if (v->k == EK::Call || v->k == EK::Block || v->k == EK::StructLit) {
    for (u32 k = 0; k + 1 < body.n; k++)
      out.push(body[k]);
    construct(v, out);
    return true;
  }
  TempArgs* t = v->k == EK::Name && v->var ? tempArgs.find(v->var->name) : nullptr;
  if (!t) {
    auto usable = [](const CxxFunc* f) { return f && !f->isDeleted; };
    if ((!v->cXval && !e->cXval) || usable(d->copyCtor) || usable(d->moveCtor))
      return false;
    out.push(initStore(self(), e));
  } else if (t->c) {
    Stmt* ifs = mkS(SK::If, l);
    ifs->e = t->c;
    for (u32 k = 0; k < 2; k++) {
      Vec<Stmt*> ss;
      construct(t->args[k], ss);
      Stmt*& arm = k ? ifs->else_ : ifs->then_;
      arm = mkS(SK::Block, l);
      arm->body = A.slice(ss);
    }
    out.push(ifs);
  } else if (t->init) {
    for (Stmt* s : t->pre)
      out.push(s);
    cxxInitAs(deref(objPtr, l), t->init, l, out);
  } else {
    if (t->zeroed)
      out.push(store(self(), zero(d->ty, l)));
    Vec<Expr*> args;
    for (Expr* a : t->args)
      args.push(a);
    cxxConstruct(d, objPtr, args, l, out, isBaseSubobj, t->braced, vtt, t->ctor);
  }
  return true;
}

void CParser::cxxConstruct(CStruct* d, Expr* objPtr, Vec<Expr*>& args, const Loc& l, Vec<Stmt*>& out,
                           bool isBaseSubobj, bool fromBraced, Expr* vtt, CxxFunc* ctor) {
  if (d->deferredBodyTok && !d->instantiating)
    needComplete(d->ty, l);
  else if (d->tmpl && !complete(d->ty) && !d->instantiating)
    instantiateClassTmpl(d->tmpl, d->tmplArgs, l, false);
  if (!isBaseSubobj)
    cxxCheckAbstract(d->ty, l);
  if (fromBraced && args.n && isInitList(d) && !(args.n == 1 && args[0]->ty->plain() == d->ty)) {
    out.push(initStore(deref(objPtr, l), cxxListExpr(d, args, l, extendInit ? &out : nullptr)));
    return;
  }
  TempsOf temps(*this);
  if (cxxPlain(d)) {
    if (args.n > (d->complexElem ? 2 : 1))
      cError(l, "too many initializers");
    if (args.n == 2) {
      Expr* lit = mk(EK::StructLit, d->ty, l);
      Vec<Expr*> parts;
      for (Expr* a : args)
        parts.push(convert(a, d->complexElem, "initializer"));
      lit->args = A.slice(parts);
      out.push(store(deref(objPtr, l), lit));
    } else if (args.n)
      out.push(store(deref(objPtr, l), cxxDirect(args[0], d->ty)));
    return;
  }
  if (args.n == 1 && cxxInitFrom(d, objPtr, args[0], l, out, isBaseSubobj, vtt))
    return;
  if (fromBraced && d->ctors.n && (args.n || !d->defCtor)) {
    if (CxxFunc* lc = cxxListCtor(d, args, l)) {
      Vec<Expr*> cargs;
      cargs.push(cxxListExpr((CStruct*)lc->params[0].ty->plain()->sd, args, l));
      out.push(exprStmt(cxxCallFunc(cxxInheritCtor(d, lc), objPtr, cargs, l, true, vtt)));
      return;
    }
  }
  if (!args.n) {
    if (fromBraced)
      cxxValueInit(d, objPtr, l, out);
    if (d->defCtor) {
      Vec<Expr*> none;
      out.push(exprStmt(cxxCallFunc(d->defCtor, objPtr, none, l, true, vtt)));
      return;
    }
    if (d->hasUserCtor)
      out.push(exprStmt(cxxCallFunc(cxxInheritCtor(d, cxxResolveCall(d->ctors, d->ctorTmpls, {}, false, args, {}, {}, l, S(d->name))), objPtr, args, l, true, vtt)));
    return;
  }
  if (d->ctors.n || d->ctorTmpls.n) {
    Vec<bool> lv, cs;
    for (Expr* a : args) {
      lv.push(isLval(a));
      cs.push((bool)a->cConst);
    }
    Vec<CxxTmplArg> noExpl;
    if (!ctor)
      ctor = cxxResolveCall(d->ctors, d->ctorTmpls, noExpl, false, args, lv, cs, l, S(d->name), true);
    // a trivial copy is better than all but a T& of an lvalue that is not const
    if (ctor && args.n == 1 && !d->copyCtor && !d->moveCtor && args[0]->ty->plain() == d->ty &&
        !(lv[0] && !cs[0] && ctor->params.n && ctor->params[0].isRef && ctor->params[0].ty->unqual() == d->ty))
      ctor = nullptr;
    if (ctor) {
      // the result of a conversion function is the object
      if (args.n == 1 && (ctor == d->copyCtor || ctor == d->moveCtor) && args[0]->ty->plain() != d->ty &&
          args[0]->ty->plain()->kind == Type::Struct)
        if (Expr* cv = cxxTryConvOp(args[0], d->ty, true, l); cv && cxxInitFrom(d, objPtr, cv, l, out, isBaseSubobj, vtt))
          return;
      if (ctor->owner != d) {
        while (args.n < ctor->params.n)
          args.push(cxxEvalDefaultArg(ctor->params[args.n], ctor, l));
        ctor = cxxInheritCtor(d, ctor);
      }
      out.push(exprStmt(cxxCallFunc(ctor, objPtr, args, l, true, vtt)));
      return;
    }
  }
  auto self = [&]() { return isBaseSubobj ? partOf(deref(objPtr, l)) : deref(objPtr, l); };
  // Fallback: single-arg copy construction of same class (or derived) when no user copy ctor
  if (args.n == 1 && !d->copyCtor && !d->moveCtor) {
    Type* at = args[0]->ty->plain();
    if (at == d->ty) {
      out.push(initStore(self(), rv(args[0])));
      return;
    }
    // from the braces of a T that would be copied
    if (isBraces(args[0]) && !fromBraced && !d->hasUserCtor) {
      TokPos sv = savePos();
      this->at = (u32)args[0]->ival;
      out.push(initStore(self(), rv(cxxBracedExpr(d->ty, args[0]->loc))));
      restorePos(sv);
      return;
    }
    if (at->kind == Type::Struct && isBaseOf(d, (CStruct*)at->sd)) {
      Expr* srcPtr = cxxToBase(addrOf(args[0], types.ptr(at)), d, l);
      out.push(store(self(), deref(srcPtr, l)));
      return;
    }
  }
  if (args.n == 1 && args[0]->ty->plain()->kind == Type::Struct) {
    if (Expr* cv = cxxTryConvOp(args[0], d->ty, true, l)) {
      Vec<Expr*> one;
      one.push(cv);
      cxxConstruct(d, objPtr, one, l, out, isBaseSubobj, fromBraced, vtt);
      return;
    }
  }
  if (fromBraced && !d->hasUserCtor && !d->hasVptr) {
    u32 used = 0;
    cxxAggregate(d, deref(objPtr, l), args, used, l, out);
    if (used < args.n)
      cError(l, "too many initializers");
    return;
  }
  cError(l, "no matching constructor for '%s'", S(d->name));
}

// the members and bases of the aggregate object o of class d from args, from i on [dcl.init.aggr]
void CParser::cxxAggregate(CStruct* d, Expr* o, const Vec<Expr*>& args, u32& i, const Loc& l, Vec<Stmt*>& out) {
  Vec<const Member_*> elems;
  for (const Member_& mb : d->members)
    if (takesInit(mb) && (!d->isUnion || !elems.n))
      elems.push(&mb);
  auto place = [&](const Member_& mb) { return mb.isBase || !mb.name ? field(o, mb.ty, mb.off, l) : memberField(o, mb, l); };
  Var* built = cxxCountBuilt(elems.n, d->ty, l, out);
  u64 done = 0;
  for (const Member_* mb : elems) {
    Expr* p = place(*mb);
    if (i >= args.n && mb->defInitTok) {
      cxxEmitMemberDefInit(*mb, p, out, l);
    } else if (mb->isRef) {
      if (i >= args.n)
        cError(l, "reference member '%s' requires one initializer", S(mb->name));
      out.push(store(p, cxxBindRef(args[i++], mb->ty, mb->isConst, out, l, mb->isRvalRef)));
    } else {
      cxxElement(p, mb->ty->unqual(), mb->isBase, args, i, l, out);
    }
    if (mb != elems.back() && !mb->isRef)
      cxxBuilt(built, done++, p, l, out);
  }
  if (built)
    out.push(store(nameOf(built, l), num(0, tuintptr(), l)));
}

// one element: its own argument, or several where the braces around them are omitted
void CParser::cxxElement(Expr* p, Type* t, bool base, const Vec<Expr*>& args, u32& i, const Loc& l, Vec<Stmt*>& out) {
  Expr* a = i < args.n ? args[i] : nullptr;
  bool braces = a && isBraces(a);
  CStruct* cs = t->kind == Type::Struct && !findMemberPtr(t) ? (CStruct*)t->sd : nullptr;
  if (!a && !cs) {
    if (cxxByCtor(t))
      cxxConstructMember(t, p, out, l);
    else
      cxxInitAs(p, zero(t, l), l, out);
    return;
  }
  // (a string is an array for one of characters only)
  Type* from = a ? a->ty->plain() : nullptr;
  bool whole = from && from->kind == Type::Array && t->kind == Type::Array &&
               (from->elem->plain() == t->elem->plain() ||
                (from->elem->isNum() && t->elem->isNum() && from->elem->size() == t->elem->size()));
  if (a && !braces && t->kind == Type::Array && !whole) {
    u64 k = 0;
    for (; k < t->len && i < args.n; k++)
      cxxElement(index(p, num(k, tuintptr(), l), l), t->elem->unqual(), false, args, i, l, out);
    if (k < t->len) {
      Type* rest = types.array(t->elem, t->len - k);
      p = deref(retype(addrOf(index(p, num(k, tuintptr(), l), l), types.ptr(t->elem)), types.ptr(rest)), l);
      cxxElement(p, rest, false, args, i, l, out);
    }
    return;
  }
  if (a && !braces && cs && !cs->hasUserCtor && !cs->hasVptr && !isInitList(cs)) {
    needComplete(t, l);
    CxxParam to;
    to.ty = t;
    if (!cxxConvSeq(a, isLval(a), a->cConst, to).kind) {
      cxxAggregate(cs, p, args, i, l, out);
      return;
    }
  }
  i += a != nullptr;
  TokPos sv = savePos();
  if (braces)
    at = (u32)a->ival;
  if (cs) {
    Vec<Expr*> one;
    if (braces) {
      expect(T_LBRACE);
      cxxParseArgList(one, nullptr, nullptr, T_RBRACE);
      expect(T_RBRACE);
    } else if (a) {
      one.push(a);
    }
    cxxConstruct(cs, addrOf(p, types.ptr(t)), one, l, out, base, braces || !a);
  } else if (braces && t->kind == Type::Array) {
    cxxInitAs(p, initializer(t, l, &out), l, out);
  } else if (t->kind == Type::Array) {
    std::string_view s;
    if (a->k == EK::Str && a->ty->plain()->elem->size() == 1)
      s = std::string_view(S(a->sym), strtab.len(a->sym));
    if (!s.data() || t->elem->size() != 1 || s.size() > t->len)
      cError(l, "invalid initializer for %s", tn(t));
    Expr* lit = mk(EK::ArrayLit, t, l);
    Vec<Expr*> cs;
    for (char c : s)
      cs.push(num((u8)c, t->elem->unqual(), l));
    if (s.size() < t->len)
      cs.push(num(0, t->elem->unqual(), l));
    lit->args = A.slice(cs);
    cxxInitAs(p, lit, l, out);
  } else {
    out.push(store(p, braces ? cxxBracedExpr(t, l) : cxxDirect(a, t)));
  }
  if (braces)
    restorePos(sv);
}

void CParser::cxxConstructMember(Type* t, Expr* fld, Vec<Stmt*>& ss, const Loc& l) {
  if (t->kind == Type::Struct) {
    CStruct* ms = cxxClassOf(t);
    if (cxxHasInit(ms)) {
      Vec<Expr*> none;
      cxxConstruct(ms, addrOf(fld, types.ptr(ms->ty)), none, l, ss, t->sd->partOf);
    }
    return;
  }
  if (t->kind == Type::Array && cxxNeedsMemberCtor(t)) {
    Type* et = t->elem->plain();
    Vec<Stmt*> bs;
    Var* n = cxxUndo(fld, l, bs);
    bool undo = n;
    if (t->len <= 8) {
      for (u64 i = 0; i < t->len; i++) {
        cxxConstructMember(et, index(fld, num(i, tuintptr(), l), l), bs, l);
        if (undo)
          bs.push(store(nameOf(n, l), num(i + 1 < t->len ? i + 1 : 0, tuintptr(), l)));
      }
    } else {
      if (!undo) {
        n = newVar(strtab.internf("__mi_%u", statics++), tuintptr(), l);
        bs.push(let(n, num(0, tuintptr(), l), l));
      }
      Vec<Stmt*> body;
      cxxConstructMember(et, index(fld, nameOf(n, l), l), body, l);
      bs.push(countUp(n, num(t->len, tuintptr(), l), body, l));
      if (undo)
        bs.push(store(nameOf(n, l), num(0, tuintptr(), l)));
    }
    ss.push(mkS(SK::Block, l));
    ss.back()->body = A.slice(bs);
  }
}

void CParser::cxxDestructMember(Type* t, Expr* fld, Vec<Stmt*>& ss, const Loc& l) {
  if (t->kind == Type::Struct) {
    CStruct* ms = cxxClassOf(t);
    if (ms->dtorFn)
      ss.push(cxxDestruct(ms, addrOf(fld, types.ptr(ms->ty)), l, false));
    return;
  }
  if (t->kind == Type::Array && cxxNeedsMemberDtor(t)) {
    Type* et = t->elem->plain();
    if (t->len <= 8) {
      for (u64 i = t->len; i-- > 0;)
        cxxDestructMember(et, index(fld, num(i, tuintptr(), l), l), ss, l);
    } else {
      Var* iv = newVar(strtab.internf("__mdi_%u", statics++), tuintptr(), l);
      ss.push(let(iv, num(t->len, tuintptr(), l), l));
      Vec<Stmt*> body;
      body.push(store(nameOf(iv, l), mkBin(T_MINUS, nameOf(iv, l), num(1, tuintptr(), l), tuintptr(), l)));
      cxxDestructMember(et, index(fld, nameOf(iv, l), l), body, l);
      Stmt* b = mkS(SK::Block, l);
      b->body = A.slice(body);
      Stmt* wh = mkS(SK::While, l);
      wh->e = mkBin(T_GT, nameOf(iv, l), num(0, tuintptr(), l), types.tbool, l);
      wh->then_ = b;
      ss.push(wh);
    }
  }
}

// the named object v from args: what an initializer_list refers to lives as long
void CParser::cxxConstructVar(Var* v, Vec<Expr*>& args, const Loc& l, Vec<Stmt*>& out, bool braced, bool copy) {
  CStruct* cs = (CStruct*)v->ty->plain()->sd;
  TempsOf temps(*this, true, v->global);
  Expr* p = addrOf(nameOf(v, l), types.ptr(cs->ty));
  if (copy)
    cxxCopyConstruct(cs, p, args[0], l, out);
  else
    cxxConstruct(cs, p, args, l, out, false, braced);
}

// std::initializer_list of the type of args
CStruct* CParser::cxxListClass(const Vec<Expr*>& args, const Loc& l) {
  if (!args.n)
    cError(l, "cannot deduce the type of an empty initializer list");
  Vec<CxxTmplArg> targs;
  CxxTmplArg a;
  a.isType = true;
  a.ty = rv(args[0])->ty->unqual();
  targs.push(a);
  CStruct* c = cxxStdInst("initializer_list", targs, l);
  if (!c)
    cError(l, "an initializer list needs <initializer_list>");
  return c;
}

// the elements of an initializer_list<ety>, constructed in out
Var* CParser::cxxListArray(Type* ety, const Vec<Expr*>& args, const Loc& l, Vec<Stmt*>& out) {
  Type* aty = types.array(ety, args.n);
  Var* arr = staticTemps ? global(strtab.internf("__ilist_%u", statics++), aty, l) : newVar(strtab.internf("__ilist_%u", statics++), aty, l);
  arr->mem = true;
  if (staticTemps)
    addGlobal(arr, nullptr);
  else
    out.push(let(arr, nullptr, l));
  Vec<Stmt*> init;
  Var* built = cxxUndo(nameOf(arr, l), l, init);
  for (u32 i = 0; i < args.n; i++) {
    Expr *el = index(nameOf(arr, l), num(i, types.ti64, l), l), *a = args[i];
    bool braces = isBraces(a);
    TokPos sv = savePos();
    if (braces)
      at = (u32)a->ival;
    if (ety->kind == Type::Struct) {
      Vec<Expr*> one;
      if (braces) {
        expect(T_LBRACE);
        cxxParseArgList(one, nullptr, nullptr, T_RBRACE);
        expect(T_RBRACE);
      } else {
        one.push(a);
      }
      cxxConstruct((CStruct*)ety->sd, addrOf(el, types.ptr(ety)), one, a->loc, init, false, braces);
    } else {
      init.push(store(el, convert(braces ? cxxBracedExpr(ety, a->loc) : a, ety, "initializer_list element")));
    }
    if (braces)
      restorePos(sv);
    if (built)
      init.push(store(nameOf(built, l), num(i + 1 < args.n ? i + 1 : 0, tuintptr(), l)));
  }
  if (built) {
    out.push(mkS(SK::Block, l));
    out.back()->body = A.slice(init);
    out.back()->joined = true;
  } else {
    for (Stmt* s : init)
      out.push(s);
  }
  return arr;
}

// an initializer_list il of args: the elements live in the scope of keep or
// to the end of the full expression
Expr* CParser::cxxListExpr(CStruct* il, const Vec<Expr*>& args, const Loc& l, Vec<Stmt*>* keep) {
  needComplete(il->ty, l);
  Type *ety = il->tmplArgs[0].ty->unqual(), *pty = types.ptr(ety);
  Vec<Stmt*> ss;
  Expr* first = mk(EK::Null, pty, l);
  if (args.n) {
    needComplete(ety, l);
    Vec<Stmt*>& to = keep ? *keep : ss;
    TempsOf temps(*this, false, keep && staticTemps);
    Var* arr = cxxListArray(ety, args, l, to);
    if (staticTemps)
      cxxAtExit(arr, l, to);
    else if (keep)
      cxxDeferDestroy(arr, l, to);
    first = addrOf(nameOf(arr, l), pty);
    if (!keep && cxxNeedsMemberDtor(ety)) {
      // a class around the array is the temporary to destroy
      CStruct* w = A.make<CStruct>();
      w->name = strtab.internf("__ilist_%u", statics++);
      w->loc = l;
      w->ty = types.A.make<Type>();
      w->ty->kind = Type::Struct;
      w->ty->sd = w;
      w->scope = A.make<CxxScope>();
      w->scope->name = w->name;
      w->scope->isClass = true;
      w->scope->cls = w;
      w->scope->parent = curNs;
      Member_ mb;
      mb.name = w->name;
      mb.loc = l;
      mb.ty = arr->ty;
      w->members.push(mb);
      layoutStruct(w, false);
      w->state = 2;
      cxxAddDtor(w);
      arr->ty = w->ty;
      ss[0]->var = arr;
      first = retype(addrOf(seq(ss, nameOf(arr, l)), types.ptr(w->ty)), pty);
      ss.clear();
    }
  }
  Expr* lit = mk(EK::StructLit, il->ty, l);
  Vec<Expr*> fs;
  fs.push(first);
  fs.push(num(args.n, il->fields[1].ty, l));
  lit->args = A.slice(fs);
  Expr* e = lit;
  if (ss.n)
    e = seq(ss, lit);
  e->cXval = true;
  return e;
}

// v is destroyed at the end of its scope
void CParser::cxxDeferDestroy(Var* v, const Loc& l, Vec<Stmt*>& out) {
  if (v->ty->plain()->kind == Type::Struct && v->align <= v->ty->align() && !v->ty->anyVol())
    named.push(Named{fn, v, depth, false});
  if (!cxxNeedsMemberDtor(v->ty->plain()))
    return;
  Vec<Stmt*> ss;
  cxxDestructMember(v->ty->plain(), nameOf(v, l), ss, l);
  Stmt* def = mkS(SK::Defer, l);
  def->then_ = mkS(SK::Block, l);
  def->then_->body = A.slice(ss);
  def->then_->var = v;
  out.push(def);
}

// a return of the local v (copy constructs the result), or of something else (null)
void CParser::namedReturn(Var* v, Stmt* copy, Stmt* ret) {
  for (Named& n : named)
    n.other |= n.fn == fn && n.v != v;
  if (v)
    namedRets.push(NamedRet{copy, ret, v});
}

// the end of the current scope
void CParser::endNamed() {
  u32 w = 0;
  for (const Named& n : named) {
    if (n.fn != fn || n.depth < depth) {
      named[w++] = n;
      continue;
    }
    u32 rw = 0;
    for (const NamedRet& r : namedRets) {
      if (r.v != n.v) {
        namedRets[rw++] = r;
      } else if (!n.other) {
        n.v->inRet = true;
        r.ret->lhs = nameOf(n.v, r.ret->loc);
        r.copy->body = {};
      }
    }
    namedRets.resize(rw);
  }
  named.resize(w);
}

// where the type i tokens ahead ends, one that T(...) can name (0: none)
u32 CParser::cxxCastType(u32 i) {
  u32 n = 0;
  if (cxxLookupTypeAt(i, &n))
    return n;
  if ((key(i) == K_decltype || key(i) == K___decltype || key(i) == K___typeof__) && k(i + 1) == T_LPAREN)
    return skipGroup(at + i + 1) - at;
  return isSimpleType(key(i)) ? i + 1 : 0;
}

// a type of one keyword, which T(...) can name
bool CParser::isSimpleType(u8 w) {
  switch (w) {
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
  case K___int128:
  case K___int128_t:
  case K___uint128_t:
  case K__Float16:
  case K__Float128:
  case K___float128:
  case K_float:
  case K_double:
  case K_void: return true;
  default: return false;
  }
}

// a temporary T(...) or T{...} i tokens ahead, not a parameter: T(x), T(*p), T()
bool CParser::cxxTempAt(u32 i) {
  u32 n = cxxCastType(i);
  if (!n)
    return false;
  u8 c = k(n + 1);
  CxxScope* cls = nullptr;
  u32 mp = 0;  // T (C::*
  return k(n) == T_LBRACE || (k(n) == T_LPAREN && c != T_RPAREN && c != T_STAR && c != T_AMP && c != T_ANDAND &&
                              c != T_ELLIPSIS && !isType(n + 1) && !(c == T_IDENT && k(n + 2) == T_RPAREN) &&
                              !(peekScopePrefix(n + 1, cls, mp) && k(mp) == T_STAR));
}

// an element or member e of an initializer that is not given but has a constructor
bool CParser::cxxOmitted(Type* t, Expr* e) {
  if (e && e->k == EK::StructLit) {
    if (e->names.n)
      return false;
    for (Expr* a : e->args)
      if (a)
        return false;
  }
  return (!e || e->k == EK::StructLit) && cxxNeedsMemberCtor(t->plain());
}
bool CParser::cxxOmits(Expr* e) {
  if (!e || (e->k != EK::ArrayLit && e->k != EK::StructLit))
    return false;
  Type* t = e->ty->plain();
  if (cxxOmitted(t, e) || (e->k == EK::StructLit && e->names.n))
    return true;
  if (t->kind == Type::Array && e->args.n < t->len && cxxOmitted(t->elem, nullptr))
    return true;
  for (u32 k = 0; k < e->args.n; k++)
    if (cxxOmitted(t->kind == Type::Array ? t->elem : t->sd->fields[k].ty, e->args[k]) || cxxOmits(e->args[k]))
      return true;
  return false;
}

// a variable for how many parts of a new object are constructed: an exception
// destroys these (parts: how, null not at all), 0 ends that
Var* CParser::cxxUndoParts(const Vec<Stmt*>& parts, SK k, const Loc& l, Vec<Stmt*>& out, Var* n) {
  Vec<Stmt*> undo;
  if (!n)
    n = newVar(strtab.internf("__built_%u", statics++), tuintptr(), l);
  for (u32 i = parts.n; i-- > 0;)
    if (parts[i]) {
      Stmt* s = mkS(k, l);
      s->e = mkBin(T_GT, nameOf(n, l), num(i, tuintptr(), l), types.tbool, l);
      s->then_ = parts[i];
      undo.push(s);
    }
  if (!m.emitEhFrame || !undo.n)
    return nullptr;
  out.push(let(n, num(0, tuintptr(), l), l));
  Stmt* def = mkS(SK::Defer, l);
  def->then_ = mkS(SK::Block, l);
  def->then_->body = A.slice(undo);
  out.push(def);
  return n;
}
// the same for the elements of the array dst; null: not needed
Var* CParser::cxxUndo(Expr* dst, const Loc& l, Vec<Stmt*>& out) {
  Type* t = dst->ty->plain();
  if (!m.emitEhFrame || !cxxByCtor(t) || t->len < 2 || !cxxNeedsMemberDtor(t))
    return nullptr;
  Var* n = newVar(strtab.internf("__built_%u", statics++), tuintptr(), l);
  Vec<Stmt*> ss, parts;
  ss.push(store(nameOf(n, l), mkBin(T_MINUS, nameOf(n, l), num(1, tuintptr(), l), tuintptr(), l)));
  cxxDestructMember(t->elem->plain(), index(dst, nameOf(n, l), l), ss, l);
  parts.push(mkS(SK::Block, l));
  parts[0]->body = A.slice(ss);
  return cxxUndoParts(parts, SK::While, l, out, n);
}
// how many members of a new object are constructed: each is destroyed on its
// own (cxxBuilt), before the temporaries of its initializer; null: not needed
Var* CParser::cxxCountBuilt(u32 members, Type* t, const Loc& l, Vec<Stmt*>& out) {
  if (!m.emitEhFrame || members < 2 || t->sd->isUnion || !cxxNeedsMemberDtor(t))
    return nullptr;
  Var* n = newVar(strtab.internf("__built_%u", statics++), tuintptr(), l);
  out.push(let(n, num(0, tuintptr(), l), l));
  return n;
}
// member k, p, is constructed: an exception destroys it until n is 0, and then
// what its initializer 'from' made for a reference
void CParser::cxxBuilt(Var* n, u64 k, Expr* p, const Loc& l, Vec<Stmt*>& out, const Expr* from) {
  if (!n)
    return;
  out.push(store(nameOf(n, l), num(k + 1, tuintptr(), l)));
  Type* t = p->ty->plain();
  Vec<Stmt*> ss;
  if (cxxNeedsMemberDtor(t))
    cxxDestructMember(t, p, ss, l);
  for (const auto& kept : keptBy)
    if (from && kept.first == from)
      ss.push(kept.second);
  if (!ss.n)
    return;
  Stmt *def = mkS(SK::Defer, l), *undo = mkS(SK::If, l);
  undo->e = mkBin(T_GT, nameOf(n, l), num(k, tuintptr(), l), types.tbool, l);
  undo->then_ = mkS(SK::Block, l);
  undo->then_->body = A.slice(ss);
  def->then_ = undo;
  out.push(def);
}

// the new object dst from the initializer e: classes by their constructors
void CParser::cxxInitAs(Expr* dst, Expr* e, const Loc& l, Vec<Stmt*>& to) {
  Vec<Stmt*> out;
  Type* t = dst->ty->plain();
  bool lit = e->k == EK::ArrayLit || e->k == EK::StructLit;
  auto plain = [&](Expr* d, Expr* x) {
    out.push(x->k == EK::ArrayLit || x->k == EK::StructLit ? initStore(d, x) : store(d, x));
  };
  if (!cxxByCtor(t)) {
    plain(dst, e);
    for (Stmt* s : out)
      to.push(s);
    return;
  }
  Var* built = nullptr;
  auto part = [&](Expr* d, Expr* x, u64 k) {
    if (cxxOmitted(d->ty, x)) {
      Type* one = d->ty->plain();
      while (one->kind == Type::Array)
        one = one->elem->plain();
      if (cxxZeroed(cxxClassOf(one)))
        plain(d, zero(d->ty, l));
      cxxConstructMember(d->ty->plain(), d, out, l);
    } else if (x)
      cxxInitAs(d, x, l, out);
    else
      plain(d, zero(d->ty, l));
    if (t->kind == Type::Struct)
      cxxBuilt(built, k, d, l, out, x);
    else if (built)
      out.push(store(nameOf(built, l), num(k + 1, tuintptr(), l)));
  };
  if (lit && cxxOmitted(t, e)) {
    part(dst, e, 0);
  } else if (e->k == EK::ArrayLit) {
    u64 n = e->args.n;
    built = cxxUndo(dst, l, out);
    while (n && cxxOmitted(t->elem, e->args[(u32)n - 1]))
      n--;
    for (u64 k = 0; k < n; k++)
      part(index(dst, num(k, tuintptr(), l), l), e->args[(u32)k], k);
    if (n < t->len) {
      Type* rest = types.array(t->elem, t->len - n);
      part(deref(retype(addrOf(index(dst, num(n, tuintptr(), l), l), types.ptr(t->elem)), types.ptr(rest)), l), nullptr, t->len - 1);
    }
  } else if (e->k == EK::StructLit && !cxxClassOf(t)->hasUserCtor) {
    StructDecl* cs = t->sd;
    built = cxxCountBuilt(cs->fields.n, t, l, out);
    // the members with default initializers that use the object in their places
    SaveVal<Var*> obj(thisVar, e->names.n ? newVar(0, types.ptr(t), l) : thisVar);
    SaveVal<CStruct*> cls(curClass, e->names.n ? cxxClassOf(t) : curClass);
    if (e->names.n)
      out.push(let(thisVar, addrOf(dst, thisVar->ty), l));
    u32 n = 0;
    auto own = [&] {
      const Member_& m = curClass->members[e->names[n++]];
      cxxEmitMemberDefInit(m, memberField(dst, m, l), out, l);
    };
    for (u32 k = 0; k < e->args.n; k++) {
      // (bit-fields behind the zeros of all they are stored with)
      while (n < e->names.n && curClass->members[e->names[n]].field < 0 && curClass->members[e->names[n]].runHi <= cs->fields[k].off)
        own();
      if (n < e->names.n && curClass->members[e->names[n]].field == (i32)k) {
        own();
        cxxBuilt(built, k, field(dst, cs->fields[k].ty, cs->fields[k].off, l), l, out);
      } else if (e->args[k] || !cs->isUnion) {
        part(field(dst, cs->fields[k].ty, cs->fields[k].off, l), e->args[k], k);
      }
    }
    while (n < e->names.n)
      own();
  } else if (t->kind == Type::Array && (isLval(e) || e->cXval)) {
    Var* src = newVar(strtab.internf("__src_%u", statics++), types.ptr(t), l);
    out.push(let(src, addrOf(e, types.ptr(t)), l));
    cxxEmitCopyOrMoveOne(t, dst, deref(nameOf(src, l), l), e->cXval, false, out, l);
  } else if (lit || t->kind != Type::Struct) {
    out.push(initStore(dst, e));
  } else {
    Vec<Expr*> args;
    args.push(e);
    CStruct* d = cxxClassOf(t);
    cxxConstruct(d, addrOf(dst, types.ptr(d->ty)), args, l, out);
  }
  if (!built) {
    for (Stmt* s : out)
      to.push(s);
    return;
  }
  out.push(store(nameOf(built, l), num(0, tuintptr(), l)));
  to.push(mkS(SK::Block, l));
  to.back()->body = A.slice(out);
  to.back()->joined = true;
}

// T x(...): do the parentheses, i tokens ahead their first, hold arguments?
// Each parameter would be a declaration
bool CParser::cxxArgsAt(u32 i) {
  for (;; i++) {
    if (k(i) == T_RPAREN || k(i) == T_ELLIPSIS || (k(i) == T_LBRACK && k(i + 1) == T_LBRACK) || key(i) == K___attribute__)
      return false;
    // an expansion is what its first element is, without one what its packs are
    const u32 s = at + i, e = cxxFindTop(T_COMMA, s, toks.n), dots = cxxPackEnd(s, e);
    if (Packs packs; dots && cxxPacksIn(s, dots, packs)) {
      const u32 mark = cxxEnterElem(packs, 0, toks[s].loc);
      bool type = !packs.n || (isType(i) && !cxxTempAt(i));
      for (u32 p = 0; !packs.n && p < packs.names.n; p++)
        type &= packs.names[p].second->k == Ent::Pack;
      leave(mark);
      i = e - at;
      if (!type || k(i) != T_COMMA)
        return !type;
      continue;
    }
    if (!isType(i) || cxxTempAt(i))
      return true;
    const u32 n0 = cxxCastType(i);
    if (n0 && k(n0) != T_LPAREN)
      return false;
    // T(x) and more than a declarator
    if (u32 n = n0) {
      u32 d = 0;
      do
        d += k(n) == T_LPAREN ? 1 : k(n) == T_RPAREN ? ~0u
                                                     : 0;
      while (k(++n) != T_EOF && d);
      if (k(n) != T_COMMA && k(n) != T_RPAREN && k(n) != T_ASSIGN && k(n) != T_LPAREN && k(n) != T_LBRACK)
        return true;
    }
    for (u32 d = 0; d || (k(i) != T_COMMA && k(i) != T_RPAREN); i++) {
      if (k(i) == T_EOF || (!d && k(i) == T_ASSIGN))
        return false;
      if (k(i) == T_LPAREN || k(i) == T_LBRACK || k(i) == T_LBRACE)
        d++;
      else if (k(i) == T_RPAREN || k(i) == T_RBRACK || k(i) == T_RBRACE)
        d--;
      else if (k(i) == T_LT)
        i = skipAngleBrackets(at + i) - at - 1;
    }
    if (k(i) == T_RPAREN)
      return false;
  }
}

// T(x) or T{x}, i tokens ahead, is a value, not T with an abstract declarator
bool CParser::cxxValueAt(u32 i) {
  u32 n = cxxCastType(i), star = 0;
  CxxScope* cls = nullptr;
  if (!n || k(n) != T_LPAREN)
    return n && k(n) == T_LBRACE;
  if (k(n + 1) == T_STAR || k(n + 1) == T_AMP || k(n + 1) == T_ANDAND || (peekScopePrefix(n + 1, cls, star) && k(star) == T_STAR))
    return false;
  return k(n + 1) == T_RPAREN || cxxArgsAt(n + 1);
}

// v = init while the program runs, after the statements init needs
void CParser::cxxDynInit(Var* v, Expr* init, const Vec<Stmt*>& pre, Vec<Stmt*>& out) {
  for (Stmt* s : pre)
    out.push(s);
  cxxInitAs(nameOf(v, v->loc), init, v->loc, out);
}

Func* CParser::cxxSynthFunc(const char* name, const Loc& l) {
  Func* f = A.make<Func>();
  f->name = strtab.internf("%s_%u", name, statics++);
  f->loc = l;
  f->pub = false;
  Vec<Type*> none;
  f->ty = types.fn(types.tvoid, none);
  f->ret = types.tvoid;
  f->checked = true;
  addFunc(f);
  return f;
}

// v, a constructed object of static storage duration, is destroyed at exit:
// a record of the function that does it goes on a list, which any number of
// objects share (their function-local ones are constructed in any order)
void CParser::cxxAtExit(Var* v, const Loc& l, Vec<Stmt*>& out) {
  if (!cxxNeedsMemberDtor(v->ty->plain()))
    return;
  v->mut = true;
  Type *pu8 = types.ptr(types.tu8), *recTy = types.array(pu8, 2);
  if (!v->tls && !exits) {
    exits = global(strtab.intern("__rivr_exits"), pu8, l);
    exits->pub = exits->weak = exits->hidden = true;
    addGlobal(exits, nullptr);
  }
  Func *f = cxxSynthFunc("__cxx_destroy", l), *savedFn = fn;
  fn = f;
  Vec<Stmt*> ss;
  cxxDestructMember(v->ty->plain(), nameOf(v, l), ss, l);
  f->body = mkS(SK::Block, l);
  f->body->body = A.slice(ss);
  fn = savedFn;
  if (v->tls) {
    // (null as the library: the run-time finds it by an address in it)
    Func* reg = cxxEhFn("__cxa_thread_atexit", types.ti32, {pu8, pu8, pu8}, l, true);
    Expr* call = mk(EK::Call, types.ti32, l);
    call->fn = reg;
    Vec<Expr*> args;
    args.push(fnAddr(f, pu8, l));
    args.push(num(0, pu8, l));
    args.push(fnAddr(f, pu8, l));
    call->args = A.slice(args);
    out.push(exprStmt(call));
    return;
  }
  Var* rec = global(strtab.internf("__exit_%u", statics++), recTy, l);
  addGlobal(rec, nullptr);
  Expr* fa = mk(EK::Addr, f->ty, l);
  fa->fn = f;
  out.push(store(index(nameOf(rec, l), num(0, tuintptr(), l), l), nameOf(exits, l)));
  out.push(store(index(nameOf(rec, l), num(1, tuintptr(), l), l), retype(fa, pu8)));
  out.push(store(nameOf(exits, l), retype(addrOf(nameOf(rec, l), types.ptr(recTy)), pu8)));
}

bool CParser::cxxHasMutable(const Type* t) {
  while (t->kind == Type::Array)
    t = t->elem;
  bool r = false;
  if (t->kind == Type::Struct && t->sd)
    for (const Member_& m : ((const CStruct*)t->sd)->members)
      r |= m.isMutable || (!m.isRef && cxxHasMutable(m.ty->plain()));
  return r;
}

Stmt* CParser::cxxCallOf(Func* f, const Loc& l) {
  Expr* call = mk(EK::Call, f->ret, l);
  call->fn = f;
  return exprStmt(call);
}

// the initializations since 'from' as a function of its own
Func* CParser::cxxTakeInits(u32 from, u32 vars, const Loc& l) {
  Func* f = cxxSynthFunc("__cxx_init", l);
  for (u32 k = vars; k < cxxGlobalInitVars.n; k++) {
    cxxGlobalInitVars[k]->id = f->vars.n;
    f->vars.push(cxxGlobalInitVars[k]);
  }
  cxxGlobalInitVars.resize(vars);
  Vec<Stmt*> ss;
  for (u32 k = from; k < cxxGlobalInits.n; k++)
    ss.push(cxxGlobalInits[k]);
  f->body = mkS(SK::Block, l);
  f->body->body = A.slice(ss);
  cxxGlobalInits.resize(from);
  return f;
}

void CParser::cxxConstGlobal(Var* v, Extern* x, u32 from, u32 vars) {
  // (static data is the initializer already, an object without data has none)
  if ((from == cxxGlobalInits.n && (v->ty->plain()->kind != Type::Struct || !((CStruct*)v->ty->plain()->sd)->isEmptyClass)) ||
      !cxxConstVar(v, cxxGlobalInits, from))
    return;
  if (x) {
    x->init = v->value;
    x->defined = true;
  }
  cxxGlobalInits.resize(from);
  cxxGlobalInitVars.resize(vars);
}

// the initialization of v since 'from' as a function, which the compiler may
// run (comp/evalinit.cc)
void CParser::cxxInitFn(Var* v, u32 from, u32 vars, bool cnst, const Loc& l) {
  if (cxxGlobalInits.n == from || v->weak || v->tls)
    return;
  Func* f = cxxTakeInits(from, vars, l);
  cxxGlobalInits.push(cxxCallOf(f, l));
  const bool ro = cnst && !cxxHasMutable(v->ty->plain());
  m.staticInits.push(Module::StaticInit{f, v, ro, ro && !cxxNeedsMemberDtor(v->ty->plain())});
}

// the name of what belongs to v
Sym CParser::cxxVarSym(const char* pfx, const Var* v) {
  std::string_view n = S(v->name);
  return isCxxName(v->name) ? strtab.internf("%s%s", pfx, S(v->name) + 2) : strtab.internf("%s%u%s", pfx, (u32)n.size(), S(v->name));
}

// the initialization since 'from' of v, which several object files may have:
// the first one's is it
void CParser::cxxInitOnce(Var* v, u32 from, const Loc& l) {
  if (!v->weak || cxxGlobalInits.n == from)
    return;
  Var* g = global(cxxVarSym("_ZGV", v), types.tbool, l);
  g->pub = g->weak = true;
  g->tls = v->tls;
  addGlobal(g, nullptr);
  Vec<Stmt*> ss;
  for (u32 k = from; k < cxxGlobalInits.n; k++)
    ss.push(cxxGlobalInits[k]);
  ss.push(store(nameOf(g, l), num(1, types.tbool, l)));
  Stmt* ifs = mkS(SK::If, l);
  ifs->e = unary(T_BANG, nameOf(g, l), l);
  ifs->then_ = mkS(SK::Block, l);
  ifs->then_->body = A.slice(ss);
  cxxGlobalInits.resize(from);
  cxxGlobalInits.push(ifs);
}

// v's since 'from', of a member of a class template, run after those of the
// file and only if something uses it ([temp.inst]/3)
void CParser::cxxInitLate(const Var* v, u32 from) {
  if (!v->ofTmpl || v->tls)
    return;
  for (u32 k = from; k < cxxGlobalInits.n; k++)
    instInits.push(makePair(cxxGlobalInits[k], v));
  cxxGlobalInits.resize(from);
}

void CParser::cxxLateInits() {
  for (const auto& i : instInits)
    if (const Var* v = i.second; !v->pub || v->keep || ext(v->name)->used)
      cxxGlobalInits.push(i.first);
  instInits.clear();
}

// Itanium C++ ABI 2.8: _ZTH<v> constructs what the thread needs, _ZTW<v>, in
// each object that uses v, calls it if there is one and returns v's address
Func* CParser::cxxTlsFunc(const char* pfx, const Var* v, Type* ret) {
  Func* f = A.make<Func>();
  f->name = v->pub ? cxxVarSym(pfx, v) : strtab.internf("%s_%u", pfx, statics++);
  f->loc = v->loc;
  f->pub = v->pub;
  f->ty = types.fn(ret, Vec<Type*>());
  f->ret = ret;
  return f;
}

void CParser::cxxTlsVar(Var* v) {
  if (v->tlsGet)
    return;
  v->tlsGet = cxxTlsFunc("_ZTW", v, types.ptr(v->ty));
  v->tlsGet->weak = v->pub;
  tlsVars.push(TlsVar{v, v->tlsGet, nullptr});
}

Expr* CParser::cxxVarUse(Var* v, const Loc& l) {
  if (!v->tlsGet || unevalDepth)
    return nameOf(v, l);
  addFunc(v->tlsGet);
  Expr* call = mk(EK::Call, v->tlsGet->ret, l);
  call->fn = v->tlsGet;
  return deref(call, l);
}

// v's initialization since 'from' is done by the thread that uses it: with
// those of the file's others, that of a weak one by itself
void CParser::cxxTlsInit(Var* v, u32 from, u32 vars, bool elsewhere, const Loc& l) {
  if (!v->tlsGet || elsewhere)
    return;
  if (cxxGlobalInits.n == from) {
    v->tlsGet = nullptr;
    return;
  }
  Func* f = cxxTakeInits(from, vars, l);
  if (!v->weak) {
    tlsInits.push(cxxCallOf(f, l));
    if (!tlsInitFn)
      tlsInitFn = cxxSynthFunc("__tls_init", l);
    f = tlsInitFn;
  }
  Func* h = cxxTlsFunc("_ZTH", v, types.tvoid);
  h->weak = v->weak;
  h->checked = true;
  h->body = mkS(SK::Block, l);
  Vec<Stmt*> ss;
  ss.push(cxxCallOf(f, l));
  h->body->body = A.slice(ss);
  addFunc(h);
  if (h->pub) {
    Extern* x = ext(h->name);
    x->fn = h;
    x->defined = true;
  }
  for (TlsVar& t : tlsVars)
    if (t.v == v)
      t.init = h;
}

// if (!done) { done = true; the file's initializations }
void CParser::cxxTlsInitBody() {
  Loc l = tlsInitFn->loc;
  Var* g = global(strtab.internf("__tls_guard_%u", statics++), types.tbool, l);
  g->tls = true;
  addGlobal(g, nullptr);
  Stmt* ifs = mkS(SK::If, l);
  ifs->e = unary(T_BANG, nameOf(g, l), l);
  ifs->then_ = mkS(SK::Block, l);
  Vec<Stmt*> ss;
  ss.push(store(nameOf(g, l), num(1, types.tbool, l)));
  for (Stmt* s : tlsInits)
    ss.push(s);
  ifs->then_->body = A.slice(ss);
  tlsInitFn->body = mkS(SK::Block, l);
  ss.clear();
  ss.push(ifs);
  tlsInitFn->body->body = A.slice(ss);
  tlsInitFn = nullptr;
  tlsInits.clear();
}

void CParser::cxxTlsGetBody(const TlsVar& t) {
  Func* f = t.get;
  Loc l = f->loc;
  Vec<Stmt*> ss;
  Func* init = t.init;
  if (!init && t.v->pub) {
    Sym s = cxxVarSym("_ZTH", t.v);
    Extern* x = ext(s);
    const bool here = isDefined(x) || x->elsewhere;
    if (here || object) {
      init = x->fn;
      if (!init) {
        init = cxxTlsFunc("_ZTH", t.v, types.tvoid);
        init->weak = !here;
        addFunc(init);
      }
      Stmt* call = cxxCallOf(init, l);
      if (!here) {
        Stmt* ifs = mkS(SK::If, l);
        ifs->e = isTrue(fnAddr(init, types.ptr(types.tu8), l));
        ifs->then_ = call;
        call = ifs;
      }
      ss.push(call);
    }
  } else if (init) {
    ss.push(cxxCallOf(init, l));
  }
  Stmt* r = mkS(SK::Return, l);
  r->e = addrOf(nameOf(t.v, l), f->ret);
  ss.push(r);
  f->body = mkS(SK::Block, l);
  f->body->body = A.slice(ss);
  f->checked = true;
}

// while exits { r = exits; exits = r[0]; r[1](); }: a destructor may construct more
void CParser::cxxExitHook() {
  Loc l = exits->loc;
  Type* pu8 = types.ptr(types.tu8);
  Func *f = cxxSynthFunc("__cxx_exit", l), *savedFn = fn;
  fn = f;
  Var* r = newVar(strtab.intern("r"), types.ptr(pu8), l);
  auto word = [&](u32 k) { return index(nameOf(r, l), num(k, tuintptr(), l), l); };
  Expr* call = mk(EK::Call, types.tvoid, l);
  call->a = retype(word(1), f->ty);
  Vec<Stmt*> ss;
  ss.push(let(r, retype(nameOf(exits, l), types.ptr(pu8)), l));
  ss.push(store(nameOf(exits, l), word(0)));
  ss.push(exprStmt(call));
  Stmt* wh = mkS(SK::While, l);
  wh->e = mkBin(T_NE, nameOf(exits, l), num(0, pu8, l), types.tbool, l);
  wh->then_ = mkS(SK::Block, l);
  wh->then_->body = A.slice(ss);
  ss.clear();
  ss.push(wh);
  f->body = mkS(SK::Block, l);
  f->body->body = A.slice(ss);
  fn = savedFn;
  addHooks(f, 2, l);
}

void CParser::mangleTmplArgOne(StrBuf& b, const CxxTmplArg& a, MangleSubs* subs) const {
  if (a.isPack) {
    b.put('J');
    if (a.packElems)
      for (const CxxTmplArg& e : *a.packElems)
        mangleTmplArgOne(b, e, subs);
    b.put('E');
  } else if (a.isType) {
    if (a.tmplEnt) {
      bool alias = a.tmplEnt->k == Ent::AliasTmpl;
      Sym tn = alias ? a.tmplEnt->atmpl->name : a.tmplEnt->ctmpl->name;
      CxxScope* in = alias ? a.tmplEnt->atmpl->scope : a.tmplEnt->ctmpl->scope;
      bool nested = in && in != globalNs && !mangleIsDirectStd(in);
      StrBuf nb;
      mangleTmplName(nb, in, tn, subs, alias ? 0 : a.tmplEnt->ctmpl->uniq);
      nested &= nb.c_str()[0] != 'S' || nb.c_str()[1] == 't';
      if (nested)
        b.put('N');
      b.put(nb.c_str());
      if (nested)
        b.put('E');
      return;
    }
    mangleType(b, full(a.ty, a.cnst, a.isRef, a.isRvalRef), subs);
  } else if (a.valTy == tdep) {
    b.put('X').put(S(depVals[(u32)a.val])).put('E');
  } else if (a.obj) {
    std::string_view n = S(a.obj->var ? a.obj->var->name : a.obj->fn->name);
    b.put(a.refTo ? "L" : "XadL");
    if (n.substr(0, 2) != "_Z") {
      b.put("_Z");
      mangleNamePart(b, n);
    } else if (a.cf && subs) {
      mangleFuncTo(b, a.cf, '1', *subs);
    } else {
      b.put(n);
    }
    b.put(a.refTo ? "E" : "EE");
  } else {
    b.put('L');
    Type* vt = a.valTy ? a.valTy : types.ti32;
    mangleType(b, vt->unqual(), subs);
    if (a.val < 0 && vt->plain()->sign)
      b.put('n').putU64((u64)(-a.val));
    else
      b.putU64((u64)a.val);
    b.put('E');
  }
}

void CParser::cxxUsing(Vec<Stmt*>* out) {
  Loc l = loc();
  at++;  // consume 'using'
  if (acceptKey(K_namespace)) {
    CxxScope* sc = nullptr;
    u32 nextOff = 0;
    if (peekScopePrefix(0, sc, nextOff))
      at += nextOff;
    Sym nm = ident("a namespace name");
    CxxScope* target = sc ? cxxLookupScopeIn(sc, nm) : cxxLookupScope(nm);
    if (!target)
      cError(l, "unknown namespace '%s'", S(nm));
    expect(T_SEMI);
    if (out)
      blockUsedNs.push(makePair(depth, target));
    else
      curNs->usedNs.push(target);
    return;
  }
  if (acceptKey(K_enum)) {
    CxxScope* esc = nullptr;
    u32 nextOff = 0;
    if (peekScopePrefix(0, esc, nextOff))
      at += nextOff;
    Sym enm = ident("an enum name");
    expect(T_SEMI);
    Ent* te = esc ? cxxLookupInScope(esc, enm, true) : cxxLookupTag(enm);
    if (!te)
      te = esc ? cxxLookupInScope(esc, enm, false) : cxxLookupName(enm);
    CxxScope* enumSc = te && te->ty ? enumScopeOf(te->ty) : nullptr;
    if (!enumSc)
      cError(l, "'%s' is not an enum", S(enm));
    CxxScope* dst = curClass ? curClass->scope : curNs;
    for (const auto& sl : enumSc->entries.tab) {
      if (!sl.key || !sl.val || sl.val->k != Ent::Enum)
        continue;
      Sym s = sl.key - 1;
      if (out) {
        if (names.n <= s)
          names.resize(s + 1);
        undo.push(Undo{s, false, names[s]});
        names[s] = sl.val;
      } else {
        dst->setEnt(s, sl.val);
      }
    }
    return;
  }
  // Type alias: using Alias = Type;
  if (k() == T_IDENT && !key() && (k(1) == T_ASSIGN || key(1) == K___attribute__ || (k(1) == T_LBRACK && k(2) == T_LBRACK))) {
    Sym alias = toks[at++].s;
    attributes();
    expect(T_ASSIGN);
    bool isRef = false, isCnst = false, isRvalRef = false;
    Type* ty = typeName_(nullptr, &isRef, &isCnst, &isRvalRef);
    expect(T_SEMI);
    Ent* td = nullptr;
    if (curClass && !out) {
      td = A.make<Ent>();
      td->k = Ent::Typedef;
      td->ty = ty;
      td->cnst = isCnst;
      td->isRef = isRef;
      td->isRvalRef = isRvalRef;
      td->depth = depth;
      td->loc = l;
      curClass->scope->setEnt(alias, td);
    } else if (!out && curNs != globalNs) {
      td = A.make<Ent>();
      td->k = Ent::Typedef;
      td->ty = ty;
      td->cnst = isCnst;
      td->isRef = isRef;
      td->isRvalRef = isRvalRef;
      td->depth = depth;
      td->loc = l;
      curNs->setEnt(alias, td, declares());
    } else {
      td = bind(alias, Ent::Typedef, ty, l);
      td->cnst = isCnst;
      td->isRef = isRef;
      td->isRvalRef = isRvalRef;
      if (!out)
        cxxRecordScope(alias, td, false);
    }
    return;
  }
  // using [::] scope::name [...], ...;
  do {
    auto one = [&] { cxxUsingName(out, l); };
    if (!cxxExpansion(cxxFindTop(T_COMMA, at, cxxFindTop(T_SEMI, at, toks.n)), one))
      one();
  } while (accept(T_COMMA));
  expect(T_SEMI);
}

void CParser::cxxUsingName(Vec<Stmt*>* out, const Loc& l) {
  acceptKey(K_typename);
  CxxScope* sc = nullptr;
  u32 nextOff = 0;
  if (!peekScopePrefix(0, sc, nextOff))
    cError(l, "expected qualified name in 'using' declaration");
  at += nextOff;
  Sym nm = 0;
  if (key() == K_operator) {
    if (isType(1)) {
      at++;
      typeName_();
      return;
    }
    nm = parseOperatorName();
  } else {
    nm = ident("a name");
  }
  bool isBaseCtor = sc->isClass && sc->cls && sc->cls->name == nm;
  if (!isBaseCtor && sc->isClass && sc->cls) {
    if (Ent* te = cxxLookupName(nm); te && te->k == Ent::Typedef && te->ty && te->ty->plain() == sc->cls->ty)
      isBaseCtor = true;
  }
  if (curClass && isBaseCtor) {
    // C++11 inheriting constructors: using Base::Base;
    CStruct* base = sc->cls;
    for (CxxFunc* bc : base->ctors) {
      if (bc == base->copyCtor || bc == base->moveCtor)
        continue;
      curClass->ctors.push(bc);
      curClass->hasUserCtor = true;
    }
    for (CxxFuncTmpl* bt : base->ctorTmpls) {
      curClass->ctorTmpls.push(bt);
      curClass->hasUserCtor = true;
    }
    return;
  }
  if (curClass && !out)
    curClass->usingNames.push(nm);
  Ent* e = cxxLookupInScope(sc, nm, false);
  Ent* t = cxxLookupInScope(sc, nm, true);
  if (!e && !t && sc == globalNs) {
    e = get(names, nm);
    t = get(tags, nm);
  }
  if (!e && !t) {
    if (sc->isClass && sc->cls) {
      Vec<const Member_*> path;
      if (findMember(sc->cls->ty, nm, path))
        return;
    }
    cError(l, "'%s' not found in scope", S(nm));
  }
  if (out) {
    if (e) {
      if (names.n <= nm)
        names.resize(nm + 1);
      undo.push(Undo{nm, false, names[nm]});
      Ent* le = A.make<Ent>(*e);
      le->depth = depth;
      names[nm] = le;
    }
    if (t) {
      if (tags.n <= nm)
        tags.resize(nm + 1);
      undo.push(Undo{nm, true, tags[nm]});
      tags[nm] = t;
    }
  } else {
    CxxScope* dst = curClass ? curClass->scope : curNs;
    if (e) {
      if (e->k == Ent::Overload) {
        Ent* ov = cxxEnsureOverloadEnt(dst, nm, l);
        if (e->overloads)
          for (CxxFunc* cf : *e->overloads) {
            bool dup = false;
            for (CxxFunc* ex : *ov->overloads)
              dup |= ex == cf || (curClass && ex->owner == curClass && cxxSameSig(ex, cf));
            if (!dup)
              ov->overloads->push(cf);
          }
        if (e->ftmpls) {
          if (!ov->ftmpls)
            ov->ftmpls = A.make<Vec<CxxFuncTmpl*>>();
          for (CxxFuncTmpl* ft : *e->ftmpls) {
            bool dup = false;
            for (CxxFuncTmpl* ex : *ov->ftmpls)
              if (ex == ft)
                dup = true;
            if (!dup)
              ov->ftmpls->push(ft);
          }
        }
      } else {
        if (dst->isClass)
          e = A.make<Ent>(*e);
        dst->setEnt(nm, e);
        if (dst == globalNs) {
          if (names.n <= nm)
            names.resize(nm + 1);
          undo.push(Undo{nm, false, names[nm]});
          names[nm] = e;
        }
      }
    }
    if (t) {
      if (dst->isClass)
        t = A.make<Ent>(*t);
      dst->setTag(nm, t);
      if (dst == globalNs) {
        if (tags.n <= nm)
          tags.resize(nm + 1);
        undo.push(Undo{nm, true, tags[nm]});
        tags[nm] = t;
      }
    }
  }
}

}  // namespace rivr_c
