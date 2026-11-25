// rivr - name resolution and type checking of the core language
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "ast.h"

Types types;

u64 Type::size() const {
  switch (kind) {
  case Void: return 0;
  case Bool: return 1;
  case Int: return bits / 8;
  case Ptr: return 8;
  case Array: return elem->size() * len;
  }
  return 0;
}

u32 Type::align() const {
  switch (kind) {
  case Array: return elem->align();
  case Void: return 1;
  default: return (u32)size();
  }
}

void Types::init() {
  auto mkInt = [&](u8 bits, bool sign) { Type* t = A.make<Type>(); t->kind = Type::Int; t->bits = bits; t->sign = sign; return t; };
  tvoid = A.make<Type>();
  tbool = A.make<Type>(); tbool->kind = Type::Bool;
  ti8 = mkInt(8, true); ti16 = mkInt(16, true); ti32 = mkInt(32, true); ti64 = mkInt(64, true);
  tu8 = mkInt(8, false); tu16 = mkInt(16, false); tu32 = mkInt(32, false); tu64 = mkInt(64, false);
}

Type* Types::ptr(Type* e) {
  if (!e->ptrTo) { Type* t = A.make<Type>(); t->kind = Type::Ptr; t->elem = e; e->ptrTo = t; }
  return e->ptrTo;
}

Type* Types::array(Type* e, u64 n) {
  for (Type* a : e->arrays) if (a->len == n) return a;
  Type* t = A.make<Type>();
  t->kind = Type::Array; t->elem = e; t->len = n;
  e->arrays.push(t);
  return t;
}

static void typeStr(Type* t, char* b, size_t n) {
  switch (t->kind) {
  case Type::Void: snprintf(b, n, "void"); break;
  case Type::Bool: snprintf(b, n, "bool"); break;
  case Type::Int: snprintf(b, n, "%c%u", t->sign ? 'i' : 'u', t->bits); break;
  case Type::Ptr: if (n > 1) { b[0] = '*'; typeStr(t->elem, b + 1, n - 1); } break;
  case Type::Array: {
    char e[96];
    typeStr(t->elem, e, sizeof e);
    snprintf(b, n, "[%s; %llu]", e, (unsigned long long)t->len);
    break;
  }
  }
}

const char* typeName(Type* t) {
  static char bufs[4][128];
  static int k = 0;
  char* b = bufs[k++ & 3];
  typeStr(t, b, 128);
  return b;
}

struct Sema {
  Module& m;
  Vec<Func*> fnBySym;
  Func* fn = nullptr;
  struct ScopeEnt { Sym name; Var* var; };
  Vec<ScopeEnt> scope;
  int loops = 0;
  Sym symSyscall;

  Sema(Module& mod) : m(mod) { symSyscall = strtab.intern("syscall"); }

  Func* findFn(Sym s) { return s < fnBySym.n ? fnBySym[s] : nullptr; }
  Var* lookup(Sym s) {
    for (u32 i = scope.n; i-- > 0;)
      if (scope[i].name == s) return scope[i].var;
    return nullptr;
  }

  Type* resolve(TypeExpr* te) {
    switch (te->k) {
    case TypeExpr::Name: {
      static const struct { const char* n; Type* Types::*t; } names[] = {
        {"bool", &Types::tbool}, {"i8", &Types::ti8}, {"i16", &Types::ti16}, {"i32", &Types::ti32},
        {"i64", &Types::ti64}, {"u8", &Types::tu8}, {"u16", &Types::tu16}, {"u32", &Types::tu32},
        {"u64", &Types::tu64},
      };
      for (auto& n : names)
        if (!strcmp(S(te->name), n.n)) return types.*(n.t);
      errorAt(te->loc, "unknown type '%s'", S(te->name));
    }
    case TypeExpr::Ptr: return types.ptr(resolve(te->elem));
    case TypeExpr::Array: {
      Type* e = resolve(te->elem);
      if (!te->len) errorAt(te->loc, "array length must be positive");
      if (e->size() * te->len > (1ull << 30)) errorAt(te->loc, "array too large");
      return types.array(e, te->len);
    }
    }
    return nullptr;
  }

  void mismatch(Loc l, Type* got, Type* want) {
    errorAt(l, "mismatched types: expected '%s', found '%s'", typeName(want), typeName(got));
  }

  Type* litType(Expr* e, Type* ex) {
    Type* t = ex && ex->isInt() ? ex : types.ti64;
    u64 v = e->ival;
    if (t->sign) {
      u64 lim = 1ull << (t->bits - 1);
      if (e->neg ? v > lim : v >= lim) errorAt(e->loc, "literal out of range for '%s'", typeName(t));
    } else {
      if (e->neg && v) errorAt(e->loc, "negative literal for unsigned type '%s'", typeName(t));
      if (t->bits < 64 && (v >> t->bits)) errorAt(e->loc, "literal out of range for '%s'", typeName(t));
    }
    return t;
  }

  // untyped literal expression, adopts the type of its context
  static bool isLit(Expr* e) {
    switch (e->k) {
    case EK::Int: return true;
    case EK::Unary: return e->op != T_BANG && isLit(e->a);
    case EK::Binary:
      switch (e->op) {
      case T_PLUS: case T_MINUS: case T_STAR: case T_SLASH: case T_PERCENT:
      case T_AMP: case T_PIPE: case T_CARET: case T_SHL: case T_SHR:
        return isLit(e->a) && isLit(e->b);
      default: return false;
      }
    default: return false;
    }
  }

  Type* value(Expr* e, Type* ex) {
    Type* t = expr(e, ex);
    if (t->kind == Type::Array) errorAt(e->loc, "array cannot be used as a value");
    if (t->kind == Type::Void) errorAt(e->loc, "void value used");
    return t;
  }

  bool isPlace(Expr* e) { return e->k == EK::Name || e->k == EK::Index || e->k == EK::Deref; }

  Type* binary(Expr* e, Type* ex) {
    Tok op = e->op;
    if (op == T_ANDAND || op == T_OROR) {
      if (value(e->a, types.tbool) != types.tbool) mismatch(e->a->loc, e->a->ty, types.tbool);
      if (value(e->b, types.tbool) != types.tbool) mismatch(e->b->loc, e->b->ty, types.tbool);
      return types.tbool;
    }
    if (op == T_SHL || op == T_SHR) {
      Type* ta = value(e->a, ex);
      Type* tb = value(e->b, nullptr);
      if (!ta->isInt()) errorAt(e->a->loc, "shift of non-integer '%s'", typeName(ta));
      if (!tb->isInt()) errorAt(e->b->loc, "shift amount must be an integer");
      return ta;
    }
    bool cmp = op == T_EQ || op == T_NE || op == T_LT || op == T_LE || op == T_GT || op == T_GE;
    Type* hint = cmp ? nullptr : ex;
    Type *ta, *tb;
    if (isLit(e->a) && !isLit(e->b)) { tb = value(e->b, hint); ta = value(e->a, tb); }
    else { ta = value(e->a, hint); tb = value(e->b, ta); }
    if (ta != tb) errorAt(e->loc, "mismatched operand types '%s' and '%s'", typeName(ta), typeName(tb));
    if (cmp) {
      bool ok = ta->isInt() || ta->kind == Type::Ptr || (ta->kind == Type::Bool && (op == T_EQ || op == T_NE));
      if (!ok) errorAt(e->loc, "cannot compare values of type '%s'", typeName(ta));
      return types.tbool;
    }
    if (!ta->isInt()) errorAt(e->loc, "arithmetic on non-integer type '%s'", typeName(ta));
    return ta;
  }

  Type* call(Expr* e) {
    if (e->sym == symSyscall && !findFn(e->sym)) {
      if (e->args.n < 1 || e->args.n > 7) errorAt(e->loc, "syscall takes 1 to 7 arguments");
      for (Expr* a : e->args) {
        Type* t = value(a, types.ti64);
        if (!t->isInt() && t->kind != Type::Ptr && t->kind != Type::Bool)
          errorAt(a->loc, "invalid syscall argument type '%s'", typeName(t));
      }
      e->builtin = 1;
      return types.ti64;
    }
    Func* f = findFn(e->sym);
    if (!f) errorAt(e->loc, "undefined function '%s'", S(e->sym));
    if (e->args.n != f->params.n)
      errorAt(e->loc, "'%s' takes %u arguments, %u given", S(f->name), f->params.n, e->args.n);
    for (u32 i = 0; i < e->args.n; i++) {
      Type* pt = f->params[i].var->ty;
      Type* t = value(e->args[i], pt);
      if (t != pt) mismatch(e->args[i]->loc, t, pt);
    }
    e->fn = f;
    return f->ret;
  }

  static bool castable(Type* from, Type* to) {
    bool fi = from->isInt() || from->kind == Type::Bool;
    if (to->isInt() && fi) return true;
    if (to->kind == Type::Ptr && from->kind == Type::Ptr) return true;
    if (to->kind == Type::Ptr && from->isInt() && from->bits == 64) return true;
    if (from->kind == Type::Ptr && to->isInt() && to->bits == 64) return true;
    return from == to;
  }

  Type* expr(Expr* e, Type* ex) {
    Type* t = nullptr;
    switch (e->k) {
    case EK::Int: t = litType(e, ex); break;
    case EK::Bool: t = types.tbool; break;
    case EK::Str: t = types.ptr(types.tu8); break;
    case EK::Name: {
      Var* v = lookup(e->sym);
      if (!v) {
        if (findFn(e->sym)) errorAt(e->loc, "function '%s' used as a value", S(e->sym));
        errorAt(e->loc, "undefined name '%s'", S(e->sym));
      }
      e->var = v;
      t = v->ty;
      break;
    }
    case EK::Unary:
      if (e->op == T_BANG) {
        t = value(e->a, types.tbool);
        if (t != types.tbool) mismatch(e->a->loc, t, types.tbool);
      } else {
        t = value(e->a, ex);
        if (!t->isInt()) errorAt(e->loc, "'%s' needs an integer operand", tokName(e->op));
        if (e->op == T_MINUS && !t->sign) errorAt(e->loc, "cannot negate unsigned type '%s'", typeName(t));
      }
      break;
    case EK::Binary: t = binary(e, ex); break;
    case EK::Call: t = call(e); break;
    case EK::Index: {
      Type* bt = expr(e->a, nullptr);
      if (bt->kind == Type::Array) {
        if (!isPlace(e->a)) errorAt(e->a->loc, "indexed array is not a place");
      } else if (bt->kind != Type::Ptr) {
        errorAt(e->loc, "cannot index type '%s'", typeName(bt));
      }
      Type* it = value(e->b, nullptr);
      if (!it->isInt()) errorAt(e->b->loc, "index must be an integer");
      if (bt->kind == Type::Array && e->b->k == EK::Int && (e->b->neg || e->b->ival >= bt->len))
        errorAt(e->b->loc, "index out of bounds for '%s'", typeName(bt));
      t = bt->elem;
      break;
    }
    case EK::Deref: {
      Type* pt = value(e->a, nullptr);
      if (pt->kind != Type::Ptr) errorAt(e->loc, "dereference of non-pointer '%s'", typeName(pt));
      t = pt->elem;
      break;
    }
    case EK::AddrOf: {
      Type* at = expr(e->a, nullptr);
      if (!isPlace(e->a)) errorAt(e->loc, "cannot take the address of this expression");
      if (e->a->k == EK::Name) e->a->var->mem = true;
      t = types.ptr(at);
      break;
    }
    case EK::Cast: {
      Type* to = resolve(e->te);
      Type* from = value(e->a, nullptr);
      if (!castable(from, to)) errorAt(e->loc, "cannot cast '%s' to '%s'", typeName(from), typeName(to));
      t = to;
      break;
    }
    }
    e->ty = t;
    return t;
  }

  void assignable(Expr* l) {
    switch (l->k) {
    case EK::Name:
      if (!l->var->mut) errorAt(l->loc, "cannot assign to immutable '%s'", S(l->var->name));
      break;
    case EK::Index:
      if (l->a->ty->kind == Type::Array) assignable(l->a);
      break;
    case EK::Deref: break;
    default: errorAt(l->loc, "invalid assignment target");
    }
  }

  Var* newVar(Sym name, Loc l, Type* t, bool mut) {
    Var* v = m.A.make<Var>();
    v->name = name; v->loc = l; v->ty = t; v->mut = mut;
    v->mem = t->kind == Type::Array;
    v->id = fn->vars.n;
    fn->vars.push(v);
    scope.push(ScopeEnt{name, v});
    return v;
  }

  void stmt(Stmt* s) {
    switch (s->k) {
    case SK::Let: {
      Type* t = s->te ? resolve(s->te) : nullptr;
      if (s->e) {
        if (t && t->kind == Type::Array) errorAt(s->e->loc, "array initializers are not supported yet");
        Type* it = value(s->e, t);
        if (t && it != t) mismatch(s->e->loc, it, t);
        if (!t) t = it;
      } else {
        if (!s->mut) errorAt(s->loc, "'let' needs an initializer");
        if (!t) errorAt(s->loc, "type annotation needed for '%s'", S(s->name));
      }
      s->var = newVar(s->name, s->loc, t, s->mut);
      break;
    }
    case SK::Assign: {
      Type* lt = expr(s->lhs, nullptr);
      assignable(s->lhs);
      if (lt->kind == Type::Array) errorAt(s->lhs->loc, "cannot assign whole arrays");
      if (s->op == T_SHL || s->op == T_SHR) {
        if (!lt->isInt() || !value(s->e, nullptr)->isInt()) errorAt(s->loc, "shift needs integer operands");
      } else {
        Type* rt = value(s->e, lt);
        if (rt != lt) mismatch(s->e->loc, rt, lt);
        if (s->op != T_EOF && !lt->isInt()) errorAt(s->loc, "compound assignment on non-integer '%s'", typeName(lt));
      }
      break;
    }
    case SK::Expr:
      if (s->e->k == EK::Call) expr(s->e, nullptr);
      else value(s->e, nullptr);
      break;
    case SK::If:
      if (value(s->e, types.tbool) != types.tbool) mismatch(s->e->loc, s->e->ty, types.tbool);
      stmt(s->then_);
      if (s->else_) stmt(s->else_);
      break;
    case SK::While:
      if (value(s->e, types.tbool) != types.tbool) mismatch(s->e->loc, s->e->ty, types.tbool);
      loops++;
      stmt(s->then_);
      loops--;
      break;
    case SK::Return:
      if (fn->ret->kind == Type::Void) {
        if (s->e) errorAt(s->e->loc, "'%s' does not return a value", S(fn->name));
      } else {
        if (!s->e) errorAt(s->loc, "'%s' must return a '%s'", S(fn->name), typeName(fn->ret));
        Type* t = value(s->e, fn->ret);
        if (t != fn->ret) mismatch(s->e->loc, t, fn->ret);
      }
      break;
    case SK::Break: case SK::Continue:
      if (!loops) errorAt(s->loc, "'%s' outside of a loop", s->k == SK::Break ? "break" : "continue");
      break;
    case SK::Block: {
      u32 mark = scope.n;
      for (Stmt* b : s->body) stmt(b);
      scope.resize(mark);
      break;
    }
    }
  }

  void run() {
    fnBySym.resize(strtab.size());
    for (Func* f : m.funcs) {
      if (fnBySym[f->name]) errorAt(f->loc, "redefinition of '%s'", S(f->name));
      fnBySym[f->name] = f;
      fn = f;
      f->ret = f->retTe ? resolve(f->retTe) : types.tvoid;
      if (f->ret->kind == Type::Array) errorAt(f->retTe->loc, "functions cannot return arrays yet");
      for (Param& p : f->params) {
        Type* t = resolve(p.te);
        if (t->kind == Type::Array) errorAt(p.te->loc, "array parameters are not supported, pass a pointer");
        p.var = newVar(p.name, p.loc, t, p.mut);
      }
      scope.clear();
    }
    for (Func* f : m.funcs) {
      fn = f;
      scope.clear();
      for (Param& p : f->params) scope.push(ScopeEnt{p.name, p.var});
      stmt(f->body);
    }
    Func* mainFn = findFn(strtab.intern("main"));
    if (!mainFn) fatal("no 'main' function");
    if (mainFn->params.n) errorAt(mainFn->loc, "'main' takes no parameters");
    if (mainFn->ret->kind != Type::Void && !mainFn->ret->isInt())
      errorAt(mainFn->loc, "'main' must return nothing or an integer");
  }
};

void sema(Module& m) {
  types.init();
  Sema s(m);
  s.run();
}
