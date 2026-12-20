// rivr - C parser: C11 declarations, statements and expressions as the typed
// syntax tree of the core language (section numbers are those of ISO C11)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "c.h"
#include "codegen/target.h"
#include "comp/fold.h"
#include "comp/ir.h"
#include <errno.h>

namespace {

#define C_KEYWORDS(X)                                                                                               \
  X(auto) X(break) X(case) X(char) X(const) X(continue) X(default) X(do) X(double) X(else) X(enum) X(extern) \
  X(float) X(for) X(goto) X(if) X(inline) X(int) X(long) X(register) X(restrict) X(return) X(short) X(signed) \
  X(sizeof) X(static) X(struct) X(switch) X(typedef) X(union) X(unsigned) X(void) X(volatile) X(while) \
  X(_Alignas) X(_Alignof) X(_Bool) X(_Noreturn) X(_Static_assert) X(_Thread_local) X(_Atomic) X(_Complex) \
  X(_Generic) X(__attribute__) X(__asm__) X(__extension__) X(__typeof__) X(__builtin_offsetof) X(__builtin_va_list) \
  X(__builtin_va_start) X(__builtin_va_end) X(__builtin_va_arg) X(__builtin_va_copy) X(_Float16)

enum Kw : u8 {
  K_NONE,
#define X(k) K_##k,
  C_KEYWORDS(X)
#undef X
};
struct KwName {
  const char* s;
  u8 k;
};
const KwName kwNames[] = {
#define X(k) {#k, K_##k},
    C_KEYWORDS(X)
#undef X
    // other spellings in headers
    {"__const", K_const},
    {"__inline", K_inline},
    {"__inline__", K_inline},
    {"__restrict", K_restrict},
    {"__restrict__", K_restrict},
    {"__signed__", K_signed},
    {"__volatile__", K_volatile},
    {"__volatile", K_volatile},
    {"__attribute", K___attribute__},
    {"__asm", K___asm__},
    {"asm", K___asm__},
    {"typeof", K___typeof__},
    {"__typeof", K___typeof__},
    {"__alignof__", K__Alignof},
    {"__thread", K__Thread_local}};

struct BuiltinName {
  const char* s;
  u8 bi;
  u8 bits;  // of the operand, 0 for long
  bool fp;
  bool same;  // the result has the operand's type, else int
};
const BuiltinName builtinNames[] = {
    {"__builtin_clz", BI_CLZ, 32, false, false}, {"__builtin_clzl", BI_CLZ, 0, false, false}, {"__builtin_clzll", BI_CLZ, 64, false, false}, {"__builtin_ctz", BI_CTZ, 32, false, false}, {"__builtin_ctzl", BI_CTZ, 0, false, false}, {"__builtin_ctzll", BI_CTZ, 64, false, false}, {"__builtin_popcount", BI_POPCOUNT, 32, false, false}, {"__builtin_popcountl", BI_POPCOUNT, 0, false, false}, {"__builtin_popcountll", BI_POPCOUNT, 64, false, false}, {"__builtin_bswap16", BI_BSWAP, 16, false, true}, {"__builtin_bswap32", BI_BSWAP, 32, false, true}, {"__builtin_bswap64", BI_BSWAP, 64, false, true}, {"__builtin_sqrt", BI_SQRT, 64, true, true}, {"__builtin_sqrtf", BI_SQRT, 32, true, true}, {"__builtin_fabs", BI_ABS, 64, true, true}, {"__builtin_fabsf", BI_ABS, 32, true, true}};

// a struct's members as written; StructDecl's fields hold what is stored,
// bit-fields as the bytes they share
struct Member_ {
  Sym name = 0;  // 0: an anonymous struct or union
  Loc loc;
  Type* ty = nullptr;
  u64 off = 0;
  i32 field = -1;  // in StructDecl::fields, -1 for a bit-field
  u32 bit = 0;     // its first bit from the start of the struct, in memory order
  u32 bits = 0;
  u32 align = 0;  // explicit member alignment (_Alignas / __attribute__((aligned)))
  u8 rank = 0;
  bool isBit = false;
  bool packed = false;
};
struct CStruct : StructDecl {
  Vec<Member_> members;
};

struct Ent {
  enum K : u8 { Var_,
                Func_,
                Typedef,
                Enum,
                Tag } k = Var_;
  Type* ty = nullptr;
  bool cnst = false;
  u8 tag = 0;
  u8 hooks = 0;  // bit 1 = constructor, bit 2 = destructor
  u8 rank = 0;
  i64 val = 0;
  Var* var = nullptr;
  Func* fn = nullptr;
  u32 depth = 0;
  Loc loc;
};

// an object or function of external linkage, shared by the files
struct Extern {
  Sym name = 0;
  Var* var = nullptr;
  Func* fn = nullptr;
  bool defined = false, tentative = false, used = false;
  Expr* init = nullptr;
  Loc useLoc;
};

struct Param_ {
  Sym name;
  Type* ty;
  Loc loc;
  u8 rank = 0;
};
struct Declor {
  Sym name = 0;
  Loc loc;
  Type* ty = nullptr;
  bool cnst = false;
  Vec<Param_> params;
};
struct Spec {
  Type* ty = nullptr;
  bool cnst = false, inl = false, ctor = false, dtor = false, packed = false, isConst = false, isPure = false,
       tls = false;
  u32 align = 0;  // _Alignas / __attribute__((aligned))
  Sym section = 0;
  u8 store = K_NONE, rank = 0;
};

struct CParser {
  const Target& T;
  Module& m;
  Arena& A;
  bool object, allowUndef;
  Vec<CTok> toks;
  u32 at = 0;
  Vec<u8> kw, bname;
  Vec<Extern*> externs;   // by name
  Vec<Ent*> names, tags;  // the visible declaration of each name
  struct Undo {
    Sym s;
    bool tag;
    Ent* old;
  };
  Vec<Undo> undo;
  u32 depth = 0;
  Type *tchar, *tlong, *tulong, *tdots, *tnoproto, *tldouble, *tvalist, *tvaTag = nullptr;
  Vec<Pair<Type*, Type*>> fnTypes;  // a function's type (void of elem) by its pointer's
  u32 statics = 0;

  // the function being read
  Func* fn = nullptr;
  struct Sw {
    Type* ty;
    struct Item {
      Expr *lo, *hi;  // null for default
      Stmt* label;
    };
    Vec<Item> items;
    Vec<Stmt*> breaks;
  };
  Vec<Sw*> ctl;  // the enclosing loops (null) and switches
  struct LabelRef {
    Sym name;
    Stmt* label;
    bool defined;
    Loc loc;
  };
  Vec<LabelRef> labels;
  bool jumps = false;
  Vec<Stmt*> hoisted;
  SymSet symSet;
  struct BitRef {
    Expr* unit;
    u32 shift, bits;
    bool byByte = false;
    bool vol = false;
  };
  Vec<BitRef> bitRefs;
  Type* bitUnion[4] = {};
  struct VlaInfo {
    Type* ty;
    Expr* lenExpr;
    Var* lenVar;
  };
  Vec<VlaInfo> vlaTypes;
  VlaInfo* vlaOf(Type* t) {
    if (!t || t->kind != Type::Array || t->len)
      return nullptr;
    for (VlaInfo& v : vlaTypes)
      if (v.ty == t)
        return &v;
    return nullptr;
  }
  bool isVla(Type* t) { return vlaOf(t) != nullptr; }
  Type* vlaArray(Type* elem, Expr* lenExpr) {
    Type* t = types.A.make<Type>();
    t->kind = Type::Array;
    t->elem = elem;
    t->len = 0;
    vlaTypes.push(VlaInfo{t, lenExpr, nullptr});
    return t;
  }
  Expr* vlaPtr(Expr* e) { return e->k == EK::Cast && isVla(e->ty) ? e->a : e; }
  Expr* mkVlaExpr(Expr* ptr, Type* vlaTy, const Loc& l) {
    Expr* x = mk(EK::Cast, vlaTy, l);
    x->a = ptr;
    return x;
  }
  void materializeVla(Type* t, Vec<Stmt*>& out, const Loc& l) {
    if (!t)
      return;
    if (t->kind == Type::Ptr) {
      materializeVla(t->elem, out, l);
      return;
    }
    if (VlaInfo* vi = vlaOf(t)) {
      if (!vi->lenVar) {
        Var* lv = newVar(strtab.internf("__vla_len_%u", statics++), tuintptr(), l);
        out.push(let(lv, convert(vi->lenExpr, tuintptr(), "array size"), l));
        vi->lenVar = lv;
      }
      materializeVla(t->elem, out, l);
    }
  }
  Expr* vlaSize(Type* t, const Loc& l) {
    if (VlaInfo* vi = vlaOf(t)) {
      Expr* len = vi->lenVar ? nameOf(vi->lenVar, l) : convert(vi->lenExpr, tuintptr(), "array size");
      Expr* es = vlaSize(t->elem, l);
      return mkBin(T_STAR, len, es, tuintptr(), l);
    }
    return num(t->size(), tuintptr(), l);
  }
  u32 parseDepth = 0;
  struct Depth {
    CParser& p;
    Depth(CParser& x, const Loc& l) : p(x) {
      if (++p.parseDepth > 512)
        cError(l, "nesting too deep");
    }
    ~Depth() { p.parseDepth--; }
  };

  CParser(const Target& t, Module& mod, bool obj, bool undef)
      : T(t), m(mod), A(mod.A), object(obj), allowUndef(undef) {
    for (const KwName& k : kwNames)
      setAt(kw, strtab.intern(k.s), k.k);
    for (u32 k = 0; k < countof(builtinNames); k++)
      setAt(bname, strtab.intern(builtinNames[k].s), (u8)(k + 1));
    tchar = cUnsignedChar(T) ? types.tu8 : types.ti8;
    bool l64 = types.ptrBytes == 8 && !T.pe;
    tlong = l64 ? types.ti64 : types.ti32;
    tulong = l64 ? types.tu64 : types.tu32;
    tdots = types.A.make<Type>();
    tnoproto = types.A.make<Type>();
    tldouble = types.A.make<Type>();
    tldouble->kind = Type::Float;
    tldouble->bits = 128;
    if (T.cc == CC_SYSV_X64 || T.cc == CC_AAPCS64) {
      CStruct* vs = A.make<CStruct>();
      vs->name = strtab.intern("__rivr_va_tag");
      vs->size = T.cc == CC_AAPCS64 ? 32 : 24;
      vs->align = 8;
      vs->state = 2;
      Vec<Field> fs;
      auto addF = [&](const char* nm, Type* fty, u64 off) {
        Field f;
        f.name = strtab.intern(nm);
        f.ty = fty;
        f.off = off;
        fs.push(f);
        Member_ mb;
        mb.name = f.name;
        mb.ty = fty;
        mb.off = off;
        mb.field = (i32)fs.n - 1;
        vs->members.push(mb);
      };
      if (T.cc == CC_SYSV_X64) {
        addF("gp_offset", types.tu32, 0);
        addF("fp_offset", types.tu32, 4);
        addF("overflow_arg_area", types.ptr(types.tu8), 8);
        addF("reg_save_area", types.ptr(types.tu8), 16);
      } else {
        addF("__stack", types.ptr(types.tu8), 0);
        addF("__gr_top", types.ptr(types.tu8), 8);
        addF("__vr_top", types.ptr(types.tu8), 16);
        addF("__gr_offs", types.ti32, 24);
        addF("__vr_offs", types.ti32, 28);
      }
      vs->fields = A.slice(fs);
      tvaTag = types.A.make<Type>();
      tvaTag->kind = Type::Struct;
      tvaTag->sd = vs;
      vs->ty = tvaTag;
      tvalist = T.cc == CC_AAPCS64 ? tvaTag : types.array(tvaTag, 1);
    } else {
      tvalist = types.ptr(types.tvoid);
    }
    // rivr's exported functions and globals are visible to C
    for (Func* f : m.funcs)
      if (f->pub && f->checked && f->ty) {
        Extern* x = ext(f->name);
        x->fn = f;
        x->defined = true;
      }
    for (Stmt* s : m.globals)
      if (s->var && s->var->pub) {
        Extern* x = ext(s->var->name);
        x->var = s->var;
        x->defined = true;
      }
  }
  static void setAt(Vec<u8>& v, Sym s, u8 x) {
    if (v.n <= s)
      v.resize(s + 1);
    v[s] = x;
  }
  Extern* ext(Sym s) {
    if (externs.n <= s)
      externs.resize(s + 1);
    if (!externs[s]) {
      externs[s] = A.make<Extern>();
      externs[s]->name = s;
    }
    return externs[s];
  }

  // --- tokens ---
  const CTok& peek(u32 n = 0) const {
    static const CTok end;
    return at + n < toks.n ? toks[at + n] : end;
  }
  u16 k(u32 n = 0) const { return peek(n).k; }
  u8 key(u32 n = 0) const {
    const CTok& t = peek(n);
    return t.k == T_IDENT && t.s < kw.n ? kw[t.s] : (u8)K_NONE;
  }
  Loc loc() const { return at < toks.n ? toks[at].loc : toks.n ? toks[toks.n - 1].loc
                                                               : Loc(); }
  bool accept(u16 t) {
    if (k() != t)
      return false;
    at++;
    return true;
  }
  bool acceptKey(u8 w) {
    if (key() != w)
      return false;
    at++;
    return true;
  }
  void expect(u16 t) {
    if (!accept(t))
      cError(loc(), "expected %s, found '%s'", tokName((Tok)t), at < toks.n ? S(peek().s) : "end of file");
  }
  Sym ident(const char* what) {
    if (k() != T_IDENT || key())
      cError(loc(), "expected %s, found '%s'", what, at < toks.n ? S(peek().s) : "end of file");
    return toks[at++].s;
  }
  // from '(' past its ')'
  void skipParens() {
    Loc l = loc();
    u32 nest = 0;
    do {
      if (at >= toks.n)
        cError(l, "unbalanced '('");
      nest += k() == T_LPAREN;
      nest -= k() == T_RPAREN;
      at++;
    } while (nest);
  }

  // --- scopes ---
  static Ent* get(const Vec<Ent*>& v, Sym s) { return s < v.n ? v[s] : nullptr; }
  Ent* bind(Sym s, Ent::K kind, Type* ty, const Loc& l) {
    Ent* e = A.make<Ent>();
    e->k = kind;
    e->ty = ty;
    e->depth = depth;
    e->loc = l;
    Vec<Ent*>& v = kind == Ent::Tag ? tags : names;
    if (v.n <= s)
      v.resize(s + 1);
    if (kind != Ent::Tag && v[s] && v[s]->depth == depth && !(kind == v[s]->k && (kind == Ent::Func_ || kind == Ent::Var_ || (kind == Ent::Typedef && ty == v[s]->ty))))
      cError(l, "redefinition of '%s'", S(s));
    undo.push(Undo{s, kind == Ent::Tag, v[s]});
    v[s] = e;
    return e;
  }
  u32 enter() {
    depth++;
    return undo.n;
  }
  void leave(u32 mark) {
    while (undo.n > mark) {
      Undo& u = undo.back();
      (u.tag ? tags : names)[u.s] = u.old;
      undo.pop();
    }
    depth--;
  }

  // --- types ---
  static bool isFnType(Type* t) { return t->kind == Type::Void && t->elem; }
  Type* fnTypeOf(Type* f) {
    for (auto& p : fnTypes)
      if (p.first == f)
        return p.second;
    Type* t = types.A.make<Type>();
    t->elem = f;
    fnTypes.push(makePair(f, t));
    return t;
  }
  // a pointer to a function is the core language's function value
  static Type* ptrTo(Type* t) { return isFnType(t) ? t->elem : types.ptr(t); }
  static bool isPtr(Type* t) { return t->kind == Type::Ptr || t->kind == Type::Fn; }
  static bool isInt(Type* t) { return t->kind == Type::Int || t->kind == Type::Bool; }
  static bool isScalar(Type* t) { return isInt(t) || t->isFloat() || isPtr(t); }
  bool variadic(Type* f) const { return f->params.n && f->params.back() == tdots; }
  bool noproto(Type* f) const { return f->params.n && f->params.back() == tnoproto; }
  bool complete(Type* t) {
    if (t->kind == Type::Array)
      return (t->len || isVla(t)) && complete(t->elem);
    return t->kind == Type::Struct ? t->sd->state == 2 : t->kind != Type::Void;
  }
  const char* tn(Type* t) { return typeName(t); }
  void needComplete(Type* t, const Loc& l) {
    if (!complete(t))
      cError(l, "the type %s is incomplete here", isFnType(t) ? "of a function" : tn(t));
  }
  u32 unevalDepth = 0;
  void noLongDouble(Type* t, const Loc& l) {
    if (!unevalDepth && t->plain() == tldouble)
      cError(l, "long double is not supported yet");
  }

  bool isType(u32 n = 0) const {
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
    case K__Float16: return true;
    default: return false;
    }
    if (k(n) != T_IDENT)
      return false;
    Ent* e = get(names, peek(n).s);
    return e && e->k == Ent::Typedef;
  }

  // attributes that only advise are skipped; layout/linkage ones are parsed
  // or rejected when unsupported
  void attributes(Spec* sp = nullptr) {
    while (key() == K___attribute__) {
      at++;
      if (!accept(T_LPAREN))
        continue;
      if (!accept(T_LPAREN)) {
        // malformed single paren: skip to matching ')'
        u32 d = 1;
        while (d && k() != T_EOF) {
          d += k() == T_LPAREN;
          d -= k() == T_RPAREN;
          at++;
        }
        continue;
      }
      while (k() != T_RPAREN && k() != T_EOF) {
        if (accept(T_COMMA))
          continue;
        if (k() != T_IDENT) {
          if (k() == T_LPAREN)
            skipParens();
          else
            at++;
          continue;
        }
        Loc al = loc();
        std::string_view s = S(toks[at++].s);
        if (s.size() > 4 && s.substr(0, 2) == "__" && s.substr(s.size() - 2) == "__")
          s = s.substr(2, s.size() - 4);
        if (s == "constructor") {
          if (k() == T_LPAREN)
            skipParens();
          if (sp)
            sp->ctor = true;
        } else if (s == "destructor") {
          if (k() == T_LPAREN)
            skipParens();
          if (sp)
            sp->dtor = true;
        } else if (s == "always_inline") {
          if (sp)
            sp->inl = true;
        } else if (s == "const") {
          if (sp)
            sp->isConst = true;
        } else if (s == "pure") {
          if (sp)
            sp->isPure = true;
        } else if (s == "packed") {
          if (sp)
            sp->packed = true;
        } else if (s == "aligned") {
          u32 n = 16;  // default max fundamental alignment
          if (accept(T_LPAREN)) {
            i64 v = constInt("an alignment");
            expect(T_RPAREN);
            if (v <= 0 || (v & (v - 1)) || v > (1ll << 28))
              cError(al, "not a valid alignment");
            n = (u32)v;
          }
          if (sp && n > sp->align)
            sp->align = n;
        } else if (s == "section") {
          if (accept(T_LPAREN)) {
            if (k() != T_STR)
              cError(loc(), "expected a section name string");
            Sym sec = string()->sym;
            expect(T_RPAREN);
            if (sp)
              sp->section = sec;
          }
        } else {
          for (const char* bad : {"weak", "alias", "vector_size", "mode", "cleanup", "ms_abi", "regparm", "fastcall", "stdcall"})
            if (s == bad)
              cError(al, "the attribute '%s' is not supported yet", bad);
          if (k() == T_LPAREN)
            skipParens();
        }
      }
      accept(T_RPAREN);
      accept(T_RPAREN);
    }
  }

  void specifiers(Spec& sp) {
    u32 nlong = 0, nshort = 0, nchar = 0, nint = 0, sign = 0, uns = 0, flt = 0, dbl = 0, boolean = 0, vd = 0;
    bool vol = false, atom = false;
    Type* ty = nullptr;
    Loc l = loc();
    for (;; at++) {
      attributes(&sp);
      switch (key()) {
      case K_typedef:
      case K_extern:
      case K_static:
      case K_auto:
      case K_register:
        if (sp.store)
          cError(loc(), "more than one storage class");
        sp.store = key();
        continue;
      case K_inline: sp.inl = true; continue;
      case K_const: sp.cnst = true; continue;
      case K_volatile: vol = true; continue;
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
      case K__Bool: boolean++; continue;
      case K_void: vd++; continue;
      case K___builtin_va_list: ty = tvalist; continue;
      case K__Float16: ty = types.tf16; continue;
      case K__Alignas: {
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
      case K__Thread_local: {
        if (sp.tls)
          cError(loc(), "duplicate '_Thread_local'");
        std::string_view tn_ = T.name;
        bool hasTls = !T.pe && !T.macho && (tn_ == "x86-64" || tn_ == "arm64" || tn_ == "rv64");
        if (!hasTls)
          cError(loc(), "'_Thread_local' is not supported on target '%s'", T.name);
        sp.tls = true;
        continue;
      }
      case K__Complex: cError(loc(), "'%s' is not supported yet", S(peek().s));
      case K_struct:
      case K_union:
        ty = structType();
        at--;
        continue;
      case K_enum:
        ty = enumType();
        at--;
        continue;
      case K___typeof__: {
        at++;
        expect(T_LPAREN);
        if (isType()) {
          ty = typeName_(&sp.rank);
        } else {
          unevalDepth++;
          Expr* te = expr();
          ty = te->ty;
          sp.rank = te->cRank;
          unevalDepth--;
        }
        if (k() != T_RPAREN)
          expect(T_RPAREN);
        continue;
      }
      default: break;
      }
      if (k() == T_IDENT && !key() && !ty && !(nlong | nshort | nchar | nint | sign | uns | flt | dbl | boolean | vd)) {
        Ent* e = get(names, peek().s);
        if (e && e->k == Ent::Typedef) {
          ty = e->ty;
          sp.cnst |= e->cnst;
          sp.rank = e->rank;
          continue;
        }
      }
      break;
    }
    if (sp.tls && sp.store && sp.store != K_static && sp.store != K_extern)
      cError(l, "'_Thread_local' can only be combined with 'static' or 'extern'");
    u32 basic = nlong + nshort + nchar + nint + sign + uns + flt + dbl + boolean + vd;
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
    sp.ty = atom ? atomicType(ty, l) : vol ? types.volat(ty)
                                           : ty;
  }

  Type* enumType() {
    at++;
    attributes();
    Loc l = loc();
    Sym tag = k() == T_IDENT && !key() ? toks[at++].s : 0;
    if (!accept(T_LBRACE)) {
      Ent* e = tag ? get(tags, tag) : nullptr;
      if (!e || e->tag != K_enum)
        cError(l, "unknown enum '%s'", S(tag));
      return e->ty;
    }
    // 6.7.2.2: the constants are int, the type is one that holds them
    i64 v = 0;
    bool neg = false;
    Vec<Ent*> es;
    while (k() != T_RBRACE) {
      Loc nl = loc();
      Sym s = ident("an enumeration constant");
      attributes();
      if (accept(T_ASSIGN))
        v = constInt("an enumeration constant's value");
      if (v < INT32_MIN || v > (i64)UINT32_MAX)
        cError(nl, "the value of '%s' does not fit an int", S(s));
      neg |= v < 0;
      Ent* e = bind(s, Ent::Enum, v > INT32_MAX ? types.tu32 : types.ti32, nl);
      e->val = v++;
      es.push(e);
      if (!accept(T_COMMA))
        break;
    }
    expect(T_RBRACE);
    attributes();
    Type* t = neg ? types.ti32 : types.tu32;
    if (tag) {
      Ent* e = bind(tag, Ent::Tag, t, l);
      e->tag = K_enum;
    }
    return t;
  }

  Type* structType() {
    Depth _d(*this, loc());
    u8 what = key();
    at++;
    Spec ssp;
    attributes(&ssp);
    Loc l = loc();
    Sym tag = k() == T_IDENT && !key() ? toks[at++].s : 0;
    bool def = k() == T_LBRACE;
    Ent* e = tag ? get(tags, tag) : nullptr;
    // a definition, or 'struct S;', declares the tag in this scope
    if (e && e->depth != depth && (def || k() == T_SEMI))
      e = nullptr;
    if (e && e->tag != what)
      cError(l, "'%s' is another kind of tag", S(tag));
    if (!tag && !def)
      cError(l, "expected a tag or '{'");
    Type* t;
    if (e) {
      t = e->ty;
    } else {
      CStruct* d = A.make<CStruct>();
      d->name = tag ? tag : strtab.intern("anonymous");
      d->loc = l;
      d->isUnion = what == K_union;
      t = types.A.make<Type>();
      t->kind = Type::Struct;
      t->sd = d;
      d->ty = t;
      if (tag)
        bind(tag, Ent::Tag, t, l)->tag = what;
    }
    if (def) {
      if (t->sd->state)
        cError(l, "redefinition of '%s'", S(tag));
      CStruct* d = (CStruct*)t->sd;
      members(d, ssp.packed);
      bool wasPacked = ssp.packed;
      attributes(&ssp);
      if (ssp.packed && !wasPacked)
        layoutStruct(d, true);
      u32 keep = 0;
      for (u32 i = 0; i < d->members.n; i++)
        if (d->members[i].name || !d->members[i].isBit)
          d->members[keep++] = d->members[i];
      d->members.n = keep;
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

  static constexpr u64 MAX_OBJ_SIZE = 1ull << 30;
  static constexpr u64 MAX_OBJ_BITS = MAX_OBJ_SIZE * 8;

  void layoutStruct(CStruct* d, bool structPacked) {
    u64 bit = 0, size = 0, packed = 0;
    Vec<Field> fs;
    d->align = 1;
    for (Member_& x : d->members) {
      Type* t = x.ty;
      bool pk = structPacked || x.packed;
      u32 al = pk ? 1u : t->align();
      if (x.align > al)
        al = x.align;
      if (d->isUnion)
        bit = 0;
      if (x.isBit && !x.bits) {
        if (!d->isUnion) {
          bit = alignUp(bit, t->size() * 8);
          if (bit > MAX_OBJ_BITS)
            cError(d->loc, "%s '%s' is too large", d->what(), S(d->name));
        }
        if ((bit + 7) / 8 > size)
          size = (bit + 7) / 8;
        continue;
      }
      if (x.bits) {
        u64 unit = t->size() * 8;
        if (!pk && bit / unit != (bit + x.bits - 1) / unit)
          bit = alignUp(bit, unit);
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
        bit += x.bits;
        for (u64 b = lo; b < (bit + 7) / 8; b++) {
          Field f;
          f.name = strtab.intern("");
          f.ty = types.tu8;
          f.off = b;
          fs.push(f);
        }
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
      if (x.name || !x.bits)
        d->align = d->align > al ? d->align : al;
      if ((bit + 7) / 8 > size)
        size = (bit + 7) / 8;
    }
    d->fields = A.slice(fs);
    u64 finalSize = alignUp(size, d->align);
    if (finalSize > MAX_OBJ_SIZE)
      cError(d->loc, "%s '%s' is too large", d->what(), S(d->name));
    d->size = finalSize;
  }

  // 6.7.2.1; bit-fields as the System V ABIs place them: in the next bits,
  // unless they would cross a boundary of their type
  static Type* unitType(Type* t) {
    u64 n = t->size();
    return n == 1 ? types.tu8 : n == 2 ? types.tu16
                            : n == 4   ? types.tu32
                                       : types.tu64;
  }
  void members(CStruct* d, bool structPacked) {
    d->state = 1;
    expect(T_LBRACE);
    u64 bit = 0, size = 0;
    Vec<Field> fs;
    u64 packed = 0;  // bytes of bit-fields already among the fields
    auto place = [&](Member_& x, bool mPacked) {
      Type* t = x.ty;
      bool pk = structPacked || mPacked;
      u32 al = pk ? 1u : t->align();
      if (x.align > al)
        al = x.align;
      if (d->isUnion)
        bit = 0;
      if (x.bits) {
        u64 unit = t->size() * 8;
        if (!pk && bit / unit != (bit + x.bits - 1) / unit)
          bit = alignUp(bit, unit);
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
        bit += x.bits;
        for (u64 b = lo; b < (bit + 7) / 8; b++) {
          Field f;
          f.name = strtab.intern("");
          f.ty = types.tu8;
          f.off = b;
          fs.push(f);
        }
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
      if (x.name || !x.bits)
        d->align = d->align > al ? d->align : al;
      if ((bit + 7) / 8 > size)
        size = (bit + 7) / 8;
      d->members.push(x);
    };
    while (!accept(T_RBRACE)) {
      if (key() == K__Static_assert) {
        staticAssert();
        continue;
      }
      if (accept(T_SEMI))
        continue;
      Spec sp;
      specifiers(sp);
      if (sp.store || sp.tls)
        cError(loc(), "a member has no storage class");
      if (accept(T_SEMI)) {
        if (sp.ty->kind == Type::Struct && std::string_view(S(sp.ty->sd->name)) == "anonymous") {
          Member_ x;
          x.ty = sp.ty;
          x.align = sp.align;
          place(x, sp.packed);
        }
        continue;
      }
      do {
        Declor dc;
        if (k() != T_COLON)
          declarator(sp.ty, sp.cnst, dc);
        else
          dc.ty = sp.ty, dc.loc = loc();
        Member_ x;
        x.name = dc.name;
        x.loc = dc.loc;
        x.ty = dc.ty;
        x.rank = dc.ty == sp.ty ? sp.rank : 0;
        if (accept(T_COLON)) {
          if (x.ty->atom)
            cError(dc.loc, "'_Atomic' bit-field is not allowed");
          i64 w = constInt("a bit-field's width");
          if (!isInt(x.ty) || w < 0 || w > (x.ty->kind == Type::Bool ? 1 : (i64)x.ty->bits) || (!w && x.name))
            cError(dc.loc, "not a valid bit-field");
          if (!w) {
            if (!d->isUnion) {
              bit = alignUp(bit, x.ty->size() * 8);
              if (bit > MAX_OBJ_BITS)
                cError(d->loc, "%s '%s' is too large", d->what(), S(d->name));
            }
            if ((bit + 7) / 8 > size)
              size = (bit + 7) / 8;
            x.isBit = true;
            d->members.push(x);
            continue;
          }
          x.isBit = true;
          x.bits = (u32)w;
        } else if (x.ty->kind == Type::Array && !x.ty->len && k() == T_SEMI && k(1) == T_RBRACE) {
          needComplete(x.ty->elem, dc.loc);  // a flexible array member
        } else {
          needComplete(x.ty, dc.loc);
        }
        Spec msp = sp;
        attributes(&msp);
        x.align = msp.align;
        x.packed = msp.packed;
        place(x, msp.packed);
      } while (accept(T_COMMA));
      expect(T_SEMI);
    }
    symSet.checkDups(d->members, [](const Member_& m) { cError(m.loc, "duplicate member '%s'", S(m.name)); });
    d->fields = A.slice(fs);
    u64 finalSize = alignUp(size, d->align);
    if (finalSize > MAX_OBJ_SIZE)
      cError(d->loc, "%s '%s' is too large", d->what(), S(d->name));
    d->size = finalSize;
    d->state = 2;
  }

  Type* typeName_(u8* rankOut = nullptr) {
    Spec sp;
    specifiers(sp);
    if (sp.store || sp.tls)
      cError(loc(), "a type name has no storage class");
    Declor d;
    declarator(sp.ty, sp.cnst, d);
    if (d.name)
      cError(d.loc, "unexpected name '%s'", S(d.name));
    if (rankOut)
      *rankOut = d.ty == sp.ty ? sp.rank : 0;
    return d.ty;
  }

  // 6.7.6; a nested declarator is read again once the type around it is known
  void declarator(Type* t, bool cnst, Declor& d) {
    Depth _d(*this, loc());
    for (;;) {
      attributes();
      if (!accept(T_STAR))
        break;
      t = ptrTo(t);
      cnst = false;
      for (;; at++)
        if (key() == K_const)
          cnst = true;
        else if (key() == K__Atomic)
          t = atomicType(t, loc());
        else if (key() == K_volatile)
          t = types.volat(t);
        else if (key() != K_restrict)
          break;
    }
    if (k() == T_LPAREN && k(1) != T_RPAREN && !isType(1)) {
      u32 in = at;
      skipParens();
      Vec<Param_> ps;
      t = suffix(t, &ps, cnst);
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
    if (k() == T_IDENT && !key())
      d.name = toks[at++].s;
    d.params.clear();
    d.ty = suffix(t, &d.params, cnst);
    d.cnst = cnst;
  }
  Type* suffix(Type* t, Vec<Param_>* params, bool cnst, bool param = false) {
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
      } else if (k() != T_RBRACK) {
        Expr* e = fold(assignment());
        if (e->k != EK::Int) {
          if (!fn)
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
    if (accept(T_LPAREN)) {
      Vec<Param_> ps;
      Vec<Type*> ts;
      u32 mark = enter();
      if (k() == T_RPAREN) {
        ts.push(tnoproto);
      } else if (key() == K_void && k(1) == T_RPAREN) {
        at++;
      } else {
        do {
          if (accept(T_ELLIPSIS)) {
            ts.push(tdots);
            break;
          }
          if (!isType())
            cError(loc(), "expected a parameter's type, found '%s'", S(peek().s));
          Spec sp;
          specifiers(sp);
          if (sp.tls)
            cError(loc(), "'_Thread_local' is not allowed on a parameter");
          Declor d;
          paramDeclarator(sp.ty, sp.cnst, d);
          Type* p = d.ty;
          p = p->kind == Type::Array ? types.ptr(p->elem) : isFnType(p) ? p->elem
                                                                        : p;
          if (p->kind == Type::Void)
            cError(d.loc, "a parameter of type void");
          attributes();
          ps.push(Param_{d.name, p, d.loc, p == sp.ty ? sp.rank : (u8)0});
          ts.push(p->plain());
        } while (accept(T_COMMA));
      }
      expect(T_RPAREN);
      leave(mark);
      if (params)
        *params = std::move(ps);
      t = suffix(t, nullptr, cnst);
      if (isFnType(t) || t->kind == Type::Array)
        cError(l, "a function cannot give a function or an array");
      ts.push(t->plain());
      for (Type* x : ts)
        if (x == types.tf16)
          cError(l, "_Float16 parameters and results are not supported yet");
      ts.pop();
      return fnTypeOf(types.fn(t->plain(), ts));
    }
    return t;
  }
  // T name[n]: the outermost length of a parameter may be anything
  void paramDeclarator(Type* t, bool cnst, Declor& d) {
    u32 i = at;
    while (k() == T_STAR || key() == K_const || key() == K_volatile || key() == K_restrict || key() == K__Atomic)
      at++;
    bool arr = k() == T_LBRACK || (k() == T_IDENT && !key() && k(1) == T_LBRACK);
    at = i;
    if (!arr) {
      declarator(t, cnst, d);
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

  // --- tree nodes ---
  Expr* mk(EK kind, Type* t, const Loc& l) {
    Expr* e = A.make<Expr>();
    e->k = kind;
    e->ty = t;
    e->loc = l;
    return e;
  }
  Stmt* mkS(SK kind, const Loc& l) {
    Stmt* s = A.make<Stmt>();
    s->k = kind;
    s->loc = l;
    return s;
  }
  static u64 wrap(u64 v, Type* t) {
    u32 b = t->kind == Type::Bool ? 8 : isPtr(t) ? types.ptrBytes * 8
                                                 : t->bits;
    if (b >= 64)
      return v;
    u64 low = v & ((1ull << b) - 1);
    return t->sign && (low >> (b - 1)) ? low | ~0ull << b : low;
  }
  Expr* num(u64 v, Type* t, const Loc& l) {
    Expr* e = mk(EK::Int, t, l);
    e->ival = wrap(v, t);
    return e;
  }
  static u8 floatTy(Type* t) { return t->bits == 16 ? IT_F16 : t->bits == 32 ? IT_F32
                                                                             : IT_F64; }
  Expr* fnum(double v, Type* t, const Loc& l) {
    Expr* e = mk(EK::Float, t, l);
    e->ival = (u64)encodeFloat(floatTy(t), v);
    return e;
  }
  static double fval(Expr* e) { return decodeFloat(floatTy(e->ty), (i64)e->ival); }
  Expr* zero(Type* t, const Loc& l) {
    t = t->plain();
    if (t->kind == Type::Array)
      return mk(EK::ArrayLit, t, l);
    if (t->kind == Type::Struct) {
      Expr* e = mk(EK::StructLit, t, l);
      Vec<Expr*> none;
      none.resize(t->sd->fields.n);
      e->args = A.slice(none);
      return e;
    }
    return t->isFloat() ? fnum(0, t, l) : num(0, t, l);
  }
  Expr* nameOf(Var* v, const Loc& l) {
    Expr* e = mk(EK::Name, v->ty, l);
    e->var = v;
    return e;
  }
  Var* newVar(Sym name, Type* t, const Loc& l) {
    if (!fn)
      cError(l, "not a constant expression");
    Var* v = A.make<Var>();
    v->name = name;
    v->ty = t;
    v->loc = l;
    v->mut = true;
    v->mem = t->kind == Type::Array || t->kind == Type::Struct || t->vol;
    v->id = fn->vars.n;
    fn->vars.push(v);
    return v;
  }
  Stmt* let(Var* v, Expr* e, const Loc& l) {
    Stmt* s = mkS(SK::Let, l);
    s->var = v;
    s->e = e;
    s->tail = !e;  // no value yet
    return s;
  }
  Stmt* exprStmt(Expr* e) {
    Stmt* s = mkS(SK::Expr, e->loc);
    s->e = e;
    return s;
  }
  // the statements, then the value of v
  Expr* seq(Vec<Stmt*>& ss, Expr* v) {
    Stmt* b = mkS(SK::Block, v->loc);
    Stmt* t = exprStmt(v);
    if (v->ty->kind != Type::Void) {
      t->tail = b->tail = true;
      t->ty = b->ty = v->ty->plain();
    }
    ss.push(t);
    b->body = A.slice(ss);
    Expr* e = mk(EK::Block, v->ty->plain(), v->loc);
    e->st = b;
    return e;
  }

  // --- conversions (6.3) ---
  static bool isBits(Expr* e) { return e->k == EK::Field && e->op == T_COLON; }
  static bool isFnName(Expr* e) { return e->k == EK::Name && e->fn; }
  bool isLval(Expr* e) {
    if (isVla(e->ty))
      return true;
    switch (e->k) {
    case EK::Name: return !e->fn;
    case EK::Deref:
    case EK::Index: return true;
    case EK::Str: return e->ty->kind == Type::Array;
    case EK::Field: return isBits(e) || e->a->ty->kind == Type::Ptr || isLval(e->a);
    default: return false;
    }
  }
  static void taken(Expr* e) {
    for (;; e = e->a) {
      if (e->k == EK::Name && !e->fn && !e->var->global)
        e->var->mem = true;
      if (!(e->k == EK::Field || e->k == EK::Index) || isPtr(e->a->ty))
        return;
    }
  }
  Expr* addrOf(Expr* e, Type* t) {
    if (isVla(e->ty))
      return retype(vlaPtr(e), t);
    if (e->k == EK::Str) {
      Expr* s = mk(EK::Str, t, e->loc);
      s->sym = e->sym;
      return s;
    }
    if (e->k == EK::Deref)
      return retype(e->a, t);
    taken(e);
    Expr* x = mk(EK::AddrOf, t, e->loc);
    x->a = e;
    return x;
  }
  Expr* retype(Expr* e, Type* t) {
    if (e->ty == t)
      return e;
    Expr* c = mk(EK::Cast, t, e->loc);
    c->a = e;
    return c;
  }
  Expr* deref(Expr* p, const Loc& l) {
    if (isVla(p->ty->elem))
      return mkVlaExpr(cast(p, types.ptr(types.tu8)), p->ty->elem, l);
    Expr* e = mk(EK::Deref, p->ty->elem, l);
    e->a = p;
    return e;
  }
  // the value of an operand: arrays and functions as pointers, bit-fields
  // extracted
  Expr* rv(Expr* e) {
    if (isVla(e->ty))
      return retype(vlaPtr(e), types.ptr(e->ty->elem));
    if (e->ty->kind == Type::Array)
      return addrOf(e, types.ptr(e->ty->elem));
    if (e->ty->atom && isLval(e))
      return atomLoad(addrOf(e, types.ptr(e->ty)), e->ty->plain(), e->loc);
    if (isBits(e)) {
      const BitRef& r = bitRefs[(u32)e->ival];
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
        if (e->ty->sign && r.bits < n) {
          acc = shift(T_SHL, acc, n - r.bits);
          acc = shift(T_SHR, cast(acc, n == 64 ? types.ti64 : types.ti32), n - r.bits);
        }
        Expr* res = cast(acc, e->ty->plain());
        return ss.n ? seq(ss, res) : res;
      }
      u32 n = r.unit->ty->bits > 32 ? 64 : 32;
      Type* ut = n == 64 ? types.tu64 : types.tu32;
      Expr* x = cast(r.unit, ut);
      if (!e->ty->sign && r.shift == 0) {
        if (r.bits < r.unit->ty->bits)
          x = mkBin(T_AMP, x, num((1ull << r.bits) - 1, ut, e->loc), ut, e->loc);
        return cast(x, e->ty->plain());
      }
      x = shift(T_SHL, x, n - r.shift - r.bits);
      x = shift(T_SHR, cast(x, e->ty->sign ? (n == 64 ? types.ti64 : types.ti32) : ut), n - r.bits);
      return cast(x, e->ty->plain());
    }
    if (e->ty->plain() == tldouble)
      noLongDouble(e->ty, e->loc);
    return e;
  }
  Expr* shift(Tok op, Expr* a, u32 by) {
    if (!by)
      return a;
    Expr* e = mk(EK::Binary, a->ty, a->loc);
    e->op = op;
    e->a = a;
    e->b = num(by, a->ty, a->loc);
    return e;
  }
  Expr* isTrue(Expr* e) {
    e = rv(e);
    if (e->ty->kind == Type::Bool)
      return e;
    if (e->k == EK::Cast && e->a->ty->kind == Type::Bool && e->ty->isInt())
      return e->a;
    if (!isScalar(e->ty))
      cError(e->loc, "%s is no condition", tn(e->ty));
    if (e->k == EK::Int || e->k == EK::Float)
      return num(e->k == EK::Int ? e->ival != 0 : fval(e) != 0, types.tbool, e->loc);
    Expr* c = mk(EK::Binary, types.tbool, e->loc);
    c->op = T_NE;
    c->a = e;
    c->b = isPtr(e->ty) ? mk(EK::Null, e->ty, e->loc) : zero(e->ty, e->loc);
    return c;
  }
  // a value to type t, explicitly or with the checks done
  Expr* cast(Expr* e, Type* t) {
    t = t->plain();
    Type* f = e->ty->plain();
    if (f == t)
      return e;
    noLongDouble(t, e->loc);
    if (t->kind == Type::Void)
      return retypeVoid(e);
    if (!isScalar(f) || !isScalar(t) || (f->isFloat() && isPtr(t)) || (isPtr(f) && t->isFloat()))
      cError(e->loc, "cannot convert %s to %s", tn(f), tn(t));
    if (t->kind == Type::Bool)
      return isTrue(e);
    if (e->k == EK::Int && !isPtr(t))
      return t->isFloat() ? fnum(f->sign ? (double)(i64)e->ival : (double)e->ival, t, e->loc) : num(e->ival, t, e->loc);
    if (e->k == EK::Float) {
      double v = fval(e);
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
  Type* tintptr() { return types.ptrBytes == 8 ? types.ti64 : types.ti32; }
  Type* tuintptr() { return types.ptrBytes == 8 ? types.tu64 : types.tu32; }
  Expr* retypeVoid(Expr* e) {
    if (e->ty->kind == Type::Void)
      return e;
    Vec<Stmt*> ss;
    Stmt* b = mkS(SK::Block, e->loc);
    ss.push(exprStmt(e));
    b->body = A.slice(ss);
    Expr* x = mk(EK::Block, types.tvoid, e->loc);
    x->st = b;
    return x;
  }
  static bool isNullConst(Expr* e) { return (e->k == EK::Int && isInt(e->ty) && !e->ival) || (e->k == EK::Cast && e->ty->kind == Type::Ptr && e->ty->elem->kind == Type::Void && e->a->k == EK::Int && !e->a->ival); }
  // as by assignment (6.5.16.1)
  Expr* convert(Expr* e, Type* t, const char* what) {
    e = rv(e);
    t = t->plain();
    Type* f = e->ty->plain();
    if (f == t)
      return e;
    if (t->kind == Type::Struct || f->kind == Type::Struct || f->kind == Type::Void || t->kind == Type::Void)
      cError(e->loc, "%s: expected %s, found %s", what, tn(t), tn(f));
    if ((isPtr(t) && !isPtr(f) && !isNullConst(e)) || (isPtr(f) && !isPtr(t) && t->kind != Type::Bool))
      cError(e->loc, "%s: %s from %s needs a cast", what, tn(t), tn(f));
    return cast(e, t);
  }
  // 6.3.1.1: types narrower than int become int
  Expr* promote(Expr* e) {
    bool bits = isBits(e);
    u32 w = bits ? bitRefs[(u32)e->ival].bits : 0;
    e = rv(e);
    if (bits && w < 32)
      return cast(e, types.ti32);
    if (e->ty->kind == Type::Bool || (e->ty->isInt() && e->ty->bits < 32))
      return cast(e, types.ti32);
    return e;
  }
  // 6.3.1.8
  static Type* common(Type* a, Type* b) {
    a = a->plain();
    b = b->plain();
    if (a->isFloat() || b->isFloat())
      return !b->isFloat() || (a->isFloat() && a->bits >= b->bits) ? a : b;
    if (a->bits != b->bits)
      return a->bits > b->bits ? a : b;
    return a->sign ? b : a;
  }

  // --- constants (6.6) ---
  struct Address {
    Func* fn = nullptr;
    Var* var = nullptr;
    Sym sym = 0;
    bool str = false;
    i64 off = 0;
    bool any() const { return fn || var || str; }
  };
  static bool lvAddress(Expr* e, Address& a) {
    switch (e->k) {
    case EK::Name:
      if (e->fn || !e->var->global || e->var->tls)
        return false;
      a.var = e->var;
      return true;
    case EK::Deref: return address(e->a, a);
    case EK::Field:
      if (isBits(e) || !(isPtr(e->a->ty) ? address(e->a, a) : lvAddress(e->a, a)))
        return false;
      a.off += (i64)e->ival;
      return true;
    case EK::Index: {
      i64 i;
      if (!(isPtr(e->a->ty) ? address(e->a, a) : lvAddress(e->a, a)) || !evalInt(e->b, i))
        return false;
      a.off += i * (i64)e->ty->size();
      return true;
    }
    default: return false;
    }
  }
  static bool address(Expr* e, Address& a) {
    switch (e->k) {
    case EK::Str:
      a.str = true;
      a.sym = e->sym;
      return true;
    case EK::Name:
      a.fn = e->fn;
      return e->fn != nullptr;
    case EK::Null: return true;
    case EK::Int: a.off += (i64)e->ival; return true;
    case EK::AddrOf: return lvAddress(e->a, a);
    case EK::Cast: return e->ty->size() == types.ptrBytes && !e->ty->isFloat() && !e->a->ty->isFloat() && address(e->a, a);
    default: return false;
    }
  }
  static bool evalInt(Expr* e, i64& v) {
    switch (e->k) {
    case EK::Int:
    case EK::Bool: v = (i64)e->ival; return true;
    case EK::Null: v = 0; return true;
    case EK::AddrOf: {
      Address a;
      if (!lvAddress(e->a, a) || a.any())
        return false;
      v = a.off;
      return true;
    }
    case EK::Cast:
      if (e->a->ty->isFloat() || e->ty->isFloat() || !evalInt(e->a, v))
        return false;
      v = (i64)wrap((u64)v, e->ty);
      return true;
    default: return false;
    }
  }
  // an integer constant expression as its literal; the operators fold theirs
  Expr* fold(Expr* e) {
    e = rv(e);
    i64 v;
    return isInt(e->ty) && e->k != EK::Int && evalInt(e, v) ? num((u64)v, e->ty->plain(), e->loc) : e;
  }
  i64 constInt(const char* what) {
    Loc l = loc();
    Expr* e = fold(conditional());
    if (e->k != EK::Int || !isInt(e->ty))
      cError(l, "%s has to be an integer constant", what);
    return (i64)e->ival;
  }
  // an initializer of static storage as literals and addresses
  Expr* constant(Expr* e) {
    if (e->k == EK::ArrayLit || e->k == EK::StructLit) {
      for (Expr*& x : e->args)
        if (x)
          x = constant(x);
      return e;
    }
    e = fold(e);
    if (e->k == EK::Int || e->k == EK::Float)
      return e;
    Address a;
    if (e->ty->size() != types.ptrBytes || e->ty->isFloat() || !address(e, a))
      cError(e->loc, "the initializer of a static object has to be constant");
    if (!a.any())
      return num((u64)a.off, e->ty->plain(), e->loc);
    Expr* x = mk(EK::Addr, e->ty, e->loc);
    x->fn = a.fn;
    if (!a.fn)
      x->var = a.var;
    x->sym = a.sym;
    x->ival = (u64)a.off;
    return x;
  }

  // --- operators (6.5) ---
  Expr* binary(Tok op, Expr* a, Expr* b, const Loc& l) {
    if (op == T_ANDAND || op == T_OROR) {
      a = isTrue(a);
      bool dead = a->k == EK::Int && (op == T_ANDAND ? !a->ival : a->ival != 0);
      if (dead)
        unevalDepth++;
      b = isTrue(b);
      if (dead)
        unevalDepth--;
      if (a->k == EK::Int)
        return cast((a->ival != 0) == (op == T_ANDAND) ? b : a, types.ti32);
      return cast(mkBin(op, a, b, types.tbool, l), types.ti32);
    }
    a = promote(a);
    b = promote(b);
    bool rel = op == T_EQ || op == T_NE || op == T_LT || op == T_LE || op == T_GT || op == T_GE;
    if (isPtr(a->ty) || isPtr(b->ty)) {
      if (rel) {
        if (!isPtr(a->ty) || isNullConst(a))
          a = convert(a, b->ty, "comparison");
        else if (!isPtr(b->ty) || isNullConst(b))
          b = convert(b, a->ty, "comparison");
        i64 x, y;
        if (evalInt(a, x) && evalInt(b, y))
          return foldRel(op, x, y, true, l);
        return cast(mkBin(op, a, b, types.tbool, l), types.ti32);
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
          return mkBin(T_SLASH, d, cast(vlaSize(vt, l), t), t, l);
        }
        u64 es = stride(a->ty, l);
        if (es != stride(b->ty, l))
          cError(l, "the pointers point to different types");
        Type* t = tintptr();
        Expr* d = mkBin(T_MINUS, cast(a, t), cast(b, t), t, l);
        return es > 1 ? mkBin(T_SLASH, d, num(es, t, l), t, l) : d;
      }
      cError(l, "invalid operands %s and %s", tn(a->ty), tn(b->ty));
    }
    if (!a->ty->isNum() || !b->ty->isNum())
      cError(l, "invalid operands %s and %s", tn(a->ty), tn(b->ty));
    bool sh = op == T_SHL || op == T_SHR;
    Type* t = sh ? a->ty->plain() : common(a->ty, b->ty);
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
        double x = fval(a), y = fval(b);
        bool r = op == T_EQ ? x == y : op == T_NE ? x != y
                                   : op == T_LT   ? x < y
                                   : op == T_LE   ? x <= y
                                   : op == T_GT   ? x > y
                                                  : x >= y;
        return num(r, types.ti32, l);
      }
      return cast(mkBin(op, a, b, types.tbool, l), types.ti32);
    }
    if (a->k == EK::Float && b->k == EK::Float) {
      double x = fval(a), y = fval(b);
      return fnum(op == T_PLUS ? x + y : op == T_MINUS ? x - y
                                     : op == T_STAR    ? x * y
                                                       : x / y,
                  t, l);
    }
    u64 r;
    if (a->k == EK::Int && b->k == EK::Int && foldInt(op, a->ival, b->ival, t, r))
      return num(r, t, l);
    return mkBin(op, a, b, t, l);
  }
  Expr* mkBin(Tok op, Expr* a, Expr* b, Type* t, const Loc& l) {
    Expr* e = mk(EK::Binary, t, l);
    e->op = op;
    e->a = a;
    e->b = b;
    return e;
  }
  Expr* foldRel(Tok op, i64 x, i64 y, bool u, const Loc& l) {
    u64 r = 0;
    foldTokInt(op, (u64)x, (u64)y, 64, !u, r);
    return num(r, types.ti32, l);
  }
  // not where the behaviour is undefined
  static bool foldInt(Tok op, u64 x, u64 y, Type* t, u64& r) {
    if ((op == T_SLASH || op == T_PERCENT) && (!y || (t->sign && (i64)y == -1 && (i64)x == INT64_MIN)))
      return false;
    if ((op == T_SHL || op == T_SHR) && y >= t->bits)
      return false;
    return foldTokInt(op, x, y, t->bits, t->sign, r);
  }
  // the size of what a pointer points to; void and functions count bytes
  u64 stride(Type* p, const Loc& l) {
    if (p->kind == Type::Fn || p->elem->kind == Type::Void)
      return 1;
    needComplete(p->elem, l);
    return p->elem->size();
  }
  Expr* advance(Expr* p, Expr* i, bool neg, const Loc& l) {
    Type* t = p->ty->plain();
    if (t->kind == Type::Ptr && isVla(t->elem)) {
      Expr* idx = cast(i, tintptr());
      if (neg)
        idx = unary(T_MINUS, idx, l);
      Expr* off = mkBin(T_STAR, idx, cast(vlaSize(t->elem, l), tintptr()), tintptr(), l);
      Expr* bp = cast(p, types.ptr(types.tu8));
      return retype(addrOf(index(bp, off, l), types.ptr(types.tu8)), t);
    }
    stride(t, l);
    if (neg)
      i = unary(T_MINUS, cast(i, tintptr()), l);
    bool bytes = t->kind == Type::Fn || t->elem->kind == Type::Void;
    if (bytes)
      p = cast(p, types.ptr(types.tu8));
    return retype(addrOf(index(p, i, l), p->ty->plain()), t);
  }
  Expr* index(Expr* a, Expr* i, const Loc& l) {
    Expr* e = mk(EK::Index, a->ty->elem, l);
    e->a = a;
    e->b = i;
    return e;
  }
  Expr* unary(Tok op, Expr* e, const Loc& l) {
    e = op == T_BANG ? isTrue(e) : promote(e);
    if (op != T_BANG && (!e->ty->isNum() || (op == T_TILDE && e->ty->isFloat())))
      cError(l, "invalid operand %s", tn(e->ty));
    Type* t = op == T_BANG ? types.tbool : e->ty->plain();
    if (e->k == EK::Float)
      return fnum(-fval(e), t, l);
    if (e->k == EK::Int) {
      u64 v = e->ival;
      return num(op == T_MINUS ? 0 - v : op == T_TILDE ? ~v
                                                       : !v,
                 op == T_BANG ? types.ti32 : t, l);
    }
    Expr* x = mk(EK::Unary, t, l);
    x->op = op;
    x->a = e;
    return op == T_BANG ? cast(x, types.ti32) : x;
  }

  // an lvalue that can be read and written without evaluating it twice
  Expr* once(Expr* e, Vec<Stmt*>& ss) {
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
      return f;
    }
    Var* p = newVar(0, ptrTo(e->ty), e->loc);
    ss.push(let(p, addrOf(e, p->ty), e->loc));
    return deref(nameOf(p, e->loc), e->loc);
  }
  Expr* bitRef(const BitRef& r, Expr* like) {
    Expr* f = mk(EK::Field, like->ty, like->loc);
    f->op = T_COLON;
    f->ival = bitRefs.n;
    f->a = like->a;
    bitRefs.push(r);
    return f;
  }
  // l = v, v converted to l's type
  Stmt* store(Expr* l, Expr* v) {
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
  void modifiable(Expr* l) {
    if (!isLval(l) || l->ty->kind == Type::Array)
      cError(l->loc, "not a modifiable lvalue");
    needComplete(l->ty, l->loc);
    Expr* r = l;
    while ((r->k == EK::Field || r->k == EK::Index) && r->a && !isPtr(r->a->ty))
      r = r->a;
    if (r->k == EK::Name && r->var && !r->var->mut)
      cError(l->loc, "assignment to read-only variable");
  }
  // C11 _Atomic objects (6.2.6.1, 7.17.7): scalars of 1, 2, 4 or 8 bytes whose
  // loads, stores and compound assignments are sequentially consistent
  Type* atomicType(Type* t, const Loc& l) {
    Type* p = t->plain();
    u64 s = p->isNum() || p->kind == Type::Bool || p->kind == Type::Ptr ? p->size() : 0;
    if (!s || s > 8 || (s & (s - 1)))
      cError(l, "'_Atomic' %s is not supported yet", tn(t));
    return types.volat(t, true);
  }
  // the object's bits as an unsigned integer and back
  Type* atomRep(Type* t) {
    u64 s = t->size();
    return s == 1 ? types.tu8 : s == 2 ? types.tu16
                            : s == 4   ? types.tu32
                                       : types.tu64;
  }
  Expr* atomBits(Expr* v, Type* to) {
    if (!v->ty->isFloat() && !to->isFloat())
      return cast(v, to);
    Vec<Expr*> aa;
    aa.push(v);
    Expr* b = mk(EK::Call, to, v->loc);
    b->builtin = BI_BITCAST;
    b->args = A.slice(aa);
    return b;
  }
  Expr* atomCall(Builtin bi, Type* t, Expr* p, Expr* a, Expr* b, const Loc& l) {
    Vec<Expr*> aa;
    aa.push(p);
    if (a)
      aa.push(a);
    if (b)
      aa.push(b);
    Expr* e = mk(EK::Call, t, l);
    e->builtin = bi;
    e->args = A.slice(aa);
    return e;
  }
  Stmt* atomFence(const Loc& l) { return exprStmt(atomCall(BI_ATOMIC_FENCE, types.tvoid, nullptr, nullptr, nullptr, l)); }
  // the object at pointer p of type t: through the lock where wider than the
  // word, else a load between fences
  Expr* atomLoad(Expr* p, Type* t, const Loc& l) {
    Type* r = atomRep(t);
    if (t->size() > types.ptrBytes || ((T.features & FT_ATOMIC_CALLS) && t->size() > 1))
      return atomBits(atomCall(BI_ATOMIC_LOAD, r, retype(p, types.ptr(r)), nullptr, nullptr, l), t);
    Vec<Stmt*> ss;
    ss.push(atomFence(l));
    Var* v = newVar(0, t, l);
    ss.push(let(v, deref(retype(p, types.ptr(types.volat(t))), l), l));
    ss.push(atomFence(l));
    return seq(ss, nameOf(v, l));
  }
  Expr* atomicAssign(Expr* l, Expr* r, const Loc& at_) {
    Type* t = l->ty->plain();
    r = convert(r, t, "assignment");
    Vec<Stmt*> ss;
    Var* v = newVar(0, t, at_);
    ss.push(let(v, r, at_));
    Expr* p = addrOf(l, types.ptr(l->ty));
    Type* rt = atomRep(t);
    if (t->size() >= 4 || t->size() > types.ptrBytes || (T.features & FT_ATOMIC_CALLS)) {
      ss.push(exprStmt(retypeVoid(atomCall(BI_ATOMIC_XCHG, rt, retype(p, types.ptr(rt)), atomBits(nameOf(v, at_), rt), nullptr, at_))));
    } else {
      ss.push(atomFence(at_));
      ss.push(store(deref(retype(p, types.ptr(types.volat(t))), at_), nameOf(v, at_)));
      ss.push(atomFence(at_));
    }
    return seq(ss, nameOf(v, at_));
  }
  // *p op= x on the object of type t at p (T_TILDE: GCC's nand, ~(old & x)),
  // the old value (post) or the new: integers' + - | & ^ by the fetch
  // operations, the others by a compare-exchange loop of the object's bits
  Expr* atomRmw(Tok op, Expr* p, Type* t, Expr* x, bool post, const Loc& at_) {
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
  Expr* atomicUpdate(Tok op, Expr* l, Expr* r, bool post, const Loc& at_) {
    return atomRmw(op, addrOf(l, types.ptr(l->ty)), l->ty->plain(), rv(r), post, at_);
  }
  // GCC's __atomic and __sync builtins (GCC manual, "Built-in Functions for
  // Memory Model Aware Atomic Operations" and "Legacy __sync Built-in
  // Functions"), at the name's '('; nullptr for other names. Every order is
  // sequentially consistent except the loads' and stores' relaxed, acquire
  // and release.
  // __c11_atomic_fetch_add and _sub (stdatomic.h's) scale pointers' operands.
  Expr* atomicBuiltin(std::string_view s, const Loc& l) {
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
  // __atomic_load_n's and __atomic_store_n's: through the lock where wider
  // than the word, seq_cst stores of words and every store where the
  // operations take a lock exchanges, else accesses between the fences of
  // their order
  Expr* atomBuiltinLoad(Expr* p, Type* vt, i64 mo, const Loc& l) {
    if (vt->size() > types.ptrBytes || ((T.features & FT_ATOMIC_CALLS) && vt->size() > 1)) {
      Type* rt = vt->isFloat() ? atomRep(vt) : vt;
      Expr* r = atomCall(BI_ATOMIC_LOAD, rt, vt->isFloat() ? retype(p, types.ptr(rt)) : p, nullptr, nullptr, l);
      return vt->isFloat() ? atomBits(r, vt) : r;
    }
    Expr* ld = deref(retype(p, types.ptr(types.volat(vt))), l);
    if (mo == 0)
      return ld;
    Vec<Stmt*> ss;
    if (mo >= 5)
      ss.push(atomFence(l));
    Var* res = newVar(0, vt, l);
    ss.push(let(res, ld, l));
    ss.push(atomFence(l));
    return seq(ss, nameOf(res, l));
  }
  Expr* atomBuiltinStore(Expr* p, Type* vt, Expr* v, i64 mo, const Loc& l) {
    if ((mo >= 5 && vt->size() >= 4) || vt->size() > types.ptrBytes || (T.features & FT_ATOMIC_CALLS)) {
      Type* rt = vt->isFloat() ? atomRep(vt) : vt;
      return retypeVoid(atomCall(BI_ATOMIC_XCHG, rt, vt->isFloat() ? retype(p, types.ptr(rt)) : p, atomBits(v, rt), nullptr, l));
    }
    Vec<Stmt*> ss;
    if (mo != 0)
      ss.push(atomFence(l));
    ss.push(exprStmt(assign(deref(retype(p, types.ptr(types.volat(vt))), l), v, l)));
    if (mo >= 5)
      ss.push(atomFence(l));
    Stmt* bl = mkS(SK::Block, l);
    bl->body = A.slice(ss);
    Expr* e = mk(EK::Block, types.tvoid, l);
    e->st = bl;
    return e;
  }
  Expr* assign(Expr* l, Expr* r, const Loc& at_) {
    modifiable(l);
    if (l->ty->atom)
      return atomicAssign(l, r, at_);
    r = convert(r, l->ty, "assignment");
    Vec<Stmt*> ss;
    l = once(l, ss);
    if (l->ty->kind == Type::Struct) {
      ss.push(store(l, r));
      ss.back()->loc = at_;
      return seq(ss, l);
    }
    Var* v = newVar(0, l->ty->plain(), at_);
    ss.push(let(v, r, at_));
    ss.push(store(l, nameOf(v, at_)));
    ss.back()->loc = at_;
    Expr* x = nameOf(v, at_);
    if (isBits(l)) {
      // the value is the one stored
      const BitRef& b = bitRefs[(u32)l->ival];
      u32 n = v->ty->kind == Type::Bool ? 0 : v->ty->bits;
      if (n > b.bits)
        x = cast(shift(T_SHR, cast(shift(T_SHL, cast(x, n > 32 ? types.tu64 : types.tu32), (n > 32 ? 64 : 32) - b.bits), v->ty->sign ? (n > 32 ? types.ti64 : types.ti32) : (n > 32 ? types.tu64 : types.tu32)), (n > 32 ? 64 : 32) - b.bits), v->ty);
    }
    return seq(ss, x);
  }
  // l op= r; post: the value is the one before
  Expr* update(Tok op, Expr* l, Expr* r, bool post, const Loc& at_) {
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
    }
    Expr* x = assign(l, binary(op, old, r, at_), at_);
    if (!post && !ss.n)
      return x;
    if (!post)
      return seq(ss, x);
    ss.push(exprStmt(x));
    dropValue(ss.back());
    return seq(ss, old);
  }
  // a statement's expression without its value
  static void dropValue(Stmt* s) {
    while (s->k == SK::Expr && s->e->k == EK::Block) {
      Stmt* b = s->e->st;
      bool tail = b->tail;
      *s = *b;
      s->tail = false;
      s->ty = nullptr;
      if (!tail || !s->body.n)
        return;
      Stmt* last = s->body[s->body.n - 1];
      last->tail = false;
      last->ty = nullptr;
      if (last->e->k == EK::Name) {
        s->body.n--;
        return;
      }
      s = last;
    }
  }

  Expr* select(Expr* c, Expr* a, Expr* b, const Loc& l) {
    c = isTrue(c);
    bool known = c->k == EK::Int;
    if (known && !c->ival)
      unevalDepth++;
    a = rv(a);
    if (known && !c->ival)
      unevalDepth--;
    if (known && c->ival)
      unevalDepth++;
    b = rv(b);
    if (known && c->ival)
      unevalDepth--;
    Type *x = a->ty->plain(), *y = b->ty->plain(), *t;
    if ((x->isNum() || x->kind == Type::Bool) && (y->isNum() || y->kind == Type::Bool)) {
      a = promote(a);
      b = promote(b);
      t = common(a->ty, b->ty);
      if (known && !c->ival)
        unevalDepth++;
      a = cast(a, t);
      if (known && !c->ival)
        unevalDepth--;
      if (known && c->ival)
        unevalDepth++;
      b = cast(b, t);
      if (known && c->ival)
        unevalDepth--;
    } else if (x->kind == Type::Void || y->kind == Type::Void) {
      t = types.tvoid;
    } else if (x->kind == Type::Struct || y->kind == Type::Struct) {
      if (x != y)
        cError(l, "the operands are %s and %s", tn(x), tn(y));
      t = x;
    } else {
      // 6.5.15: a null constant takes the other type, void * wins
      t = isNullConst(a) ? y : isNullConst(b)                                    ? x
                           : y->kind == Type::Ptr && y->elem->kind == Type::Void ? y
                                                                                 : x;
      a = convert(a, t, "conditional");
      b = convert(b, t, "conditional");
    }
    if (c->k == EK::Int)
      return c->ival ? a : b;
    Stmt* s = mkS(SK::If, l);
    s->e = c;
    s->then_ = exprStmt(a);
    s->else_ = exprStmt(b);
    if (t->kind == Type::Void) {
      Vec<Stmt*> ss;
      ss.push(s);
      Stmt* bl = mkS(SK::Block, l);
      bl->body = A.slice(ss);
      Expr* e = mk(EK::Block, t, l);
      e->st = bl;
      return e;
    }
    s->ty = s->then_->ty = s->else_->ty = t;
    s->then_->tail = s->else_->tail = true;
    Expr* e = mk(EK::If, t, l);
    e->st = s;
    return e;
  }

  // --- expressions ---
  Expr* expr() {
    Expr* e = assignment();
    while (k() == T_COMMA) {
      at++;
      Vec<Stmt*> ss;
      ss.push(exprStmt(rv(e)));
      dropValue(ss[0]);
      e = seq(ss, rv(assignment()));
    }
    return e;
  }
  Expr* assignment() {
    Depth _d(*this, loc());
    Expr* l = conditional();
    Loc at_ = loc();
    Tok op;
    switch (k()) {
    case T_ASSIGN:
      at++;
      return assign(l, assignment(), at_);
    case T_PLUSEQ: op = T_PLUS; break;
    case T_MINUSEQ: op = T_MINUS; break;
    case T_STAREQ: op = T_STAR; break;
    case T_SLASHEQ: op = T_SLASH; break;
    case T_PERCENTEQ: op = T_PERCENT; break;
    case T_AMPEQ: op = T_AMP; break;
    case T_PIPEEQ: op = T_PIPE; break;
    case T_CARETEQ: op = T_CARET; break;
    case T_SHLEQ: op = T_SHL; break;
    case T_SHREQ: op = T_SHR; break;
    default: return l;
    }
    at++;
    return update(op, l, assignment(), false, at_);
  }
  Expr* conditional() {
    Depth _d(*this, loc());
    Expr* c = binaries(1);
    Loc l = loc();
    if (!accept(C_QUEST))
      return c;
    if (accept(T_COLON)) {
      // GNU: a ?: b
      c = rv(c);
      Vec<Stmt*> ss;
      Var* v = newVar(0, c->ty->plain(), l);
      ss.push(let(v, c, l));
      Expr* n = nameOf(v, l);
      return seq(ss, select(n, n, conditional(), l));
    }
    i64 cv = 0;
    bool known = evalInt(c, cv);
    if (known && !cv)
      unevalDepth++;
    Expr* a = expr();
    if (known && !cv)
      unevalDepth--;
    expect(T_COLON);
    if (known && cv)
      unevalDepth++;
    Expr* b = conditional();
    if (known && cv)
      unevalDepth--;
    return select(c, a, b, l);
  }
  Expr* binaries(int min) {
    Expr* a = castExpr();
    for (;;) {
      u16 op = k();
      int p = op < T_COUNT ? cPrec(op) : 0;
      if (!p || p < min)
        return a;
      Loc l = loc();
      at++;
      bool dead = false;
      if (op == T_ANDAND || op == T_OROR) {
        i64 av = 0;
        if (evalInt(a, av))
          dead = op == T_ANDAND ? !av : av != 0;
      }
      if (dead)
        unevalDepth++;
      Expr* b = binaries(p + 1);
      if (dead)
        unevalDepth--;
      a = binary((Tok)op, a, b, l);
    }
  }
  Expr* castExpr() {
    if (k() != T_LPAREN || !isType(1))
      return unaryExpr();
    Loc l = loc();
    Depth _d(*this, l);
    at++;
    u8 rk = 0;
    Type* t = typeName_(&rk);
    expect(T_RPAREN);
    if (k() == T_LBRACE)
      return postfix(compound(t, l));
    Expr* e = rv(castExpr());
    if (t->kind == Type::Struct && t->plain() == e->ty->plain())
      return e;
    Expr* r = cast(e, t);
    r->cRank = rk;
    return r;
  }
  // 6.5.2.5: an object of the enclosing block; within a struct, so arrays
  // are assigned like one
  Expr* compound(Type* t, const Loc& l) {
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
  Expr* sizeofExpr(bool align) {
    Loc l = loc();
    at++;
    Type* t;
    if (k() == T_LPAREN && isType(1)) {
      at++;
      t = typeName_();
      expect(T_RPAREN);
    } else {
      unevalDepth++;
      Expr* e = unaryExpr();
      unevalDepth--;
      if (isBits(e))
        cError(l, "sizeof of a bit-field");
      t = e->ty;
    }
    if (t->kind == Type::Void)
      return num(1, tuintptr(), l);
    if (t->kind != Type::Array || !align)
      needComplete(t, l);
    if (!align && isVla(t))
      return vlaSize(t, l);
    return num(align ? t->align() : t->size(), tuintptr(), l);
  }
  Expr* unaryExpr() {
    Depth _d(*this, loc());
    Loc l = loc();
    switch (k()) {
    case C_INC:
    case C_DEC: {
      Tok op = k() == C_INC ? T_PLUS : T_MINUS;
      at++;
      Expr* e = unaryExpr();
      return update(op, e, num(1, types.ti32, l), false, l);
    }
    case T_AMP: {
      at++;
      Expr* e = castExpr();
      if (isFnName(e))
        return e;
      if (!isLval(e))
        cError(l, "the address of a value");
      if (isBits(e))
        cError(l, "the address of a bit-field");
      return addrOf(e, ptrTo(e->ty));
    }
    case T_STAR: {
      at++;
      Expr* e = rv(castExpr());
      if (e->ty->kind == Type::Fn)
        return e;
      if (e->ty->kind != Type::Ptr)
        cError(l, "'*' of %s, not a pointer", tn(e->ty));
      return deref(e, l);
    }
    case T_PLUS:
      at++;
      return promote(castExpr());
    case T_MINUS:
    case T_TILDE:
    case T_BANG: {
      Tok op = (Tok)k();
      at++;
      return unary(op, castExpr(), l);
    }
    default: break;
    }
    if (acceptKey(K___extension__))
      return castExpr();
    if (key() == K_sizeof || key() == K__Alignof)
      return sizeofExpr(key() == K__Alignof);
    return postfix(primary());
  }
  // the member, its offset added to off; anonymous members are searched too
  const Member_* findMember(Type* t, Sym s, Vec<const Member_*>& path) {
    for (const Member_& x : ((CStruct*)t->sd)->members) {
      path.push(&x);
      if (x.name == s)
        return &x;
      if (!x.name && x.ty->kind == Type::Struct)
        if (const Member_* r = findMember(x.ty, s, path))
          return r;
      path.pop();
    }
    return nullptr;
  }
  Expr* member(Expr* e, Sym s, const Loc& l) {
    Type* t = e->ty->kind == Type::Ptr ? e->ty->elem : e->ty;
    if (t->kind != Type::Struct)
      cError(l, "'%s' of %s, not a struct", S(s), tn(t));
    needComplete(t, l);
    Vec<const Member_*> path;
    if (!findMember(t, s, path))
      cError(l, "%s has no member '%s'", tn(t), S(s));
    bool vol = t->vol;
    for (const Member_* x : path) {
      if (x->bits)
        return bitMember(e, *x, vol, l);
      e = field(e, vol ? types.volat(x->ty) : x->ty, x->off, l);
      e->sym = x->name;
      e->cRank = x->rank;
      vol = e->ty->vol;
    }
    return e;
  }
  Expr* field(Expr* a, Type* t, u64 off, const Loc& l) {
    Expr* f = mk(EK::Field, t, l);
    f->a = a;
    f->ival = off;
    return f;
  }
  Type* bitUnitUnion(u32 n) {
    u32 idx = n == 1 ? 0 : n == 2 ? 1
                       : n == 4   ? 2
                                  : 3;
    if (!bitUnion[idx]) {
      CStruct* d = A.make<CStruct>();
      d->name = strtab.intern("bits");
      d->isUnion = true;
      d->size = d->align = n;
      d->state = 2;
      Type* un = types.A.make<Type>();
      un->kind = Type::Struct;
      un->sd = d;
      bitUnion[idx] = un;
    }
    return bitUnion[idx];
  }
  // its unit is the aligned one of its type; a union field, so that it
  // aliases the members it shares bytes with
  Expr* bitMember(Expr* e, const Member_& x, bool vol, const Loc& l) {
    Type* st = e->ty->kind == Type::Ptr ? e->ty->elem : e->ty;
    u64 ssize = st->sd->size;
    u32 n = (u32)x.ty->size();
    auto fits = [&](u32 u) {
      return u <= st->sd->align && u * 8 >= x.bits && x.bit / (u * 8) == (x.bit + x.bits - 1) / (u * 8) &&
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
    bitRefs.push(r);
    return f;
  }
  Expr* postfix(Expr* e) {
    for (;;) {
      Loc l = loc();
      switch (k()) {
      case T_LBRACK: {
        at++;
        Expr* i = expr();
        expect(T_RBRACK);
        if (isInt(e->ty))
          std::swap(e, i);
        i = promote(i);
        if (!i->ty->isInt())
          cError(l, "the index is %s, not an integer", tn(i->ty));
        if (isVla(e->ty) || (e->ty->kind == Type::Ptr && isVla(e->ty->elem))) {
          Expr* base = isVla(e->ty) ? retype(vlaPtr(e), types.ptr(e->ty->elem)) : rv(e);
          if (isVla(base->ty->elem))
            e = deref(advance(base, i, false, l), l);
          else
            e = index(base, i, l);
          break;
        }
        if (e->ty->kind != Type::Array || e->k == EK::Str || !isLval(e))
          e = rv(e);
        if (e->ty->kind != Type::Array && e->ty->kind != Type::Ptr)
          cError(l, "%s cannot be indexed", tn(e->ty));
        needComplete(e->ty->elem, l);
        e = index(e, i, l);
        break;
      }
      case T_LPAREN: e = call(e); break;
      case T_DOT:
      case C_ARROW: {
        bool arrow = k() == C_ARROW;
        at++;
        e = rv(e);
        if (arrow != (e->ty->kind == Type::Ptr))
          cError(l, arrow ? "'->' of %s, not a pointer" : "'.' of %s, not a struct", tn(e->ty));
        if (k() != T_IDENT)
          cError(loc(), "expected a member's name");
        Sym s = toks[at++].s;
        e = member(e, s, l);
        break;
      }
      case C_INC:
      case C_DEC:
        at++;
        e = update(toks[at - 1].k == C_INC ? T_PLUS : T_MINUS, e, num(1, types.ti32, l), true, l);
        break;
      default: return e;
      }
    }
  }
  Expr* call(Expr* f) {
    Loc l = loc();
    at++;
    f = rv(f);
    if (f->ty->kind != Type::Fn)
      cError(l, "a call of %s, not a function", tn(f->ty));
    Type* ft = f->ty->plain();
    bool dots = variadic(ft), open = noproto(ft);
    u32 np = ft->params.n - (dots || open);
    Vec<Expr*> av;
    Vec<Type*> ts;
    if (k() != T_RPAREN)
      do {
        Expr* a = assignment();
        if (av.n < np) {
          a = convert(a, ft->params[av.n], "argument");
        } else {
          // 6.5.2.2: the default argument promotions
          a = promote(a);
          if (a->ty->plain() == types.tf32)
            a = cast(a, types.tf64);
          if (!isScalar(a->ty) && a->ty->kind != Type::Struct)
            cError(a->loc, "an argument of %s", tn(a->ty));
        }
        av.push(a);
        ts.push(av.n <= np ? ft->params[av.n - 1] : a->ty->plain());
      } while (accept(T_COMMA));
    expect(T_RPAREN);
    if (av.n < np || (av.n > np && !dots && !open))
      cError(l, "%u arguments, the function takes %u", av.n, np);
    if (ft->elem->kind != Type::Void)
      needComplete(ft->elem, l);
    Expr* e = mk(EK::Call, ft->elem, l);
    if (dots || open) {
      // a call through the type of just these arguments
      if (dots)
        varArgs(av, ts, np, l);
      Type* t = types.fn(ft->elem, ts);
      if (dots && isFnName(f) && !f->fn->checked && f->fn->pub)
        e->fn = variant(f->fn, t);
      else
        e->a = retype(f, t);
    } else if (isFnName(f)) {
      e->fn = f->fn;
    } else {
      e->a = f;
    }
    e->args = A.slice(av);
    return e;
  }
  // a function of '...' as declared by the arguments of one call, so that
  // calls with their own signature are direct
  Vec<Func*> variants;
  Func* variant(Func* f, Type* t) {
    for (Func* v : variants)
      if (v->name == f->name && v->ty == t)
        return v;
    Func* v = A.make<Func>();
    v->name = f->name;
    v->loc = f->loc;
    v->pub = true;
    v->ty = t;
    v->ret = t->elem;
    addFunc(v);
    variants.push(v);
    return v;
  }
  // how the ABIs pass the arguments of '...' other than as declared ones
  void varArgs(Vec<Expr*>& av, Vec<Type*>& ts, u32 np, const Loc& l) {
    std::string_view n = T.name;
    if (n.substr(0, 6) == "x86-64" && !T.pe) {
      // al bounds the vector registers used (System V x86-64 ABI 3.5.7)
      u32 fp = 0;
      for (Type* t : ts) {
        if (t->kind == Type::Struct)
          cError(l, "a struct as an argument of '...' is not supported yet");
        fp += t->isFloat();
      }
      av.push(num(fp < 8 ? fp : 8, types.tcount, l));
      ts.push(types.tcount);
      return;
    }
    if (n == "i386")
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
  Expr* builtinCall(const BuiltinName& b) {
    Loc l = loc();
    at++;
    expect(T_LPAREN);
    u32 w = b.bits ? b.bits : tulong->bits;
    Type* t = b.fp ? (w == 32 ? types.tf32 : types.tf64) : w == 16 ? types.tu16
                                                       : w == 32   ? types.tu32
                                                                   : types.tu64;
    Vec<Expr*> av;
    av.push(convert(assignment(), t, "argument"));
    expect(T_RPAREN);
    Expr* e = mk(EK::Call, t, l);
    e->builtin = b.bi;
    e->args = A.slice(av);
    return b.same ? e : cast(e, types.ti32);
  }
  Expr* use(Ent* e, Sym s, const Loc& l) {
    Expr* x;
    if (e->k == Ent::Enum)
      return num((u64)e->val, e->ty, l);
    if (e->k == Ent::Typedef)
      cError(l, "unexpected type name '%s'", S(s));
    if (e->k == Ent::Func_) {
      x = mk(EK::Name, e->ty->elem, l);
      x->fn = e->fn;
      addFunc(e->fn);
    } else if (isVla(e->ty)) {
      return mkVlaExpr(nameOf(e->var, l), e->ty, l);
    } else {
      x = nameOf(e->var, l);
      x->ty = e->ty;
      x->cRank = e->rank;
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
  u32 valueDepth = 0;  // the block that gives a value, 0 for none
  Expr* primary() {
    Depth _d(*this, loc());
    Loc l = loc();
    const CTok& t = peek();
    switch (t.k) {
    case T_LPAREN: {
      at++;
      if (k() == T_LBRACE) {
        // GNU: ({ ... }) has the value of its last expression
        u32 outer = valueDepth;
        valueDepth = depth + 1;
        Stmt* b = block();
        valueDepth = outer;
        expect(T_RPAREN);
        Stmt* last = b->body.n ? b->body[b->body.n - 1] : nullptr;
        bool val = last && last->k == SK::Expr && last->e->ty->kind != Type::Void;
        Expr* e = mk(EK::Block, val ? last->e->ty->plain() : types.tvoid, l);
        if (val) {
          last->tail = b->tail = true;
          last->ty = b->ty = e->ty;
        }
        e->st = b;
        return e;
      }
      Expr* e = expr();
      expect(T_RPAREN);
      return e;
    }
    case C_NUM: at++; return number(t);
    case C_CHAR: {
      at++;
      const char* p = S(t.s);
      bool u8c = p[0] == 'u' && p[1] == '8';
      bool wide = *p != '\'';
      while (*p != '\'')
        p++;
      p++;
      u32 v = *p == '\\' ? cEscape(p) : (u8)*p++;
      if (*p != '\'')
        cError(l, "a character constant of one character is supported");
      return num(wide ? v : wrap(v, tchar), u8c ? types.tu8 : types.ti32, l);
    }
    case T_STR: return string();
    default: break;
    }
    if (key() == K__Generic) {
      at++;
      expect(T_LPAREN);
      unevalDepth++;
      Expr* ctrl = assignment();
      unevalDepth--;
      Type* ct = ctrl->ty->plain();
      u8 crk = ctrl->cRank;
      if (ct->kind == Type::Array)
        ct = types.ptr(ct->elem), crk = 0;
      Expr* match = nullptr;
      Expr* def = nullptr;
      u32 defPos = 0;
      struct SeenTy {
        Type* ty;
        u8 rank;
      };
      Vec<SeenTy> seen;
      while (accept(T_COMMA)) {
        if (acceptKey(K_default)) {
          expect(T_COLON);
          if (def)
            cError(l, "duplicate default in _Generic");
          defPos = at;
          unevalDepth++;
          def = assignment();
          unevalDepth--;
        } else {
          u8 rk = 0;
          Type* ty = typeName_(&rk)->plain();
          expect(T_COLON);
          for (SeenTy prev : seen)
            if (prev.ty == ty && prev.rank == rk)
              cError(l, "duplicate type %s in _Generic", tn(ty));
          seen.push(SeenTy{ty, rk});
          bool hit = ty == ct && rk == crk;
          if (!hit)
            unevalDepth++;
          Expr* e = assignment();
          if (!hit)
            unevalDepth--;
          if (hit && !match)
            match = e;
        }
      }
      expect(T_RPAREN);
      if (!match && def && !unevalDepth) {
        u32 end = at;
        at = defPos;
        def = assignment();
        at = end;
      }
      Expr* res = match ? match : def;
      if (!res)
        cError(l, "no matching type %s in _Generic", tn(ct));
      return res;
    }
    if (key() == K___builtin_va_start || key() == K___builtin_va_end ||
        key() == K___builtin_va_copy || key() == K___builtin_va_arg) {
      u8 bk = key();
      at++;
      expect(T_LPAREN);
      if (T.cc != CC_SYSV_X64 && T.cc != CC_AAPCS64)
        cError(l, "stdarg builtins are not supported on this target yet");
      auto vaPtr = [&](Expr* e) -> Expr* {
        if (T.cc == CC_AAPCS64 && e->ty->plain() == tvaTag) {
          taken(e);
          Expr* a = mk(EK::AddrOf, types.ptr(tvaTag), e->loc);
          a->a = e;
          return a;
        }
        e = rv(e);
        if (e->ty->plain() != types.ptr(tvaTag))
          cError(e->loc, "expected va_list");
        return e;
      };
      auto vaField = [&](Var* pv, u32 idx) -> Expr* {
        const Field& fd = tvaTag->sd->fields[idx];
        Expr* f = mk(EK::Field, fd.ty, l);
        f->a = nameOf(pv, l);
        f->sym = fd.name;
        f->ival = (i64)fd.off;
        return f;
      };
      if (bk == K___builtin_va_start) {
        if (!fn || !fn->variadic)
          cError(l, "va_start used in a non-variadic function");
        Expr* ap = vaPtr(assignment());
        expect(T_COMMA);
        assignment();
        expect(T_RPAREN);
        Expr* c = mk(EK::Call, types.tvoid, l);
        c->builtin = BI_VASTART;
        Vec<Expr*> a;
        a.push(ap);
        c->args = A.slice(a);
        return c;
      }
      if (bk == K___builtin_va_end) {
        Expr* ap = vaPtr(assignment());
        expect(T_RPAREN);
        return retypeVoid(ap);
      }
      if (bk == K___builtin_va_copy) {
        Expr* d = vaPtr(assignment());
        expect(T_COMMA);
        Expr* s = vaPtr(assignment());
        expect(T_RPAREN);
        return retypeVoid(assign(deref(d, l), deref(s, l), l));
      }
      // __builtin_va_arg(ap, T): System V AMD64 ABI 3.5.7
      Expr* ap = vaPtr(assignment());
      expect(T_COMMA);
      Type* ty = typeName_();
      expect(T_RPAREN);
      needComplete(ty, l);
      noLongDouble(ty, l);
      if (ty->kind == Type::Struct || ty->kind == Type::Array)
        cError(l, "va_arg of aggregate type is not supported yet");
      bool isFp = ty->isFloat();
      Type* pu8 = types.ptr(types.tu8);
      Vec<Stmt*> ss;
      Var* pv = newVar(0, types.ptr(tvaTag), l);
      ss.push(let(pv, ap, l));
      Var* av = newVar(0, pu8, l);
      ss.push(let(av, nullptr, l));
      if (T.cc == CC_AAPCS64) {
        u32 offField = isFp ? 4 : 3;
        u32 topField = isFp ? 2 : 1;
        i64 step = isFp ? 16 : 8;
        Var* ov = newVar(0, types.ti32, l);
        ss.push(let(ov, vaField(pv, offField), l));
        // then: a = p->top + (isize)o; p->offs = o + step;
        Vec<Stmt*> th;
        Expr* ptrAdd = mk(EK::Binary, pu8, l);
        ptrAdd->op = T_PLUS;
        ptrAdd->a = vaField(pv, topField);
        ptrAdd->b = cast(nameOf(ov, l), tintptr());
        th.push(exprStmt(assign(nameOf(av, l), ptrAdd, l)));
        th.push(exprStmt(assign(vaField(pv, offField), binary(T_PLUS, nameOf(ov, l), num(step, types.ti32, l), l), l)));
        // else: a = p->__stack; p->__stack = a + 8;
        Vec<Stmt*> el;
        el.push(exprStmt(assign(nameOf(av, l), vaField(pv, 0), l)));
        Expr* ovAdd = mk(EK::Binary, pu8, l);
        ovAdd->op = T_PLUS;
        ovAdd->a = nameOf(av, l);
        ovAdd->b = num(8, tintptr(), l);
        el.push(exprStmt(assign(vaField(pv, 0), ovAdd, l)));
        Stmt* ifs = mkS(SK::If, l);
        ifs->e = binary(T_LT, nameOf(ov, l), num(0, types.ti32, l), l);
        ifs->then_ = mkS(SK::Block, l);
        ifs->then_->body = A.slice(th);
        ifs->else_ = mkS(SK::Block, l);
        ifs->else_->body = A.slice(el);
        ss.push(ifs);
        return seq(ss, deref(retype(nameOf(av, l), types.ptr(ty)), l));
      }
      u32 offField = isFp ? 1 : 0;
      i64 limit = isFp ? 160 : 40;
      i64 step = isFp ? 16 : 8;
      Var* ov = newVar(0, types.tu32, l);
      ss.push(let(ov, vaField(pv, offField), l));
      // then: a = p->reg_save_area + o; p->offset = o + step;
      Vec<Stmt*> th;
      Expr* ptrAdd = mk(EK::Binary, pu8, l);
      ptrAdd->op = T_PLUS;
      ptrAdd->a = vaField(pv, 3);
      ptrAdd->b = cast(nameOf(ov, l), tintptr());
      th.push(exprStmt(assign(nameOf(av, l), ptrAdd, l)));
      th.push(exprStmt(assign(vaField(pv, offField), binary(T_PLUS, nameOf(ov, l), num(step, types.tu32, l), l), l)));
      // else: a = p->overflow_arg_area; p->overflow_arg_area = a + 8;
      Vec<Stmt*> el;
      el.push(exprStmt(assign(nameOf(av, l), vaField(pv, 2), l)));
      Expr* ovAdd = mk(EK::Binary, pu8, l);
      ovAdd->op = T_PLUS;
      ovAdd->a = nameOf(av, l);
      ovAdd->b = num(8, tintptr(), l);
      el.push(exprStmt(assign(vaField(pv, 2), ovAdd, l)));
      Stmt* ifs = mkS(SK::If, l);
      ifs->e = binary(T_LE, nameOf(ov, l), num(limit, types.tu32, l), l);
      ifs->then_ = mkS(SK::Block, l);
      ifs->then_->body = A.slice(th);
      ifs->else_ = mkS(SK::Block, l);
      ifs->else_->body = A.slice(el);
      ss.push(ifs);
      return seq(ss, deref(retype(nameOf(av, l), types.ptr(ty)), l));
    }
    if (key() == K___builtin_offsetof) {
      at++;
      expect(T_LPAREN);
      Type* s = typeName_();
      expect(T_COMMA);
      Expr* e = deref(mk(EK::Null, types.ptr(s), l), l);
      Sym n = ident("a member's name");
      e = member(e, n, l);
      while (k() == T_DOT || k() == T_LBRACK) {
        if (accept(T_DOT)) {
          e = member(e, ident("a member's name"), l);
        } else {
          at++;
          Expr* idx = fold(expr());
          expect(T_RBRACK);
          if (e->ty->kind != Type::Array && e->ty->kind != Type::Ptr)
            cError(l, "%s cannot be indexed", tn(e->ty));
          needComplete(e->ty->elem, l);
          e = index(e, idx, l);
        }
      }
      expect(T_RPAREN);
      Address a;
      if (!lvAddress(e, a))
        cError(l, "not a constant offset");
      return num((u64)a.off, tuintptr(), l);
    }
    if (t.k != T_IDENT || key())
      cError(l, "expected an expression, found '%s'", at < toks.n ? S(t.s) : "end of file");
    std::string_view s = S(t.s);
    if (k(1) == T_LPAREN &&
        (s == "__isnan" || s == "__isnanf" || s == "__builtin_isnan" || s == "__isinf" || s == "__isinff" ||
         s == "__builtin_isinf" || s == "__signbit" || s == "__signbitf" || s == "__builtin_signbit")) {
      at++;
      expect(T_LPAREN);
      Expr* a = rv(assignment());
      expect(T_RPAREN);
      bool isF = s == "__isnanf" || s == "__isinff" || s == "__signbitf";
      bool isGen = s.size() > 10 && s.substr(0, 10) == "__builtin_";
      Type* ft = isGen && a->ty->plain()->isFloat() ? a->ty->plain() : (isF ? types.tf32 : types.tf64);
      if (ft == tldouble) {
        noLongDouble(ft, l);
        ft = types.tf64;
      }
      a = convert(a, ft, "argument");
      if (s == "__isnan" || s == "__isnanf" || s == "__builtin_isnan") {
        Vec<Stmt*> ss;
        Var* v = newVar(0, ft, l);
        ss.push(let(v, a, l));
        return seq(ss, cast(binary(T_NE, nameOf(v, l), nameOf(v, l), l), types.ti32));
      }
      Type* ut = ft->bits == 32 ? types.tu32 : types.tu64;
      Vec<Expr*> ba;
      ba.push(a);
      Expr* bc = mk(EK::Call, ut, l);
      bc->builtin = BI_BITCAST;
      bc->args = A.slice(ba);
      if (s == "__signbit" || s == "__signbitf" || s == "__builtin_signbit")
        return cast(binary(T_SHR, bc, num(ft->bits - 1, ut, l), l), types.ti32);
      u64 mask = ft->bits == 32 ? 0x7fffffffu : 0x7fffffffffffffffull;
      u64 inf = ft->bits == 32 ? 0x7f800000u : 0x7ff0000000000000ull;
      return cast(binary(T_EQ, binary(T_AMP, bc, num(mask, ut, l), l), num(inf, ut, l), l), types.ti32);
    }
    if (Ent* e = get(names, t.s)) {
      at++;
      return use(e, t.s, l);
    }
    if (k(1) == T_LPAREN && (s == "__builtin_alloca" || s == "alloca")) {
      at++;
      expect(T_LPAREN);
      Vec<Expr*> args;
      args.push(convert(assignment(), tuintptr(), "argument"));
      expect(T_RPAREN);
      Expr* e = mk(EK::Call, types.ptr(types.tvoid), l);
      e->builtin = BI_ALLOCA;
      e->args = A.slice(args);
      return e;
    }
    if (t.s < bname.n && bname[t.s])
      return builtinCall(builtinNames[bname[t.s] - 1]);
    if (s == "__func__" || s == "__FUNCTION__") {
      at++;
      Expr* e = mk(EK::Str, types.array(tchar, strtab.len(fn ? fn->name : 0) + 1), l);
      e->sym = fn ? fn->name : strtab.intern("");
      return e;
    }
    if (s == "__builtin_expect") {
      at++;
      expect(T_LPAREN);
      Expr* e = convert(assignment(), tlong, "argument");
      expect(T_COMMA);
      assignment();
      expect(T_RPAREN);
      return e;
    }
    if (s == "__builtin_prefetch") {
      at++;
      expect(T_LPAREN);
      Vec<Expr*> args;
      args.push(convert(assignment(), types.ptr(types.tu8), "argument"));
      if (accept(T_COMMA)) {
        args.push(convert(assignment(), types.ti32, "argument"));
        if (accept(T_COMMA))
          assignment();
      }
      expect(T_RPAREN);
      Expr* e = mk(EK::Call, types.tvoid, l);
      e->builtin = BI_PREFETCH;
      e->args = A.slice(args);
      return e;
    }
    if (s == "__builtin_unreachable") {
      at++;
      expect(T_LPAREN);
      expect(T_RPAREN);
      Expr* e = mk(EK::Call, types.tvoid, l);
      e->builtin = BI_UNREACHABLE;
      return e;
    }
    if (s == "__atomic_thread_fence" || s == "__sync_synchronize" || s == "__atomic_signal_fence") {
      at++;
      expect(T_LPAREN);
      i64 mo = 5;
      Vec<Stmt*> side;
      if (s != "__sync_synchronize") {
        Expr* me = assignment();
        if (!evalInt(me, mo)) {
          side.push(exprStmt(rv(me)));
          mo = 5;
        }
      }
      expect(T_RPAREN);
      if (s == "__atomic_signal_fence" || mo == 0) {
        AsmStmt* a = A.make<AsmStmt>();
        a->vol = true;
        a->clobMem = true;
        Vec<AsmClob> clobs;
        clobs.push(AsmClob{strtab.intern("memory"), l});
        a->clobs = A.slice(clobs);
        Stmt* sm = mkS(SK::Asm, l);
        sm->asm_ = a;
        side.push(sm);
        Stmt* bl = mkS(SK::Block, l);
        bl->body = A.slice(side);
        Expr* e = mk(EK::Block, types.tvoid, l);
        e->st = bl;
        return e;
      }
      Expr* e = mk(EK::Call, types.tvoid, l);
      e->builtin = BI_ATOMIC_FENCE;
      return side.n ? seq(side, e) : e;
    }
    if (Expr* e = atomicBuiltin(s, l))
      return e;
    if (k(1) == T_LPAREN)
      cError(l, "a call of '%s', which is not declared", S(t.s));
    cError(l, "'%s' is not declared", S(t.s));
  }
  // 6.4.4.1 and 6.4.4.2
  Expr* number(const CTok& t) {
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
        return fnum(v, tldouble, t.loc);
      }
      if (sfx == "f" || sfx == "F")
        return fnum(strtof(p, &e), types.tf32, t.loc);
      if (sfx.size())
        cError(t.loc, "'%s' is no number", p);
      return fnum(v, types.tf64, t.loc);
    }
    errno = 0;
    const char* start = bin ? p + 2 : p;
    u64 v = strtoull(start, &e, bin ? 2 : 0);
    if (e == start)
      cError(t.loc, "'%s' is no number", p);
    if (errno)
      cError(t.loc, "'%s' is too large", p);
    bool u = false;
    u32 l = 0;
    char lc = 0;
    for (; *e; e++)
      if ((*e | 32) == 'u') {
        if (u)
          cError(t.loc, "'%s' is no number", p);
        u = true;
      } else if ((*e | 32) == 'l') {
        if (l == 2 || (l == 1 && (*e != lc || (e[-1] | 32) != 'l')))
          cError(t.loc, "'%s' is no number", p);
        lc = *e;
        l++;
      } else {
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
  Expr* string() {
    Loc l = loc();
    u8 wide = 0;  // 0 narrow/u8, 1 L (wchar_t=i32), 2 u (u16), 3 U (u32)
    for (u32 n = 0; k(n) == T_STR; n++) {
      const char* p = S(peek(n).s);
      if (p[0] == 'L')
        wide = 1;
      else if (p[0] == 'u' && p[1] != '8')
        wide = 2;
      else if (p[0] == 'U')
        wide = 3;
    }
    if (wide) {
      Type* et = wide == 1 ? types.ti32 : wide == 2 ? types.tu16
                                                    : types.tu32;
      Vec<Expr*> elems;
      for (; k() == T_STR; at++) {
        const char* p = S(peek().s);
        while (*p++ != '"')
          ;
        while (*p != '"') {
          u32 c;
          if (*p == '\\') {
            c = cEscape(p);
          } else {
            auto cont = [](char ch) { return ((u8)ch & 0xc0) == 0x80; };
            u8 b0 = (u8)*p++;
            if (b0 < 0x80)
              c = b0;
            else if ((b0 & 0xe0) == 0xc0 && cont(p[0]))
              c = ((u32)(b0 & 0x1f) << 6) | ((u8)*p++ & 0x3f);
            else if ((b0 & 0xf0) == 0xe0 && cont(p[0]) && cont(p[1])) {
              c = ((u32)(b0 & 0x0f) << 12) | ((u32)((u8)p[0] & 0x3f) << 6) | ((u8)p[1] & 0x3f);
              p += 2;
            } else if ((b0 & 0xf8) == 0xf0 && cont(p[0]) && cont(p[1]) && cont(p[2])) {
              c = ((u32)(b0 & 0x07) << 18) | ((u32)((u8)p[0] & 0x3f) << 12) | ((u32)((u8)p[1] & 0x3f) << 6) |
                  ((u8)p[2] & 0x3f);
              p += 3;
            } else
              c = b0;
          }
          elems.push(num(c, et, l));
        }
      }
      elems.push(num(0, et, l));
      Type* arrTy = types.array(et, elems.n);
      Expr* lit = mk(EK::ArrayLit, arrTy, l);
      lit->args = A.slice(elems);
      Var* g = global(strtab.internf(".wstr.%u", statics++), arrTy, l);
      g->mut = false;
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
    return e;
  }

  // --- initializers (6.7.9) ---
  struct Init {
    static constexpr bool relocatable = true;
    Vec<Init*> sub;  // elements, or members as written
    Expr* e = nullptr;
    i32 which = -1;  // a union's member
  };
  static bool isChar(Type* t) { return t->kind == Type::Int && t->bits == 8; }
  Init* subInit(Init* i, u32 n) {
    while (i->sub.n <= n)
      i->sub.push(nullptr);
    if (!i->sub[n])
      i->sub[n] = A.make<Init>();
    return i->sub[n];
  }
  static u32 numSubs(Type* t) { return t->kind == Type::Struct ? ((CStruct*)t->sd)->members.n : t->len ? (u32)t->len
                                                                                                       : UINT32_MAX; }
  static Type* subType(Type* t, u32 n) { return t->kind == Type::Struct ? ((CStruct*)t->sd)->members[n].ty : t->elem; }
  bool strInit(Type* t, Init* i) {
    bool brace = false;
    if (k() == T_LBRACE && k(1) == T_STR) {
      u32 j = 2;
      while (k(j) == T_STR)
        j++;
      brace = k(j) == T_RBRACE || (k(j) == T_COMMA && k(j + 1) == T_RBRACE);
    }
    if (t->kind != Type::Array || !isChar(t->elem) || (k() != T_STR && !brace))
      return false;
    at += brace;
    Expr* s = string();
    if (brace) {
      accept(T_COMMA);
      expect(T_RBRACE);
    }
    u32 n = strtab.len(s->sym);
    if (t->len && n > t->len)
      cError(s->loc, "the string is longer than its array");
    if (!t->len || n < t->len)
      n++;
    i->sub.clear();
    for (u32 j = 0; j < n; j++)
      subInit(i, j)->e = num(j < strtab.len(s->sym) ? (u8)S(s->sym)[j] : 0, t->elem->plain(), s->loc);
    return true;
  }
  void initOf(Type* t, Init* i) {
    Depth _d(*this, loc());
    if (strInit(t, i))
      return;
    if (accept(T_LBRACE)) {
      if (t->kind == Type::Array || t->kind == Type::Struct) {
        i->sub.clear();
        i->e = nullptr;
        initList(t, i, true);
      } else {
        initOf(t, i);
        accept(T_COMMA);
      }
      expect(T_RBRACE);
      return;
    }
    if (t->kind != Type::Array && t->kind != Type::Struct) {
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
      at = from;
    }
    initList(t, i, false);
  }
  void initList(Type* t, Init* i, bool braces) {
    nested = false;
    u32 n = 0, max = numSubs(t);
    for (bool first = true;; first = false) {
      if (k() == T_RBRACE)
        return;
      if (!first) {
        if (k() != T_COMMA || (!braces && (n >= max || k(1) == T_DOT || k(1) == T_LBRACK || k(1) == T_RBRACE)))
          return;
        at++;
        if (k() == T_RBRACE)
          return;
      }
      if (braces && (k() == T_DOT || k() == T_LBRACK)) {
        nested = false;
        n = designator(t, i) + 1;
      } else {
        if (nested)
          cError(loc(), "a value going on after a nested designator is not supported yet");
        if (n >= max)
          cError(loc(), "too many initializers");
        if (t->kind == Type::Struct && t->sd->isUnion)
          setUnion(i, n);
        initOf(subType(t, n), subInit(i, n));
        nested = false;
        n++;
      }
      if (t->kind == Type::Struct && t->sd->isUnion)
        max = n;
    }
  }
  static void setUnion(Init* i, u32 n) {
    if (i->which != (i32)n)
      i->sub.clear();
    i->which = (i32)n;
  }
  // the last designator named a part of a part
  bool nested = false;
  Vec<Stmt*> initPre;
  void hoistInit(Init* i) {
    if (!i)
      return;
    if (i->e) {
      Expr* val = fold(i->e);
      bool simple = !fn || val->k == EK::Int || val->k == EK::Float || val->k == EK::Bool || val->k == EK::Null ||
                    val->k == EK::Str;
      if (!simple) {
        Var* tmp = newVar(strtab.intern(""), val->ty->plain(), val->loc);
        initPre.push(let(tmp, val, val->loc));
        val = nameOf(tmp, val->loc);
      }
      i->e = val;
      return;
    }
    for (Init* s : i->sub)
      hoistInit(s);
  }
  void mergeInit(Init* dst, const Init* src) {
    if (src->e) {
      dst->sub.clear();
      dst->e = src->e;
      dst->which = src->which;
      return;
    }
    if (src->which >= 0)
      setUnion(dst, (u32)src->which);
    for (u32 k = 0; k < src->sub.n; k++)
      if (src->sub[k])
        mergeInit(subInit(dst, k), src->sub[k]);
  }
  // .a[3].b = value; the index after the first is where the list goes on
  u32 designator(Type* t, Init* i) {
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
      if (path.n > 1) {
        // a member of an anonymous one
        at -= 2;
        designator(subType(t, n), subInit(i, n));
        nested = true;
        return n;
      }
    }
    Type* st = subType(t, n);
    bool deep = k() == T_DOT || k() == T_LBRACK;
    if (deep) {
      if (to == n) {
        designator(st, subInit(i, n));
      } else {
        Init* tmp = A.make<Init>();
        designator(st, tmp);
        hoistInit(tmp);
        for (u32 j = n; j <= to; j++)
          mergeInit(subInit(i, j), tmp);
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
          mergeInit(x, first);
        }
      }
    }
    nested = deep;
    return to;
  }
  // the literal of type t from i; null for zero
  Expr* literal(Type* t, Init* i, const Loc& l) {
    if (!i)
      return nullptr;
    if (i->e)
      return i->e;
    if (t->kind == Type::Array) {
      Expr* e = mk(EK::ArrayLit, t, l);
      Vec<Expr*> es;
      for (Init* s : i->sub) {
        Expr* x = literal(t->elem, s, l);
        es.push(x ? x : zero(t->elem, l));
      }
      e->args = A.slice(es);
      return e;
    }
    if (t->kind != Type::Struct)
      return nullptr;
    CStruct* d = (CStruct*)t->sd;
    Expr* e = zero(t, l);
    for (u32 n = 0; n < i->sub.n; n++) {
      const Member_& x = d->members[n];
      Expr* v = literal(x.ty, i->sub[n], l);
      if (!v || (d->isUnion && i->which != (i32)n))
        continue;
      if (!x.bits) {
        e->args[(u32)x.field] = v;
        continue;
      }
      v = fold(v);
      if (v->k != EK::Int)
        cError(v->loc, "a bit-field's initializer has to be constant so far");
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
    return e;
  }
  // reads an initializer; completes an array's length
  Expr* initializer(Type*& t, const Loc& l, Vec<Stmt*>* pre = nullptr) {
    if (!(t->kind == Type::Array && !t->len))
      needComplete(t, l);
    u32 preMark = initPre.n;
    Init* i = A.make<Init>();
    if (t->kind == Type::Array && k() != T_LBRACE && k() != T_STR)
      cError(loc(), "an array's initializer needs braces");
    initOf(t, i);
    if (t->kind == Type::Array && !t->len) {
      if (!i->sub.n)
        cError(l, "an array without elements");
      t = types.array(t->elem, i->sub.n);
    }
    Expr* e = literal(t, i, l);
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

  // --- declarations (6.7) ---
  void staticAssert() {
    Loc l = loc();
    at++;
    expect(T_LPAREN);
    i64 v = constInt("a static assertion");
    const char* msg = "";
    if (accept(T_COMMA))
      msg = S(string()->sym);
    expect(T_RPAREN);
    expect(T_SEMI);
    if (!v)
      cError(l, "static assertion failed: %s", msg);
  }
  void addFunc(Func* f) {
    if (f->used)
      return;
    if (f->index < m.funcs.n && m.funcs[f->index] == f)
      return;
    f->used = true;
    f->index = m.funcs.n;
    m.funcs.push(f);
  }
  Var* global(Sym name, Type* t, const Loc& l) {
    Var* v = A.make<Var>();
    v->name = name;
    v->ty = t;
    v->loc = l;
    v->global = v->mut = v->mem = true;
    v->state = 2;
    return v;
  }
  void addGlobal(Var* v, Expr* init) {
    // an initializer of only zeros needs no data
    if (init && (v->mut || v->tls) && allZero(init))
      init = nullptr;
    Stmt* s = mkS(SK::Let, v->loc);
    s->var = v;
    s->e = init;
    m.globals.push(s);
  }
  static bool allZero(Expr* e) {
    if (e->k == EK::ArrayLit || e->k == EK::StructLit) {
      for (Expr* x : e->args)
        if (x && !allZero(x))
          return false;
      return true;
    }
    return (e->k == EK::Int || e->k == EK::Float) && !e->ival;
  }
  // "name" after a declarator names its symbol
  Sym asmName(Sym s) {
    if (acceptKey(K___asm__)) {
      expect(T_LPAREN);
      s = string()->sym;
      expect(T_RPAREN);
    }
    return s;
  }
  Func* declareFunc(Declor& d, const Spec& sp) {
    Type* ft = d.ty->elem;
    Ent* old = get(names, d.name);
    if (old && old->k == Ent::Func_ && old->ty != d.ty && !noproto(old->ty->elem) && !noproto(ft))
      cError(d.loc, "'%s' is declared with another type", S(d.name));
    Func* f = nullptr;
    bool stat = sp.store == K_static || (old && old->k == Ent::Func_ && !old->fn->pub);
    if (old && old->k == Ent::Func_)
      f = old->fn;
    Sym link = asmName(d.name);
    Spec lsp = sp;
    attributes(&lsp);
    u8 hooks = (old && old->k == Ent::Func_ ? old->hooks : 0) | (lsp.ctor ? 1 : 0) | (lsp.dtor ? 2 : 0);
    Extern* x = stat ? nullptr : ext(link);
    if (!f && x && x->fn) {
      f = x->fn;
      // rivr's function, or the one of another file
      if (f->ty != ft && !sameAbi(f->ty, ft))
        cError(d.loc, "'%s' is defined with another type", S(link));
    }
    if (!f) {
      f = A.make<Func>();
      f->name = link;
      f->loc = d.loc;
      f->pub = !stat;
    }
    if (lsp.isConst)
      f->isConst = true;
    if (lsp.isPure)
      f->isPure = true;
    if (lsp.section)
      f->section = lsp.section;
    // glibc <sys/cdefs.h> erases __attribute__((__const__)) when __GNUC__ is undefined.
    if (!f->isConst && ft->params.n == 0) {
      std::string_view fnm = S(link);
      if (fnm == "__ctype_b_loc" || fnm == "__ctype_tolower_loc" || fnm == "__ctype_toupper_loc" ||
          fnm == "__errno_location")
        f->isConst = true;
    }
    if (x && !x->fn) {
      if (x->var)
        cError(d.loc, "'%s' is a variable elsewhere", S(link));
      x->fn = f;
    }
    if (!f->checked && (!f->ty || noproto(f->ty))) {
      f->ty = ft;
      f->ret = ft->elem;
    }
    Ent* e = bind(d.name, Ent::Func_, noproto(ft) && old && old->k == Ent::Func_ ? old->ty : d.ty, d.loc);
    e->fn = f;
    e->hooks = hooks;
    return f;
  }
  bool sameAbi(Type* a, Type* b) const {
    if (noproto(a) || noproto(b))
      return true;
    auto same = [](Type* x, Type* y) {
      if (isPtr(x) && isPtr(y))
        return true;
      return (x->kind == y->kind || (isInt(x) && isInt(y))) && x->size() == y->size();
    };
    if (a->params.n != b->params.n || !same(a->elem, b->elem))
      return false;
    for (u32 i = 0; i < a->params.n; i++)
      if (!same(a->params[i], b->params[i]))
        return false;
    return true;
  }
  void define(Declor& d, const Spec& sp) {
    Func* f = declareFunc(d, sp);
    Extern* x = f->pub ? ext(f->name) : nullptr;
    if (f->checked || (x && x->defined))
      cError(d.loc, "redefinition of '%s'", S(d.name));
    if (x)
      x->defined = true;
    Type* ft = d.ty->elem;
    if (variadic(ft)) {
      if (T.cc != CC_SYSV_X64 && T.cc != CC_AAPCS64)
        cError(d.loc, "definitions of functions with '...' are not supported yet");
      f->variadic = true;
      Vec<Type*> fixed;
      for (u32 k = 0; k + 1 < ft->params.n; k++)
        fixed.push(ft->params[k]);
      ft = types.fn(ft->elem, fixed);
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
    f->inlineHint = sp.inl;
    addFunc(f);
    u8 hooks = get(names, d.name)->hooks;
    if (hooks) {
      auto addHook = [&](const char* sec) {
        StrBuf nb;
        nb.put("__rivr_").put(sec + 1).put('_').putU64(statics++);
        Var* gv = global(nb.intern(), f->ty, d.loc);
        gv->section = strtab.intern(sec);
        Expr* fnRef = mk(EK::Addr, f->ty, d.loc);
        fnRef->fn = f;
        addGlobal(gv, fnRef);
      };
      if (hooks & 1)
        addHook(".init_array");
      if (hooks & 2)
        addHook(".fini_array");
    }
    fn = f;
    jumps = false;
    labels.clear();
    hoisted.clear();
    bitRefs.clear();
    vlaTypes.clear();
    u32 mark = enter();
    Vec<Param> ps;
    for (Param_& p : d.params) {
      needComplete(p.ty, p.loc);
      noLongDouble(p.ty, p.loc);
      Var* v = newVar(p.name, p.ty, p.loc);
      v->param = true;
      Param q;
      q.name = p.name;
      q.loc = p.loc;
      q.var = v;
      ps.push(q);
      if (p.name) {
        Ent* e = bind(p.name, Ent::Var_, p.ty, p.loc);
        e->var = v;
        e->rank = p.rank;
      }
    }
    f->params = A.slice(ps);
    Stmt* body = block(false);
    leave(mark);
    Vec<Stmt*> ss;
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
  }

  // true if a declaration was read; the statements of local ones in out
  void declaration(Vec<Stmt*>* out) {
    if (key() == K__Static_assert) {
      staticAssert();
      return;
    }
    Spec sp;
    specifiers(sp);
    if (accept(T_SEMI))
      return;
    for (bool first = true;; first = false) {
      Declor d;
      declarator(sp.ty, sp.cnst, d);
      if (!d.name)
        cError(d.loc, "expected a name, found '%s'", S(peek().s));
      if (sp.store == K_typedef) {
        attributes();
        if (out)
          materializeVla(d.ty, *out, d.loc);
        Ent* td = bind(d.name, Ent::Typedef, d.ty, d.loc);
        td->cnst = d.cnst;
        if (d.ty == sp.ty)
          td->rank = sp.rank;
      } else if (isFnType(d.ty)) {
        if (sp.tls)
          cError(d.loc, "'_Thread_local' cannot be applied to a function");
        Spec lsp = sp;
        if (first && !out)
          attributes(&lsp);
        if (first && !out && k() == T_LBRACE) {
          define(d, lsp);
          return;
        }
        declareFunc(d, lsp);
      } else {
        variable(d, sp, out);
      }
      if (!accept(T_COMMA))
        break;
    }
    expect(T_SEMI);
  }
  void variable(Declor& d, const Spec& sp, Vec<Stmt*>* out) {
    Sym link = asmName(d.name);
    Spec lsp = sp;
    attributes(&lsp);
    noLongDouble(d.ty, d.loc);
    if (d.ty->kind == Type::Void)
      cError(d.loc, "'%s' is void", S(d.name));
    if (out && lsp.store != K_extern) {
      localVar(d, lsp, *out);
      return;
    }
    bool stat = sp.store == K_static;
    bool init = k() == T_ASSIGN;
    Ent* old = get(names, d.name);
    Extern* x = nullptr;
    Var* v = nullptr;
    if (old && old->k == Ent::Var_ && old->var->global && (old->depth == depth || out)) {
      v = old->var;
      stat |= !v->pub;
    }
    // static ones are completed at the end of their file too
    x = stat ? (v ? staticOf(v) : nullptr) : ext(link);
    if (!v && x)
      v = x->var;
    if (!v) {
      v = global(link, d.ty, d.loc);
      v->pub = !stat;
      v->tls = lsp.tls;
      v->mut = !d.cnst || d.ty->anyVol();
    } else if (v->tls != lsp.tls) {
      cError(d.loc, "conflicting '_Thread_local' declaration of '%s'", S(d.name));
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
    Ent* e = bind(d.name, Ent::Var_, d.ty->kind == Type::Array && !d.ty->len ? v->ty : d.ty, d.loc);
    e->var = v;
    if (d.ty == sp.ty)
      e->rank = sp.rank;
    if (lsp.align > v->align)
      v->align = lsp.align;
    if (lsp.section)
      v->section = lsp.section;
    if (sp.store != K_extern || init)
      x->tentative = true;
    if (init) {
      at++;
      if (x->defined)
        cError(d.loc, "redefinition of '%s'", S(d.name));
      Type* t = d.ty;
      x->init = constant(initializer(t, d.loc));
      x->defined = true;
      v->ty = e->ty = t;
      v->mut = !d.cnst || t->anyVol();
      v->loc = d.loc;
    }
  }
  Vec<Extern*> statObjs;
  Extern* staticOf(Var* v) {
    for (Extern* x : statObjs)
      if (x->var == v)
        return x;
    return nullptr;
  }
  void localVar(Declor& d, const Spec& sp, Vec<Stmt*>& out) {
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
    if (sp.store == K_static) {
      Var* v = global(strtab.internf("%s.%u", S(d.name), statics++), d.ty, d.loc);
      v->tls = sp.tls;
      v->mut = !d.cnst || d.ty->anyVol();
      Ent* e = bind(d.name, Ent::Var_, d.ty, d.loc);
      e->var = v;
      if (d.ty == sp.ty)
        e->rank = sp.rank;
      Expr* init = nullptr;
      if (accept(T_ASSIGN)) {
        init = constant(initializer(d.ty, d.loc));
        v->ty = e->ty = d.ty;
        v->mut = !d.cnst || d.ty->anyVol();
      }
      needComplete(v->ty, d.loc);
      v->align = sp.align;
      addGlobal(v, init);
      return;
    }
    if (sp.tls)
      cError(d.loc, "block-scope '_Thread_local' variable must be 'static' or 'extern'");
    Var* v = newVar(d.name, d.ty, d.loc);
    v->mut = !d.cnst;
    v->align = sp.align;
    Ent* e = bind(d.name, Ent::Var_, d.ty, d.loc);
    e->var = v;
    if (d.ty == sp.ty)
      e->rank = sp.rank;
    Expr* init = nullptr;
    if (accept(T_ASSIGN)) {
      init = initializer(d.ty, d.loc, &out);
      v->ty = e->ty = d.ty;
    }
    needComplete(d.ty, d.loc);
    out.push(let(v, init, d.loc));
  }

  // --- statements (6.8) ---
  Stmt* block(bool scope = true) {
    Stmt* b = mkS(SK::Block, loc());
    expect(T_LBRACE);
    u32 mark = scope ? enter() : 0;
    Vec<Stmt*> ss;
    while (k() != T_RBRACE) {
      if (at >= toks.n)
        cError(b->loc, "'{' without '}'");
      if ((isType() && k(1) != T_COLON) || key() == K__Static_assert)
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
  Stmt* one() {
    Vec<Stmt*> ss;
    Loc l = loc();
    u32 mark = enter();
    statement(ss);
    leave(mark);
    if (ss.n == 1)
      return ss[0];
    Stmt* b = mkS(SK::Block, l);
    b->body = A.slice(ss);
    return b;
  }
  Stmt* loopBody() {
    ctl.push(nullptr);
    Stmt* s = one();
    ctl.pop();
    return s;
  }
  Expr* condition() {
    expect(T_LPAREN);
    Expr* e = isTrue(expr());
    expect(T_RPAREN);
    return e;
  }
  Stmt* effect(Expr* e) {
    Stmt* s = exprStmt(rv(e));
    dropValue(s);
    return s;
  }
  LabelRef& labelRef(Sym s, const Loc& l) {
    for (LabelRef& r : labels)
      if (r.name == s)
        return r;
    LabelRef r{s, mkS(SK::Label, l), false, l};
    labels.push(r);
    jumps = true;
    return labels.back();
  }
  Stmt* jump(Stmt* label, const Loc& l) {
    Stmt* g = mkS(SK::Goto, l);
    g->then_ = label;
    return g;
  }
  void statement(Vec<Stmt*>& out) {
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
      if (k() != T_RBRACE)
        statement(out);
      return;
    }
    switch (key()) {
    case K_if: {
      Stmt* root = mkS(SK::If, l);
      Stmt* s = root;
      for (;;) {
        at++;
        s->e = condition();
        s->then_ = one();
        if (!acceptKey(K_else))
          break;
        if (key() == K_if) {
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
    case K_for: {
      at++;
      expect(T_LPAREN);
      u32 mark = enter();
      Vec<Stmt*> ss;
      if (isType())
        declaration(&ss);
      else if (!accept(T_SEMI)) {
        ss.push(effect(expr()));
        expect(T_SEMI);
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
      if (k() != T_RBRACE)
        statement(out);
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
      Sym s = ident("a label");
      out.push(jump(labelRef(s, l).label, l));
      expect(T_SEMI);
      return;
    }
    case K_return: {
      at++;
      Stmt* s = mkS(SK::Return, l);
      if (k() != T_SEMI) {
        Expr* e = expr();
        if (fn->ret->kind == Type::Void)
          out.push(effect(e));
        else
          s->e = convert(e, fn->ret, "return");
      } else if (fn->ret->kind != Type::Void) {
        s->e = zero(fn->ret, l);
      }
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
  void cAsmStmt(Loc l, Vec<Stmt*>& out) {
    at++;
    bool vol = false, isGoto = false;
    while (key() == K_volatile || key() == K_inline || key() == K_goto) {
      vol |= key() == K_volatile;
      isGoto |= key() == K_goto;
      at++;
    }
    if (isGoto)
      cError(l, "'asm goto' is not supported");
    expect(T_LPAREN);
    std::string_view tmpl = S(string()->sym);
    AsmStmt* a = A.make<AsmStmt>();
    Vec<AsmCode> code;
    Vec<AsmOp> outs, ins;
    Vec<AsmClob> clobs;

    bool isX86 = T.cc == CC_SYSV_X64 || T.cc == CC_MS_X64 || T.cc == CC_I386;
    bool isX64 = T.cc == CC_SYSV_X64 || T.cc == CC_MS_X64;
    bool isArm64 = T.cc == CC_AAPCS64;
    bool isRv64 = T.cc == CC_LP64D;

    auto mapRegName = [&](std::string_view r, Loc rl) -> u32 {
      if (r.size() && r[0] == '%')
        r.remove_prefix(1);
      std::string_view rn = r;
      if (isX86) {
        if (r == "a" || r == "al" || r == "ah" || r == "ax" || r == "eax" || r == "rax")
          rn = isX64 ? "rax" : "eax";
        else if (r == "b" || r == "bl" || r == "bh" || r == "bx" || r == "ebx" || r == "rbx")
          rn = isX64 ? "rbx" : "ebx";
        else if (r == "c" || r == "cl" || r == "ch" || r == "cx" || r == "ecx" || r == "rcx")
          rn = isX64 ? "rcx" : "ecx";
        else if (r == "d" || r == "dl" || r == "dh" || r == "dx" || r == "edx" || r == "rdx")
          rn = isX64 ? "rdx" : "edx";
        else if (r == "S" || r == "si" || r == "sil" || r == "esi" || r == "rsi")
          rn = isX64 ? "rsi" : "esi";
        else if (r == "D" || r == "di" || r == "dil" || r == "edi" || r == "rdi")
          rn = isX64 ? "rdi" : "edi";
        else if (r == "bp" || r == "ebp" || r == "rbp")
          rn = isX64 ? "rbp" : "ebp";
        else if (r == "sp" || r == "esp" || r == "rsp")
          rn = isX64 ? "rsp" : "esp";
        else if (isX64 && r.size() >= 3 && r[0] == 'r' && (r.back() == 'd' || r.back() == 'w' || r.back() == 'b'))
          rn = r.substr(0, r.size() - 1);
      }
      u32 p = T.regByName(rn);
      if (p == ~0u)
        cError(rl, "unsupported inline assembly register '%.*s'", (int)r.size(), r.data());
      return p;
    };

    struct ParsedOp {
      Sym symName = 0;
      std::string_view constr;
      Loc loc;
      Expr* e = nullptr;
      bool isOut = false;
      bool isRW = false;
      bool earlyClob = false;
      bool isImm = false;
      bool isMem = false;
      bool isXmm = false;
      bool isQ = false;
      bool hasTie = false;
      i64 immVal = 0;
      i32 tiedTo = -1;
      u32 phys = ~0u;
    };
    Vec<ParsedOp> ops;
    u32 nOuts = 0;

    auto parseOpList = [&](bool isOut) {
      if (k() == T_COLON || k() == T_RPAREN)
        return;
      do {
        ParsedOp op;
        op.loc = loc();
        op.isOut = isOut;
        if (accept(T_LBRACK)) {
          if (k() != T_IDENT)
            cError(loc(), "expected symbolic operand name");
          op.symName = toks[at++].s;
          expect(T_RBRACK);
        }
        op.constr = S(string()->sym);
        expect(T_LPAREN);
        op.e = assignment();
        expect(T_RPAREN);
        ops.push(op);
        if (isOut)
          nOuts++;
      } while (accept(T_COMMA));
    };

    RegSet clobMask;
    bool basic = true;  // without operands: no %-substitution in the template
    // C_DCOLON ('::') in asm(...) splits into two empty ':' sections (e.g. '::: "memory"')
    bool pendingColon = false;
    auto asmColon = [&]() -> bool {
      if (pendingColon) {
        pendingColon = false;
        return true;
      }
      if (accept(C_DCOLON)) {
        pendingColon = true;
        return true;
      }
      return accept(T_COLON);
    };
    if (asmColon()) {
      basic = false;
      if (!pendingColon)
        parseOpList(true);
      if (asmColon()) {
        if (!pendingColon)
          parseOpList(false);
        if (asmColon()) {
          if (k() != T_COLON && k() != C_DCOLON && k() != T_RPAREN) {
            do {
              Loc cl = loc();
              Sym nm = string()->sym;
              std::string_view cs = S(nm);
              if (cs == "memory") {
                a->clobMem = true;
                clobs.push(AsmClob{nm, cl, 0});
              } else if (cs == "cc") {
                a->clobCC = true;
                clobs.push(AsmClob{nm, cl, 0});
              } else {
                u32 phys = mapRegName(cs, cl);
                clobMask.set(phys);
                clobs.push(AsmClob{nm, cl, phys});
              }
            } while (accept(T_COMMA));
          }
        }
      }
    }
    expect(T_RPAREN);
    expect(T_SEMI);

    // Register pools for general-purpose and XMM allocation
    Vec<u32> gpPool, qPool, xmmPool;
    if (isX64) {
      for (const char* rn : {"rax", "rcx", "rdx", "rsi", "rdi", "r8", "r9", "r10", "r11"})
        gpPool.push(T.regByName(rn));
      for (const char* rn : {"rax", "rcx", "rdx", "rbx"})
        qPool.push(T.regByName(rn));
      for (const char* rn : {"xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7"})
        xmmPool.push(T.regByName(rn));
    } else if (isX86) {
      for (const char* rn : {"eax", "ecx", "edx", "esi", "edi", "ebx"})
        gpPool.push(T.regByName(rn));
      for (const char* rn : {"eax", "ecx", "edx", "ebx"})
        qPool.push(T.regByName(rn));
      for (const char* rn : {"xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5"})
        xmmPool.push(T.regByName(rn));
    } else if (isArm64) {
      for (const char* rn : {"x0", "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x9", "x10", "x11", "x12"})
        gpPool.push(T.regByName(rn));
    } else if (isRv64) {
      for (const char* rn : {"a0", "a1", "a2", "a3", "a4", "a5", "a6", "a7", "t0", "t1", "t2", "t3"})
        gpPool.push(T.regByName(rn));
    } else {
      for (u32 r : T.ri.order[RC_INT])
        if (T.ri.callerSaved.has(r))
          gpPool.push(r);
    }

    auto orSet = [](RegSet x, const RegSet& y) -> RegSet {
      for (u32 i = 0; i < NPHYS / 64; i++)
        x.w[i] |= y.w[i];
      return x;
    };
    RegSet usedOut, usedIn, earlyClobMask;

    auto checkRegType = [&](Type* t, bool xmm, Loc rl) {
      Type* p = t->plain();
      if (xmm) {
        if (!p->isFloat())
          cError(rl, "floating-point operand required for inline assembly constraint");
      } else {
        if (!(p->isInt() || p->kind == Type::Bool || p->kind == Type::Ptr) || p->size() > types.ptrBytes)
          cError(rl, "scalar word-sized operand required for inline assembly constraint");
      }
    };

    // Pass 1: parse constraint letters & assign fixed registers
    for (u32 idx = 0; idx < ops.n; idx++) {
      ParsedOp& op = ops[idx];
      if (isBits(op.e))
        cError(op.loc, "bit-field in inline assembly operand");
      if (op.isOut)
        modifiable(op.e);
      std::string_view cs = op.constr;
      while (cs.size() && (cs[0] == '=' || cs[0] == '+' || cs[0] == '&' || cs[0] == '%')) {
        if (cs[0] == '+')
          op.isRW = true;
        else if (cs[0] == '&')
          op.earlyClob = true;
        cs.remove_prefix(1);
      }
      if (cs.empty())
        cError(op.loc, "empty inline assembly constraint");
      if (!op.isOut && cs[0] >= '0' && cs[0] <= '9') {
        u32 ti = 0;
        while (cs.size() && cs[0] >= '0' && cs[0] <= '9') {
          ti = ti * 10 + (u32)(cs[0] - '0');
          cs.remove_prefix(1);
        }
        if (ti >= nOuts)
          cError(op.loc, "tied operand %u out of range", ti);
        if (ops[ti].isMem || ops[ti].isImm)
          cError(op.loc, "cannot tie input operand to memory or immediate output %u", ti);
        if (ops[ti].hasTie || ops[ti].isRW)
          cError(op.loc, "duplicate tied operand for output %u", ti);
        ops[ti].hasTie = true;
        if (ops[ti].phys != ~0u) {
          if (usedIn.has(ops[ti].phys))
            cError(op.loc, "tied operand conflicts with fixed input register");
          usedIn.set(ops[ti].phys);
        }
        op.isXmm = ops[ti].isXmm;
        op.e = rv(op.e);
        checkRegType(op.e->ty, op.isXmm, op.loc);
        op.tiedTo = (i32)ti;
        continue;
      }
      bool hasReg = false, hasMem = false, hasImm = false, hasXmm = false, hasQ = false;
      u32 fixed = ~0u;
      for (char ch : cs) {
        if (isX86 && (ch == 'a' || ch == 'b' || ch == 'c' || ch == 'd' || ch == 'S' || ch == 'D')) {
          char buf[2] = {ch, 0};
          fixed = mapRegName(std::string_view(buf, 1), op.loc);
        } else if (ch == 'r' || ch == 'g' || ch == 'w') {
          hasReg = true;
        } else if (ch == 'q') {
          hasQ = true;
          hasReg = true;
        } else if (ch == 'x') {
          hasXmm = true;
        } else if (ch == 'm') {
          hasMem = true;
        } else if (ch == 'i' || ch == 'n' || ch == 'I' || ch == 'N') {
          hasImm = true;
        }
      }
      if (fixed != ~0u) {
        if (clobMask.has(fixed))
          cError(op.loc, "inline assembly operand conflicts with clobber");
        op.phys = fixed;
        if (op.isOut) {
          if (usedOut.has(fixed))
            cError(op.loc, "duplicate fixed output register in inline assembly");
          if (op.isRW && usedIn.has(fixed))
            cError(op.loc, "duplicate fixed input register in inline assembly");
          checkRegType(op.e->ty, false, op.loc);
          usedOut.set(fixed);
          if (op.isRW)
            usedIn.set(fixed);
          if (op.earlyClob)
            earlyClobMask.set(fixed);
        } else {
          if (usedIn.has(fixed))
            cError(op.loc, "duplicate fixed input register in inline assembly");
          if (earlyClobMask.has(fixed))
            cError(op.loc, "fixed input register conflicts with early-clobber output");
          op.e = rv(op.e);
          checkRegType(op.e->ty, false, op.loc);
          usedIn.set(fixed);
        }
      } else if (!op.isOut && hasImm && evalInt(op.e, op.immVal)) {
        op.isImm = true;
      } else if (hasMem && !hasReg && !hasXmm) {
        if (!op.isOut && !isLval(op.e))
          cError(op.loc, "memory operand in inline assembly must be an lvalue");
        op.isMem = true;
      } else if (hasXmm && !hasReg) {
        if (!op.isOut)
          op.e = rv(op.e);
        checkRegType(op.e->ty, true, op.loc);
        op.isXmm = true;
      } else if (hasQ) {
        if (!op.isOut)
          op.e = rv(op.e);
        checkRegType(op.e->ty, false, op.loc);
        op.isQ = true;
      } else if (hasReg) {
        if (!op.isOut)
          op.e = rv(op.e);
        checkRegType(op.e->ty, false, op.loc);
      } else {
        cError(op.loc, "unsupported inline assembly constraint '%.*s'", (int)op.constr.size(), op.constr.data());
      }
    }

    auto allocReg = [&](const Vec<u32>& pool, const RegSet& forbid, Loc rl) -> u32 {
      for (u32 r : pool)
        if (!forbid.has(r))
          return r;
      cError(rl, "no free register available for inline assembly operand");
      return 0;
    };

    // Pass 2: assign registers to non-fixed outputs
    for (u32 idx = 0; idx < nOuts; idx++) {
      ParsedOp& op = ops[idx];
      if (op.phys != ~0u)
        continue;
      RegSet forbid = orSet(clobMask, usedOut);
      if (op.earlyClob || op.isRW || op.isMem || op.hasTie)
        forbid = orSet(forbid, usedIn);
      const Vec<u32>& pool = op.isXmm ? xmmPool : (op.isQ && qPool.n ? qPool : gpPool);
      op.phys = allocReg(pool, forbid, op.loc);
      usedOut.set(op.phys);
      if (op.isRW || op.isMem || op.hasTie)
        usedIn.set(op.phys);
      if (op.earlyClob)
        earlyClobMask.set(op.phys);
    }

    // Pass 3a: assign tied inputs before free inputs so free inputs never collide with tied targets
    for (u32 idx = nOuts; idx < ops.n; idx++) {
      ParsedOp& op = ops[idx];
      if (op.tiedTo >= 0) {
        op.phys = ops[(u32)op.tiedTo].phys;
        usedIn.set(op.phys);
      }
    }

    // Pass 3b: assign registers to non-fixed, non-tied inputs
    for (u32 idx = nOuts; idx < ops.n; idx++) {
      ParsedOp& op = ops[idx];
      if (op.isImm || op.phys != ~0u)
        continue;
      RegSet forbid = orSet(orSet(clobMask, usedIn), earlyClobMask);
      const Vec<u32>& pool = op.isXmm ? xmmPool : (op.isQ && qPool.n ? qPool : gpPool);
      op.phys = allocReg(pool, forbid, op.loc);
      usedIn.set(op.phys);
    }

    // Build AsmOp lists for lowering
    for (u32 idx = 0; idx < ops.n; idx++) {
      ParsedOp& op = ops[idx];
      if (op.isImm)
        continue;
      Sym cs = strtab.intern(op.constr);
      if (op.isOut) {
        if (op.isMem) {
          a->clobMem = true;
          ins.push(AsmOp{cs, op.loc, addrOf(op.e, types.ptr(types.tu8)), op.phys});
        } else {
          if (op.isRW)
            op.e = once(op.e, out);
          outs.push(AsmOp{cs, op.loc, op.e, op.phys});
          if (op.isRW)
            ins.push(AsmOp{cs, op.loc, rv(op.e), op.phys});
        }
      } else {
        Expr* ie = op.isMem ? addrOf(op.e, types.ptr(types.tu8)) : op.e;
        ins.push(AsmOp{cs, op.loc, ie, op.phys});
      }
    }

    // Assemble the template: GNU syntax (x86 in AT&T order); a literal register
    // is %%name in extended asm, %name in basic asm
    auto trim = [](std::string_view s) -> std::string_view {
      while (s.size() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n'))
        s.remove_prefix(1);
      while (s.size() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n'))
        s.remove_suffix(1);
      return s;
    };
    auto emitB = [&](u8 b) { code.push(AsmCode{nullptr, b, 1}); };
    auto emitN = [&](u64 v, u32 n) {
      for (u32 k = 0; k < n; k++)
        emitB((u8)(v >> (k * 8)));
    };
    auto emit32 = [&](u32 v) { emitN(v, 4); };
    auto bad = [&](const char* what, std::string_view s) {
      cError(l, "%s in inline assembly: '%.*s'", what, (int)s.size(), s.data());
    };
    // a number as GNU as reads it: 0x hex, 0b binary, a leading 0 octal, '-' negates
    auto number = [&](std::string_view s, i64& v) -> bool {
      bool neg = s.size() && s[0] == '-';
      if (neg)
        s.remove_prefix(1);
      u32 base = 10;
      if (s.size() > 2 && s[0] == '0' && (s[1] | 32) == 'x')
        base = 16, s.remove_prefix(2);
      else if (s.size() > 2 && s[0] == '0' && (s[1] | 32) == 'b')
        base = 2, s.remove_prefix(2);
      else if (s.size() > 1 && s[0] == '0')
        base = 8, s.remove_prefix(1);
      u64 u = 0;
      for (char ch : s) {
        u32 d = ch >= '0' && ch <= '9' ? (u32)(ch - '0') : (ch | 32) >= 'a' && (ch | 32) <= 'f' ? (u32)((ch | 32) - 'a' + 10)
                                                                                                : 99;
        if (d >= base || u > (~0ull - d) / base)
          return false;
        u = u * base + d;
      }
      v = (i64)(neg ? 0 - u : u);
      return s.size() > 0;
    };
    // an operand reference after '%': an optional modifier letter, then N or [name]
    auto opRef = [&](std::string_view s, char& mod) -> const ParsedOp& {
      std::string_view t = s;
      mod = 0;
      if (t.size() > 1 && (t[0] | 32) >= 'a' && (t[0] | 32) <= 'z' && (t[1] == '[' || (t[1] >= '0' && t[1] <= '9')))
        mod = t[0], t.remove_prefix(1);
      u32 oi = ~0u;
      if (t.size() > 2 && t[0] == '[' && t.back() == ']') {
        Sym nm = strtab.intern(t.substr(1, t.size() - 2));
        for (u32 j = 0; j < ops.n; j++)
          if (ops[j].symName == nm)
            oi = j;
      } else if (t.size() && t.size() < 4 && t.find_first_not_of("0123456789") == std::string_view::npos) {
        oi = 0;
        for (char ch : t)
          oi = oi * 10 + (u32)(ch - '0');
      }
      if (oi >= ops.n)
        bad("invalid operand reference", s);
      return ops[oi];
    };
    std::string_view pct = basic ? "%" : "%%";
    bool lock = false;  // x86: the line's instruction has the lock prefix

    // an x86 operand: a register (hardware number, bytes; high byte %ah..%bh or a
    // byte register that needs REX), an immediate, memory disp(base,index,scale)
    struct XOp {
      enum K : u8 { None,
                    Reg,
                    Mem,
                    Imm } k = None;
      u32 reg = 0, width = 0, scale = 1, aw = 0;
      bool hi8 = false, rex8 = false;
      i32 base = -1, index = -1;
      i64 imm = 0;  // Imm: the value, Mem: the displacement
    };
    auto x86Reg = [&](std::string_view n, XOp& r) -> bool {
      static const char* const r16[] = {"ax", "cx", "dx", "bx", "sp", "bp", "si", "di"};
      static const char* const r8[] = {"al", "cl", "dl", "bl", "ah", "ch", "dh", "bh", "spl", "bpl", "sil", "dil"};
      r.k = XOp::Reg;
      for (u32 i = 0; i < countof(r8); i++)
        if (n == r8[i]) {
          r.reg = i < 8 ? i : i - 4, r.width = 1, r.hi8 = i >= 4 && i < 8, r.rex8 = i >= 8;
          return isX64 || !r.rex8;
        }
      for (u32 i = 0; i < countof(r16); i++) {
        std::string_view s = r16[i];
        r.reg = i;
        if (n == s)
          return r.width = 2, true;
        if (n.size() == 3 && n.substr(1) == s && (n[0] == 'e' || (n[0] == 'r' && isX64)))
          return r.width = n[0] == 'e' ? 4 : 8, true;
      }
      if (!isX64 || n.size() < 2 || n[0] != 'r')
        return false;
      n.remove_prefix(1);
      r.width = n.back() == 'd' ? 4 : n.back() == 'w' ? 2
                                  : n.back() == 'b'   ? 1
                                                      : 8;
      if (r.width != 8)
        n.remove_suffix(1);
      r.rex8 = r.width == 1;
      i64 v;
      return n.size() && n[0] != '0' && number(n, v) && v >= 8 && v < 16 && (r.reg = (u32)v, true);
    };
    // a register: %%name, or an operand reference (also an immediate or memory operand)
    auto xRegOp = [&](std::string_view s, XOp& r) -> bool {
      if (s.substr(0, pct.size()) == pct) {
        if (!x86Reg(s.substr(pct.size()), r))
          bad("unknown register", s);
        return true;
      }
      if (basic || s.size() < 2 || s[0] != '%')
        return false;
      char mod;
      const ParsedOp& p = opRef(s.substr(1), mod);
      if (p.isImm) {
        r.k = XOp::Imm, r.imm = p.immVal;
        return true;
      }
      if (p.isXmm || p.phys >= (isX64 ? 16u : 8u))
        bad("not a general register operand", s);
      if (p.isMem) {
        r.k = XOp::Mem, r.base = (i32)p.phys, r.aw = isX64 ? 8 : 4;
        return true;
      }
      r.k = XOp::Reg, r.reg = p.phys;
      r.width = mod == 'b' || mod == 'h' ? 1 : mod == 'w' ? 2
                                           : mod == 'k'   ? 4
                                           : mod == 'q'   ? 8
                                                          : (u32)p.e->ty->size();
      r.hi8 = mod == 'h';
      if (r.hi8 && r.reg >= 4)
        bad("no high byte register for", s);
      r.hi8 ? r.reg += 4 : 0;
      r.rex8 = r.width == 1 && !r.hi8 && r.reg >= 4;
      if ((r.width != 1 && r.width != 2 && r.width != 4 && r.width != 8) || (r.width == 8 && !isX64) || (r.rex8 && !isX64))
        bad("no register of the operand's size for", s);
      return true;
    };
    auto xOp = [&](std::string_view t) -> XOp {
      XOp r;
      if (t.size() > 1 && t[0] == '$') {
        t.remove_prefix(1);
        if (number(t, r.imm) || (t[0] == '%' && xRegOp(t, r) && r.k == XOp::Imm))
          return r.k = XOp::Imm, r;
        bad("invalid immediate", t);
      }
      size_t lp = t.find('(');
      if (lp != std::string_view::npos && t.back() == ')') {
        std::string_view d = trim(t.substr(0, lp)), in = t.substr(lp + 1, t.size() - lp - 2);
        if (d.size() && !number(d, r.imm))
          bad("invalid displacement", t);
        Vec<std::string_view> part;
        for (size_t c; (c = in.find(',')) != std::string_view::npos; in.remove_prefix(c + 1))
          part.push(trim(in.substr(0, c)));
        part.push(trim(in));
        i64 sc = 1;
        if (part.n > 3 || (part.n == 3 && (!number(part[2], sc) || (sc != 1 && sc != 2 && sc != 4 && sc != 8))))
          bad("invalid memory operand", t);
        r.scale = (u32)sc;
        if (isX64 ? r.imm != (i32)r.imm : r.imm < INT32_MIN || r.imm > (i64)UINT32_MAX)
          bad("displacement out of range", t);
        for (u32 j = 0; j < part.n && j < 2; j++) {
          XOp g;
          if (part[j].empty() && j == 0 && part.n > 1)
            continue;
          if (!xRegOp(part[j], g) || g.k != XOp::Reg || g.hi8 || g.width < 4 || (r.aw && r.aw != g.width))
            bad("invalid address register", t);
          r.aw = g.width;
          (j ? r.index : r.base) = (i32)g.reg;
        }
        r.k = XOp::Mem;
        return r;
      }
      if (xRegOp(t, r))
        return r;
      if (number(t, r.imm) && (isX64 ? r.imm == (i32)r.imm : r.imm >= INT32_MIN && r.imm <= (i64)UINT32_MAX))
        return r.k = XOp::Mem, r;
      bad("unsupported operand", t);
      return r;
    };
    // [67] [66] [legacy prefix] [REX] opcode (plus m's register number when plus)
    // and the ModRM byte of m with the reg field from ro or ext, then the immediate
    auto xEnc = [&](u32 w, u8 legacy, u32 opc, const XOp* ro, u32 ext, const XOp& m, bool plus, i64 imm, u32 nimm) {
      u32 rr = ro ? ro->reg : ext, b = m.k == XOp::Reg ? m.reg : m.base < 0 ? 0
                                                                            : (u32)m.base,
          x = m.index < 0 ? 0 : (u32)m.index;
      u8 rex = (u8)((w == 8 ? 8 : 0) | (rr >> 3 & 1) << 2 | (x >> 3 & 1) << 1 | (b >> 3 & 1));
      bool force = (ro && ro->rex8) || (m.k == XOp::Reg && m.rex8), hi = (ro && ro->hi8) || (m.k == XOp::Reg && m.hi8);
      if ((rex || force) && hi)
        bad("a high byte register in an instruction with REX", tmpl);
      if (m.k == XOp::Mem && isX64 && m.aw == 4)
        emitB(0x67);
      if (w == 2)
        emitB(0x66);
      if (lock)
        emitB(0xF0);
      if (legacy)
        emitB(legacy);
      if (rex || force)
        emitB(0x40 | rex);
      for (u32 s = opc > 0xFFFF ? 16 : opc > 0xFF ? 8
                                                  : 0;
           ; s -= 8) {
        emitB((u8)((opc >> s) + (plus && !s ? b & 7 : 0)));
        if (!s)
          break;
      }
      if (m.k == XOp::Reg && !plus)
        emitB((u8)(0xC0 | (rr & 7) << 3 | (b & 7)));
      else if (m.k == XOp::Mem) {
        i64 d = isX64 ? m.imm : (i64)(i32)m.imm;
        u32 ss = m.scale == 1 ? 0 : m.scale == 2 ? 1
                                : m.scale == 4   ? 2
                                                 : 3;
        if (m.index >= 0 && x == 4)
          bad("an invalid index register", tmpl);
        if (m.base < 0 && m.index < 0 && !isX64) {
          emitB((u8)((rr & 7) << 3 | 5));
          emitN((u64)d, 4);
        } else if (m.base < 0) {
          emitB((u8)((rr & 7) << 3 | 4));
          emitB((u8)(ss << 6 | (m.index < 0 ? 4 : x & 7) << 3 | 5));
          emitN((u64)d, 4);
        } else {
          u32 mod = d == 0 && (b & 7) != 5 ? 0 : d >= -128 && d <= 127 ? 1
                                                                       : 2;
          bool sib = m.index >= 0 || (b & 7) == 4;
          emitB((u8)(mod << 6 | (rr & 7) << 3 | (sib ? 4 : b & 7)));
          if (sib)
            emitB((u8)(ss << 6 | (m.index < 0 ? 4 : x & 7) << 3 | (b & 7)));
          emitN((u64)d, mod == 1 ? 1 : mod == 2 ? 4
                                                : 0);
        }
      }
      emitN((u64)imm, nimm);
    };
    // an immediate of an operation of w bytes (8: sign-extended from 32 bits)
    auto fits = [](i64 v, u32 w) { return w == 8 ? v == (i32)v : w == 4 ? v >= INT32_MIN && v <= (i64)UINT32_MAX
                                                                        : v >= -(1ll << (w * 8 - 1)) && v < (1ll << w * 8); };
    auto sext = [](i64 v, u32 w) { return w == 8 ? v : (i64)((u64)v << (64 - 8 * w)) >> (64 - 8 * w); };

    // an AArch64 register x0..x30, xzr (w forms with w32) or a register operand
    auto aReg = [&](std::string_view s, bool& w32) -> u32 {
      char mod = 0;
      w32 = false;
      if (!basic && s.size() > 1 && s[0] == '%') {
        const ParsedOp& p = opRef(s.substr(1), mod);
        if (p.isImm || p.isMem || p.isXmm || (p.phys >= 31 && p.phys != T.regByName("xzr")))
          bad("not a general register operand", s);
        w32 = mod == 'w' || (mod != 'x' && p.e->ty->size() <= 4);
        return p.phys & 31;
      }
      i64 v;
      if (s == "xzr" || s == "wzr")
        return w32 = s[0] == 'w', 31;
      if (s.size() > 1 && (s[0] == 'x' || s[0] == 'w') && (s.size() == 2 || s[1] != '0') && number(s.substr(1), v) && v >= 0 && v < 31)
        return w32 = s[0] == 'w', (u32)v;
      bad("invalid register", s);
      return 0;
    };
    // an RV64 register x0..x31, its ABI name, or a register operand
    auto rReg = [&](std::string_view s) -> u32 {
      char mod;
      i64 v;
      if (!basic && s.size() > 1 && s[0] == '%') {
        const ParsedOp& p = opRef(s.substr(1), mod);
        if (p.isImm || p.isMem || p.phys >= 32)
          bad("not a general register operand", s);
        return p.phys;
      }
      if (s.size() > 1 && s[0] == 'x' && (s.size() == 2 || s[1] != '0') && number(s.substr(1), v) && v >= 0 && v < 32)
        return (u32)v;
      u32 r = s == "fp" ? 8 : T.regByName(s);
      if (r >= 32)
        bad("invalid register", s);
      return r;
    };

    u32 nInsts = 0;
    size_t pos = 0;
    while (pos < tmpl.size()) {
      size_t end = pos;
      while (end < tmpl.size() && tmpl[end] != '\n' && tmpl[end] != ';')
        end++;
      std::string_view line = tmpl.substr(pos, end - pos);
      pos = end < tmpl.size() ? end + 1 : end;
      // Strip line comments (//, and # on non-ARM64 where # is not an immediate prefix)
      if (auto c = line.find("//"); c != std::string_view::npos)
        line = line.substr(0, c);
      if (!isArm64)
        if (auto c = line.find('#'); c != std::string_view::npos)
          line = line.substr(0, c);
      line = trim(line);
      lock = isX86 && line.substr(0, 4) == "lock" && (line.size() == 4 || line[4] == ' ' || line[4] == '\t');
      if (lock)
        line = trim(line.substr(4));
      if (lock && line.empty())
        emitB(0xF0);
      if (line.empty())
        continue;
      nInsts++;

      size_t sp = 0;
      while (sp < line.size() && line[sp] != ' ' && line[sp] != '\t')
        sp++;
      std::string_view mn = line.substr(0, sp);
      std::string_view rest = trim(line.substr(sp));
      Vec<std::string_view> argStrs;
      for (size_t i = 0, depth = 0, from = 0; i <= rest.size() && rest.size(); i++)
        if (i == rest.size() || (rest[i] == ',' && !depth)) {
          argStrs.push(trim(rest.substr(from, i - from)));
          from = i + 1;
        } else if (rest[i] == '(')
          depth++;
        else if (rest[i] == ')' && depth)
          depth--;
      u32 na = argStrs.n;

      if (isX86) {
        // instructions without operands: the opcode bytes and the modes that have them
        static const struct {
          const char* mn;
          u32 opc;
          u8 n, mode;  // mode: 0 both, 1 only 64-bit, 2 only 32-bit
        } plain[] = {{"nop", 0x90, 1, 0}, {"pause", 0xF390, 2, 0}, {"mfence", 0x0FAEF0, 3, 0}, {"lfence", 0x0FAEE8, 3, 0}, {"sfence", 0x0FAEF8, 3, 0}, {"cpuid", 0x0FA2, 2, 0}, {"rdtsc", 0x0F31, 2, 0}, {"rdtscp", 0x0F01F9, 3, 0}, {"syscall", 0x0F05, 2, 0}, {"ud2", 0x0F0B, 2, 0}, {"ret", 0xC3, 1, 0}, {"retq", 0xC3, 1, 1}, {"retl", 0xC3, 1, 2}, {"hlt", 0xF4, 1, 0}, {"cli", 0xFA, 1, 0}, {"sti", 0xFB, 1, 0}, {"cld", 0xFC, 1, 0}, {"std", 0xFD, 1, 0}, {"clc", 0xF8, 1, 0}, {"stc", 0xF9, 1, 0}, {"cmc", 0xF5, 1, 0}, {"int3", 0xCC, 1, 0}, {"leave", 0xC9, 1, 0}, {"cltd", 0x99, 1, 0}, {"cwtl", 0x98, 1, 0}, {"cltq", 0x4898, 2, 1}, {"cqto", 0x4899, 2, 1}};
        bool done = false;
        for (const auto& p : plain)
          if (mn == p.mn && !na && !lock && p.mode != (isX64 ? 2 : 1)) {
            for (u32 s = p.n * 8; s; s -= 8)
              emitB((u8)(p.opc >> (s - 8)));
            done = true;
          }
        if (done)
          continue;
        // the operations with operands; ALU 0-7 and shifts 8-15 by their ModRM extension
        enum { ADD,
               OR,
               ADC,
               SBB,
               AND,
               SUB,
               XOR,
               CMP,
               ROL,
               ROR,
               RCL,
               RCR,
               SHL,
               SHR,
               SAL,
               SAR,
               TEST,
               NOT,
               NEG,
               MUL,
               IMUL,
               DIV,
               IDIV,
               INC,
               DEC,
               MOV,
               XCHG,
               LEA,
               BSF,
               BSR,
               POPCNT,
               LZCNT,
               TZCNT,
               BSWAP,
               PUSH,
               POP,
               XADD,
               CMPXCHG,
               NOPS };
        static const char* const names[] = {"add", "or", "adc", "sbb", "and", "sub", "xor", "cmp", "rol", "ror", "rcl", "rcr", "shl", "shr", "sal", "sar", "test", "not", "neg", "mul", "imul", "div", "idiv", "inc", "dec", "mov", "xchg", "lea", "bsf", "bsr", "popcnt", "lzcnt", "tzcnt", "bswap", "push", "pop", "xadd", "cmpxchg"};
        static_assert(countof(names) == NOPS, "names of x86 operations");
        auto find = [&](std::string_view s) -> u32 {
          for (u32 i = 0; i < NOPS; i++)
            if (s == names[i])
              return i;
          return NOPS;
        };
        u32 op = find(mn), w = 0;
        if (op == NOPS && mn.size() > 1) {
          char c = mn.back();
          w = c == 'b' ? 1 : c == 'w'        ? 2
                         : c == 'l'          ? 4
                         : c == 'q' && isX64 ? 8
                                             : 0;
          op = w ? find(mn.substr(0, mn.size() - 1)) : (u32)NOPS;
        }
        if (op == NOPS || na > 3)
          bad("unsupported instruction", line);
        Vec<XOp> a;
        for (std::string_view s : argStrs)
          a.push(xOp(s));
        bool shift = op >= ROL && op <= SAR;
        // the operation's size from its suffix and register operands (not a shift count)
        for (u32 j = shift && na == 2 ? 1 : op == LEA ? 1
                                                      : 0;
             j < na; j++)
          if (a[j].k == XOp::Reg && !(op == IMUL && na == 3 && j == 0)) {
            if (w && w != a[j].width)
              bad("operand size mismatch", line);
            w = a[j].width;
          }
        if (!w)
          w = (op == PUSH || op == POP) && isX64 ? 8 : 4;
        bool memDst = na && a[na - 1].k == XOp::Mem, lockable = (op < CMP || (op >= NOT && op <= NEG) || op == INC || op == DEC || op == XCHG || op == XADD || op == CMPXCHG);
        if (lock && (!lockable || !(memDst || (op == XCHG && na == 2 && a[0].k == XOp::Mem))))
          bad("lock on an instruction that cannot be locked", line);
        bool b8 = w == 1;
        if ((b8 && ((op >= LEA && op <= POP) || (op == IMUL && na > 1))) || (op == BSWAP && w == 2) || ((op == PUSH || op == POP) && w == (isX64 ? 4u : 8u)))
          bad("invalid operand size", line);
        u32 pw = (op == PUSH || op == POP) && w == 8 ? 4 : w;  // push and pop are 64-bit without REX.W
        auto isAcc = [](const XOp& o) { return o.k == XOp::Reg && o.reg == 0 && !o.hi8; };
        auto immOk = [&](const XOp& o, u32 bytes) {
          if (!fits(o.imm, bytes))
            bad("immediate out of range", line);
          return sext(o.imm, bytes);
        };
        u32 nimm = b8 ? 1 : w == 2 ? 2
                                   : 4;
        XOp none;
        const XOp *s0 = na ? &a[0] : &none, *s1 = na > 1 ? &a[1] : &none;
        bool rmDst = s1->k == XOp::Reg || s1->k == XOp::Mem;
        if (op <= CMP && na == 2 && s0->k == XOp::Imm && rmDst) {
          i64 v = immOk(*s0, w);
          if (!b8 && v >= -128 && v <= 127)
            xEnc(w, 0, 0x83, nullptr, op, *s1, false, v, 1);
          else if (isAcc(*s1))
            xEnc(w, 0, op * 8 + (b8 ? 4 : 5), nullptr, 0, none, false, v, nimm);
          else
            xEnc(w, 0, b8 ? 0x80 : 0x81, nullptr, op, *s1, false, v, nimm);
        } else if ((op <= CMP || op == MOV || op == TEST || op == XCHG) && na == 2 && s0->k == XOp::Reg && rmDst && !(op == XCHG && s1->k == XOp::Reg && !b8 && (isAcc(*s0) || isAcc(*s1)))) {
          u32 opc = op == MOV ? 0x88 : op == TEST ? 0x84
                                   : op == XCHG   ? 0x86
                                                  : op * 8;
          if (op == MOV && !isX64 && isAcc(*s0) && s1->k == XOp::Mem && s1->base < 0 && s1->index < 0)
            xEnc(w, 0, b8 ? 0xA2 : 0xA3, nullptr, 0, none, false, s1->imm, 4);
          else
            xEnc(w, 0, opc + !b8, s0, 0, *s1, false, 0, 0);
        } else if ((op <= CMP || op == MOV || op == TEST || op == XCHG) && na == 2 && s0->k == XOp::Mem && s1->k == XOp::Reg) {
          u32 opc = op == MOV ? 0x8A : op == TEST ? 0x84
                                   : op == XCHG   ? 0x86
                                                  : op * 8 + 2;
          if (op == MOV && !isX64 && isAcc(*s1) && s0->base < 0 && s0->index < 0)
            xEnc(w, 0, b8 ? 0xA0 : 0xA1, nullptr, 0, none, false, s0->imm, 4);
          else
            xEnc(w, 0, opc + !b8, s1, 0, *s0, false, 0, 0);
        } else if (op == XCHG && na == 2 && s0->k == XOp::Reg && s1->k == XOp::Reg) {
          const XOp& o = isAcc(*s0) ? *s1 : *s0;  // the short form with the accumulator
          if (isAcc(o) && w == 4 && isX64)
            xEnc(w, 0, 0x87, &o, 0, o, false, 0, 0);
          else
            xEnc(isAcc(o) && w == 8 ? 4 : w, 0, 0x90, nullptr, 0, o, true, 0, 0);
        } else if (op == MOV && na == 2 && s0->k == XOp::Imm && s1->k == XOp::Reg) {
          if (w == 8 && fits(s0->imm, 8))
            xEnc(w, 0, 0xC7, nullptr, 0, *s1, false, s0->imm, 4);
          else
            xEnc(w, 0, b8 ? 0xB0 : 0xB8, nullptr, 0, *s1, true, w == 8 ? s0->imm : immOk(*s0, w), w == 8 ? 8 : nimm);
        } else if (op == MOV && na == 2 && s0->k == XOp::Imm && s1->k == XOp::Mem) {
          xEnc(w, 0, b8 ? 0xC6 : 0xC7, nullptr, 0, *s1, false, immOk(*s0, w), nimm);
        } else if (op == TEST && na == 2 && s0->k == XOp::Imm && rmDst) {
          i64 v = immOk(*s0, w);
          if (isAcc(*s1))
            xEnc(w, 0, b8 ? 0xA8 : 0xA9, nullptr, 0, none, false, v, nimm);
          else
            xEnc(w, 0, b8 ? 0xF6 : 0xF7, nullptr, 0, *s1, false, v, nimm);
        } else if (shift && (na == 1 || na == 2) && (na == 1 ? s0 : s1)->k >= XOp::Reg && (na == 1 ? s0 : s1)->k <= XOp::Mem) {
          const XOp& d = na == 1 ? *s0 : *s1;
          u32 ext = op == SAL ? 4 : op - ROL;
          if (na == 1 || (s0->k == XOp::Imm && immOk(*s0, 1) == 1))
            xEnc(w, 0, b8 ? 0xD0 : 0xD1, nullptr, ext, d, false, 0, 0);
          else if (s0->k == XOp::Imm)
            xEnc(w, 0, b8 ? 0xC0 : 0xC1, nullptr, ext, d, false, s0->imm, 1);
          else if (s0->k == XOp::Reg && s0->reg == 1 && s0->width == 1 && !s0->hi8)
            xEnc(w, 0, b8 ? 0xD2 : 0xD3, nullptr, ext, d, false, 0, 0);
          else
            bad("invalid shift count", line);
        } else if (op >= NOT && op <= IDIV && na == 1 && (s0->k == XOp::Reg || s0->k == XOp::Mem)) {
          xEnc(w, 0, b8 ? 0xF6 : 0xF7, nullptr, op - TEST + 1, *s0, false, 0, 0);
        } else if (op == IMUL && na >= 2 && a[na - 1].k == XOp::Reg && (a[na - 2].k == XOp::Reg || a[na - 2].k == XOp::Mem) && (na == 2 || a[0].k == XOp::Imm)) {
          i64 v = na == 3 ? immOk(a[0], w) : 0;
          if (na == 2)
            xEnc(w, 0, 0x0FAF, &a[1], 0, a[0], false, 0, 0);
          else if (v >= -128 && v <= 127)
            xEnc(w, 0, 0x6B, &a[2], 0, a[1], false, v, 1);
          else
            xEnc(w, 0, 0x69, &a[2], 0, a[1], false, v, nimm);
        } else if ((op == INC || op == DEC) && na == 1 && (s0->k == XOp::Reg || s0->k == XOp::Mem)) {
          if (!isX64 && !b8 && s0->k == XOp::Reg)
            xEnc(w, 0, op == INC ? 0x40 : 0x48, nullptr, 0, *s0, true, 0, 0);
          else
            xEnc(w, 0, b8 ? 0xFE : 0xFF, nullptr, op - INC, *s0, false, 0, 0);
        } else if (op == LEA && na == 2 && s0->k == XOp::Mem && s1->k == XOp::Reg) {
          xEnc(w, 0, 0x8D, s1, 0, *s0, false, 0, 0);
        } else if (op >= BSF && op <= TZCNT && na == 2 && (s0->k == XOp::Reg || s0->k == XOp::Mem) && s1->k == XOp::Reg) {
          static const u32 opc[] = {0x0FBC, 0x0FBD, 0x0FB8, 0x0FBD, 0x0FBC};
          xEnc(w, op >= POPCNT ? 0xF3 : 0, opc[op - BSF], s1, 0, *s0, false, 0, 0);
        } else if (op == BSWAP && na == 1 && s0->k == XOp::Reg) {
          xEnc(w, 0, 0x0FC8, nullptr, 0, *s0, true, 0, 0);
        } else if ((op == PUSH || op == POP) && na == 1 && s0->k == XOp::Reg) {
          xEnc(pw, 0, op == PUSH ? 0x50 : 0x58, nullptr, 0, *s0, true, 0, 0);
        } else if ((op == PUSH || op == POP) && na == 1 && s0->k == XOp::Mem) {
          xEnc(pw, 0, op == PUSH ? 0xFF : 0x8F, nullptr, op == PUSH ? 6 : 0, *s0, false, 0, 0);
        } else if (op == PUSH && na == 1 && s0->k == XOp::Imm) {
          i64 v = immOk(*s0, w);
          if (v >= -128 && v <= 127)
            xEnc(pw, 0, 0x6A, nullptr, 0, none, false, v, 1);
          else
            xEnc(pw, 0, 0x68, nullptr, 0, none, false, v, w == 2 ? 2 : 4);
        } else if ((op == XADD || op == CMPXCHG) && na == 2 && s0->k == XOp::Reg && rmDst) {
          xEnc(w, 0, (op == XADD ? 0x0FC0 : 0x0FB0) + !b8, s0, 0, *s1, false, 0, 0);
        } else
          bad("unsupported operands", line);
        continue;
      }
      if (isArm64) {
        static const struct {
          const char* mn;
          u32 enc;
        } plain[] = {{"nop", 0xD503201F}, {"yield", 0xD503203F}, {"wfe", 0xD503205F}, {"wfi", 0xD503207F}, {"sev", 0xD503209F}, {"sevl", 0xD50320BF}};
        bool done = false;
        for (const auto& p : plain)
          if (mn == p.mn && !na)
            emit32(p.enc), done = true;
        if (done)
          continue;
        // a barrier's option: a name or #0..#15 (isb and clrex: only sy or a number)
        auto option = [&](std::string_view s, bool names) -> u32 {
          static const char* const opt[] = {"", "oshld", "oshst", "osh", "", "nshld", "nshst", "nsh", "", "ishld", "ishst", "ish", "", "ld", "st", "sy"};
          i64 v;
          for (u32 i = 0; i < countof(opt); i++)
            if (s == opt[i] && *opt[i] && (names || i == 15))
              return i;
          if (s.size() > 1 && s[0] == '#' && number(s.substr(1), v) && v >= 0 && v < 16)
            return (u32)v;
          bad("invalid barrier option", s);
          return 0;
        };
        if ((mn == "dmb" || mn == "dsb") && na == 1) {
          emit32((mn == "dmb" ? 0xD50330BFu : 0xD503309Fu) | option(argStrs[0], true) << 8);
          continue;
        }
        if ((mn == "isb" || mn == "clrex") && na <= 1) {
          emit32((mn == "isb" ? 0xD50330DFu : 0xD503305Fu) | (na ? option(argStrs[0], false) : 15) << 8);
          continue;
        }
        if ((mn == "mrs" || mn == "msr") && na == 2) {
          // system registers: op0, op1, CRn, CRm, op2
          static const struct {
            const char* name;
            u8 op0, op1, crn, crm, op2;
          } sys[] = {{"nzcv", 3, 3, 4, 2, 0}, {"daif", 3, 3, 4, 2, 1}, {"fpcr", 3, 3, 4, 4, 0}, {"fpsr", 3, 3, 4, 4, 1}, {"tpidr_el0", 3, 3, 13, 0, 2}, {"tpidrro_el0", 3, 3, 13, 0, 3}, {"cntfrq_el0", 3, 3, 14, 0, 0}, {"cntpct_el0", 3, 3, 14, 0, 1}, {"cntvct_el0", 3, 3, 14, 0, 2}, {"ctr_el0", 3, 3, 0, 0, 1}, {"dczid_el0", 3, 3, 0, 0, 7}, {"midr_el1", 3, 0, 0, 0, 0}, {"mpidr_el1", 3, 0, 0, 0, 5}};
          bool rd = mn == "mrs", w32;
          std::string_view name = argStrs[rd ? 1 : 0];
          u32 rt = aReg(argStrs[rd ? 0 : 1], w32), f = ~0u;
          for (const auto& s : sys)
            if (name == s.name)
              f = (u32)s.op0 << 19 | (u32)s.op1 << 16 | (u32)s.crn << 12 | (u32)s.crm << 8 | (u32)s.op2 << 5;
          if (f == ~0u || w32)
            bad("unsupported system register or register", line);
          emit32((rd ? 0xD5200000u : 0xD5000000u) | f | rt);
          continue;
        }
        bad("unsupported instruction", line);
      }
      if (isRv64) {
        static const struct {
          const char* mn;
          u32 enc;
        } plain[] = {{"nop", 0x00000013}, {"fence.i", 0x0000100F}, {"fence.tso", 0x8330000F}, {"ecall", 0x00000073}, {"ebreak", 0x00100073}};
        bool done = false;
        for (const auto& p : plain)
          if (mn == p.mn && !na)
            emit32(p.enc), done = true;
        if (done)
          continue;
        // fence's sets: letters of i, o, r, w in that order
        auto set = [&](std::string_view s) -> u32 {
          u32 v = 0, at = 0;
          for (char ch : s) {
            size_t i = std::string_view("iorw").find(ch, at);
            if (i == std::string_view::npos)
              bad("invalid fence set", s);
            v |= 8u >> i, at = (u32)i + 1;
          }
          if (!v)
            bad("invalid fence set", s);
          return v;
        };
        if (mn == "fence" && (na == 0 || na == 2)) {
          emit32((na ? set(argStrs[0]) << 24 | set(argStrs[1]) << 20 : 0x0FF00000u) | 0x0F);
          continue;
        }
        auto csr = [&](std::string_view s) -> u32 {
          static const struct {
            const char* name;
            u32 n;
          } names[] = {{"fflags", 1}, {"frm", 2}, {"fcsr", 3}, {"cycle", 0xC00}, {"time", 0xC01}, {"instret", 0xC02}};
          i64 v;
          for (const auto& c : names)
            if (s == c.name)
              return c.n;
          if (!number(s, v) || v < 0 || v > 0xFFF)
            bad("unsupported CSR", s);
          return (u32)v;
        };
        std::string_view rdc = mn == "rdcycle" ? "cycle" : mn == "rdtime"  ? "time"
                                                       : mn == "rdinstret" ? "instret"
                                                                           : "";
        if (rdc.size() && na == 1) {
          emit32(csr(rdc) << 20 | 2u << 12 | rReg(argStrs[0]) << 7 | 0x73);
          continue;
        }
        if (mn == "csrr" && na == 2) {
          emit32(csr(argStrs[1]) << 20 | 2u << 12 | rReg(argStrs[0]) << 7 | 0x73);
          continue;
        }
        if ((mn == "csrw" || mn == "csrs" || mn == "csrc") && na == 2) {
          emit32(csr(argStrs[0]) << 20 | rReg(argStrs[1]) << 15 | (mn == "csrw" ? 1u : mn == "csrs" ? 2u
                                                                                                    : 3u)
                                                                      << 12 |
                 0x73);
          continue;
        }
      }
      bad("unsupported instruction", line);
    }

    a->vol = vol || !nInsts || outs.n == 0;
    a->code = A.slice(code);
    a->outs = A.slice(outs);
    a->ins = A.slice(ins);
    a->clobs = A.slice(clobs);
    Stmt* s = mkS(SK::Asm, l);
    s->asm_ = a;
    out.push(s);
  }
  // control does not go on after s
  static bool ends(Stmt* s) {
    switch (s->k) {
    case SK::Break:
    case SK::Continue:
    case SK::Return:
    case SK::Goto: return true;
    case SK::Block: return s->body.n && ends(s->body[s->body.n - 1]);
    case SK::If: return s->else_ && ends(s->then_) && ends(s->else_);
    default: return false;
    }
  }
  void switchStmt(Vec<Stmt*>& out) {
    Loc l = loc();
    at++;
    expect(T_LPAREN);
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
      out.push(s);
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
    out.push(s);
    out.push(body);
    out.push(end);
  }
  // the cases are at the top of the body, without declarations there, and
  // none falls through to the next
  static bool plainCases(const Sw& sw, Stmt* body) {
    if (body->k != SK::Block || !body->body.n)
      return false;
    Slice<Stmt*> b = body->body;
    u32 n = 0;
    for (u32 i = 0; i < b.n; i++) {
      if (b[i]->k == SK::Let || (!i && b[i]->k != SK::Label))
        return false;
      if (b[i]->k != SK::Label)
        continue;
      if (n >= sw.items.n || sw.items[n++].label != b[i])
        return false;
      if (i && b[i - 1]->k != SK::Label && !ends(b[i - 1]))
        return false;
    }
    return n == sw.items.n;
  }

  // --- files ---
  void file(const char* path, std::string_view defs, const Vec<const char*>& dirs,
            const Vec<const char*>& includes, bool c23) {
    toks.clear();
    at = 0;
    cPreprocess(path, defs, dirs, includes, toks, c23);
    u32 mark = enter();
    while (at < toks.n)
      if (!accept(T_SEMI))
        declaration(nullptr);
    leave(mark);
    for (Extern* x : statObjs)
      finish(x);
    statObjs.clear();
  }
  void finish(Extern* x) {
    if (!x->var || (x->defined && !x->init))
      return;
    if (!x->tentative) {
      if (!x->used)
        return;
      x->var->undef = true;
    } else if (x->var->ty->kind == Type::Array && !x->var->ty->len) {
      x->var->ty = types.array(x->var->ty->elem, 1);
    } else {
      needComplete(x->var->ty, x->var->loc);
    }
    addGlobal(x->var, x->init);
  }
  void finishAll() {
    for (Extern* x : externs) {
      if (!x)
        continue;
      finish(x);
      // a static executable has no other place for them
      if (!object && !allowUndef && x->used && !x->defined && !x->tentative)
        errorAt(x->useLoc, "'%s' is not defined in the files given", S(x->name));
    }
    if (!object) {
      bool any = false;
      for (Func* f : m.funcs)
        any |= std::string_view(S(f->name)) == "main" && f->body;
      if (!any)
        errorAt(noLoc, "no 'main' function");
    }
    exitOnErrors();
  }
};

}  // namespace

void cCompile(const Vec<const char*>& paths, const Target& T, const Vec<const char*>& dirs,
              const Vec<const char*>& defines, const Vec<const char*>& includes, bool object, Module& m,
              bool allowUndef, u32 cStd, const Vec<u8>* isCxx, u32 cxxStd) {
  CParser p(T, m, object, allowUndef);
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
    p.file(paths[i], d.sv(), dirs, includes, !isCpp && cStd >= 2023);
  }
  p.finishAll();
}
