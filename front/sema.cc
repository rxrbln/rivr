// rivr - name resolution and type checking of the core language
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "ast.h"
#include "fold.h"
#include <cfenv>
#include <charconv>
#include <cmath>
#include <string>

Types types;

u64 Type::size() const {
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
  switch (kind) {
  case Array: return elem->align();
  case Struct: return sd->align;
  case Void:
  case Error: return 1;
  default: return types.maxAlign && size() > types.maxAlign ? types.maxAlign : (u32)size();
  }
}

void Types::init(u32 pb, u32 ma) {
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
  tf128 = mkFloat((u8)128);
}

Type* Types::ptr(Type* e) {
  if (e->isErr())
    return e;
  if (!e->ptrTo) {
    Type* t = A.make<Type>();
    t->kind = Type::Ptr;
    t->elem = e;
    e->ptrTo = t;
  }
  return e->ptrTo;
}

// a volatile array is an array of volatile elements
Type* Types::volat(Type* t) {
  if (t->vol || t->isErr() || t->kind == Type::Void)
    return t;
  if (t->kind == Type::Array)
    return array(volat(t->elem), t->len);
  if (!t->volTo) {
    Type* q = A.make<Type>();
    q->kind = t->kind;
    q->bits = t->bits;
    q->sign = t->sign;
    q->elem = t->elem;
    q->len = t->len;
    q->sd = t->sd;
    q->ed = t->ed;
    for (Type* p : t->params)
      q->params.push(p);
    q->vol = true;
    q->base = t;
    t->volTo = q;
  }
  return t->volTo;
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

Type* Types::fn(Type* ret, const Vec<Type*>& ps) {
  for (Type* f : fns) {
    bool same = f->elem == ret && f->params.n == ps.n;
    for (u32 k = 0; same && k < ps.n; k++)
      same = f->params[k] == ps[k];
    if (same)
      return f;
  }
  Type* t = A.make<Type>();
  t->kind = Type::Fn;
  t->elem = ret;
  for (Type* p : ps)
    t->params.push(p);
  fns.push(t);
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
  std::string name = "(";
  u64 off = 0;
  for (u32 k = 0; k < rs.n; k++) {
    Field f;
    f.name = strtab.intern(std::to_string(k).c_str());
    f.ty = rs[k];
    f.off = alignUp(off, rs[k]->align());
    off = f.off + rs[k]->size();
    if (rs[k]->align() > d->align)
      d->align = rs[k]->align();
    fs.push(f);
    name += std::string(k ? ", " : "") + typeName(rs[k]);
  }
  d->fields = A.slice(fs);
  d->size = alignUp(off, d->align);
  d->state = 2;
  d->multi = true;
  d->name = strtab.intern((name + ")").c_str());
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
  for (Type* a : e->arrays)
    if (a->len == n)
      return a;
  Type* t = A.make<Type>();
  t->kind = Type::Array;
  t->elem = e;
  t->len = n;
  e->arrays.push(t);
  return t;
}

static void typeStr(Type* t, std::string& s) {
  if (t->vol)
    s += "volatile ";
  switch (t->kind) {
  case Type::Void: s += "void"; break;
  case Type::Error: s += "<error>"; break;
  case Type::Bool: s += "bool"; break;
  case Type::Int:
    if (t->ed)
      s += S(t->ed->name);
    else
      s += (t->sign ? "i" : "u") + (t->word ? std::string("size") : std::to_string(t->bits));
    break;
  case Type::Float: s += "f" + std::to_string(t->bits); break;
  case Type::Struct: s += S(t->sd->name); break;
  case Type::Ptr:
    s += '*';
    typeStr(t->elem, s);
    break;
  case Type::Fn:
    s += "fn";
    if (t->elem->kind != Type::Void) {
      s += ' ';
      typeStr(t->elem, s);
    }
    for (u32 j = 0; j < t->params.n; j++) {
      s += j ? ", " : "(";
      typeStr(t->params[j], s);
    }
    s += t->params.n ? ")" : "()";
    break;
  case Type::Array:
    s += "[" + std::to_string(t->len) + "]";
    typeStr(t->elem, s);
    break;
  }
}

// valid until as many later calls as one message may name types
const char* typeName(Type* t) {
  static std::string names[4];
  static u32 k = 0;
  std::string& s = names[k++ % countof(names)];
  s.clear();
  typeStr(t, s);
  return s.c_str();
}

// Errors do not stop checking: a failed expression gets the error type,
// which is compatible with everything and suppresses follow-on errors.
struct Sema {
  Module& m;
  Vec<Func*> fnBySym;
  Vec<StructDecl*> structBySym;
  Vec<EnumDecl*> enumBySym;
  Vec<Generic*> genBySym;
  Vec<StructDecl*> instStructs;  // instances of generic structs
  u8 phase = 0;                  // 1: signatures resolved, 2: vtables built
  u32 depth = 0;                 // instances within instances being made
  Func* fn = nullptr;
  struct ScopeEnt {
    Sym name;
    Var* var;
  };
  Vec<ScopeEnt> scope;
  int loops = 0, breaks = 0;  // enclosing loops, and loops and switches
  int deferDepth = 0;         // within deferred statements
  Vec<Stmt*> loopStmts;       // the enclosing loops, innermost last
  Sym symSyscall, symMain, symThis, symBase, symVptr, symDiscard, symF128;
  Vec<Type*> primBySym;
  bool program = true;
  bool freestanding = false;

  Sym symBuiltin[BI_COUNT];
  Sema(Module& mod) : m(mod) {
    symSyscall = strtab.intern("syscall");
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
    static const char* const names[BI_COUNT] = {"", "syscall", "sqrt", "abs", "min", "max", "fma", "clz", "fround", "bitcast", "build_error", "stack_pointer", "program_counter", "eh_frame", "register_stack"};
    for (u32 k = 0; k < BI_COUNT; k++)
      symBuiltin[k] = strtab.intern(names[k]);
  }

  static bool bad(Type* t) { return t->isErr(); }
  // names are file-local unless pub: the declaration of s in curFile, else
  // the pub one
  u32 curFile = 0;
  template <class T>
  T* visible(Vec<T*>& by, Sym s) {
    T* p = nullptr;
    for (T* x = s < by.n ? by[s] : nullptr; x; x = x->nextSame) {
      if (x->loc.file == curFile)
        return x;
      if (x->pub)
        p = x;
    }
    return p;
  }
  // adds x to the declarations of its name, null or the one it clashes
  // with: of the same file, or both pub
  template <class T>
  T* declare(Vec<T*>& by, Sym s, T* x) {
    for (T* p = by[s]; p; p = p->nextSame)
      if (p->loc.file == x->loc.file || (p->pub && x->pub))
        return p;
    x->nextSame = by[s];
    by[s] = x;
    return nullptr;
  }
  template <class T>
  void redefined(T* x, T* prev, const char* what) {
    if (what)
      errorAt(x->loc, "redefinition of %s '%s'", what, S(x->name));
    else
      errorAt(x->loc, "redefinition of '%s'", S(x->name));
    noteAt(prev->loc, prev->loc.file == x->loc.file ? "previous definition is here" : "the other pub definition is here");
  }
  struct FileScope {
    u32& f;
    u32 saved;
    FileScope(u32& cf, u32 file) : f(cf), saved(cf) { cf = file; }
    ~FileScope() { f = saved; }
  };
  Func* findFn(Sym s) { return visible(fnBySym, s); }
  // a function or generic function of the name (before builtins)
  bool defined(Sym s) {
    if (findFn(s))
      return true;
    Generic* g = visible(genBySym, s);
    return g && !g->isStruct;
  }
  Vec<Var*> globalBySym;
  // module-level checks (lazy globals, enum values) see no locals below it
  u32 scopeBase = 0;
  Var* lookupLocal(Sym s) {
    for (u32 i = scope.n; i-- > scopeBase;)
      if (scope[i].name == s)
        return scope[i].var;
    return nullptr;
  }
  Var* lookup(Sym s) {
    for (u32 i = scope.n; i-- > scopeBase;)
      if (scope[i].name == s)
        return scope[i].var;
    Var* g = visible(globalBySym, s);
    if (g)
      global(g);
    return g;
  }

  // a module variable, checked on first use: constant initializers may use
  // others; its own address only with a declared type
  void global(Var* v) {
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
    Type* t = s->te ? resolve(s->te) : nullptr;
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

  // --- constant expressions ---
  // a value of its expression's type: integers wrapped to their width (signed
  // ones sign extended), floats as their bits, bools 0 or 1; or an address
  // constant of global g, function f or string str (neither), plus v bytes
  struct CVal {
    u64 v = 0;
    bool addr = false;
    Var* g = nullptr;
    Func* f = nullptr;
    Sym str = 0;
  };
  bool cfail = false;  // an error was reported while evaluating
  bool cerror(Loc l, const char* msg) {
    errorAt(l, "%s in a constant expression", msg);
    cfail = true;
    return false;
  }
  static u64 wrap(u64 v, Type* t) {
    if (t->kind == Type::Bool)
      return v != 0;
    u32 w = t->kind == Type::Ptr || t->kind == Type::Fn ? types.ptrBytes * 8 : t->isInt() ? t->bits
                                                                                          : 64;
    if (w >= 64)
      return v;
    u32 sh = 64 - w;
    return t->sign && t->isInt() ? (u64)((i64)(v << sh) >> sh) : (v << sh) >> sh;
  }
  static double fval(u64 v, Type* t) {
    if (t->bits == 16)
      return decodeFloat(IT_F16, (i64)v);
    if (t->bits == 32) {
      float f;
      u32 u = (u32)v;
      memcpy(&f, &u, 4);
      return f;
    }
    double d;
    memcpy(&d, &v, 8);
    return d;
  }
  // a double rounded to t, exact for f64
  static u64 fbits(double d, Type* t) {
    if (t->bits == 16)
      return (u64)encodeFloat(IT_F16, d);
    if (t->bits == 32) {
      float f = (float)d;
      u32 u;
      memcpy(&u, &f, 4);
      return u;
    }
    u64 u;
    memcpy(&u, &d, 8);
    return u;
  }
  bool eval(Expr* e, CVal& c) {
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
  bool place(Expr* p, CVal& c) {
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
  bool binaryConst(Expr* e, Type* t, CVal& c) {
    CVal a, b;
    if (!eval(e->a, a) || !eval(e->b, b) || a.addr || b.addr)
      return false;
    Type* ot = e->a->ty->plain();
    Tok op = e->op;
    if (op == T_ANDAND || op == T_OROR) {
      c.v = op == T_ANDAND ? a.v && b.v : a.v || b.v;
      return true;
    }
    if (op == T_EQ || op == T_NE || op == T_LT || op == T_LE || op == T_GT || op == T_GE) {
      int r;  // -1, 0, 1, 2 unordered
      if (ot->isFloat()) {
        double x = fval(a.v, ot), y = fval(b.v, ot);
        r = x < y ? -1 : x > y ? 1
                     : x == y  ? 0
                               : 2;
      } else if (ot->isInt() || ot->kind == Type::Bool) {
        r = a.v == b.v ? 0 : (ot->sign ? (i64)a.v < (i64)b.v : a.v < b.v) ? -1
                                                                          : 1;
      } else {
        return false;
      }
      c.v = op == T_EQ ? r == 0 : op == T_NE ? r != 0
                              : op == T_LT   ? r == -1
                              : op == T_LE   ? r == -1 || r == 0
                              : op == T_GT   ? r == 1
                                             : r == 1 || r == 0;
      return true;
    }
    // f32 operations in float precision, f16 rounded once more (exact)
    if (t->isFloat()) {
      if (t->bits <= 32) {
        float x = (float)fval(a.v, t), y = (float)fval(b.v, t);
        c.v = fbits(op == T_PLUS ? x + y : op == T_MINUS ? x - y
                                       : op == T_STAR    ? x * y
                                                         : x / y,
                    t);
      } else {
        double x = fval(a.v, t), y = fval(b.v, t);
        c.v = fbits(op == T_PLUS ? x + y : op == T_MINUS ? x - y
                                       : op == T_STAR    ? x * y
                                                         : x / y,
                    t);
      }
      return true;
    }
    if (!t->isInt())
      return false;
    u32 w = t->bits;
    switch (op) {
    case T_PLUS: c.v = wrap(a.v + b.v, t); return true;
    case T_MINUS: c.v = wrap(a.v - b.v, t); return true;
    case T_STAR: c.v = wrap(a.v * b.v, t); return true;
    case T_AMP: c.v = a.v & b.v; return true;
    case T_PIPE: c.v = a.v | b.v; return true;
    case T_CARET: c.v = a.v ^ b.v; return true;
    // division by zero and the overflowing division trap or differ by target
    case T_SLASH:
    case T_PERCENT: {
      if (!b.v)
        return cerror(e->b->loc, "division by zero");
      if (!t->sign) {
        c.v = op == T_SLASH ? a.v / b.v : a.v % b.v;
        return true;
      }
      i64 x = (i64)a.v, y = (i64)b.v;
      if (y == -1 && x == (i64)wrap(1ull << (w - 1), t))
        return cerror(e->loc, "overflow of a division");
      c.v = wrap(op == T_SLASH ? (u64)(x / y) : (u64)(x % y), t);
      return true;
    }
    // shift counts beyond the width differ by target
    case T_SHL:
    case T_SHR:
      if ((e->b->ty->sign && (i64)b.v < 0) || b.v >= w)
        return cerror(e->b->loc, "shift count out of range");
      c.v = op == T_SHL ? wrap(a.v << b.v, t) : t->sign ? (u64)((i64)a.v >> b.v)
                                                        : a.v >> b.v;
      return true;
    // the count modulo the width, negative ones rotate the other way
    case T_ROTL:
    case T_ROTR: {
      u64 m = w == 64 ? ~0ull : (1ull << w) - 1, x = a.v & m;
      u32 s = (u32)b.v & (w - 1);
      if (op == T_ROTR)
        s = (w - s) & (w - 1);
      c.v = wrap(s ? ((x << s) | (x >> (w - s))) & m : x, t);
      return true;
    }
    default: return false;
    }
  }
  bool castConst(Expr* e, Type* to, CVal& c) {
    if (!eval(e->a, c))
      return false;
    Type* from = e->a->ty->plain();
    if (c.addr)
      return to->kind == Type::Ptr || to->kind == Type::Fn || to->isInt();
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
      if (!(to->sign ? d >= -lim && d < lim : d > -1.0 && d < lim)) {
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
  static void fold(Expr* e, const CVal& c) {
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
  // a global's initializer: constant expressions, folded; not reported
  // again after errors since mark
  void constInit(Expr* e, u32 mark) {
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
  Type* init(Expr* e, Type* t) {
    if (e->k == EK::ArrayLit)
      return expr(e, t);
    if (t && t->kind == Type::Array) {
      errorAt(e->loc, "an array is initialized by an array literal");
      return types.terr;
    }
    return value(e, t);
  }

  // the type named s, null if s names none
  Type* named(Sym s) {
    if (s < primBySym.n && primBySym[s])
      return primBySym[s];
    if (StructDecl* d = visible(structBySym, s))
      return d->ty;
    if (EnumDecl* d = visible(enumBySym, s))
      return d->ty;
    return nullptr;
  }
  Type* resolve(TypeExpr* te) {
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
      Type* e = resolve(te->elem);
      if (bad(e))
        return e;
      if (!arrayLen(te))
        return types.terr;
      if (te->len > (1ull << 30) || e->size() * te->len > (1ull << 30)) {
        errorAt(te->loc, "array too large");
        return types.terr;
      }
      return types.array(e, te->len);
    }
    }
    return types.terr;
  }

  // a name in e of a variable without a constant value
  static Expr* varIn(Expr* e) {
    if (!e)
      return nullptr;
    if (e->k == EK::Name)
      return e->var && !e->var->value ? e : nullptr;
    if (e->k != EK::Unary && e->k != EK::Binary && e->k != EK::Cast)
      return nullptr;
    Expr* v = varIn(e->a);
    return v ? v : varIn(e->b);
  }
  // the length of an array type: a positive integer constant, evaluated once
  bool arrayLen(TypeExpr* te) {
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
  static bool convertible(Type* got, Type* want) {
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
  bool same(Loc l, Type* got, Type* want) {
    if (bad(got) || bad(want) || convertible(got, want))
      return true;
    errorAt(l, "mismatched types: expected '%s', found '%s'", typeName(want), typeName(got));
    return false;
  }
  static bool isFlags(Type* t) { return t->ed && t->ed->flags; }
  static bool bitOp(Tok op) { return op == T_PIPE || op == T_AMP || op == T_CARET; }
  // a condition: a bool, or a flags enum value as 'e != 0'
  void cond(Expr* e) {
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

  // float literal of type t: the bit pattern of the correctly rounded value
  bool floatBits(std::string_view text, bool neg, Type* t, u64& out) {
    const char *b = text.data(), *end = b + text.size();
    if (t->bits == 32) {
      float f = 0;
      auto r = std::from_chars(b, end, f);
      if (r.ec == std::errc::result_out_of_range)
        return false;
      if (neg)
        f = -f;
      u32 u;
      memcpy(&u, &f, 4);
      out = u;
    } else {
      double d = 0;
      auto r = std::from_chars(b, end, d);
      if (r.ec == std::errc::result_out_of_range && t->bits != 16)
        return false;
      if (t->bits == 16)
        d = halfMidpoint(text, d);
      if (neg)
        d = -d;
      if (t->bits == 16)
        out = (u64)encodeFloat(IT_F16, d);
      else
        memcpy(&out, &d, 8);
    }
    return true;
  }
  // f16 through double rounds twice: a d on a midpoint of f16 values
  // becomes the decimal's rounding down or up, the side it lies on
  static double halfMidpoint(std::string_view text, double d) {
    int e;
    frexp(d, &e);
    double ulp = ldexp(1.0, e - 11 < -24 ? -24 : e - 11);
    if (!(d < 65536.0) || fmod(d, ulp) != ulp / 2)
      return d;
    std::string z(text);
    std::fesetround(FE_DOWNWARD);
    double lo = strtod(z.c_str(), nullptr);
    std::fesetround(FE_UPWARD);
    double hi = strtod(z.c_str(), nullptr);
    std::fesetround(FE_TONEAREST);
    return lo < d ? lo : hi > d ? hi
                                : d;
  }

  Type* floatLitType(Expr* e, Type* ex) {
    Type* t = ex && ex->isFloat() ? ex : types.tf64;
    if (!floatBits(S(e->sym), e->neg, t, e->ival))
      errorAt(e->loc, "floating-point literal out of range for '%s'", typeName(t));
    return t;
  }

  // an integer literal in float context becomes a float literal, if exact
  Type* intToFloatLit(Expr* e, Type* t) {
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
  static bool varPath(Expr* e) {
    while (e->k == EK::Field || e->k == EK::Index)
      e = e->a;
    return e->k == EK::Name;
  }
  Type* litType(Expr* e, Type* ex) {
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

  // untyped literal expression, adopts the type of its context
  static bool isLit(Expr* e) {
    switch (e->k) {
    case EK::Int:
    case EK::Float:
    case EK::SizeOf:
    case EK::Null: return true;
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
  static bool isZero(Expr* e) { return e->k == EK::Int && e->ival == 0; }
  // a literal expression containing a float literal defaults to f64
  static bool hasFloatLit(Expr* e) {
    if (e->k == EK::Float)
      return true;
    return (e->k == EK::Unary || e->k == EK::Binary) && (hasFloatLit(e->a) || (e->b && hasFloatLit(e->b)));
  }

  // the value read from a volatile place is not volatile
  Type* value(Expr* e, Type* ex) {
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

  bool isPlace(Expr* e) { return e->k == EK::Name || e->k == EK::Index || e->k == EK::Deref || e->k == EK::Field; }

  // C layout of a struct, its by-value field types laid out first
  void complete(Type* t) {
    while (t->kind == Type::Array)
      t = t->elem;
    if (t->kind == Type::Struct)
      layout(t->sd);
  }
  void layout(StructDecl* d) {
    if (d->state == 2)
      return;
    FileScope fs(curFile, d->loc.file);
    if (d->state == 1) {
      errorAt(d->loc, "%s '%s' contains itself", d->what(), S(d->name));
      return;
    }
    d->state = 1;
    u64 off = 0;
    for (u32 k = 0; k < d->fields.n; k++) {
      Field& f = d->fields[k];
      for (u32 j = 0; j < k; j++)
        if (d->fields[j].name == f.name)
          errorAt(f.loc, "duplicate field '%s'", S(f.name));
      f.ty = resolve(f.te);
      complete(f.ty);
      u32 al = f.ty->align();
      if (al > d->align)
        d->align = al;
      f.off = d->isUnion ? 0 : alignUp(off, al);
      if (f.off + f.ty->size() > off)
        off = f.off + f.ty->size();
    }
    d->size = alignUp(off, d->align);
    d->state = 2;
  }
  // Enum.Item becomes an integer literal of the enum type
  Type* enumItem(Expr* e, EnumDecl* d) {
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
  void enumType(EnumDecl* d) {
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
  void enumValues(EnumDecl* d) {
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
    for (u32 k = 0; k < d->items.n; k++) {
      EnumItem& it = d->items[k];
      for (u32 j = 0; j < k; j++)
        if (d->items[j].name == it.name)
          errorAt(it.loc, "duplicate item '%s'", S(it.name));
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
      }
      it.v = next;
      it.done = true;
      bool fits = b->sign ? (b->bits >= 64 || (next >= -(1ll << (b->bits - 1)) && next < (1ll << (b->bits - 1))))
                          : (next >= 0 || (wide && uv)) && (b->bits >= 64 || (u64)next >> b->bits == 0);
      if (past)
        errorAt(it.loc, "item '%s' after the largest '%c%u' does not fit", S(it.name), b->sign ? 'i' : 'u', b->bits);
      else if (!fits)
        errorAt(it.loc, "item '%s' = %lld does not fit '%c%u'", S(it.name), (long long)next, b->sign ? 'i' : 'u', b->bits);
      // the next value in 64 bits, a wide base's past the top bit as u64
      past = wide ? (u64)next == ~0ull : next == INT64_MAX;
      uv |= wide && next == INT64_MAX;
      next = (i64)((u64)next + 1);
    }
    fn = outer;
    scopeBase = base;
  }

  // the field of e (struct or pointer to struct of type bt), e->ival its offset
  Type* field(Expr* e, Type* bt) {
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
  Type* structLit(Expr* e, Type* ex) {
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
    vals.resize(fs.n);
    vals.fill(nullptr);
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

  // --- the struct overlay: member functions, constructors, destructors ---
  Expr* mkExpr(EK k, Loc l) {
    Expr* e = m.A.make<Expr>();
    e->k = k;
    e->loc = l;
    return e;
  }
  static Field* fieldOf(StructDecl* d, Sym s) {
    for (Field& f : d->fields)
      if (f.name == s)
        return &f;
    return nullptr;
  }
  // a member function of d or, unless d hides it, of its bases
  static Func* memberFn(StructDecl* d, Sym s) {
    for (; d; d = d->base)
      for (Func* f : d->funcs)
        if ((f->member == MK_METHOD || f->member == MK_STATIC) && f->mname == s)
          return f;
    return nullptr;
  }
  static Field* fieldIn(StructDecl* d, Sym s) {
    for (; d; d = d->base)
      if (Field* f = fieldOf(d, s))
        return f;
    return nullptr;
  }
  static bool derives(StructDecl* d, StructDecl* b) {
    for (; d; d = d->base)
      if (d == b)
        return true;
    return false;
  }
  // virtual member functions, its own or of a base
  bool polymorphic(StructDecl* d) {
    if (d->poly >= 2)
      return d->poly == 2;
    if (d->poly == 1)
      return false;
    d->poly = 1;
    bool any = d->base && polymorphic(d->base);
    for (Func* f : d->funcs)
      any |= f->isVirtual;
    d->poly = any ? 2 : 3;
    return any;
  }
  TypeExpr* namedTe(Sym n, Loc l) {
    TypeExpr* t = m.A.make<TypeExpr>();
    t->loc = l;
    t->name = n;
    return t;
  }
  TypeExpr* ptrTe(TypeExpr* e, Loc l) {
    TypeExpr* t = m.A.make<TypeExpr>();
    t->k = TypeExpr::Ptr;
    t->loc = l;
    t->elem = e;
    return t;
  }
  // the base and the vtable pointer as hidden first fields
  void hierarchy(StructDecl* d) {
    FileScope fs(curFile, d->loc.file);
    if (d->baseName) {
      StructDecl* b = visible(structBySym, d->baseName);
      if (!b)
        errorAt(d->baseLoc, "unknown base struct '%s'", S(d->baseName));
      else if (b->isUnion || d->isUnion)
        errorAt(d->baseLoc, "unions have no bases and are none");
      else if (derives(b, d))
        errorAt(d->baseLoc, "'%s' derives from itself", S(d->name));
      else
        d->base = b;
    }
  }
  void hiddenFields(StructDecl* d) {
    Vec<Field> fs;
    if (d->base) {
      Field f;
      f.name = symBase;
      f.loc = d->baseLoc;
      f.te = namedTe(d->base->name, d->baseLoc);
      fs.push(f);
    }
    if (polymorphic(d) && !(d->base && polymorphic(d->base))) {
      Field f;
      f.name = symVptr;
      f.loc = d->loc;
      f.te = ptrTe(ptrTe(namedTe(strtab.intern("u8"), d->loc), d->loc), d->loc);
      fs.push(f);
    }
    if (!fs.n)
      return;
    for (Field& f : d->fields) {
      for (StructDecl* b = d->base; b; b = b->base)
        if (fieldOf(b, f.name))
          errorAt(f.loc, "field '%s' hides a field of '%s'", S(f.name), S(b->name));
      fs.push(f);
    }
    d->fields = m.A.slice(fs);
  }
  // the vtable: the base's entries, overridden by member functions of the
  // same name (and signature), then the new virtual ones; a read-only
  // global of their addresses
  void vtable(StructDecl* d) {
    if (d->vtable && d->vtable->state == 2)
      return;
    if (d->base)
      vtable(d->base);
    if (!polymorphic(d))
      return;
    FileScope fs(curFile, d->loc.file);
    if (d->base && polymorphic(d->base))
      for (Func* f : d->base->slots)
        d->slots.push(f);
    for (Func* f : d->funcs) {
      if (f->member != MK_METHOD)
        continue;
      bool over = false;
      for (u32 k = 0; k < d->slots.n && !over; k++) {
        Func* b = d->slots[k];
        if (b->mname != f->mname || b->owner == d)
          continue;
        over = true;
        bool same = b->params.n == f->params.n && b->ret == f->ret;
        for (u32 j = 1; same && j < f->params.n; j++)
          same = b->params[j].var->ty->plain() == f->params[j].var->ty->plain();
        if (!same) {
          errorAt(f->loc, "'%s' overrides '%s' with another signature", S(f->name), S(b->name));
          noteAt(b->loc, "the virtual member function is here");
        }
        f->isVirtual = true;
        f->slot = k;
        d->slots[k] = f;
      }
      if (!over && f->isVirtual) {
        f->slot = d->slots.n;
        d->slots.push(f);
      }
    }
    Var* v = d->vtable;
    Type* pu8 = types.ptr(types.tu8);
    v->ty = types.array(pu8, d->slots.n);
    Expr* lit = mkExpr(EK::ArrayLit, d->loc);
    Vec<Expr*> es;
    for (Func* f : d->slots) {
      Expr* a = mkExpr(EK::Addr, d->loc);
      a->fn = f;
      a->ty = pu8;
      f->used = true;
      es.push(a);
    }
    lit->args = m.A.slice(es);
    lit->ty = v->ty;
    Stmt* s = mkStmt(SK::Let, d->loc);
    s->name = v->name;
    s->var = v;
    s->e = lit;
    m.globals.push(s);
    v->state = 2;
  }
  static bool hasCtors(StructDecl* d) {
    for (Func* f : d->funcs)
      if (f->member == MK_CTOR)
        return true;
    return false;
  }
  static Func* ctorFor(StructDecl* d, u32 nargs) {
    for (Func* f : d->funcs)
      if (f->member == MK_CTOR && f->params.n == nargs + 1)
        return f;
    return nullptr;
  }
  // private members are for the struct's own member functions
  bool access(StructDecl* d, bool pub) { return pub || (fn && fn->owner == d); }
  void denied(Loc l, StructDecl* d, const char* what, Sym name) {
    errorAt(l, "%s '%s' of '%s' is private", what, S(name), S(d->name));
  }
  // a struct with a destructor, its own or of a member, cannot be copied
  bool needsDtor(StructDecl* d) {
    if (d->life >= 2)
      return d->life == 2;
    if (d->life == 1)
      return false;
    d->life = 1;
    bool any = d->dtor;
    for (Field& f : d->fields) {
      Type* t = f.ty ? f.ty->plain() : nullptr;
      while (t && t->kind == Type::Array)
        t = t->elem->plain();
      if (t && t->kind == Type::Struct && needsDtor(t->sd))
        any = true;
    }
    d->life = any ? 2 : 3;
    return any;
  }
  bool noCopy(Type* t) {
    t = t->plain();
    return t->kind == Type::Struct && needsDtor(t->sd);
  }
  void copied(Loc l, Type* t) { errorAt(l, "'%s' has a destructor and cannot be copied, pass a pointer", typeName(t)); }
  // a call whose function is known, its arguments from 'from' on unchecked
  Type* resolvedCall(Expr* e, u32 from) {
    Func* f = e->fn;
    if (f != fn)
      f->used = true;
    u32 self = f->member && f->member != MK_STATIC ? 1 : 0;
    if (e->args.n != f->params.n) {
      const char* nm = f->member ? S(f->mname) : S(f->name);
      errorAt(e->loc, "'%s' takes %u argument%s, %u given", nm, f->params.n - self, f->params.n - self == 1 ? "" : "s",
              e->args.n - self);
      noteAt(f->loc, "'%s' declared here", nm);
    }
    for (u32 k = from; k < e->args.n; k++) {
      if (k >= f->params.n) {
        expr(e->args[k], nullptr);
        continue;
      }
      Type* pt = f->params[k].var ? f->params[k].var->ty : types.terr;
      same(e->args[k]->loc, value(e->args[k], pt), pt);
    }
    return f->ret;
  }
  // x.f(args) with f a member function of x's struct (x a value or a
  // pointer): f(&x, args); Struct.f(args) of a static one
  Type* memberCall(Expr* e) {
    Expr *fe = e->a, *b = fe->a;
    if (b->k == EK::Name && b->targs.n) {
      StructDecl* d = instStruct(b->sym, b->targs, b->loc);
      if (!d) {
        for (Expr* a : e->args)
          expr(a, nullptr);
        return types.terr;
      }
      b->targs = Slice<TypeExpr*>();
      b->sym = d->name;
    }
    if (b->k == EK::Name && b->sym != symThis && !lookup(b->sym))
      if (StructDecl* d = visible(structBySym, b->sym)) {
        Func* f = memberFn(d, fe->sym);
        // Base.f(args) in a member function of a derived struct: Base's f
        // for this, not dispatched
        if (f && f->member == MK_METHOD && fn && fn->owner && fn->member != MK_STATIC && derives(fn->owner, d)) {
          if (!access(f->owner, f->mpub))
            denied(fe->loc, f->owner, "member function", fe->sym);
          Vec<Expr*> args;
          Expr* t = mkExpr(EK::Name, fe->loc);
          t->sym = symThis;
          args.push(t);
          for (Expr* a : e->args)
            args.push(a);
          e->args = m.A.slice(args);
          e->a = nullptr;
          e->fn = f;
          return resolvedCall(e, 0);
        }
        if (!f || f->member != MK_STATIC) {
          errorAt(fe->loc, "'%s' has no static member function '%s'", S(d->name), S(fe->sym));
          for (Expr* a : e->args)
            expr(a, nullptr);
          return types.terr;
        }
        if (!access(d, f->mpub))
          denied(fe->loc, d, "member function", fe->sym);
        e->a = nullptr;
        e->fn = f;
        return resolvedCall(e, 0);
      }
    Type* bt = expr(b, nullptr);
    Type* st = bt->kind == Type::Ptr ? bt->elem->plain() : bt->plain();
    Func* f = st->kind == Type::Struct ? memberFn(st->sd, fe->sym) : nullptr;
    // a field of a function type is called through
    if (!f) {
      fe->ty = field(fe, bt);
      return callThrough(e, bad(fe->ty) ? fe->ty : fe->ty->plain());
    }
    if (!access(f->owner, f->mpub))
      denied(fe->loc, f->owner, "member function", fe->sym);
    // through a pointer a virtual one is called through the vtable:
    // ((fn) p.vptr[slot])(p, args); on an object its own (its type known)
    if (f->isVirtual && bt->kind == Type::Ptr)
      return virtualCall(e, b, bt, f);
    Vec<Expr*> args;
    if (f->member != MK_STATIC) {
      Expr* self = b;
      if (bt->kind != Type::Ptr) {
        if (!isPlace(b))
          errorAt(b->loc, "member function call on a temporary, store it in a variable first");
        else if (b->k == EK::Name && b->var)
          b->var->mem = true;
        self = mkExpr(EK::AddrOf, b->loc);
        self->a = b;
        self->ty = types.ptr(bt);
      }
      args.push(self);
    }
    for (Expr* a : e->args)
      args.push(a);
    e->args = m.A.slice(args);
    e->a = nullptr;
    e->fn = f;
    return resolvedCall(e, f->member != MK_STATIC ? 1 : 0);
  }
  // evaluated twice without a difference: no calls
  static bool pure(Expr* x) {
    switch (x->k) {
    case EK::Name:
    case EK::Int:
    case EK::Null:
    case EK::Addr: return true;
    case EK::Field:
    case EK::Deref:
    case EK::AddrOf:
    case EK::Cast: return pure(x->a);
    case EK::Index:
    case EK::Binary: return pure(x->a) && pure(x->b);
    default: return false;
    }
  }
  // the object is read for its vtable and passed as this
  Type* virtualCall(Expr* e, Expr* b, Type* bt, Func* f) {
    if (!pure(b)) {
      errorAt(e->loc, "a virtual call needs its object in a variable, a field or an element");
      for (Expr* a : e->args)
        expr(a, nullptr);
      return f->ret;
    }
    Expr* vp = mkExpr(EK::Field, e->loc);
    vp->a = b;
    vp->sym = symVptr;
    vp->ty = field(vp, bt);
    Expr* k = mkExpr(EK::Int, e->loc);
    k->ival = f->slot;
    k->ty = types.ti64;
    Expr* ix = mkExpr(EK::Index, e->loc);
    ix->a = vp;
    ix->b = k;
    ix->ty = types.ptr(types.tu8);
    Expr* c = mkExpr(EK::Cast, e->loc);
    c->a = ix;
    c->ty = f->ty;
    Vec<Expr*> args;
    args.push(b);
    for (Expr* a : e->args)
      args.push(a);
    if (args.n != f->params.n) {
      errorAt(e->loc, "'%s' takes %u argument%s, %u given", S(f->mname), f->params.n - 1, f->params.n == 2 ? "" : "s", args.n - 1);
      noteAt(f->loc, "'%s' declared here", S(f->mname));
    }
    for (u32 j = 1; j < args.n; j++) {
      if (j >= f->params.n) {
        expr(args[j], nullptr);
        continue;
      }
      Type* pt = f->params[j].var->ty;
      same(args[j]->loc, value(args[j], pt), pt);
    }
    e->args = m.A.slice(args);
    e->a = c;
    e->fn = nullptr;
    return f->ret;
  }

  // in a member function, a name not declared locally may be a field:
  // this.name; 1 when rewritten, 2 when reported
  int implicitField(Expr* e) {
    if (!fn || !fn->owner || lookupLocal(e->sym) || !fieldIn(fn->owner, e->sym))
      return 0;
    if (fn->member == MK_STATIC) {
      errorAt(e->loc, "field '%s' used in the static member function '%s'", S(e->sym), S(fn->mname));
      return 2;
    }
    Expr* t = mkExpr(EK::Name, e->loc);
    t->sym = symThis;
    e->k = EK::Field;
    e->a = t;
    return 1;
  }
  Expr* mkCall(Func* f, Expr* self, Loc l) {
    Expr* c = mkExpr(EK::Call, l);
    c->fn = f;
    Vec<Expr*> args;
    args.push(self);
    c->args = m.A.slice(args);
    return c;
  }
  Expr* addrOfField(Sym field, Loc l) {
    Expr* t = mkExpr(EK::Name, l);
    t->sym = symThis;
    Expr* fe = mkExpr(EK::Field, l);
    fe->a = t;
    fe->sym = field;
    Expr* a = mkExpr(EK::AddrOf, l);
    a->a = fe;
    return a;
  }
  Stmt* mkStmt(SK k, Loc l) {
    Stmt* s = m.A.make<Stmt>();
    s->k = k;
    s->loc = l;
    return s;
  }
  Stmt* mkBlock(Vec<Stmt*>& v, Loc l) {
    Stmt* b = mkStmt(SK::Block, l);
    b->body = m.A.slice(v);
    return b;
  }
  Func* implicitMember(StructDecl* d, u8 kind) {
    Func* f = m.A.make<Func>();
    f->owner = d;
    f->member = kind;
    f->mname = d->name;
    f->mpub = true;  // implicit members are public
    f->loc = d->loc;
    f->used = true;
    std::string n = std::string(S(d->name)) + (kind == MK_DTOR ? ".~" + std::string(S(d->name)) : "." + std::string(S(d->name)) + ".0");
    f->name = strtab.intern(n.c_str());
    Vec<Param> ps;
    Param p{};
    p.mut = false;
    p.loc = d->loc;
    p.name = symThis;
    p.te = m.A.make<TypeExpr>();
    p.te->k = TypeExpr::Ptr;
    p.te->loc = d->loc;
    p.te->elem = m.A.make<TypeExpr>();
    p.te->elem->loc = d->loc;
    p.te->elem->name = d->name;
    ps.push(p);
    f->params = m.A.slice(ps);
    Vec<Stmt*> none;
    f->body = mkBlock(none, d->loc);
    f->index = m.funcs.n;
    m.funcs.push(f);
    d->funcs.push(f);
    return f;
  }
  // the member functions of d checked, and the implicit work: members of
  // types with constructors constructed before each constructor's body
  // (by their default constructor), members with destructors destroyed
  // after the destructor's body, last first
  void members(StructDecl* d) {
    if (d->membered)
      return;
    d->membered = true;
    // the base's and the members' implicit constructors and destructors first
    if (d->base)
      members(d->base);
    for (Field& fl : d->fields) {
      Type* t = fl.ty ? fl.ty->plain() : nullptr;
      while (t && t->kind == Type::Array)
        t = t->elem->plain();
      if (t && t->kind == Type::Struct)
        members(t->sd);
    }
    FileScope fs(curFile, d->loc.file);
    for (u32 k = 0; k < d->funcs.n; k++) {
      Func* f = d->funcs[k];
      f->pub = d->pub && (f->mpub || f->member == MK_DTOR);
      if (f->member == MK_CTOR || f->member == MK_DTOR)
        f->used = true;
      if (d->isUnion && (f->member == MK_CTOR || f->member == MK_DTOR))
        errorAt(f->loc, "a union has no constructors or destructor");
      if (f->member == MK_METHOD || f->member == MK_STATIC) {
        if (fieldOf(d, f->mname))
          errorAt(f->loc, "'%s' is a field and a member function of '%s'", S(f->mname), S(d->name));
        for (u32 j = 0; j < k; j++)
          if ((d->funcs[j]->member == MK_METHOD || d->funcs[j]->member == MK_STATIC) && d->funcs[j]->mname == f->mname) {
            errorAt(f->loc, "duplicate member function '%s'", S(f->mname));
            noteAt(d->funcs[j]->loc, "previous definition is here");
          }
      }
      if (f->member == MK_CTOR)
        for (u32 j = 0; j < k; j++)
          if (d->funcs[j]->member == MK_CTOR && d->funcs[j]->params.n == f->params.n) {
            errorAt(f->loc, "constructors of '%s' need different numbers of parameters", S(d->name));
            noteAt(d->funcs[j]->loc, "the other constructor is here");
          }
    }
    struct Init {
      Func* c;
      Sym field;
      Loc loc;
    };
    Vec<Init> inits;
    Vec<Stmt*> dtors;
    for (Field& fl : d->fields) {
      Type* t = fl.ty ? fl.ty->plain() : nullptr;
      if (!t)
        continue;
      // the base part has its own constructor call, with arguments
      if (fl.name == symBase) {
        if (needsDtor(d->base)) {
          Stmt* s = mkStmt(SK::Expr, fl.loc);
          s->e = mkCall(d->base->dtor, addrOfField(fl.name, fl.loc), fl.loc);
          dtors.push(s);
        }
        continue;
      }
      Type* e = t;
      while (e->kind == Type::Array)
        e = e->elem->plain();
      if (e->kind != Type::Struct)
        continue;
      StructDecl* fd = e->sd;
      if (e != t && (hasCtors(fd) || needsDtor(fd))) {
        errorAt(fl.loc, "arrays of '%s', which has a constructor or destructor, are not supported yet", S(fd->name));
        continue;
      }
      if (d->isUnion && (hasCtors(fd) || needsDtor(fd))) {
        errorAt(fl.loc, "a union member of '%s' has a constructor or destructor", S(fd->name));
        continue;
      }
      if (hasCtors(fd)) {
        Func* c = ctorFor(fd, 0);
        if (!c) {
          errorAt(fl.loc, "field '%s': '%s' has no constructor without arguments", S(fl.name), S(fd->name));
          continue;
        }
        inits.push(Init{c, fl.name, fl.loc});
      }
      if (needsDtor(fd)) {
        Stmt* s = mkStmt(SK::Expr, fl.loc);
        s->e = mkCall(fd->dtor, addrOfField(fl.name, fl.loc), fl.loc);
        dtors.push(s);
      }
    }
    if (needsDtor(d) && !d->dtor)
      d->dtor = implicitMember(d, MK_DTOR);
    if (dtors.n) {
      // defer { members' destructors, the last first }, then the body
      Vec<Stmt*> rev;
      for (u32 k = dtors.n; k-- > 0;)
        rev.push(dtors[k]);
      Stmt* df = mkStmt(SK::Defer, d->dtor->loc);
      df->then_ = mkBlock(rev, d->dtor->loc);
      Vec<Stmt*> v;
      v.push(df);
      v.push(d->dtor->body);
      d->dtor->body = mkBlock(v, d->dtor->loc);
    }
    bool poly = polymorphic(d), baseCtor = d->base && hasCtors(d->base);
    if (poly) {
      Var* v = m.A.make<Var>();
      v->name = strtab.intern((std::string(S(d->name)) + ".vtable").c_str());
      v->loc = d->loc;
      v->global = v->read = v->mem = true;
      v->state = 1;
      d->vtable = v;
    }
    for (Func* f : d->funcs)
      if (f->member == MK_CTOR && f->baseCall && !baseCtor)
        errorAt(f->loc, d->base ? "'%s' has no constructor" : "'%s' has no base", S(d->base ? d->base->name : d->name));
    if (inits.n || poly || baseCtor) {
      if (!hasCtors(d))
        implicitMember(d, MK_CTOR);
      for (Func* f : d->funcs) {
        if (f->member != MK_CTOR)
          continue;
        // each constructor its own statements: they name its 'this'; the
        // base first, then this struct's vtable, the members, the body
        Vec<Stmt*> v;
        if (baseCtor) {
          u32 n = f->baseCall ? f->baseArgs.n : 0;
          Func* c = ctorFor(d->base, n);
          if (!c)
            errorAt(f->loc, "'%s' has no constructor with %u argument%s", S(d->base->name), n, n == 1 ? "" : "s");
          else {
            if (!c->mpub)
              errorAt(f->loc, "the constructor of '%s' is private", S(d->base->name));
            Stmt* s = mkStmt(SK::Expr, f->loc);
            Expr* call = mkExpr(EK::Call, f->loc);
            call->fn = c;
            Vec<Expr*> args;
            Expr* t = mkExpr(EK::Name, f->loc);
            t->sym = symThis;
            args.push(t);
            for (u32 k = 0; k < n; k++)
              args.push(f->baseArgs[k]);
            call->args = m.A.slice(args);
            s->e = call;
            v.push(s);
          }
        }
        if (poly) {
          Stmt* s = mkStmt(SK::Assign, f->loc);
          s->lhs = mkExpr(EK::Field, f->loc);
          s->lhs->a = mkExpr(EK::Name, f->loc);
          s->lhs->a->sym = symThis;
          s->lhs->sym = symVptr;
          s->e = mkExpr(EK::Addr, f->loc);
          s->e->var = d->vtable;
          s->e->ty = types.ptr(types.ptr(types.tu8));
          v.push(s);
        }
        for (Init& in : inits) {
          Stmt* s = mkStmt(SK::Expr, in.loc);
          s->e = mkCall(in.c, addrOfField(in.field, in.loc), in.loc);
          v.push(s);
        }
        v.push(f->body);
        f->body = mkBlock(v, f->loc);
      }
    }
  }

  // --- generics: instances made by the checker ---
  // A use names a generic with type arguments; the arguments resolve where
  // the use is, so equal types are one instance (monomorphization, as C++
  // templates and Rust generics). An instance is the generic's declaration
  // parsed again with the parameters bound to the argument types, checked
  // in the generic's file and named by them (Pair<i64>); it is no
  // module-level name, so it is local to objects.
  static const u32 MAX_DEPTH = 1u << 6;
  Generic::Inst* instance(Sym s, Slice<TypeExpr*> targs, Loc l, bool isStruct, Generic*& g, Vec<Type*>& args) {
    g = visible(genBySym, s);
    if (!g) {
      errorAt(l, named(s) ? "'%s' is not generic" : "unknown generic '%s'", S(s));
      return nullptr;
    }
    if (g->isStruct != isStruct) {
      errorAt(l, isStruct ? "generic function '%s' is not a type" : "generic struct '%s' is not a function", S(s));
      return nullptr;
    }
    bool ok = true;
    for (TypeExpr* te : targs) {
      Type* t = resolve(te);
      ok &= !bad(t);
      args.push(t);
    }
    if (!ok)
      return nullptr;
    if (g->variadic ? args.n < g->params.n : args.n != g->params.n) {
      errorAt(l, "'%s' takes %s%u type argument%s, given %u", S(s), g->variadic ? "at least " : "", g->params.n, g->params.n == 1 ? "" : "s", args.n);
      return nullptr;
    }
    for (Generic::Inst& in : g->insts) {
      bool same = in.args.n == args.n;
      for (u32 k = 0; k < args.n && same; k++)
        same = in.args[k] == args[k];
      if (same)
        return &in;
    }
    return nullptr;
  }
  Sym instName(Generic* g, const Vec<Type*>& args) {
    std::string n = S(g->name);
    n += '<';
    for (u32 k = 0; k < args.n; k++) {
      if (k)
        n += ", ";
      n += typeName(args[k]);
    }
    n += '>';
    return strtab.intern(n);
  }
  // the checker's state around making an instance in the middle of others
  struct Outside {
    Sema& s;
    Func* fn;
    u32 file, base, depth;
    Vec<ScopeEnt> scope;
    explicit Outside(Sema& x) : s(x), fn(x.fn), file(x.curFile), base(x.scopeBase), depth(x.depth) {
      scope = static_cast<Vec<ScopeEnt>&&>(x.scope);
      x.scopeBase = 0;
      x.depth++;
    }
    ~Outside() {
      s.fn = fn;
      s.curFile = file;
      s.scopeBase = base;
      s.depth = depth;
      s.scope = static_cast<Vec<ScopeEnt>&&>(scope);
    }
  };
  bool tooDeep(Generic* g, Loc l) {
    if (depth < MAX_DEPTH)
      return false;
    errorAt(l, "instances of '%s' nested more than %u deep", S(g->name), MAX_DEPTH);
    return true;
  }
  void instFunc(Func* f, Generic* g, Loc l) {
    f->inst = g->insts.n == 1 ? 1 : 2;
    f->instAt = l;
    f->depth = depth;
    f->pub = false;
    signature(f);
  }
  StructDecl* instStruct(Sym s, Slice<TypeExpr*> targs, Loc l) {
    Generic* g;
    Vec<Type*> args;
    if (Generic::Inst* in = instance(s, targs, l, true, g, args))
      return in->sd;
    if (!g || args.n != g->params.n || tooDeep(g, l))
      return nullptr;
    Sym name = instName(g, args);
    Outside out(*this);
    u32 mark = errorCount();
    StructDecl* d = parseStructInstance(m, g, m.A.slice(args), name);
    g->insts.push(Generic::Inst{m.A.slice(args), d, nullptr});
    d->gen = g;
    d->genArgs = g->insts.back().args;
    d->ty = types.A.make<Type>();
    d->ty->kind = Type::Struct;
    d->ty->sd = d;
    structBySym.resize(strtab.size());
    fnBySym.resize(strtab.size());
    declare(structBySym, d->name, d);
    instStructs.push(d);
    hierarchy(d);
    hiddenFields(d);
    layout(d);
    members(d);
    for (Func* f : d->funcs)
      instFunc(f, g, l);
    if (phase >= 2)
      vtable(d);
    if (errorCount() > mark)
      noteAt(l, "in '%s', made here", S(name));
    return d;
  }
  Func* instFn(Sym s, Slice<TypeExpr*> targs, Loc l) {
    Generic* g;
    Vec<Type*> args;
    if (Generic::Inst* in = instance(s, targs, l, false, g, args))
      return in->fn;
    if (!g || args.n < g->params.n || tooDeep(g, l))
      return nullptr;
    Sym name = instName(g, args);
    Outside out(*this);
    u32 mark = errorCount();
    Func* f = parseFuncInstance(m, g, m.A.slice(args), name);
    g->insts.push(Generic::Inst{m.A.slice(args), nullptr, f});
    instFunc(f, g, l);
    if (errorCount() > mark)
      noteAt(l, "in '%s', made here", S(name));
    return f;
  }

  // A generic function called without type arguments: its parameters'
  // types are matched against the arguments' (template argument deduction,
  // C++ [temp.deduct.call]), through pointers, arrays, function types and
  // instances of generic structs; the arguments that take their type from
  // the context (untyped literals, null, array and struct literals) after
  // the others, literals by their default type. Each argument is checked once.
  static bool contextual(Expr* a) { return isLit(a) || aggLit(a); }
  static bool aggLit(Expr* a) { return a->k == EK::ArrayLit || a->k == EK::StructLit; }
  // soft: only parameters not bound yet (by a literal's default type)
  bool deduce(Generic* g, TypeExpr* te, Type* t, Vec<Type*>& bind, Loc l, bool soft = false) {
    if (bad(t))
      return true;
    switch (te->k) {
    case TypeExpr::Name:
      if (!te->params.n) {
        for (u32 p = 0; p < g->params.n; p++) {
          if (g->params[p] != te->name)
            continue;
          if (!bind[p])
            bind[p] = t;
          else if (bind[p] != t && !soft) {
            errorAt(l, "type parameter '%s' of '%s' is '%s' by an earlier argument, here '%s'", S(te->name), S(g->name),
                    typeName(bind[p]), typeName(t));
            return false;
          }
        }
        return true;
      }
      t = t->plain();
      if (t->kind == Type::Struct && t->sd->gen && t->sd->gen->name == te->name && te->params.n == t->sd->genArgs.n)
        for (u32 k = 0; k < te->params.n; k++)
          if (!deduce(g, te->params[k], t->sd->genArgs[k], bind, l))
            return false;
      return true;
    case TypeExpr::Ptr:
    case TypeExpr::Array:
      t = t->plain();
      return t->kind != (te->k == TypeExpr::Ptr ? Type::Ptr : Type::Array) || deduce(g, te->elem, t->elem, bind, l);
    case TypeExpr::Volatile: return !t->vol || deduce(g, te->elem, t->plain(), bind, l);
    case TypeExpr::Fn:
      t = t->plain();
      if (t->kind != Type::Fn)
        return true;
      if (te->elem && !deduce(g, te->elem, t->elem, bind, l))
        return false;
      for (u32 k = 0; k < te->params.n && k < t->params.n; k++)
        if (!deduce(g, te->params[k], t->params[k], bind, l))
          return false;
      return true;
    default: return true;
    }
  }
  Type* inferredCall(Expr* e, Generic* g) {
    Func* d = g->decl;
    Vec<Type*> bind, typed;
    bind.resize(g->params.n);
    bind.fill(nullptr);
    typed.resize(e->args.n);
    typed.fill(nullptr);
    bool ok = true;
    for (u32 k = 0; k < e->args.n; k++)
      if (!contextual(e->args[k])) {
        typed[k] = value(e->args[k], nullptr);
        if (ok && k < d->params.n)
          ok = deduce(g, d->params[k].te, typed[k], bind, e->args[k]->loc);
      }
    for (u32 k = 0; ok && k < e->args.n && k < d->params.n; k++) {
      Expr* a = e->args[k];
      if (typed[k] || aggLit(a) || a->k == EK::Null)
        continue;
      ok = deduce(g, d->params[k].te, hasFloatLit(a) ? types.tf64 : types.ti64, bind, a->loc, true);
    }
    // a pack: the remaining arguments' types, literals by their default
    for (u32 k = d->params.n; ok && g->variadic && k < e->args.n; k++) {
      Expr* a = e->args[k];
      Type* t = typed[k];
      if (!t && (aggLit(a) || a->k == EK::Null)) {
        errorAt(a->loc, "the pack of '%s' cannot take the type of '%s' from the context", S(g->name), a->k == EK::Null ? "null" : a->k == EK::ArrayLit ? "[...]"
                                                                                                                                                       : "{...}");
        typed[k] = types.terr;
        ok = false;
      } else if (!t)
        t = hasFloatLit(a) ? types.tf64 : types.ti64;
      else if (bad(t))
        ok = false;
      else if (t->kind == Type::Void) {
        errorAt(a->loc, "a value without a type is no pack argument");
        ok = false;
      }
      bind.push(t ? t->plain() : t);
    }
    Vec<TypeExpr*> targs;
    for (u32 p = 0; ok && p < bind.n; p++) {
      if (!bind[p]) {
        errorAt(e->loc, "cannot infer type parameter '%s' of '%s' from the arguments, give it: '%s<...>(...)'", S(g->params[p]), S(g->name), S(g->name));
        ok = false;
        break;
      }
      TypeExpr* te = m.A.make<TypeExpr>();
      te->k = TypeExpr::Bound;
      te->loc = e->loc;
      te->bound = bind[p];
      targs.push(te);
    }
    Func* f = ok ? instFn(e->sym, m.A.slice(targs), e->loc) : nullptr;
    if (!f) {
      for (u32 k = 0; k < e->args.n; k++)
        if (!typed[k])
          expr(e->args[k], nullptr);
      return types.terr;
    }
    e->fn = f;
    if (f != fn)
      f->used = true;
    if (e->args.n != f->params.n) {
      errorAt(e->loc, "'%s' takes %u argument%s, %u given", S(g->name), f->params.n, f->params.n == 1 ? "" : "s", e->args.n);
      noteAt(g->loc, "'%s' declared here", S(g->name));
    }
    for (u32 k = 0; k < e->args.n; k++) {
      Type* pt = k < f->params.n ? f->params[k].var->ty : nullptr;
      if (typed[k]) {
        if (pt)
          same(e->args[k]->loc, typed[k], pt);
      } else if (pt)
        same(e->args[k]->loc, value(e->args[k], pt), pt);
      else
        expr(e->args[k], nullptr);
    }
    return f->ret;
  }

  // the result and parameter types of f, its parameters' variables
  void signature(Func* f) {
    if (f->ty)
      return;
    curFile = f->loc.file;
    fn = f;
    f->ret = f->retTe ? resolve(f->retTe)->plain() : types.tvoid;
    if (f->ret->kind == Type::Array) {
      errorAt(f->retTe->loc, "functions cannot return arrays, return a struct or pass a pointer");
      f->ret = types.terr;
    }
    if (f->ret->kind == Type::Struct)
      complete(f->ret);
    if (noCopy(f->ret))
      copied(f->retTe->loc, f->ret);
    for (Param& p : f->params) {
      Type* t = resolve(p.te);
      if (t->kind == Type::Array) {
        errorAt(p.te->loc, "array parameters are not supported, pass a pointer or a struct");
        t = types.terr;
      }
      complete(t);
      if (noCopy(t))
        copied(p.te->loc, t);
      p.var = newVar(p.name, p.loc, t, p.mut, true);
    }
    Vec<Type*> pts;
    for (Param& p : f->params)
      pts.push(p.var->ty->plain());
    f->ty = types.fn(f->ret->plain(), pts);
    scope.clear();
  }

  void checkShift(Expr* amount, Type* t) {
    if (amount->k != EK::Int || !t->isInt())
      return;
    if (amount->neg && amount->ival)
      warnAt(W_SHIFT_COUNT, amount->loc, "shift count is negative");
    else if (amount->ival >= t->bits)
      warnAt(W_SHIFT_COUNT, amount->loc, "shift count %llu >= width of type '%s'",
             (unsigned long long)amount->ival, typeName(t));
  }

  void checkDivisor(Tok op, Expr* d) {
    if ((op == T_SLASH || op == T_PERCENT) && isZero(d))
      warnAt(W_DIVISION_BY_ZERO, d->loc, "%s by zero", op == T_SLASH ? "division" : "remainder");
  }

  // unsigned x < 0 and x >= 0 (also mirrored) do not depend on x
  void checkTautology(Expr* e, Type* t) {
    if (!t->isInt() || t->sign)
      return;
    const char* res = nullptr;
    if (isZero(e->b) && !isZero(e->a))
      res = e->op == T_LT ? "false" : e->op == T_GE ? "true"
                                                    : nullptr;
    else if (isZero(e->a) && !isZero(e->b))
      res = e->op == T_GT ? "false" : e->op == T_LE ? "true"
                                                    : nullptr;
    if (res)
      warnAt(W_TAUTOLOGICAL_COMPARE, e->loc, "comparison of unsigned expression %s 0 is always %s",
             tokName(isZero(e->b) ? e->op : e->op == T_GT ? T_LT
                                                          : T_GE),
             res);
  }

  Type* binary(Expr* e, Type* ex) {
    Tok op = e->op;
    if (op == T_ANDAND || op == T_OROR) {
      cond(e->a);
      cond(e->b);
      return types.tbool;
    }
    // rotates take their count modulo the width, any count is valid
    bool rot = op == T_ROTL || op == T_ROTR;
    if (op == T_SHL || op == T_SHR || rot) {
      const char* what = rot ? "rotate" : "shift";
      Type* ta = value(e->a, ex);
      Type* tb = value(e->b, nullptr);
      if (!bad(tb) && !tb->isArith())
        errorAt(e->b->loc, "%s amount must be an integer", what);
      if (bad(ta))
        return ta;
      if (!ta->isArith()) {
        errorAt(e->a->loc, "%s of non-integer '%s'", what, typeName(ta));
        return types.terr;
      }
      if (!rot)
        checkShift(e->b, ta);
      return ta;
    }
    bool cmp = op == T_EQ || op == T_NE || op == T_LT || op == T_LE || op == T_GT || op == T_GE;
    Type* hint = cmp ? nullptr : ex;
    if ((!hint || !hint->isNum()) && isLit(e->a) && isLit(e->b) && hasFloatLit(e))
      hint = types.tf64;
    Type *ta, *tb;
    if (isLit(e->a) && !isLit(e->b)) {
      tb = value(e->b, hint);
      ta = value(e->a, tb);
    } else {
      ta = value(e->a, hint);
      tb = value(e->b, ta);
    }
    Type* fail = cmp ? types.tbool : types.terr;
    if (bad(ta) || bad(tb))
      return fail;
    if (!convertible(ta, tb) && !convertible(tb, ta)) {
      errorAt(e->loc, "mismatched operand types '%s' and '%s'", typeName(ta), typeName(tb));
      return fail;
    }
    if (cmp) {
      bool eq = op == T_EQ || op == T_NE;
      bool ok = (ta->isNum() && (eq || !isFlags(ta))) || ta->kind == Type::Ptr || ((ta->kind == Type::Bool || ta->kind == Type::Fn) && eq);
      if (!ok)
        errorAt(e->loc, isFlags(ta) ? "values of flags enum '%s' have no order" : "cannot compare values of type '%s'", typeName(ta));
      checkTautology(e, ta);
      return types.tbool;
    }
    if (ta->isFloat() && (op == T_PLUS || op == T_MINUS || op == T_STAR || op == T_SLASH))
      return ta;
    if (ta->isFloat()) {
      errorAt(e->loc, "operator '%s' is not defined for '%s'", tokName(op), typeName(ta));
      return types.terr;
    }
    if (isFlags(ta) && bitOp(op))
      return ta;
    if (!ta->isArith()) {
      errorAt(e->loc, "arithmetic on non-integer type '%s'", typeName(ta));
      return types.terr;
    }
    checkDivisor(op, e->b);
    return ta;
  }

  // a call of a function value: its type gives parameters and result
  Type* callValue(Expr* e) { return callThrough(e, value(e->a, nullptr)); }
  // a call of e->a, a value of type ft
  Type* callThrough(Expr* e, Type* ft) {
    if (bad(ft)) {
      for (Expr* a : e->args)
        expr(a, nullptr);
      return ft;
    }
    if (ft->kind != Type::Fn) {
      errorAt(e->a->loc, "call of '%s', not a function", typeName(ft));
      for (Expr* a : e->args)
        expr(a, nullptr);
      return types.terr;
    }
    if (e->args.n != ft->params.n)
      errorAt(e->loc, "'%s' takes %u argument%s, %u given", typeName(ft), ft->params.n, ft->params.n == 1 ? "" : "s", e->args.n);
    for (u32 k = 0; k < e->args.n; k++) {
      if (k >= ft->params.n) {
        expr(e->args[k], nullptr);
        continue;
      }
      same(e->args[k]->loc, value(e->args[k], ft->params[k]), ft->params[k]);
    }
    return ft->elem;
  }

  Type* call(Expr* e, Type* ex) {
    if (!e->a && e->fn)
      return resolvedCall(e, 0);
    if (!e->a && e->targs.n) {
      e->fn = instFn(e->sym, e->targs, e->loc);
      if (e->fn)
        return resolvedCall(e, 0);
      for (Expr* a : e->args)
        expr(a, nullptr);
      return types.terr;
    }
    if (e->a && e->a->k == EK::Field)
      return memberCall(e);
    if (e->a)
      return callValue(e);
    // in a member function its struct's member functions come first
    if (fn && fn->owner && !lookupLocal(e->sym))
      if (Func* mf = memberFn(fn->owner, e->sym)) {
        Expr* fe = mkExpr(EK::Field, e->loc);
        fe->sym = e->sym;
        if (mf->member == MK_STATIC || fn->member == MK_STATIC) {
          fe->a = mkExpr(EK::Name, e->loc);
          fe->a->sym = fn->owner->name;
        } else {
          fe->a = mkExpr(EK::Name, e->loc);
          fe->a->sym = symThis;
        }
        e->a = fe;
        return memberCall(e);
      }
    // and a field of a function type is called through: this.f(args)
    if (fn && fn->owner && fn->member != MK_STATIC && !lookupLocal(e->sym) && fieldIn(fn->owner, e->sym)) {
      Expr* fe = mkExpr(EK::Field, e->loc);
      fe->sym = e->sym;
      fe->a = mkExpr(EK::Name, e->loc);
      fe->a->sym = symThis;
      e->a = fe;
      return memberCall(e);
    }
    // a variable of a function type is called through
    if (Var* v = lookup(e->sym))
      if (v->ty->plain()->kind == Type::Fn || !defined(e->sym)) {
        Expr* n = m.A.make<Expr>();
        n->k = EK::Name;
        n->loc = e->loc;
        n->sym = e->sym;
        e->a = n;
        return callValue(e);
      }
    if (e->sym == symSyscall && !defined(e->sym)) {
      if (e->args.n < 1 || e->args.n > 7)
        errorAt(e->loc, "syscall takes 1 to 7 arguments");
      for (Expr* a : e->args) {
        Type* t = value(a, types.ti64);
        if (!bad(t) && !t->isInt() && t->kind != Type::Ptr && t->kind != Type::Bool)
          errorAt(a->loc, "invalid syscall argument type '%s'", typeName(t));
      }
      e->builtin = BI_SYSCALL;
      return types.ti64;
    }
    if (e->sym == symBuiltin[BI_BITCAST] && !defined(e->sym))
      return bitcast(e, ex);
    if (e->sym == symBuiltin[BI_BUILD_ERROR] && !defined(e->sym))
      return buildError(e);
    // the stack pointer, an address of this code, the register stack (usize), the frame table
    for (u32 k = BI_STACK_POINTER; k <= BI_REGISTER_STACK; k++)
      if (e->sym == symBuiltin[k] && !defined(e->sym)) {
        if (e->args.n)
          errorAt(e->loc, "'%s' takes no arguments", S(e->sym));
        e->builtin = (u8)k;
        return k == BI_EH_FRAME ? types.ptr(types.tu8) : types.tusize;
      }
    for (u32 k = BI_SQRT; k <= BI_FROUND; k++)
      if (e->sym == symBuiltin[k] && !defined(e->sym))
        return builtin(e, (Builtin)k);
    Func* f = findFn(e->sym);
    if (!f)
      if (Generic* g = visible(genBySym, e->sym))
        if (!g->isStruct)
          return inferredCall(e, g);
    if (!f) {
      errorAt(e->loc, "undefined function '%s'", S(e->sym));
      for (Expr* a : e->args)
        expr(a, nullptr);
      return types.terr;
    }
    if (f != fn)
      f->used = true;
    if (e->args.n != f->params.n) {
      errorAt(e->loc, "'%s' takes %u argument%s, %u given", S(f->name), f->params.n,
              f->params.n == 1 ? "" : "s", e->args.n);
      noteAt(f->loc, "'%s' declared here", S(f->name));
    }
    for (u32 i = 0; i < e->args.n; i++) {
      if (i >= f->params.n) {
        expr(e->args[i], nullptr);
        continue;
      }
      Type* pt = f->params[i].var->ty;
      same(e->args[i]->loc, value(e->args[i], pt), pt);
    }
    e->fn = f;
    return f->ret;
  }

  // sqrt and fma of floats, abs, min and max of numbers, clz (leading zero
  // bits) of integers: the operands of one type (literals take the
  // others'), which is the result's
  Type* builtin(Expr* e, Builtin k) {
    static const u32 arity[] = {0, 0, 1, 1, 2, 2, 3, 1, 2};
    static const char* const names[] = {"", "", "sqrt", "abs", "min", "max", "fma", "clz", "fround"};
    if (e->args.n != arity[k]) {
      errorAt(e->loc, "'%s' takes %u argument%s, %u given", names[k], arity[k], arity[k] == 1 ? "" : "s", e->args.n);
      for (Expr* a : e->args)
        expr(a, nullptr);
      return types.terr;
    }
    if (k == BI_FROUND)
      return fround(e);
    // the first operand that is no literal gives the type
    Type* t = nullptr;
    for (Expr* a : e->args)
      if (!isLit(a)) {
        t = value(a, nullptr);
        break;
      }
    if (!t)
      t = value(e->args[0], k == BI_SQRT || k == BI_FMA ? types.tf64 : nullptr);
    for (Expr* a : e->args)
      if (!a->ty)
        same(a->loc, value(a, t), t);
      else if (a->ty != t)
        same(a->loc, a->ty, t);
    if (bad(t))
      return t;
    t = t->plain();
    // f16: sqrt through f32 is exact, fma is not (yet)
    bool fl = t->isFloat() && (t->bits == 32 || t->bits == 64), half = t->isFloat() && t->bits == 16;
    if (k == BI_CLZ ? !t->isInt() : k == BI_FMA ? !fl
                                : k == BI_SQRT  ? !(fl || half)
                                                : !(fl || half || t->isArith())) {
      errorAt(e->loc, "'%s' of '%s'", names[k], typeName(t));
      return types.terr;
    }
    e->builtin = (u8)k;
    return t;
  }

  // fround(x, mode): x rounded to an integral value of its float type, the
  // mode a constant FRoundMode (0 trunc, 1 floor, 2 ceil, 3 round, 4 rint)
  Type* fround(Expr* e) {
    Type* t = value(e->args[0], isLit(e->args[0]) ? types.tf64 : nullptr);
    Type* m = value(e->args[1], types.ti32);
    if (bad(t) || bad(m))
      return types.terr;
    t = t->plain();
    CVal c;
    if (!t->isFloat() || (t->bits != 32 && t->bits != 64)) {
      errorAt(e->loc, "'fround' of '%s'", typeName(t));
      return types.terr;
    }
    if (!m->plain()->isInt() || !eval(e->args[1], c) || c.addr || c.v > 4) {
      errorAt(e->args[1]->loc, "'fround' needs a constant mode from 0 to 4");
      return types.terr;
    }
    e->builtin = BI_FROUND;
    return t;
  }

  // the bits of a number as the number type of the same size its context
  // expects; a literal operand is the unsigned integer or float of that size
  Type* bitcast(Expr* e, Type* ex) {
    if (e->args.n != 1) {
      errorAt(e->loc, "'bitcast' takes 1 argument, %u given", e->args.n);
      for (Expr* a : e->args)
        expr(a, nullptr);
      return types.terr;
    }
    Expr* a = e->args[0];
    Type* to = ex ? ex->plain() : nullptr;
    if (!to || !(to->isArith() || to->isFloat())) {
      expr(a, nullptr);
      if (!to || !bad(to))
        errorAt(e->loc, "'bitcast' needs a number type from its context");
      return types.terr;
    }
    u64 n = to->size();
    Type* lit = nullptr;
    if (isLit(a))
      lit = hasFloatLit(a) ? (n == 2 ? types.tf16 : n == 4 ? types.tf32
                                                           : types.tf64)
            : n == 4       ? types.tu32
            : n == 8       ? types.tu64
            : n == 2       ? types.tu16
                           : types.tu8;
    Type* from = value(a, lit);
    if (bad(from))
      return from;
    if (!(from->isArith() || from->isFloat())) {
      errorAt(a->loc, "'bitcast' of '%s', not a number", typeName(from));
      return types.terr;
    }
    if (from->size() != n) {
      errorAt(e->loc, "'bitcast' of '%s' (%u bytes) to '%s' (%u bytes)", typeName(from), (u32)from->size(), typeName(to), (u32)n);
      return types.terr;
    }
    e->builtin = BI_BITCAST;
    return to;
  }

  // build_error(x, "message"): an error where x is a constant after the
  // optimizations and the call reachable (Linux's BUILD_BUG_ON and Rust
  // build_error!, GCC's error attribute); nothing at run time
  Type* buildError(Expr* e) {
    if (e->args.n != 2 || e->args[1]->k != EK::Str) {
      errorAt(e->loc, "'build_error' takes an integer and a message string literal");
      for (Expr* a : e->args)
        expr(a, nullptr);
      return types.terr;
    }
    Type* t = value(e->args[0], nullptr);
    if (!bad(t) && !t->isInt() && t->kind != Type::Bool)
      errorAt(e->args[0]->loc, "'build_error' of '%s', not an integer", typeName(t));
    expr(e->args[1], nullptr);
    e->builtin = BI_BUILD_ERROR;
    return types.tvoid;
  }

  static bool castable(Type* from, Type* to) {
    bool fi = from->isInt() || from->kind == Type::Bool;
    if (to->isInt() && fi)
      return true;
    if ((to->isFloat() && from->isNum()) || (from->isFloat() && to->isNum()))
      return true;
    if (to->kind == Type::Ptr && from->kind == Type::Ptr)
      return true;
    // function addresses: to and from pointers, words, other function types
    bool tf = to->kind == Type::Fn, ff = from->kind == Type::Fn;
    if ((tf || ff) && (to->kind == Type::Ptr || from->kind == Type::Ptr || tf == ff))
      return true;
    if ((tf && from->isInt() && from->bits == types.ptrBytes * 8) || (ff && to->isInt() && to->bits == types.ptrBytes * 8))
      return true;
    if (to->kind == Type::Ptr && from->isInt() && from->bits == types.ptrBytes * 8)
      return true;
    if (from->kind == Type::Ptr && to->isInt() && to->bits == types.ptrBytes * 8)
      return true;
    return from->plain() == to->plain();
  }

  Var* name(Expr* e) {
    Var* v = lookup(e->sym);
    if (!v) {
      if (findFn(e->sym))
        errorAt(e->loc, "function '%s' used as a value", S(e->sym));
      else if (fn && fn->pack == e->sym)
        errorAt(e->loc, "the pack '%s' is no value: 'inline for (auto a : %s)', or '...%s' in a call", S(e->sym), S(e->sym), S(e->sym));
      else
        errorAt(e->loc, "undefined name '%s'", S(e->sym));
    }
    e->var = v;
    return v;
  }

  Type* index(Expr* e, Type* bt) {
    Type* t = types.terr;
    if (bt->kind == Type::Array) {
      if (!isPlace(e->a))
        errorAt(e->a->loc, "indexed array is not a place");
      t = bt->elem;
    } else if (bt->kind == Type::Ptr) {
      t = bt->elem;
    } else if (!bad(bt)) {
      errorAt(e->loc, "cannot index type '%s'", typeName(bt));
    }
    Type* it = value(e->b, nullptr);
    if (!bad(it) && !it->isArith())
      errorAt(e->b->loc, "index must be an integer");
    if (bt->kind == Type::Array && e->b->k == EK::Int && (e->b->neg || e->b->ival >= bt->len))
      errorAt(e->b->loc, "index out of bounds for '%s'", typeName(bt));
    return t;
  }

  Type* expr(Expr* e, Type* ex) {
    Type* t = types.terr;
    switch (e->k) {
    case EK::Int: t = litType(e, ex); break;
    case EK::Float: t = floatLitType(e, ex); break;
    case EK::Bool: t = types.tbool; break;
    case EK::Str: t = types.ptr(types.tu8); break;
    // the null pointer of the expected pointer or function type
    case EK::Null:
      if (ex && (ex->plain()->kind == Type::Ptr || ex->plain()->kind == Type::Fn))
        t = ex->plain();
      else
        errorAt(e->loc, "null needs a pointer or function type from its context");
      break;
    case EK::Name:
      if (e->targs.n) {
        if ((e->fn = instFn(e->sym, e->targs, e->loc))) {
          if (e->fn != fn)
            e->fn->used = true;
          t = e->fn->ty;
        }
        break;
      }
      if (int r = implicitField(e)) {
        if (r == 1)
          t = field(e, expr(e->a, nullptr));
        break;
      }
      // a function as a value is its address
      if (!lookup(e->sym) && findFn(e->sym)) {
        e->fn = findFn(e->sym);
        if (e->fn != fn)
          e->fn->used = true;
        t = e->fn->ty;
        break;
      }
      if (Var* v = name(e)) {
        v->read = true;
        t = v->ty;
      }
      break;
    case EK::Unary:
      if (e->op == T_BANG) {
        cond(e->a);
        t = types.tbool;
      } else {
        t = value(e->a, ex);
        if (bad(t))
          break;
        if (t->isFloat() && e->op == T_MINUS)
          break;
        if (!t->isArith() && !(isFlags(t) && e->op == T_TILDE)) {
          errorAt(e->loc, "'%s' needs an integer operand", tokName(e->op));
          t = types.terr;
        } else if (e->op == T_MINUS && !t->sign)
          errorAt(e->loc, "cannot negate unsigned type '%s'", typeName(t));
      }
      break;
    case EK::Binary: t = binary(e, ex); break;
    case EK::Call:
      t = call(e, ex);
      if (isMulti(t) && !e->multiOk) {
        if (e->fn)
          errorAt(e->loc, "'%s' returns several values '%s': take them in a declaration or assignment, 'a, b = f()'", S(e->fn->name), typeName(t));
        else
          errorAt(e->loc, "the call returns several values '%s': take them in a declaration or assignment, 'a, b = f()'", typeName(t));
        t = types.terr;
      }
      break;
    case EK::Index: t = index(e, expr(e->a, nullptr)); break;
    case EK::Deref: {
      Type* pt = value(e->a, nullptr);
      if (pt->kind == Type::Ptr)
        t = pt->elem;
      else if (!bad(pt))
        errorAt(e->loc, "dereference of non-pointer '%s'", typeName(pt));
      break;
    }
    case EK::AddrOf: {
      Type* at = expr(e->a, nullptr);
      if (!isPlace(e->a))
        errorAt(e->loc, "cannot take the address of this expression");
      else if (e->a->k == EK::Name && e->a->var)
        e->a->var->mem = true;
      t = types.ptr(at);
      break;
    }
    case EK::Cast: {
      t = resolve(e->te);
      Type* from = value(e->a, nullptr);
      if (!bad(t) && !bad(from) && !castable(from, t))
        errorAt(e->loc, "cannot cast '%s' to '%s'", typeName(from), typeName(t));
      break;
    }
    case EK::If:
    case EK::Block:
      // { x } for a struct: a literal of one value
      if (e->k == EK::Block && ex && ex->plain()->kind == Type::Struct && e->st->body.n == 1 && e->st->tail &&
          e->st->body[0]->k == SK::Expr) {
        e->k = EK::StructLit;
        e->args = Slice<Expr*>{&e->st->body[0]->e, 1};
        t = structLit(e, ex);
        break;
      }
      if (!fn) {
        errorAt(e->loc, "a global's initializer must be a constant expression");
        break;
      }
      t = valueOf(e->st, ex);
      if (!t) {
        errorAt(e->loc, "expression never produces a value");
        t = types.terr;
      }
      if (t->kind == Type::Struct) {
        errorAt(e->loc, "struct values of blocks and 'if' are not supported yet");
        t = types.terr;
      }
      break;
    case EK::Field:
      // Enum.Item, unless a variable has the enum's name
      if (e->a->k == EK::Name && !lookup(e->a->sym) && visible(enumBySym, e->a->sym)) {
        t = enumItem(e, visible(enumBySym, e->a->sym));
        break;
      }
      t = field(e, expr(e->a, nullptr));
      break;
    // a size, alignment or array length, of a type or of a variable
    // expression's type (never evaluated), is an untyped integer literal
    case EK::SizeOf: {
      // a lone name is a type if it names one, else a variable or field
      Sym n = e->te ? e->te->name : 0;
      if (!e->a && e->te->k == TypeExpr::Name && !e->te->params.n && !named(n) &&
          (lookup(n) || (fn && fn->owner && fieldIn(fn->owner, n)))) {
        e->a = mkExpr(EK::Name, e->te->loc);
        e->a->sym = n;
      }
      if (e->a && !varPath(e->a)) {
        errorAt(e->a->loc, "the operand of '%s' is a type or a variable, its fields and elements", tokName(e->op));
        break;
      }
      Type* st = e->a ? expr(e->a, nullptr) : resolve(e->te);
      if (bad(st))
        break;
      complete(st);
      if (e->op == T_COUNTOF && st->plain()->kind != Type::Array) {
        errorAt(e->loc, "countof needs an array, not '%s'", typeName(st));
        break;
      }
      e->k = EK::Int;
      e->neg = false;
      e->ival = e->op == T_SIZEOF ? st->size() : e->op == T_ALIGNOF ? st->align()
                                                                    : st->plain()->len;
      e->a = nullptr;
      t = litType(e, ex);
      break;
    }
    case EK::Addr: t = e->ty; break;
    case EK::ArrayLit:
      if (!ex || ex->kind != Type::Array) {
        errorAt(e->loc, "an array literal needs an array type from its declaration");
        for (Expr* x : e->args)
          expr(x, nullptr);
        break;
      }
      if (e->args.n > ex->len)
        errorAt(e->loc, "%u elements for '%s'", e->args.n, typeName(ex));
      for (Expr* x : e->args)
        same(x->loc, init(x, ex->elem), ex->elem);
      t = ex;
      break;
    case EK::StructLit: t = structLit(e, ex); break;
    }
    e->ty = t;
    return t;
  }

  static bool isMulti(Type* t) { return t && t->kind == Type::Struct && t->sd->multi; }
  bool discard(Expr* x) { return x->k == EK::Name && x->sym == symDiscard; }
  // the results of a call taken apart by n targets, null if it has not
  // that many
  Type* results(Expr* e, u32 n, Type* t = nullptr) {
    if (e->k == EK::Call)
      e->multiOk = true;
    if (!t)
      t = value(e, nullptr);
    if (bad(t))
      return nullptr;
    if (!isMulti(t)) {
      errorAt(e->loc, "%u targets for one value of '%s'", n, typeName(t));
      return nullptr;
    }
    if (t->params.n != n) {
      errorAt(e->loc, "%u targets for the %u results '%s'", n, t->params.n, typeName(t));
      return nullptr;
    }
    return t;
  }

  // assignment target: the variable or array written to is not read
  Type* lvalue(Expr* l) {
    if (l->k == EK::Name)
      if (int r = implicitField(l))
        return l->ty = r == 1 ? field(l, expr(l->a, nullptr)) : types.terr;
    if (l->k == EK::Name) {
      Var* v = name(l);
      if (v)
        v->written = true;
      return l->ty = v ? v->ty : types.terr;
    }
    if (l->k == EK::Index) {
      Expr* b = l->a;
      bool arr = b->k == EK::Index || b->k == EK::Field || (b->k == EK::Name && lookup(b->sym) && lookup(b->sym)->ty->kind == Type::Array);
      return l->ty = index(l, arr ? lvalue(b) : expr(b, nullptr));
    }
    // a field of a struct variable writes the variable, through a pointer not
    if (l->k == EK::Field) {
      Expr* b = l->a;
      bool val = b->k == EK::Field || b->k == EK::Index || (b->k == EK::Name && lookup(b->sym) && lookup(b->sym)->ty->kind == Type::Struct);
      return l->ty = field(l, val ? lvalue(b) : expr(b, nullptr));
    }
    return expr(l, nullptr);
  }

  static Var* rootVar(Expr* l) {
    while ((l->k == EK::Index || l->k == EK::Field) && l->a->ty && (l->a->ty->kind == Type::Array || l->a->ty->kind == Type::Struct))
      l = l->a;
    return l->k == EK::Name ? l->var : nullptr;
  }

  void assignable(Expr* l) {
    switch (l->k) {
    case EK::Name:
      if (l->var && !l->var->mut) {
        l->var->written = false;
        errorAt(l->loc, "cannot assign to const '%s'", S(l->var->name));
        noteAt(l->var->loc, "'%s' declared here", S(l->var->name));
      }
      break;
    case EK::Index:
      if (l->a->ty && l->a->ty->kind == Type::Array)
        assignable(l->a);
      break;
    case EK::Field:
      if (l->a->ty && l->a->ty->kind == Type::Struct)
        assignable(l->a);
      break;
    case EK::Deref: break;
    default: errorAt(l->loc, "invalid assignment target");
    }
  }

  Var* newVar(Sym nm, Loc l, Type* t, bool mut, bool param) {
    if (warnEnabled(W_SHADOW))
      if (Var* prev = lookupLocal(nm)) {
        warnAt(W_SHADOW, l, "declaration of '%s' shadows a previous local", S(nm));
        noteAt(prev->loc, "previous declaration is here");
      }
    Var* v = m.A.make<Var>();
    v->name = nm;
    v->loc = l;
    v->ty = t;
    v->mut = mut;
    v->param = param;
    v->mem = t->kind == Type::Array || t->kind == Type::Struct || t->vol;
    v->id = fn->vars.n;
    fn->vars.push(v);
    scope.push(ScopeEnt{nm, v});
    return v;
  }
  // control never reaches the statement following s (not taken so for an
  // inline switch's case, the others may continue)
  static bool terminates(Stmt* s) {
    switch (s->k) {
    case SK::Return:
    case SK::Throw:
    case SK::Break:
    case SK::Continue: return true;
    case SK::Block:
      if (s->op == T_INLINE)
        return false;
      for (Stmt* b : s->body)
        if (terminates(b))
          return true;
      return false;
    case SK::If: return s->else_ && terminates(s->then_) && terminates(s->else_);
    // every way through, the default included, ends without a break out
    case SK::Switch: {
      bool def = false;
      for (Case& c : s->cases) {
        def |= !c.labels.n;
        if (!terminates(c.body) || breaksOut(c.body))
          return false;
      }
      return def;
    }
    default: return false;
    }
  }
  // a break in s leaves the switch s is in (not one of a nested loop or switch)
  static bool breaksOut(Stmt* s) {
    switch (s->k) {
    case SK::Break: return !s->name;
    case SK::Block:
      for (Stmt* b : s->body)
        if (breaksOut(b))
          return true;
      return false;
    case SK::If: return breaksOut(s->then_) || (s->else_ && breaksOut(s->else_));
    default: return false;
    }
  }

  // the value expression ending a block, if it is a plain expression
  static Expr* tailExpr(Stmt* s) {
    if (s->k == SK::Expr)
      return s->e;
    if (s->k == SK::Block && s->tail)
      return tailExpr(s->body[s->body.n - 1]);
    return nullptr;
  }
  static Loc tailLoc(Stmt* s) {
    Expr* e = tailExpr(s);
    return e ? e->loc : s->loc;
  }

  // statements of a block; with val, the type of its value, or null when
  // control never reaches its end
  Type* block(Stmt* s, bool val, Type* ex) {
    u32 mark = scope.n;
    bool dead = false, warned = false;
    Type* t = nullptr;
    for (u32 k = 0; k < s->body.n; k++) {
      Stmt* b = s->body[k];
      if (dead && !warned) {
        warnAt(W_UNREACHABLE_CODE, b->loc, "code will never be executed");
        warned = true;
      }
      if (val && s->tail && k + 1 == s->body.n)
        t = valueOf(b, ex);
      else
        stmt(b);
      dead |= terminates(b);
    }
    scope.resize(mark);
    if (val && !s->tail && !dead) {
      errorAt(s->end.line ? s->end : s->loc, "block has no value, its last statement ends with ';' or is not an expression");
      t = types.terr;
    }
    return t;
  }

  // type of a valued Block, If or tail expression, null if it diverges
  Type* valueOf(Stmt* s, Type* ex) {
    Type* t = types.terr;
    switch (s->k) {
    case SK::Expr:
      // a function's results from a call ending its body
      if (isMulti(ex) && s->e->k == EK::Call)
        s->e->multiOk = true;
      t = value(s->e, ex);
      break;
    case SK::Block: t = block(s, true, ex); break;
    case SK::If: {
      cond(s->e);
      if (!s->else_) {
        valueOf(s->then_, ex);
        errorAt(s->loc, "'if' used as a value needs an 'else'");
        break;
      }
      // an untyped literal branch takes the type of the other one
      Expr *te = tailExpr(s->then_), *ee = tailExpr(s->else_);
      Type *tt, *et;
      if (te && isLit(te) && !(ee && isLit(ee))) {
        et = valueOf(s->else_, ex);
        tt = valueOf(s->then_, et ? et : ex);
      } else {
        tt = valueOf(s->then_, ex);
        et = valueOf(s->else_, tt ? tt : ex);
      }
      t = tt ? tt : et;
      if (tt && et)
        same(tailLoc(s->else_), et, tt);
      break;
    }
    default: fatal("internal: statement has no value");
    }
    s->ty = t;
    return t;
  }

  // a declaration of one name; typed: its initializer's type, checked already
  void let(Stmt* s, Type* typed) {
    Type* t = s->te ? resolve(s->te) : nullptr;
    u32 mark = errorCount();
    if (s->e) {
      Type* it = typed ? typed : init(s->e, t);
      if (t)
        same(s->e->loc, it, t);
      else
        t = it;
      if (noCopy(t))
        copied(s->e->loc, t);
    } else if (!s->ctor) {
      if (!s->mut)
        errorAt(s->loc, "'const' needs an initializer");
      if (!t) {
        errorAt(s->loc, "'auto' needs an initializer");
        t = types.terr;
      }
    }
    s->var = newVar(s->name, s->loc, t, s->mut, false);
    // a const scalar of a constant initializer is a named constant, folded
    CVal c;
    cfail = false;
    if (!s->mut && s->e && !typed && errorCount() == mark && (t->isNum() || t->kind == Type::Bool) && !t->vol &&
        eval(s->e, c) && !c.addr) {
      fold(s->e, c);
      s->var->value = s->e;
    }
    lifetime(s, t);
  }

  void stmt(Stmt* s) {
    switch (s->k) {
    // several from a call: each its result's type, or the one declared
    case SK::Let:
      if (s->body.n) {
        Type* rt;
        if (s->te) {
          // T a, b = f(): its results, or one for the last of a declarator list
          Type* t = resolve(s->te);
          s->e->multiOk = true;
          Type* it = value(s->e, t);
          if (!isMulti(it)) {
            s->e->multiOk = false;
            Stmt* last = s->body[s->body.n - 1];
            last->e = s->e;
            s->e = nullptr;
            bool mut = s->body[0]->mut;
            for (Stmt* v : s->body) {
              v->te = s->te;
              v->mut = mut;
              let(v, v == last ? it : nullptr);
            }
            break;
          }
          rt = results(s->e, s->body.n, it);
        } else
          rt = results(s->e, s->body.n);
        for (u32 k = 0; k < s->body.n; k++) {
          Stmt* v = s->body[k];
          if (v->name == symDiscard && !v->te)
            continue;
          Type* t = rt ? rt->params[k] : types.terr;
          if (v->te) {
            Type* dt = resolve(v->te);
            if (rt)
              same(v->loc, t, dt);
            t = dt;
          }
          v->var = newVar(v->name, v->loc, t, v->mut, false);
          v->var->written = true;
        }
        break;
      }
      let(s, nullptr);
      break;
    case SK::Assign:
      if (s->list.n) {
        Type* rt = results(s->e, s->list.n);
        for (u32 k = 0; k < s->list.n; k++) {
          Expr* l = s->list[k];
          if (discard(l) && !lookup(symDiscard))
            continue;
          Type* lt = lvalue(l);
          assignable(l);
          if (rt)
            same(l->loc, rt->params[k], lt);
        }
        break;
      } else {
        Type* lt = lvalue(s->lhs);
        assignable(s->lhs);
        if (s->op != T_EOF)
          if (Var* v = rootVar(s->lhs))
            v->read = true;
        if (lt->kind == Type::Array) {
          errorAt(s->lhs->loc, "cannot assign whole arrays");
          lt = types.terr;
        }
        if (noCopy(lt))
          copied(s->lhs->loc, lt);
        bool rot = s->op == T_ROTL || s->op == T_ROTR;
        if (s->op == T_SHL || s->op == T_SHR || rot) {
          Type* rt = value(s->e, nullptr);
          if ((!bad(lt) && !lt->isArith()) || (!bad(rt) && !rt->isArith()))
            errorAt(s->loc, "%s needs integer operands", rot ? "rotate" : "shift");
          if (!rot)
            checkShift(s->e, lt);
        } else {
          same(s->e->loc, value(s->e, bad(lt) ? nullptr : lt), lt);
          bool fop = s->op == T_PLUS || s->op == T_MINUS || s->op == T_STAR || s->op == T_SLASH;
          if (s->op != T_EOF && !bad(lt) && !lt->isArith() && !(lt->isFloat() && fop) && !(isFlags(lt) && bitOp(s->op)))
            errorAt(s->loc, "compound assignment '%s=' on '%s'", tokName(s->op), typeName(lt));
          if (lt->isInt())
            checkDivisor(s->op, s->e);
        }
        break;
      }
    case SK::Expr:
      if (s->e->k == EK::Call) {
        s->e->multiOk = true;
        expr(s->e, nullptr);
      } else {
        value(s->e, nullptr);
        warnAt(W_UNUSED_VALUE, s->e->loc, "expression result unused");
      }
      break;
    case SK::If:
      cond(s->e);
      stmt(s->then_);
      if (s->else_)
        stmt(s->else_);
      break;
    case SK::While:
      cond(s->e);
      loopBody(s, s->then_);
      break;
    case SK::Inline: loopBody(s, nullptr); break;
    case SK::Switch: switchStmt(s); break;
    case SK::TypeSwitch: typeSwitch(s); break;
    case SK::Return:
      if (deferDepth)
        errorAt(s->loc, "cannot return from a deferred statement");
      if (s->list.n) {
        // return a, b; of the results
        if (!isMulti(fn->ret) || fn->ret->params.n != s->list.n) {
          if (!bad(fn->ret))
            errorAt(s->loc, "'%s' returns '%s', not %u values", S(fn->name), typeName(fn->ret), s->list.n);
          for (Expr* x : s->list)
            expr(x, nullptr);
          break;
        }
        for (u32 k = 0; k < s->list.n; k++)
          same(s->list[k]->loc, value(s->list[k], fn->ret->params[k]), fn->ret->params[k]);
      } else if (fn->ret->kind == Type::Void) {
        if (s->e) {
          errorAt(s->e->loc, "'%s' does not return a value", S(fn->name));
          expr(s->e, nullptr);
        }
      } else if (!s->e) {
        errorAt(s->loc, "'%s' must return a '%s'", S(fn->name), typeName(fn->ret));
      } else {
        // the results of a call of the same ones pass on
        if (isMulti(fn->ret) && s->e->k == EK::Call)
          s->e->multiOk = true;
        same(s->e->loc, value(s->e, fn->ret), fn->ret);
      }
      break;
    case SK::Break:
    case SK::Continue:
      if (s->name) {
        for (u32 k = loopStmts.n; k-- > 0;)
          if (loopStmts[k]->name == s->name) {
            s->then_ = loopStmts[k];
            break;
          }
        if (!s->then_)
          errorAt(s->loc, "no enclosing loop is labelled '%s'", S(s->name));
      } else if (s->k == SK::Break ? !breaks : !loops)
        errorAt(s->loc, s->k == SK::Break ? "'break' outside of a loop or switch" : "'continue' outside of a loop");
      break;
    case SK::Block: block(s, false, nullptr); break;
    // the deferred statement runs on leaving: no return, and no break or
    // continue past its own loops
    case SK::Defer: {
      Vec<Stmt*> outer;
      for (Stmt* l : loopStmts)
        outer.push(l);
      loopStmts.clear();
      int lo = loops, br = breaks;
      loops = breaks = 0;
      deferDepth++;
      stmt(s->then_);
      deferDepth--;
      loops = lo;
      breaks = br;
      for (Stmt* l : outer)
        loopStmts.push(l);
      break;
    }
    // the overlay: a call of the runtime's __rv_throw(msg), which does not return
    case SK::Throw: {
      Sym rt = strtab.intern("__rv_throw");
      if (!findFn(rt)) {
        errorAt(s->loc, "throw needs the runtime function '__rv_throw' (lib/std.rv)");
        expr(s->e, nullptr);
        break;
      }
      Expr* c = m.A.make<Expr>();
      c->k = EK::Call;
      c->loc = s->loc;
      c->sym = rt;
      Vec<Expr*> args;
      args.push(s->e);
      c->args = m.A.slice(args);
      s->e = c;
      expr(c, nullptr);
      break;
    }
    }
  }

  // a local of a struct with constructors is constructed: T x(args), or by
  // the one without arguments; one with a destructor is destroyed when
  // its block is left (a deferred call)
  void lifetime(Stmt* s, Type* t) {
    Type* p = t->plain();
    Type* e = p;
    while (e->kind == Type::Array)
      e = e->elem->plain();
    if (e->kind != Type::Struct) {
      if (s->ctor && !e->isErr())
        errorAt(s->loc, "'%s' has no constructor", typeName(t));
      return;
    }
    StructDecl* d = e->sd;
    // a local constructed or destroyed does its work by living
    if (s->var && (hasCtors(d) || needsDtor(d)))
      s->var->read = true;
    if (e != p) {
      if (hasCtors(d) || needsDtor(d))
        errorAt(s->loc, "arrays of '%s', which has a constructor or destructor, are not supported yet", S(d->name));
      return;
    }
    if (s->ctor && !hasCtors(d)) {
      errorAt(s->loc, "'%s' has no constructor", S(d->name));
      return;
    }
    Expr* self = mkExpr(EK::AddrOf, s->loc);
    self->a = mkExpr(EK::Name, s->loc);
    self->a->sym = s->name;
    self->a->var = s->var;
    self->a->ty = t;
    self->ty = types.ptr(t);
    if (hasCtors(d) && !s->e) {
      Func* c = ctorFor(d, s->cargs.n);
      if (!c) {
        errorAt(s->loc, "'%s' has no constructor with %u argument%s", S(d->name), s->cargs.n, s->cargs.n == 1 ? "" : "s");
        for (Expr* a : s->cargs)
          expr(a, nullptr);
      } else {
        if (!access(d, c->mpub))
          denied(s->loc, d, "constructor", d->name);
        Expr* call = mkExpr(EK::Call, s->loc);
        call->fn = c;
        Vec<Expr*> args;
        args.push(self);
        for (Expr* a : s->cargs)
          args.push(a);
        call->args = m.A.slice(args);
        call->ty = resolvedCall(call, 1);
        s->lhs = call;
      }
    }
    if (needsDtor(d)) {
      if (!access(d, d->dtor->mpub))
        denied(s->loc, d, "destructor", d->name);
      d->dtor->used = true;
      Stmt* x = mkStmt(SK::Expr, s->loc);
      x->e = mkCall(d->dtor, self, s->loc);
      x->e->ty = types.tvoid;
      s->else_ = x;
    }
  }

  // a loop's body, its label distinct from those of the enclosing loops
  void loopBody(Stmt* loop, Stmt* body) {
    if (loop->name)
      for (Stmt* o : loopStmts)
        if (o->name == loop->name) {
          errorAt(loop->loc, "label '%s' is already used by an enclosing loop", S(loop->name));
          noteAt(o->loc, "enclosing loop is here");
        }
    loops++;
    breaks++;
    loopStmts.push(loop);
    if (body)
      stmt(body);
    for (Stmt* c : loop->k == SK::Inline ? loop->body : Slice<Stmt*>())
      stmt(c);
    if (loop->else_)
      stmt(loop->else_);
    loopStmts.pop();
    loops--;
    breaks--;
  }

  // the value of a case label: an integer, enum or bool constant, folded
  bool labelValue(Expr* e, i64& v) {
    CVal c;
    cfail = false;
    if (!eval(e, c) || c.addr)
      return false;
    fold(e, c);
    v = (i64)c.v;
    return true;
  }
  void switchStmt(Stmt* s) {
    Type* t = value(s->e, nullptr);
    if (!bad(t) && !t->isInt() && t->kind != Type::Bool) {
      errorAt(s->e->loc, "switch on '%s', not an integer, enum or bool", typeName(t));
      t = types.terr;
    }
    struct Lab {
      i64 v;
      Expr* e;
    };
    Vec<Lab> labs;
    Case* def = nullptr;
    breaks++;
    for (Case& c : s->cases) {
      if (!c.labels.n) {
        if (def) {
          errorAt(c.loc, "more than one 'default'");
          noteAt(def->loc, "previous 'default' is here");
        }
        def = &c;
      }
      for (Expr* l : c.labels) {
        u32 mark = errorCount();
        Type* lt = value(l, bad(t) ? nullptr : t);
        if (bad(t) || !same(l->loc, lt, t))
          continue;
        i64 v;
        if (!labelValue(l, v)) {
          if (!cfail && errorCount() == mark)
            errorAt(l->loc, "a case label must be a constant");
          continue;
        }
        labs.push(Lab{v, l});
      }
      stmt(c.body);
    }
    breaks--;
    // stable: of equal labels the first in the source comes first
    msort(labs, [](const Lab& a, const Lab& b) { return a.v < b.v; });
    for (u32 k = 1; k < labs.n; k++)
      if (labs[k].v == labs[k - 1].v) {
        errorAt(labs[k].e->loc, "duplicate case label");
        noteAt(labs[k - 1].e->loc, "previous label is here");
      }
  }

  // inline switch e { case T, U: ... }: the first case with a type (or
  // pattern, '_' any type: *_ any pointer) of e's (e is not evaluated)
  // replaces the statement, the others are only parsed
  static bool matches(TypeExpr* te, Type* t, Sema& s) {
    if (te->k == TypeExpr::Name && te->name == s.symDiscard && !te->params.n)
      return true;
    if (te->k == TypeExpr::Ptr)
      return t->kind == Type::Ptr && matches(te->elem, t->elem, s);
    return s.resolve(te) == t;
  }
  void typeSwitch(Stmt* s) {
    Type* t = expr(s->e, nullptr);
    Case* pick = nullptr;
    for (Case& c : s->cases)
      for (TypeExpr* te : c.types)
        if (matches(te, bad(t) ? types.tvoid : t, *this) && !pick && !bad(t))
          pick = &c;
    for (Case& c : s->cases)
      if (!pick && !c.types.n)
        pick = &c;
    if (!pick) {
      if (!bad(t))
        errorAt(s->e->loc, "no case of the 'inline switch' takes '%s', and it has no 'default'", typeName(t));
      s->k = SK::Block;
      s->body = Slice<Stmt*>();
      return;
    }
    *s = *pick->body;
    s->op = T_INLINE;
    block(s, false, nullptr);
  }

  void unused(Var* v) {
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
  // a declaration of a generic is unused when its variables are in every
  // instance (and every copy of an inline for)
  Vec<Var*> instVars;
  void unusedInstVars() {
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

  void run() {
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
      if (Func* prev = declare(fnBySym, f->name, f))
        redefined(f, prev, nullptr);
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
    for (u32 k = 0; k < m.funcs.n; k++) {
      Func* f = m.funcs[k];
      curFile = f->loc.file;
      fn = f;
      depth = f->depth;
      u32 mark = errorCount();
      scope.clear();
      for (Param& p : f->params)
        scope.push(ScopeEnt{p.name, p.var});
      // the value ending the body of a function with a result is returned;
      // a struct by an expression of its own
      if (f->ret->kind == Type::Struct && f->body->tail) {
        Stmt* last = f->body->k == SK::Block ? f->body->body[f->body->body.n - 1] : f->body;
        if (last->k != SK::Expr)
          errorAt(last->loc, "a struct result ends the body only as an expression, else use 'return'");
      }
      if (f->ret->kind != Type::Void && f->body->tail) {
        if (Type* t = valueOf(f->body, f->ret))
          same(tailLoc(f->body), t, f->ret);
      } else {
        stmt(f->body);
      }
      for (Var* v : f->vars)
        if (f->inst)
          instVars.push(v);
        else
          unused(v);
      if (f->inst && errorCount() > mark)
        noteAt(f->instAt, "in '%s', made here", S(f->owner ? f->owner->name : f->name));
    }
    depth = 0;
    unusedInstVars();
    // pub functions are an interface; an object needs no main
    for (Func* f : m.funcs)
      if (!f->used && !f->pub && !f->inst && S(f->name)[0] != '_')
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
};

void sema(Module& m, u32 ptrBytes, u32 maxAlign, bool program, bool freestanding) {
  types.init(ptrBytes, maxAlign);
  Sema s(m);
  s.program = program;
  s.freestanding = freestanding;
  s.run();
}
