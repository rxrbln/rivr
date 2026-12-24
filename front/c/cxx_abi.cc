// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// class layout after the Itanium C++ ABI
#include "parse_priv.h"

namespace rivr_c {

// fn(class, offset) for the empty classes in an object of t at off, those from limit on left out
template <typename F>
static void emptyParts(Type* t, u64 off, u64 limit, bool whole, F& fn) {
  t = t->plain();
  u64 n = 1, step = 0;
  for (; t->kind == Type::Array; t = t->elem->plain()) {
    n *= t->len;
    step = t->elem->size();
  }
  if (t->kind != Type::Struct || !((CStruct*)t->sd)->hasEmpty)
    return;
  CStruct* c = (CStruct*)t->sd;
  for (u64 k = 0; k < n && off < limit; k++, off += step) {
    if (c->isEmptyClass)
      fn(c, off);
    for (const Member_& x : c->members)
      if (!x.isBit && !x.isRef && (whole || !x.isVirtBase))
        emptyParts(x.ty, off + x.off, limit, !x.isBase, fn);
  }
}

// an object of t has a subobject of class e at off
static bool hasPart(Type* t, u64 off, const CStruct* e, bool whole) {
  t = t->plain();
  for (; t->kind == Type::Array; t = t->elem->plain()) {
    if (off >= t->size())
      return false;
    off %= t->elem->size();
  }
  if (t->kind != Type::Struct || !((CStruct*)t->sd)->hasEmpty)
    return false;
  const CStruct* c = (CStruct*)t->sd;
  if (c == e && !off)
    return true;
  for (const Member_& x : c->members)
    if (!x.isBit && !x.isRef && (whole || !x.isVirtBase) && off >= x.off && hasPart(x.ty, off - x.off, e, !x.isBase))
      return true;
  return false;
}

// member n of d at off, within the first size bytes used, puts an empty class
// where an earlier member has one of the same class
bool CParser::cxxPartConflict(const CStruct* d, u32 n, u64 off, u64 size) {
  bool hit = false;
  auto check = [&](const CStruct* e, u64 at) {
    for (u32 j = 0; j < n && !hit; j++) {
      const Member_& y = d->members[j];
      hit = !y.isBit && !y.isRef && at >= y.off && hasPart(y.ty, at - y.off, e, !y.isBase);
    }
  };
  if (!d->members[n].isRef)
    emptyParts(d->members[n].ty, off, size, !d->members[n].isBase, check);
  return hit;
}

// a POD in the sense of C++03, whose tail padding is not used by others (ABI 1.1)
bool CParser::cxxLayoutPod(const CStruct* d, const Vec<Member_>& data) {
  auto provided = [](const CxxFunc* f) { return !f->isImplicit && !f->isDefaulted && !f->isDeleted; };
  if (d->cxxBases.n || d->hasVptr || d->ctorTmpls.n || (d->dtorFn && provided(d->dtorFn)))
    return false;
  for (const CxxFunc* f : d->ctors)
    if (provided(f))
      return false;
  Sym assign = strtab.intern("operator=");
  for (const CxxFunc* f : d->methods)
    if (f->name == assign && provided(f) && f->params.n == 1 && f->params[0].ty->plain() == d->ty && !f->params[0].isRvalRef)
      return false;
  for (const Member_& x : data) {
    Type* t = x.ty->plain();
    while (t->kind == Type::Array)
      t = t->elem->plain();
    if (x.isRef || x.defInitTok || x.overlaps || (x.access && (x.name || !x.isBit)) || (x.isBit && x.bits > t->size() * 8) ||
        (t->kind == Type::Struct && !((CStruct*)t->sd)->layoutPod))
      return false;
  }
  return true;
}

// the subobjects of c at off of vb (of the complete object: null) in inheritance
// graph order, fn(class, virtual base, offset in it); virtual ones once
template <typename F>
static void walkParts(CStruct* c, CStruct* vb, u64 off, Vec<CStruct*>& seen, F& fn) {
  fn(c, vb, off);
  for (const CStruct::BaseSub& b : c->cxxBases) {
    if (!b.isVirtual) {
      walkParts(b.base, vb, off + b.off, seen, fn);
      continue;
    }
    bool dup = false;
    for (CStruct* s : seen)
      dup |= s == b.base;
    if (dup)
      continue;
    seen.push(b.base);
    walkParts(b.base, b.base, 0, seen, fn);
  }
}

void CParser::cxxCollectVbases(CStruct* d) {
  auto add = [&](CStruct* b) {
    for (const CStruct::VBase& v : d->vbases)
      if (v.base == b)
        return;
    d->vbases.push(CStruct::VBase{b, 0});
  };
  for (const CStruct::BaseSub& b : d->cxxBases) {
    if (b.isVirtual)
      add(b.base);
    for (const CStruct::VBase& v : b.base->vbases)
      add(v.base);
  }
}

// ABI 2.4: the primary base, the order of the parts and their offsets
void CParser::cxxLayoutClass(CStruct* d, const Vec<Member_>& data, const Spec& sp) {
  // the virtual bases that share the place of a class they are the primary base of, the first one
  struct Claim {
    CStruct *vb, *in;
    u64 off;
  };
  Vec<Claim> claims;
  auto claimOf = [&](CStruct* vb) -> Claim* {
    for (Claim& c : claims)
      if (c.vb == vb)
        return &c;
    return nullptr;
  };
  auto collect = [&](CStruct* c, CStruct* vb, u64 off) {
    if (c != d && c->primaryVirt && !claimOf(c->vptrBase))
      claims.push(Claim{c->vptrBase, vb, off});
  };
  for (const CStruct::BaseSub& b : d->cxxBases)
    if (!b.isVirtual && b.base->hasVptr && !d->vptrBase)
      d->vptrBase = b.base;
  Vec<CStruct*> seen;
  if (d->vbases.n)
    walkParts(d, nullptr, 0, seen, collect);
  if (d->vbases.n && !d->vptrBase) {
    CStruct* first = nullptr;
    for (const CStruct::VBase& v : d->vbases)
      if (v.base->nearlyEmpty && (!first || (claimOf(first) && !claimOf(v.base))))
        first = v.base;
    d->vptrBase = first;
    d->primaryVirt = first;
  }

  bool noData = true;
  for (const Member_& x : data)
    noData &= x.isBit ? !x.bits : x.overlaps && x.ty->plain()->kind == Type::Struct && ((CStruct*)x.ty->plain()->sd)->isEmptyClass;
  d->isEmptyClass = noData && !d->isUnion && !d->hasVptr;
  d->hasEmpty = false;
  for (const CStruct::BaseSub& b : d->cxxBases) {
    d->isEmptyClass &= b.base->isEmptyClass;
    d->hasEmpty |= b.base->hasEmpty;
  }
  for (const Member_& x : data) {
    Type* t = x.ty->plain();
    while (t->kind == Type::Array)
      t = t->elem->plain();
    d->hasEmpty |= !x.isRef && t->kind == Type::Struct && ((CStruct*)t->sd)->hasEmpty;
  }
  d->hasEmpty |= d->isEmptyClass;
  d->layoutPod = cxxLayoutPod(d, data);

  // the primary base or the virtual pointer, the other bases, the members, the virtual bases
  d->members.clear();
  auto addBase = [&](CStruct* b, bool virt) {
    Member_ x;
    x.name = d->members.n ? strtab.internf(".base%u", d->members.n) : strtab.intern(".base");
    x.loc = d->loc;
    x.ty = b->ty;
    x.isBase = true;
    x.isVirtBase = virt;
    d->members.push(x);
  };
  Vec<u32> at;
  at.resize(d->cxxBases.n);
  for (u32 i = 0; i < d->cxxBases.n; i++)
    if (d->cxxBases[i].base == d->vptrBase && !d->primaryVirt && !d->cxxBases[i].isVirtual) {
      at[i] = 0;
      addBase(d->vptrBase, false);
    }
  if (d->hasVptr && !d->members.n) {
    Member_ x;
    x.name = strtab.intern(".vptr");
    x.loc = d->loc;
    x.ty = types.ptr(types.ptr(types.tu8));
    d->members.push(x);
  }
  for (u32 i = 0; i < d->cxxBases.n; i++) {
    const CStruct::BaseSub& b = d->cxxBases[i];
    if (b.isVirtual || (b.base == d->vptrBase && !d->primaryVirt))
      continue;
    at[i] = d->members.n;
    addBase(b.base, false);
  }
  u32 firstData = d->members.n;
  for (const Member_& x : data) {
    d->members.push(x);
    if (x.isRef)  // stored as a pointer
      d->members.back().ty = types.ptr(x.ty->unqual());
  }
  u32 firstVirt = d->members.n;
  for (const CStruct::VBase& v : d->vbases)
    if (!(d->primaryVirt && v.base == d->vptrBase) && !claimOf(v.base))
      addBase(v.base, true);

  layoutStruct(d, sp.packed, sp.align ? sp.align : 1);
  if (!d->size)
    d->size = d->align;
  for (u32 i = 0; i < data.n; i++)
    d->members[firstData + i].ty = data[i].ty;
  for (u32 i = 0; i < d->cxxBases.n; i++)
    if (!d->cxxBases[i].isVirtual)
      d->cxxBases[i].off = d->members[at[i]].off;
  // the offsets of the shared ones, whose places may be in others
  claims.clear();
  seen.clear();
  if (d->vbases.n)
    walkParts(d, nullptr, 0, seen, collect);
  auto place = [&](auto& self, CStruct* b) -> u64 {
    if (d->primaryVirt && b == d->vptrBase)
      return 0;
    if (Claim* c = claimOf(b))
      return (c->in ? self(self, c->in) : 0) + c->off;
    for (u32 i = firstVirt; i < d->members.n; i++)
      if (d->members[i].ty == b->ty)
        return d->members[i].off;
    return 0;
  };
  for (CStruct::VBase& v : d->vbases)
    v.off = place(place, v.base);
  for (CStruct::BaseSub& b : d->cxxBases)
    if (b.isVirtual)
      b.off = cxxVbaseOff(d, b.base);
  d->nearlyEmpty = d->hasVptr && noData && d->nvSize == types.ptrBytes;
}

// --- conversions ---

// an expression whose pointer is the address of a whole variable
static bool wholeObject(const Expr* p) {
  const Type* t = p->ty->plain()->elem->plain();
  while (p->k == EK::Cast)
    p = p->a;
  return p->k == EK::AddrOf && p->a->k == EK::Name && p->a->var && p->a->var->ty->plain() == t;
}

// entries of c's virtual table before its address point, the nearest first (ABI
// 2.5.2, 2.5.3): offsets of virtual bases, and of a virtual base (virt) from it to
// the classes that override its functions
struct VNeg {
  CStruct* vbase = nullptr;
  CxxFunc* fn = nullptr;
  u64 off = 0;  // the part of c that declares fn, in the virtual base in
  const CStruct* in = nullptr;
};

template <typename F>
static void forVirtuals(const CStruct* c, F fn) {
  for (u32 k = 0; k <= c->methods.n; k++) {
    if (k == c->dtorPos && c->dtorFn && c->dtorFn->isVirtual)
      fn(c->dtorFn);
    if (k < c->methods.n && c->methods[k]->isVirtual)
      fn(c->methods[k]);
  }
}

static bool cxxSameVirtual(const CxxFunc* f, const CxxFunc* of) {
  return f->member == of->member &&
         (f->member == MK_DTOR || (f->member == MK_METHOD && f->name == of->name && CParser::cxxSameSig(f, of)));
}

static void vcallNegs(const CStruct* c, u64 off, const CStruct* in, Vec<VNeg>& out) {
  if (c->vptrBase)
    vcallNegs(c->vptrBase, c->primaryVirt ? 0 : off, c->primaryVirt ? c->vptrBase : in, out);
  forVirtuals(c, [&](CxxFunc* f) {
    for (const VNeg& n : out)
      if (n.fn && cxxSameVirtual(f, n.fn))
        return;
    out.push(VNeg{nullptr, f, off, in});
  });
  for (const CStruct::BaseSub& b : c->cxxBases)
    if (!b.isVirtual && b.base != c->vptrBase && b.base->hasVptr)
      vcallNegs(b.base, off + b.off, in, out);
}

static void vtableNegs(const CStruct* c, bool virt, const CStruct* in, Vec<VNeg>& out) {
  if (c->vptrBase)
    vtableNegs(c->vptrBase, c->primaryVirt, c->primaryVirt ? c->vptrBase : in, out);
  for (const CStruct::VBase& v : c->vbases) {
    bool dup = false;
    for (const VNeg& n : out)
      dup |= n.vbase == v.base;
    if (!dup)
      out.push(VNeg{v.base, nullptr, 0, nullptr});
  }
  if (virt)
    vcallNegs(c, 0, in, out);
}

// the entry for a virtual base or function, in bytes from the address point
static i64 negEntry(const CStruct* c, bool virt, const CStruct* vbase, const CxxFunc* fn) {
  Vec<VNeg> negs;
  vtableNegs(c, virt, nullptr, negs);
  for (u32 i = 0; i < negs.n; i++)
    if (vbase ? negs[i].vbase == vbase : negs[i].fn && cxxSameVirtual(fn, negs[i].fn))
      return -(i64)(i + 3) * types.ptrBytes;
  fatal("internal: no such virtual base");
}

// where the object at ptr (a variable) has its virtual base, off in it; constructors
// and destructors know the table of the class part they work on from the VTT
Expr* CParser::cxxVbasePtr(Expr* ptr, CStruct* virt, u64 off, const Loc& l) {
  CStruct* d = (CStruct*)ptr->ty->plain()->elem->plain()->sd;
  Type *pu8 = types.ptr(types.tu8), *ptab = types.ptr(pu8);
  const Expr* o = ptr;
  while (o->k == EK::Cast)
    o = o->a;
  Expr* tab = vttVar && o->k == EK::Name && o->var == vttThis ? deref(nameOf(vttVar, l), l)
                                                              : deref(retype(ptr, types.ptr(ptab)), l);
  tab = advance(retype(tab, pu8), num((u64)-negEntry(d, false, virt, nullptr), tintptr(), l), true, l);
  Expr* delta = deref(retype(tab, types.ptr(tintptr())), l);
  delta->ro = true;
  return cxxPtrAdjust(advance(retype(ptr, pu8), delta, false, l), pu8, (i64)off, l);
}

// ptr to a class converted to the part p of its objects; null stays null if nullSafe
Expr* CParser::cxxToPart(Expr* ptr, const BasePart& p, Type* to, const Loc& l, bool nullSafe) {
  CStruct* d = (CStruct*)ptr->ty->plain()->elem->plain()->sd;
  bool whole = wholeObject(ptr);
  if (!p.virt || whole)
    return cxxPtrAdjust(ptr, to, (i64)(p.off + (p.virt ? cxxVbaseOff(d, p.virt) : 0)), l, nullSafe && !whole);
  Vec<Stmt*> ss;
  if (ptr->k != EK::Name) {
    Var* v = newVar(strtab.internf("__vb_%u", statics++), types.ptr(d->ty), l);
    ss.push(let(v, ptr, l));
    ptr = nameOf(v, l);
  }
  Expr* r = retype(cxxVbasePtr(ptr, p.virt, p.off, l), to);
  if (nullSafe)
    r = select(isTrue(nameOf(ptr->var, noLoc)), r, mk(EK::Null, to, l), noLoc);
  return ss.n ? seq(ss, r) : r;
}

Expr* CParser::cxxToBase(Expr* ptr, CStruct* base, const Loc& l, bool nullSafe) {
  CStruct* d = (CStruct*)ptr->ty->plain()->elem->plain()->sd;
  Type* to = types.ptr(base->ty);
  BasePart p;
  u32 n = findBase(d, base, p);
  if (!n)
    return retype(ptr, to);
  if (n > 1)
    cError(l, "'%s' has more than one base class '%s'", S(d->name), S(base->name));
  return cxxToPart(ptr, p, to, l, nullSafe);
}

// p to the part of its object that a qualified name's class is
Expr* CParser::cxxPartOf(Expr* p, CStruct* cls, bool cnst, bool vol, const Loc& l) {
  if (p->ty->plain()->elem->plain() != cls->ty)
    p = cxxToBase(p, cls, l);
  return retype(p, types.ptr(full(vol ? types.volat(cls->ty) : cls->ty, cnst)));
}

// the inverse, for a pointer to a base class part of a derived object (static_cast)
Expr* CParser::cxxToDerived(Expr* ptr, CStruct* derived, const Loc& l, bool nullSafe) {
  CStruct* b = (CStruct*)ptr->ty->plain()->elem->plain()->sd;
  BasePart p;
  u32 n = findBase(derived, b, p);
  if (n > 1)
    cError(l, "'%s' has more than one base class '%s'", S(derived->name), S(b->name));
  if (n && p.virt)
    cError(l, "cannot cast from the virtual base class '%s' to '%s'", S(b->name), S(derived->name));
  return cxxPtrAdjust(ptr, types.ptr(derived->ty), n ? -(i64)p.off : 0, l, nullSafe);
}

// a direct base class part of the object of d that a member function works on
Expr* CParser::cxxPartPtr(CStruct* d, const CStruct::BaseSub& b, Var* tv, const Loc& l) {
  if (b.isVirtual)
    return retype(cxxVbasePtr(retype(nameOf(tv, l), types.ptr(d->ty)), b.base, 0, l), types.ptr(b.base->ty));
  return cxxPtrAdjust(nameOf(tv, l), types.ptr(b.base->ty), (i64)b.off, l);
}

// --- virtual functions and tables ---

// a slot of the virtual table of the object at obj. (Constructors change
// its pointer to the table: only the table is constant)
Expr* CParser::cxxVirtualFn(Expr* obj, u32 slot, Type* ft, const Loc& l) {
  Expr* tab = deref(retype(obj, types.ptr(types.ptr(types.ptr(types.tu8)))), l);
  Expr* f = index(tab, num(slot, tintptr(), l), l);
  f->ro = true;
  return retype(f, ft);
}

void CParser::cxxMarkVirtual(CStruct* d) {
  auto inBases = [](auto& self, const CStruct* c, const CxxFunc* f) -> bool {
    bool hit = false;
    for (const CStruct::BaseSub& b : c->cxxBases) {
      if (!b.base->hasVptr)
        continue;
      forVirtuals(b.base, [&](CxxFunc* g) { hit |= cxxSameVirtual(f, g); });
      if (hit || self(self, b.base, f))
        return true;
    }
    return false;
  };
  for (const CStruct::BaseSub& b : d->cxxBases)
    d->hasVptr |= b.base->hasVptr;
  d->hasVptr |= d->vbases.n != 0;
  auto mark = [&](CxxFunc* f) {
    if ((f->member == MK_METHOD || f->member == MK_DTOR) && !f->isVirtual && d->hasVptr)
      f->isVirtual = inBases(inBases, d, f);
    d->hasVptr |= f->isVirtual;
  };
  for (CxxFunc* f : d->methods)
    mark(f);
  if (d->dtorFn)
    mark(d->dtorFn);
  for (const CStruct::BaseSub& b : d->cxxBases)
    d->isPolymorphic |= b.base->isPolymorphic;
  forVirtuals(d, [&](CxxFunc*) { d->isPolymorphic = true; });
}

// the class whose pointer or reference f returns
static CStruct* resultClass(const CxxFunc* f) {
  Type* t = f->retTy->plain();
  if (!f->retRef && !f->retRvalRef)
    t = t->kind == Type::Ptr ? t->elem->plain() : nullptr;
  return t && t->kind == Type::Struct ? (CStruct*)t->sd : nullptr;
}

// the result of f, called where of's is expected, is a pointer or reference to a
// derived class at another place than its base class part: 1, 2 at one that varies (ABI 2.5.2)
u32 CParser::cxxCovariant(const CxxFunc* f, const CxxFunc* of, BasePart& p) const {
  CStruct *a = resultClass(f), *b = resultClass(of);
  if (!a || !b || a == b || !findBase(a, b, p))
    return 0;
  return p.virt ? 2 : p.off != 0;
}

void CParser::cxxAssignVslots(CStruct* d) {
  if (d->vptrBase) {
    for (CxxFunc* f : d->vptrBase->vslots)
      d->vslots.push(f);
    for (CxxFunc* f : d->vptrBase->vslotOf)
      d->vslotOf.push(f);
  }
  forVirtuals(d, [&](CxxFunc* f) {
    BasePart p;
    bool found = false;
    for (u32 k = 0; k < d->vslots.n; k++)
      if (cxxSameVirtual(f, d->vslotOf[k]) && !cxxCovariant(f, d->vslotOf[k], p)) {
        d->vslots[k] = f;
        if (!found)
          f->vslot = k;
        found = true;
      }
    if (found)
      return;
    f->vslot = d->vslots.n;
    // a destructor has two: the complete and the deleting one
    for (u32 k = 0; k < (f->member == MK_DTOR ? 2 : 1); k++) {
      d->vslots.push(f);
      d->vslotOf.push(f);
    }
  });
}

// a function of f's signature that only calls it, named after the ABI (5.1.4.2)
Func* CParser::cxxThunk(CxxFunc* cf, Func* target, const ThunkAdj& a) {
  StrBuf b;
  auto put = [&](i64 v) {
    if (v < 0)
      b.put('n');
    b.putU64((u64)(v < 0 ? -v : v)).put('_');
  };
  auto offset = [&](bool virt, i64 nv, i64 v) {
    b.put(virt ? 'v' : 'h');
    put(nv);
    if (virt)
      put(v);
  };
  b.put("_ZT");
  if (a.ret)
    b.put('c');
  offset(a.vcall, a.nv, a.vcall);
  if (a.ret)
    offset(a.retVbase, a.retNv, a.retVbase);
  std::string_view tn = S(target->name);
  b.put(tn.substr(0, 2) == "_Z" ? tn.substr(2) : tn);
  Sym name = b.intern();
  if (Func* f = thunks.find(name))
    return f;
  const Loc& l = cf->loc;
  if (cf->isVariadic)
    cError(l, "the virtual function '%s' with '...' overrides one of a base class at another place", S(cf->name));
  Func* f = A.make<Func>();
  thunks.set(name, f);
  f->name = name;
  f->loc = l;
  f->pub = f->weak = target->pub;
  f->ty = target->ty;
  f->ret = target->ret;
  f->checked = true;
  if (f->pub) {
    Extern* x = ext(name);
    x->fn = f;
    x->defined = true;
  }
  cxxUseFn(target, l);
  Func* savedFn = fn;
  fn = f;
  Type *pu8 = types.ptr(types.tu8), *poff = types.ptr(tintptr());
  // the offset at the bytes at of the virtual table of the object at p
  auto entry = [&](Expr* p, i64 at) {
    Expr* tab = deref(retype(p, types.ptr(pu8)), l);
    return deref(retype(advance(tab, num((u64)at, tintptr(), l), false, l), poff), l);
  };
  Vec<Param> ps;
  Vec<Expr*> args;
  Vec<Stmt*> ss;
  for (u32 i = 0; i < f->ty->params.n; i++) {
    Var* v = newVar(strtab.internf("__p%u", i), f->ty->params[i], l);
    v->param = true;
    Param q;
    q.name = v->name;
    q.loc = l;
    q.var = v;
    ps.push(q);
    Expr* x = nameOf(v, l);
    if (!i) {
      Var* self = newVar(strtab.intern("__self"), pu8, l);
      ss.push(let(self, cxxPtrAdjust(x, pu8, a.nv, l), l));
      x = nameOf(self, l);
      if (a.vcall)
        x = advance(x, entry(x, a.vcall), false, l);
      x = retype(x, f->ty->params[0]);
    }
    args.push(x);
  }
  f->params = A.slice(ps);
  Expr* call = mk(EK::Call, target->ret, l);
  call->fn = target;
  call->args = A.slice(args);
  if (target->ret->kind == Type::Void) {
    ss.push(effect(call));
  } else {
    Stmt* r = mkS(SK::Return, l);
    r->e = call;
    if (a.ret) {
      Var* v = newVar(strtab.intern("__res"), pu8, l);
      ss.push(let(v, retype(call, pu8), l));
      Expr* x = nameOf(v, l);
      if (a.retVbase)
        x = advance(x, entry(x, a.retVbase), false, l);
      x = retype(cxxPtrAdjust(x, pu8, a.retNv, l), target->ret);
      r->e = cf->retRef ? x : select(isTrue(nameOf(v, l)), x, mk(EK::Null, target->ret, l), l);
    }
    ss.push(r);
  }
  f->body = mkS(SK::Block, l);
  f->body->body = A.slice(ss);
  addFunc(f);
  fn = savedFn;
  return f;
}

Func* CParser::cxxDeletingDtor(CxxFunc* cf) {
  if (cf->delFn)
    return cf->delFn;
  const Loc& l = cf->loc;
  Func* f = cf->delFn = A.make<Func>();
  f->name = mangleFunc(cf, '0');
  f->loc = l;
  f->pub = f->weak = cf->fn->pub;
  f->ty = cf->fn->ty;
  f->ret = types.tvoid;
  f->checked = true;
  if (f->pub) {
    Extern* x = ext(f->name);
    x->fn = f;
    x->defined = true;
  }
  addFunc(f);
  Func* savedFn = fn;
  fn = f;
  Var* tv = newVar(strtab.intern("this"), f->ty->params[0], l);
  tv->param = true;
  Vec<Param> ps;
  Param q;
  q.name = tv->name;
  q.loc = l;
  q.var = tv;
  ps.push(q);
  f->params = A.slice(ps);
  Vec<Stmt*> ss;
  Vec<Expr*> args;
  args.push(nameOf(tv, l));
  cxxUseFn(cf->fn, l);
  ss.push(effect(cxxCallDirectFn(cf->fn, args, l)));
  ss.push(cxxDeleteCall(cf->owner->ty, nameOf(tv, l), num(cf->owner->ty->size(), tuintptr(), l), false, false, l));
  f->body = mkS(SK::Block, l);
  f->body->body = A.slice(ss);
  fn = savedFn;
  return f;
}

// a virtual table group: of cls, or of it as the part at off of a whole object under construction
struct VtGroup {
  CStruct *cls, *whole;
  u64 off;
  // for the tables themselves, just their layout, or the thunks of the function of
  enum Mode : u8 { Tables,
                   Layout,
                   Thunks } mode = Tables;
  CxxFunc* of = nullptr;
  Vec<Expr*> elems;
  Vec<CStruct::VtPoint> points;

  u64 virtOff(const CStruct* v) const { return CParser::cxxVbaseOff(whole, v); }
  i64 point(const CStruct* c, u64 at) const {
    for (const CStruct::VtPoint& p : points)
      if (p.base == c && p.off == at)
        return p.idx;
    return -1;
  }
  // the class part c at `at` has the part base at `off`
  bool contains(const CStruct* c, u64 at, const CStruct* base, u64 to, CParser::BasePart* where = nullptr) const {
    bool hit = false;
    auto scan = [&](auto& self, const CStruct* x, CStruct* virt, u64 o, u64 abs) -> void {
      if (hit)
        return;
      if (x == base) {
        hit = abs == to;
        if (hit && where)
          *where = CParser::BasePart{virt, o};
        return;
      }
      for (const CStruct::BaseSub& b : x->cxxBases)
        if (!b.isVirtual)
          self(self, b.base, virt, o + b.off, abs + b.off);
    };
    scan(scan, c, nullptr, 0, at);
    for (const CStruct::VBase& v : c->vbases)
      scan(scan, v.base, v.base, 0, virtOff(v.base));
    return hit;
  }
  struct Over {
    CStruct* cls = nullptr;
    u64 off = 0;
    CxxFunc* fn = nullptr;
  };
  // the parts of cls, each with the parts that it is a direct base of
  struct Part {
    CStruct* cls;
    u64 off;
    Vec<u32> derived;
    static constexpr bool relocatable = true;
  };
  Vec<Part> parts;
  u32 partAt(const CStruct* c, u64 o) const {
    u32 k = 0;
    while (k < parts.n && (parts[k].cls != c || parts[k].off != o))
      k++;
    return k;
  }
  void addParts(CStruct* c, u64 o) {
    const u32 k = parts.n;
    parts.push(Part{c, o, {}});
    for (const CStruct::BaseSub& b : c->cxxBases) {
      const u64 to = b.isVirtual ? virtOff(b.base) : o + b.off;
      const u32 x = b.isVirtual ? partAt(b.base, to) : parts.n;
      if (x == parts.n)
        addParts(b.base, to);
      parts[x].derived.push(k);
    }
  }
  // the final overrider [class.virtual]/2 of f, a function of the class part at `at`:
  // of the parts derived from it those that declare one and no further derived one does
  Over overrider(CxxFunc* f, u64 at, bool& many) {
    if (!parts.n)
      addParts(cls, off);
    enum : u8 { Unseen,
                None,
                Found };
    Vec<u8> state;
    state.resize(parts.n);
    Over best;
    many = false;
    auto up = [&](auto& self, u32 k) -> bool {
      if (state[k])
        return state[k] == Found;
      bool hit = false;
      for (u32 d : parts[k].derived)
        hit |= self(self, d);
      CxxFunc* own = nullptr;
      if (!hit)
        forVirtuals(parts[k].cls, [&](CxxFunc* g) {
          if (cxxSameVirtual(g, f))
            own = g;
        });
      if (own) {
        many |= best.fn != nullptr;
        if (!best.fn)
          best = Over{parts[k].cls, parts[k].off, own};
      }
      state[k] = hit || own ? Found : None;
      return state[k] == Found;
    };
    if (const u32 k = partAt(f->owner, at); k < parts.n)
      up(up, k);
    return best;
  }
};

// the group's table for the class part c at `at` and those that share its pointer
static void vtTable(CParser& p, VtGroup& g, CStruct* c, u64 at, bool virt) {
  const Loc& l = g.cls->loc;
  Type* pu8 = types.ptr(types.tu8);
  auto word = [&](i64 v) { g.elems.push(p.num((u64)v, pu8, l)); };
  auto final = [&](CxxFunc* f, u64 to) {
    bool many = false;
    VtGroup::Over o = g.overrider(f, to, many);
    if (many && g.cls == g.whole)
      cError(l, "the virtual function '%s' of '%s' has no unique final overrider in '%s'", S(f->name), S(f->owner->name), S(g.cls->name));
    return o;
  };
  Vec<VNeg> negs;
  vtableNegs(c, virt, nullptr, negs);
  for (u32 i = negs.n; i-- > 0;) {
    if (negs[i].vbase) {
      word((i64)(g.virtOff(negs[i].vbase) - at));
      continue;
    }
    VtGroup::Over o = final(negs[i].fn, (negs[i].in ? g.virtOff(negs[i].in) : at) + negs[i].off);
    word(o.fn ? (i64)(o.off - at) : 0);
  }
  word(-(i64)(at - g.off));
  g.elems.push(g.mode != VtGroup::Tables ? nullptr : p.varAddr(p.cxxTypeInfoGlobal(g.cls->ty, l), 0, pu8, l));
  // (a virtual primary base may be elsewhere in the whole object)
  Vec<CStruct*> chain;
  for (CStruct* x = c; x; x = x->primaryVirt && g.virtOff(x->vptrBase) != at ? nullptr : x->vptrBase) {
    chain.push(x);
    g.points.push(CStruct::VtPoint{x, at, g.elems.n});
  }
  auto shares = [&](CStruct* x) {
    for (CStruct* y : chain)
      if (y == x)
        return true;
    return false;
  };
  for (u32 k = 0; k < c->vslots.n; k++) {
    CxxFunc *f = c->vslots[k], *as = c->vslotOf[k];
    VtGroup::Over o;
    if (shares(f->owner))
      o = final(f, at);
    if (as != f && shares(as->owner))
      final(as, at);
    if (o.fn && o.fn->isPure && g.cls == g.whole)
      g.cls->isAbstract = true;
    if (!o.fn || o.fn->isPure || o.fn->isDeleted || g.mode == VtGroup::Layout || (g.of && g.of != o.fn)) {
      word(0);
      continue;
    }
    Func* target = k && f->member == MK_DTOR && c->vslots[k - 1] == f ? p.cxxDeletingDtor(o.fn) : o.fn->fn;
    CParser::ThunkAdj a;
    if (o.off != at || !shares(o.cls)) {
      CParser::BasePart b;
      g.contains(o.cls, o.off, f->owner, at, &b);
      a.nv = b.virt ? -(i64)b.off : (i64)(o.off - at);
      if (b.virt)
        a.vcall = negEntry(b.virt, true, nullptr, f);
    }
    CParser::BasePart r;
    if (u32 cov = f->member == MK_DTOR ? 0 : p.cxxCovariant(o.fn, as, r)) {
      a.ret = true;
      a.retNv = (i64)r.off;
      if (cov == 2)
        a.retVbase = negEntry(resultClass(o.fn), false, r.virt, nullptr);
    }
    if (a.nv || a.vcall || a.ret) {
      target = p.cxxThunk(o.fn, target, a);
      target->weak &= !g.of;
    }
    g.elems.push(g.of ? nullptr : p.fnAddr(target, pu8, l));
  }
}

static void vtTables(CParser& p, VtGroup& g) {
  auto second = [&](auto& self, CStruct* c, u64 at) -> void {
    for (const CStruct::BaseSub& b : c->cxxBases)
      if (!b.isVirtual && b.base->hasVptr) {
        if (b.base != c->vptrBase || c->primaryVirt)
          vtTable(p, g, b.base, at + b.off, false);
        self(self, b.base, at + b.off);
      }
  };
  vtTable(p, g, g.cls, g.off, false);
  second(second, g.cls, g.off);
  for (const CStruct::VBase& v : g.cls->vbases) {
    u64 at = g.virtOff(v.base);
    bool shared = !v.base->hasVptr;
    auto claims = [&](CStruct* c, CStruct* vb, u64 off) {
      shared |= c->primaryVirt && c->vptrBase == v.base &&
                at == (vb ? g.virtOff(vb) + off : g.off + off);
    };
    Vec<CStruct*> seen;
    walkParts(g.cls, nullptr, 0, seen, claims);
    if (shared)
      continue;
    vtTable(p, g, v.base, at, true);
    second(second, v.base, at);
  }
}

static Var* vtGlobal(CParser& p, CStruct* d, Sym name, Vec<Expr*>& elems, bool pub) {
  Type* ty = types.array(types.ptr(types.tu8), elems.n);
  if (CParser::cxxVtableElsewhere(d))
    return p.cxxExtGlobal(S(name), ty, d->loc);
  Var* v = p.cxxExtGlobals.find(name);
  if (!v)
    v = p.global(name, ty, d->loc);
  v->mut = false;
  v->keep = d->keyFn;
  v->pub = v->weak = pub;
  Expr* lit = p.mk(EK::ArrayLit, ty, d->loc);
  lit->args = p.A.slice(elems);
  p.addGlobal(v, lit);
  return v;
}

// the first function neither pure nor inline, none in templates
CxxFunc* CParser::cxxKeyFn(const CStruct* d) {
  for (const CxxScope* s = d->scope; s; s = s->parent)
    if (s->isAnon || (s->cls && s->cls->localId))
      return nullptr;
  if (cxxOfTmpl(d->scope))
    return nullptr;
  CxxFunc* key = nullptr;
  forVirtuals(d, [&](CxxFunc* f) {
    if (!key && !f->isPure && !f->fn->weak && !f->bodyTok && !f->isImplicit && !f->isDefaulted && !f->isDeleted)
      key = f;
  });
  return key;
}

// the thunks of cf, which this file defines, for its class's virtual tables
void CParser::cxxEmitThunks(CxxFunc* cf) {
  VtGroup g{cf->owner, cf->owner, 0, VtGroup::Thunks, cf, {}, {}, {}};
  vtTables(*this, g);
}

// the virtual tables of d and, with virtual bases, the VTT and the tables of its
// class parts while they are constructed
void CParser::cxxEmitVtable(CStruct* d) {
  if (!d->hasVptr)
    return;
  auto name = [&](const char* kind) {
    StrBuf b;
    MangleSubs subs;
    b.put(kind);
    mangleType(b, d->ty, &subs);
    return b.intern();
  };
  bool pub = !d->localId && !isInAnonNs(d->scope);
  VtGroup::Mode mode = cxxVtableElsewhere(d) ? VtGroup::Layout : VtGroup::Tables;
  VtGroup g{d, d, 0, mode, nullptr, {}, {}, {}};
  vtTables(*this, g);
  d->cxxVtable = vtGlobal(*this, d, name("_ZTV"), g.elems, pub);
  d->vtPoints.clear();
  for (const CStruct::VtPoint& p : g.points)
    d->vtPoints.push(p);
  d->vttPtrs.clear();
  d->vttSubs.clear();
  if (!d->vbases.n)
    return;

  Vec<Expr*> tt;
  Type* pu8 = types.ptr(types.tu8);
  auto add = [&](const VtGroup& vg, Var* tab, const CStruct* c, u64 at) {
    i64 idx = tab ? vg.point(c, at) : 0;
    if (idx < 0)
      fatal("internal: no virtual table for a base class part");
    tt.push(tab ? varAddr(tab, (u64)idx * types.ptrBytes, pu8, d->loc) : nullptr);
  };
  auto place = [&](CStruct* virt, u64 off) { return off + (virt ? cxxVbaseOff(d, virt) : 0); };
  // the VTT of the part c, off in d or in virt; top: d's own
  auto table = [&](auto& self, CStruct* c, CStruct* virt, u64 off, const VtGroup& vg, Var* tab) -> void {
    bool top = c == d;
    auto sub = [&](CStruct* b, CStruct* bv, u64 bo) {
      if (top)
        d->vttSubs.push(CStruct::VttEntry{b, bv, bo, tt.n});
      VtGroup bg{b, d, place(bv, bo), mode, nullptr, {}, {}, {}};
      vtTables(*this, bg);
      StrBuf ctc;
      MangleSubs subs;
      ctc.put("_ZTC");
      mangleType(ctc, d->ty, &subs);
      ctc.putU64(bg.off).put('_');
      mangleType(ctc, b->ty, &subs);
      Var* bt = mode == VtGroup::Layout ? nullptr : vtGlobal(*this, d, ctc.intern(), bg.elems, pub);
      self(self, b, bv, bo, bg, bt);
    };
    add(vg, tab, c, vg.off);
    for (const CStruct::BaseSub& b : c->cxxBases)
      if (!b.isVirtual && b.base->vbases.n)
        sub(b.base, virt, off + b.off);
    Vec<CStruct*> seen;
    auto ptrs = [&](auto& walk, CStruct* x, CStruct* xv, u64 xo, bool viaVirt) -> void {
      for (const CStruct::BaseSub& b : x->cxxBases) {
        CStruct* bv = b.isVirtual ? b.base : xv;
        u64 bo = b.isVirtual ? 0 : xo + b.off;
        if (b.isVirtual) {
          bool dup = false;
          for (CStruct* s : seen)
            dup |= s == b.base;
          if (dup)
            continue;
          seen.push(b.base);
        }
        bool pv = viaVirt || b.isVirtual;
        if (b.base->hasVptr && (b.base->vbases.n || pv) && (b.isVirtual || b.base != x->vptrBase || x->primaryVirt)) {
          if (top)
            d->vttPtrs.push(CStruct::VttEntry{b.base, bv, bo, tt.n});
          add(vg, tab, b.base, place(bv, bo));
        }
        walk(walk, b.base, bv, bo, pv);
      }
    };
    ptrs(ptrs, c, virt, off, false);
    if (top)
      for (const CStruct::VBase& v : c->vbases)
        if (v.base->vbases.n)
          sub(v.base, v.base, 0);
  };
  table(table, d, nullptr, 0, g, d->cxxVtable);
  d->cxxVtt = vtGlobal(*this, d, name("_ZTT"), tt, pub);
}

// --- constructors and destructors ---

// the virtual bases in the order of their construction, [class.base.init]/13
Vec<CStruct*> CParser::cxxVbaseOrder(CStruct* d) {
  Vec<CStruct*> out;
  auto visit = [&](auto& self, CStruct* c) -> void {
    for (const CStruct::BaseSub& b : c->cxxBases) {
      bool dup = false;
      for (CStruct* v : out)
        dup |= b.isVirtual && v == b.base;
      if (dup)
        continue;
      self(self, b.base);
      if (b.isVirtual)
        out.push(b.base);
    }
  };
  visit(visit, d);
  return out;
}

Func* CParser::cxxPartFn(CxxFunc* cf) {
  if ((cf->member != MK_CTOR && cf->member != MK_DTOR) || !cf->owner->vbases.n)
    return cf->fn;
  if (cf->partFn)
    return cf->partFn;
  if (cf->isVariadic)
    cError(cf->loc, "a constructor with '...' of the class '%s' with virtual bases is not supported", S(cf->owner->name));
  Func* f = cf->partFn = A.make<Func>();
  f->name = mangleFunc(cf, '2');
  f->loc = cf->loc;
  f->pub = cf->fn->pub;
  f->weak = cf->fn->weak;
  f->inlineHint = cf->fn->inlineHint;
  f->noinline = cf->fn->noinline;
  f->ret = types.tvoid;
  Vec<Type*> ps;
  for (Type* t : cf->fn->ty->params) {
    ps.push(t);
    if (ps.n == 1)
      ps.push(types.ptr(types.ptr(types.ptr(types.tu8))));
  }
  f->ty = types.fn(types.tvoid, ps);
  if (f->pub)
    ext(f->name)->fn = f;
  return f;
}

// the VTT parameter of a base class part's constructor or destructor. A constructor
// called with null constructs a complete object
void CParser::cxxVttParam(CxxFunc* cf, Vec<Param>& ps, Vec<Stmt*>& ss) {
  const Loc& l = cf->loc;
  vttThis = ps.back().var;
  vttVar = newVar(strtab.intern("__vtt"), types.ptr(types.ptr(types.ptr(types.tu8))), l);
  vttVar->param = true;
  Param q;
  q.name = vttVar->name;
  q.loc = l;
  q.var = vttVar;
  ps.push(q);
  wholeVar = nullptr;
  if (cf->member == MK_DTOR || cf->owner->isAbstract)
    return;
  wholeVar = newVar(strtab.intern("__whole"), types.tbool, l);
  ss.push(let(wholeVar, unary(T_BANG, isTrue(nameOf(vttVar, l)), l), l));
  Vec<Stmt*> set;
  set.push(store(nameOf(vttVar, l), varAddr(cf->owner->cxxVtt, 0, vttVar->ty, l)));
  ss.push(ifWhole(set, l));
}

// the VTT for the constructor of a base class of d, from d's
Expr* CParser::cxxSubVtt(CStruct* d, const CStruct* base, bool virt, const Loc& l) {
  for (const CStruct::VttEntry& e : d->vttSubs)
    if (e.base == base && virt == (e.virt != nullptr))
      return advance(nameOf(vttVar, l), num(e.idx, tintptr(), l), false, l);
  return nullptr;
}

// C1 or D1 of a class with virtual bases, calling C2 or D2
void CParser::cxxWholeFn(CxxFunc* cf) {
  CStruct* d = cf->owner;
  const Loc& l = cf->loc;
  Func *part = cxxPartFn(cf), *f = cf->fn;
  f->checked = true;
  if (f->pub) {
    Extern* x = ext(f->name);
    x->fn = f;
    x->defined = true;
  }
  addFunc(f);
  cxxUseFn(part, l);
  Func* savedFn = fn;
  fn = f;
  Vec<Param> ps;
  Vec<Expr*> args;
  for (u32 i = 0; i < part->params.n; i++) {
    if (i == 1) {
      args.push(cf->member == MK_DTOR ? varAddr(d->cxxVtt, 0, part->params[1].var->ty, l) : mk(EK::Null, part->params[1].var->ty, l));
      continue;
    }
    Param q = part->params[i];
    q.var = newVar(q.name, part->params[i].var->ty, l);
    q.var->param = true;
    ps.push(q);
    args.push(nameOf(q.var, l));
  }
  f->params = A.slice(ps);
  Vec<Type*> ts;
  for (const Param& q : ps)
    ts.push(q.var->ty);
  f->ty = types.fn(types.tvoid, ts);
  Vec<Stmt*> ss;
  ss.push(effect(cxxCallDirectFn(part, args, l)));
  if (cf->member == MK_DTOR) {
    Vec<CStruct*> vs = cxxVbaseOrder(d);
    for (u32 i = vs.n; i-- > 0;)
      if (vs[i]->dtorFn) {
        Expr* vtt = nullptr;
        for (const CStruct::VttEntry& e : d->vttSubs)
          if (e.base == vs[i] && e.virt)
            vtt = varAddr(d->cxxVtt, (u64)e.idx * types.ptrBytes, part->params[1].var->ty, l);
        ss.push(cxxDestruct(vs[i], cxxPtrAdjust(nameOf(ps[0].var, l), types.ptr(vs[i]->ty), (i64)cxxVbaseOff(d, vs[i]), l), l, false, vtt));
      }
  }
  f->body = mkS(SK::Block, l);
  f->body->body = A.slice(ss);
  fn = savedFn;
}

// the virtual pointers of the class part of d that a constructor or destructor works on
void CParser::cxxInitVptrs(CStruct* d, Var* tv, Vec<Stmt*>& ss, const Loc& l) {
  if (!d->cxxVtable)
    return;
  Type *pu8 = types.ptr(types.tu8), *pvt = types.ptr(pu8);
  auto set = [&](Expr* at, Expr* tab) { ss.push(store(deref(retype(at, types.ptr(pvt)), l), retype(tab, pvt))); };
  auto part = [&](CStruct* virt, u64 off) {
    return virt ? cxxVbasePtr(nameOf(tv, l), virt, off, l) : cxxPtrAdjust(nameOf(tv, l), pu8, (i64)off, l);
  };
  if (d->vbases.n)
    set(nameOf(tv, l), deref(nameOf(vttVar, l), l));
  for (const CStruct::VttEntry& e : d->vttPtrs)
    set(part(e.virt, e.off), index(nameOf(vttVar, l), num(e.idx, tintptr(), l), l));
  auto main = [&](auto& self, CStruct* c, u64 off, bool shares) -> void {
    if (!c->vbases.n && !shares)
      for (const CStruct::VtPoint& p : d->vtPoints)
        if (p.base == c && p.off == off)
          set(part(nullptr, off), varAddr(d->cxxVtable, (u64)p.idx * types.ptrBytes, pvt, l));
    for (const CStruct::BaseSub& b : c->cxxBases)
      if (!b.isVirtual && b.base->hasVptr)
        self(self, b.base, off + b.off, b.base == c->vptrBase && !c->primaryVirt);
  };
  main(main, d, 0, false);
}

static bool hasMember(const CStruct* d, Sym name) {
  for (const Member_& m : d->members) {
    Type* t = m.ty->plain();
    if (!m.isBase && (m.name == name || (!m.name && t->kind == Type::Struct && hasMember((CStruct*)t->sd, name))))
      return true;
  }
  return false;
}

// what a mem-initializer names: a member, or by its type a direct or virtual
// base class or d itself, [class.base.init]/2
void CParser::cxxMemInitName(CStruct* d, CxxMemInit& mi) {
  if (k() == T_IDENT && !key() && k(1) != T_LT && k(1) != C_DCOLON && hasMember(d, peek().s)) {
    mi.name = ident("member or base class name");
    return;
  }
  auto find = [&](auto match) {
    if (match(d))
      mi.cls = d;
    for (const CStruct::VBase& v : d->vbases)
      if (match(v.base))
        mi.cls = v.base;
    for (const CStruct::BaseSub& b : d->cxxBases)
      if (match(b.base))
        mi.cls = b.base;
    return mi.cls != nullptr;
  };
  u32 after = 0;
  Ent* e = cxxLookupTypeAt(0, &after);
  Type* t = e && e->ty ? e->ty->plain() : nullptr;
  if (t && t->kind == Type::Struct && find([&](CStruct* c) { return c == t->sd; })) {
    at += after;
    return;
  }
  accept(C_DCOLON);
  do {
    mi.name = ident("member or base class name");
    if (k() == T_LT)
      at = skipAngleBrackets(at);
  } while (accept(C_DCOLON));
  if (!find([&](CStruct* c) { return c->name == mi.name || (c->tmpl && c->tmpl->name == mi.name); }))
    cError(mi.loc, "'%s' is no member and no direct or virtual base class of '%s'", S(mi.name), S(d->name));
}

// value-initialization [dcl.init.general]/9: without a provided default
// constructor the object is zeroed before the default one runs
bool CParser::cxxZeroed(const CStruct* d) {
  for (const CxxFunc* c : d->ctors)
    if (c->owner == d && !c->isImplicit && !c->isDefaulted && (!c->params.n || c->params[0].defStart))
      return false;
  return !d->isEmptyClass;
}
void CParser::cxxValueInit(CStruct* d, Expr* ptr, const Loc& l, Vec<Stmt*>& to) {
  if (cxxZeroed(d))
    to.push(store(partOf(deref(ptr, l)), zero(cxxPartTy(d), l)));
}

// what __dynamic_cast may assume (ABI 2.9.7): the offset of from as the one public
// non-virtual base of to, -1 nothing, -2 no public base, -3 several, none virtual
i64 CParser::cxxCastHint(const CStruct* from, const CStruct* to) {
  u32 n = 0;
  bool virt = false;
  u64 at = 0;
  auto walk = [&](auto& self, const CStruct* c, u64 off, bool v) -> void {
    if (c == from) {
      n++;
      virt |= v;
      at = off;
      return;
    }
    for (const CStruct::BaseSub& b : c->cxxBases)
      if (!b.access)
        self(self, b.base, off + b.off, v || b.isVirtual);
  };
  walk(walk, to, 0, false);
  return !n ? -2 : virt ? -1
               : n > 1  ? -3
                        : (i64)at;
}

// --- members ---

static bool firstVisit(Vec<const CStruct*>& seen, const CStruct* b) {
  for (const CStruct* x : seen)
    if (x == b)
      return false;
  seen.push(b);
  return true;
}

// the data member s of d, [class.member.lookup]: a derived class's hides those
// of its base classes, on any path to a virtual one
CParser::FieldAt CParser::cxxFieldAt(CStruct* d, Sym s) const {
  Vec<FieldAt> hits, fns;
  Vec<const CStruct*> seen;  // virtual bases
  auto own = [&](auto& self, const CStruct* c, u64& off, const CStruct*& in) -> const Member_* {
    for (const Member_& m : c->members) {
      Type* t = m.ty->plain();
      const Member_* x = m.name == s ? &m : nullptr;
      u64 sub = 0;
      if (!x && !m.name && !m.isBase && t->kind == Type::Struct)
        x = self(self, (CStruct*)t->sd, sub, in);
      if (x) {
        if (x == &m)
          in = c;
        off = (m.isBit ? 0 : m.off) + sub;
        return x;
      }
    }
    return nullptr;
  };
  auto walk = [&](auto& self, CStruct* c, CStruct* virt, u64 off) -> void {
    FieldAt f;
    f.m = own(own, c, f.off, f.in);
    if (f.m) {
      f.cls = c;
      f.at = BasePart{virt, off};
      for (const FieldAt& h : hits)
        if (h.cls == c && h.at.virt == virt && h.at.off == off)
          return;
      hits.push(f);
      return;
    }
    if (Ent* e = c->scope ? c->scope->findEnt(s) : nullptr; e && e->k == Ent::Overload) {
      f.cls = c;
      f.at = BasePart{virt, off};
      fns.push(f);
      return;
    }
    for (const CStruct::BaseSub& b : c->cxxBases)
      if ((!b.dep || c != unqualIn) && (!b.isVirtual || firstVisit(seen, b.base)))
        self(self, b.base, b.isVirtual ? b.base : virt, b.isVirtual ? 0 : off + b.off);
  };
  walk(walk, d, nullptr, 0);
  FieldAt r;
  auto hidden = [&](const FieldAt& h) {
    for (const Vec<FieldAt>* by : {&hits, &fns})
      for (const FieldAt& o : *by)
        for (const CStruct::VBase& v : o.cls->vbases)
          if (v.base == h.at.virt)
            return true;
    return false;
  };
  for (const FieldAt& h : hits) {
    if (hidden(h))
      continue;
    if (r.m)
      r.many = true;
    else
      r = h;
  }
  // [class.member.lookup]/6: also functions of an unrelated base class
  for (u32 i = 0; r.m && i < fns.n; i++)
    r.many |= !hidden(fns[i]);
  return r;
}

void CParser::cxxCollectMethods(CStruct* d, Sym s, Vec<CxxFunc*>& out, Vec<CxxFuncTmpl*>* outTmpls) {
  struct Hit {
    CStruct *cls, *virt;
    Ent* e;
  };
  Vec<Hit> hits;
  // a data member hides the functions of the base classes
  if (const FieldAt f = cxxFieldAt(d, s); f.many)
    cError(d->loc, "the member '%s' of '%s' is ambiguous", S(s), S(d->name));
  else if (f.m)
    return;
  Vec<const CStruct*> seen;  // virtual bases
  auto walk = [&](auto& self, CStruct* c, CStruct* virt) -> void {
    if (c->deferredBodyTok && !c->instantiating)
      needComplete(c->ty, c->loc);
    else if (c->tmpl && c->state != 2 && !c->instantiating)
      instantiateClassTmpl(c->tmpl, c->tmplArgs, c->loc, false);
    Ent* e = c->scope ? c->scope->findEnt(s) : nullptr;
    if (e && e->k == Ent::Overload && ((e->overloads && e->overloads->n) || (e->ftmpls && e->ftmpls->n))) {
      for (const Hit& h : hits)
        if (h.cls == c)
          return;
      hits.push(Hit{c, virt, e});
      return;  // derived name hides base overloads
    }
    for (u32 i = 0; i < c->cxxBases.n; i++)
      if ((!c->cxxBases[i].dep || c != unqualIn) && (!c->cxxBases[i].isVirtual || firstVisit(seen, c->cxxBases[i].base)))
        self(self, c->cxxBases[i].base, c->cxxBases[i].isVirtual ? c->cxxBases[i].base : virt);
  };
  walk(walk, d, nullptr);
  const CStruct* from = nullptr;
  for (const Hit& h : hits) {
    bool hidden = false;
    for (const Hit& o : hits)
      for (const CStruct::VBase& v : o.cls->vbases)
        hidden |= v.base == h.virt;
    if (hidden)
      continue;
    // [class.member.lookup]/6: declared by unrelated base classes
    if (from)
      cError(d->loc, "the member '%s' of '%s' is ambiguous", S(s), S(d->name));
    from = h.cls;
    if (h.e->overloads)
      for (CxxFunc* cf : *h.e->overloads)
        out.push(cf);
    if (outTmpls && h.e->ftmpls)
      for (CxxFuncTmpl* ft : *h.e->ftmpls)
        outTmpls->push(ft);
  }
}

// --- pointers to members (ABI 2.3) ---

// an integer for data, -1 the null one; for a function its address (or a
// virtual one's place in the virtual table, marked) and the adjustment of this
Type* CParser::memberPtrType(CStruct* cls, Type* elem) {
  for (const MemberPtrInfo& m : memberPtrs)
    if (m.cls == cls && m.elem == elem)
      return m.ty;
  Type* mt = types.A.make<Type>();
  if (isFnType(elem)) {
    CStruct* d = A.make<CStruct>();
    d->name = strtab.internf("__member_fn_%u", memberPtrs.n);
    d->isMemberFn = true;
    d->ty = mt;
    mt->kind = Type::Struct;
    mt->sd = d;
    Vec<Field> fs;
    Type* part[] = {types.ptr(types.tu8), tintptr()};
    for (u32 i = 0; i < countof(part); i++) {
      Member_ m;
      m.name = strtab.internf("__part%u", i);
      m.ty = part[i];
      d->members.push(m);
    }
    layoutStruct(d, false, 0);
    d->state = 2;
  } else {
    mt->kind = Type::Int;
    mt->bits = types.ptrBytes * 8;
    if (elem->rep)
      mt->base = mt->rep = memberPtrType(cls, elem->rep);
  }
  memberPtrs.push(MemberPtrInfo{mt, cls, elem});
  return mt;
}

bool CParser::hasMemberPtr(Type* t) const {
  t = t->plain();
  while (t->kind == Type::Array)
    t = t->elem->plain();
  if (t->kind != Type::Struct)
    return t->kind == Type::Int && findMemberPtr(t);
  for (const Field& f : t->sd->fields)
    if (hasMemberPtr(f.ty))
      return true;
  return false;
}

Expr* CParser::pmfPart(Expr* pm, u32 i, const Loc& l) {
  const Field& f = pm->ty->plain()->sd->fields[i];
  if (pm->k == EK::StructLit)
    return pm->args[i] ? pm->args[i] : zero(f.ty, l);
  return field(pm, f.ty, f.off, l);
}

static Expr* memberFn(CParser& p, Type* t, Expr* fn, Expr* adj, const Loc& l) {
  Expr* e = p.mk(EK::StructLit, t, l);
  Vec<Expr*> xs;
  xs.push(fn);
  xs.push(adj);
  e->args = p.A.slice(xs);
  return e;
}

Expr* CParser::cxxMemberFnPtr(const CxxFunc* cf, const Loc& l) {
  Type *t = memberPtrType(cf->owner, fnTypeOf(fnTy(cf))), *pu8 = types.ptr(types.tu8);
  bool adj = pmfMarksAdj();
  Expr* p = cf->isVirtual ? num((u64)cf->vslot * types.ptrBytes + !adj, pu8, l) : fnAddr(cf->fn, pu8, l);
  Expr* e = memberFn(*this, t, p, num(cf->isVirtual && adj, tintptr(), l), l);
  e->fn = cf->fn;
  namedFns.set(cf->fn->name, cf);
  return e;
}

// conversions from and to pointers to members, null if e is none and t neither
Expr* CParser::cxxMemberPtrCast(Expr* e, Type* t, bool isCast) {
  if (!memberPtrs.n || t->kind == Type::Void || t->kind == Type::Bool)
    return nullptr;
  const Loc& l = e->loc;
  const MemberPtrInfo *to = findMemberPtr(t), *from = findMemberPtr(e->ty);
  if (!to)
    return nullptr;
  if (!from)
    return isNullConst(e) ? zero(t, l) : nullptr;
  bool fn = isFnType(to->elem);
  BasePart p;
  i64 delta = 0;
  if (fn != isFnType(from->elem))
    cError(l, "conversion between pointers to a data member and a member function");
  if (u32 n = findBase(to->cls, from->cls, p)) {
    if (n > 1 || p.virt)
      cError(l, "conversion of a pointer to a member of the %s base class '%s'", p.virt ? "virtual" : "ambiguous", S(from->cls->name));
    delta = (i64)p.off;
  } else if (isCast && (n = findBase(from->cls, to->cls, p))) {
    if (n > 1 || p.virt)
      cError(l, "conversion to a pointer to a member of the %s base class '%s'", p.virt ? "virtual" : "ambiguous", S(to->cls->name));
    delta = -(i64)p.off;
  } else if (!isCast)
    cError(l, "a pointer to a member of '%s' from one of '%s' needs a cast", S(to->cls->name), S(from->cls->name));
  if (!fn && e->k == EK::Int)
    return num(e->ival + (e->ival == ~0ull ? 0 : (u64)delta), t, l);
  Vec<Stmt*> ss;
  if (e->k != EK::StructLit)
    e = once(e, ss);
  Expr* r;
  if (fn) {
    Expr* adj = pmfPart(e, 1, l);
    r = memberFn(*this, t, pmfPart(e, 0, l), delta ? binary(T_PLUS, adj, num((u64)delta << pmfMarksAdj(), tintptr(), l), l) : adj, l);
    r->fn = e->k == EK::StructLit ? e->fn : nullptr;
  } else {
    r = retype(e, t);
    if (delta)
      r = select(isTrue(e), retype(binary(T_PLUS, cast(e, tintptr()), num((u64)delta, tintptr(), l), l), t), r, l);
  }
  return ss.n ? seq(ss, r) : r;
}

Expr* CParser::cxxMemberPtrEq(Expr* a, Expr* b, const Loc& l) {
  const MemberPtrInfo *x = findMemberPtr(a->ty), *y = findMemberPtr(b->ty);
  if (!x || (y && isBaseOf(x->cls, y->cls)))
    a = convert(a, b->ty, "comparison");
  else
    b = convert(b, a->ty, "comparison");
  auto same = [&](Expr* p, Expr* q) { return mkBin(T_EQ, p, q, types.tbool, l); };
  if (a->ty->plain()->kind == Type::Int)
    return a->k == EK::Int && b->k == EK::Int ? num(a->ival == b->ival, types.tbool, l) : same(a, b);
  Vec<Stmt*> ss;
  if (a->k != EK::StructLit)
    a = once(a, ss);
  if (b->k != EK::StructLit)
    b = once(b, ss);
  // the adjustments of null pointers do not count
  Expr *fn = pmfPart(a, 0, l), *adj = same(pmfPart(a, 1, l), pmfPart(b, 1, l));
  Expr* null = same(fn, mk(EK::Null, fn->ty, l));
  if (pmfMarksAdj()) {
    Expr* any = mkBin(T_PIPE, pmfPart(a, 1, l), pmfPart(b, 1, l), tintptr(), l);
    Expr* marks = mkBin(T_AMP, any, num(1, tintptr(), l), tintptr(), l);
    null = mkBin(T_ANDAND, null, same(marks, num(0, tintptr(), l)), types.tbool, l);
  }
  Expr* r = mkBin(T_ANDAND, same(pmfPart(a, 0, l), pmfPart(b, 0, l)), mkBin(T_OROR, null, adj, types.tbool, l), types.tbool, l);
  return ss.n ? seq(ss, r) : r;
}

// obj->*pm: the member, or a function whose object call() finds in pmfBound
Expr* CParser::cxxMemberPtrCall(Expr* obj, Expr* pm, const Loc& l) {
  MemberPtrInfo mi = *findMemberPtr(pm->ty);
  Type* pu8 = types.ptr(types.tu8);
  const bool cnst = toConst(obj->ty);
  if (mi.cls)
    obj = convert(obj, types.ptr(full(mi.cls->ty, cnst)), "object of a pointer to member");
  if (pm->ty->plain()->kind == Type::Int)
    return deref(retype(advance(retype(obj, pu8), cast(pm, tintptr()), false, l), types.ptr(full(mi.elem, cnst))), l);
  PmfCall c;
  auto keep = [&](const char* name, Expr* e) {
    Var* v = newVar(strtab.internf("__%s_%u", name, statics++), e->ty->unqual(), l);
    v->mem = v->ty->kind == Type::Struct;
    c.pre.push(let(v, e, l));
    return v;
  };
  Var* self = keep("obj", retype(obj, pu8));
  if (pm->k != EK::StructLit)
    pm = nameOf(keep("pm", pm), l);
  bool marksAdj = pmfMarksAdj();
  Expr* adj = pmfPart(pm, 1, l);
  if (marksAdj)
    adj = shift(T_SHR, adj, 1);
  Var* at = keep("self", advance(nameOf(self, l), adj, false, l));
  Expr *fn = pmfPart(pm, 0, l), *entry = cast(pmfPart(pm, 0, l), tintptr());
  Expr* mark = mkBin(T_AMP, marksAdj ? pmfPart(pm, 1, l) : cast(fn, tintptr()), num(1, tintptr(), l), tintptr(), l);
  if (!marksAdj)
    entry = binary(T_MINUS, entry, num(1, tintptr(), l), l);
  Expr* tab = deref(retype(nameOf(at, l), types.ptr(pu8)), l);
  Expr* virt = deref(retype(advance(tab, entry, false, l), types.ptr(pu8)), l);
  Var* f = keep("fn", select(isTrue(mark), virt, fn, l));
  Type *ft = mi.elem->elem, *ps = types.ptr(mi.cls ? mi.cls->ty : types.tvoid);
  Vec<Type*> ts;
  ts.push(ps);
  for (Type* t : ft->params)
    ts.push(t);
  c.fn = retype(nameOf(f, l), types.fn(ft->elem, ts));
  c.self = retype(nameOf(at, l), ps);
  Expr* r = c.fn;
  pmfBound.push(std::move(c));
  return r;
}

// --- type information (ABI 2.9.4) ---

bool CParser::cxxInternal(Type* t) const {
  if (const MemberPtrInfo* mi = findMemberPtr(t))
    return cxxInternal(mi->elem) || cxxInternal(mi->cls->ty);
  if (CxxScope* es = enumScopeOf(t))
    return isInAnonNs(es);
  if (t->kind == Type::Fn)
    for (Type* p : t->params)
      if (cxxInternal(p))
        return true;
  if (t->kind == Type::Ptr || t->kind == Type::Array || t->kind == Type::Fn)
    return t->elem && cxxInternal(t->elem);
  return t->kind == Type::Struct && isInAnonNs(((CStruct*)t->sd)->scope);
}
bool CParser::cxxInternal(const CxxTmplArg& a) const {
  if (a.packElems)
    for (const CxxTmplArg& x : *a.packElems)
      if (cxxInternal(x))
        return true;
  return a.isType && a.ty && cxxInternal(a.ty);
}

// the class t is or points to, by any number of steps, if types of other files
// cannot be the same (local) or its definition is not known (incomplete)
static void typeInfoScope(CParser& p, Type* t, bool& local, bool& incomplete) {
  while (t->plain()->kind == Type::Ptr || t->plain()->kind == Type::Array)
    t = t->elem;
  if (CxxScope* es = CParser::enumScopeOf(t))
    local |= CParser::isInAnonNs(es);
  if (const CParser::MemberPtrInfo* mi = p.findMemberPtr(t)) {
    typeInfoScope(p, mi->elem, local, incomplete);
    t = mi->cls->ty;
  }
  if (t->kind != Type::Struct)
    return;
  CStruct* d = (CStruct*)t->sd;
  local |= CParser::isInAnonNs(d->scope);
  incomplete |= !p.complete(t) && !d->hasVptr;
}

// [flags of __vmi_class_type_info]: 1 a class more than once, 2 a virtual one by several paths
static u32 vmiFlags(const CStruct* d) {
  Vec<const CStruct*> all, virt;
  u32 flags = 0;
  auto has = [](const Vec<const CStruct*>& v, const CStruct* c) {
    for (const CStruct* x : v)
      if (x == c)
        return true;
    return false;
  };
  auto walk = [&](auto& self, const CStruct* c) -> void {
    for (const CStruct::BaseSub& b : c->cxxBases) {
      if (b.isVirtual && has(virt, b.base)) {
        flags |= 2;
        continue;
      }
      if (has(all, b.base))
        flags |= 1;
      all.push(b.base);
      if (b.isVirtual)
        virt.push(b.base);
      self(self, b.base);
    }
  };
  walk(walk, d);
  return flags;
}

Var* CParser::cxxTypeInfoGlobal(Type* t, const Loc& l) {
  t = types.unconst(t)->unqual();
  StrBuf mb;
  MangleSubs subs;
  mangleType(mb, t, &subs);
  Sym ztiSym = strtab.internf("_ZTI%s", mb.c_str());
  const MemberPtrInfo* mi = findMemberPtr(t);
  CStruct* d = t->kind == Type::Struct && !mi ? (CStruct*)t->sd : nullptr;
  bool elsewhere = d && cxxVtableElsewhere(d);
  if (Var* v = cxxTypeInfos.find(ztiSym); v && (!d || !d->typeInfoExt || elsewhere))
    return v;
  Type* pu8 = types.ptr(types.tu8);
  // the C++ library has those of the fundamental types and pointers to them
  auto fundamental = [&](Type* x) { return (x->isNum() && !x->ed && !findMemberPtr(x)) || isNullptr(x) || x->kind == Type::Bool || (x->kind == Type::Void && !x->elem); };
  if (fundamental(t) || (t->kind == Type::Ptr && fundamental(t->elem)) || elsewhere) {
    if (d)
      d->typeInfoExt = true;
    // (its bases, which decide the size, need not be known here)
    Var* v = cxxExtGlobal(S(ztiSym), types.array(pu8, d ? 0 : 2), l);
    cxxTypeInfos.set(ztiSym, v);
    return v;
  }
  bool local = false, incomplete = false;
  typeInfoScope(*this, t, local, incomplete);
  auto table = [&](Sym name, Type* elem, Vec<Expr*>& elems) {
    Type* ty = types.array(elem, elems.n);
    Var* v = cxxExtGlobals.find(name);
    if (!v)
      v = global(name, ty, l);
    v->ty = ty;
    v->mut = false;
    v->keep = d && d->keyFn;
    v->pub = v->weak = !local && !incomplete;
    Expr* lit = mk(EK::ArrayLit, ty, l);
    lit->args = A.slice(elems);
    addGlobal(v, lit);
    return v;
  };
  // ('*': compared by its address alone)
  Vec<Expr*> chs, elems;
  if (local)
    chs.push(num('*', types.tu8, l));
  for (char c : mb.sv())
    chs.push(num((u8)c, types.tu8, l));
  chs.push(num(0, types.tu8, l));
  Var* zts = table(strtab.internf("_ZTS%s", mb.c_str()), types.tu8, chs);
  auto head = [&](const char* vtvName) {
    Var* vtv = cxxExtGlobal(vtvName, types.array(pu8, 4), l);
    vtv->weak = true;  // only the C++ runtime uses it
    elems.push(varAddr(vtv, 2 * types.ptrBytes, pu8, l));
    elems.push(varAddr(zts, 0, pu8, l));
  };
  auto info = [&](Type* x) { elems.push(varAddr(cxxTypeInfoGlobal(x, l), 0, pu8, l)); };
  // two unsigned ints, or one that a pointer follows
  auto uints = [&](u64 a, u64 b, bool two) {
    if (types.ptrBytes == 8) {
      elems.push(num(T.bigEndian ? a << 32 | b : b << 32 | a, pu8, l));
      return;
    }
    elems.push(num(a, pu8, l));
    if (two)
      elems.push(num(b, pu8, l));
  };
  auto pointee = [&](Type* x) {
    bool part = false, all = false;
    typeInfoScope(*this, x, part, all);
    const bool noexc = isFnType(x) && x->elem->id.quals & FQ_NOEXCEPT;
    uints((x->isConst() ? 1 : 0) | (x->vol || x->id.vol ? 2 : 0) | (all ? 8 : 0) | (noexc ? 64 : 0), 0, false);
    info(noexc ? fnTypeOf(fnQuals(x->elem, x->elem->id.quals & ~FQ_NOEXCEPT)) : x);
  };
  if (mi) {
    head("_ZTVN10__cxxabiv129__pointer_to_member_type_infoE");
    pointee(mi->elem);
    info(mi->cls->ty);
  } else if (t->kind == Type::Ptr) {
    head("_ZTVN10__cxxabiv119__pointer_type_infoE");
    pointee(t->elem);
  } else if (t->kind == Type::Fn) {
    head("_ZTVN10__cxxabiv119__pointer_type_infoE");
    pointee(fnTypeOf(t));
  } else if (t->kind == Type::Void) {
    head("_ZTVN10__cxxabiv120__function_type_infoE");
  } else if (t->kind == Type::Array) {
    head("_ZTVN10__cxxabiv117__array_type_infoE");
  } else if (!d) {
    head("_ZTVN10__cxxabiv116__enum_type_infoE");
  } else if (!d->cxxBases.n) {
    head("_ZTVN10__cxxabiv117__class_type_infoE");
  } else if (d->cxxBases.n == 1 && !d->cxxBases[0].isVirtual && !d->cxxBases[0].access && !d->cxxBases[0].off) {
    head("_ZTVN10__cxxabiv120__si_class_type_infoE");
    info(d->cxxBases[0].base->ty);
  } else {
    head("_ZTVN10__cxxabiv121__vmi_class_type_infoE");
    uints(vmiFlags(d), d->cxxBases.n, true);
    for (const CStruct::BaseSub& b : d->cxxBases) {
      info(b.base->ty);
      // of a virtual base where the virtual table has its offset
      i64 off = b.isVirtual ? negEntry(d, false, b.base, nullptr) : (i64)b.off;
      elems.push(num((u64)off << 8 | (b.access ? 0 : 2) | b.isVirtual, pu8, l));
    }
  }
  Var* zti = table(ztiSym, pu8, elems);
  if (d)
    d->typeInfoExt = false;
  cxxTypeInfos.set(ztiSym, zti);
  return zti;
}

}  // namespace rivr_c
