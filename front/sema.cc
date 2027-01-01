// rivr - name resolution, type layout, constant evaluation and sema driver
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "sema.h"
#include "codegen/target.h"
#include <charconv>
#include <cmath>

Types types;

RIVR_NOINLINE u64 Type::size() const {
  switch (kind) {
  case Void: return 0;
  case Bool: return 1;
  case Int:
  case Float: return bits / 8;
  case Ptr:
  case Fn: return types.ptrBytes;
  case Array: return elem->size() * len;
  case Struct: return sd->size;
  case Error: return 0;
  }
  return 0;
}

u32 Type::align() const {
  if (al)
    return al;
  switch (kind) {
  case Array: return elem->align();
  case Struct: return sd->align;
  case Void:
  case Error: return 1;
  default: return types.maxAlign && size() > types.maxAlign ? types.maxAlign : (u32)size();
  }
}

RIVR_NOINLINE void Types::init(u32 pb, u32 ma) {
  multis.clear();
  fnTab.clear();
  arrTab.clear();
  fnCount = arrCount = 0;
  A.reset();
  ptrBytes = pb;
  maxAlign = ma;
  auto mkInt = [&](u8 bits, bool sign) { Type* t = A.make<Type>(); t->kind = Type::Int; t->bits = bits; t->sign = sign; return t; };
  terr = A.make<Type>();
  terr->kind = Type::Error;
  tvoid = A.make<Type>();
  tbool = A.make<Type>();
  tbool->kind = Type::Bool;
  ti8 = mkInt(8, true);
  ti16 = mkInt(16, true);
  ti32 = mkInt(32, true);
  ti64 = mkInt(64, true);
  tu8 = mkInt(8, false);
  tu16 = mkInt(16, false);
  tu32 = mkInt(32, false);
  tu64 = mkInt(64, false);
  tisize = mkInt((u8)(pb * 8), true);
  tusize = mkInt((u8)(pb * 8), false);
  tisize->word = tusize->word = true;
  auto mkFloat = [&](u8 bits) { Type* t = A.make<Type>(); t->kind = Type::Float; t->bits = bits; t->sign = true; return t; };
  tf16 = mkFloat(16);
  tf32 = mkFloat(32);
  tf64 = mkFloat(64);
  tcount = mkInt(32, false);
  tquadarg = mkFloat(128);
}

Type* Types::ptr(Type* e) {
  if (e->isErr())
    return e;
  if (!e->ptrTo) {
    Type* t = A.make<Type>();
    t->kind = Type::Ptr;
    t->elem = e;
    if (e->rep)
      t->base = t->rep = ptr(e->rep);
    e->ptrTo = t;
  }
  return e->ptrTo;
}

Type* Types::like(Type* t) {
  Type* q = A.make<Type>();
  q->kind = t->kind;
  q->bits = t->bits;
  q->sign = t->sign;
  q->word = t->word;
  q->variadic = t->variadic;
  q->cConv = t->cConv;
  q->named = t->named;
  q->elem = t->elem;
  q->len = t->len;
  q->sd = t->sd;
  q->ed = t->ed;
  for (Type* p : t->params)
    q->params.push(p);
  q->vol = t->vol;
  q->atom = t->atom;
  q->any = t->any;
  q->al = t->al;
  q->id = t->id;
  q->base = t->plain();
  return q;
}

RIVR_NOINLINE Type* Types::qual(Type* t, bool vol, bool atom, bool any, u32 al) {
  const bool cnst = t->id.cnst;
  t = t->unqual();
  if (al == t->align())
    al = 0;
  any |= t->any;
  Type* q = t;
  if ((vol || any != t->any || al) && !t->isErr() && t->kind != Type::Void) {
    for (q = t->quals; q; q = q->nextQual)
      if (q->vol == vol && q->atom == atom && q->any == any && q->al == al)
        break;
    if (!q) {
      q = like(t);
      q->vol = vol;
      q->atom = atom;
      q->any = any;
      q->al = al;
      q->unq = t;
      if (t->rep)
        q->rep = qual(t->rep, vol, atom, any, al);
      q->nextQual = t->quals;
      t->quals = q;
    }
  }
  return cnst ? constOf(q) : q;
}

Type* Types::kin(Type* t, const Type::Ident& id, EnumDecl* ed) {
  for (Type* k = t->kins; k; k = k->nextKin)
    if (k->id == id && k->ed == ed)
      return k;
  Type* q = like(t);
  q->id = id;
  q->ed = ed;
  q->rep = t->code();
  q->nextKin = t->kins;
  return t->kins = q;
}

// a const array is an array of const elements, functions and references are not const
Type* Types::constOf(Type* t) {
  if (t->kind == Type::Array)
    return array(constOf(t->elem), t->len);
  if (t->id.cnst || t->id.ref || t->isErr() || (t->kind == Type::Void && t->elem))
    return t;
  Type::Ident id = t->id;
  id.cnst = true;
  Type* q = kin(t, id, t->ed);
  q->unq = t->unqual();
  return q;
}

Type* Types::unconst(Type* t) {
  if (!t->isConst())
    return t;
  if (t->kind == Type::Array)
    return array(unconst(t->elem), t->len);
  Type* u = t->unqual();
  if (t->id.vol) {
    Type::Ident id = u->id;
    id.vol = true;
    Type* q = kin(u, id, u->ed);
    q->unq = u;
    return q;
  }
  return qual(u, t->vol, t->atom, t->any, t->al);
}

Type* Types::ref(Type* t, bool rval) {
  Type::Ident id;
  id.ref = rval ? 2 : 1;
  return kin(ptr(t), id);
}

// a volatile array is an array of volatile elements
RIVR_NOINLINE Type* Types::volat(Type* t, bool atom) {
  if (t->vol && (t->atom || !atom))
    return t;
  if (t->kind == Type::Array)
    return aligned(array(volat(t->elem, atom), t->len), t->align());
  return qual(t, true, atom || t->atom, t->any, t->al);
}

Type* Types::aliasing(Type* t) {
  if (t->kind == Type::Array)
    return aligned(array(aliasing(t->elem), t->len), t->align());
  return qual(t, t->vol, t->atom, true, t->al);
}

// an array's elements are aligned no better than the array
Type* Types::aligned(Type* t, u32 al) {
  if (al == t->align())
    return t;
  if (t->kind == Type::Array && al < t->elem->align())
    return array(aligned(t->elem, al), t->len);
  return qual(t, t->vol, t->atom, t->any, al);
}

Type* Types::bare(Type* t) {
  if (t->id.ref)
    return ref(bare(t->elem), t->id.ref == 2);
  if (t->isConst())
    return constOf(bare(unconst(t)));
  if (t->kind == Type::Array)
    return array(bare(t->elem), t->len);
  if (t->kind == Type::Ptr && t->elem && t->id == Type::Ident())
    if (Type* e = bare(t->elem); e != t->elem)
      return qual(ptr(e), t->vol, t->atom, false, 0);
  if (t->kind == Type::Fn) {
    Type* r = bare(t->elem);
    bool same = r == t->elem;
    Vec<Type*> ps;
    for (Type* p : t->params) {
      ps.push(bare(p));
      same &= ps.back() == p;
    }
    if (same)
      return t;
    Type* f = fn(r, ps, t->variadic, t->cConv, t->named);
    return t->id.quals ? kin(f, t->id) : f;
  }
  return t->any || t->al ? qual(t, t->vol, t->atom, false, 0) : t;
}

bool Type::anyVol() const {
  if (vol)
    return true;
  if (kind == Array)
    return elem->anyVol();
  if (kind == Struct)
    for (Field& f : sd->fields)
      if (f.ty && f.ty->anyVol())
        return true;
  return false;
}

static u64 fnHash(Type* ret, const Vec<Type*>& ps, bool variadic, bool cConv) {
  u64 h = (uintptr_t)ret ^ ((u64)ps.n << 1) ^ ((u64)variadic << 32) ^ ((u64)cConv << 33);
  h *= 0x9e3779b97f4a7c15ull;
  for (Type* p : ps) {
    h ^= (uintptr_t)p;
    h *= 0x9e3779b97f4a7c15ull;
  }
  h ^= h >> 33;
  h *= 0xff51afd7ed558ccdull;
  h ^= h >> 33;
  return h;
}

static u64 arrHash(Type* e, u64 n) {
  u64 h = ((uintptr_t)e * 0x9e3779b97f4a7c15ull) ^ n;
  h ^= h >> 33;
  h *= 0xff51afd7ed558ccdull;
  h ^= h >> 33;
  return h;
}

template <class H>
static void typeTabInsert(Vec<Type*>& tab, u32& count, Type* t, u64 h, H hashOf) {
  if ((u64)(count + 1) * 10 > (u64)tab.n * 7) {
    u32 cap = tab.n ? tab.n * 2 : 64;
    Vec<Type*> nt;
    nt.resize(cap);
    u32 mask = cap - 1;
    for (Type* x : tab) {
      if (!x)
        continue;
      u32 s = (u32)hashOf(x) & mask;
      while (nt[s])
        s = (s + 1) & mask;
      nt[s] = x;
    }
    tab = std::move(nt);
  }
  u32 mask = tab.n - 1;
  u32 s = (u32)h & mask;
  while (tab[s])
    s = (s + 1) & mask;
  tab[s] = t;
  count++;
}

Type* Types::fn(Type* ret, const Vec<Type*>& ps, bool variadic, bool cConv, u32 named) {
  u64 h = fnHash(ret, ps, variadic, cConv);
  if (fnTab.n) {
    u32 mask = fnTab.n - 1;
    for (u32 s = (u32)h & mask; fnTab[s]; s = (s + 1) & mask) {
      Type* f = fnTab[s];
      if (f->elem == ret && f->variadic == variadic && f->cConv == cConv && f->named == named && f->params.n == ps.n) {
        bool same = true;
        for (u32 k = 0; k < ps.n; k++)
          if (f->params[k] != ps[k]) {
            same = false;
            break;
          }
        if (same)
          return f;
      }
    }
  }
  Type* t = A.make<Type>();
  t->kind = Type::Fn;
  t->elem = ret;
  t->variadic = variadic;
  t->cConv = cConv;
  t->named = named;
  bool reps = ret->rep;
  for (Type* p : ps) {
    t->params.push(p);
    reps |= p->rep != nullptr;
  }
  if (reps) {
    Vec<Type*> rs;
    for (Type* p : ps)
      rs.push(p->code());
    t->base = t->rep = fn(ret->code(), rs, variadic, cConv, named);
  }
  typeTabInsert(fnTab, fnCount, t, h, [](Type* f) { return fnHash(f->elem, f->params, f->variadic, f->cConv); });
  return t;
}

// a struct of the results in C layout (fields 0, 1, ...), named after them
Type* Types::multi(const Vec<Type*>& rs) {
  for (Type* t : multis) {
    bool same = t->params.n == rs.n;
    for (u32 k = 0; same && k < rs.n; k++)
      same = t->params[k] == rs[k];
    if (same)
      return t;
  }
  StructDecl* d = A.make<StructDecl>();
  Vec<Field> fs;
  StrBuf name;
  name.put('(');
  u64 off = 0;
  for (u32 k = 0; k < rs.n; k++) {
    Field f;
    f.name = strtab.internf("%u", k);
    f.ty = rs[k];
    f.off = alignUp(off, rs[k]->align());
    off = f.off + rs[k]->size();
    if (rs[k]->align() > d->align)
      d->align = rs[k]->align();
    fs.push(f);
    if (k)
      name.put(", ");
    name.put(typeName(rs[k]));
  }
  name.put(')');
  d->fields = A.slice(fs);
  d->size = alignUp(off, d->align);
  d->state = 2;
  d->multi = true;
  d->name = name.intern();
  Type* t = A.make<Type>();
  t->kind = Type::Struct;
  t->sd = d;
  d->ty = t;
  for (Type* r : rs)
    t->params.push(r);
  multis.push(t);
  return t;
}

Type* Types::array(Type* e, u64 n) {
  if (e->isErr())
    return e;
  u64 h = arrHash(e, n);
  if (arrTab.n) {
    u32 mask = arrTab.n - 1;
    for (u32 s = (u32)h & mask; arrTab[s]; s = (s + 1) & mask)
      if (arrTab[s]->elem == e && arrTab[s]->len == n)
        return arrTab[s];
  }
  Type* t = A.make<Type>();
  t->kind = Type::Array;
  t->elem = e;
  t->len = n;
  if (e->rep)
    t->base = t->rep = array(e->rep, n);
  typeTabInsert(arrTab, arrCount, t, h, [](Type* a) { return arrHash(a->elem, a->len); });
  return t;
}

RIVR_NOINLINE static void typeStr(Type* t, StrBuf& s) {
  static const char* const ranks[] = {"long", "long long", "char", "char", "wchar_t", "nullptr_t", "short"};
  if (t->id.cnst)
    s.put("const ");
  if (t->vol || t->id.vol)
    s.put("volatile ");
  if (t->id.ref) {
    s.put(t->id.ref == 1 ? "&" : "&&");
    return typeStr(t->elem, s);
  }
  if (t->id.rank && !t->ed) {
    if ((t->id.rank < 3 || t->id.rank == 7) && !t->sign)
      s.put("unsigned ");
    s.put(ranks[t->id.rank - 1]);
    if (t->id.rank == 4)
      s.putU64(t->bits).put("_t");
    return;
  }
  if (t->id.width) {
    s.put(t->sign ? "" : "unsigned ").put("_BitInt(").putU64(t->id.width).put(')');
    return;
  }
  switch (t->kind) {
  case Type::Void: s.put("void"); break;
  case Type::Error: s.put("<error>"); break;
  case Type::Bool: s.put("bool"); break;
  case Type::Int:
    if (t->ed)
      s.put(S(t->ed->name));
    else {
      s.put(t->sign ? 'i' : 'u');
      if (t->word)
        s.put("size");
      else
        s.putU64(t->bits);
    }
    break;
  case Type::Float:
    s.put('f').putU64(t->bits);
    break;
  case Type::Struct: s.put(S(t->sd->name)); break;
  case Type::Ptr:
    s.put('*');
    typeStr(t->elem, s);
    break;
  case Type::Fn:
    s.put("fn");
    if (t->elem->kind != Type::Void) {
      s.put(' ');
      typeStr(t->elem, s);
    }
    for (u32 j = 0; j < t->params.n; j++) {
      s.put(j ? ", " : "(");
      typeStr(t->params[j], s);
    }
    s.put(t->params.n ? ")" : "()");
    break;
  case Type::Array:
    s.put('[').putU64(t->len).put(']');
    typeStr(t->elem, s);
    break;
  }
}

// valid until as many later calls as one message may name types
const char* typeName(Type* t) {
  static StrBuf names[4];
  static u32 k = 0;
  StrBuf& s = names[k++ % countof(names)];
  s.clear();
  typeStr(t, s);
  return s.c_str();
}

// a function or generic function of the name (before builtins)
bool Sema::defined(Sym s) {
  if (findFn(s))
    return true;
  Generic* g = visible(genBySym, s);
  return g && !g->isStruct;
}

Var* Sema::lookupLocal(Sym s) {
  if (s < localHead.n) {
    i32 idx = localHead[s];
    if (idx >= (i32)scopeBase)
      return scope[(u32)idx].var;
  }
  return nullptr;
}

Var* Sema::lookup(Sym s) {
  if (Var* v = lookupLocal(s))
    return v;
  Var* g = visible(globalBySym, s);
  if (g)
    global(g);
  return g;
}

// a module variable, checked on first use: constant initializers may use
// others; its own address only with a declared type
void Sema::global(Var* v) {
  if (v->state == 2)
    return;
  if (v->state == 1) {
    if (!v->ty) {
      errorAt(v->loc, "the type of '%s' depends on its own initializer", S(v->name));
      v->ty = types.terr;
    }
    return;
  }
  v->state = 1;
  Stmt* s = v->decl;
  FileScope fs(curFile, v->loc.file);
  Func* outer = fn;
  u32 base = scopeBase;
  fn = nullptr;
  scopeBase = scope.n;
  Type* t = s->te ? resolveDecl(s->te, s->e) : nullptr;
  if (t)
    v->ty = t;
  if (s->e) {
    u32 mark = errorCount();
    Type* it = init(s->e, t);
    if (t)
      same(s->e->loc, it, t);
    else
      t = it;
    constInit(s->e, mark);
  } else {
    if (!s->mut)
      errorAt(s->loc, "'const' needs an initializer");
    if (!t) {
      errorAt(s->loc, "'auto' needs an initializer");
      t = types.terr;
    }
  }
  fn = outer;
  scopeBase = base;
  v->ty = t;
  // no code runs before main yet
  for (Type* e = t->plain(); e; e = e->kind == Type::Array ? e->elem->plain() : nullptr)
    if (e->kind == Type::Struct && (hasCtors(e->sd) || needsDtor(e->sd) || s->ctor)) {
      errorAt(s->loc, "globals of '%s', which has a constructor or destructor, are not supported yet", S(e->sd->name));
      break;
    }
  // a const scalar is a named constant
  if (!s->mut && s->e && s->e->k != EK::ArrayLit && t->kind != Type::Array && t->kind != Type::Struct && !t->vol)
    v->value = s->e;
  v->state = 2;
}

bool Sema::constError(const Loc& l, const char* msg) {
  errorAt(l, "%s in a constant expression", msg);
  cfail = true;
  return false;
}

RIVR_NOINLINE u64 Sema::wrap(u64 v, Type* t) {
  if (t->kind == Type::Bool)
    return v != 0;
  u32 w = t->kind == Type::Ptr || t->kind == Type::Fn ? types.ptrBytes * 8 : t->isInt() ? t->bits
                                                                                        : 64;
  return w >= 64 ? v : (u64)extConst((i64)v, w, t->sign && t->isInt());
}

double Sema::fval(u64 v, Type* t) { return decodeFloat(floatTy(t->bits), (i64)v); }

// a double rounded to t, exact for f64
u64 Sema::fbits(double d, Type* t) { return (u64)encodeFloat(floatTy(t->bits), d); }

RIVR_NOINLINE bool Sema::eval(Expr* e, CVal& c) {
  Type* t = e->ty;
  if (!t || bad(t))
    return false;
  t = t->plain();
  switch (e->k) {
  case EK::Int: c.v = wrap(e->neg ? 0 - e->ival : e->ival, t); return true;
  case EK::Float:
  case EK::Bool: c.v = e->ival; return true;
  case EK::Str:
    c.addr = true;
    c.str = e->sym;
    return true;
  case EK::Null: c.v = 0; return true;
  case EK::Addr:
    c.addr = true;
    c.g = e->var;
    c.f = e->fn;
    c.str = e->sym;
    c.v = e->ival;
    return true;
  case EK::Name:
    if (e->fn) {
      c.addr = true;
      c.f = e->fn;
      return true;
    }
    return e->var && e->var->value && eval(e->var->value, c);
  case EK::AddrOf: return place(e->a, c);
  case EK::Unary:
    if (!eval(e->a, c) || c.addr)
      return false;
    if (e->op == T_BANG)
      c.v = !c.v;
    else if (t->isFloat())
      c.v ^= 1ull << (t->bits - 1);
    else
      c.v = wrap(e->op == T_MINUS ? 0 - c.v : ~c.v, t);
    return true;
  case EK::Binary: return binaryConst(e, t, c);
  case EK::Cast: return castConst(e, t, c);
  case EK::Call:
    if (e->builtin != BI_BITCAST || !eval(e->args[0], c) || c.addr)
      return false;
    c.v = t->isInt() ? wrap(c.v, t) : t->bits < 64 ? c.v & ((1ull << t->bits) - 1)
                                                   : c.v;
    return true;
  default: return false;
  }
}

// the address of a place within a global or an address constant
RIVR_NOINLINE bool Sema::place(Expr* p, CVal& c) {
  switch (p->k) {
  case EK::Name:
    if (!p->var || !p->var->global)
      return false;
    c.addr = true;
    c.g = p->var;
    return true;
  case EK::Field:
    if (p->a->ty->kind == Type::Ptr ? !eval(p->a, c) || !c.addr : !place(p->a, c))
      return false;
    c.v += p->ival;
    return true;
  case EK::Index: {
    Type* at = p->a->ty->plain();
    if (at->kind == Type::Array ? !place(p->a, c) : !eval(p->a, c) || !c.addr)
      return false;
    CVal i;
    if (!eval(p->b, i) || i.addr)
      return false;
    // a literal index is checked already
    if (at->kind == Type::Array && i.v >= at->len && p->b->k != EK::Int) {
      errorAt(p->b->loc, "index out of bounds for '%s'", typeName(at));
      cfail = true;
      return false;
    }
    c.v += i.v * p->ty->size();
    return true;
  }
  case EK::Deref: return eval(p->a, c) && c.addr;
  default: return false;
  }
}

bool foldTokInt(Tok op, u64 a, u64 b, u32 bits, bool sign, u64& r) {
  if (op == T_ROTL || op == T_ROTR) {
    r = (u64)extConst(foldRot(op == T_ROTL ? Op::RotL : Op::RotR, IT_I64, (i64)a, (i64)b, bits, 64), bits, sign);
    return true;
  }
  if ((op == T_SHL || op == T_SHR) && b >= bits)
    return false;
  if (op == T_GT || op == T_GE)
    std::swap(a, b);
  Op iop;
  bool cmp = false;
  switch (op) {
  case T_PLUS: iop = Op::Add; break;
  case T_MINUS: iop = Op::Sub; break;
  case T_STAR: iop = Op::Mul; break;
  case T_SLASH: iop = sign ? Op::DivS : Op::DivU; break;
  case T_PERCENT: iop = sign ? Op::RemS : Op::RemU; break;
  case T_AMP: iop = Op::And; break;
  case T_PIPE: iop = Op::Or; break;
  case T_CARET: iop = Op::Xor; break;
  case T_SHL: iop = Op::Shl; break;
  case T_SHR: iop = sign ? Op::ShrA : Op::ShrL; break;
  case T_EQ:
    iop = Op::Eq;
    cmp = true;
    break;
  case T_NE:
    iop = Op::Ne;
    cmp = true;
    break;
  case T_LT:
  case T_GT:
    iop = sign ? Op::LtS : Op::LtU;
    cmp = true;
    break;
  case T_LE:
  case T_GE:
    iop = sign ? Op::LeS : Op::LeU;
    cmp = true;
    break;
  default: return false;
  }
  i64 v;
  if (!foldBinary(iop, IT_I64, (i64)a, (i64)b, 64, v))
    return false;
  r = cmp ? (u64)v : (u64)extConst(v, bits, sign);
  return true;
}

bool tokOverflows(Tok op, u64 a, u64 b, u32 bits) {
  switch (op) {
  case T_PLUS: return foldOverflows(Op::Add, (i64)a, (i64)b, bits);
  case T_MINUS: return foldOverflows(Op::Sub, (i64)a, (i64)b, bits);
  case T_STAR: return foldOverflows(Op::Mul, (i64)a, (i64)b, bits);
  case T_SLASH:
  case T_PERCENT: return foldOverflows(Op::DivS, (i64)a, (i64)b, bits);
  default: return false;
  }
}

static bool foldTokFloat(Tok op, u64 a, u64 b, u32 bits, u64& r) {
  if (op == T_GT || op == T_GE)
    std::swap(a, b);
  Op fop;
  switch (op) {
  case T_PLUS: fop = Op::FAdd; break;
  case T_MINUS: fop = Op::FSub; break;
  case T_STAR: fop = Op::FMul; break;
  case T_SLASH: fop = Op::FDiv; break;
  case T_EQ: fop = Op::FEq; break;
  case T_NE: fop = Op::FNe; break;
  case T_LT:
  case T_GT: fop = Op::FLt; break;
  case T_LE:
  case T_GE: fop = Op::FLe; break;
  default: return false;
  }
  i64 v;
  if (!foldBinary(fop, floatTy(bits), (i64)a, (i64)b, 64, v))
    return false;
  r = (u64)v;
  return true;
}

bool Sema::binaryConst(Expr* e, Type* t, CVal& c) {
  CVal a, b;
  if (!eval(e->a, a) || a.addr)
    return false;
  Tok op = e->op;
  if (op == T_ANDAND || op == T_OROR) {
    if ((op == T_ANDAND && !a.v) || (op == T_OROR && a.v)) {
      c.v = a.v != 0;
      return true;
    }
    if (!eval(e->b, b) || b.addr)
      return false;
    c.v = b.v != 0;
    return true;
  }
  if (!eval(e->b, b) || b.addr)
    return false;
  Type* ot = e->a->ty->plain();
  if (op == T_EQ || op == T_NE || op == T_LT || op == T_LE || op == T_GT || op == T_GE) {
    if (ot->isInt() || ot->kind == Type::Bool)
      return foldTokInt(op, a.v, b.v, 64, ot->sign, c.v);
    return ot->isFloat() && foldTokFloat(op, a.v, b.v, ot->bits, c.v);
  }
  if (t->isFloat())
    return foldTokFloat(op, a.v, b.v, t->bits, c.v);
  if (!t->isInt())
    return false;
  const bool div = op == T_SLASH || op == T_PERCENT;
  if (div && t->sign && tokOverflows(op, a.v, b.v, t->bits))
    return constError(e->loc, "overflow of a division");
  if (foldTokInt(op, a.v, b.v, t->bits, t->sign, c.v))
    return true;
  return (div || op == T_SHL || op == T_SHR) && constError(e->b->loc, div ? "division by zero" : "shift count out of range");
}

RIVR_NOINLINE bool Sema::castConst(Expr* e, Type* to, CVal& c) {
  if (!eval(e->a, c))
    return false;
  Type* from = e->a->ty->plain();
  if (c.addr)
    return to->kind == Type::Ptr || to->kind == Type::Fn || (to->isInt() && to->bits == types.ptrBytes * 8);
  if (from->isFloat() && to->isFloat()) {
    c.v = fbits(fval(c.v, from), to);
    return true;
  }
  if (to->isFloat()) {
    // f16 through float: exact below 65520, rounded to infinity above
    if (to->bits <= 32) {
      float f = from->sign ? (float)(i64)c.v : (float)c.v;
      u32 u;
      memcpy(&u, &f, 4);
      c.v = to->bits == 16 ? fbits(f, to) : u;
    } else {
      c.v = fbits(from->sign ? (double)(i64)c.v : (double)c.v, to);
    }
    return true;
  }
  // toward zero; out of range values and NaN convert by target
  if (from->isFloat()) {
    double d = fval(c.v, from), lim = ldexp(1.0, to->bits - (to->sign ? 1 : 0));
    if (!(to->sign ? (to->bits < 64 ? d > -lim - 1.0 : d >= -lim) && d < lim : d > -1.0 && d < lim)) {
      errorAt(e->loc, "'%s' value out of range of '%s' in a constant expression", typeName(from), typeName(to));
      cfail = true;
      return false;
    }
    c.v = to->sign ? wrap((u64)(i64)d, to) : (u64)d;
    return true;
  }
  c.v = wrap(c.v, to);
  return true;
}

// e becomes the literal or address constant c
RIVR_NOINLINE void Sema::fold(Expr* e, const CVal& c) {
  Type* t = e->ty->plain();
  if (c.addr) {
    e->k = EK::Addr;
    e->var = c.g;
    e->fn = c.f;
    e->sym = c.str;
    e->ival = c.v;
    return;
  }
  if (t->isFloat()) {
    e->k = EK::Float;
    e->ival = c.v;
    return;
  }
  if (t->kind == Type::Bool) {
    e->k = EK::Bool;
    e->ival = c.v;
    return;
  }
  e->k = EK::Int;
  e->neg = t->sign && t->isInt() && (i64)c.v < 0;
  e->ival = e->neg ? 0 - c.v : c.v;
}

// a copy of the folded literal a constant was declared with
RIVR_NOINLINE Expr* Sema::constCopy(Expr* x) {
  Expr* c = m.A.make<Expr>();
  *c = *x;
  if (x->k == EK::ArrayLit || x->k == EK::StructLit) {
    Vec<Expr*> v;
    for (Expr* a : x->args)
      v.push(a ? constCopy(a) : nullptr);
    c->args = m.A.slice(v);
  }
  return c;
}

// a global's initializer: constant expressions, folded, and the value of
// another constant of a struct type (its literal's copy); not reported
// again after errors since mark
RIVR_NOINLINE void Sema::constInit(Expr* e, u32 mark) {
  Stmt* d = e->k == EK::Name && e->var && e->var->global ? e->var->decl : nullptr;
  if (d && !d->mut && d->e && d->e->k == EK::StructLit) {
    Loc l = e->loc;
    *e = *constCopy(d->e);
    e->loc = l;
    return;
  }
  if (e->k == EK::ArrayLit || e->k == EK::StructLit) {
    for (Expr* x : e->args)
      if (x)
        constInit(x, mark);
    return;
  }
  if (!e->ty || bad(e->ty))
    return;
  CVal c;
  cfail = false;
  if (eval(e, c))
    fold(e, c);
  else if (!cfail && errorCount() == mark)
    errorAt(e->loc, "a global's initializer must be a constant expression");
}

// the type of an initializer for t (null for auto)
RIVR_NOINLINE Type* Sema::init(Expr* e, Type* t) {
  if (e->k == EK::ArrayLit)
    return expr(e, t);
  if (t && t->kind == Type::Array) {
    errorAt(e->loc, "an array is initialized by an array literal");
    return types.terr;
  }
  return value(e, t);
}

// the type named s, null if s names none
Type* Sema::named(Sym s) {
  if (s < primBySym.n && primBySym[s])
    return primBySym[s];
  if (StructDecl* d = visible(structBySym, s))
    return d->ty;
  if (EnumDecl* d = visible(enumBySym, s))
    return d->ty;
  return nullptr;
}

RIVR_NOINLINE Type* Sema::resolve(TypeExpr* te) {
  switch (te->k) {
  case TypeExpr::Bound: return te->bound;
  case TypeExpr::Name: {
    if (te->params.n) {
      StructDecl* d = instStruct(te->name, te->params, te->loc);
      return d ? d->ty : types.terr;
    }
    if (Type* t = named(te->name))
      return t;
    if (visible(genBySym, te->name)) {
      errorAt(te->loc, "generic '%s' needs type arguments, '%s<...>'", S(te->name), S(te->name));
      return types.terr;
    }
    if (te->name == symF128) {
      errorAt(te->loc, "type '%s' is not supported yet", S(te->name));
      return types.terr;
    }
    errorAt(te->loc, "unknown type '%s'", S(te->name));
    return types.terr;
  }
  case TypeExpr::Ptr: return types.ptr(resolve(te->elem));
  case TypeExpr::Volatile: return types.volat(resolve(te->elem));
  case TypeExpr::Fn: {
    Type* r = te->elem ? resolve(te->elem)->plain() : types.tvoid;
    Vec<Type*> ps;
    for (TypeExpr* p : te->params) {
      Type* t = resolve(p)->plain();
      if (t->kind == Type::Array) {
        errorAt(p->loc, "array parameters are not supported, pass a pointer or a struct");
        return types.terr;
      }
      if (bad(t))
        return t;
      complete(t);
      ps.push(t);
    }
    if (bad(r))
      return r;
    if (r->kind == Type::Array) {
      errorAt(te->elem->loc, "functions cannot return arrays, return a struct or pass a pointer");
      return types.terr;
    }
    complete(r);
    return types.fn(r, ps);
  }
  // a function's results: scalars, two or more
  case TypeExpr::Multi: {
    Vec<Type*> rs;
    for (TypeExpr* p : te->params) {
      Type* t = resolve(p)->plain();
      if (bad(t))
        return t;
      if (t->kind == Type::Struct || t->kind == Type::Array || t->kind == Type::Void) {
        errorAt(p->loc, "a function with several results returns scalars, not '%s'", typeName(t));
        return types.terr;
      }
      rs.push(t);
    }
    return types.multi(rs);
  }
  case TypeExpr::Array: {
    if (!te->lenExpr) {
      errorAt(te->loc, "an array type needs its length, '[N]T'");
      return types.terr;
    }
    Type* e = resolve(te->elem);
    if (bad(e))
      return e;
    if (!arrayLen(te))
      return types.terr;
    return arrayType(e, te->len, te->loc);
  }
  }
  return types.terr;
}

Type* Sema::arrayType(Type* e, u64 len, const Loc& l) {
  if (bad(e))
    return e;
  if (!len) {
    errorAt(l, "array length must be positive");
    return types.terr;
  }
  complete(e);
  constexpr u64 MAX_SIZE = 1ull << 30;
  u64 es = e->size();
  if (len > MAX_SIZE || (es && len > MAX_SIZE / es)) {
    errorAt(l, "array too large");
    return types.terr;
  }
  return types.array(e, len);
}

Type* Sema::resolveDecl(TypeExpr* te, Expr* e) {
  if (te->k == TypeExpr::Volatile) {
    Type* t = resolveDecl(te->elem, e);
    return bad(t) ? t : types.volat(t);
  }
  if (te->k == TypeExpr::Array && !te->lenExpr) {
    if (!e || e->k != EK::ArrayLit) {
      errorAt(te->loc, "an array type needs its length, '[N]T'");
      return types.terr;
    }
    return arrayType(resolve(te->elem), e->args.n, te->loc);
  }
  return resolve(te);
}

// a name in e of a variable without a constant value
Expr* Sema::varIn(Expr* e) {
  if (!e)
    return nullptr;
  if (e->k == EK::Name)
    return e->var && !e->var->value ? e : nullptr;
  if (e->k != EK::Unary && e->k != EK::Binary && e->k != EK::Cast)
    return nullptr;
  Expr* v = varIn(e->a);
  return v || e->k != EK::Binary ? v : varIn(e->b);
}

// the length of an array type: a positive integer constant, evaluated once
bool Sema::arrayLen(TypeExpr* te) {
  if (te->sized)
    return te->len;
  te->sized = true;
  Expr* x = te->lenExpr;
  u32 mark = errorCount();
  Type* t = value(x, types.ti64);
  if (bad(t))
    return false;
  CVal c;
  cfail = false;
  if (!t->isArith() || !eval(x, c) || c.addr) {
    if (!cfail && errorCount() == mark) {
      Expr* v = varIn(x);
      if (!v)
        errorAt(x->loc, "an array length must be an integer constant");
      else
        errorAt(v->loc, "an array length must be an integer constant, '%s' %s", S(v->sym),
                v->var->mut ? "is a variable" : "has no constant initializer");
    }
    return false;
  }
  fold(x, c);
  if (c.v == 0 || (t->sign && (i64)c.v < 0)) {
    errorAt(x->loc, "array length must be positive");
    return false;
  }
  te->len = c.v;
  return true;
}

// false and an error when the types differ, unless one is already an error
// values are unqualified; a pointer converts to one to the volatile type
bool Sema::convertible(Type* got, Type* want) {
  got = got->plain();
  want = want->plain();
  if (got == want)
    return true;
  // a pointer to a derived struct is one to its bases (at offset 0)
  if (got->kind == Type::Ptr && want->kind == Type::Ptr && got->elem->plain()->kind == Type::Struct &&
      want->elem->plain()->kind == Type::Struct && (want->elem->vol || !got->elem->vol))
    for (StructDecl* b = got->elem->plain()->sd->base; b; b = b->base)
      if (b == want->elem->plain()->sd)
        return true;
  return got->kind == Type::Ptr && want->kind == Type::Ptr && want->elem->vol && want->elem->plain() == got->elem->plain();
}

bool Sema::same(const Loc& l, Type* got, Type* want) {
  if (bad(got) || bad(want) || convertible(got, want))
    return true;
  errorAt(l, "mismatched types: expected '%s', found '%s'", typeName(want), typeName(got));
  return false;
}

// a condition: a bool, or a flags enum value as 'e != 0'
void Sema::cond(Expr* e) {
  Type* t = value(e, types.tbool);
  if (bad(t) || !isFlags(t)) {
    same(e->loc, t, types.tbool);
    return;
  }
  Expr *a = mkExpr(EK::Int, e->loc), *z = mkExpr(EK::Int, e->loc);
  *a = *e;
  z->ty = t;
  *e = Expr();
  e->k = EK::Binary;
  e->op = T_NE;
  e->loc = a->loc;
  e->a = a;
  e->b = z;
  e->ty = types.tbool;
}

// a literal's correctly rounded value by strtod (libc++ before LLVM 20 has no
// floating-point from_chars); false when infinite or zero from non-zero digits
template <class F>
static bool parseReal(std::string_view text, F& v) {
  std::string s(text);
  if constexpr (sizeof(F) == 4)
    v = strtof(s.c_str(), nullptr);
  else
    v = strtod(s.c_str(), nullptr);
  bool zero = s.substr(0, s.find_first_of("eE")).find_first_not_of("0.") == std::string::npos;
  return !std::isinf(v) && (v != 0 || zero);
}

// float literal of type t: the bit pattern of the correctly rounded value
bool Sema::floatBits(std::string_view text, bool neg, Type* t, u64& out) {
  if (t->bits == 32) {
    float f = 0;
    if (!parseReal(text, f))
      return false;
    if (neg)
      f = -f;
    u32 u;
    memcpy(&u, &f, 4);
    out = u;
  } else {
    double d = 0;
    if (!parseReal(text, d))
      return false;
    if (t->bits == 16) {
      d = halfMidpoint(text, d);
      if (neg)
        d = -d;
      u16 h = (u16)encodeFloat(IT_F16, d);
      if ((h & 0x7c00u) == 0x7c00u)
        return false;
      out = h;
    } else {
      if (neg)
        d = -d;
      memcpy(&out, &d, 8);
    }
  }
  return true;
}

// digits s without leading and trailing zeros, the point pt digits after the first
static void decimalNorm(std::string& s, int& pt) {
  size_t z = s.find_first_not_of('0');
  if (z == std::string::npos)
    return s.clear();
  s.erase(0, z);
  pt -= (int)z;
  s.erase(s.find_last_not_of('0') + 1);
}

// the sign of the decimal text minus d, exact: d is a multiple of 2^-25
// below 65536, a finite decimal fraction (no host rounding modes)
static int decimalCmp(std::string_view text, double d) {
  std::string a, b;
  int pa = 0, pb, ex = 0;
  size_t i = 0, n = text.size();
  for (; i < n && text[i] >= '0' && text[i] <= '9'; i++, pa++)
    a += text[i];
  if (i < n && text[i] == '.')
    for (i++; i < n && text[i] >= '0' && text[i] <= '9'; i++)
      a += text[i];
  if (i < n && (text[i] == 'e' || text[i] == 'E')) {
    bool m = ++i < n && text[i] == '-';
    i += i < n && (text[i] == '-' || text[i] == '+');
    std::from_chars(text.data() + i, text.data() + n, ex);
    pa += m ? -ex : ex;
  }
  u64 ip = (u64)d, f = (u64)((d - (double)ip) * 33554432.0);
  b = std::to_string(ip);
  pb = (int)b.size();
  for (; f; f &= (1u << 25) - 1) {
    f *= 10;
    b += (char)('0' + (f >> 25));
  }
  decimalNorm(a, pa);
  decimalNorm(b, pb);
  if (a.empty() || b.empty())
    return b.empty() - a.empty();
  if (pa != pb)
    return pa < pb ? -1 : 1;
  int c = a.compare(b);
  return (c > 0) - (c < 0);
}

// f16 through double rounds twice: a d on a midpoint of f16 values
// becomes the double next to it on the side the decimal lies
double Sema::halfMidpoint(std::string_view text, double d) {
  int e;
  frexp(d, &e);
  double ulp = ldexp(1.0, e - 11 < -24 ? -24 : e - 11);
  if (!(d < 65536.0) || fmod(d, ulp) != ulp / 2)
    return d;
  int c = decimalCmp(text, d);
  return c < 0 ? nextafter(d, 0.0) : c > 0 ? nextafter(d, 2 * d)
                                           : d;
}

Type* Sema::floatLitType(Expr* e, Type* ex) {
  Type* t = ex && ex->isFloat() ? ex : types.tf64;
  if (!floatBits(S(e->sym), e->neg, t, e->ival))
    errorAt(e->loc, "floating-point literal out of range for '%s'", typeName(t));
  return t;
}

// an integer literal in float context becomes a float literal, if exact
Type* Sema::intToFloatLit(Expr* e, Type* t) {
  u64 v = e->ival;
  bool exact;
  if (t->bits == 16) {
    e->ival = (u64)encodeFloat(IT_F16, (double)v);
    exact = v <= 65504 && decodeFloat(IT_F16, (i64)e->ival) == (double)v;
    e->ival |= e->neg ? 0x8000 : 0;
  } else if (t->bits == 32) {
    float f = (float)v;
    exact = f < 18446744073709551616.0f && (u64)f == v;
    if (e->neg)
      f = -f;
    u32 u;
    memcpy(&u, &f, 4);
    e->ival = u;
  } else {
    double d = (double)v;
    exact = d < 18446744073709551616.0 && (u64)d == v;
    if (e->neg)
      d = -d;
    memcpy(&e->ival, &d, 8);
  }
  if (!exact)
    errorAt(e->loc, "integer literal is not exactly representable as '%s'", typeName(t));
  e->k = EK::Float;
  return t;
}

// a variable, its fields and elements: sizeof's and countof's operands
bool Sema::varPath(Expr* e) {
  while (e->k == EK::Field || e->k == EK::Index)
    e = e->a;
  return e->k == EK::Name;
}

Type* Sema::litType(Expr* e, Type* ex) {
  if (ex && ex->isFloat())
    return intToFloatLit(e, ex);
  // untyped literals do not become enums, but 0 is the empty set of a flags enum
  Type* t = ex && (ex->isArith() || (isFlags(ex) && e->ival == 0)) ? ex : types.ti64;
  u64 v = e->ival;
  if (t->sign) {
    u64 lim = 1ull << (t->bits - 1);
    if (e->neg ? v > lim : v >= lim)
      errorAt(e->loc, "literal out of range for '%s'", typeName(t));
  } else {
    if (e->neg && v)
      errorAt(e->loc, "negative literal for unsigned type '%s'", typeName(t));
    else if (t->bits < 64 && (v >> t->bits))
      errorAt(e->loc, "literal out of range for '%s'", typeName(t));
  }
  return t;
}

// untyped literal expression, adopts the type of its context; an
// operation keeps the answer: every level of a chain asks for its operands'
bool Sema::isLit(Expr* e) {
  if ((e->k == EK::Unary || e->k == EK::Binary) && !e->lit)
    e->lit = litOp(e) ? 2 : 1;
  switch (e->k) {
  case EK::Int:
  case EK::Float:
  case EK::SizeOf:
  case EK::Null: return true;
  case EK::Unary:
  case EK::Binary: return e->lit == 2;
  default: return false;
  }
}

bool Sema::litOp(Expr* e) {
  switch (e->k) {
  case EK::Unary: return e->op != T_BANG && isLit(e->a);
  case EK::Binary:
    switch (e->op) {
    case T_PLUS:
    case T_MINUS:
    case T_STAR:
    case T_SLASH:
    case T_PERCENT:
    case T_AMP:
    case T_PIPE:
    case T_CARET:
    case T_SHL:
    case T_SHR:
    case T_ROTL:
    case T_ROTR:
      return isLit(e->a) && isLit(e->b);
    default: return false;
    }
  default: return false;
  }
}

// a literal expression containing a float literal defaults to f64
bool Sema::hasFloatLit(Expr* e) {
  if (e->k == EK::Float)
    return true;
  return (e->k == EK::Unary || e->k == EK::Binary) && (hasFloatLit(e->a) || (e->k == EK::Binary && e->b && hasFloatLit(e->b)));
}

// the value read from a volatile place is not volatile
Type* Sema::value(Expr* e, Type* ex) {
  Type* t = expr(e, ex ? ex->plain() : nullptr);
  if (t->kind == Type::Array) {
    errorAt(e->loc, "array cannot be used as a value");
    return e->ty = types.terr;
  }
  if (t->kind == Type::Void) {
    errorAt(e->loc, "void value used");
    return e->ty = types.terr;
  }
  return t->plain();
}

// C layout of a struct, its by-value field types laid out first
void Sema::complete(Type* t) {
  while (t->kind == Type::Array)
    t = t->elem;
  if (t->kind == Type::Struct)
    layout(t->sd);
}

RIVR_NOINLINE void Sema::layout(StructDecl* d) {
  if (d->state == 2)
    return;
  FileScope fs(curFile, d->loc.file);
  if (d->state == 1) {
    errorAt(d->loc, "%s '%s' contains itself", d->what(), S(d->name));
    return;
  }
  d->state = 1;
  constexpr u64 MAX_SIZE = 1ull << 30;
  u64 off = 0;
  bool tooBig = false;
  symSet.checkDups(d->fields, [](const Field& f) { errorAt(f.loc, "duplicate field '%s'", S(f.name)); });
  for (u32 k = 0; k < d->fields.n; k++) {
    Field& f = d->fields[k];
    f.ty = resolve(f.te);
    complete(f.ty);
    u32 al = f.ty->align();
    if (al > d->align)
      d->align = al;
    u64 fsz = f.ty->size();
    if (d->isUnion) {
      f.off = 0;
      if (fsz > off)
        off = fsz;
    } else {
      u64 ao = alignUp(off, al);
      f.off = ao;
      if (ao > MAX_SIZE || fsz > MAX_SIZE - ao) {
        tooBig = true;
        off = MAX_SIZE;
      } else
        off = ao + fsz;
    }
  }
  u64 total = alignUp(off, d->align);
  if (tooBig || total > MAX_SIZE) {
    errorAt(d->loc, "%s '%s' too large", d->what(), S(d->name));
    total = 0;
  }
  d->size = total;
  d->state = 2;
}

// Enum.Item becomes an integer literal of the enum type
Type* Sema::enumItem(Expr* e, EnumDecl* d) {
  if (!d->valued)
    enumValues(d);
  for (EnumItem& it : d->items)
    if (it.name == e->sym) {
      if (!it.done) {
        errorAt(e->loc, "'%s.%s' is used before its value is known", S(d->name), S(it.name));
        return types.terr;
      }
      e->k = EK::Int;
      e->neg = it.v < 0 && d->ty->sign;
      e->ival = e->neg ? 0 - (u64)it.v : (u64)it.v;
      return d->ty;
    }
  errorAt(e->loc, "enum '%s' has no item '%s'", S(d->name), S(e->sym));
  return types.terr;
}

// an enum's type: an integer of its base type
void Sema::enumType(EnumDecl* d) {
  FileScope fs(curFile, d->loc.file);
  Type* b = d->base ? resolve(d->base) : types.ti32;
  if (!bad(b) && !b->isArith()) {
    errorAt(d->base->loc, "an enum's base is an integer type, not '%s'", typeName(b));
    b = types.ti32;
  }
  if (bad(b))
    b = types.ti32;
  Type* t = types.A.make<Type>();
  t->kind = Type::Int;
  t->bits = b->bits;
  t->sign = b->sign;
  t->ed = d;
  d->ty = t;
}

// item values: constants, else the next one past the previous, within the
// base type; evaluated on first use
void Sema::enumValues(EnumDecl* d) {
  FileScope fs(curFile, d->loc.file);
  d->valued = true;
  Func* outer = fn;
  u32 base = scopeBase;
  fn = nullptr;
  scopeBase = scope.n;
  Type* b = d->ty;
  i64 next = 0;
  // a u64 base takes its values as u64, up to the top bit
  bool wide = !b->sign && b->bits >= 64, uv = false, past = false;
  symSet.checkDups(d->items, [](const EnumItem& it) { errorAt(it.loc, "duplicate item '%s'", S(it.name)); });
  for (u32 k = 0; k < d->items.n; k++) {
    EnumItem& it = d->items[k];
    if (it.value) {
      past = false;
      u32 mark = errorCount();
      Type* vt = value(it.value, wide ? types.tu64 : types.ti64);
      CVal c;
      cfail = false;
      if (!bad(vt) && (!vt->isInt() || !eval(it.value, c) || c.addr)) {
        if (!cfail && errorCount() == mark)
          errorAt(it.value->loc, "an enum item's value must be an integer constant");
      } else if (!bad(vt)) {
        fold(it.value, c);
        next = (i64)c.v;
        uv = !vt->sign;
      }
    } else if (!wide)
      uv = false;
    it.v = next;
    it.done = true;
    bool fits = b->sign ? (uv ? next >= 0 && (b->bits >= 64 || next < (1ll << (b->bits - 1)))
                              : (b->bits >= 64 || (next >= -(1ll << (b->bits - 1)) && next < (1ll << (b->bits - 1)))))
                        : (next >= 0 || (wide && uv)) && (b->bits >= 64 || (u64)next >> b->bits == 0);
    if (past)
      errorAt(it.loc, "item '%s' after the largest '%c%u' does not fit", S(it.name), b->sign ? 'i' : 'u', b->bits);
    else if (!fits) {
      if (uv)
        errorAt(it.loc, "item '%s' = %llu does not fit '%c%u'", S(it.name), (unsigned long long)(u64)next, b->sign ? 'i' : 'u', b->bits);
      else
        errorAt(it.loc, "item '%s' = %lld does not fit '%c%u'", S(it.name), (long long)next, b->sign ? 'i' : 'u', b->bits);
    }
    // the next value in 64 bits, a wide base's past the top bit as u64
    past = wide ? (u64)next == ~0ull : next == INT64_MAX;
    uv |= wide && next == INT64_MAX;
    next = (i64)((u64)next + 1);
  }
  fn = outer;
  scopeBase = base;
}

// the field of e (struct or pointer to struct of type bt), e->ival its offset
Type* Sema::field(Expr* e, Type* bt) {
  if (bad(bt))
    return bt;
  Type* st = bt->kind == Type::Ptr ? bt->elem : bt;
  if (st->kind != Type::Struct) {
    errorAt(e->loc, "field access on '%s', not a struct or union", typeName(bt));
    return types.terr;
  }
  // the base parts are at offset 0, so are their fields
  for (StructDecl* d = st->sd; d; d = d->base)
    for (Field& f : d->fields)
      if (f.name == e->sym) {
        if (!access(d, f.pub))
          denied(e->loc, d, "field", f.name);
        e->ival = f.off;
        return st->vol ? types.volat(f.ty) : f.ty;
      }
  if (memberFn(st->sd, e->sym)) {
    errorAt(e->loc, "member function '%s' of '%s' is called, not used as a value", S(e->sym), S(st->sd->name));
    return types.terr;
  }
  errorAt(e->loc, "%s '%s' has no field '%s'", st->sd->what(), S(st->sd->name), S(e->sym));
  return types.terr;
}

// a struct literal of its context's type (plain data), its values then
// one per field, null for zero
Type* Sema::structLit(Expr* e, Type* ex) {
  Type* st = ex ? ex->plain() : nullptr;
  if (st && e->ty == st)
    return st;
  if (!st || st->kind != Type::Struct || st->sd->multi) {
    if (!ex || !bad(ex))
      errorAt(e->loc, "a struct literal needs a struct type from its context");
    return types.terr;
  }
  StructDecl* d = st->sd;
  complete(st);
  const char* has = hasCtors(d) ? "a constructor" : needsDtor(d) ? "a destructor"
                                                : d->base        ? "a base"
                                                : polymorphic(d) ? "virtual member functions"
                                                                 : nullptr;
  if (has) {
    errorAt(e->loc, "no struct literal of '%s', which has %s", S(d->name), has);
    return types.terr;
  }
  Slice<Field> fs = d->fields;
  Vec<Expr*> vals;
  vals.assign(fs.n, nullptr);
  u32 given = 0;
  for (u32 k = 0; k < e->args.n; k++) {
    u32 j = k;
    if (e->names.n) {
      if (!e->names[k])
        continue;
      for (j = 0; j < fs.n && fs[j].name != e->names[k]; j++) {
      }
      if (j == fs.n) {
        errorAt(e->args[k]->loc, "%s '%s' has no field '%s'", d->what(), S(d->name), S(e->names[k]));
        continue;
      }
      if (vals[j]) {
        errorAt(e->args[k]->loc, "field '%s' is given twice", S(fs[j].name));
        continue;
      }
    } else if (j >= fs.n) {
      errorAt(e->args[k]->loc, "%u values for the %u fields of '%s'", e->args.n, fs.n, S(d->name));
      break;
    }
    if (!e->args[k])
      continue;
    if (d->isUnion && given++) {
      errorAt(e->args[k]->loc, "a literal of union '%s' gives one field", S(d->name));
      break;
    }
    vals[j] = e->args[k];
  }
  for (u32 k = 0; k < fs.n; k++) {
    Expr* x = vals[k];
    if (!x)
      continue;
    if (!access(d, fs[k].pub))
      denied(x->loc, d, "field", fs[k].name);
    same(x->loc, init(x, fs[k].ty), fs[k].ty);
  }
  e->args = m.A.slice(vals);
  e->names = Slice<Sym>{};
  return st;
}

void Sema::visibleFns(Sym s, Vec<Func*>& out) {
  out.clear();
  for (Func* x = s < fnBySym.n ? fnBySym[s] : nullptr; x; x = x->nextSame)
    if (x->loc.file == curFile)
      out.push(x);
  u32 nlocal = out.n;
  for (Func* x = s < fnBySym.n ? fnBySym[s] : nullptr; x; x = x->nextSame) {
    if (x->loc.file == curFile || !x->pub)
      continue;
    bool shadowed = false;
    for (u32 k = 0; k < nlocal; k++) {
      signature(out[k]);
      signature(x);
      if (sameParams(out[k], x)) {
        shadowed = true;
        break;
      }
    }
    if (!shadowed)
      out.push(x);
  }
}

bool Sema::sameParams(Func* a, Func* b) {
  u32 sa = a->member && a->member != MK_STATIC ? 1 : 0;
  u32 sb = b->member && b->member != MK_STATIC ? 1 : 0;
  if (a->params.n - sa != b->params.n - sb)
    return false;
  for (u32 k = 0; k < a->params.n - sa; k++) {
    Type* ta = a->params[k + sa].var ? a->params[k + sa].var->ty->plain() : types.terr;
    Type* tb = b->params[k + sb].var ? b->params[k + sb].var->ty->plain() : types.terr;
    if (ta != tb)
      return false;
  }
  return true;
}

RIVR_NOINLINE void Sema::mangleType(Type* t, StrBuf& out) {
  t = t->plain();
  switch (t->kind) {
  case Type::Void: out.put("void"); break;
  case Type::Bool: out.put("bool"); break;
  case Type::Int:
    if (t->ed) {
      std::string_view nm(S(t->ed->name));
      out.putU64(nm.size()).put(nm);
    } else if (t == types.tisize || t == types.tusize)
      out.put(t->sign ? "isize" : "usize");
    else
      out.put(t->sign ? 'i' : 'u').putU64(t->bits);
    break;
  case Type::Float:
    out.put('f').putU64(t->bits);
    break;
  case Type::Ptr:
    out.put('p');
    if (t->elem->vol)
      out.put('v');
    mangleType(t->elem, out);
    break;
  case Type::Array:
    out.put('a').putU64(t->len).put('_');
    if (t->elem->vol)
      out.put('v');
    mangleType(t->elem, out);
    break;
  case Type::Struct: {
    std::string_view nm(S(t->sd->name));
    out.putU64(nm.size()).put(nm);
    break;
  }
  case Type::Fn:
    out.put("fn").putU64(t->params.n);
    for (Type* p : t->params) {
      out.put('_');
      if (p->vol)
        out.put('v');
      mangleType(p, out);
    }
    out.put('_');
    if (t->elem->vol)
      out.put('v');
    mangleType(t->elem, out);
    break;
  default: out.put("err"); break;
  }
}

void Sema::mangleOverloads(Vec<Func*>& group) {
  if (group.n <= 1)
    return;
  StrBuf nm;
  for (Func* f : group) {
    u32 self = f->member && f->member != MK_STATIC ? 1 : 0;
    nm.clear();
    nm.put(S(f->name)).put('$');
    if (f->params.n == self)
      nm.put("void");
    for (u32 k = self; k < f->params.n; k++) {
      if (k > self)
        nm.put('_');
      mangleType(f->params[k].var ? f->params[k].var->ty : types.terr, nm);
    }
    f->name = nm.intern();
  }
}

void Sema::checkStructOverloads(StructDecl* d) {
  for (u32 k = 0; k < d->funcs.n; k++) {
    Func* f = d->funcs[k];
    if (f->member == MK_DTOR)
      continue;
    for (u32 j = 0; j < k; j++) {
      Func* prev = d->funcs[j];
      if (f->member == MK_CTOR) {
        if (prev->member == MK_CTOR && sameParams(f, prev)) {
          errorAt(f->loc, "duplicate constructor of '%s'", S(d->name));
          noteAt(prev->loc, "the other constructor is here");
          break;
        }
      } else if ((prev->member == MK_METHOD || prev->member == MK_STATIC) && prev->mname == f->mname && sameParams(f, prev)) {
        errorAt(f->loc, "duplicate member function '%s'", S(f->mname));
        noteAt(prev->loc, "previous definition is here");
        break;
      }
    }
  }
  // mangle overloaded member functions and same-arity constructors
  Vec<bool> done;
  done.assign(d->funcs.n, false);
  for (u32 k = 0; k < d->funcs.n; k++) {
    if (done[k] || d->funcs[k]->member == MK_DTOR)
      continue;
    Vec<Func*> group;
    Sym nm = d->funcs[k]->name;
    for (u32 j = k; j < d->funcs.n; j++)
      if (!done[j] && d->funcs[j]->name == nm) {
        done[j] = true;
        group.push(d->funcs[j]);
      }
    mangleOverloads(group);
  }
}

void Sema::checkOverloads() {
  for (StructDecl* d : m.structs)
    if (d->ty)
      checkStructOverloads(d);
  // free functions: reject identical signatures in the same file or both pub
  for (u32 k = 0; k < m.funcs.n; k++) {
    Func* f = m.funcs[k];
    if (f->owner)
      continue;
    Func* prev = nullptr;
    for (Func* p = fnBySym[f->name]; p; p = p->nextSame)
      if (p->index < f->index && (p->loc.file == f->loc.file || (p->pub && f->pub)) && sameParams(f, p))
        if (!prev || p->index < prev->index)
          prev = p;
    if (prev)
      redefined(f, prev, nullptr);
  }
  // mangle overloaded free functions (those sharing a name in the same file or pub)
  Vec<bool> seen;
  seen.assign(fnBySym.n, false);
  for (u32 k = 0; k < m.funcs.n; k++) {
    Func* f = m.funcs[k];
    if (f->owner || f->name >= seen.n || seen[f->name])
      continue;
    seen[f->name] = true;
    Vec<Func*> group;
    for (Func* p = fnBySym[f->name]; p; p = p->nextSame)
      group.push(p);
    Vec<Func*> coll;
    for (u32 i = 0; i < group.n; i++) {
      bool hit = false;
      for (u32 j = 0; j < group.n && !hit; j++)
        if (i != j && (group[i]->loc.file == group[j]->loc.file || (group[i]->pub && group[j]->pub)))
          hit = true;
      if (hit)
        coll.push(group[i]);
    }
    if (coll.n)
      mangleOverloads(coll);
  }
}

void Sema::unused(Var* v) {
  if (S(v->name)[0] == '_' || v->read)
    return;
  if (v->param) {
    if (!v->written)
      warnAt(W_UNUSED_PARAMETER, v->loc, "unused parameter '%s'", S(v->name));
  } else if (v->written) {
    warnAt(W_UNUSED_VARIABLE, v->loc, "variable '%s' set but not used", S(v->name));
  } else {
    warnAt(W_UNUSED_VARIABLE, v->loc, "unused variable '%s'", S(v->name));
  }
}

void Sema::unusedInstVars() {
  auto before = [](Var* a, Var* b) {
    return a->loc.file != b->loc.file ? a->loc.file < b->loc.file : a->loc.line != b->loc.line ? a->loc.line < b->loc.line
                                                                                               : a->loc.col < b->loc.col;
  };
  msort(instVars, before);
  for (u32 k = 0, j; k < instVars.n; k = j) {
    bool read = false;
    for (j = k; j < instVars.n && !before(instVars[k], instVars[j]); j++)
      read |= instVars[j]->read;
    if (!read)
      unused(instVars[k]);
  }
}

void Sema::use(Func* f) {
  if (!f->used) {
    f->used = true;
    pending.push(f);
  }
}

void Sema::run() {
  fnBySym.resize(strtab.size());
  structBySym.resize(strtab.size());
  for (StructDecl* d : m.structs) {
    if (StructDecl* prev = declare(structBySym, d->name, d)) {
      redefined(d, prev, d->what());
      continue;
    }
    d->ty = types.A.make<Type>();
    d->ty->kind = Type::Struct;
    d->ty->sd = d;
  }
  genBySym.resize(strtab.size());
  for (Generic* g : m.generics) {
    if (Generic* prev = declare(genBySym, g->name, g)) {
      redefined(g, prev, "generic");
      continue;
    }
    for (StructDecl* d = structBySym[g->name]; d; d = d->nextSame)
      if (d->loc.file == g->loc.file || (d->pub && g->pub)) {
        errorAt(g->loc, "redefinition of '%s'", S(g->name));
        noteAt(d->loc, "the %s is here", d->what());
        break;
      }
  }
  // module variables, checked after the types and function signatures
  globalBySym.resize(strtab.size());
  for (Stmt* s : m.globals) {
    Var* v = m.A.make<Var>();
    v->name = s->name;
    v->loc = s->loc;
    v->mut = s->mut;
    v->decl = s;
    v->pub = s->pub;
    for (const auto& gs : m.globalSections)
      if (gs.first == s) {
        v->section = gs.second;
        break;
      }
    v->mem = v->global = v->read = true;
    if (Var* prev = declare(globalBySym, s->name, v)) {
      redefined(v, prev, nullptr);
      continue;
    }
    s->var = v;
  }
  enumBySym.resize(strtab.size());
  for (EnumDecl* d : m.enums) {
    bool clash = false;
    for (StructDecl* p = structBySym[d->name]; p; p = p->nextSame)
      if (p->loc.file == d->loc.file || (p->pub && d->pub)) {
        errorAt(d->loc, "redefinition of type '%s'", S(d->name));
        noteAt(p->loc, "the %s is here", p->what());
        clash = true;
        break;
      }
    if (!clash)
      for (Generic* g = genBySym[d->name]; g; g = g->nextSame)
        if (g->loc.file == d->loc.file || (g->pub && d->pub)) {
          errorAt(d->loc, "redefinition of type '%s'", S(d->name));
          noteAt(g->loc, "the generic is here");
          clash = true;
          break;
        }
    if (clash)
      continue;
    if (EnumDecl* prev = declare(enumBySym, d->name, d)) {
      redefined(d, prev, "type");
      continue;
    }
    enumType(d);
  }
  for (StructDecl* d : m.structs)
    if (d->ty)
      hierarchy(d);
  for (StructDecl* d : m.structs)
    if (d->ty)
      hiddenFields(d);
  for (StructDecl* d : m.structs)
    layout(d);
  for (StructDecl* d : m.structs)
    if (d->ty)
      members(d);
  // implicit members named new symbols
  fnBySym.resize(strtab.size());
  // main is the program's entry, exported like pub functions
  // member functions are found through their struct
  for (Func* f : m.funcs) {
    if (f->owner)
      continue;
    if (f->name == symMain)
      f->pub = true;
    f->nextSame = fnBySym[f->name];
    fnBySym[f->name] = f;
  }
  for (Generic* g : m.generics)
    for (Func* f = g->name < fnBySym.n ? fnBySym[g->name] : nullptr; f; f = f->nextSame)
      if (f->loc.file == g->loc.file || (f->pub && g->pub)) {
        errorAt(g->loc, "redefinition of '%s'", S(g->name));
        noteAt(f->loc, "the function is here");
        break;
      }
  // instances append functions and globals (vtables) while these run
  for (u32 k = 0; k < m.funcs.n; k++)
    signature(m.funcs[k]);
  checkOverloads();
  phase = 1;
  for (StructDecl* d : m.structs)
    if (d->ty)
      vtable(d);
  for (u32 k = 0; k < instStructs.n; k++)
    vtable(instStructs[k]);
  phase = 2;
  for (EnumDecl* d : m.enums)
    if (d->ty && !d->valued)
      enumValues(d);
  fn = nullptr;
  for (u32 k = 0; k < m.globals.n; k++)
    if (m.globals[k]->var)
      global(m.globals[k]->var);
  auto need = [&](Func* f) {
    bool imp = f->loc.file < srcFiles.n && srcFiles[f->loc.file].imported;
    return checkAll || !imp || f->used || (!program && f->pub) || f->name == symMain ||
           (tgt && tgt->argsFn && S(f->name) == std::string_view(tgt->argsFn)) ||
           (tgt && tgt->syscallFn && S(f->name) == std::string_view(tgt->syscallFn));
  };
  // in the order of the source first, then as they are used; bodies add more
  pending.clear();
  for (u32 head = 0, seen = 0;;) {
    for (; seen < m.funcs.n; seen++)
      if (!m.funcs[seen]->checked && need(m.funcs[seen]))
        pending.push(m.funcs[seen]);
    if (head == pending.n)
      break;
    Func* f = pending[head++];
    if (f->checked)
      continue;
    f->checked = true;
    curFile = f->loc.file;
    fn = f;
    depth = f->depth;
    u32 mark = errorCount();
    popScope(0);
    moved.clear();
    varDepth.clear();
    scopeDepth = 0;
    moveLocals.clear();
    defers.clear();
    for (Param& p : f->params) {
      pushScope(p.name, p.var);
      if (p.var && noCopy(p.var->ty)) {
        p.var->read = true;
        StructDecl* d = p.var->ty->plain()->sd;
        if (d && d->dtor) {
          if (!access(d, d->dtor->mpub))
            denied(p.loc, d, "destructor", d->name);
          use(d->dtor);
        }
      }
    }
    // the value ending the body of a function with a result is returned
    if (f->ret->kind != Type::Void && f->body->tail) {
      if (Type* t = valueOf(f->body, f->ret)) {
        Loc loc = tailLoc(f->body);
        same(loc, t, f->ret);
        if (noCopy(f->ret) && !bad(t) && !isMoveValStmt(f->body))
          copied(loc, f->ret);
        if (Var* lv = localAddrStmt(f->body))
          errorAt(loc, "address of local variable '%s' escapes function", S(lv->name));
      }
    } else {
      if (f->ret->kind != Type::Void)
        endsFunc(f->body);
      stmt(f->body);
    }
    for (Var* v : f->vars)
      if (f->inst)
        instVars.push(v);
      else
        unused(v);
    if (errorCount() == mark)
      desugarRaii(f);
    if (f->inst && errorCount() > mark)
      noteAt(f->instAt, "in '%s', made here", S(f->owner ? f->owner->name : f->name));
  }
  depth = 0;
  unusedInstVars();
  // pub functions are an interface; an object needs no main
  for (Func* f : m.funcs)
    if (!f->used && !f->pub && !f->inst && S(f->name)[0] != '_' &&
        !(f->loc.file < srcFiles.n && srcFiles[f->loc.file].imported))
      warnAt(W_UNUSED_FUNCTION, f->loc, "unused function '%s'", S(f->name));
  Func* mainFn = nullptr;
  for (Func* f = fnBySym[symMain]; f; f = f->nextSame)
    mainFn = f;
  if (!mainFn) {
    if (program)
      errorAt(noLoc, "no 'main' function");
    return;
  }
  // the process's argument count and vector, as C's main
  if (mainFn->params.n) {
    Type* argv = types.ptr(types.ptr(types.tu8));
    bool known = true, ok = mainFn->params.n == 2;
    for (Param& p : mainFn->params)
      known &= p.var && !bad(p.var->ty);
    ok = ok && known && mainFn->params[0].var->ty == types.tisize && mainFn->params[1].var->ty == argv;
    if (known && !ok)
      errorAt(mainFn->loc, "'main' takes no parameters or (isize argc, **u8 argv)");
    else if (ok && freestanding)
      errorAt(mainFn->loc, "'main' takes no parameters on a freestanding target, it has no command line");
  }
  if (mainFn->ret->kind != Type::Void && mainFn->ret != types.tisize && !bad(mainFn->ret))
    errorAt(mainFn->loc, "'main' returns nothing or isize, the exit status");
}

void Sema::pushScope(Sym nm, Var* v) {
  if (nm >= localHead.n) {
    u32 old = localHead.n;
    localHead.resize(nm + 1);
    for (u32 i = old; i < localHead.n; i++)
      localHead[i] = -1;
  }
  i32 idx = (i32)scope.n;
  scope.push(ScopeEnt{nm, v, localHead[nm]});
  localHead[nm] = idx;
}

void Sema::popScope(u32 mark) {
  while (scope.n > mark) {
    const ScopeEnt& e = scope.back();
    localHead[e.name] = e.prev;
    scope.pop();
  }
}

Sema::Sema(Module& mod) : m(mod) {
  symMain = strtab.intern("main");
  symThis = strtab.intern("this");
  symDiscard = strtab.intern("_");
  symBase = strtab.intern(".base");
  symVptr = strtab.intern(".vptr");
  symF128 = strtab.intern("f128");
  static const struct {
    std::string_view n;
    Type* Types::* t;
  } prims[] = {
      {"bool", &Types::tbool},
      {"i8", &Types::ti8},
      {"i16", &Types::ti16},
      {"i32", &Types::ti32},
      {"i64", &Types::ti64},
      {"u8", &Types::tu8},
      {"u16", &Types::tu16},
      {"u32", &Types::tu32},
      {"u64", &Types::tu64},
      {"isize", &Types::tisize},
      {"usize", &Types::tusize},
      {"f16", &Types::tf16},
      {"f32", &Types::tf32},
      {"f64", &Types::tf64},
  };
  Sym ps[countof(prims)];
  for (u32 k = 0; k < countof(prims); k++)
    ps[k] = strtab.intern(prims[k].n);
  primBySym.resize(strtab.size());
  for (u32 k = 0; k < countof(prims); k++)
    primBySym[ps[k]] = types.*(prims[k].t);
  static const char* const names[BI_COUNT] = {"", "syscall", "sqrt", "abs", "min", "max", "fma", "clz", "ctz", "popcount", "bswap", "bitrev", "umulh", "smulh", "clmul", "clmulh", "crc32", "crc32c", "prefetch", "fround", "bitcast", "build_error", "stack_pointer", "program_counter", "eh_frame", "register_stack", "frame_pointer", "atomic_add", "atomic_and", "atomic_or", "atomic_xor", "atomic_xchg", "atomic_cmpxchg", "", "", "", "atomic_fence", "", "", "", "atomic_load", "atomic_store", "", "", "", "", ""};
  for (u32 k = 0; k < BI_COUNT; k++)
    symBuiltin[k] = strtab.intern(names[k]);
  builtinBySym.assign(strtab.size(), 0);
  for (u32 k = 1; k < BI_COUNT; k++)
    if (*names[k])
      builtinBySym[symBuiltin[k]] = (u8)k;
}

Sema::Outside::Outside(Sema& x)
    : s(x), fn(x.fn), file(x.curFile), base(x.scopeBase), depth(x.depth), loops(x.loops), breaks(x.breaks),
      deferDepth(x.deferDepth), uneval(x.uneval), scopeDepth(x.scopeDepth), inAddrOf(x.inAddrOf), cfail(x.cfail) {
  for (u32 i = x.scope.n; i-- > 0;)
    x.localHead[x.scope[i].name] = x.scope[i].prev;
  scope = static_cast<Vec<ScopeEnt>&&>(x.scope);
  breakStack = static_cast<Vec<LoopState*>&&>(x.breakStack);
  moved = static_cast<VarStates&&>(x.moved);
  varDepth = static_cast<Vec<u16>&&>(x.varDepth);
  moveLocals = static_cast<Vec<u32>&&>(x.moveLocals);
  defers = static_cast<Vec<Stmt*>&&>(x.defers);
  x.scopeBase = 0;
  x.loops = 0;
  x.breaks = 0;
  x.deferDepth = 0;
  x.uneval = 0;
  x.scopeDepth = 0;
  x.inAddrOf = false;
  x.cfail = false;
  x.depth++;
}

Sema::Outside::~Outside() {
  s.popScope(0);
  s.fn = fn;
  s.curFile = file;
  s.scopeBase = base;
  s.depth = depth;
  s.loops = loops;
  s.breaks = breaks;
  s.deferDepth = deferDepth;
  s.uneval = uneval;
  s.scopeDepth = scopeDepth;
  s.inAddrOf = inAddrOf;
  s.cfail = cfail;
  s.scope = static_cast<Vec<ScopeEnt>&&>(scope);
  for (u32 i = 0; i < s.scope.n; i++)
    s.localHead[s.scope[i].name] = (i32)i;
  s.breakStack = static_cast<Vec<LoopState*>&&>(breakStack);
  s.moved = static_cast<VarStates&&>(moved);
  s.varDepth = static_cast<Vec<u16>&&>(varDepth);
  s.moveLocals = static_cast<Vec<u32>&&>(moveLocals);
  s.defers = static_cast<Vec<Stmt*>&&>(defers);
}

void sema(Module& m, u32 ptrBytes, u32 maxAlign, bool program, bool freestanding, const Target* tgt, bool checkAll) {
  types.init(ptrBytes, maxAlign);
  Sema s(m);
  s.program = program;
  s.freestanding = freestanding;
  s.checkAll = checkAll;
  s.tgt = tgt;
  s.run();
}
