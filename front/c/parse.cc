// rivr - C/C++ front end (core C11/C++ parser, types, declarators and statements)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "parse_priv.h"

namespace rivr_c {

void CParser::cxxParseBaseList(CStruct* d) {
  do {
    u8 ba = d->isClass ? 2 : 0;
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
    if (k() == T_IDENT && !key() && k(1) == T_ELLIPSIS) {
      Ent* pe = cxxLookupName(peek().s);
      if (pe && pe->k == Ent::Pack && pe->packElems) {
        at += 2;
        for (const CxxTmplArg& pa : *pe->packElems) {
          if (!pa.isType || !pa.ty || pa.ty->plain()->kind != Type::Struct)
            cError(bl, "expected a base class name");
          CStruct* base = (CStruct*)pa.ty->plain()->sd;
          if (base->tmpl && !complete(base->ty) && !base->instantiating)
            instantiateClassTmpl(base->tmpl, base->tmplArgs, bl, false);
          needComplete(base->ty, bl);
          if (base->isFinal)
            cError(bl, "cannot inherit from final class '%s'", S(base->name));
          CStruct::BaseSub bs;
          bs.base = base;
          bs.access = ba;
          bs.isVirtual = isVirt;
          d->cxxBases.push(bs);
          if (!d->cxxBase) {
            d->cxxBase = base;
            d->baseAccess = ba;
          }
        }
        if (!accept(T_COMMA))
          break;
        continue;
      }
    }
    if (acceptKey(K_decltype) || acceptKey(K___decltype)) {
      expect(T_LPAREN);
      unevalDepth++;
      Expr* te = expr();
      baseTy = te->ty->plain();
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
    d->cxxBases.push(bs);
    if (!d->cxxBase) {
      d->cxxBase = base;
      d->baseAccess = ba;
    }
  } while (accept(T_COMMA));
  cxxCollectVbases(d);
}

CxxScope* CParser::cxxLookupScope(Sym s) const {
  if (Ent* td = get(names, s))
    if (td->isTmplParam && td->k == Ent::Typedef && td->ty && td->ty->plain()->kind == Type::Struct &&
        ((CStruct*)td->ty->plain()->sd)->scope)
      return ((CStruct*)td->ty->plain()->sd)->scope;
  for (CxxScope* csc = curClass ? curClass->scope : nullptr; csc && csc->isClass; csc = csc->parent)
    if (CxxScope* r = cxxLookupScopeIn(csc, s))
      return r;
  for (u32 i = blockUsedNs.n; i-- > 0;)
    if (CxxScope* r = cxxLookupScopeIn(blockUsedNs[i].second, s))
      return r;
  for (CxxScope* sc = curNs; sc; sc = sc->parent)
    if (CxxScope* r = cxxLookupScopeIn(sc, s))
      return r;
  if (Ent* t = get(tags, s)) {
    if (t->ty && t->ty->kind == Type::Struct && ((CStruct*)t->ty->sd)->scope)
      return ((CStruct*)t->ty->sd)->scope;
    if (t->tag == K_enum && t->enumScope)
      return t->enumScope;
  }
  if (Ent* td = get(names, s)) {
    if (td->k == Ent::Typedef && td->ty && td->ty->kind == Type::Struct && ((CStruct*)td->ty->sd)->scope)
      return ((CStruct*)td->ty->sd)->scope;
    if (td->k == Ent::Typedef && td->enumScope)
      return td->enumScope;
  }
  return nullptr;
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
      specifiers(dsp);
      Type* dt = dsp.ty ? dsp.ty->plain() : nullptr;
      if (dt && dt->kind == Type::Struct && dt->sd) {
        needComplete(dt, loc());
        sc = ((CStruct*)dt->sd)->scope;
      } else if (dsp.enumScope) {
        sc = dsp.enumScope;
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
        sc = ((CStruct*)inst->ty->plain()->sd)->scope;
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
    if (e && e->k == Ent::AliasTmpl && k(i + 1) == T_LT) {
      TokPos saved = savePos();
      at += i + 1;
      pendingGt = false;
      u32 startAt = at;
      Vec<CxxTmplArg> targs;
      parseTemplateArgs(targs, &e->atmpl->params);
      Ent* inst = instantiateAliasTmpl(e->atmpl, targs, toks[startAt - 1].loc);
      u32 consumed = at - startAt;
      bool split = pendingGt;
      restorePos(saved);
      if (afterOff)
        *afterOff = i + 1 + consumed;
      if (outSplitGt)
        *outSplitGt = split;
      return inst;
    }
    if (CxxClassTmpl* ct = (k(i + 1) == T_LT ? entAsClassTmpl(e) : nullptr)) {
      TokPos saved = savePos();
      at += i + 1;
      pendingGt = false;
      u32 startAt = at;
      Vec<CxxTmplArg> targs;
      parseTemplateArgs(targs, &ct->params);
      bool fwdOnly = pendingGt || k() == T_COMMA || k() == T_GT || k() == T_SHR ||
                     k() == T_STAR || k() == T_AMP || k() == T_ANDAND ||
                     (curClass && curClass->instantiating && (k() == T_SEMI || (k() == T_IDENT && !key())));
      CStruct* inst = instantiateClassTmpl(ct, targs, toks[startAt - 1].loc, fwdOnly);
      u32 consumed = at - startAt;
      bool split = pendingGt;
      restorePos(saved);
      if (afterOff)
        *afterOff = i + 1 + consumed;
      if (outSplitGt)
        *outSplitGt = split;
      return inst->selfEnt;
    }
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
    Ent* t = cxxLookupInScope(sc, s, true);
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
  if (fn && fnBaseDepth && !inTmplArg && k(i + 1) != T_LT) {
    CStruct* fnCls = curCxxFn ? (curCxxFn->owner ? curCxxFn->owner : curCxxFn->friendClass) : nullptr;
    CxxScope* fnNs = curCxxFn ? curCxxFn->scope : nullptr;
    while (fnNs && fnNs->isClass)
      fnNs = fnNs->parent;
    if (curClass == fnCls && (!fnNs || curNs == fnNs)) {
      if (Ent* lv = get(names, s); lv && lv->depth >= fnBaseDepth &&
                                   (lv->k == Ent::Var_ || lv->k == Ent::Enum || lv->k == Ent::Func_ || lv->k == Ent::Overload))
        return nullptr;
    }
    if (Ent* lt = get(tags, s))
      if (lt->depth > 1) {
        if (afterOff)
          *afterOff = i + 1;
        return lt;
      }
  }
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
        break;
      }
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
        break;
      }
    }
  }
  if (k(i + 1) != T_LT) {
    for (CxxScope* sc2 = curNs; sc2 && sc2 != globalNs; sc2 = sc2->parent) {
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
        break;
      }
    }
  }
  Ent* e = cxxLookupName(s);
  if (e) {
    if (e->k == Ent::AliasTmpl && k(i + 1) == T_LT) {
      TokPos saved = savePos();
      at += i + 1;
      pendingGt = false;
      u32 startAt = at;
      Vec<CxxTmplArg> targs;
      parseTemplateArgs(targs, &e->atmpl->params);
      Ent* inst = instantiateAliasTmpl(e->atmpl, targs, toks[startAt - 1].loc);
      u32 consumed = at - startAt;
      bool split = pendingGt;
      restorePos(saved);
      if (afterOff)
        *afterOff = i + 1 + consumed;
      if (outSplitGt)
        *outSplitGt = split;
      return inst;
    }
    if (CxxClassTmpl* ct = (k(i + 1) == T_LT ? entAsClassTmpl(e) : nullptr)) {
      TokPos saved = savePos();
      at += i + 1;
      pendingGt = false;
      u32 startAt = at;
      Vec<CxxTmplArg> targs;
      parseTemplateArgs(targs, &ct->params);
      bool fwdOnly = pendingGt || k() == T_COMMA || k() == T_GT || k() == T_SHR ||
                     k() == T_STAR || k() == T_AMP || k() == T_ANDAND ||
                     (curClass && curClass->instantiating && (k() == T_SEMI || (k() == T_IDENT && !key())));
      CStruct* inst = instantiateClassTmpl(ct, targs, toks[startAt - 1].loc, fwdOnly);
      u32 consumed = at - startAt;
      bool split = pendingGt;
      restorePos(saved);
      if (afterOff)
        *afterOff = i + 1 + consumed;
      if (outSplitGt)
        *outSplitGt = split;
      return inst->selfEnt;
    }
    if (e->k == Ent::Typedef) {
      if (afterOff)
        *afterOff = i + 1;
      return e;
    }
    if (e->k == Ent::ClassTmpl && k(i + 1) == T_IDENT && !key(i + 1) &&
        (k(i + 2) == T_ASSIGN || k(i + 2) == T_LBRACE || k(i + 2) == T_LPAREN)) {
      if (afterOff)
        *afterOff = i + 1;
      return e;
    }
    if (e->k != Ent::ClassTmpl)
      return nullptr;  // value name shadows tag name
  }
  Ent* t = cxxLookupTag(s);
  if (t) {
    if (afterOff)
      *afterOff = i + 1;
    return t;
  }
  return nullptr;
}

void CParser::needComplete(Type* t, const Loc& l) {
  if (cxx && t->plain()->kind == Type::Struct && t->plain()->sd->state != 2) {
    CStruct* cs = (CStruct*)t->plain()->sd;
    if (cs->deferredBodyTok && !cs->instantiating) {
      TokPos sv = savePos();
      CStruct* savedCls = curClass;
      CxxScope* savedNs = curNs;
      CxxFunc* savedFn = curCxxFn;
      Func* savedF = fn;
      curCxxFn = nullptr;
      fn = nullptr;
      curClass = cs->deferredOwner;
      curNs = cs->deferredNs;
      u32 mark = enter();
      Vec<CStruct*> owners;
      for (CStruct* ow = cs->deferredOwner; ow; ow = ow->deferredOwner)
        owners.push(ow);
      for (i32 oi = (i32)owners.n - 1; oi >= 0; oi--)
        for (const auto& b : owners[(u32)oi]->tmplBindings)
          cxxBindTmplArg(b.first, b.second, owners[(u32)oi]->loc);
      at = cs->deferredBodyTok;
      pendingGt = false;
      inTmplArg = false;
      cs->deferredBodyTok = 0;
      cs->instantiating = true;
      if (accept(T_COLON))
        cxxParseBaseList(cs);
      Spec sp;
      sp.packed = cs->deferredPacked;
      sp.align = cs->deferredAlign;
      cxxClassBody(cs, sp);
      cs->instantiating = false;
      leave(mark);
      fn = savedF;
      curCxxFn = savedFn;
      curClass = savedCls;
      curNs = savedNs;
      restorePos(sv);
    } else if (cs->tmpl && (cs->tmpl->hasBody || cs->tmpl->specs.n) && !cs->instantiating) {
      Vec<CxxTmplArg> ta;
      for (const CxxTmplArg& a : cs->tmplArgs)
        ta.push(a);
      instantiateClassTmpl(cs->tmpl, ta, l);
    }
  }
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
  case K___attribute__:
  case K___extension__:
  case K___typeof__:
  case K___builtin_va_list:
  case K__Float16:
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
  case K_decltype:
  case K___decltype:
  case K_alignas:
  case K_thread_local:
  case K_char8_t:
  case K_char16_t:
  case K_char32_t:
  case K_wchar_t: return true;
  default: return false;
  }
  if (cxx) {
    if (cxxLookupTypeAt(n) != nullptr)
      return true;
    if (k(n) == T_IDENT && !key(n)) {
      Ent* e = cxxLookupName(peek(n).s);
      if (e && e->k == Ent::Pack)
        return true;
    }
    if (abbrevAutoArgs && abbrevAutoIdx < abbrevAutoArgs->n) {
      CxxScope* csc = nullptr;
      u32 noff = 0;
      u32 off = n;
      if (peekScopePrefix(off, csc, noff))
        off += noff;
      if (k(off) == T_IDENT && !key(off)) {
        Ent* ce = csc ? cxxLookupInScope(csc, peek(off).s, false) : cxxLookupName(peek(off).s);
        if (ce && ce->k == Ent::VarTmpl && ce->vtmpl && ce->vtmpl->typeTok == 0) {
          u32 after = at + off + 1;
          if (after < toks.n && toks[after].k == T_LT)
            after = skipAngleBrackets(after);
          if (after < toks.n && toks[after].k == T_IDENT && toks[after].s < kw.n && kw[toks[after].s] == K_auto)
            return true;
        }
      }
    }
    return false;
  }
  if (k(n) != T_IDENT)
    return false;
  Ent* e = get(names, peek(n).s);
  return e && e->k == Ent::Typedef;
}

// what only advises, or what rivr does anyway
static const char* const adviceAttrs[] = {
    "abi_tag", "access", "alloc_align", "alloc_size", "artificial", "assume", "assume_aligned", "availability", "btf_decl_tag",
    "btf_type_tag", "carries_dependency", "cdecl", "cold", "copy", "counted_by", "deprecated", "designated_init", "diagnose_if",
    "error", "exclude_from_explicit_instantiation", "externally_visible", "fallthrough", "fd_arg", "fd_arg_read", "fd_arg_write",
    "flatten", "format", "format_arg", "gcc_struct", "hot", "internal_linkage", "leaf", "likely", "malloc", "maybe_unused",
    "no_icf", "no_instrument_function", "no_profile_instrument_function", "no_reorder", "no_sanitize", "no_sanitize_address",
    "no_sanitize_thread", "no_sanitize_undefined", "no_split_stack", "no_stack_limit", "no_stack_protector",
    "nocf_check", "noclone", "nodebug", "nodiscard", "noescape", "noinit", "noipa", "nonnull", "nonstring", "noplt", "noreturn",
    "nothrow", "null_terminated_string_arg", "optimize", "reproducible", "retain", "returns_nonnull", "sentinel", "simd",
    "stack_protect", "sysv_abi", "tls_model", "type_visibility", "unavailable", "uninitialized", "unlikely", "unsequenced",
    "unused", "used", "visibility", "warn_if_not_aligned", "warn_unused", "warn_unused_result", "warning"};
// what changes the meaning of the program
static const char* const missingAttrs[] = {
    "address_space", "alias", "cleanup", "dllexport", "dllimport", "fastcall", "ifunc", "interrupt", "mode", "ms_abi",
    "ms_struct", "naked", "pcs", "regparm", "scalar_storage_order", "signal", "stdcall", "symver", "target_clones", "thiscall",
    "transparent_union", "vector_size", "weak", "weakref"};

// one attribute, its name read already, with its arguments
void CParser::attribute(Sym name, const Loc& al, Spec* sp) {
  std::string_view s = S(name);
  if (s.size() > 4 && s.substr(0, 2) == "__" && s.substr(s.size() - 2) == "__")
    s = s.substr(2, s.size() - 4);
  static constexpr struct {
    std::string_view s;
    bool Spec::* flag;
  } flags[] = {{"constructor", &Spec::ctor}, {"destructor", &Spec::dtor}, {"always_inline", &Spec::alwaysInline}, {"noinline", &Spec::noinline}, {"returns_twice", &Spec::returnsTwice}, {"const", &Spec::isConst}, {"pure", &Spec::isPure}, {"packed", &Spec::packed}, {"may_alias", &Spec::mayAlias}, {"gnu_inline", &Spec::gnuInline}, {"no_unique_address", &Spec::overlaps}};
  for (auto& f : flags)
    if (s == f.s) {
      if (sp)
        sp->*f.flag = true;
      if (k() == T_LPAREN) {
        warnAt(W_ATTRIBUTES, al, "the priority of '%s' is ignored", S(name));
        skipParens();
      }
      return;
    }
  if (s == "aligned") {
    u32 n = cMaxAlign(T);
    if (accept(T_LPAREN)) {
      i64 v = constInt("an alignment");
      expect(T_RPAREN);
      if (v <= 0 || (v & (v - 1)) || v > (1ll << 28))
        cError(al, "not a valid alignment");
      n = (u32)v;
    }
    if (sp && n > sp->align)
      sp->align = n;
    return;
  }
  if (s == "section" && accept(T_LPAREN)) {
    if (k() != T_STR)
      cError(loc(), "expected a section name string");
    Sym sec = string()->sym;
    expect(T_RPAREN);
    if (sp)
      sp->section = sec;
    return;
  }
  if (s == "mode" && sp && sp->store == K_typedef && accept(T_LPAREN)) {
    static constexpr struct {
      std::string_view s;
      u32 bytes;
    } modes[] = {{"QI", 1}, {"byte", 1}, {"HI", 2}, {"SI", 4}, {"DI", 8}};
    std::string_view m = S(ident("a mode"));
    if (m.size() > 4 && m.substr(0, 2) == "__" && m.substr(m.size() - 2) == "__")
      m = m.substr(2, m.size() - 4);
    sp->mode = m == "word" || m == "pointer" ? types.ptrBytes : 0;
    for (auto& x : modes)
      if (m == x.s)
        sp->mode = x.bytes;
    if (!sp->mode)
      cError(al, "the mode '%.*s' is not supported yet", (int)m.size(), m.data());
    expect(T_RPAREN);
    return;
  }
  if (s == "weak" && sp) {
    sp->weak = true;
    return;
  }
  for (const char* m : missingAttrs)
    if (s == m)
      cError(al, "the attribute '%s' is not supported yet", m);
  bool known = false;
  for (const char* a : adviceAttrs)
    known |= s == a;
  if (!known)
    warnAt(W_ATTRIBUTES, al, "unknown attribute '%s' ignored", S(name));
  if (k() == T_LPAREN)
    skipParens();
}

// t with the attributes of a typedef
Type* CParser::typedefType(Type* t, const Spec& sp, const Loc& l) {
  if (sp.mode) {
    if (!t->isInt())
      cError(l, "the attribute 'mode' needs an integer type");
    bool sg = t->plain()->sign;
    t = sp.mode == 1 ? sg ? types.ti8 : types.tu8 : sp.mode == 2 ? sg ? types.ti16 : types.tu16
                                                : sp.mode == 4   ? sg ? types.ti32 : types.tu32
                                                : sg             ? types.ti64
                                                                 : types.tu64;
  }
  if (sp.align && t->kind != Type::Void)
    t = types.aligned(t, sp.align);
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

void CParser::specifiers(Spec& sp) {
  u32 nlong = 0, nshort = 0, nchar = 0, nint = 0, sign = 0, uns = 0, flt = 0, dbl = 0, boolean = 0, vd = 0;
  bool vol = false, atom = false, cplx = false, outerConst = false, refConst = false;
  Type* ty = nullptr;
  Loc l = loc();
  for (;; at++) {
    if (pendingGt)
      break;
    attributes(&sp);
    switch (key()) {
    case K_auto:
      if (cxx) {
        if (abbrevAutoArgs && abbrevAutoIdx < abbrevAutoArgs->n) {
          const CxxTmplArg& aa = (*abbrevAutoArgs)[abbrevAutoIdx++];
          ty = aa.ty;
          sp.rank = aa.rank;
          sp.ptrConst = aa.ptrConst;
          continue;
        }
        sp.isAuto = true;
        ty = types.tvoid;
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
    case K_inline: sp.inl = true; continue;
    case K_constexpr:
    case K_consteval:
      sp.isConstexpr = true;
      sp.inl = true;
      continue;
    case K_constinit: continue;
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
    case K_char8_t:
      ty = types.tu8;
      sp.rank = 4;
      continue;
    case K_char16_t:
      ty = types.tu16;
      sp.rank = 4;
      continue;
    case K_char32_t:
      ty = types.tu32;
      sp.rank = 4;
      continue;
    case K_wchar_t:
      ty = twchar;
      sp.rank = 5;
      continue;
    case K__Alignas:
    case K_alignas: {
      Loc al = loc();
      at++;
      expect(T_LPAREN);
      i64 n = isType() ? (i64)typeName_()->align() : constInt("an alignment");
      if (n < 0 || (n & (n - 1)) || n > 4096)
        cError(al, "not an alignment");
      if (k() != T_RPAREN)
        expect(T_RPAREN);
      if ((u32)n > sp.align)
        sp.align = (u32)n;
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
      std::string_view tn_ = T.name;
      bool hasTls = !T.pe && !T.macho && (tn_ == "x86-64" || tn_ == "arm64" || tn_ == "rv64");
      if (!hasTls)
        cError(loc(), "'_Thread_local' is not supported on target '%s'", T.name);
      sp.tls = true;
      continue;
    }
    case K__Complex: cplx = true; continue;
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
    case K_decltype:
    case K___decltype: {
      bool isDecltype = key() == K_decltype || key() == K___decltype;
      at++;
      expect(T_LPAREN);
      if (isDecltype && acceptKey(K_auto)) {
        sp.isAuto = true;
        ty = types.tvoid;
      } else if (!isDecltype && isType()) {
        ty = typeName_(&sp.rank);
      } else {
        bool isBareId = k() == T_IDENT && k(1) == T_RPAREN;
        unevalDepth++;
        Expr* te = expr();
        ty = te->ty;
        sp.rank = te->cRank;
        if (isDecltype) {
          if (te->cPtrConst)
            sp.ptrConst = true;
          if (te->cXval && te->k != EK::Block) {
            sp.isRef = true;
            sp.isRvalRef = true;
            if (te->cConst)
              refConst = true;
          } else if (te->k == EK::Deref || (!isBareId && isLval(te) && te->k != EK::Field)) {
            sp.isRef = true;
            if (te->cConst)
              refConst = true;
          } else if (te->cConst) {
            sp.cnst = true;
          }
        }
        unevalDepth--;
      }
      if (k() != T_RPAREN)
        expect(T_RPAREN);
      continue;
    }
    default: break;
    }
    if (!ty && !(nlong | nshort | nchar | nint | sign | uns | flt | dbl | boolean | vd)) {
      if (cxx && k() == T_IDENT && std::string_view(S(peek().s)) == "__underlying_type" && k(1) == T_LPAREN) {
        at += 2;
        u8 urk = 0;
        ty = typeName_(&urk);
        sp.rank = urk;
        expect(T_RPAREN);
        at--;
        continue;
      }
      if (cxx && abbrevAutoArgs && abbrevAutoIdx < abbrevAutoArgs->n) {
        TokPos sv = savePos();
        CxxScope* csc = nullptr;
        u32 noff = 0;
        if (peekScopePrefix(0, csc, noff))
          at += noff;
        if (k() == T_IDENT && !key()) {
          Ent* ce = csc ? cxxLookupInScope(csc, peek().s, false) : cxxLookupName(peek().s);
          if (ce && ce->k == Ent::VarTmpl && ce->vtmpl && ce->vtmpl->typeTok == 0) {
            at++;
            if (k() == T_LT)
              at = skipAngleBrackets(at);
            if (key() == K_auto) {
              const CxxTmplArg& aa = (*abbrevAutoArgs)[abbrevAutoIdx++];
              ty = aa.ty;
              sp.rank = aa.rank;
              sp.ptrConst = aa.ptrConst;
              continue;
            }
          }
        }
        restorePos(sv);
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
          ty = e->ty;
          if (e->enumScope)
            sp.enumScope = e->enumScope;
          if (e->k == Ent::Typedef) {
            sp.ptrConst |= e->ptrConst;
            sp.rank = e->rank;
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
      } else if (k() == T_IDENT && !key()) {
        Ent* e = get(names, peek().s);
        if (e && e->k == Ent::Typedef) {
          ty = e->ty;
          sp.cnst |= e->cnst;
          sp.ptrConst |= e->ptrConst;
          sp.rank = e->rank;
          continue;
        }
      }
    }
    break;
  }
  if (sp.tls && sp.store && sp.store != K_static && sp.store != K_extern)
    cError(l, "'_Thread_local' can only be combined with 'static' or 'extern'");
  u32 basic = nlong + nshort + nchar + nint + sign + uns + flt + dbl + boolean + vd;
  if (cplx && !ty && !basic)
    dbl = 1, basic = 1;
  if (ty ? basic : !basic)
    cError(l, ty ? "conflicting types" : "expected a type, found '%s'", at < toks.n ? S(peek().s) : "end of file");
  if (!ty) {
    bool ok = sign + uns <= 1 && nint <= 1 && nlong <= 2 && nshort + nchar + flt + dbl + boolean + vd <= 1;
    if (flt || boolean || vd)
      ok &= basic == 1;
    if (dbl)
      ok &= basic == 1 + nlong && nlong <= 1;
    if (nchar)
      ok &= basic == 1 + sign + uns;
    if (nshort)
      ok &= !nlong;
    if (!ok)
      cError(l, "not a combination of type specifiers");
    ty = vd           ? types.tvoid
         : boolean    ? types.tbool
         : flt        ? types.tf32
         : dbl        ? (nlong ? tldouble : types.tf64)
         : nchar      ? (uns ? types.tu8 : sign ? types.ti8
                                                : tchar)
         : nshort     ? (uns ? types.tu16 : types.ti16)
         : nlong == 2 ? (uns ? types.tu64 : types.ti64)
         : nlong      ? (uns ? tulong : tlong)
                      : (uns ? types.tu32 : types.ti32);
    if (nlong == 1 && !dbl)
      sp.rank = 1;
    else if (nlong == 2)
      sp.rank = 2;
    else if (nchar && !sign && !uns)
      sp.rank = 3;
  }
  if (cplx)
    ty = complexType(ty, l);
  if (sp.isRef)
    sp.cnst = refConst;
  else if (outerConst)
    sp.cnst = true;
  sp.ty = atom ? atomicType(ty, l) : (vol && !sp.isRef) ? types.volat(ty)
                                                        : ty;
  if (cxx && isFnType(sp.ty) && !sp.isRef)
    sp.cnst = false;
}

Type* CParser::enumType() {
  at++;
  Spec esp;
  attributes(&esp);
  bool scoped = cxx && (acceptKey(K_class) || acceptKey(K_struct));
  Loc l = loc();
  Sym tag = k() == T_IDENT && !key() ? toks[at++].s : 0;
  Type* under = nullptr;
  if (k() == T_COLON && (cxx || isType(1))) {
    at++;
    under = typeName_()->plain();
  }
  if (!accept(T_LBRACE)) {
    Ent* e = tag ? (cxx ? cxxLookupTag(tag) : get(tags, tag)) : nullptr;
    if (!e && cxx && tag && under) {
      e = bind(tag, Ent::Tag, under, l);
      e->tag = K_enum;
      CxxScope* esc = A.make<CxxScope>();
      esc->name = tag;
      esc->isScopedEnum = scoped;
      esc->parent = curClass ? curClass->scope : curNs;
      e->enumScope = esc;
      cxxRecordScope(tag, e, true);
      return under;
    }
    if (!e || e->tag != K_enum)
      cError(l, "unknown enum '%s'", S(tag));
    return e->ty;
  }
  CxxScope* esc = nullptr;
  if (cxx && tag) {
    Ent* prev = curClass ? curClass->scope->findTag(tag) : (fn ? get(tags, tag) : curNs->findTag(tag));
    if (prev && prev->tag == K_enum && prev->enumScope)
      esc = prev->enumScope;
    else {
      esc = A.make<CxxScope>();
      esc->name = tag;
      esc->isScopedEnum = scoped;
      esc->parent = curClass ? curClass->scope : curNs;
    }
  }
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
    Type* ety = under              ? under
                : v == (i64)(i32)v ? types.ti32
                : v == (i64)(u32)v ? types.tu32
                : big              ? types.tu64
                                   : types.ti64;
    Ent* e = nullptr;
    if (scoped) {
      e = A.make<Ent>();
      e->k = Ent::Enum;
      e->ty = ety;
      e->val = v;
      e->enumScope = esc;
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
        e->enumScope = esc;
        e->depth = depth;
        e->loc = nl;
        cxxRecordScope(s, e, false);
      } else {
        e = bind(s, Ent::Enum, ety, nl);
        e->val = v;
        e->enumScope = esc;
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
    if (!t && (esp.packed || x->bits >= 32) && holding(x->bits))
      t = !neg ? x : x->bits == 8 ? types.ti8
                 : x->bits == 16  ? types.ti16
                 : x->bits == 32  ? types.ti32
                                  : types.ti64;
  if (cxx || (!under && (t->bits == 64 || (t->bits == 32 && !t->sign && most > INT32_MAX))))
    for (Ent* ee : es)
      ee->ty = t;
  if (tag) {
    Ent* e = nullptr;
    if (cxx && !fn && (curClass || curNs != globalNs)) {
      e = A.make<Ent>();
      e->k = Ent::Tag;
      e->ty = t;
      e->tag = K_enum;
      e->enumScope = esc;
      e->depth = depth;
      e->loc = l;
      cxxRecordScope(tag, e, true);
    } else {
      e = bind(tag, Ent::Tag, t, l);
      e->tag = K_enum;
      e->enumScope = esc;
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
    i64 n = isType() ? (i64)typeName_()->align() : constInt("an alignment");
    if (n < 0 || (n & (n - 1)) || n > 4096)
      cError(al, "not an alignment");
    expect(T_RPAREN);
    if ((u32)n > sp.align)
      sp.align = (u32)n;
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
  if (!e && cxx && tag && !def && k() != T_SEMI)
    e = cxxLookupTag(tag);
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
      d->scope = A.make<CxxScope>();
      d->scope->name = d->name;
      d->scope->isClass = true;
      d->scope->cls = d;
      d->scope->parent = curClass ? curClass->scope : curNs;
      d->scope->internal = fn && !fn->pub;
    }
    if (tag) {
      Ent* te = bind(tag, Ent::Tag, t, l);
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
  u64 bit = 0, size = 0, packed = 0, whole = 0;
  Vec<Field> fs;
  d->align = minAlign;
  bool parts = false;
  // the end of what is not a virtual base
  auto endParts = [&]() {
    parts = true;
    d->nvSize = size;
    d->nvAlign = d->align;
    if (!cxx || d->layoutPod)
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
    if (x.isVirtBase && !parts)
      endParts();
    bool pk = (structPacked || x.packed) && (!cxx || t->plain()->kind != Type::Struct || ((CStruct*)t->plain()->sd)->layoutPod);
    // #pragma pack replaces a bit-field's packed attribute
    u32 al = pk && !(x.isBit && (!x.bits || d->pack)) ? 1u : t->align();
    if (x.align > al)
      al = x.align;
    if (d->isUnion)
      bit = 0;
    CStruct* part = cxx && (x.isBase || x.overlaps) && !x.isBit && t->plain()->kind == Type::Struct ? (CStruct*)t->plain()->sd : nullptr;
    if (x.isBase)
      al = part->layoutPod ? part->align : part->nvAlign;
    if (d->pack && al > d->pack)
      al = d->pack;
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
      if (!d->isUnion) {
        bit = alignUp(bit, t->align() * 8);
        if (bit > MAX_OBJ_BITS)
          cError(d->loc, "%s '%s' is too large", d->what(), S(d->name));
      }
      if ((bit + 7) / 8 > size)
        size = (bit + 7) / 8;
      if (unnamed && t->align() > d->align)
        d->align = t->align();
      continue;
    }
    if (x.bits) {
      u64 unit = t->size() * 8, pad = 0;
      if (cxx && x.bits > unit) {
        // wider than its type (ABI 2.4): aligned as the largest integer it holds, the rest padding
        u32 big = types.ptrBytes;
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
      if (!pk && !d->pack && bit % (t->align() * 8) + x.bits > unit)
        bit = alignUp(bit, t->align() * 8);
      if (bit > MAX_OBJ_BITS || x.bits > MAX_OBJ_BITS - bit)
        cError(d->loc, "%s '%s' is too large", d->what(), S(d->name));
      x.bit = (u32)bit;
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
  u64 finalSize = alignUp(size > whole ? size : whole, d->align);
  if (finalSize > MAX_OBJ_SIZE)
    cError(d->loc, "%s '%s' is too large", d->what(), S(d->name));
  d->size = finalSize;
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
    StrBuf nm;
    nm.put("operator\"\"");
    if (k() == T_IDENT)
      nm.put(S(toks[at++].s));
    return nm.intern();
  }
  default: cError(l, "unsupported operator overload");
  }
}

Type* CParser::typeName_(u8* rankOut, bool* isRefOut, bool* isConstOut,
                         bool* isRvalRefOut, bool* ptrConstOut, CxxScope** enumScopeOut,
                         bool ptrRank, bool* isAutoOut) {
  Spec sp;
  specifiers(sp);
  if (sp.store || sp.tls)
    cError(loc(), "a type name has no storage class");
  Declor d;
  declarator(sp.ty, sp.cnst, d, sp.isRef, sp.isRvalRef, false);
  if (d.name)
    cError(d.loc, "unexpected name '%s'", S(d.name));
  if (rankOut)
    *rankOut = (d.ty == sp.ty ||
                (ptrRank && (d.ty->plain()->kind == Type::Ptr || d.ty->plain()->kind == Type::Array) &&
                 d.ty->plain()->elem->plain() == sp.ty->plain()))
                   ? sp.rank
                   : 0;
  if (isRefOut)
    *isRefOut = d.isRef;
  if (isConstOut)
    *isConstOut = d.cnst;
  if (isRvalRefOut)
    *isRvalRefOut = d.isRvalRef;
  if (ptrConstOut)
    *ptrConstOut = d.ptrConst || (d.ty == sp.ty && sp.ptrConst);
  if (enumScopeOut)
    *enumScopeOut = d.ty == sp.ty ? sp.enumScope : nullptr;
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
  bool ptrConst = false;
  bool isRef = initRef;
  bool isRvalRef = initRvalRef;
  for (;;) {
    attributes();
    if (cxx) {
      CxxScope* qsc = nullptr;
      u32 nextOff = 0;
      if (peekScopePrefix(0, qsc, nextOff) && qsc->isClass && qsc->cls && k(nextOff) == T_STAR) {
        at += nextOff + 1;
        t = memberPtrType(qsc->cls, t);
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
        t = memberPtrType(cls, t);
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
      ptrConst = cnst;
      t = ptrTo(t);
      cnst = false;
      isRef = false;
      isRvalRef = false;
      for (;; at++)
        if (key() == K_const)
          cnst = true;
        else if (key() == K__Atomic)
          t = atomicType(t, loc());
        else if (key() == K_volatile)
          t = types.volat(t);
        else if (key() != K_restrict)
          break;
      continue;
    }
    if (cxx && accept(T_ANDAND)) {
      if (!isRef) {
        isRef = true;
        isRvalRef = true;
      }
      continue;
    }
    if (cxx && accept(T_AMP)) {
      isRef = true;
      isRvalRef = false;
      continue;
    }
    break;
  }
  bool isMemPtrParen = false;
  if (cxx && k() == T_LPAREN) {
    CxxScope* qsc = nullptr;
    u32 nextOff = 0;
    if ((peekScopePrefix(1, qsc, nextOff) && k(1 + nextOff) == T_STAR) ||
        (k(1) == T_IDENT && !key(1) && k(2) == C_DCOLON && k(3) == T_STAR))
      isMemPtrParen = true;
  }
  if (k() == T_LPAREN &&
      (isMemPtrParen ||
       (k(1) != T_RPAREN && !isType(1) &&
        !(cxx && (k(1) == T_IDENT && !key(1) && k(2) != T_RPAREN && k(2) != T_LBRACK && k(2) != T_LPAREN))))) {
    u32 in = at;
    skipParens();
    Vec<Param_> ps;
    t = suffix(t, &ps, cnst, false, isRef, &d, isRvalRef, ptrConst);
    u32 end = at;
    at = in + 1;
    declarator(t, cnst, d);
    expect(T_RPAREN);
    at = end;
    if (!d.params.n && ps.n)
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
  } else if (k() == T_IDENT && !key()) {
    d.name = toks[at++].s;
  }
  d.params.clear();
  d.isRef = isRef;
  d.isRvalRef = isRvalRef;
  d.ptrConst = ptrConst;
  CStruct* savedCls = curClass;
  if (d.qualScope && d.qualScope->isClass && d.qualScope->cls)
    curClass = d.qualScope->cls;
  d.ty = suffix(t, &d.params, cnst, false, isRef, &d, isRvalRef, ptrConst);
  curClass = savedCls;
  d.cnst |= cnst;
}

Type* CParser::suffix(Type* t, Vec<Param_>* params, bool cnst, bool param, bool retRef, Declor* decl,
                      bool retRvalRef, bool retPtrConst) {
  Loc l = loc();
  Depth _d(*this, l);
  if (accept(T_LBRACK)) {
    while (key() == K_static || key() == K_const || key() == K_restrict || key() == K_volatile ||
           key() == K__Atomic)
      at++;
    u64 n = 0;
    Expr* vlaLen = nullptr;
    if (param) {
      // a parameter is a pointer, its length is not used
      for (u32 nest = 0; at < toks.n && (nest || k() != T_RBRACK); at++) {
        nest += k() == T_LBRACK;
        nest -= k() == T_RBRACK;
      }
    } else if (paramDepth && k() == T_STAR && k(1) == T_RBRACK) {
      // of unspecified length, in a prototype
      at++;
      vlaLen = num(1, tuintptr(), l);
    } else if (k() != T_RBRACK) {
      Expr* e = fold(assignment());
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
    t = suffix(t, nullptr, cnst);
    if (isFnType(t))
      cError(l, "an array of functions");
    needComplete(t, l);
    if (vlaLen || isVla(t))
      return vlaArray(t, vlaLen ? vlaLen : num(n, tuintptr(), l));
    u64 es = t->size();
    if (n > MAX_OBJ_SIZE || (es && n > MAX_OBJ_SIZE / es))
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
      if (!cxx)
        ts.push(tnoproto);
    } else if (key() == K_void && k(1) == T_RPAREN) {
      at++;
    } else {
      bool sawDef = false;
      paramDepth += !cxx;
      do {
        if (accept(T_ELLIPSIS)) {
          ts.push(tdots);
          break;
        }
        // C++11 parameter pack expansion: [const] Pack [*|&|&&] ... [name]
        if (cxx) {
          u32 pSave = at;
          bool pConst = false;
          while (key() == K_const || key() == K_volatile || key() == K_typename) {
            if (key() == K_const)
              pConst = true;
            at++;
          }
          Ent* pkEnt = (k() == T_IDENT && !key()) ? cxxLookupName(peek().s) : nullptr;
          if (pkEnt && pkEnt->k == Ent::Pack) {
            at++;
            u32 ptrs = 0;
            bool pRef = false, pRval = false;
            for (;;) {
              if (accept(T_STAR)) {
                ptrs++;
                pRef = false;
                pRval = false;
              } else if (accept(T_ANDAND)) {
                if (!pRef) {
                  pRef = true;
                  pRval = true;
                }
              } else if (accept(T_AMP)) {
                pRef = true;
                pRval = false;
              } else if (key() == K_const) {
                pConst = true;
                at++;
              } else {
                break;
              }
            }
            if (accept(T_ELLIPSIS)) {
              Sym pName = (k() == T_IDENT && !key()) ? toks[at++].s : 0;
              u32 nElem = pkEnt->packElems ? pkEnt->packElems->n : 0;
              if (nElem == 0 && pName && decl)
                decl->emptyPacks.push(pName);
              for (u32 pi = 0; pi < nElem; pi++) {
                const CxxTmplArg& ea = (*pkEnt->packElems)[pi];
                Type* et = ea.ty;
                bool eRef = ea.isRef, eRval = ea.isRvalRef, eCnst = ea.cnst || pConst;
                for (u32 j = 0; j < ptrs; j++) {
                  et = ptrTo(et);
                  eRef = false;
                  eRval = false;
                }
                if (pRef) {
                  if (pRval) {
                    if (!eRef) {
                      eRef = true;
                      eRval = true;
                    }
                  } else {
                    eRef = true;
                    eRval = false;
                  }
                }
                if (!eRef)
                  et = et->kind == Type::Array ? types.ptr(et->elem) : isFnType(et) ? et->elem
                                                                                    : et;
                Sym elemName = pName ? strtab.internf("%s__%u", S(pName), pi) : 0;
                ps.push(Param_{elemName, et, l, ea.rank, eRef, eRval, eCnst, false, 0, 0, pName});
                ts.push(eRef ? types.ptr(et->plain()) : et->plain());
              }
              continue;
            }
          }
          at = pSave;
        }
        attributes();
        if (!isType())
          cError(loc(), "expected a parameter's type, found '%s'", S(peek().s));
        Spec sp;
        specifiers(sp);
        if (sp.tls)
          cError(loc(), "'_Thread_local' is not allowed on a parameter");
        Declor d;
        paramDeclarator(sp.ty, sp.cnst, d, sp.isRef, sp.isRvalRef);
        d.ptrConst |= sp.ptrConst;
        Type* p = d.ty;
        if (!d.isRef)
          p = p->kind == Type::Array ? types.ptr(p->elem) : isFnType(p) ? p->elem
                                                                        : p;
        if (p->kind == Type::Void)
          cError(d.loc, "a parameter of type void");
        attributes();
        u32 defStart = 0, defEnd = 0;
        if (cxx && accept(T_ASSIGN)) {
          sawDef = true;
          defStart = at;
          u32 nest = 0;
          while (at < toks.n && (nest || (k() != T_COMMA && k() != T_RPAREN))) {
            if (k() == T_LPAREN || k() == T_LBRACK || k() == T_LBRACE)
              nest++;
            else if (k() == T_RPAREN || k() == T_RBRACK || k() == T_RBRACE)
              nest--;
            at++;
          }
          defEnd = at;
        } else if (sawDef) {
          cError(d.loc, "missing default argument on parameter");
        }
        ps.push(Param_{d.name, p, d.loc,
                       (p == sp.ty || (p->plain()->kind == Type::Ptr && p->plain()->elem->plain() == sp.ty->plain()))
                           ? sp.rank
                           : (u8)0,
                       d.isRef, d.isRvalRef, d.cnst,
                       d.ptrConst || (p == sp.ty && sp.ptrConst), defStart, defEnd, 0,
                       p == sp.ty ? sp.enumScope : nullptr});
        if (!cxx) {
          Param_& q = ps.back();
          q.ptrConst |= d.ty->kind == Type::Array && d.cnst;
          // the arrays' lengths after it may use it
          q.var = A.make<Var>();
          q.var->name = d.name;
          q.var->ty = p;
          q.var->loc = d.loc;
          q.var->mut = q.var->param = true;
          if (d.name)
            bindParam(q);
        }
        ts.push(d.isRef ? types.ptr(p->plain()) : fixedType(p->plain()));
      } while (accept(T_COMMA));
      paramDepth -= !cxx;
    }
    expect(T_RPAREN);
    if (cxx && decl) {
      while (key() == K_const || key() == K_volatile || key() == K_noexcept || key() == K_throw ||
             key() == K_requires || k() == T_AMP || k() == T_ANDAND || isCtxKey("override") || isCtxKey("final")) {
        if (key() == K_const)
          decl->isConstMethod = true;
        else if (key() == K_volatile)
          decl->isVolatileMethod = true;
        else if (k() == T_AMP)
          decl->refQual = 1;
        else if (k() == T_ANDAND)
          decl->refQual = 2;
        else if (key() == K_noexcept || key() == K_throw) {
          at++;
          if (k() == T_LPAREN)
            skipParens();
          continue;
        } else if (key() == K_requires) {
          decl->reqTok = at + 1;
          cxxSkipRequiresClause();
          continue;
        }
        at++;
      }
      if (k() == T_ASSIGN && k(1) == C_NUM && std::string_view(S(peek(1).s)) == "0") {
        decl->isPure = true;
        at += 2;
      }
      // C++11 trailing return type: auto f(...) -> Ret (parameter names are in scope)
      if (accept(C_ARROW)) {
        if (decl)
          decl->hasTrailingRet = true;
        CStruct* savedArrowCls = curClass;
        if (decl && decl->qualScope && decl->qualScope->isClass && decl->qualScope->cls)
          curClass = decl->qualScope->cls;
        for (const Param_& pm : ps) {
          if (!pm.name)
            continue;
          Ent* pe = bind(pm.name, Ent::Var_, pm.ty, pm.loc);
          Var* pv = A.make<Var>();
          pv->name = pm.name;
          pv->ty = pm.isRef ? types.ptr(pm.ty->plain()) : pm.ty->plain();
          pv->loc = pm.loc;
          pe->var = pv;
          pe->cnst = pm.isConst;
          pe->ptrConst = pm.ptrConst;
          pe->isRef = pm.isRef;
          pe->isRvalRef = pm.isRvalRef;
          pe->rank = pm.rank;
          pe->isTmplParam = true;
        }
        bool rRef = false, rCnst = false, rRval = false, rPtrCnst = false;
        u8 rRank = 0;
        CxxScope* rEsc = nullptr;
        t = typeName_(&rRank, &rRef, &rCnst, &rRval, &rPtrCnst, &rEsc, true);
        retRef = rRef;
        retRvalRef = rRval;
        retPtrConst = rPtrCnst;
        decl->isRef = rRef;
        decl->isRvalRef = rRval;
        decl->cnst = rCnst;
        decl->ptrConst = rPtrCnst;
        decl->retRank = rRank;
        decl->retEnumScope = rEsc;
        cnst = rCnst;
        curClass = savedArrowCls;
        while (isCtxKey("override") || isCtxKey("final"))
          at++;
        if (k() == T_ASSIGN && k(1) == C_NUM && std::string_view(S(peek(1).s)) == "0") {
          decl->isPure = true;
          at += 2;
        }
      }
    }
    curClass = savedParamCls;
    leave(mark);
    if (params)
      *params = std::move(ps);
    t = suffix(t, nullptr, cnst);
    if (!retRef && (isFnType(t) || t->kind == Type::Array))
      cError(l, "a function cannot give a function or an array");
    Type* retAst = retRef ? types.ptr(t->plain()) : t->plain();
    ts.push(retAst);
    for (Type* x : ts)
      if (x == types.tf16)
        cError(l, "_Float16 parameters and results are not supported yet");
    ts.pop();
    Type* fnPtr = types.fn(retAst, ts);
    if (cxx && retRef)
      fnPtr = fnWithRetRef(fnPtr, (u8)(1 | (retRvalRef ? 2 : 0) | (cnst ? 4 : 0) | (retPtrConst ? 8 : 0)));
    return fnTypeOf(fnPtr);
  }
  return t;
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
      t = ptrTo(t);
      cnst = false;
    } else if (key() == K_const) {
      cnst = true;
      at++;
    } else if (key() == K__Atomic) {
      t = atomicType(t, loc());
      at++;
    } else if (key() == K_volatile) {
      t = types.volat(t);
      at++;
    } else if (key() == K_restrict) {
      at++;
    } else {
      break;
    }
  d.loc = loc();
  if (k() == T_IDENT)
    d.name = toks[at++].s;
  d.ty = suffix(t, nullptr, cnst, true);
}

Expr* CParser::rv(Expr* e) {
  if (e->k == EK::Index && e->a && e->a->k == EK::Str && e->b && e->b->k == EK::Int) {
    i64 idx = (i64)e->b->ival;
    std::string_view sv = strtab.str(e->a->sym);
    if (idx >= 0 && (u64)idx <= sv.size()) {
      u8 ch = (u64)idx < sv.size() ? (u8)sv[(size_t)idx] : 0;
      return num((u64)(e->ty->plain()->sign ? (i64)(i8)ch : (i64)ch), e->ty->plain(), e->loc);
    }
  }
  if (cxx && e->k == EK::Name && e->var && e->var->value &&
      (e->var->value->k == EK::Int || e->var->value->k == EK::Float)) {
    if (e->var->value->k == EK::Float)
      return e->var->value;
    return num(e->var->value->ival, e->ty->plain(), e->loc);
  }
  if (isVla(e->ty))
    return retype(vlaPtr(e), types.ptr(e->ty->elem));
  if (isFnType(e->ty))
    return e->k == EK::Deref ? retype(e->a, e->ty->elem) : addrOf(e, e->ty->elem);
  if (e->ty->kind == Type::Array) {
    Expr* r = addrOf(e, types.ptr(e->ty->elem));
    r->cRank = e->cRank;
    r->cPtrConst = e->cConst || e->k == EK::Str;
    return r;
  }
  if (e->ty->atom && isLval(e))
    return atomLoad(addrOf(e, types.ptr(e->ty)), e->ty->plain(), e->loc);
  if (isBits(e)) {
    const BitRef& r = bitRefs[(u32)e->ival];
    Sym bitEnum = getExprEnum(e);
    if (r.byByte) {
      Vec<Stmt*> ss;
      Expr* base = r.unit;
      if (base->ty->kind == Type::Ptr) {
        if (base->k != EK::Name) {
          Var* p = newVar(0, base->ty->plain(), base->loc);
          ss.push(let(p, base, base->loc));
          base = nameOf(p, base->loc);
        }
      } else {
        base = once(base, ss);
      }
      u32 n = r.bits > 32 ? 64 : 32;
      Type* ut = n == 64 ? types.tu64 : types.tu32;
      Type* bt = r.vol ? types.volat(types.tu8) : types.tu8;
      u64 b0 = r.shift / 8, b1 = (r.shift + r.bits - 1) / 8;
      Expr* acc = nullptr;
      for (u64 b = b0; b <= b1; b++) {
        u32 lo = b == b0 ? r.shift % 8 : 0;
        u32 hi = b == b1 ? (r.shift + r.bits - 1) % 8 : 7;
        u32 cnt = hi - lo + 1;
        Expr* bv = cast(field(field(base, bitUnitUnion(1), b, e->loc), bt, 0, e->loc), ut);
        if (T.bigEndian) {
          u32 bsh = 7 - hi;
          if (bsh)
            bv = shift(T_SHR, bv, bsh);
          if (cnt < 8 - bsh)
            bv = mkBin(T_AMP, bv, num((1ull << cnt) - 1, ut, e->loc), ut, e->loc);
          u32 vpos = (r.shift + r.bits) - (u32)(b * 8 + hi + 1);
          if (vpos)
            bv = shift(T_SHL, bv, vpos);
        } else {
          if (lo)
            bv = shift(T_SHR, bv, lo);
          if (cnt < 8 - lo)
            bv = mkBin(T_AMP, bv, num((1ull << cnt) - 1, ut, e->loc), ut, e->loc);
          u32 vpos = (u32)(b * 8 + lo) - r.shift;
          if (vpos)
            bv = shift(T_SHL, bv, vpos);
        }
        acc = acc ? mkBin(T_PIPE, acc, bv, ut, e->loc) : bv;
      }
      if (e->ty->sign)
        acc = shift(T_SHR, cast(shift(T_SHL, acc, n - r.bits), n == 64 ? types.ti64 : types.ti32), n - r.bits);
      Expr* res = cast(acc, e->ty->plain());
      Expr* out = ss.n ? seq(ss, res) : res;
      if (bitEnum)
        setExprEnum(out, bitEnum);
      return out;
    }
    u32 n = r.unit->ty->bits > 32 ? 64 : 32;
    Type* ut = n == 64 ? types.tu64 : types.tu32;
    Expr* x = cast(r.unit, ut);
    if (!e->ty->sign && r.shift == 0) {
      if (r.bits < r.unit->ty->bits)
        x = mkBin(T_AMP, x, num((1ull << r.bits) - 1, ut, e->loc), ut, e->loc);
      Expr* out = cast(x, e->ty->plain());
      if (bitEnum)
        setExprEnum(out, bitEnum);
      return out;
    }
    x = shift(T_SHL, x, n - r.shift - r.bits);
    x = shift(T_SHR, cast(x, e->ty->sign ? (n == 64 ? types.ti64 : types.ti32) : ut), n - r.bits);
    Expr* out = cast(x, e->ty->plain());
    if (bitEnum)
      setExprEnum(out, bitEnum);
    return out;
  }
  if (e->ty->plain() == tldouble)
    noLongDouble(e->ty, e->loc);
  return e;
}

Expr* CParser::cast(Expr* e, Type* t) {
  t = t->plain();
  Type* f = e->ty->plain();
  if (f == t)
    return e;
  if (cxx)
    if (Expr* c = cxxMemberPtrCast(e, t, true))
      return c;
  checkFloatCast(f, t, e->loc);
  if (e->k == EK::Float && t->isFloat())
    return fnum(fval(e), t, e->loc);
  if (e->k == EK::Int && t->isFloat())
    return intToFloatConst(e, t);
  if (e->k == EK::Float && t->isInt()) {
    long double dv = fval(e);
    return num(t->sign ? (u64)(i64)dv : (u64)dv, t, e->loc);
  }
  if (t->kind == Type::Void)
    return retypeVoid(e);
  if (cxx && t->kind == Type::Ptr && f->kind == Type::Ptr && t->elem->plain()->kind == Type::Struct && f->elem->plain()->kind == Type::Struct) {
    CStruct *to = (CStruct*)t->elem->plain()->sd, *from = (CStruct*)f->elem->plain()->sd;
    if (to != from && isBaseOf(to, from))
      return cxxToBase(e, to, e->loc, true);
    if (to != from && isBaseOf(from, to))
      return cxxToDerived(e, to, e->loc, true);
  }
  if (Type* te = complexElemOf(t))
    return makeComplex(e, t, te, e->loc);
  if (Type* fe = complexElemOf(f)) {
    if (t->kind == Type::Bool)
      return mkBin(T_OROR, isTrue(field(e, fe, 0, e->loc)), isTrue(field(e, fe, fe->size(), e->loc)), types.tbool, e->loc);
    if (t->isNum())
      return cast(field(e, fe, 0, e->loc), t);
  }
  if (cxx && t->kind == Type::Struct && f->kind == Type::Struct) {
    if (isBaseOf((CStruct*)t->sd, (CStruct*)f->sd)) {
      if (isLval(e))
        return deref(cxxToBase(addrOf(e, types.ptr(f)), (CStruct*)t->sd, e->loc), e->loc);
      Vec<Stmt*> pre;
      Var* tmp = newVar(strtab.internf("__sl_%u", statics++), f, e->loc);
      tmp->mem = true;
      pre.push(let(tmp, e, e->loc));
      return seq(pre, deref(cxxToBase(addrOf(nameOf(tmp, e->loc), types.ptr(f)), (CStruct*)t->sd, e->loc), e->loc));
    }
  }
  if (cxx && f->kind == Type::Struct) {
    if (Expr* c = cxxTryConvOp(e, t, true, e->loc))
      return c;
  }
  if (cxx && t->kind == Type::Struct) {
    if (Expr* c = cxxTryConvCtor(e, (CStruct*)t->sd, true, e->loc))
      return c;
  }
  if (!isScalar(f) || !isScalar(t) || (f->isFloat() && isPtr(t)) || (isPtr(f) && t->isFloat()))
    cError(e->loc, "cannot convert %s to %s", tn(f), tn(t));
  if (t->kind == Type::Bool)
    return isTrue(e);
  if (e->k == EK::Int && !isPtr(t)) {
    if (!t->isFloat())
      return num(e->ival, t, e->loc);
    return intToFloatConst(e, t);
  }
  if (e->k == EK::Float) {
    long double v = fval(e);
    if (t->isFloat())
      return fnum(v, t, e->loc);
    if (t->isInt() && v >= -9223372036854775808.0 && v < 18446744073709551616.0)
      return num(v < 0 ? (u64)(i64)v : (u64)v, t, e->loc);
  }
  // _Bool and floats through int
  if (f->kind == Type::Bool && t->isFloat())
    e = retype(e, types.ti32);
  if (isPtr(t) && isInt(f) && f->size() < types.ptrBytes)
    e = cast(e, f->sign ? tintptr() : tuintptr());
  return retype(e, t);
}

Expr* CParser::convert(Expr* e, Type* t, const char* what) {
  if (cxx && t->plain()->kind == Type::Struct && e->ty->plain()->kind == Type::Array)
    if (Expr* c = cxxTryConvCtor(e, (CStruct*)t->plain()->sd, false, e->loc))
      return c;
  e = rv(e);
  t = t->plain();
  Type* f = e->ty->plain();
  if (f == t)
    return e;
  if (cxx)
    if (Expr* c = cxxMemberPtrCast(e, t, false))
      return c;
  checkFloatCast(f, t, e->loc);
  if (e->k == EK::Float && t->isFloat())
    return fnum(fval(e), t, e->loc);
  if (e->k == EK::Int && t->isFloat())
    return intToFloatConst(e, t);
  if (e->k == EK::Float && t->isInt()) {
    long double dv = fval(e);
    return num(t->sign ? (u64)(i64)dv : (u64)dv, t, e->loc);
  }
  if (Type* te = complexElemOf(t))
    return makeComplex(e, t, te, e->loc);
  if (Type* fe = complexElemOf(f)) {
    if (t->kind == Type::Bool)
      return mkBin(T_OROR, isTrue(field(e, fe, 0, e->loc)), isTrue(field(e, fe, fe->size(), e->loc)), types.tbool, e->loc);
    if (t->isNum())
      return cast(field(e, fe, 0, e->loc), t);
  }
  if (cxx && t->kind == Type::Ptr && f->kind == Type::Ptr &&
      t->elem->plain()->kind == Type::Struct && f->elem->plain()->kind == Type::Struct) {
    if (isBaseOf((CStruct*)t->elem->plain()->sd, (CStruct*)f->elem->plain()->sd))
      return cxxToBase(e, (CStruct*)t->elem->plain()->sd, e->loc, true);
  }
  if (cxx && t->kind == Type::Struct && f->kind == Type::Struct) {
    if (isBaseOf((CStruct*)t->sd, (CStruct*)f->sd)) {
      if (isLval(e))
        return deref(cxxToBase(addrOf(e, types.ptr(f)), (CStruct*)t->sd, e->loc), e->loc);
      Vec<Stmt*> pre;
      Var* tmp = newVar(strtab.internf("__sl_%u", statics++), f, e->loc);
      tmp->mem = true;
      pre.push(let(tmp, e, e->loc));
      return seq(pre, deref(cxxToBase(addrOf(nameOf(tmp, e->loc), types.ptr(f)), (CStruct*)t->sd, e->loc), e->loc));
    }
  }
  if (cxx && f->kind == Type::Struct) {
    if (Expr* c = cxxTryConvOp(e, t, false, e->loc))
      return c;
  }
  if (cxx && t->kind == Type::Struct) {
    if (Expr* c = cxxTryConvCtor(e, (CStruct*)t->sd, false, e->loc))
      return c;
  }
  if (t->kind == Type::Struct || f->kind == Type::Struct || f->kind == Type::Void || t->kind == Type::Void)
    cError(e->loc, "%s: expected %s, found %s", what, tn(t), tn(f));
  if ((isPtr(t) && !isPtr(f) && !isNullConst(e)) || (isPtr(f) && !isPtr(t) && t->kind != Type::Bool))
    cError(e->loc, "%s: %s from %s needs a cast", what, tn(t), tn(f));
  return cast(e, t);
}

Expr* CParser::binary(Tok op, Expr* a, Expr* b, const Loc& l) {
  if (cxx) {
    if ((op == T_EQ || op == T_NE) && memberPtrs.n && (findMemberPtr(a->ty) || findMemberPtr(b->ty))) {
      Expr* r = cxxMemberPtrEq(rv(a), rv(b), l);
      return op == T_EQ ? r : unary(T_BANG, r, l);
    }
    if (Expr* ov = cxxTryBinaryOp((u16)op, a, b, l))
      return ov;
    bool aSt = a->ty->plain()->kind == Type::Struct, bSt = b->ty->plain()->kind == Type::Struct;
    if (aSt != bSt) {
      if (aSt) {
        if (Expr* cv = cxxTryConvOp(a, b->ty->plain(), false, l))
          a = cv;
      } else {
        if (Expr* cv = cxxTryConvOp(b, a->ty->plain(), false, l))
          b = cv;
      }
    }
  }
  if (complexElemOf(a->ty) || complexElemOf(b->ty))
    return complexBinary(op, a, b, l);
  if (cxx && (u16)op == C_SPACESHIP) {
    a = promote(a);
    b = promote(b);
    bool fp = a->ty->isFloat() || b->ty->isFloat();
    CxxScope* stdSc = cxxLookupScopeIn(globalNs, strtab.intern("std"));
    Sym ordSym = strtab.intern(fp ? "partial_ordering" : "strong_ordering");
    Ent* ordE = stdSc ? cxxLookupInScope(stdSc, ordSym, true) : nullptr;
    if (!ordE && stdSc)
      ordE = cxxLookupInScope(stdSc, ordSym, false);
    if (!ordE || !ordE->ty || ordE->ty->plain()->kind != Type::Struct)
      cError(l, "'<=>' requires <compare>");
    CStruct* ordS = (CStruct*)ordE->ty->plain()->sd;
    Vec<Stmt*> ss;
    Var* va = newVar(0, a->ty->plain(), l);
    Var* vb = newVar(0, b->ty->plain(), l);
    ss.push(let(va, a, l));
    ss.push(let(vb, b, l));
    Var* res = newVar(0, ordS->ty, l);
    res->mem = true;
    ss.push(let(res, zero(ordS->ty, l), l));
    Type* fty = ordS->fields.n ? ordS->fields[0].ty : types.ti8;
    Var* tmpV = newVar(0, fty, l);
    ss.push(let(tmpV, num(fp ? 2 : 0, fty, l), l));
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
  Type* boolRes = cxx ? types.tbool : types.ti32;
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
        return d;
      Expr* q = mkBin(T_SLASH, d, num(es, t, l), t, l);
      q->exact = true;
      return q;
    }
    cError(l, "invalid operands %s and %s", tn(a->ty), tn(b->ty));
  }
  if (!a->ty->isNum() || !b->ty->isNum())
    cError(l, "invalid operands %s and %s", tn(a->ty), tn(b->ty));
  bool sh = op == T_SHL || op == T_SHR;
  Type* t = sh ? a->ty->plain() : common(a->ty, b->ty);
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
      long double x = fval(a), y = fval(b);
      bool r = op == T_EQ ? x == y : op == T_NE ? x != y
                                 : op == T_LT   ? x < y
                                 : op == T_LE   ? x <= y
                                 : op == T_GT   ? x > y
                                                : x >= y;
      return num(r, boolRes, l);
    }
    return cast(mkBin(op, a, b, types.tbool, l), boolRes);
  }
  if (a->k == EK::Float && b->k == EK::Float) {
    auto eval = [&](auto x, auto y) { return op == T_PLUS ? x + y : op == T_MINUS ? x - y
                                                                : op == T_STAR    ? x * y
                                                                                  : x / y; };
    long double x = fval(a), y = fval(b);
    return fnum(t == tldouble ? eval(x, y) : eval((double)x, (double)y), t, l);
  }
  u64 r;
  Expr* e = a->k == EK::Int && b->k == EK::Int && foldInt(op, a->ival, b->ival, t, r) ? num(r, t, l) : mkBin(op, a, b, t, l);
  e->cRank = rank;
  return e;
}

Expr* CParser::once(Expr* e, Vec<Stmt*>& ss) {
  if (isBits(e)) {
    BitRef r = bitRefs[(u32)e->ival];
    if (r.byByte && r.unit->ty->kind == Type::Ptr) {
      if (r.unit->k != EK::Name) {
        Var* p = newVar(0, r.unit->ty->plain(), r.unit->loc);
        ss.push(let(p, r.unit, r.unit->loc));
        r.unit = nameOf(p, r.unit->loc);
      }
    } else {
      r.unit = once(r.unit, ss);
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
    f->cPtrConst = e->cPtrConst;
    if (Sym es = getExprEnum(e))
      setExprEnum(f, es);
    return f;
  }
  Var* p = newVar(0, ptrTo(e->ty), e->loc);
  ss.push(let(p, addrOf(e, p->ty), e->loc));
  Expr* d = deref(nameOf(p, e->loc), e->loc);
  d->cRank = e->cRank;
  d->cConst = e->cConst;
  d->cPtrConst = e->cPtrConst;
  if (Sym es = getExprEnum(e))
    setExprEnum(d, es);
  return d;
}

Stmt* CParser::store(Expr* l, Expr* v) {
  Stmt* s = mkS(SK::Assign, l->loc);
  if (!isBits(l)) {
    s->lhs = l;
    s->e = v;
    return s;
  }
  const BitRef r = bitRefs[(u32)l->ival];
  if (r.byByte) {
    Vec<Stmt*> ss;
    Expr* base = r.unit;
    if (base->ty->kind == Type::Ptr) {
      if (base->k != EK::Name) {
        Var* p = newVar(0, base->ty->plain(), base->loc);
        ss.push(let(p, base, base->loc));
        base = nameOf(p, base->loc);
      }
    } else {
      base = once(base, ss);
    }
    u32 n = r.bits > 32 ? 64 : 32;
    Type* ut = n == 64 ? types.tu64 : types.tu32;
    Type* bt = r.vol ? types.volat(types.tu8) : types.tu8;
    Var* vv = newVar(0, ut, l->loc);
    ss.push(let(vv, cast(v, ut), l->loc));
    u64 b0 = r.shift / 8, b1 = (r.shift + r.bits - 1) / 8;
    for (u64 b = b0; b <= b1; b++) {
      u32 lo = b == b0 ? r.shift % 8 : 0;
      u32 hi = b == b1 ? (r.shift + r.bits - 1) % 8 : 7;
      u32 cnt = hi - lo + 1;
      u32 bsh = T.bigEndian ? 7 - hi : lo;
      u32 vpos = T.bigEndian ? (r.shift + r.bits) - (u32)(b * 8 + hi + 1) : (u32)(b * 8 + lo) - r.shift;
      u8 bmask = (u8)(((1u << cnt) - 1) << bsh);
      Expr* piece = shift(T_SHR, nameOf(vv, l->loc), vpos);
      if (bsh)
        piece = shift(T_SHL, piece, bsh);
      Expr* dst = field(field(base, bitUnitUnion(1), b, l->loc), bt, 0, l->loc);
      Stmt* st = mkS(SK::Assign, l->loc);
      st->lhs = dst;
      if (bmask == 0xff) {
        st->e = cast(piece, types.tu8);
      } else {
        Expr* keep = mkBin(T_AMP, dst, num((u8)~bmask, types.tu8, l->loc), types.tu8, l->loc);
        Expr* put = mkBin(T_AMP, cast(piece, types.tu8), num(bmask, types.tu8, l->loc), types.tu8, l->loc);
        st->e = mkBin(T_PIPE, keep, put, types.tu8, l->loc);
      }
      ss.push(st);
    }
    Stmt* blk = mkS(SK::Block, l->loc);
    blk->body = A.slice(ss);
    return blk;
  }
  Type* u = r.unit->ty->plain();
  u64 mask = (r.bits < 64 ? 1ull << r.bits : 0) - 1;
  Vec<Stmt*> ss;
  Expr* unit = once(r.unit, ss);
  Expr* keep = mkBin(T_AMP, unit, num(~(mask << r.shift), u, l->loc), u, l->loc);
  Expr* put = mkBin(T_AMP, cast(v, u), num(mask, u, l->loc), u, l->loc);
  put = shift(T_SHL, put, r.shift);
  s->lhs = unit;
  s->e = mkBin(T_PIPE, keep, put, u, l->loc);
  if (!ss.n)
    return s;
  ss.push(s);
  Stmt* b = mkS(SK::Block, l->loc);
  b->body = A.slice(ss);
  return b;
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
  Var* va = newVar(0, ct, l);
  va->mem = true;
  ss.push(let(va, makeComplex(a, ct, ce, l), l));
  Var* vb = newVar(0, ct, l);
  vb->mem = true;
  ss.push(let(vb, makeComplex(b, ct, ce, l), l));
  Expr* ar = field(nameOf(va, l), ce, 0, l);
  Expr* ai = field(nameOf(va, l), ce, ce->size(), l);
  Expr* br = field(nameOf(vb, l), ce, 0, l);
  Expr* bi = field(nameOf(vb, l), ce, ce->size(), l);
  if (op == T_EQ || op == T_NE) {
    Expr* cr = binary(op, ar, br, l);
    Expr* ci = binary(op, ai, bi, l);
    Expr* res = mkBin(op == T_EQ ? T_ANDAND : T_OROR, isTrue(cr), isTrue(ci), types.tbool, l);
    return seq(ss, cast(res, cxx ? types.tbool : types.ti32));
  }
  Expr *rr = nullptr, *ri = nullptr;
  if (op == T_PLUS || op == T_MINUS) {
    rr = binary(op, ar, br, l);
    ri = binary(op, ai, bi, l);
  } else if (op == T_STAR) {
    rr = binary(T_MINUS, binary(T_STAR, ar, br, l), binary(T_STAR, ai, bi, l), l);
    ri = binary(T_PLUS, binary(T_STAR, ar, bi, l), binary(T_STAR, ai, br, l), l);
  } else if (op == T_SLASH) {
    Var* d = newVar(0, ce, l);
    ss.push(let(d, binary(T_PLUS, binary(T_STAR, br, br, l), binary(T_STAR, bi, bi, l), l), l));
    rr = binary(T_SLASH, binary(T_PLUS, binary(T_STAR, ar, br, l), binary(T_STAR, ai, bi, l), l), nameOf(d, l), l);
    ri = binary(T_SLASH, binary(T_MINUS, binary(T_STAR, ai, br, l), binary(T_STAR, ar, bi, l), l), nameOf(d, l), l);
  } else {
    cError(l, "invalid complex operator");
  }
  Var* rv_ = newVar(0, ct, l);
  rv_->mem = true;
  ss.push(let(rv_, nullptr, l));
  ss.push(store(field(nameOf(rv_, l), ce, 0, l), rr));
  ss.push(store(field(nameOf(rv_, l), ce, ce->size(), l), ri));
  return seq(ss, nameOf(rv_, l));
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

Expr* CParser::atomicBuiltin(std::string_view s, const Loc& l) {
  bool sync = s.substr(0, 7) == "__sync_", c11 = s.substr(0, 13) == "__c11_atomic_";
  if (!sync && !c11 && s.substr(0, 9) != "__atomic_")
    return nullptr;
  std::string_view n = s.substr(sync ? 7 : c11 ? 13
                                               : 9);
  // fetch_OP and OP_fetch (__sync_: fetch_and_OP and OP_and_fetch)
  static const struct {
    const char* name;
    Tok op;
  } ops[] = {{"add", T_PLUS}, {"sub", T_MINUS}, {"and", T_AMP}, {"or", T_PIPE}, {"xor", T_CARET}, {"nand", T_TILDE}};
  std::string_view pre = sync ? "fetch_and_" : "fetch_", suf = sync ? "_and_fetch" : "_fetch";
  Tok op = T_EOF;
  bool post = false;
  for (auto& o : ops) {
    std::string_view on = o.name;
    if (n.size() == pre.size() + on.size() && n.substr(0, pre.size()) == pre && n.substr(pre.size()) == on)
      op = o.op, post = true;
    if (n.size() == on.size() + suf.size() && n.substr(0, on.size()) == on && n.substr(on.size()) == suf)
      op = o.op;
  }
  static const char* const atomicNames[] = {"load_n", "load", "store_n", "store", "exchange_n", "exchange", "compare_exchange_n", "compare_exchange", "test_and_set", "clear", "always_lock_free", "is_lock_free"};
  static const char* const syncNames[] = {"val_compare_and_swap", "bool_compare_and_swap", "lock_test_and_set", "lock_release"};
  bool known = op != T_EOF && (!c11 || (post && (op == T_PLUS || op == T_MINUS)));
  for (const char* x : atomicNames)
    known |= !sync && !c11 && n == x;
  for (const char* x : syncNames)
    known |= sync && n == x;
  if (!known)
    return nullptr;
  at++;
  expect(T_LPAREN);
  auto arg = [&]() {
    expect(T_COMMA);
    return assignment();
  };
  Vec<Stmt*> side;
  auto evalSide = [&](Expr* e) {
    i64 v = 0;
    if (!evalInt(e, v))
      side.push(exprStmt(rv(e)));
    return v;
  };
  auto order = [&]() {
    Expr* e = arg();
    i64 mo = 5;
    if (!evalInt(e, mo)) {
      side.push(exprStmt(rv(e)));
      mo = 5;
    }
    return mo;
  };
  auto done = [&](Expr* e) {
    expect(T_RPAREN);
    return side.n ? seq(side, e) : e;
  };
  if (n == "always_lock_free" || n == "is_lock_free") {
    i64 sz = constInt("a size");
    unevalDepth++;
    arg();
    unevalDepth--;
    bool lf = sz > 0 && (u64)sz <= types.ptrBytes && !(sz & (sz - 1)) && (T.features & (FT_ATOMIC | FT_CAS));
    return done(num(lf, types.tbool, l));
  }
  Expr* p = rv(assignment());
  if (!isPtr(p->ty))
    cError(p->loc, "expected pointer in atomic builtin");
  if (n == "test_and_set" || n == "clear")
    p = retype(p, types.ptr(types.tu8));
  Type* vt = p->ty->plain()->elem->plain();
  u64 vs = vt->size();
  bool word = (vt->isInt() || vt->kind == Type::Ptr || vt->kind == Type::Bool) && vs && vs <= 8 && !(vs & (vs - 1));
  bool scalar = word || (vt->isFloat() && vs && vs <= 8 && !(vs & (vs - 1)));
  if (n == "load_n") {
    if (!scalar)
      cError(p->loc, "atomic builtin requires a scalar operand of 1, 2, 4 or 8 bytes");
    return done(atomBuiltinLoad(p, vt, order(), l));
  }
  if (n == "store_n") {
    if (!scalar)
      cError(p->loc, "atomic builtin requires a scalar operand of 1, 2, 4 or 8 bytes");
    Expr* v = convert(arg(), vt, "argument");
    return done(atomBuiltinStore(p, vt, v, order(), l));
  }
  if (n == "clear")
    return done(atomBuiltinStore(p, vt, num(0, vt, l), order(), l));
  if (n == "lock_release") {
    if (!word)
      cError(p->loc, "atomic builtin requires an integer or pointer operand of 1, 2, 4 or 8 bytes");
    return done(atomBuiltinStore(p, vt, num(0, vt, l), 3, l));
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
    i64 mo = order();
    return done(retypeVoid(assign(deref(r, l), atomBuiltinLoad(p, vt, mo, l), l)));
  }
  if (n == "store") {
    if (!scalar)
      cError(p->loc, "atomic builtin requires a scalar operand of 1, 2, 4 or 8 bytes");
    Expr* v = convert(val(), vt, "argument");
    return done(atomBuiltinStore(p, vt, v, order(), l));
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
    evalSide(arg());  // weak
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
  r = convert(r, l->ty, "assignment");
  Vec<Stmt*> ss;
  l = once(l, ss);
  if (l->ty->kind == Type::Struct || (cxx && !isBits(l))) {
    // a temporary is destroyed after it is copied
    if (cxx && !isLval(r) && cxxNeedsMemberDtor(l->ty->plain()) && l->ty->kind == Type::Struct)
      r = deref(addrOf(r, types.ptr(r->ty->plain())), at_);
    ss.push(store(partOf(l), r));
    ss.back()->loc = at_;
    return seq(ss, l);
  }
  Var* v = newVar(0, l->ty->plain(), at_);
  ss.push(let(v, r, at_));
  ss.push(store(l, nameOf(v, at_)));
  ss.back()->loc = at_;
  Expr* x = nameOf(v, at_);
  x->cRank = l->cRank;
  x->cPtrConst = l->cPtrConst;
  if (Sym es = getExprEnum(l))
    setExprEnum(x, es);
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
  l = once(l, ss);
  Expr* old = rv(l);
  if (post) {
    Var* v = newVar(0, l->ty->plain(), at_);
    ss.push(let(v, old, at_));
    old = nameOf(v, at_);
    old->cRank = l->cRank;
    old->cPtrConst = l->cPtrConst;
    if (Sym es = getExprEnum(l))
      setExprEnum(old, es);
  }
  Expr* x = assign(l, binary(op, old, r, at_), at_);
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
  rt = rt->plain();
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
    if (!cs->hasUserCtor && !ctorBases(cs) && !(k() == T_LBRACE && k(1) == T_RBRACE && cs->defCtor))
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
  Expr* e = k() == T_RBRACE ? zero(rt, l) : convert(assignment(), rt, "initializer");
  expect(T_RBRACE);
  return e;
}

Expr* CParser::compound(Type* t, const Loc& l) {
  Vec<Stmt*> ss;
  Expr* init = initializer(t, l, &ss);
  if (!fn) {
    Var* g = global(strtab.internf(".compound.%u", statics++), t, l);
    addGlobal(g, constant(init));
    return nameOf(g, l);
  }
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
    Expr* e = type ? castExpr() : unaryExpr();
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
  Type* st = e->ty->kind == Type::Ptr ? e->ty->elem : e->ty;
  u64 ssize = st->sd->size;
  u32 salign = st->align();
  u32 n = (u32)x.ty->size();
  auto fits = [&](u32 u) {
    return u <= salign && u * 8 >= x.bits && x.bit / (u * 8) == (x.bit + x.bits - 1) / (u * 8) &&
           (x.bit / (u * 8)) * u + u <= ssize;
  };
  if (!fits(n)) {
    n = 0;
    for (u32 u : {1u, 2u, 4u, 8u})
      if (fits(u)) {
        n = u;
        break;
      }
  }
  BitRef r;
  r.bits = x.bits;
  if (n) {
    Type* u = n == 1 ? types.tu8 : n == 2 ? types.tu16
                               : n == 4   ? types.tu32
                                          : types.tu64;
    if (vol || x.ty->vol)
      u = types.volat(u);
    r.shift = x.bit % (n * 8);
    if (T.bigEndian)
      r.shift = n * 8 - r.shift - r.bits;
    u64 off = x.bit / (n * 8) * n;
    r.unit = field(field(e, bitUnitUnion(n), off, l), u, 0, l);
  } else {
    r.shift = x.bit;
    r.byByte = true;
    r.vol = vol || x.ty->vol;
    r.unit = e;
  }
  Expr* f = mk(EK::Field, x.ty, l);
  f->op = T_COLON;
  f->ival = bitRefs.n;
  f->a = e;
  if (x.enumScope)
    setExprEnum(f, x.enumScope->name);
  bitRefs.push(r);
  return f;
}

void CParser::varArgs(Vec<Expr*>& av, Vec<Type*>& ts, u32 np, const Loc& l) {
  std::string_view n = T.name;
  if (n.substr(0, 6) == "x86-64" && !T.pe) {
    // al bounds the vector registers used (System V x86-64 ABI 3.5.7)
    u32 fp = 0;
    for (Type* t : ts)
      fp += t->kind == Type::Struct ? 2 : t->isFloat();
    av.push(num(fp < 8 ? fp : 8, types.tcount, l));
    ts.push(types.tcount);
    return;
  }
  if (T.cc == CC_I386)
    return;
  if (n == "ppc") {
    // without floats cr6 needs no value (System V PowerPC ABI 3-21)
    for (u32 i = np; i < av.n; i++)
      if (!isScalar(ts[i]) || ts[i]->isFloat())
        cError(l, "floats and structs as arguments of '...' are not supported on %s yet", T.name);
    return;
  }
  if (n != "rv64" && n != "arm64")
    cError(l, "calls of functions with '...' are not supported on %s yet", T.name);
  for (u32 i = np; i < av.n; i++) {
    if (ts[i]->kind == Type::Struct)
      cError(l, "a struct as an argument of '...' is not supported yet");
    // RISC-V psABI: variadic floats in the integer registers
    if (n == "rv64" && ts[i]->isFloat()) {
      Expr* b = mk(EK::Call, types.ti64, av[i]->loc);
      b->builtin = BI_BITCAST;
      Vec<Expr*> one;
      one.push(av[i]);
      b->args = A.slice(one);
      av[i] = b;
      ts[i] = types.ti64;
    }
  }
}

Expr* CParser::use(Ent* e, Sym s, const Loc& l) {
  Expr* x;
  if (e->k == Ent::Enum) {
    Expr* r = num((u64)e->val, e->ty, l);
    if (e->enumScope) {
      r->sym = e->enumScope->name;
      setExprEnum(r, e->enumScope->name);
    }
    return r;
  }
  if (e->k == Ent::Typedef)
    cError(l, "unexpected type name '%s'", S(s));
  if (e->k == Ent::Pack || e->k == Ent::ValPack)
    cError(l, "unexpanded parameter pack '%s'", S(s));
  if (e->k == Ent::Overload && e->overloads && e->overloads->n) {
    CxxFunc* cf = (*e->overloads)[0];
    if (!cf->defined && (cf->bodyTok || cf->initListTok) && (cf->owner || cf->friendClass))
      cxxInstantiateClassTmplMethod(cf);
    x = mk(EK::Name, cf->fn->ty, l);
    x->fn = cf->fn;
    addFunc(cf->fn);
    x->sym = s;
    if (cf->fn->pub) {
      Extern* g = ext(cf->fn->name);
      if (!g->used)
        g->useLoc = l;
      g->used = true;
    }
    return x;
  }
  if (e->k == Ent::Overload && e->ftmpls && e->ftmpls->n) {
    x = mk(EK::Name, types.tvoid, l);
    x->sym = s;
    setExprTmplSet(x, e);
    return x;
  }
  if (e->k == Ent::Func_) {
    x = mk(EK::Name, e->ty->elem, l);
    x->fn = e->fn;
    addFunc(e->fn);
  } else if (!e->var) {
    if (cxx) {
      if (CxxClassTmpl* ct = entAsClassTmpl(e); ct && (k() == T_LPAREN || k() == T_LBRACE)) {
        bool braced = accept(T_LBRACE);
        if (!braced)
          expect(T_LPAREN);
        u16 endTok = braced ? T_RBRACE : T_RPAREN;
        Vec<Expr*> cargs;
        cxxParseArgList(cargs, nullptr, nullptr, endTok);
        expect(endTok);
        CStruct* cls = cxxCtadDeduce(ct, cargs, l);
        if (cls)
          return cxxTempConstruct(cls, cargs, l, braced);
      }
    }
    cError(l, "cannot use '%s' as a value", S(s));
  } else if (u64 loff = 0; cxx && curClass && curClass->isLambda && thisVar && e->depth < fnBaseDepth &&
                           !e->var->global && e->var->name && cxxFindField(curClass, e->var->name, loff)) {
    return member(nameOf(thisVar, l), e->var->name, l);
  } else if (e->isRef) {
    Expr* p = nameOf(e->var, l);
    p->sym = s;
    if (e->var->global && e->var->pub) {
      Extern* g = ext(e->var->name);
      if (!g->used)
        g->useLoc = l;
      g->used = true;
    }
    Expr* d = deref(p, l);
    if (e->bits)
      d = bitMember(d, *e->bits, false, l);
    d->cConst = e->cnst;
    d->cPtrConst = e->ptrConst;
    d->cRank = e->rank;
    if (Sym es = e->enumScope ? e->enumScope->name : e->enumName)
      setExprEnum(d, es);
    return d;
  } else if (isVla(e->ty)) {
    return mkVlaExpr(nameOf(e->var, l), e->ty, l);
  } else {
    x = nameOf(e->var, l);
    x->ty = e->ty;
    x->cRank = e->rank;
    x->cPtrConst = e->ptrConst;
    x->cConst = e->cnst;
    if (Sym es = e->enumScope ? e->enumScope->name : e->enumName)
      setExprEnum(x, es);
  }
  x->sym = s;
  if (e->fn ? e->fn->pub : e->var->global && e->var->pub) {
    Extern* g = ext(e->fn ? e->fn->name : e->var->name);
    if (!g->used)
      g->useLoc = l;
    g->used = true;
  }
  return x;
}

Expr* CParser::number(const CTok& t) {
  std::string_view s = S(t.s);
  const char* p = S(t.s);
  bool hex = s.size() > 1 && p[0] == '0' && (p[1] | 32) == 'x', bin = s.size() > 1 && p[0] == '0' && (p[1] | 32) == 'b';
  bool flt = false;
  for (char c : s)
    flt |= c == '.' || (hex ? (c | 32) == 'p' : (c | 32) == 'e');
  char* e;
  if (flt) {
    double v = strtod(p, &e);
    std::string_view sfx = e;
    if (sfx == "l" || sfx == "L") {
      noLongDouble(tldouble, t.loc);
      return fnum(longDouble() ? strtold(p, &e) : v, tldouble, t.loc);
    }
    if (sfx == "f" || sfx == "F")
      return fnum(strtof(p, &e), types.tf32, t.loc);
    if (sfx.size()) {
      if (cxx) {
        Sym udlSym = strtab.internf("operator\"\"%.*s", (int)sfx.size(), sfx.data());
        if (Ent* ue = cxxLookupName(udlSym); ue && ue->k == Ent::Overload) {
          Vec<Expr*> args;
          Expr* a = fnum(v, types.tf64, t.loc);
          args.push(a);
          Vec<bool> lv, cs;
          lv.push(false);
          cs.push(false);
          Vec<CxxTmplArg> noExpl;
          Vec<CxxFunc*> cands;
          Vec<CxxFuncTmpl*> ftmpls;
          if (ue->overloads)
            for (CxxFunc* f : *ue->overloads)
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
    return fnum(v, types.tf64, t.loc);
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
          Expr* a = num(v, types.tu64, t.loc);
          a->cRank = 2;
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
  Type* cand[] = {types.ti32, types.tu32, tlong, tulong, types.ti64, types.tu64};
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
  Expr* r = num(v, types.tu64, t.loc);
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
      t = types.tu16;
    else if (p[0] == 'U')
      t = types.tu32;
  }
  return t;
}

// its elements without the zero at the end
void CParser::wideElems(Type* et, Vec<u32>& out) {
  for (; k() == T_STR; at++) {
    const char* p = S(peek().s);
    while (*p++ != '"')
      ;
    while (*p != '"') {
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
    return nameOf(g, l);
  }
  StrBuf b;
  for (; k() == T_STR; at++) {
    const char* p = S(peek().s);
    while (*p++ != '"')
      ;
    while (*p != '"')
      if (*p == '\\') {
        bool uni = p[1] == 'u' || p[1] == 'U';
        u32 c = cEscape(p);
        if (uni && c >= 0x80) {
          // UTF-8
          if (c >= 0x10000)
            b.put((char)(0xf0 | c >> 18)).put((char)(0x80 | (c >> 12 & 0x3f))).put((char)(0x80 | (c >> 6 & 0x3f)));
          else if (c >= 0x800)
            b.put((char)(0xe0 | c >> 12)).put((char)(0x80 | (c >> 6 & 0x3f)));
          else
            b.put((char)(0xc0 | c >> 6));
          c = 0x80 | (c & 0x3f);
        }
        b.put((char)c);
      } else {
        b.put(*p++);
      }
  }
  Expr* e = mk(EK::Str, types.array(tchar, b.size() + 1), l);
  e->sym = b.intern();
  e->cRank = 3;
  if (cxx)
    e->cPtrConst = true;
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
  if (t->len && n > t->len)
    cError(l, "the string is longer than its array");
  if (!t->len || n < t->len)
    cs.push(0u);
  for (u32 c = 0; c < cs.n; c++)
    subInit(i, c)->e = num(cs[c], t->elem->plain(), l);
  return true;
}

void CParser::initOf(Type* t, Init* i) {
  Depth _d(*this, loc());
  // what was given for its parts before is overridden
  i->sub.clear();
  i->e = nullptr;
  i->which = -1;
  i->whole = true;
  if (strInit(t, i))
    return;
  bool parts = (t->kind == Type::Array || t->kind == Type::Struct) && !findMemberPtr(t);
  if (accept(T_LBRACE)) {
    if (parts) {
      if (cxx && t->kind == Type::Struct) {
        needComplete(t, loc());
        if (((CStruct*)t->sd)->hasUserCtor || ctorBases((CStruct*)t->sd)) {
          at--;
          i->sub.clear();
          i->e = cxxBracedExpr(t, loc(), extendInit ? &initPre : nullptr);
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
            i->sub.clear();
            i->e = rv(e);
            expect(T_RBRACE);
            return;
          }
          at = sv;
        }
      }
      initList(t, i, 0, true);
    } else if (k() == T_RBRACE) {
      i->e = zero(t, loc());
    } else {
      initOf(t, i);
      accept(T_COMMA);
    }
    expect(T_RBRACE);
    return;
  }
  if (!parts) {
    i->e = convert(assignment(), t, "initializer");
    return;
  }
  if (t->kind == Type::Struct) {
    // a value of the struct, else of its first member without braces
    u32 from = at;
    Expr* e = assignment();
    if (e->ty->plain() == t->plain()) {
      i->e = e;
      return;
    }
    if (cxx && ((CStruct*)t->sd)->hasUserCtor) {
      i->e = convert(e, t, "initializer");
      return;
    }
    at = from;
  }
  initList(t, i, 0, false);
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
    if (!first) {
      if (k() != T_COMMA || (!braces && (n >= max || k(1) == T_DOT || k(1) == T_LBRACK || k(1) == T_RBRACE)))
        return;
      at++;
      if (k() == T_RBRACE)
        return;
    }
    if (braces && (k() == T_DOT || (k() == T_LBRACK && (!cxx || t->kind == Type::Array)))) {
      n = designator(t, i) + 1;
    } else {
      if (cxx) {
        u32 argStart = at, scan = at, par = 0, ang = 0, ellPos = 0;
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
                     (toks[scan + 1].k == T_COMMA || toks[scan + 1].k == T_RBRACE)) {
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
            Ent* pe = cxxLookupName(s);
            if (!pe || (pe->k != Ent::Pack && pe->k != Ent::ValPack))
              continue;
            bool dup = false;
            for (const auto& p : packs)
              if (p.first == s)
                dup = true;
            if (!dup) {
              packs.push(makePair(s, pe));
              i32 pn = pe->k == Ent::Pack ? (pe->packElems ? (i32)pe->packElems->n : 0)
                                          : (pe->valPack ? (i32)pe->valPack->n : 0);
              if (packLen < 0)
                packLen = pn;
            }
          }
          if (packLen < 0)
            cError(toks[ellPos].loc, "pack expansion contains no parameter packs");
          for (i32 idx = 0; idx < packLen; idx++) {
            while (t->kind == Type::Struct && n < max && !takesInit(((CStruct*)t->sd)->members[n]))
              n++;
            if (n >= max)
              cError(loc(), "too many initializers");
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
            CtadGuard ctadGuard{*this, ctadInit, ctadLams.n};  // a lambda is another one per element
            initOf(subType(t, n), subInit(i, n));
            leave(mark);
            n++;
          }
          at = ellPos + 1;
          continue;
        }
      }
      while (cxx && t->kind == Type::Struct && n < max && !takesInit(((CStruct*)t->sd)->members[n]))
        n++;
      if (n >= max)
        cError(loc(), "too many initializers");
      if (t->kind == Type::Struct && t->sd->isUnion)
        setUnion(i, n);
      if (cxx && t->kind == Type::Struct && ((CStruct*)t->sd)->members[n].isRef) {
        const Member_& mb = ((CStruct*)t->sd)->members[n];
        subInit(i, n)->e = cxxBindRef(k() == T_LBRACE ? cxxBracedExpr(mb.ty, loc()) : assignment(), mb.ty, mb.isConst, initPre, loc(), mb.isRvalRef, extendInit);
      } else {
        initOf(subType(t, n), subInit(i, n));
      }
      n++;
    }
    if (t->kind == Type::Struct && t->sd->isUnion)
      max = n;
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
  if (k() == T_DOT || k() == T_LBRACK) {
    // the list goes on after the part of the part named last
    if (to == n) {
      u32 last = designator(st, subInit(i, n));
      initList(st, subInit(i, n), last + 1, false);
    } else {
      Init* tmp = A.make<Init>();
      u32 last = designator(st, tmp);
      hoistInit(tmp);
      for (u32 j = n; j <= to; j++)
        mergeInit(subInit(i, j), tmp);
      initList(st, subInit(i, to), last + 1, false);
    }
  } else {
    expect(T_ASSIGN);
    Init* first = subInit(i, n);
    initOf(st, first);
    if (to > n) {
      hoistInit(first);
      for (u32 j = n + 1; j <= to; j++) {
        Init* x = subInit(i, j);
        x->sub.clear();
        x->e = nullptr;
        x->which = -1;
        x->whole = true;
        mergeInit(x, first);
      }
    }
  }
  return to;
}

// the parts of i given after its value, into the object lv
void CParser::overrides(Expr* lv, Type* t, Init* i, const Loc& l) {
  for (u32 n = 0; n < i->sub.n; n++) {
    Init* s = i->sub[n];
    if (!s || (t->kind == Type::Struct && t->sd->isUnion && i->which != (i32)n))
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
    initPre.push(let(v, e, l));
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
    if (!t->len && i->sub.n && !flexInit)
      cError(l, "only a static object initializes its flexible array member");
    Expr* e = mk(EK::ArrayLit, t, l);
    Vec<Expr*> es;
    for (Init* s : i->sub) {
      Expr* x = literal(t->elem, s, l);
      es.push(x ? x : zero(t->elem, l));
    }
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
  for (u32 n = 0; n < (cxx && !d->isUnion ? d->members.n : i->sub.n); n++) {
    const Member_& x = d->members[n];
    flexInit = flex && n + 1 == d->members.n;
    Expr* v = n < i->sub.n ? literal(x.ty, i->sub[n], l) : nullptr;
    flexInit = flex;
    if (!v && cxx && !d->isUnion && x.defInitTok && !x.isRef) {
      if (cxxInitUsesObj(d, x)) {
        if (!i->sub.n)
          return zero(t, l);  // the default constructor's work
        cError(l, "'%s' is initialized by other members, not supported next to given values", S(x.name));
      }
      MemberInitScope scope(*this, d, x);
      if (accept(T_ASSIGN)) {
        if (k() == T_LBRACE) {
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
    if (x.isBase) {
      if (((CStruct*)x.ty->plain()->sd)->nonTrivial)
        cError(l, "the base class '%s' needs braces around its initializer", S(x.ty->plain()->sd->name));
      if (v->k != EK::StructLit) {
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
  if (!late.n)
    return e;
  Expr* v = object(e);
  for (auto& b : late)
    if (!b.first->isBase)
      initPre.push(store(bitMember(v, *b.first, false, l), b.second));
    else if (b.first->field < 0)
      initPre.push(effect(b.second));
    else
      initPre.push(store(partOf(field(v, b.first->ty, b.first->off, l)), rv(b.second)));
  return v;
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
  if (t->kind == Type::Array && k() != T_LBRACE && k(par) != T_STR)
    cError(loc(), "an array's initializer needs braces");
  initOf(t, i);
  if (t->kind == Type::Array && !t->len) {
    if (!i->sub.n)
      cError(l, "an array without elements");
    t = types.array(t->elem, i->sub.n);
  }
  flexInit = flex && t->kind == Type::Struct;
  Expr* e = literal(t, i, l);
  flexInit = false;
  if (!e)
    e = zero(t, l);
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
  u8 hooks = (old && old->k == Ent::Func_ ? old->hooks : 0) | (lsp.ctor ? 1 : 0) | (lsp.dtor ? 2 : 0);
  Extern* x = stat ? nullptr : ext(link);
  if (!f && x && x->fn) {
    f = x->fn;
    // rivr's function, or the one of another file
    if (f->ty != ft && !sameAbi(f->ty, f->variadic ? fixedPart(ft) : ft))
      cError(d.loc, "'%s' is defined with another type", S(link));
  }
  if (!f) {
    f = A.make<Func>();
    f->name = link;
    f->loc = d.loc;
    f->pub = !stat;
  }
  if (lsp.weak && (stat || f->checked))
    cError(d.loc, "weak requires an external function declaration");
  f->weak |= lsp.weak;
  fnAttrs(f, lsp);
  if (std::string_view(S(link)) == "__jit_debug_register_code")
    f->noinline = true;
  if (x && !x->fn) {
    if (x->var)
      cError(d.loc, "'%s' is a variable elsewhere", S(link));
    x->fn = f;
  }
  if (!f->checked && (!f->ty || noproto(f->ty))) {
    f->ty = ft;
    f->ret = ft->elem;
  }
  if (!cxx) {
    Type* rt = ft->elem;
    f->retRank = rt == sp.ty->plain() || (rt->kind == Type::Ptr && rt->elem->plain() == sp.ty->plain()) ? sp.rank : 0;
    f->retPtrConst = d.ptrConst || (rt == sp.ty->plain() && sp.ptrConst);
  }
  Ent* e = bind(d.name, Ent::Func_, noproto(ft) && old && old->k == Ent::Func_ ? old->ty : d.ty, d.loc);
  e->fn = f;
  e->hooks = hooks;
  return f;
}

void CParser::define(Declor& d, const Spec& sp) {
  Func* f = declareFunc(d, sp);
  if (f->weak)
    cError(d.loc, "weak function definitions are not supported yet");
  Extern* x = f->pub ? ext(f->name) : nullptr;
  if (f->checked || (x && x->defined))
    cError(d.loc, "redefinition of '%s'", S(d.name));
  if (x)
    x->defined = true;
  Type* ft = d.ty->elem;
  if (ft->elem->kind != Type::Void)
    needComplete(ft->elem, d.loc);
  checkReturnAbi(ft->elem, d.loc);
  if (variadic(ft)) {
    if (!vaDefs())
      cError(d.loc, "definitions of functions with '...' are not supported yet");
    f->variadic = true;
    ft = fixedPart(ft);
  }
  if (noproto(ft)) {
    Vec<Type*> none;
    ft = types.fn(ft->elem, none);
  }
  // calls read before went through the type without a prototype
  f->ty = ft;
  f->ret = ft->elem;
  f->loc = d.loc;
  f->checked = true;
  f->inlineHint = sp.inl || sp.alwaysInline;
  f->softInline = !sp.alwaysInline;
  addFunc(f);
  addHooks(f, get(names, d.name)->hooks, d.loc);
  fn = f;
  jumps = false;
  labels.clear();
  hoisted.clear();
  bitRefs.clear();
  u32 mark = enter();
  fnBaseDepth = depth;
  Vec<Param> ps;
  for (Param_& p : d.params) {
    needComplete(p.ty, p.loc);
    noLongDouble(p.ty, p.loc);
    Var* v = p.var;
    v->id = fn->vars.n;
    v->mem = p.ty->kind == Type::Struct || p.ty->vol;
    fn->vars.push(v);
    Param q;
    q.name = p.name;
    q.loc = p.loc;
    q.var = v;
    ps.push(q);
    if (p.name)
      bindParam(p);
  }
  f->params = A.slice(ps);
  Vec<Stmt*> ss;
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
  Spec leadAttr;
  attributes(&leadAttr);
  if (key() == K__Static_assert || (cxx && key() == K_static_assert)) {
    staticAssert();
    return;
  }
  if (cxx && !out && key() == K_template) {
    cxxParseTemplateDecl(false, 0);
    return;
  }
  if (cxx && !out && (key() == K_namespace || (key() == K_inline && key(1) == K_namespace))) {
    cxxNamespace();
    return;
  }
  if (cxx && key() == K_using) {
    cxxUsing(out);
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
    if (k() == T_IDENT && !key() && k(1) == T_LPAREN) {
      if (Ent* ce = cxxLookupName(peek().s); ce && ce->k == Ent::ClassTmpl) {
        u32 dgSave = at;
        at++;
        skipParens();
        if (k() == C_ARROW) {
          while (at < toks.n && k() != T_SEMI)
            at++;
          accept(T_SEMI);
          return;
        }
        at = dgSave;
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
        dc.ty = suffix(types.tvoid, &dc.params, false, false, false, &dc);
        curClass = savedCls;
        Spec csp;
        csp.inl = ctorInl;
        csp.isConstexpr = ctorCexpr;
        csp.isExplicit = ctorExpl;
        CxxFunc* cf = cxxDeclareFunc(dc, csp, cls->scope, cls, MK_CTOR, 0);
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
  specifiers(sp);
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
    declarator(sp.ty, sp.cnst, d, sp.isRef, sp.isRvalRef);
    if (!d.name)
      cError(d.loc, "expected a name, found '%s'", S(peek().s));
    if (sp.store == K_typedef) {
      Spec tsp = dsp;
      attributes(&tsp);
      d.ty = typedefType(d.ty, tsp, d.loc);
      if (out)
        materializeVla(d.ty, *out, d.loc);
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
      td->ptrConst = d.ptrConst || (sp.ptrConst && d.ty == sp.ty);
      td->isRef = d.isRef;
      td->isRvalRef = d.isRvalRef;
      if (d.ty == sp.ty || ((d.ty->kind == Type::Ptr || d.ty->kind == Type::Array) && sp.ty && d.ty->elem->plain() == sp.ty->plain()))
        td->rank = sp.rank;
      if (tsp.mode)
        td->rank = modeRank(tsp);
      cxxRecordScope(d.name, td, false);
    } else if (isFnType(d.ty)) {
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
        if (sp.isAuto && cf->retTy->plain() == types.tvoid)
          cf->autoRet = true;
        if (asmLink && cf->fn) {
          cf->mangled = asmLink;
          cf->fn->name = asmLink;
        }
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
            cf->bodyTok = at;
            if (cf->fn && cf->fn->pub)
              cf->fn->weak = true;
            skipBraces();
            return;
          }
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

void CParser::variable(Declor& d, const Spec& sp, Vec<Stmt*>* out) {
  Sym link = asmName(d.name);
  if (cxx && !out) {
    CxxScope* vsc = d.qualScope ? d.qualScope : curNs;
    link = mangleGlobal(d.name, vsc);
  }
  Spec lsp = sp;
  attributes(&lsp);
  if (lsp.weak)
    cError(d.loc, "weak requires an external function declaration");
  noLongDouble(d.ty, d.loc);
  CtadGuard ctadGuard{*this, ctadInit, ctadLams.n};
  ctadInit = cxx && sp.ctadTmpl;
  if (cxx && sp.ctadTmpl && d.ty->kind == Type::Void && (k() == T_LBRACE || k() == T_LPAREN)) {
    TokPos sv = savePos();
    bool braced = accept(T_LBRACE);
    if (!braced)
      expect(T_LPAREN);
    u16 endTok = braced ? T_RBRACE : T_RPAREN;
    Vec<Expr*> cargs;
    cxxParseArgList(cargs, nullptr, nullptr, endTok);
    expect(endTok);
    CStruct* cls = cxxCtadDeduce(sp.ctadTmpl, cargs, d.loc);
    restorePos(sv);
    if (cls) {
      d.ty = cls->ty;
      lsp.isAuto = false;
    }
  }
  if (d.ty->kind == Type::Void && !(cxx && sp.isAuto))
    cError(d.loc, "'%s' is void", S(d.name));
  if (out && lsp.store != K_extern) {
    localVar(d, lsp, *out);
    return;
  }
  if (cxx)
    cxxCheckAbstract(d.ty, d.loc);
  // a reference is a pointer
  Type* rt = cxx && d.isRef ? d.ty->plain() : nullptr;
  if (rt)
    d.ty = types.ptr(rt);
  bool stat = sp.store == K_static ||
              (cxx && !out &&
               (isInAnonNs(d.qualScope ? d.qualScope : curNs) ||
                ((d.cnst || sp.isConstexpr) && !rt && sp.store != K_extern && !sp.inl &&
                 !(d.qualScope && d.qualScope->isClass))));
  bool init = k() == T_ASSIGN;
  Expr* autoInit = nullptr;
  if (cxx && !out && !rt && sp.isAuto && d.ty->kind == Type::Void && init) {
    at++;
    autoInit = assignment();
    d.ty = autoInit->ty->plain();
  }
  CxxScope* vsc = cxx && !out ? (d.qualScope ? d.qualScope : curNs) : nullptr;
  Ent* old = (cxx && !out && vsc) ? vsc->findEnt(d.name) : get(names, d.name);
  Extern* x = nullptr;
  Var* v = nullptr;
  if (old && old->k == Ent::Var_ && old->var->global && (old->depth == depth || out || (cxx && vsc))) {
    v = old->var;
    if (cxx && sp.store != K_static && v->pub)
      stat = false;
    else
      stat |= !v->pub;
  }
  // static ones are completed at the end of their file too
  x = stat ? (v ? staticOf(v) : nullptr) : ext(link);
  if (!v && x)
    v = x->var;
  if (!v) {
    v = global(link, d.ty, d.loc);
    v->pub = !stat;
    v->weak = cxx && !stat && (sp.inl || sp.isConstexpr);
    v->tls = lsp.tls;
    v->mut = !(d.cnst || rt) || d.ty->anyVol();
  } else if (v->tls != lsp.tls) {
    cError(d.loc, "conflicting '_Thread_local' declaration of '%s'", S(d.name));
  } else if (cxx && !stat && (sp.inl || sp.isConstexpr)) {
    v->weak = true;
  }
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
  if (!(d.ty->kind == Type::Array && !d.ty->len) && d.ty->size() != v->ty->size())
    cError(d.loc, "'%s' is declared with another type", S(d.name));
  // the type as declared here, with the length known from before
  Ent* e = nullptr;
  if (cxx && !out && vsc && (vsc->isClass || vsc != globalNs)) {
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
      e->ptrConst = d.ptrConst;
      vsc->setEnt(d.name, e);
    }
  } else {
    e = bind(d.name, Ent::Var_, d.ty->kind == Type::Array && !d.ty->len ? v->ty : d.ty, d.loc);
    e->var = v;
    e->cnst = d.cnst;
    e->ptrConst = d.ptrConst || (d.ty == sp.ty && sp.ptrConst);
    if (cxx && !out)
      cxxRecordScope(d.name, e, false);
  }
  if (d.ty == sp.ty || ((d.ty->kind == Type::Ptr || d.ty->kind == Type::Array) && sp.ty && d.ty->elem->plain() == sp.ty->plain())) {
    e->rank = sp.rank;
    e->enumScope = sp.enumScope;
  }
  if (lsp.align > v->align)
    v->align = lsp.align;
  if (lsp.section)
    v->section = lsp.section;
  if (sp.store != K_extern || init)
    x->tentative = true;
  struct ExitGuard {
    CParser& p;
    Var* v;
    Extern* x;
    Loc l;
    u32 from;
    ~ExitGuard() {
      if (v) {
        p.cxxAtExit(v, l, p.globalInits(x));
        p.cxxInitOnce(v, from, l);
      }
    }
  } eg{*this, cxx && !out && (sp.store != K_extern || init) ? v : nullptr, x, d.loc, cxxGlobalInits.n};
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
      v->ty = p->ty;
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
  // T x{a, ..} or T x = {a, ..} of an aggregate
  auto aggregate = [&](CStruct* cs, u32 i) {
    return !autoInit && !cs->hasUserCtor && !cs->hasVptr && !cs->base && k(i) == T_LBRACE && k(i + 1) != T_RBRACE;
  };
  if (cxx && !out && sp.store != K_extern && !init && d.ty->plain()->kind == Type::Struct) {
    needComplete(d.ty, d.loc);
    CStruct* cs = (CStruct*)d.ty->plain()->sd;
    bool hasArgs = k() == T_LPAREN || k() == T_LBRACE;
    if (Expr* c = hasArgs || x->defined ? nullptr : cxxDefaultConst(d.ty, d.loc)) {
      x->init = c;
      x->defined = true;
      v->mut = !d.cnst || d.ty->anyVol();
      return;
    }
    if (!aggregate(cs, 0) && (hasArgs || cs->defCtor || cs->ctorTmpls.n || cs->hasVptr)) {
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
        if (sp.isConstexpr && std::string_view(S(cs->name)) == "basic_string_view" && ie->k == EK::Str)
          v->value = ie;
        Vec<Expr*> cargs;
        cargs.push(ie);
        cxxConstructVar(v, cargs, d.loc, globalInits(x));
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
    if (x->defined)
      cError(d.loc, "redefinition of '%s'", S(d.name));
    Type* t = d.ty;
    Vec<Stmt*> pre;
    bool dynInit = false;
    auto set = [&](Expr* raw) {
      v->ty = e->ty = t;
      if (cxx && !sp.isConstexpr && !v->tls && (pre.n || cxxOmits(raw) || !(x->init = tryConstant(raw)))) {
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
         x->init->k == EK::ArrayLit || x->init->k == EK::StructLit))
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
  materializeVla(d.ty, out, d.loc);
  if (cxx && sp.isAuto && !autoInit) {
    // C++11 auto variable type deduction
    Expr* ie = nullptr;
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
    Type* ity = ie->ty->plain();
    if (d.ty->kind == Type::Ptr) {
      if (ity->kind == Type::Array) {
        ie = rv(ie);
        ity = ie->ty->plain();
      }
      if (ity->kind != Type::Ptr)
        cError(d.loc, "cannot deduce 'auto*' from non-pointer %s", tn(ity));
      d.ty = ity;
    } else if (d.isRef) {
      if (d.isRvalRef && isLval(ie))
        d.isRvalRef = false;
      d.cnst |= ie->cConst;
      d.ptrConst |= ie->cPtrConst;
      d.ty = ity;
    } else {
      d.ty = ity->kind == Type::Array ? types.ptr(ity->elem) : ity;
      needComplete(d.ty, d.loc);
    }
    if (d.isRef && sp.store != K_static) {
      Expr* rptr = cxxBindRef(ie, d.ty, d.cnst, out, d.loc, d.isRvalRef, true);
      Var* v = newVar(d.name, types.ptr(d.ty->plain()), d.loc);
      v->mut = false;
      v->align = sp.align;
      Ent* e = bind(d.name, Ent::Var_, d.ty, d.loc);
      e->var = v;
      e->isRef = true;
      e->isRvalRef = d.isRvalRef;
      e->cnst = d.cnst;
      e->ptrConst = d.ptrConst;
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
    e->ptrConst = d.ptrConst || ie->cPtrConst;
    e->rank = ie->cRank;
    e->enumName = getExprEnum(ie);
    if (!e->enumName && ie->k == EK::Int && ie->sym)
      e->enumName = ie->sym;
    if (d.ty->plain()->kind == Type::Struct) {
      CStruct* cs = (CStruct*)d.ty->plain()->sd;
      v->mem = true;
      if (!cs->copyCtor && !cs->moveCtor) {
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
      Expr* fi = fold(iv);
      if (fi->k == EK::Int || fi->k == EK::Float)
        v->value = fi;
    }
    out.push(let(v, iv, d.loc));
    return;
  }
  if (sp.store == K_static) {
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
    Var* v = global(vSym, d.isRef ? types.ptr(d.ty->plain()) : d.ty, d.loc);
    v->pub = weakLocal;
    v->weak = weakLocal;
    v->tls = sp.tls;
    v->mut = !d.cnst || d.ty->anyVol();
    Ent* e = bind(d.name, Ent::Var_, d.ty, d.loc);
    e->var = v;
    if (d.ty == sp.ty || ((d.ty->kind == Type::Ptr || d.ty->kind == Type::Array) && sp.ty && d.ty->elem->plain() == sp.ty->plain())) {
      e->rank = sp.rank;
      e->enumScope = sp.enumScope;
    }
    // gs when control first passes here, the object v destroyed at exit
    auto guard = [&]() {
      Var* g = global(gSym, types.tbool, d.loc);
      g->pub = g->weak = weakLocal;
      addGlobal(g, nullptr);
      return g;
    };
    auto once = [&](Var* g, Vec<Stmt*>& gs) {
      cxxAtExit(v, d.loc, gs);
      gs.push(store(nameOf(g, d.loc), num(1, types.tbool, d.loc)));
      Stmt* gb = mkS(SK::Block, d.loc);
      gb->body = A.slice(gs);
      Stmt* ifs = mkS(SK::If, d.loc);
      ifs->e = unary(T_BANG, nameOf(g, d.loc), d.loc);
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
      e->ptrConst = d.ptrConst;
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
        bool fromBraced = false;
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
          }
        }
        cxxConstructVar(v, args, d.loc, gs, fromBraced);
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
        if ((d.cnst || sp.isConstexpr) && !d.ty->anyVol() && init->k == EK::Int)
          v->value = init;
      }
    }
    needComplete(v->ty, d.loc);
    v->align = sp.align;
    if (dynInit || (cxx && !v->tls && cxxNeedsMemberDtor(v->ty->plain()))) {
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
    Var* v = newVar(d.name, types.ptr(d.ty->plain()), d.loc);
    v->mut = false;
    v->align = sp.align;
    Ent* e = bind(d.name, Ent::Var_, d.ty, d.loc);
    e->var = v;
    e->isRef = true;
    e->isRvalRef = d.isRvalRef;
    e->cnst = d.cnst;
    e->ptrConst = d.ptrConst;
    out.push(let(v, rptr, d.loc));
    return;
  }
  if (cxx)
    cxxCheckAbstract(d.ty, d.loc);
  Var* v = newVar(d.name, d.ty, d.loc);
  v->mut = !d.cnst;
  v->align = sp.align;
  Ent* e = bind(d.name, Ent::Var_, d.ty, d.loc);
  e->var = v;
  e->cnst = d.cnst;
  e->ptrConst = d.ptrConst || (d.ty == sp.ty && sp.ptrConst);
  if (d.ty == sp.ty || ((d.ty->kind == Type::Ptr || d.ty->kind == Type::Array) && sp.ty && d.ty->elem->plain() == sp.ty->plain())) {
    e->rank = sp.rank;
    e->enumScope = sp.enumScope;
  }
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
        if (ie->ty->plain() == cs->ty && !cs->copyCtor && !cs->moveCtor) {
          out.push(let(v, rv(ie), d.loc));
        } else {
          out.push(let(v, nullptr, d.loc));
          Vec<Expr*> args;
          args.push(ie);
          cxxConstructVar(v, args, d.loc, out);
        }
      }
    } else {
      out.push(let(v, nullptr, d.loc));
      if (cs->defCtor || cs->ctorTmpls.n || cs->hasVptr) {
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
  if (accept(T_ASSIGN)) {
    init = cxxNamedInit(d.ty, d.loc, out);
    v->ty = e->ty = d.ty;
  } else if (cxx && accept(T_LPAREN)) {
    Expr* ie = k() == T_RPAREN ? zero(d.ty, d.loc) : convert(assignment(), d.ty, "initializer");
    expect(T_RPAREN);
    init = ie;
  } else if (cxx && k() == T_LBRACE) {
    init = cxxNamedInit(d.ty, d.loc, out);
    v->ty = e->ty = d.ty;
  }
  if (init && (d.cnst || sp.isConstexpr) && !d.ty->anyVol()) {
    Expr* fi = fold(init);
    if (fi->k == EK::Int)
      v->value = fi;
  }
  needComplete(d.ty, d.loc);
  letInit(v, init, d.loc, out);
  if (v->ty->plain()->kind == Type::Array)
    cxxDeferDestroy(v, d.loc, out);
}

// a declaration i tokens ahead, not an expression that begins with a type
bool CParser::declAt(u32 i) {
  bool isDecl = (isType(i) && !(key(i) == K_NONE && k(i + 1) == T_COLON)) ||
                key(i) == K__Static_assert ||
                (cxx && (key(i) == K_static_assert || key(i) == K_using));
  if (cxx && isDecl && key(i) != K_static_assert && key(i) != K__Static_assert &&
      key(i) != K_using) {
    // Distinguish 'T(args)...' or 'T{args}...' temporary/functional-cast expression from declaration
    u32 after = 0;
    if (cxxLookupTypeAt(i, &after) &&
        (k(after) == T_LPAREN || k(after) == T_LBRACE ||
         k(after) == T_DOT || k(after) == C_ARROW))
      isDecl = false;
  }
  return isDecl;
}

Stmt* CParser::block(bool scope) {
  Stmt* b = mkS(SK::Block, loc());
  expect(T_LBRACE);
  u32 mark = scope ? enter() : 0;
  Vec<Stmt*> ss;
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
            ta.ty = a->ty->plain();
            ta.rank = a->cRank;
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
      s->e = num(neg ? 1 : 0, types.tbool, l);
      s->tail = true;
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
      i64 cv = constInt("if constexpr condition");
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
        Stmt* brkIf = mkS(SK::If, l);
        brkIf->e = unary(T_BANG, cond, l);
        brkIf->then_ = mkS(SK::Break, l);
        lb.push(brkIf);
        lb.push(loopBody());
        leave(mark);
        Stmt* b = mkS(SK::Block, l);
        b->body = A.slice(lb);
        Stmt* s = mkS(SK::While, l);
        s->e = num(1, types.tbool, l);
        s->then_ = b;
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
    s->e = k() == T_SEMI ? num(1, types.tbool, l) : isTrue(expr());
    expect(T_SEMI);
    if (k() != T_RPAREN)
      s->else_ = effect(expr());
    expect(T_RPAREN);
    s->then_ = loopBody();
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
      it.lo = num((u64)constInt("a case"), sw->ty, l);
      if (accept(T_ELLIPSIS))
        it.hi = num((u64)constInt("a case"), sw->ty, l);
    } else {
      at++;
      for (auto& o : sw->items)
        if (!o.lo)
          cError(l, "a second 'default'");
    }
    expect(T_COLON);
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
    expect(T_SEMI);
    return;
  }
  case K_return: {
    at++;
    Stmt* s = mkS(SK::Return, l);
    Var* local = nullptr;
    if (k() != T_SEMI) {
      if (cxx && k() == T_LBRACE && fn->ret->kind != Type::Void) {
        Type* rt = fn->ret->plain();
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
          Expr* e = expr();
          if (cxx && curCxxFn && curCxxFn->autoRet) {
            Type* dt = e->ty->plain();
            if (curCxxFn->retRef) {
              if (curCxxFn->retRvalRef && isLval(e) && !e->cXval)
                curCxxFn->retRvalRef = false;
              curCxxFn->retConst |= e->cConst;
            }
            fn->ret = curCxxFn->retRef ? types.ptr(dt) : dt;
            curCxxFn->retTy = dt;
            curCxxFn->retRank = e->cRank;
            curCxxFn->retPtrConst = e->cPtrConst;
            fn->ty = types.fn(fn->ret, fn->ty->params);
            curCxxFn->autoRet = false;
          }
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
              Vec<Expr*> rargs;
              rargs.push(e);
              Stmt* copy = mkS(SK::Block, l);
              Vec<Stmt*> ccs;
              cxxConstruct(cs, sr, rargs, l, ccs);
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
          } else
            s->e = convert(e, fn->ret, "return");
        }
      }
    } else if (fn->ret->kind != Type::Void) {
      s->e = zero(fn->ret, l);
    }
    if (!local)
      namedReturn(nullptr, nullptr, s);
    expect(T_SEMI);
    out.push(s);
    return;
  }
  case K___asm__: {
    cAsmStmt(l, out);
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
  Expr* e = promote(expr());
  expect(T_RPAREN);
  if (!e->ty->isInt())
    cError(l, "a switch on %s", tn(e->ty));
  Sw sw;
  sw.ty = e->ty->plain();
  ctl.push(&sw);
  Stmt* body = one();
  ctl.pop();
  auto checkCases = [&](auto tag) {
    using V = decltype(tag);
    Vec<Pair<V, V>> seen;
    for (auto& i : sw.items)
      if (i.lo) {
        seen.push(makePair((V)i.lo->ival, (V)(i.hi ? i.hi : i.lo)->ival));
        if (seen.back().second < seen.back().first)
          cError(i.lo->loc, "an empty range");
      }
    msort(seen, [](const Pair<V, V>& a, const Pair<V, V>& b) { return a.first < b.first; });
    for (u32 i = 1; i < seen.n; i++)
      if (seen[i].first <= seen[i - 1].second) {
        if constexpr (std::is_signed_v<V>)
          cError(l, "the case %lld is there twice", (long long)seen[i].first);
        else
          cError(l, "the case %llu is there twice", (unsigned long long)seen[i].first);
      }
  };
  if (sw.ty->sign)
    checkCases(i64(0));
  else
    checkCases(u64(0));
  Stmt* s = mkS(SK::Switch, l);
  s->e = e;
  Vec<Case> cases;
  auto label = [&](const typename Sw::Item& i) {
    if (!i.hi)
      return i.lo;
    return mkBin(T_DOTDOT, i.lo, i.hi, sw.ty, i.lo->loc);
  };
  if (plainCases(sw, body)) {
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
  auto to = [&](Stmt* target, Expr* x) {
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

CxxFunc* CParser::cxxResolveTmplFnPtr(Ent* ts, Type* fnPtrTy, const Loc& l) {
  if (!ts || !ts->ftmpls || !fnPtrTy)
    return nullptr;
  fnPtrTy = fnPtrTy->plain();
  while (fnPtrTy->kind == Type::Ptr && fnPtrTy->elem->kind == Type::Ptr)
    fnPtrTy = fnPtrTy->elem;
  Type* fty = fnPtrTy->kind == Type::Fn
                  ? fnPtrTy
                  : (fnPtrTy->kind == Type::Ptr && fnPtrTy->elem->kind == Type::Fn ? fnPtrTy->elem : nullptr);
  if (!fty)
    return nullptr;
  Vec<Expr*> synArgs;
  for (Type* pt : fty->params) {
    Type* p = pt->plain();
    Expr* se = nullptr;
    if (p->kind == Type::Ptr)
      se = deref(mk(EK::Null, p, l), l);
    else
      se = mk(EK::Int, p, l);
    synArgs.push(se);
  }
  Vec<CxxTmplArg> noExpl;
  for (CxxFuncTmpl* ft : *ts->ftmpls) {
    Vec<CxxTmplArg> deduced;
    if (!cxxDeduceFuncTmpl(ft, noExpl, synArgs, deduced))
      continue;
    CxxFunc* cf = instantiateFuncTmpl(ft, deduced, l, true);
    if (cf && cf->fn && cf->fn->ty->params.n == fty->params.n) {
      bool ok = cf->fn->ty->elem->plain() == fty->elem->plain();
      for (u32 i = 0; ok && i < fty->params.n; i++)
        if (cf->fn->ty->params[i]->plain() != fty->params[i]->plain())
          ok = false;
      if (ok)
        return cf;
    }
  }
  return nullptr;
}

CxxFunc* CParser::cxxResolveOverload(const Vec<CxxFunc*>& cands, const Vec<Expr*>& args, const Vec<bool>& argLval,
                                     const Vec<bool>& argConst, const Loc& l, const char* name, bool allowFail,
                                     bool objConst, bool objVol, bool objRval) {
  Vec<CxxMatch> viable;
  for (CxxFunc* cf : cands) {
    if (cf->reqTok && (cf->member == MK_CTOR || cands.n > 1)) {
      u32 rmark = enter();
      CStruct* reqCls = cf->owner ? cf->owner : cf->friendClass;
      if (reqCls) {
        Vec<CStruct*> chain;
        for (CStruct* ow = reqCls; ow; ow = ow->deferredOwner)
          chain.push(ow);
        for (i32 ci = (i32)chain.n - 1; ci >= 0; ci--)
          for (const auto& b : chain[(u32)ci]->tmplBindings)
            cxxBindTmplArg(b.first, b.second, chain[(u32)ci]->loc);
      }
      CxxScope* reqScope = (reqCls && reqCls->scope) ? reqCls->scope : cf->scope;
      bool rOk = cxxEvalRequiresClause(cf->reqTok, reqScope, nullptr, nullptr, cf->loc);
      leave(rmark);
      if (!rOk)
        continue;
    }
    if (objConst && cf->member == MK_METHOD && !cf->isConstMethod)
      continue;
    if (objVol && cf->member == MK_METHOD && !cf->isVolatileMethod)
      continue;
    if (cf->member == MK_METHOD && cf->refQual) {
      if (!objRval && cf->refQual == 2)
        continue;
      if (objRval && cf->refQual == 1 && !cf->isConstMethod)
        continue;
    }
    u32 minArgs = 0;
    while (minArgs < cf->params.n && !cf->params[minArgs].defStart)
      minArgs++;
    if (args.n < minArgs || (args.n > cf->params.n && !cf->isVariadic))
      continue;
    CxxMatch m;
    m.cf = cf;
    m.constPen = ((!objConst && cf->member == MK_METHOD && cf->isConstMethod) ? 1 : 0) +
                 ((!objVol && cf->member == MK_METHOD && cf->isVolatileMethod) ? 2 : 0);
    bool ok = true;
    for (u32 i = 0; i < args.n; i++) {
      i32 r = i < cf->params.n
                  ? cxxRankArg(args[i], argLval[i], argConst[i], cf->params[i], cf->member == MK_CTOR ? cf->owner : nullptr)
                  : 5;
      if (r < 0) {
        ok = false;
        break;
      }
      m.ranks.push(r);
    }
    if (ok)
      viable.push(std::move(m));
  }
  if (!viable.n) {
    if (allowFail)
      return nullptr;
    cError(l, "no matching function for call to '%s'", name);
  }
  auto better = [](const CxxMatch& a, const CxxMatch& b) -> bool {
    bool anyBetter = false;
    for (u32 i = 0; i < a.ranks.n; i++) {
      if (a.ranks[i] > b.ranks[i])
        return false;
      if (a.ranks[i] < b.ranks[i])
        anyBetter = true;
    }
    if (anyBetter)
      return true;
    {
      bool aBetterRef = false, bBetterRef = false;
      for (u32 i = 0; i < a.ranks.n && i < a.cf->params.n && i < b.cf->params.n; i++) {
        const CxxParam& pa = a.cf->params[i];
        const CxxParam& pb = b.cf->params[i];
        if (pa.isRef && pb.isRef && pa.isConst != pb.isConst) {
          if (!pa.isConst)
            aBetterRef = true;
          else
            bBetterRef = true;
        }
      }
      if (aBetterRef && !bBetterRef)
        return true;
      if (bBetterRef && !aBetterRef)
        return false;
    }
    if (a.constPen != b.constPen)
      return a.constPen < b.constPen;
    if (a.cf->isTmplInst != b.cf->isTmplInst)
      return !a.cf->isTmplInst;
    if (a.cf->tmplSpecScore != b.cf->tmplSpecScore)
      return a.cf->tmplSpecScore > b.cf->tmplSpecScore;
    if ((a.cf->reqTok != 0) != (b.cf->reqTok != 0))
      return a.cf->reqTok != 0;
    {
      bool aVal = false, bVal = false;
      for (u32 i = 0; i < a.ranks.n && i < a.cf->params.n && i < b.cf->params.n; i++) {
        const CxxParam& pa = a.cf->params[i];
        const CxxParam& pb = b.cf->params[i];
        if (pa.isRef != pb.isRef) {
          if (!pa.isRef && pb.isConst)
            aVal = true;
          else if (!pb.isRef && pa.isConst)
            bVal = true;
        }
      }
      if (aVal && !bVal)
        return true;
      if (bVal && !aVal)
        return false;
    }
    if (a.cf->owner && b.cf->owner && a.cf->owner != b.cf->owner && isBaseOf(b.cf->owner, a.cf->owner))
      return true;
    return false;
  };
  u32 best = 0;
  for (u32 i = 1; i < viable.n; i++)
    if (better(viable[i], viable[best]))
      best = i;
  for (u32 i = 0; i < viable.n; i++)
    if (i != best && viable[i].cf->fn != viable[best].cf->fn && !better(viable[best], viable[i])) {
      if (allowFail)
        return nullptr;
      cError(l, "call to '%s' is ambiguous", name);
    }
  return viable[best].cf;
}

bool CParser::cxxHasConvCtor(CStruct* to, Expr* arg, bool argLval, bool argConst, bool allowExplicit) {
  if (inUserConvRank || arg->ty->plain() == to->ty)
    return false;
  if (to->deferredBodyTok && !to->instantiating)
    needComplete(to->ty, arg->loc);
  else if (to->tmpl && !complete(to->ty) && !to->instantiating)
    instantiateClassTmpl(to->tmpl, to->tmplArgs, arg->loc, false);
  int bestRank = 999;
  CxxFunc* bestCtor = nullptr;
  for (CxxFunc* ctor : to->ctors) {
    if (ctor->isExplicit && !allowExplicit)
      continue;
    if (!ctor->params.n)
      continue;
    if (ctor->params.n > 1 && !ctor->params[1].defStart)
      continue;
    if (ctor->params[0].ty->plain() == to->ty)
      continue;
    // Avoid recursive user-defined conversions
    Type* pt = ctor->params[0].ty->plain();
    Type* ft = arg->ty->plain();
    if (ft->kind == Type::Array && !(ctor->params[0].isRef && pt->kind == Type::Array))
      ft = types.ptr(ft->elem);
    if (pt->kind == Type::Struct && ft->kind != Type::Struct)
      continue;
    bool prevUcr = inUserConvRank;
    inUserConvRank = true;
    int rk = cxxRankArg(arg, argLval, argConst, ctor->params[0]);
    inUserConvRank = prevUcr;
    if (rk >= 0 && rk < bestRank) {
      bestRank = rk;
      bestCtor = ctor;
    }
  }
  if (bestCtor && (!bestCtor->isDeleted || bestRank == 0))
    return !bestCtor->isDeleted;
  if (to->ctorTmpls.n) {
    Vec<Expr*> one;
    one.push(arg);
    Vec<CxxTmplArg> noExpl;
    for (CxxFuncTmpl* ct : to->ctorTmpls) {
      bool hasPlainExpl = false, hasCondExpl = false;
      if (!allowExplicit) {
        for (u32 ti = ct->declTok; ti < ct->paramStartTok; ti++)
          if (toks[ti].k == T_IDENT && toks[ti].s < kw.n && kw[toks[ti].s] == K_explicit) {
            if (ti + 1 < ct->paramStartTok && toks[ti + 1].k == T_LPAREN)
              hasCondExpl = true;
            else
              hasPlainExpl = true;
          }
        if (hasPlainExpl)
          continue;
      }
      Vec<CxxTmplArg> deduced;
      if (cxxDeduceFuncTmpl(ct, noExpl, one, deduced)) {
        (void)hasCondExpl;
        CxxFunc* inst = instantiateFuncTmpl(ct, deduced, arg->loc, true, true);
        if (!inst || inst->isDeleted || (!allowExplicit && inst->isExplicit))
          continue;
        if (!inst->params.n || (inst->params.n > 1 && !inst->params[1].defStart))
          continue;
        bool prevUcr = inUserConvRank;
        inUserConvRank = true;
        int rk = cxxRankArg(arg, argLval, argConst, inst->params[0]);
        inUserConvRank = prevUcr;
        if (rk < 0)
          continue;
        if (bestCtor && bestCtor->isDeleted && rk >= bestRank)
          continue;
        return true;
      }
    }
  }
  if (bestCtor)
    return !bestCtor->isDeleted;
  return false;
}

void CParser::cxxStructuredBinding(const Vec<Sym>& bnames, Expr* ie, bool sbRef, bool sbConst, const Loc& sbl,
                                   Vec<Stmt*>& out) {
  Type* ity = ie->ty->plain();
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
      Var* rv_ = newVar(bnames[bi], types.ptr(ity->elem->plain()), sbl);
      rv_->mut = false;
      out.push(let(rv_, addrOf(el, types.ptr(ity->elem->plain())), sbl));
      Ent* be = bind(bnames[bi], Ent::Var_, ity->elem->plain(), sbl);
      be->var = rv_;
      be->isRef = true;
      be->cnst = sbConst;
    }
  } else if (ity->kind == Type::Struct) {
    CStruct* cs = (CStruct*)ity->sd;
    Vec<const Member_*> flds;
    for (const Member_& mb : cs->members)
      if (!isSynthMember(mb.name))
        flds.push(&mb);
    if (bnames.n != flds.n) {
      // C++17 [dcl.struct.bind]: tuple-like protocol via member or ADL get<I>(e)
      Sym getSym = strtab.intern("get");
      Vec<CxxFunc*> mcands, fcands;
      Vec<CxxFuncTmpl*> mftmpls, fftmpls;
      cxxCollectMethods(cs, getSym, mcands, &mftmpls);
      cxxCollectFreeOps(getSym, ity, nullptr, fcands, &fftmpls);
      if (mcands.n || mftmpls.n || fcands.n || fftmpls.n) {
        Expr* bptr = addrOf(baseObj, types.ptr(ity));
        for (u32 bi = 0; bi < bnames.n; bi++) {
          Vec<CxxTmplArg> expl;
          CxxTmplArg ia;
          ia.isType = false;
          ia.val = bi;
          ia.valTy = tuintptr();
          expl.push(ia);
          CxxFunc* gf = nullptr;
          bool isMem = false;
          if (mcands.n || mftmpls.n) {
            Vec<Expr*> margs;
            Vec<bool> lv, cs_;
            gf = cxxResolveCall(mcands, mftmpls, expl, true, margs, lv, cs_, sbl, "get", true, sbConst);
            isMem = gf != nullptr;
          }
          if (!gf && (fcands.n || fftmpls.n)) {
            Vec<Expr*> fargs;
            fargs.push(baseObj);
            Vec<bool> lv, cs_;
            lv.push(true);
            cs_.push(sbConst);
            gf = cxxResolveCall(fcands, fftmpls, expl, true, fargs, lv, cs_, sbl, "get", true);
          }
          if (!gf)
            cError(sbl, "structured binding count does not match member count of '%s'", S(cs->name));
          Expr* ge = nullptr;
          if (isMem) {
            Vec<Expr*> margs;
            ge = cxxCallFunc(gf, bptr, margs, sbl);
          } else {
            Vec<Expr*> fargs;
            fargs.push(baseObj);
            ge = cxxCallFunc(gf, nullptr, fargs, sbl);
          }
          Type* ety = ge->ty->plain();
          if (gf->retRef) {
            Var* rv_ = newVar(bnames[bi], types.ptr(ety), sbl);
            rv_->mut = false;
            out.push(let(rv_, addrOf(ge, types.ptr(ety)), sbl));
            Ent* be = bind(bnames[bi], Ent::Var_, ety, sbl);
            be->var = rv_;
            be->isRef = true;
            be->cnst = sbConst || gf->retConst;
          } else {
            Var* bv_ = newVar(bnames[bi], ety, sbl);
            bv_->mut = true;
            out.push(let(bv_, rv(ge), sbl));
            Ent* be = bind(bnames[bi], Ent::Var_, ety, sbl);
            be->var = bv_;
            be->cnst = sbConst;
          }
        }
        return;
      }
      cError(sbl, "structured binding count does not match member count of '%s'", S(cs->name));
    }
    Expr* bptr = addrOf(baseObj, types.ptr(ity));
    for (u32 bi = 0; bi < bnames.n; bi++) {
      const Member_* mb = flds[bi];
      Type* fty = mb->ty->plain();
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
      be->bits = mb->isBit ? mb : nullptr;
      be->enumScope = mb->enumScope;
      be->cnst = (sbConst && !mb->isRef) || mb->isConst;
    }
  } else {
    cError(sbl, "cannot decompose type %s in structured binding", tn(ity));
  }
}

bool CParser::sfinaeTypeName(u32 tokPos, CxxScope* scope, Type** outTy, bool* isRefOut, bool* isConstOut,
                             bool* isRvalRefOut) {
  SavedFnState sv(*this, true, false);
  u32 savedParseDepth = parseDepth;
  u32 savedDepth = depth;
  u32 savedBlockUsedNs = blockUsedNs.n;
  u32 instMark = sfinaeInsts.n;
  u32 savedUneval = unevalDepth;
  u32 mark = enter();
  jmp_buf jb;
  jmp_buf* prevJmp = cSfinaeJmp;
  cSfinaeJmp = &jb;
  volatile bool ok = false;
  if (setjmp(jb) == 0) {
    *outTy = parseTypeAtNoThrow(tokPos, scope, isRefOut, isConstOut, isRvalRefOut);
    ok = true;
  }
  cSfinaeJmp = prevJmp;
  unevalDepth = savedUneval;
  parseDepth = savedParseDepth;
  if (!ok)
    rollbackSfinaeInsts(instMark);
  else
    sfinaeInsts.resize(instMark);
  leave(mark);
  depth = savedDepth;
  blockUsedNs.resize(savedBlockUsedNs);
  return ok;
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

bool CParser::tryEvalNonTypePattern(u32 s, CxxScope* scope, i64& outVal) {
  TokPos saved = savePos();
  CxxScope* savedNs = curNs;
  CStruct* savedCls = curClass;
  u32 savedParseDepth = parseDepth;
  u32 savedBlockUsedNs = blockUsedNs.n;
  u32 instMark = sfinaeInsts.n;
  u32 smark = enter();
  u32 savedUneval = unevalDepth;
  u32 enterDepth = depth;
  jmp_buf jb;
  jmp_buf* prevJmp = cSfinaeJmp;
  cSfinaeJmp = &jb;
  volatile bool ok = false;
  volatile i64 val = 0;
  if (setjmp(jb) == 0) {
    curNs = scope;
    at = s;
    pendingGt = false;
    inTmplArg = true;
    Expr* ce = fold(assignment());
    if (ce->k == EK::Int) {
      val = (i64)ce->ival;
      ok = true;
    }
  }
  cSfinaeJmp = prevJmp;
  unevalDepth = savedUneval;
  parseDepth = savedParseDepth;
  if (!ok) {
    rollbackSfinaeInsts(instMark);
    blockUsedNs.resize(savedBlockUsedNs);
    depth = enterDepth;
  }
  leave(smark);
  curNs = savedNs;
  curClass = savedCls;
  restorePos(saved);
  if (ok)
    outVal = val;
  return ok;
}

bool CParser::cxxIsTypeTraitName(std::string_view tr) {
  if (tr.size() < 8 || tr[0] != '_' || tr[1] != '_')
    return false;
  static const char* const ts[] = {
      "__is_same",
      "__is_same_as",
      "__is_base_of",
      "__is_class",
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

CxxFunc* CParser::cxxMakeTmplFunc(Declor& d, const Spec& sp, CxxScope* sc, CStruct* owner, u8 member, u8 access, Sym tmplKey, const Vec<CxxTmplArg>& args) {
  Type* ft = d.ty->elem;
  CxxFunc* cf = A.make<CxxFunc>();
  cf->name = d.name;
  cf->scope = sc ? sc : curNs;
  cf->owner = owner;
  cf->member = member;
  cf->access = access;
  cf->isVirtual = sp.isVirtual;
  cf->isPure = d.isPure;
  cf->isConstMethod = d.isConstMethod;
  cf->refQual = d.refQual;
  cf->isConstexpr = sp.isConstexpr;
  cf->isExplicit = sp.isExplicit;
  cf->isExternC = false;
  cf->isVariadic = variadic(ft);
  cf->retRef = d.isRef;
  cf->retRvalRef = d.isRvalRef;
  cf->retConst = d.cnst;
  cf->retTy = d.isRef ? ft->elem->elem : ft->elem;
  cf->retPtrConst = d.ptrConst || (sp.ptrConst && sp.ty && cf->retTy->plain() == sp.ty->plain());
  if (d.retRank)
    cf->retRank = d.retRank;
  else if (sp.ty && (cf->retTy->plain() == sp.ty->plain() ||
                     (cf->retTy->plain()->kind == Type::Ptr && cf->retTy->plain()->elem->plain() == sp.ty->plain())))
    cf->retRank = sp.rank;
  cf->retEnumScope = d.retEnumScope ? d.retEnumScope : (sp.ty && cf->retTy->plain() == sp.ty->plain() ? sp.enumScope : nullptr);
  cf->isTmplInst = true;
  cf->tmplArgsMangled = tmplKey;
  cf->loc = d.loc;
  for (Sym ep : d.emptyPacks)
    cf->emptyPacks.push(ep);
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
    cf->params.push(cp);
  }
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
    astParams.push(cxxByHiddenPtr(cp) ? types.ptr(cp.ty->plain()) : cp.ty->plain());
  if (cf->isVariadic)
    astParams.push(tdots);
  Type* astRet = cf->retRef ? types.ptr(cf->retTy->plain()) : cf->retTy->plain();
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
    if (x)
      x->fn = f;
    else
      internalFns.set(cf->mangled, f);
  }
  fnAttrs(f, sp);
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
  case T_CARET: return "operator^";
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

Expr* CParser::cxxAllocCall(Expr* sz, bool isArray, const Loc& l) {
  // 1. Check user-declared operator new / operator new[]
  Sym opSym = strtab.intern(isArray ? "operator new[]" : "operator new");
  if (Ent* e = cxxLookupInScope(globalNs, opSym, false)) {
    if (e->k == Ent::Overload && e->overloads) {
      Vec<Expr*> args;
      args.push(sz);
      Vec<bool> lv, cs;
      lv.push(false);
      cs.push(false);
      if (CxxFunc* cf = cxxResolveOverload(*e->overloads, args, lv, cs, l, S(opSym), true))
        return cxxCallFunc(cf, nullptr, args, l);
    }
  }
  // 2. If rivr std.alloc's 'alloc' is linked and no 'malloc' is defined, call alloc(i64)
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
  // 3. Call malloc(size_t)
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

Stmt* CParser::cxxFreeCall(Expr* ptr, bool isArray, const Loc& l) {
  Sym opSym = strtab.intern(isArray ? "operator delete[]" : "operator delete");
  if (Ent* e = cxxLookupInScope(globalNs, opSym, false)) {
    if (e->k == Ent::Overload && e->overloads) {
      Vec<Expr*> args;
      args.push(retype(ptr, types.ptr(types.tvoid)));
      Vec<bool> lv, cs;
      lv.push(false);
      cs.push(false);
      if (CxxFunc* cf = cxxResolveOverload(*e->overloads, args, lv, cs, l, S(opSym), true))
        return exprStmt(cxxCallFunc(cf, nullptr, args, l));
    }
  }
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

void CParser::cxxNamespace() {
  bool isInline = acceptKey(K_inline);
  at++;  // consume 'namespace'
  attributes();
  bool isAnon = k() == T_LBRACE;
  Sym nm = isAnon ? strtab.internf("_A%u", anonNsCount++) : ident("a namespace name");
  attributes();
  // Namespace alias: namespace foo = bar::baz;
  if (!isAnon && accept(T_ASSIGN)) {
    CxxScope* sc = nullptr;
    u32 nextOff = 0;
    if (peekScopePrefix(0, sc, nextOff))
      at += nextOff;
    Sym tnm = ident("a namespace name");
    CxxScope* target = sc ? cxxLookupScopeIn(sc, tnm) : cxxLookupScope(tnm);
    if (target)
      curNs->subNs.set(nm, target);
    expect(T_SEMI);
    return;
  }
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
    bool stat = false, ext = false, inl = false, gnu = gnu89, init = false, def = false;
    Vec<Sym> fns;
    while (at < toks.n && !def && k() != T_SEMI) {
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
      } else if (k() == T_LBRACE) {
        def = !init;
        skipBraces();
      } else {
        init = k() == T_ASSIGN || (init && k() != T_COMMA);
        if (k() == T_IDENT && !w && k(1) == T_LPAREN && !init)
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
  nextFile();
  cxx = isCpp;
  globalNs = A.make<CxxScope>();
  srcLocImplTy = nullptr;
  fnLocalSeq.clear();
  exprEnums.clear();
  exprTmplSets.clear();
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
  at = 0;
  packs.clear();
  cPreprocess(path, defs, dirs, includes, toks, packs, !cxx && cStd >= 2023, cxx);
  // exceptions: known before the first constructor (but not for 'throw()')
  for (; cxx && at < toks.n; at++)
    if (key() == K_try || (key() == K_throw && !(k(1) == T_LPAREN && k(2) == T_RPAREN))) {
      cxxEnableEh();
      break;
    }
  if (cxx)
    cxxFnTries();
  inlineNames(cStd < 1999);
  at = 0;
  u32 mark = enter();
  while (at < toks.n)
    if (!accept(T_SEMI))
      declaration(nullptr);
  if (cxx)
    cxxDefinePending(nullptr);
  if (cxx && cxxGlobalInits.n) {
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
