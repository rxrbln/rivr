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

// the name of the template that the class of scope sc is of, a substitution of its own
void CParser::mangleTmplName(StrBuf& b, CxxScope* parent, Sym name, MangleSubs* subs) const {
  StrBuf key;
  mangleScopeChain(key, parent, nullptr, false);
  mangleNamePart(key, S(name));
  Sym ks = key.intern();
  if (i32 idx = subs->find(ks); idx >= 0) {
    MangleSubs::emitRef(b, (u32)idx);
    return;
  }
  mangleScopeChain(b, parent, subs, false);
  mangleNamePart(b, S(name));
  subs->add(ks);
}

void CParser::mangleScopeChain(StrBuf& b, CxxScope* sc, MangleSubs* subs, bool isLast) const {
  if (!sc || sc == globalNs)
    return;
  if (mangleIsDirectStd(sc)) {
    b.put("St");
    return;
  }
  if (sc->isClass && sc->cls) {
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
      if (sc->cls->tmplArgs.n) {
        mangleTmplArgsTo(b, sc->cls->tmplArgs, subs);
        subs->add(ks);
      }
      return;
    }
    if (sc->isClass && sc->cls && sc->cls->tmplArgs.n) {
      mangleTmplName(b, sc->parent, sc->name, subs);
      mangleTmplArgsTo(b, sc->cls->tmplArgs, subs);
    } else {
      mangleScopeChain(b, sc->parent, subs, false);
      mangleNamePart(b, S(sc->name));
      if (sc->isClass && sc->cls && sc->cls->tmplArgsMangled)
        b.put(S(sc->cls->tmplArgsMangled));
    }
    if (sc->isClass && sc->cls && sc->cls->localId)
      b.put("_L").putU64(sc->cls->localId);
    subs->add(ks);
    return;
  }
  if (sc->isClass && sc->cls && mangleIsStdAllocator(sc->cls)) {
    b.put("Sa");
    if (sc->cls->tmplArgs.n)
      mangleTmplArgsTo(b, sc->cls->tmplArgs, subs);
    return;
  }
  if (subs && sc->isClass && sc->cls && sc->cls->tmplArgs.n) {
    mangleTmplName(b, sc->parent, sc->name, subs);
    mangleTmplArgsTo(b, sc->cls->tmplArgs, subs);
    return;
  }
  mangleScopeChain(b, sc->parent, subs, false);
  mangleNamePart(b, S(sc->name));
  if (sc->isClass && sc->cls && sc->cls->tmplArgs.n)
    mangleTmplArgsTo(b, sc->cls->tmplArgs, subs);
  else if (sc->isClass && sc->cls && sc->cls->tmplArgsMangled)
    b.put(S(sc->cls->tmplArgsMangled));
  if (sc->isClass && sc->cls && sc->cls->localId)
    b.put("_L").putU64(sc->cls->localId);
}

void CParser::mangleType(StrBuf& b, Type* t, bool isRef, bool isConst, bool ptrConst, u8 rank,
                         bool isRvalRef, CxxScope* enumScope, MangleSubs* subs) const {
  bool isVol = t->vol;
  Type* origT = t;
  t = t->plain();
  if (isRef) {
    if (subs) {
      StrBuf key;
      mangleType(key, origT, true, isConst, ptrConst, rank, isRvalRef, enumScope, nullptr);
      Sym ks = key.intern();
      i32 idx = subs->find(ks);
      if (idx >= 0) {
        MangleSubs::emitRef(b, (u32)idx);
        return;
      }
      b.put(isRvalRef ? 'O' : 'R');
      if (isConst || isVol) {
        StrBuf ckey;
        mangleType(ckey, origT, false, isConst, ptrConst, rank, false, enumScope, nullptr);
        Sym cks = ckey.intern();
        i32 cidx = subs->find(cks);
        if (cidx >= 0) {
          MangleSubs::emitRef(b, (u32)cidx);
        } else {
          if (isVol)
            b.put('V');
          if (isConst)
            b.put('K');
          mangleType(b, t, false, false, ptrConst, rank, false, enumScope, subs);
          subs->add(cks);
        }
      } else {
        mangleType(b, t, false, false, ptrConst, rank, false, enumScope, subs);
      }
      subs->add(ks);
      return;
    }
    b.put(isRvalRef ? 'O' : 'R');
    if (isVol)
      b.put('V');
    if (isConst)
      b.put('K');
  } else if (isConst || isVol) {
    if (subs) {
      StrBuf key;
      mangleType(key, origT, false, isConst, ptrConst, rank, false, enumScope, nullptr);
      Sym ks = key.intern();
      i32 idx = subs->find(ks);
      if (idx >= 0) {
        MangleSubs::emitRef(b, (u32)idx);
        return;
      }
      if (isVol)
        b.put('V');
      if (isConst)
        b.put('K');
      mangleType(b, t, false, false, ptrConst, rank, false, enumScope, subs);
      subs->add(ks);
      return;
    }
    if (isVol)
      b.put('V');
    if (isConst)
      b.put('K');
  }
  if (enumScope && t->kind == Type::Int) {
    if (subs) {
      StrBuf key;
      mangleType(key, t, false, false, false, 0, false, enumScope, nullptr);
      Sym ks = key.intern();
      i32 idx = subs->find(ks);
      if (idx >= 0) {
        MangleSubs::emitRef(b, (u32)idx);
        return;
      }
      if (enumScope->parent && enumScope->parent != globalNs) {
        if (mangleIsDirectStd(enumScope->parent)) {
          b.put("St");
          mangleNamePart(b, S(enumScope->name));
        } else {
          b.put('N');
          mangleScopeChain(b, enumScope, subs, true);
          b.put('E');
        }
      } else {
        mangleNamePart(b, S(enumScope->name));
      }
      subs->add(ks);
      return;
    }
    if (enumScope->parent && enumScope->parent != globalNs) {
      if (mangleIsDirectStd(enumScope->parent)) {
        b.put("St");
        mangleNamePart(b, S(enumScope->name));
      } else {
        b.put('N');
        mangleScopeChain(b, enumScope);
        b.put('E');
      }
    } else {
      mangleNamePart(b, S(enumScope->name));
    }
    return;
  }
  if (t->kind == Type::Ptr) {
    if (rank == 6 && t->elem->plain()->kind == Type::Void) {
      b.put("Dn");
      return;
    }
    u8 er = subs ? (rank ? rank : (t->elem->plain() == tchar ? 3 : 0)) : rank;
    if (subs) {
      StrBuf key;
      mangleType(key, t, false, false, ptrConst, er, false, nullptr, nullptr);
      Sym ks = key.intern();
      i32 idx = subs->find(ks);
      if (idx >= 0) {
        MangleSubs::emitRef(b, (u32)idx);
        return;
      }
      b.put('P');
      mangleType(b, t->elem, false, ptrConst, false, er, false, nullptr, subs);
      subs->add(ks);
      return;
    }
    b.put('P');
    mangleType(b, t->elem, false, ptrConst, false, er);
    return;
  }
  if (t->kind == Type::Void) {
    if (t->elem && t->elem->kind == Type::Fn) {
      Type* f = t->elem;
      b.put('F');
      if (u8 rr = getFnRetRef(f))
        mangleType(b, f->elem->elem, true, (rr & 4) != 0, (rr & 8) != 0, 0, (rr & 2) != 0);
      else
        mangleType(b, f->elem, false, false, false, 0);
      if (!f->params.n)
        b.put('v');
      else
        for (Type* pt : f->params)
          mangleType(b, pt, false, false, false, 0);
      b.put('E');
      return;
    }
    b.put('v');
    return;
  }
  if (t->kind == Type::Bool) {
    b.put('b');
    return;
  }
  if (t->kind == Type::Float) {
    if (t->bits == 32)
      b.put('f');
    else if (t->bits == 64)
      b.put('d');
    else
      b.put("DF16_");
    return;
  }
  if (const MemberPtrInfo* mi = findMemberPtr(t)) {
    u8 er = mi->elem == tchar ? 3 : 0;
    if (subs) {
      StrBuf key;
      mangleType(key, t, false, false, false, 0, false, nullptr, nullptr);
      Sym ks = key.intern();
      i32 idx = subs->find(ks);
      if (idx >= 0) {
        MangleSubs::emitRef(b, (u32)idx);
        return;
      }
      b.put('M');
      if (mi->cls)
        mangleType(b, mi->cls->ty, false, false, false, 0, false, nullptr, subs);
      else
        b.put('v');
      mangleType(b, mi->elem, false, false, false, er, false, nullptr, subs);
      subs->add(ks);
      return;
    }
    b.put('M');
    if (mi->cls)
      mangleType(b, mi->cls->ty, false, false, false, 0);
    else
      b.put('v');
    mangleType(b, mi->elem, false, false, false, er);
    return;
  }
  if (t->kind == Type::Int) {
    if (rank == 5)
      b.put('w');
    else if (rank == 4)
      b.put(t->bits == 8 ? "Du" : t->bits == 16 ? "Ds"
                                                : "Di");
    else if (rank == 3)
      b.put('c');
    else if (rank == 1)
      b.put(t->sign ? 'l' : 'm');
    else if (rank == 2)
      b.put(t->sign ? 'x' : 'y');
    else if (t->bits == 8)
      b.put(t->sign ? 'a' : 'h');
    else if (t->bits == 16)
      b.put(t->sign ? 's' : 't');
    else if (t->bits == 32)
      b.put(t->sign ? 'i' : 'j');
    else
      b.put(t->sign ? 'x' : 'y');
    return;
  }
  if (t->kind == Type::Array) {
    b.put('A');
    b.putU64(t->len);
    b.put('_');
    mangleType(b, t->elem, false, false, false, 0, false, nullptr, subs);
    return;
  }
  if (t->kind == Type::Struct) {
    CStruct* cs = (CStruct*)t->sd;
    if (cs->complexElem) {
      b.put('C');
      mangleType(b, cs->complexElem, false, false, false, 0, false, nullptr, subs);
      return;
    }
    if (const char* abbr = mangleStdClassAbbr(cs)) {
      b.put(abbr);
      return;
    }
    if (subs) {
      StrBuf key;
      bool isNestedCls = !cs->localId && !mangleIsStdAllocator(cs) && cs->scope && cs->scope->parent &&
                         cs->scope->parent != globalNs && !mangleIsDirectStd(cs->scope->parent);
      if (isNestedCls)
        mangleScopeChain(key, cs->scope, nullptr, false);
      else
        mangleType(key, t, false, false, false, 0, false, nullptr, nullptr);
      Sym ks = key.intern();
      i32 idx = subs->find(ks);
      if (idx >= 0) {
        MangleSubs::emitRef(b, (u32)idx);
        return;
      }
      if (cs->localId) {
        StrBuf lbuf;
        lbuf.put('L').putU64(cs->localId).put('_').put(S(cs->name));
        mangleNamePart(b, lbuf.c_str());
      } else if (mangleIsStdAllocator(cs)) {
        b.put("Sa");
        if (cs->tmplArgs.n)
          mangleTmplArgsTo(b, cs->tmplArgs, subs);
      } else if (cs->scope && cs->scope->parent && cs->scope->parent != globalNs) {
        if (mangleIsDirectStd(cs->scope->parent)) {
          if (cs->tmplArgs.n) {
            mangleTmplName(b, cs->scope->parent, cs->name, subs);
            mangleTmplArgsTo(b, cs->tmplArgs, subs);
          } else {
            b.put("St");
            mangleNamePart(b, S(cs->name));
            if (cs->tmplArgsMangled)
              b.put(S(cs->tmplArgsMangled));
          }
        } else {
          b.put('N');
          mangleScopeChain(b, cs->scope, subs, true);
          b.put('E');
        }
      } else if (cs->tmplArgs.n) {
        mangleTmplName(b, nullptr, cs->name, subs);
        mangleTmplArgsTo(b, cs->tmplArgs, subs);
      } else {
        mangleNamePart(b, S(cs->name));
        if (cs->tmplArgsMangled)
          b.put(S(cs->tmplArgsMangled));
      }
      subs->add(ks);
      return;
    }
    if (cs->localId) {
      StrBuf lbuf;
      lbuf.put('L').putU64(cs->localId).put('_').put(S(cs->name));
      mangleNamePart(b, lbuf.c_str());
    } else if (mangleIsStdAllocator(cs)) {
      b.put("Sa");
      if (cs->tmplArgs.n)
        mangleTmplArgsTo(b, cs->tmplArgs, nullptr);
    } else if (cs->scope && cs->scope->parent && cs->scope->parent != globalNs) {
      if (mangleIsDirectStd(cs->scope->parent)) {
        b.put("St");
        mangleNamePart(b, S(cs->name));
        if (cs->tmplArgs.n)
          mangleTmplArgsTo(b, cs->tmplArgs, nullptr);
        else if (cs->tmplArgsMangled)
          b.put(S(cs->tmplArgsMangled));
      } else {
        b.put('N');
        mangleScopeChain(b, cs->scope);
        b.put('E');
      }
    } else {
      mangleNamePart(b, S(cs->name));
      if (cs->tmplArgs.n)
        mangleTmplArgsTo(b, cs->tmplArgs, nullptr);
      else if (cs->tmplArgsMangled)
        b.put(S(cs->tmplArgsMangled));
    }
    return;
  }
  if (t->kind == Type::Fn) {
    b.put("PF");
    mangleType(b, t->elem, false, false, false, 0, false, nullptr, subs);
    if (!t->params.n)
      b.put('v');
    else
      for (Type* p : t->params)
        mangleType(b, p, false, false, false, 0, false, nullptr, subs);
    b.put('E');
    return;
  }
  b.put('v');
}

// variant of a constructor or destructor: 1 complete object, 2 base class part
Sym CParser::mangleFunc(const CxxFunc* cf, char variant) const {
  std::string_view nm = S(cf->name);
  if (cf->isExternC)
    return cf->name;
  if (!cf->owner && (!cf->scope || cf->scope == globalNs) && nm == "main")
    return cf->name;
  StrBuf b;
  MangleSubs subs;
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
  if (cf->member == MK_CTOR)
    b.put('C').put(variant);
  else if (cf->member == MK_DTOR)
    b.put('D').put(variant);
  else if (const char* oc = mangleOpCode(nm, unaryOp))
    b.put(oc);
  else if (cf->isConvOp || (nm.size() > 9 && nm.substr(0, 9) == "operator ")) {
    b.put("cv");
    mangleType(b, cf->retTy, cf->retRef, cf->retConst, cf->retPtrConst, cf->retRank, cf->retRvalRef, cf->retEnumScope,
               &subs);
  } else
    mangleNamePart(b, nm);
  // Itanium C++ ABI: propagate [abi:cxx11] ("B5cxx11") from return type when not already in scope/params
  if (!cf->tmplArgsMangled && cf->member != MK_CTOR && cf->member != MK_DTOR && cf->retTy) {
    auto scopeHasCxx11 = [&](CxxScope* sc) -> bool {
      for (; sc; sc = sc->parent)
        if (sc->name && std::string_view(S(sc->name)) == "__cxx11")
          return true;
      return false;
    };
    auto typeHasCxx11 = [&](auto& self, Type* t) -> bool {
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
        if (a.isType && self(self, a.ty))
          return true;
      return false;
    };
    if (typeHasCxx11(typeHasCxx11, cf->retTy) && !scopeHasCxx11(cf->owner ? cf->owner->scope : cf->scope)) {
      bool inParam = false;
      for (const CxxParam& p : cf->params)
        if (typeHasCxx11(typeHasCxx11, p.ty)) {
          inParam = true;
          break;
        }
      if (!inParam)
        b.put("B5cxx11");
    }
  }
  if (cf->tmplArgsMangled)
    b.put(S(cf->tmplArgsMangled));
  if (nested)
    b.put('E');
  if (!cf->params.n && !cf->isVariadic) {
    b.put('v');
  } else {
    for (const CxxParam& p : cf->params)
      mangleType(b, p.isRef ? p.ty : p.ty->plain(), p.isRef, p.isRef && p.isConst, p.ptrConst, p.rank, p.isRvalRef,
                 p.enumScope, &subs);
    if (cf->isVariadic)
      b.put('z');
  }
  return b.intern();
}

CxxFunc* CParser::cxxDeclareFunc(Declor& d, const Spec& sp, CxxScope* sc, CStruct* owner, u8 member, u8 access) {
  Type* ft = d.ty->elem;
  CxxFunc* cand = A.make<CxxFunc>();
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
  cand->retRef = d.isRef;
  cand->retRvalRef = d.isRvalRef;
  cand->retConst = d.cnst;
  cand->retTy = d.isRef ? ft->elem->elem : ft->elem;
  cand->retPtrConst = d.ptrConst || (sp.ptrConst && sp.ty && cand->retTy->plain() == sp.ty->plain());
  if (sp.isAuto && !d.hasTrailingRet && cand->retTy->plain() == types.tvoid)
    cand->autoRet = true;
  if (d.retRank)
    cand->retRank = d.retRank;
  else if (sp.ty && (cand->retTy->plain() == sp.ty->plain() ||
                     (cand->retTy->plain()->kind == Type::Ptr && cand->retTy->plain()->elem->plain() == sp.ty->plain())))
    cand->retRank = sp.rank;
  cand->retEnumScope = d.retEnumScope ? d.retEnumScope : (sp.ty && cand->retTy->plain() == sp.ty->plain() ? sp.enumScope : nullptr);
  cand->reqTok = d.reqTok;
  cand->loc = d.loc;
  for (const Param_& p : d.params) {
    CxxParam cp;
    cp.name = p.name;
    cp.packName = p.packName;
    cp.ty = p.ty;
    cp.isRef = p.isRef;
    cp.isRvalRef = p.isRvalRef;
    cp.isConst = p.isConst;
    cp.ptrConst = p.ptrConst;
    cp.rank = p.rank;
    cp.defStart = p.defStart;
    cp.defEnd = p.defEnd;
    cp.enumScope = p.enumScope;
    cp.loc = p.loc;
    cand->params.push(cp);
  }
  // Check existing overload with identical signature
  Vec<CxxFunc*>* list = nullptr;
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
    Ent* ov = cxxEnsureOverloadEnt(cand->scope, d.name, d.loc);
    list = ov->overloads;
  }
  if (list) {
    for (CxxFunc* ex : *list) {
      if (cxxSameSig(ex, cand)) {
        // Merge default arguments & parameter names
        for (u32 i = 0; i < ex->params.n; i++) {
          if (!ex->params[i].defStart && cand->params[i].defStart) {
            ex->params[i].defStart = cand->params[i].defStart;
            ex->params[i].defEnd = cand->params[i].defEnd;
          }
          if (cand->params[i].name)
            ex->params[i].name = cand->params[i].name;
          if (!ex->params[i].isRef)
            ex->params[i].isConst = cand->params[i].isConst;
        }
        if (ex->fn)
          fnAttrs(ex->fn, sp);
        ex->weakAttr |= sp.weak;
        ex->hooks |= (sp.ctor ? 1 : 0) | (sp.dtor ? 2 : 0);
        if ((sp.inl || sp.isConstexpr) && ex->fn && ex->fn->pub)
          ex->fn->weak = true;
        return ex;
      }
    }
  }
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
    bool inTmpl = false;
    for (CxxScope* sc = owner ? owner->scope : nullptr; sc; sc = sc->parent)
      if (sc->isClass && sc->cls && sc->cls->tmpl)
        inTmpl = true;
    f->weak = !isStat && (sp.inl || sp.isConstexpr || inTmpl);
    f->ty = astFt;
    f->ret = astRet;
    f->inlineHint = sp.inl || sp.alwaysInline;
    f->noinline = std::string_view(S(cand->mangled)) == "__jit_debug_register_code";
    if (x)
      x->fn = f;
    else
      internalFns.set(cand->mangled, f);
  }
  fnAttrs(f, sp);
  f->weak |= sp.weak && !isStat;
  cand->weakAttr = sp.weak;
  cand->hooks = (sp.ctor ? 1 : 0) | (sp.dtor ? 2 : 0);
  cand->fn = f;
  if (list)
    list->push(cand);
  if (!owner) {
    for (CxxScope* psc = cand->scope; psc && psc->isInline && psc->parent; psc = psc->parent) {
      Ent* existing = psc->parent->findEnt(d.name);
      if (existing && existing->k != Ent::Overload && existing->k != Ent::Func_)
        continue;
      Ent* pov = cxxEnsureOverloadEnt(psc->parent, d.name, d.loc);
      bool dup = false;
      for (CxxFunc* ex : *pov->overloads)
        if (ex == cand)
          dup = true;
      if (!dup)
        pov->overloads->push(cand);
    }
  }
  if (owner) {
    auto specialReqOk = [&]() -> bool {
      return !cand->reqTok || cxxEvalRequiresClause(cand->reqTok, owner->scope, nullptr, nullptr, cand->loc);
    };
    if (member == MK_DTOR) {
      if (specialReqOk()) {
        owner->dtorFn = cand;
        owner->dtorPos = owner->methods.n;
        owner->dtor = cand->isDeleted ? nullptr : cand->fn;
      }
    } else if (member != MK_CTOR) {
      owner->methods.push(cand);
      if (cand->name == strtab.intern("operator=") && cand->params.n >= 1 && cand->params[0].isRef &&
          cand->params[0].ty->plain() == owner->ty && (cand->params.n == 1 || cand->params[1].defStart) &&
          specialReqOk()) {
        if (cand->params[0].isRvalRef)
          owner->moveAssign = cand;
        else
          owner->copyAssign = cand;
      }
    } else {
      owner->hasUserCtor = true;
      if ((!cand->params.n || cand->params[0].defStart) && specialReqOk())
        owner->defCtor = cand;
      if (cand->params.n >= 1 && cand->params[0].isRef && cand->params[0].ty->plain() == owner->ty &&
          (cand->params.n == 1 || cand->params[1].defStart) && specialReqOk()) {
        if (cand->params[0].isRvalRef) {
          owner->moveCtor = cand;
        } else {
          cand->isCopyCtor = true;
          owner->copyCtor = cand;
        }
      }
    }
  }
  return cand;
}

Expr* CParser::cxxTryConvOp(Expr* e, Type* to, bool allowExplicit, const Loc& l) {
  to = to->plain();
  CStruct* from = (CStruct*)e->ty->plain()->sd;
  needComplete(from->ty, l);
  CxxFunc* best = cxxFindConvOp(from, to, allowExplicit);
  if (!best && from->convOpTmpls.n) {
    for (u32 ci = 0; ci < from->convOpTmpls.n; ci++) {
      CxxFuncTmpl* ft = from->convOpTmpls[ci];
      if (!ft->params.n || !ft->params[0].isType)
        continue;
      CxxFunc* inst = tryInstConvOp(ft, to, l);
      if (inst && (!inst->isExplicit || allowExplicit)) {
        best = inst;
        break;
      }
    }
  }
  if (!best)
    return nullptr;
  Vec<Stmt*> pre;
  Expr* thisPtr = isLval(e) ? addrOf(e, types.ptr(from->ty)) : cxxBindRef(e, from->ty, true, pre, l);
  Vec<Expr*> none;
  Expr* res = cxxCallFunc(best, thisPtr, none, l);
  if (res->k == EK::Int && !from->fields.n)
    return res->ty->plain() == to ? res : cast(res, to);
  if (res->ty->plain() != to)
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

void CParser::cxxDefineFunc(CxxFunc* cf, bool hasInitList) {
  Func* f = cxxPartFn(cf);
  Extern* x = f->pub ? ext(f->name) : nullptr;
  if (cf->defined || f->checked || (x && x->defined))
    cError(cf->loc, "redefinition of '%s'", S(cf->name));
  if (cf->weakAttr)
    cError(cf->loc, "weak function definitions are not supported yet");
  cf->defined = true;
  if (x)
    x->defined = true;
  Type* ft = f->ty;
  if (cf->isVariadic) {
    if (!vaDefs())
      cError(cf->loc, "definitions of functions with '...' are not supported yet");
    f->variadic = true;
    f->ty = ft = fixedPart(ft);
  }
  f->checked = true;
  addFunc(f);
  addHooks(f, cf->hooks, cf->loc);
  cxxDefinedHere(cf);
  SavedFnState sv(*this, false, true);

  fn = f;
  curCxxFn = cf;
  curClass = cf->owner ? cf->owner : cf->friendClass;
  thisVar = nullptr;
  thisConst = cf->isConstMethod;
  if (cf->scope) {
    CxxScope* ns = cf->scope;
    while (ns && ns->isClass)
      ns = ns->parent;
    if (ns)
      curNs = ns;
  }

  u32 mark = enter();
  fnBaseDepth = depth;
  Vec<Param> ps;
  if (cf->owner && cf->member != MK_STATIC) {
    Type* thisTy = types.ptr(cf->owner->ty);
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
    Type* pty = byPtr ? types.ptr(cp.ty->plain()) : cp.ty->plain();
    needComplete(pty, cp.loc);
    noLongDouble(pty, cp.loc);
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
      e->ptrConst = cp.ptrConst;
      e->rank = cp.rank;
      e->enumScope = cp.enumScope;
      if (cp.packName) {
        Ent* vp = get(names, cp.packName);
        if (!vp || vp->k != Ent::ValPack || vp->depth != depth) {
          vp = bind(cp.packName, Ent::ValPack, types.tvoid, cp.loc);
          vp->valPack = A.make<Vec<Ent*>>();
        }
        vp->valPack->push(e);
      }
    }
  }
  for (Sym ep : cf->emptyPacks) {
    Ent* vp = bind(ep, Ent::ValPack, types.tvoid, cf->loc);
    vp->valPack = A.make<Vec<Ent*>>();
  }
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
      do {
        CxxMemInit mi;
        mi.loc = loc();
        cxxMemInitName(cf->owner, mi);
        bool braced = accept(T_LBRACE);
        if (!braced)
          expect(T_LPAREN);
        mi.braced = braced;
        u16 endTok = braced ? T_RBRACE : T_RPAREN;
        cxxParseArgList(mi.args, nullptr, nullptr, endTok);
        expect(endTok);
        minits.push(std::move(mi));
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
        if (bs.base->defCtor || bs.base->ctorTmpls.n || bs.base->hasVptr)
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
        if (found || base->defCtor || base->ctorTmpls.n || base->hasVptr)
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
        if (!mb.name) {
          if (mb.ty->plain()->kind == Type::Struct) {
            CStruct* anon = (CStruct*)mb.ty->plain()->sd;
            for (const Member_& sub : anon->members) {
              const CxxMemInit* sfound = nullptr;
              for (const CxxMemInit& mi : minits)
                if (!mi.cls && mi.name == sub.name) {
                  sfound = &mi;
                  break;
                }
              if (!sub.name && sub.isBit)
                continue;
              Expr* sfld = sub.isBit ? bitMember(field(nameOf(thisVar, cf->loc), mb.ty, mb.off, cf->loc), sub, false, cf->loc)
                                     : field(nameOf(thisVar, cf->loc), sub.ty, mb.off + sub.off, cf->loc);
              if (sfound) {
                if (sub.ty->plain()->kind == Type::Struct) {
                  cxxConstruct((CStruct*)sub.ty->plain()->sd, addrOf(sfld, types.ptr(sub.ty->plain())),
                               const_cast<Vec<Expr*>&>(sfound->args), sfound->loc, prologue, false, sfound->braced);
                } else {
                  Expr* iv = sfound->args.n ? convert(sfound->args[0], sub.ty, "member initializer") : zero(sub.ty, sfound->loc);
                  prologue.push(store(sfld, iv));
                }
              } else if (sub.defInitTok) {
                cxxEmitMemberDefInit(sub, sfld, prologue, cf->loc);
              }
            }
          }
          continue;
        }
        if (isSynthMember(mb.name))
          continue;
        const CxxMemInit* found = nullptr;
        for (const CxxMemInit& mi : minits)
          if (!mi.cls && mi.name == mb.name) {
            found = &mi;
            break;
          }
        Expr* fld = memberField(nameOf(thisVar, cf->loc), mb, cf->loc);
        if (found) {
          if (mb.isRef) {
            if (found->args.n != 1)
              cError(found->loc, "reference member '%s' requires one initializer", S(mb.name));
            Expr* rptr = cxxBindRef(found->args[0], mb.ty, mb.isConst, prologue, found->loc, mb.isRvalRef);
            prologue.push(store(fld, rptr));
          } else if (mb.ty->plain()->kind == Type::Struct) {
            if (!found->args.n)
              cxxValueInit((CStruct*)mb.ty->plain()->sd, addrOf(fld, types.ptr(mb.ty->plain())), found->loc, prologue);
            cxxConstruct((CStruct*)mb.ty->plain()->sd, addrOf(fld, types.ptr(mb.ty->plain())), const_cast<Vec<Expr*>&>(found->args), found->loc, prologue, false, found->braced);
          } else if (mb.ty->plain()->kind == Type::Array) {
            Type* aty = mb.ty->plain();
            Type* ety = aty->elem->plain();
            Vec<Stmt*> bs;
            Var* built = cxxUndo(fld, found->loc, bs);
            for (u64 ai = 0; ai < aty->len; ai++) {
              Expr* ef = index(memberField(nameOf(thisVar, cf->loc), mb, cf->loc), num(ai, types.ti64, found->loc), found->loc);
              if (ai < found->args.n) {
                Expr* a = found->args[(u32)ai];
                if (a->k == EK::Block && !a->st && a->ty->kind == Type::Void) {
                  TokPos sv = savePos();
                  at = (u32)a->ival;
                  a = cxxBracedExpr(ety, a->loc);
                  restorePos(sv);
                  bs.push(store(ef, a));
                } else if (ety->kind == Type::Struct) {
                  Vec<Expr*> ea;
                  ea.push(a);
                  cxxConstruct((CStruct*)ety->sd, addrOf(ef, types.ptr(ety)), ea, found->loc, bs);
                } else {
                  bs.push(store(ef, convert(a, ety, "member initializer")));
                }
              } else if (cxxNeedsMemberCtor(ety)) {
                cxxConstructMember(ety, ef, bs, found->loc);
              } else {
                bs.push(store(ef, zero(ety, found->loc)));
              }
              if (built)
                bs.push(store(nameOf(built, found->loc), num(ai + 1 < aty->len ? ai + 1 : 0, tuintptr(), found->loc)));
            }
            prologue.push(mkS(SK::Block, found->loc));
            prologue.back()->body = A.slice(bs);
          } else {
            Expr* iv = found->args.n ? convert(found->args[0], mb.ty, "member initializer") : zero(mb.ty, found->loc);
            prologue.push(store(fld, iv));
          }
        } else if (mb.defInitTok) {
          cxxEmitMemberDefInit(mb, fld, prologue, cf->loc);
        } else if (!cf->owner->isUnion && !mb.isRef &&
                   (mb.ty->plain()->kind == Type::Struct || mb.ty->plain()->kind == Type::Array)) {
          cxxConstructMember(mb.ty->plain(), fld, prologue, cf->loc);
        }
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
        for (Case& c : s->cases)
          wrapRet(c.body);
        for (auto& c : s->catches)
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

void CParser::cxxEmitMemberDefInit(const Member_& mb, Expr* fld, Vec<Stmt*>& out, const Loc& l) {
  TokPos saved = savePos();
  u32 bmark = 0;
  bool boundTmpl = false;
  if (curClass) {
    for (CxxScope* sc = curClass->scope; sc; sc = sc->parent)
      if (sc->isClass && sc->cls && sc->cls->tmplBindings.n) {
        boundTmpl = true;
        break;
      }
  }
  CxxScope* savedNs = curNs;
  if (boundTmpl) {
    bmark = enter();
    Vec<Sym> boundNames;
    for (CxxScope* sc = curClass->scope; sc; sc = sc->parent)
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
  if (curClass && curClass->scope) {
    CxxScope* ns = curClass->scope->parent;
    while (ns && ns->isClass)
      ns = ns->parent;
    if (ns)
      curNs = ns;
  }
  at = mb.defInitTok;
  pendingGt = false;
  inTmplArg = false;
  if (accept(T_ASSIGN)) {
    if (mb.isRef) {
      out.push(store(fld, cxxBindRef(assignment(), mb.ty, mb.isConst, out, l, mb.isRvalRef)));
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
    } else if (mb.ty->plain()->kind == Type::Struct) {
      CStruct* ms = (CStruct*)mb.ty->plain()->sd;
      Expr* iv = assignment();
      if (iv->ty->plain() == ms->ty && !ms->copyCtor && !ms->moveCtor) {
        out.push(store(fld, rv(iv)));
      } else {
        Vec<Expr*> args;
        args.push(iv);
        cxxConstruct(ms, addrOf(fld, types.ptr(ms->ty)), args, l, out);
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
  curNs = savedNs;
  if (boundTmpl)
    leave(bmark);
  restorePos(saved);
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
      Var* v = newVar(strtab.internf("__arg_%u", statics++), ptr ? types.ptr(p.ty->plain()) : p.ty->plain(), d->loc);
      v->param = true;
      q.name = v->name;
      q.var = v;
      fps.push(q);
      Expr* e = nameOf(v, d->loc);
      if (ptr)
        e = deref(e, d->loc);
      e->cXval = !p.isRef || p.isRvalRef;
      e->cConst = p.isConst;
      e->cPtrConst = p.ptrConst;
      e->cRank = p.rank;
      if (p.enumScope)
        setExprEnum(e, p.enumScope->name);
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
    } else if (b->defCtor || b->ctorTmpls.n || b->hasVptr)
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
    if (!mb.name) {
      if (mb.ty->plain()->kind == Type::Struct) {
        CStruct* anon = (CStruct*)mb.ty->plain()->sd;
        for (const Member_& sub : anon->members)
          if (sub.defInitTok) {
            Expr* sfld = sub.isBit ? bitMember(field(nameOf(tv, d->loc), mb.ty, mb.off, d->loc), sub, false, d->loc)
                                   : field(nameOf(tv, d->loc), sub.ty, mb.off + sub.off, d->loc);
            cxxEmitMemberDefInit(sub, sfld, ss, d->loc);
          }
      }
      continue;
    }
    if (isSynthMember(mb.name))
      continue;
    if (mb.defInitTok) {
      Expr* fld = memberField(nameOf(tv, d->loc), mb, d->loc);
      cxxEmitMemberDefInit(mb, fld, ss, d->loc);
    } else if (!d->isUnion && !mb.isRef && (mb.ty->plain()->kind == Type::Struct || mb.ty->plain()->kind == Type::Array)) {
      Expr* fld = field(nameOf(tv, d->loc), mb.ty, mb.off, d->loc);
      cxxConstructMember(mb.ty->plain(), fld, ss, d->loc);
    }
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
    ps.push(cxxByHiddenPtr(p) ? types.ptr(p.ty->plain()) : p.ty->plain());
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

void CParser::cxxEmitDefaultedFn(CStruct* d, CxxFunc* cf) {
  cf->defined = true;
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
    Type* pty = cxxByHiddenPtr(cp) ? types.ptr(cp.ty->plain()) : cp.ty->plain();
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
  if (cf->name == strtab.intern("operator==") && ((cf->owner && other) || (!cf->owner && p0 && p1))) {
    Var* lhsV = cf->owner ? tv : p0;
    Var* rhsV = cf->owner ? other : p1;
    Expr* eq = num(1, types.tbool, cf->loc);
    Expr* lhsPtr = lhsV->ty->kind == Type::Ptr ? nameOf(lhsV, cf->loc) : addrOf(nameOf(lhsV, cf->loc), types.ptr(d->ty));
    Expr* rhsPtr = rhsV->ty->kind == Type::Ptr ? nameOf(rhsV, cf->loc) : addrOf(nameOf(rhsV, cf->loc), types.ptr(d->ty));
    for (const CStruct::BaseSub& bs : d->cxxBases) {
      if (bs.base->isEmptyClass)
        continue;
      Expr* lb = deref(cxxToBase(lhsPtr, bs.base, cf->loc), cf->loc);
      Expr* rb = deref(cxxToBase(rhsPtr, bs.base, cf->loc), cf->loc);
      Expr* cmp = binary(T_EQ, lb, rb, cf->loc);
      eq = binary(T_ANDAND, eq, cmp, cf->loc);
    }
    for (const Member_& mb : d->members) {
      if (isSynthMember(mb.name) || mb.isRef)
        continue;
      Expr* lf = field(nameOf(lhsV, cf->loc), mb.ty, mb.off, cf->loc);
      Expr* rf = field(nameOf(rhsV, cf->loc), mb.ty, mb.off, cf->loc);
      Expr* cmp = binary(T_EQ, lf, rf, cf->loc);
      eq = binary(T_ANDAND, eq, cmp, cf->loc);
    }
    Stmt* rs = mkS(SK::Return, cf->loc);
    rs->e = eq;
    ss.push(rs);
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

void CParser::cxxEmitCopyOrMoveOne(Type* t, Expr* dst, Expr* src, bool isMove, bool isAssign, Vec<Stmt*>& ss, const Loc& l,
                                   Expr* vtt) {
  if (t->kind == Type::Array) {
    if (cxxIsTriviallyCopyable(t)) {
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
      body.push(store(nameOf(iv, l), mkBin(T_PLUS, nameOf(iv, l), num(1, tuintptr(), l), tuintptr(), l)));
      Stmt* b = mkS(SK::Block, l);
      b->body = A.slice(body);
      Stmt* wh = mkS(SK::While, l);
      wh->e = mkBin(T_LT, nameOf(iv, l), num(t->len, tuintptr(), l), types.tbool, l);
      wh->then_ = b;
      ss.push(wh);
    }
    return;
  }
  if (t->kind == Type::Struct) {
    CStruct* ms = (CStruct*)t->sd;
    if (ms->isEmptyClass)
      return;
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
        Type* pt = types.ptr(mb.ty->plain());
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

// the enumeration of the value e, if it is of one
CxxScope* CParser::exprEnumScope(Expr* e) const {
  Sym s = getExprEnum(e);
  if (!s && e->k == EK::Int)
    s = e->sym;
  if (!s || !e->ty->plain()->isInt())
    return nullptr;
  Ent* t = cxxLookupTag(s);
  return t && t->enumScope ? t->enumScope : cxxLookupScope(s);
}

Expr* CParser::cxxThrowExpr(const Loc& l) {
  cxxEnableEh();
  if (k() == T_SEMI || k() == T_RPAREN || k() == T_COMMA || k() == T_COLON || k() == T_RBRACE) {
    Func* rth = cxxEhFn("__cxa_rethrow", types.tvoid, {}, l);
    Vec<Expr*> none;
    return cxxCallDirectFn(rth, none, l);
  }
  Expr* e = assignment();
  Type* et = e->ty->plain();
  bool ptrC = e->cPtrConst;
  u8 rk = e->cRank;
  if (et->kind == Type::Array) {
    ptrC = e->cConst;
    e = rv(e);
    et = e->ty->plain();
  } else if (et->kind == Type::Fn) {
    e = rv(e);
    et = e->ty->plain();
  }
  Type* pvoid = types.ptr(types.tvoid);
  Func* allocFn = cxxEhFn("__cxa_allocate_exception", pvoid, {tuintptr()}, l);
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
  Var* zti = cxxTypeInfoGlobal(et, false, ptrC, rk, exprEnumScope(e), l);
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
  cxxEnableEh();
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
      Type* ct = d.ty->plain();
      if (ct->kind == Type::Array)
        ct = types.ptr(ct->elem);
      cc.typeInfo = cxxTypeInfoGlobal(ct, false, d.ptrConst, sp.rank, sp.enumScope, cc.loc);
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
          e->ptrConst = d.ptrConst;
          e->rank = sp.rank;
          e->enumScope = sp.enumScope;
        } else if (ct->kind == Type::Ptr) {
          // Itanium ABI: for catch (T* p), __cxa_begin_catch returns the T* value directly
          Var* lv = newVar(d.name, ct, d.loc);
          lv->mem = true;
          cbStmts.push(let(lv, retype(nameOf(pv, cc.loc), ct), d.loc));
          Ent* e = bind(d.name, Ent::Var_, ct, d.loc);
          e->var = lv;
          e->cnst = d.cnst;
          e->ptrConst = d.ptrConst;
          e->rank = sp.rank;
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
          e->rank = sp.rank;
          e->enumScope = sp.enumScope;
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
    bool isRef = false, isConst = false, isRval = false, ptrC = false;
    u8 rk = 0;
    CxxScope* esc = nullptr;
    Type* t = typeName_(&rk, &isRef, &isConst, &isRval, &ptrC, &esc);
    Var* zti = cxxTypeInfoGlobal(t, false, ptrC, rk, esc, l);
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
      Var* zti = cxxTypeInfoGlobal(et, false, e->cPtrConst, e->cRank, exprEnumScope(e), l);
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
  u8 curAccess = d->isClass ? 2 : 0;  // 0=public, 1=protected, 2=private
  d->pack = packHere();
  expect(T_LBRACE);

  // Pass 1: collect fields, nested types, static members, and method/ctor/dtor declarations
  Vec<Member_> dataMembers;
  Vec<CxxFunc*> deferredBodies;
  Vec<CxxFunc*> defaultedFns;
  Vec<u32> deferredAsserts;
  while (!accept(T_RBRACE)) {
    if (at >= toks.n)
      cError(d->loc, "'{' without '}' in class '%s'", S(d->name));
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
    bool hasFriend = key() == K_friend;
    if (!hasFriend && (key() == K_constexpr || key() == K_consteval || key() == K_inline)) {
      u32 fs = at;
      while (fs < toks.n && toks[fs].k == T_IDENT && toks[fs].s < kw.n &&
             (kw[toks[fs].s] == K_constexpr || kw[toks[fs].s] == K_consteval || kw[toks[fs].s] == K_inline))
        fs++;
      if (fs < toks.n && toks[fs].k == T_IDENT && toks[fs].s < kw.n && kw[toks[fs].s] == K_friend)
        hasFriend = true;
    }
    if (hasFriend) {
      if (key() == K_friend)
        at++;
      // Check if this is a friend function declaration/definition (not class/struct/union/template)
      bool isInlineFn = false, isDeclFn = false;
      if (key() != K_class && key() != K_struct && key() != K_union && key() != K_template) {
        u32 s = at;
        bool sawPar = false, sawColBeforePar = false;
        while (s < toks.n && toks[s].k != T_SEMI && toks[s].k != T_LBRACE) {
          if (toks[s].k == T_LPAREN)
            sawPar = true;
          if (toks[s].k == C_DCOLON && !sawPar)
            sawColBeforePar = true;
          s++;
        }
        isInlineFn = sawPar && s < toks.n && toks[s].k == T_LBRACE;
        isDeclFn = sawPar && !sawColBeforePar && s < toks.n && toks[s].k == T_SEMI;
      }
      if (isInlineFn || isDeclFn) {
        Spec fsp;
        specifiers(fsp);
        if (isInlineFn)
          fsp.inl = true;
        Declor fdc;
        declarator(fsp.ty, fsp.cnst, fdc, fsp.isRef, fsp.isRvalRef);
        if (isFnType(fdc.ty) && fdc.name) {
          CxxFunc* cf = cxxDeclareFunc(fdc, fsp, curNs, nullptr, MK_NONE, 0);
          cf->friendClass = d;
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
            }
          } else {
            accept(T_SEMI);
          }
          continue;
        }
      }
      while (at < toks.n && k() != T_SEMI && k() != T_LBRACE)
        at++;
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
      Spec tsp;
      specifiers(tsp);
      Type* convTy = tsp.ty;
      bool isCnst = tsp.cnst, isRef = tsp.isRef, isRval = tsp.isRvalRef;
      for (;;) {
        if (accept(T_STAR)) {
          convTy = ptrTo(convTy);
          isCnst = false;
          isRef = false;
          isRval = false;
          while (key() == K_const || key() == K_volatile || key() == K_restrict) {
            if (key() == K_const)
              isCnst = true;
            at++;
          }
        } else if (accept(T_ANDAND)) {
          if (!isRef) {
            isRef = true;
            isRval = true;
          }
        } else if (accept(T_AMP)) {
          isRef = true;
          isRval = false;
        } else {
          break;
        }
      }
      Declor dc;
      dc.name = strtab.internf("operator %s", typeName(convTy->plain()));
      dc.loc = ol;
      dc.isOp = true;
      dc.isRef = isRef;
      dc.isRvalRef = isRval;
      dc.cnst = isCnst;
      dc.ty = suffix(convTy, &dc.params, isCnst, false, isRef, &dc);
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
              if (k() == T_COMMA || k() == T_LBRACE)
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
        td->rank = (dc.ty == sp.ty || ((dc.ty->kind == Type::Ptr || dc.ty->kind == Type::Array) && sp.ty &&
                                       dc.ty->elem->plain() == sp.ty->plain()))
                       ? sp.rank
                       : 0;
        if (tsp.mode)
          td->rank = modeRank(tsp);
        td->isRef = dc.isRef;
        td->isRvalRef = dc.isRvalRef;
        td->ptrConst = dc.ptrConst || (sp.ptrConst && dc.ty == sp.ty);
        td->enumScope = dc.ty == sp.ty ? sp.enumScope : nullptr;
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
      if (isFnType(dc.ty)) {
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
        Sym link = mangleGlobal(dc.name, d->scope);
        Type* rt = dc.isRef ? dc.ty->plain() : nullptr;
        if (rt)
          dc.ty = types.ptr(rt);
        Var* gv = global(link, dc.ty, dc.loc);
        gv->align = msp.align;
        gv->pub = !isInAnonNs(d->scope);
        gv->weak = gv->pub && (sp.inl || sp.isConstexpr || (dc.cnst && k() == T_ASSIGN) || d->tmpl != nullptr);
        gv->mut = !dc.cnst || dc.ty->anyVol();
        Extern* x = gv->pub ? ext(link) : nullptr;
        if (x && !x->var)
          x->var = gv;
        Ent* e = A.make<Ent>();
        e->k = Ent::Var_;
        e->ty = rt ? rt : dc.ty;
        e->isRef = dc.isRef;
        e->isRvalRef = dc.isRvalRef;
        e->cnst = dc.cnst;
        e->ptrConst = dc.ptrConst;
        e->var = gv;
        e->loc = dc.loc;
        e->enumScope = sp.enumScope;
        if (sp.enumScope)
          e->enumName = sp.enumScope->name;
        d->scope->setEnt(dc.name, e);
        u32 initMark = cxxGlobalInits.n;
        if (accept(T_ASSIGN) || k() == T_LBRACE) {
          Vec<Stmt*> pre;
          Expr* raw = rt          ? cxxStaticRef(dc, rt, nullptr, sp.isAuto, pre)
                      : sp.isAuto ? rv(assignment())
                                  : cxxStaticInit(dc.ty, dc.loc, pre);
          if (rt) {
            e->ty = rt;
          } else if (sp.isAuto) {
            dc.ty = raw->ty->plain();
            if (!e->enumName) {
              e->enumName = getExprEnum(raw);
              if (!e->enumName && raw->k == EK::Int && raw->sym)
                e->enumName = raw->sym;
            }
          }
          gv->ty = dc.ty;
          if (!rt)
            e->ty = dc.ty;
          Expr* iv = pre.n || cxxOmits(raw) ? nullptr : tryConstant(raw);
          if (iv) {
            if (!rt && (dc.cnst || sp.isConstexpr) && iv->k == EK::Int) {
              gv->value = iv;
              e->k = Ent::Enum;
              e->val = (i64)iv->ival;
            }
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
      mb.ptrConst = dc.ptrConst;
      mb.isMutable = sp.isMutable;
      mb.access = curAccess;
      mb.rank = dc.ty == sp.ty ? sp.rank : 0;
      mb.enumScope = (dc.ty == sp.ty ||
                      ((dc.ty->kind == Type::Ptr || dc.ty->kind == Type::Array) &&
                       dc.ty->elem->plain() == sp.ty->plain()))
                         ? sp.enumScope
                         : nullptr;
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

  cxxMarkVirtual(d);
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
    if (bs.base->defCtor)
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
    if (!hidden)
      d->ctors[kept++] = d->ctors[i];
  }
  d->ctors.resize(kept);
  bool needSynthCtor = !ownCtor && (d->hasVptr || anyBaseDefCtor);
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
  // For class template instances, lazily instantiate non-virtual methods on first use (C++ [temp.inst]/2)
  if (savedCls && savedCls->state != 2) {
    for (CxxFunc* cf : deferredBodies) {
      if (cf->defined || (d->tmpl && !cf->isVirtual) ||
          (!cf->isVirtual && !cf->isConstexpr && !cf->autoRet && cf->member == MK_METHOD && cf->fn && cf->fn->weak))
        continue;
      cxxPendingBodies.push(cf);
    }
  } else {
    u32 savedAt = at;
    for (CxxFunc* cf : deferredBodies) {
      if (cf->defined || (d->tmpl && !cf->isVirtual) ||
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
}

// are the classes around the member cf complete (its body may use all of them)?
bool CParser::cxxClassesDone(const CxxFunc* cf) {
  CStruct* cls = cf->owner ? cf->owner : cf->friendClass;
  for (CxxScope* sc = cls ? cls->scope : nullptr; sc; sc = sc->parent)
    if (sc->isClass && sc->cls && sc->cls->state != 2)
      return false;
  return true;
}

// the member functions that waited for the classes around them: d, just
// complete, or null at the end of the file. A template instance defines only
// its own, others would be parsed among its names and in what tries it
void CParser::cxxDefinePending(const CStruct* d) {
  CStruct* savedCls = curClass;
  u32 savedAt = at;
  bool all = !d || (!d->tmpl && !cSfinaeJmp);
  for (bool done = true; done && cxxPendingBodies.n;) {
    Vec<CxxFunc*> batch = std::move(cxxPendingBodies);
    cxxPendingBodies.clear();
    done = false;
    for (CxxFunc* cf : batch) {
      if (cf->defined)
        continue;
      CStruct* cls = cf->owner ? cf->owner : cf->friendClass;
      bool own = all;
      for (CxxScope* sc = cls ? cls->scope : nullptr; sc && !own; sc = sc->parent)
        own = sc->cls == d;
      if (!own || !cxxClassesDone(cf)) {
        cxxPendingBodies.push(cf);
        continue;
      }
      curClass = cf->owner;
      at = cf->initListTok ? cf->initListTok : cf->bodyTok;
      u32 savedUneval = unevalDepth;
      if (cf->autoRet)
        unevalDepth = 0;
      cxxDefineFunc(cf, cf->initListTok != 0);
      unevalDepth = savedUneval;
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
    cxxConstruct(d, objPtr, args, l, out, isBaseSubobj, t->braced, vtt);
  }
  return true;
}

void CParser::cxxConstruct(CStruct* d, Expr* objPtr, Vec<Expr*>& args, const Loc& l, Vec<Stmt*>& out,
                           bool isBaseSubobj, bool fromBraced, Expr* vtt) {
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
  if (d->isMemberFn) {
    if (args.n)
      out.push(store(deref(objPtr, l), convert(args[0], d->ty, "initializer")));
    return;
  }
  if (args.n == 1 && cxxInitFrom(d, objPtr, args[0], l, out, isBaseSubobj, vtt))
    return;
  if (fromBraced && d->ctors.n && (args.n || !d->defCtor)) {
    // Check for a constructor taking std::initializer_list<E>
    for (CxxFunc* ctor : d->ctors) {
      if (ctor->params.n >= 1 && (ctor->params.n == 1 || ctor->params[1].defStart)) {
        Type* pt = ctor->params[0].ty->plain();
        if (pt->kind == Type::Struct && isInitList((CStruct*)pt->sd)) {
          CStruct* il = (CStruct*)pt->sd;
          CxxParam ep;
          ep.ty = il->tmplArgs[0].ty->plain();
          bool allConv = true;
          for (Expr* a : args)
            allConv &= (a->k == EK::Block && !a->st && a->ty->kind == Type::Void) || cxxRankArg(a, isLval(a), (bool)a->cConst, ep) >= 0;
          if (!allConv)
            continue;
          Vec<Expr*> cargs;
          cargs.push(cxxListExpr(il, args, l));
          out.push(exprStmt(cxxCallFunc(cxxInheritCtor(d, ctor), objPtr, cargs, l, true, vtt)));
          return;
        }
      }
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
    if (d->ctorTmpls.n) {
      Vec<bool> nl, nc;
      Vec<CxxTmplArg> noExpl;
      if (CxxFunc* ctor = cxxResolveCall(d->ctors, d->ctorTmpls, noExpl, false, args, nl, nc, l, S(d->name), true)) {
        out.push(exprStmt(cxxCallFunc(ctor, objPtr, args, l, true, vtt)));
        return;
      }
    }
    return;
  }
  if (d->ctors.n || d->ctorTmpls.n) {
    Vec<bool> lv, cs;
    for (Expr* a : args) {
      lv.push(isLval(a));
      cs.push((bool)a->cConst);
    }
    Vec<CxxTmplArg> noExpl;
    CxxFunc* ctor = cxxResolveCall(d->ctors, d->ctorTmpls, noExpl, false, args, lv, cs, l, S(d->name), true);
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
  Vec<Stmt*> parts;
  for (const Member_* mb : elems) {
    Vec<Stmt*> ds;
    if (m.emitEhFrame && !d->isUnion && mb != elems.back() && !mb->isRef)
      cxxDestructMember(mb->ty->plain(), place(*mb), ds, l);
    Stmt* b = mkS(SK::Block, l);
    b->body = A.slice(ds);
    parts.push(ds.n ? b : nullptr);
  }
  Var* built = cxxUndoParts(parts, SK::If, l, out);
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
      cxxElement(p, mb->ty->plain(), mb->isBase, args, i, l, out);
    }
    if (built)
      out.push(store(nameOf(built, l), num(++done == elems.n ? 0 : done, tuintptr(), l)));
  }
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
  if (a && !braces && t->kind == Type::Array && a->ty->plain()->kind != Type::Array) {
    u64 k = 0;
    for (; k < t->len && i < args.n; k++)
      cxxElement(index(p, num(k, tuintptr(), l), l), t->elem->plain(), false, args, i, l, out);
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
    if (cxxRankArg(a, isLval(a), (bool)a->cConst, to) < 0) {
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
      cs.push(num((u8)c, t->elem->plain(), l));
    if (s.size() < t->len)
      cs.push(num(0, t->elem->plain(), l));
    lit->args = A.slice(cs);
    cxxInitAs(p, lit, l, out);
  } else {
    out.push(store(p, braces ? cxxBracedExpr(t, l) : convert(a, t, "initializer")));
  }
  if (braces)
    restorePos(sv);
}

void CParser::cxxConstructMember(Type* t, Expr* fld, Vec<Stmt*>& ss, const Loc& l) {
  if (t->kind == Type::Struct) {
    CStruct* ms = (CStruct*)t->sd;
    if (ms->defCtor || ms->ctorTmpls.n || ms->hasVptr) {
      Vec<Expr*> none;
      cxxConstruct(ms, addrOf(fld, types.ptr(ms->ty)), none, l, ss);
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
      body.push(store(nameOf(n, l), mkBin(T_PLUS, nameOf(n, l), num(1, tuintptr(), l), tuintptr(), l)));
      Stmt* wh = mkS(SK::While, l);
      wh->e = mkBin(T_LT, nameOf(n, l), num(t->len, tuintptr(), l), types.tbool, l);
      wh->then_ = mkS(SK::Block, l);
      wh->then_->body = A.slice(body);
      bs.push(wh);
      if (undo)
        bs.push(store(nameOf(n, l), num(0, tuintptr(), l)));
    }
    ss.push(mkS(SK::Block, l));
    ss.back()->body = A.slice(bs);
  }
}

void CParser::cxxDestructMember(Type* t, Expr* fld, Vec<Stmt*>& ss, const Loc& l) {
  if (t->kind == Type::Struct) {
    CStruct* ms = (CStruct*)t->sd;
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
void CParser::cxxConstructVar(Var* v, Vec<Expr*>& args, const Loc& l, Vec<Stmt*>& out, bool braced) {
  CStruct* cs = (CStruct*)v->ty->plain()->sd;
  TempsOf temps(*this, true, v->global);
  cxxConstruct(cs, addrOf(nameOf(v, l), types.ptr(cs->ty)), args, l, out, false, braced);
}

// std::initializer_list of the type of args
CStruct* CParser::cxxListClass(const Vec<Expr*>& args, const Loc& l) {
  CxxScope* std = cxxLookupScopeIn(globalNs, strtab.intern("std"));
  Ent* t = std ? cxxLookupInScope(std, strtab.intern("initializer_list"), false) : nullptr;
  if (!args.n || !t || t->k != Ent::ClassTmpl)
    cError(l, !args.n ? "cannot deduce the type of an empty initializer list" : "an initializer list needs <initializer_list>");
  Expr* e = rv(args[0]);
  Vec<CxxTmplArg> targs;
  CxxTmplArg a;
  a.isType = true;
  a.ty = e->ty->plain();
  a.rank = e->cRank;
  a.ptrConst = e->cPtrConst;
  targs.push(a);
  return instantiateClassTmpl(t->ctmpl, targs, l);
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
      cxxConstruct((CStruct*)ety->sd, addrOf(el, types.ptr(ety)), one, a->loc, out, false, braces);
    } else {
      out.push(store(el, convert(braces ? cxxBracedExpr(ety, a->loc) : a, ety, "initializer_list element")));
    }
    if (braces)
      restorePos(sv);
  }
  return arr;
}

// an initializer_list il of args: the elements live in the scope of keep or
// to the end of the full expression
Expr* CParser::cxxListExpr(CStruct* il, const Vec<Expr*>& args, const Loc& l, Vec<Stmt*>* keep) {
  needComplete(il->ty, l);
  Type *ety = il->tmplArgs[0].ty->plain(), *pty = types.ptr(ety);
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
  switch (key(i)) {
  case K_bool:
  case K_char:
  case K_short:
  case K_int:
  case K_long:
  case K_signed:
  case K_unsigned:
  case K_float:
  case K_double:
  case K_void: return i + 1;
  default: return 0;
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
  if (e && e->k == EK::StructLit)
    for (Expr* a : e->args)
      if (a)
        return false;
  return (!e || e->k == EK::StructLit) && cxxNeedsMemberCtor(t->plain());
}
bool CParser::cxxOmits(Expr* e) {
  if (!e || (e->k != EK::ArrayLit && e->k != EK::StructLit))
    return false;
  Type* t = e->ty->plain();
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
// the same for the elements or fields of dst; null: not needed
Var* CParser::cxxUndo(Expr* dst, const Loc& l, Vec<Stmt*>& out) {
  Type* t = dst->ty->plain();
  bool arr = t->kind == Type::Array;
  if (!m.emitEhFrame || !cxxByCtor(t) || (arr ? t->len : t->sd->fields.n) < 2)
    return nullptr;
  Vec<Stmt*> parts;
  auto part = [&](Type* pt, Expr* p, Vec<Stmt*>& ss) {
    cxxDestructMember(pt->plain(), p, ss, l);
    Stmt* b = mkS(SK::Block, l);
    b->body = A.slice(ss);
    parts.push(ss.n && cxxNeedsMemberDtor(pt->plain()) ? b : nullptr);
  };
  if (arr) {
    Var* n = newVar(strtab.internf("__built_%u", statics++), tuintptr(), l);
    Vec<Stmt*> ss;
    ss.push(store(nameOf(n, l), mkBin(T_MINUS, nameOf(n, l), num(1, tuintptr(), l), tuintptr(), l)));
    part(t->elem, index(dst, nameOf(n, l), l), ss);
    return cxxUndoParts(parts, SK::While, l, out, n);
  }
  for (const Field& f : t->sd->fields) {
    Vec<Stmt*> ss;
    part(f.ty, field(dst, f.ty, f.off, l), ss);
  }
  return cxxUndoParts(parts, SK::If, l, out);
}

// the new object dst from the initializer e: classes by their constructors
void CParser::cxxInitAs(Expr* dst, Expr* e, const Loc& l, Vec<Stmt*>& to) {
  Vec<Stmt*> out;
  Type* t = dst->ty->plain();
  bool lit = e->k == EK::ArrayLit || e->k == EK::StructLit;
  auto plain = [&](Expr* d, Expr* x) {
    if (x->k == EK::ArrayLit || x->k == EK::StructLit) {
      Var* tmp = newVar(strtab.internf("__sinit_%u", statics++), d->ty, l);
      tmp->mem = true;
      out.push(let(tmp, x, l));
      x = nameOf(tmp, l);
    }
    out.push(store(d, x));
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
      if (cxxZeroed((CStruct*)one->sd))
        plain(d, zero(d->ty, l));
      cxxConstructMember(d->ty->plain(), d, out, l);
    } else if (x)
      cxxInitAs(d, x, l, out);
    else
      plain(d, zero(d->ty, l));
    if (built)
      out.push(store(nameOf(built, l), num(k + 1, tuintptr(), l)));
  };
  if (e->k == EK::ArrayLit) {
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
  } else if (e->k == EK::StructLit && !((CStruct*)t->sd)->hasUserCtor) {
    CStruct* cs = (CStruct*)t->sd;
    built = cs->isUnion ? nullptr : cxxUndo(dst, l, out);
    for (u32 k = 0; k < e->args.n; k++)
      if (e->args[k] || !cs->isUnion)
        part(field(dst, cs->fields[k].ty, cs->fields[k].off, l), e->args[k], k);
  } else if (t->kind == Type::Array && (isLval(e) || e->cXval)) {
    Var* src = newVar(strtab.internf("__src_%u", statics++), types.ptr(t), l);
    out.push(let(src, addrOf(e, types.ptr(t)), l));
    cxxEmitCopyOrMoveOne(t, dst, deref(nameOf(src, l), l), e->cXval, false, out, l);
  } else if (lit || t->kind != Type::Struct) {
    out.push(initStore(dst, e));
  } else {
    Vec<Expr*> args;
    args.push(e);
    cxxConstruct((CStruct*)t->sd, addrOf(dst, types.ptr(t)), args, l, out);
  }
  if (!built) {
    for (Stmt* s : out)
      to.push(s);
    return;
  }
  out.push(store(nameOf(built, l), num(0, tuintptr(), l)));
  to.push(mkS(SK::Block, l));
  to.back()->body = A.slice(out);
}

// T x(...): do the parentheses, i tokens ahead their first, hold arguments?
// Each parameter would be a declaration
bool CParser::cxxArgsAt(u32 i) {
  for (;; i++) {
    if (k(i) == T_RPAREN || k(i) == T_ELLIPSIS || (k(i) == T_LBRACK && k(i + 1) == T_LBRACK) || key(i) == K___attribute__)
      return false;
    if (!isType(i) || cxxTempAt(i))
      return true;
    // T(x) and more than a declarator
    if (u32 n = cxxCastType(i); n && k(n) == T_LPAREN) {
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
  if (v->tls || !cxxNeedsMemberDtor(v->ty->plain()))
    return;
  v->mut = true;
  Type *pu8 = types.ptr(types.tu8), *recTy = types.array(pu8, 2);
  if (!exits) {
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
  Var* rec = global(strtab.internf("__exit_%u", statics++), recTy, l);
  addGlobal(rec, nullptr);
  Expr* fa = mk(EK::Addr, f->ty, l);
  fa->fn = f;
  out.push(store(index(nameOf(rec, l), num(0, tuintptr(), l), l), nameOf(exits, l)));
  out.push(store(index(nameOf(rec, l), num(1, tuintptr(), l), l), retype(fa, pu8)));
  out.push(store(nameOf(exits, l), retype(addrOf(nameOf(rec, l), types.ptr(recTy)), pu8)));
}

// the initialization since 'from' of v, which several object files may have:
// the first one's is it
void CParser::cxxInitOnce(Var* v, u32 from, const Loc& l) {
  if (!v->weak || cxxGlobalInits.n == from)
    return;
  std::string_view n = S(v->name);
  Var* g = global(isCxxName(v->name) ? strtab.internf("_ZGV%s", S(v->name) + 2) : strtab.internf("_ZGV%u%s", (u32)n.size(), S(v->name)),
                  types.tbool, l);
  g->pub = g->weak = true;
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
      Sym tn = a.tmplEnt->k == Ent::AliasTmpl ? a.tmplEnt->atmpl->name : a.tmplEnt->ctmpl->name;
      b.put('T');
      mangleNamePart(b, S(tn));
      return;
    }
    u8 rk = a.rank;
    if (!rk && a.ty->plain()->kind == Type::Int && a.ty->plain()->bits == 64 && types.ptrBytes == 8 && !T.pe)
      rk = 1;
    mangleType(b, a.ty, a.isRef, a.cnst, a.ptrConst, rk, a.isRvalRef, a.enumScope, subs);
  } else {
    b.put('L');
    Type* vt = a.valTy ? a.valTy : types.ti32;
    u8 rk = a.rank;
    if (!rk && vt->plain()->kind == Type::Int && vt->plain()->bits == 64 && types.ptrBytes == 8 && !T.pe)
      rk = 1;
    mangleType(b, vt, false, false, false, rk, false, a.enumScope);
    if (a.val < 0)
      b.put('n').putU64((u64)(-a.val));
    else
      b.putU64((u64)a.val);
    b.put('E');
  }
}

Expr* CParser::cxxTryBinaryOp(u16 op, Expr* a, Expr* b, const Loc& l) {
  if (!cxx)
    return nullptr;
  Type *ta = a->ty->plain(), *tb = b->ty->plain();
  bool isEnumOnly = ta->kind != Type::Struct && tb->kind != Type::Struct;
  if (isEnumOnly && !getExprEnum(a) && !getExprEnum(b) && !(a->k == EK::Int && a->sym) &&
      !(b->k == EK::Int && b->sym))
    return nullptr;
  const char* opName = tokToOpName(op);
  if (!opName)
    return nullptr;
  Sym opSym = strtab.intern(opName);
  if (ta->kind == Type::Struct)
    needComplete(ta, l);
  if (tb->kind == Type::Struct)
    needComplete(tb, l);
  // 1. Check member operator on lhs
  if (ta->kind == Type::Struct) {
    Vec<CxxFunc*> mcands;
    Vec<CxxFuncTmpl*> mftmpls;
    cxxCollectMethods((CStruct*)ta->sd, opSym, mcands, &mftmpls);
    if (mcands.n || mftmpls.n) {
      Vec<Expr*> margs;
      margs.push(b);
      Vec<bool> lv, cs;
      lv.push(isLval(b));
      cs.push((bool)b->cConst);
      Vec<CxxTmplArg> noExpl;
      if (CxxFunc* cf = cxxResolveCall(mcands, mftmpls, noExpl, false, margs, lv, cs, l, opName, true, a->cConst)) {
        Vec<Stmt*> pre;
        Expr* thisPtr = isLval(a) ? addrOf(a, types.ptr(ta)) : cxxBindRef(a, ta, true, pre, l);
        Expr* res = cxxCallFunc(cf, thisPtr, margs, l);
        return pre.n ? seq(pre, res) : res;
      }
    }
  }
  // 2. Check free operator(a, b)
  Vec<CxxFunc*> fcands;
  Vec<CxxFuncTmpl*> fftmpls;
  cxxCollectFreeOps(opSym, ta, tb, fcands, isEnumOnly ? nullptr : &fftmpls);
  if (isEnumOnly) {
    Vec<CxxFunc*> ecands;
    for (CxxFunc* cf : fcands) {
      bool hasEnumParam = false;
      for (const CxxParam& p : cf->params)
        if (p.enumScope)
          hasEnumParam = true;
      if (hasEnumParam)
        ecands.push(cf);
    }
    fcands = std::move(ecands);
  }
  if (fcands.n || fftmpls.n) {
    Vec<Expr*> fargs;
    fargs.push(a);
    fargs.push(b);
    Vec<bool> lv, cs;
    lv.push(isLval(a));
    lv.push(isLval(b));
    cs.push((bool)a->cConst);
    cs.push((bool)b->cConst);
    Vec<CxxTmplArg> noExpl;
    if (CxxFunc* cf = cxxResolveCall(fcands, fftmpls, noExpl, false, fargs, lv, cs, l, opName, true))
      return cxxCallFunc(cf, nullptr, fargs, l);
  }
  // C++20 [over.match.oper]: reversed candidate operator==(b, a)
  if (op == T_EQ) {
    if (tb->kind == Type::Struct) {
      Vec<CxxFunc*> mcands;
      Vec<CxxFuncTmpl*> mftmpls;
      cxxCollectMethods((CStruct*)tb->sd, opSym, mcands, &mftmpls);
      if (mcands.n || mftmpls.n) {
        Vec<Expr*> margs;
        margs.push(a);
        Vec<bool> lv, cs;
        lv.push(isLval(a));
        cs.push((bool)a->cConst);
        Vec<CxxTmplArg> noExpl;
        if (CxxFunc* cf =
                cxxResolveCall(mcands, mftmpls, noExpl, false, margs, lv, cs, l, opName, true, b->cConst)) {
          Vec<Stmt*> pre;
          Expr* thisPtr = isLval(b) ? addrOf(b, types.ptr(tb)) : cxxBindRef(b, tb, true, pre, l);
          Expr* res = cxxCallFunc(cf, thisPtr, margs, l);
          return pre.n ? seq(pre, res) : res;
        }
      }
    }
    if (fcands.n || fftmpls.n) {
      Vec<Expr*> rargs;
      rargs.push(b);
      rargs.push(a);
      Vec<bool> lv, cs;
      lv.push(isLval(b));
      lv.push(isLval(a));
      cs.push((bool)b->cConst);
      cs.push((bool)a->cConst);
      Vec<CxxTmplArg> noExpl;
      if (CxxFunc* cf = cxxResolveCall(fcands, fftmpls, noExpl, false, rargs, lv, cs, l, opName, true))
        return cxxCallFunc(cf, nullptr, rargs, l);
    }
  }
  // C++20 [over.match.oper]: synthesize a != b as !(a == b), and a @ b as (a <=> b) @ 0
  if (op == T_NE) {
    if (Expr* eq = cxxTryBinaryOp(T_EQ, a, b, l))
      return unary(T_BANG, eq, l);
  }
  if (op == T_LT || op == T_LE || op == T_GT || op == T_GE) {
    if (Expr* cmp = cxxTryBinaryOp(C_SPACESHIP, a, b, l))
      return binary((Tok)op, cmp, num(0, types.ti32, l), l);
  }
  return nullptr;
}

Expr* CParser::cxxTryUnaryOp(const char* opName, Expr* a, bool postIncDec, const Loc& l) {
  if (!cxx)
    return nullptr;
  Type* ta = a->ty->plain();
  if (ta->kind != Type::Struct)
    return nullptr;
  Sym opSym = strtab.intern(opName);
  Vec<CxxFunc*> mcands;
  cxxCollectMethods((CStruct*)ta->sd, opSym, mcands);
  if (mcands.n) {
    Vec<Expr*> margs;
    Vec<bool> lv, cs;
    if (postIncDec) {
      margs.push(num(0, types.ti32, l));
      lv.push(false);
      cs.push(false);
    }
    if (CxxFunc* cf = cxxResolveOverload(mcands, margs, lv, cs, l, opName, true, a->cConst)) {
      Vec<Stmt*> pre;
      Expr* thisPtr = isLval(a) ? addrOf(a, types.ptr(ta)) : cxxBindRef(a, ta, true, pre, l);
      Expr* res = cxxCallFunc(cf, thisPtr, margs, l);
      return pre.n ? seq(pre, res) : res;
    }
  }
  Vec<CxxFunc*> fcands;
  cxxCollectFreeOps(opSym, ta, nullptr, fcands);
  if (fcands.n) {
    Vec<Expr*> fargs;
    fargs.push(a);
    Vec<bool> lv, cs;
    lv.push(isLval(a));
    cs.push((bool)a->cConst);
    if (postIncDec) {
      fargs.push(num(0, types.ti32, l));
      lv.push(false);
      cs.push(false);
    }
    if (CxxFunc* cf = cxxResolveOverload(fcands, fargs, lv, cs, l, opName, true))
      return cxxCallFunc(cf, nullptr, fargs, l);
  }
  return nullptr;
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
    CxxScope* enumSc = te ? te->enumScope : nullptr;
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
  if (k() == T_IDENT && !key() && (k(1) == T_ASSIGN || (k(1) == T_LBRACK && k(2) == T_LBRACK))) {
    Sym alias = toks[at++].s;
    attributes();
    expect(T_ASSIGN);
    u8 rk = 0;
    bool isRef = false, isCnst = false, isRvalRef = false, ptrCnst = false;
    CxxScope* esc = nullptr;
    Type* ty = typeName_(&rk, &isRef, &isCnst, &isRvalRef, &ptrCnst, &esc, true);
    expect(T_SEMI);
    Ent* td = nullptr;
    if (curClass) {
      td = A.make<Ent>();
      td->k = Ent::Typedef;
      td->ty = ty;
      td->cnst = isCnst;
      td->ptrConst = ptrCnst;
      td->isRef = isRef;
      td->isRvalRef = isRvalRef;
      td->rank = rk;
      td->enumScope = esc;
      td->depth = depth;
      td->loc = l;
      curClass->scope->setEnt(alias, td);
    } else if (!out && curNs != globalNs) {
      td = A.make<Ent>();
      td->k = Ent::Typedef;
      td->ty = ty;
      td->cnst = isCnst;
      td->ptrConst = ptrCnst;
      td->isRef = isRef;
      td->isRvalRef = isRvalRef;
      td->rank = rk;
      td->enumScope = esc;
      td->depth = depth;
      td->loc = l;
      curNs->setEnt(alias, td);
    } else {
      td = bind(alias, Ent::Typedef, ty, l);
      td->cnst = isCnst;
      td->ptrConst = ptrCnst;
      td->isRef = isRef;
      td->isRvalRef = isRvalRef;
      td->rank = rk;
      td->enumScope = esc;
      if (!out)
        cxxRecordScope(alias, td, false);
    }
    return;
  }
  // using [::] scope::name;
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
      expect(T_SEMI);
      return;
    }
    nm = parseOperatorName();
  } else {
    nm = ident("a name");
  }
  expect(T_SEMI);
  bool isBaseCtor = sc->isClass && sc->cls && sc->cls->name == nm;
  if (!isBaseCtor && sc->isClass && sc->cls) {
    if (Ent* te = cxxLookupName(nm); te && te->k == Ent::Typedef && te->ty && te->ty->plain() == sc->cls->ty)
      isBaseCtor = true;
  }
  if (curClass && isBaseCtor) {
    // C++11 inheriting constructors: using Base::Base;
    CStruct* base = sc->cls;
    for (CxxFunc* bc : base->ctors) {
      if (bc == base->copyCtor || bc == base->moveCtor || !bc->params.n)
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
              if (ex == cf)
                dup = true;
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
