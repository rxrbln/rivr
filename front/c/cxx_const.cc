// rivr - C/C++ front end (constexpr evaluation)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "parse_priv.h"

namespace rivr_c {

bool CParser::lvAddress(Expr* e, Address& a) const {
  i64 i;
  switch (e->k) {
  case EK::Str:
    a.str = true;
    a.sym = e->sym;
    return true;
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
  case EK::Index:
    if (!(isPtr(e->a->ty) ? address(e->a, a) : lvAddress(e->a, a)) || !evalInt(e->b, i))
      return false;
    a.off += i * (i64)e->ty->size();
    return true;
  default: return false;
  }
}

// x op y where at least one is an address: integers are added and subtracted, the
// distance and order is of two in one object
bool CParser::foldAddresses(Tok op, const Address& x, const Address& y, Address& r) const {
  bool same = x.fn == y.fn && x.var == y.var && !x.str && !y.str;
  auto within = [](const Address& a) { return a.fn ? !a.fn->weak && !a.off : a.var && !a.var->weak && a.off >= 0 && (u64)a.off < a.var->ty->size(); };
  i64 d = x.off - y.off;
  switch (op) {
  case T_PLUS:
    if (x.any() && y.any())
      return false;
    r = x.any() ? x : y;
    r.off = x.off + y.off;
    return true;
  case T_MINUS:
    if (y.any() && !same)
      return false;
    r = y.any() ? Address() : x;
    r.off = d;
    return true;
  case T_EQ:
  case T_NE:
    if (same)
      r.off = (d == 0) == (op == T_EQ);
    else if (x.any() && y.any() ? within(x) && within(y) : truth(x.any() ? x : y) > 0 && !(x.any() ? y : x).off)
      r.off = op == T_NE;
    else
      return false;
    return true;
  case T_LT: r.off = d < 0; return same;
  case T_LE: r.off = d <= 0; return same;
  case T_GT: r.off = d > 0; return same;
  case T_GE: r.off = d >= 0; return same;
  default: return false;
  }
}

// the literal of a constexpr object, its member or element, null for others
const Expr* CParser::constObject(const Expr* e) const {
  if (cxx)
    return nullptr;
  if (e->k == EK::Name)
    return e->var && e->var->manifest ? e->var->value : nullptr;
  if ((e->k != EK::Field && e->k != EK::Index) || isPtr(e->a->ty))
    return nullptr;
  const Expr* o = constObject(e->a);
  i64 i;
  if (o && e->k == EK::Index)
    return o->k == EK::ArrayLit && evalInt(e->b, i) && i >= 0 && (u64)i < o->args.n ? o->args[(u32)i] : nullptr;
  if (!o || o->k != EK::StructLit)
    return nullptr;
  const StructDecl* d = o->ty->plain()->sd;
  for (u32 k = 0; k < o->args.n && k < d->fields.n; k++)
    if (d->fields[k].off == (u64)e->ival && d->fields[k].ty->plain() == e->ty->plain())
      return o->args[k];
  return nullptr;
}

// the constant value of e: an address of static storage plus an offset, or an integer
bool CParser::address(Expr* e, Address& a) const {
  auto integer = [&](i64 v) { return a.off = v, true; };
  switch (e->k) {
  case EK::Str: return lvAddress(e, a);
  case EK::Int:
  case EK::Bool: return integer((i64)e->ival);
  case EK::Null: return true;
  case EK::AddrOf: return lvAddress(e->a, a);
  case EK::Name:
    if (e->fn) {
      a.fn = e->fn;
      return true;
    }
    return e->var && e->var->value && e->var->value->k == EK::Int && !(strictConst && !e->var->manifest) &&
           integer((i64)e->var->value->ival);
  case EK::Field: {
    const Expr* v = isBits(e) ? nullptr : constObject(e);
    return v && v->k == EK::Int && integer((i64)v->ival);
  }
  case EK::Index: {
    if (const Expr* v = constObject(e))
      return v->k == EK::Int && integer((i64)v->ival);
    Expr* base = e->a;
    while (base && (base->k == EK::AddrOf || base->k == EK::Cast))
      base = base->a;
    i64 idx = 0;
    if (!base || base->k != EK::Str || !evalInt(e->b, idx) || idx < 0)
      return false;
    std::string_view sv = strtab.str(base->sym);
    if ((u64)idx > sv.size())
      return false;
    u8 ch = (u64)idx < sv.size() ? (u8)sv[(size_t)idx] : 0;
    return integer(e->ty && e->ty->plain()->sign ? (i64)(i8)ch : (i64)ch);
  }
  case EK::Cast: {
    Type* t = e->ty;
    if (t->isFloat() || e->a->ty->isFloat() || !isScalar(t) || !address(e->a, a))
      return false;
    if (t->kind == Type::Bool && e->a->ty->kind != Type::Bool) {
      i32 is = truth(a);
      a = {};
      return is >= 0 && integer(is);
    }
    if (a.any())
      return t->size() == types.ptrBytes;
    return integer((i64)wrap((u64)a.off, t));
  }
  case EK::Unary: {
    if (!address(e->a, a) || e->ty->isFloat() || e->a->ty->isFloat())
      return false;
    if (e->op == T_BANG) {
      i32 is = truth(a);
      a = {};
      return is >= 0 && integer(!is);
    }
    return !a.any() && (e->op == T_MINUS || e->op == T_TILDE) && integer((i64)wrap(e->op == T_MINUS ? 0 - (u64)a.off : ~(u64)a.off, e->ty));
  }
  case EK::Binary: {
    Address x, y;
    if (e->ty->isFloat() || e->a->ty->isFloat() || !address(e->a, x))
      return false;
    if (e->op == T_ANDAND || e->op == T_OROR) {
      if (truth(x) < 0)
        return false;
      if (truth(x) == (e->op == T_OROR))
        return integer(truth(x));
      return address(e->b, y) && truth(y) >= 0 && integer(truth(y));
    }
    if (!address(e->b, y))
      return false;
    if (x.any() || y.any())
      return foldAddresses((Tok)e->op, x, y, a) && (!a.any() || e->ty->size() == types.ptrBytes);
    bool compares = e->op == T_EQ || e->op == T_NE || e->op == T_LT || e->op == T_LE || e->op == T_GT || e->op == T_GE;
    Type* t = compares ? e->a->ty->plain() : e->ty->plain();
    u64 r;
    if (!isInt(t))
      t = tuintptr();
    return foldInt((Tok)e->op, (u64)x.off, (u64)y.off, t, r) && integer((i64)(compares ? r : wrap(r, e->ty)));
  }
  case EK::If: {
    const Stmt* s = e->st;
    i64 c;
    if (!isScalar(e->ty) || !s || !s->e || !s->else_ || !evalInt(s->e, c))
      return false;
    s = c ? s->then_ : s->else_;
    return s->k == SK::Expr && s->e && address(s->e, a);
  }
  case EK::Call:
  case EK::Block: return cxxEvalConstExpr(e, a.off);
  default: return false;
  }
}

// whether evaluating e does more than give a value; own: the variables of its blocks
bool CParser::hasEffects(const Expr* e, Vec<const Var*>& own) {
  auto stmt = [&](auto& self, const Stmt* s) -> bool {
    if (!s)
      return false;
    switch (s->k) {
    case SK::Let: own.push(s->var); return hasEffects(s->e, own);
    case SK::Expr: return hasEffects(s->e, own);
    case SK::Assign: {
      const Expr* l = s->lhs;
      while (l && l->k == EK::Field)
        l = l->a;
      bool local = false;
      for (const Var* v : own)
        local |= l && l->k == EK::Name && l->var == v;
      return !local || hasEffects(s->e, own);
    }
    case SK::If: return hasEffects(s->e, own) || self(self, s->then_) || self(self, s->else_);
    case SK::Block:
      for (const Stmt* x : s->body)
        if (self(self, x))
          return true;
      return false;
    default: return true;
    }
  };
  if (!e)
    return false;
  if (e->ty && e->ty->anyVol())
    return true;
  switch (e->k) {
  case EK::Block:
  case EK::If: return stmt(stmt, e->st);
  case EK::Call:
  case EK::Switch: return true;
  case EK::Binary:
  case EK::Index: return hasEffects(e->a, own) || hasEffects(e->b, own);
  case EK::ArrayLit:
  case EK::StructLit:
    for (const Expr* x : e->args)
      if (hasEffects(x, own))
        return true;
    return false;
  default: return hasEffects(e->a, own);
  }
}

bool CParser::evalInt(Expr* e, i64& v) const {
  Address a;
  if (e->ty && e->ty->isFloat())
    return false;
  if (!address(e, a) || a.any())
    return false;
  v = a.off;
  return true;
}

bool CParser::cxxEvalConstCore(Func* f, const Vec<Expr*>* args, const Expr* topExpr, i64& out) const {
  if (f && (!f->body || f->replaceable || !args || f->params.n != args->n))
    return false;
  struct CVal {
    i64 i = 0;
    const Expr* arr = nullptr;
    i64 off = 0;
    i32 obj = -1;
    bool valid = true;
    bool cell = false;  // a variable whose address was taken: its value is in obj
    bool ref() const { return arr || obj >= 0; }
  };
  // objects by the scalars at their offsets (zero where none is); structs are
  // values: a CVal of one names its object, copied where C++ copies
  struct State {
    Vec<Vec<Pair<u64, CVal>>> objs;
    u32 steps = 0;
    u32 writes = 0;
    u32 callDepth = 0;
    i32 newObj() {
      objs.add();
      return (i32)objs.n - 1;
    }
    void setField(u32 obj, u64 off, CVal v) {
      writes++;
      for (auto& f : objs[obj])
        if (f.first == off) {
          f.second = v;
          return;
        }
      objs[obj].push(makePair(off, v));
    }
    CVal getField(u32 obj, u64 off) const {
      for (const auto& f : objs[obj])
        if (f.first == off)
          return f.second;
      return CVal{};
    }
    void copy(u32 to, u64 toOff, u32 from, u64 off, u64 size) {
      Vec<Pair<u64, CVal>> vals;
      for (const auto& f : objs[from])
        if (f.first - off < size)
          vals.push(f);
      for (auto& f : objs[to])
        if (f.first - toOff < size)
          f.second = CVal{};
      for (const auto& v : vals)
        setField(to, v.first - off + toOff, v.second);
    }
  };
  struct Frame {
    Vec<Pair<Var*, CVal>> env;
    u8 flow = 0;  // 0=normal, 1=return, 2=break, 3=continue
    CVal ret;
    i32 sretObj = -1;
  };
  State st;
  auto getVar = [&](Frame& fr, Var* v, CVal& val) -> bool {
    for (u32 i = fr.env.n; i-- > 0;)
      if (fr.env[i].first == v) {
        val = fr.env[i].second;
        if (val.cell)
          val = st.getField((u32)val.obj, 0);
        return val.valid;
      }
    if (v && v->global && v->value) {
      if (v->value->k == EK::Int || v->value->k == EK::Bool) {
        val = CVal{(i64)v->value->ival, nullptr, 0};
        return true;
      }
      if (v->value->k == EK::Str || v->value->k == EK::ArrayLit) {
        val = CVal{0, v->value, 0};
        return true;
      }
    }
    return false;
  };
  auto isStruct = [](Type* t) { return t->plain()->kind == Type::Struct; };
  // *(to at off) = v of type t
  auto put = [&](i32 to, u64 off, const CVal& v, Type* t) -> bool {
    if (to < 0 || (isStruct(t) && v.obj < 0))
      return false;
    if (isStruct(t))
      st.copy((u32)to, off, (u32)v.obj, (u64)v.off, t->plain()->size());
    else
      st.setField((u32)to, off, v);
    return true;
  };
  auto setVar = [&](Frame& fr, Var* v, const CVal& val) -> bool {
    for (u32 i = fr.env.n; i-- > 0;)
      if (fr.env[i].first == v) {
        CVal& e = fr.env[i].second;
        if (e.cell || isStruct(v->ty))
          return put(e.obj, (u64)e.off, val, v->ty);
        e = val;
        st.writes++;
        return true;
      }
    return false;
  };
  // a new variable or parameter
  auto declare = [&](Frame& fr, Var* v, CVal val) {
    if (val.valid && isStruct(v->ty)) {
      CVal own;
      own.obj = st.newObj();
      own.valid = put(own.obj, 0, val, v->ty);
      val = own;
    }
    fr.env.push(makePair(v, val));
  };
  auto readElem = [&](const Expr* arr, i64 idx, Type* ety, CVal& val) -> bool {
    if (!arr || idx < 0)
      return false;
    if (arr->k == EK::Str) {
      u32 len = strtab.len(arr->sym);
      if ((u64)idx > len)
        return false;
      u8 ch = (u64)idx < len ? (u8)S(arr->sym)[idx] : 0;
      val = CVal{ety && ety->sign ? (i64)(i8)ch : (i64)ch, nullptr, 0};
      return true;
    }
    if (arr->k == EK::ArrayLit && (u64)idx < arr->args.n) {
      Expr* el = arr->args[(u32)idx];
      if (el->k == EK::Int || el->k == EK::Bool) {
        val = CVal{(i64)el->ival, nullptr, 0};
        return true;
      }
      if (el->k == EK::StructLit || el->k == EK::ArrayLit || el->k == EK::Str) {
        val = CVal{0, el, 0};
        return true;
      }
    }
    return false;
  };
  auto evalE = [&](auto& selfE, auto& selfS, Frame& fr, const Expr* e, CVal& val) -> bool {
    if (!e || ++st.steps > 100000)
      return false;
    // (a struct of a constant array is a value too, with no variables)
    auto elem = [&](const Expr* arr, i64 idx) -> bool {
      Frame none;
      return readElem(arr, idx, e->ty->plain(), val) &&
             (!val.arr || val.arr->k != EK::StructLit || selfE(selfE, selfS, none, val.arr, val));
    };
    switch (e->k) {
    case EK::Int:
    case EK::Bool: val = CVal{(i64)e->ival, nullptr, 0}; return true;
    case EK::Null: val = CVal{0, nullptr, 0}; return true;
    case EK::StructLit: {
      const StructDecl* sd = e->ty->plain()->sd;
      i32 oid = st.newObj();
      auto poison = [&](auto& self, u64 off, Type* ft) -> void {
        if (isStruct(ft)) {
          for (const Field& fl : ft->plain()->sd->fields)
            self(self, off + fl.off, fl.ty);
        } else {
          CVal bad;
          bad.valid = false;
          st.setField((u32)oid, off, bad);
        }
      };
      for (u32 k = 0; k < e->args.n && k < sd->fields.n; k++) {
        CVal v;
        if (!e->args[k])
          continue;
        // (only reading an unknown one fails)
        u32 w = st.writes;
        if (!selfE(selfE, selfS, fr, e->args[k], v) || !put(oid, sd->fields[k].off, v, sd->fields[k].ty)) {
          if (st.writes != w || hasEffects(e->args[k]))
            return false;
          poison(poison, sd->fields[k].off, sd->fields[k].ty);
        }
      }
      val = CVal{0, nullptr, 0, oid};
      return true;
    }
    case EK::Str:
    case EK::ArrayLit: val = CVal{0, e, 0}; return true;
    case EK::Name: return getVar(fr, e->var, val);
    case EK::AddrOf:
      if (e->a && (e->a->k == EK::Str || e->a->k == EK::ArrayLit)) {
        val = CVal{0, e->a, 0};
        return true;
      }
      if (e->a && e->a->k == EK::Name) {
        Var* v = e->a->var;
        if (!getVar(fr, v, val))
          return false;
        if (isStruct(v->ty) || v->ty->plain()->kind == Type::Array)
          return true;
        for (u32 i = fr.env.n; i-- > 0;)
          if (CVal& c = fr.env[i].second; fr.env[i].first == v) {
            if (!c.cell) {
              c = CVal{0, nullptr, 0, st.newObj()};
              c.cell = true;
              st.setField((u32)c.obj, 0, val);
            }
            val = CVal{0, nullptr, 0, c.obj};
            return true;
          }
        return false;
      }
      if (e->a && e->a->k == EK::Index) {
        CVal b, idx;
        if (!selfE(selfE, selfS, fr, e->a->a, b) || !selfE(selfE, selfS, fr, e->a->b, idx))
          return false;
        val = CVal{0, b.arr, b.off + idx.i, b.obj};
        return true;
      }
      if (e->a && (e->a->k == EK::Call || e->a->k == EK::Block || e->a->k == EK::StructLit)) {
        if (!selfE(selfE, selfS, fr, e->a, val))
          return false;
        if (!val.arr && val.obj < 0) {
          i32 oid = st.newObj();
          st.setField((u32)oid, 0, val);
          val = CVal{0, nullptr, 0, oid};
        }
        return true;
      }
      if (e->a && e->a->k == EK::Field) {
        CVal b;
        if (!selfE(selfE, selfS, fr, e->a->a, b) || b.obj < 0)
          return false;
        val = CVal{0, nullptr, b.off + (i64)e->a->ival, b.obj};
        return true;
      }
      return false;
    case EK::Deref: {
      CVal p;
      if (!selfE(selfE, selfS, fr, e->a, p))
        return false;
      if (e->ty->plain()->kind == Type::Array || e->ty->plain()->kind == Type::Struct) {
        val = p;
        return true;
      }
      if (!p.arr && p.obj >= 0) {
        val = st.getField((u32)p.obj, (u64)p.off);
        return val.valid;
      }
      return elem(p.arr, p.off);
    }
    case EK::Index: {
      CVal b, idx;
      if (!selfE(selfE, selfS, fr, e->a, b) || !selfE(selfE, selfS, fr, e->b, idx))
        return false;
      return elem(b.arr, b.off + idx.i);
    }
    case EK::Field: {
      CVal b;
      if (!selfE(selfE, selfS, fr, e->a, b))
        return false;
      if (b.obj < 0)
        return false;
      val = isStruct(e->ty) ? CVal{0, nullptr, b.off + (i64)e->ival, b.obj}
                            : st.getField((u32)b.obj, (u64)(b.off + (i64)e->ival));
      return val.valid;
    }
    case EK::Call: {
      // where the value may be needed at run time as well, that decides
      if (e->builtin == BI_CONST_EVAL) {
        val = CVal{1, nullptr, 0};
        return manifest;
      }
      if (e->builtin == BI_SRET_ADDR) {
        if (fr.sretObj < 0)
          fr.sretObj = st.newObj();
        val = CVal{0, nullptr, 0, fr.sretObj};
        return true;
      }
      if (e->fn &&
          (std::string_view(S(e->fn->name)) == "strlen" ||
           std::string_view(S(e->fn->name)) == "__builtin_strlen" ||
           std::string_view(S(e->fn->name)) == "wcslen" ||
           std::string_view(S(e->fn->name)) == "__builtin_wcslen") &&
          e->args.n == 1) {
        CVal a0;
        if (!selfE(selfE, selfS, fr, e->args[0], a0) || !a0.arr)
          return false;
        Type* et = e->args[0]->ty->plain()->elem;
        for (i64 len = 0;; len++) {
          CVal c;
          if (++st.steps > 100000 || !readElem(a0.arr, a0.off + len, et ? et->plain() : nullptr, c) || c.ref())
            return false;
          if (!c.i) {
            val = CVal{len, nullptr, 0};
            return true;
          }
        }
      }
      Func* fn_ = e->fn ? e->fn : (e->a && e->a->k == EK::Name ? e->a->fn : nullptr);
      for (u32 i = 0; fn_ && !fn_->body && manifest && i < cxxPendingBodies.n; i++)
        if (cxxPendingBodies[i]->fn == fn_) {
          const_cast<CParser*>(this)->cxxDefineBody(cxxPendingBodies[i]);
          break;
        }
      if (e->builtin || !fn_ || !fn_->body || fn_->replaceable || fn_->params.n != e->args.n || st.callDepth >= 64)
        return false;
      Frame child;
      if (e->ty->plain()->kind == Type::Struct)
        child.sretObj = st.newObj();
      for (u32 i = 0; i < e->args.n; i++) {
        CVal av;
        u32 w = st.writes;
        if (!selfE(selfE, selfS, fr, e->args[i], av)) {
          if (st.writes != w || hasEffects(e->args[i]))
            return false;
          av.valid = false;
        }
        declare(child, fn_->params[i].var, av);
      }
      st.callDepth++;
      bool ok = selfS(selfS, selfE, child, fn_->body, nullptr);
      st.callDepth--;
      if (!ok)
        return false;
      if (e->ty->plain()->kind == Type::Void) {
        val = CVal{};
        return true;
      }
      if (child.flow != 1)
        return false;
      val = child.ret;
      return true;
    }
    case EK::Cast: {
      CVal a;
      if (!selfE(selfE, selfS, fr, e->a, a))
        return false;
      if (e->ty->plain()->kind == Type::Bool) {
        val = CVal{(a.arr || a.obj >= 0 || a.i != 0) ? 1 : 0, nullptr, 0};
        return true;
      }
      if (a.arr || a.obj >= 0) {
        val = a;
        return true;
      }
      val = CVal{(i64)wrap((u64)a.i, e->ty->plain()), nullptr, 0};
      return true;
    }
    case EK::Unary: {
      CVal a;
      if (!selfE(selfE, selfS, fr, e->a, a))
        return false;
      Type* ty = e->ty->plain();
      if (a.ref() && e->op != T_BANG)
        return false;
      if (e->op == T_MINUS)
        val = CVal{(i64)wrap((u64)-a.i, ty), nullptr, 0};
      else if (e->op == T_TILDE)
        val = CVal{(i64)wrap(~(u64)a.i, ty), nullptr, 0};
      else if (e->op == T_BANG)
        val = CVal{(!a.arr && a.obj < 0 && a.i == 0) ? 1 : 0, nullptr, 0};
      else if (e->op == T_PLUS)
        val = a;
      else
        return false;
      return true;
    }
    case EK::Binary: {
      CVal a;
      if (!selfE(selfE, selfS, fr, e->a, a))
        return false;
      if (e->op == T_ANDAND) {
        if (!a.i && !a.ref()) {
          val = CVal{0, nullptr, 0};
          return true;
        }
        CVal b;
        if (!selfE(selfE, selfS, fr, e->b, b))
          return false;
        val = CVal{b.i || b.ref() ? 1 : 0, nullptr, 0};
        return true;
      }
      if (e->op == T_OROR) {
        if (a.i || a.ref()) {
          val = CVal{1, nullptr, 0};
          return true;
        }
        CVal b;
        if (!selfE(selfE, selfS, fr, e->b, b))
          return false;
        val = CVal{b.i || b.ref() ? 1 : 0, nullptr, 0};
        return true;
      }
      CVal b;
      if (!selfE(selfE, selfS, fr, e->b, b))
        return false;
      Type* at = e->a->ty->plain();
      Type* ty = e->ty->plain();
      bool sg = at->sign;
      u64 ua = (u64)a.i, ub = (u64)b.i, r = 0;
      if ((a.ref() || b.ref()) && e->op != T_EQ && e->op != T_NE && !(e->op == T_PLUS && a.arr && !b.ref()))
        return false;
      switch (e->op) {
      case T_PLUS:
        if (a.arr) {
          val = CVal{0, a.arr, a.off + b.i};
          return true;
        }
        r = ua + ub;
        break;
      case T_MINUS: r = ua - ub; break;
      case T_STAR: r = ua * ub; break;
      case T_SLASH:
        if (!ub || (sg && a.i == INT64_MIN && b.i == -1))
          return false;
        r = sg ? (u64)(a.i / b.i) : ua / ub;
        break;
      case T_PERCENT:
        if (!ub || (sg && a.i == INT64_MIN && b.i == -1))
          return false;
        r = sg ? (u64)(a.i % b.i) : ua % ub;
        break;
      case T_AMP: r = ua & ub; break;
      case T_PIPE: r = ua | ub; break;
      case T_CARET: r = ua ^ ub; break;
      case T_SHL: r = ua << (ub & 63); break;
      case T_SHR: r = sg ? (u64)(a.i >> (ub & 63)) : (ua >> (ub & 63)); break;
      case T_EQ: {
        bool eq = (a.arr || b.arr)             ? (a.arr == b.arr && a.off == b.off)
                  : (a.obj >= 0 || b.obj >= 0) ? (a.obj == b.obj && a.off == b.off)
                                               : (a.i == b.i);
        val = CVal{eq ? 1 : 0, nullptr, 0};
        return true;
      }
      case T_NE: {
        bool eq = (a.arr || b.arr)             ? (a.arr == b.arr && a.off == b.off)
                  : (a.obj >= 0 || b.obj >= 0) ? (a.obj == b.obj && a.off == b.off)
                                               : (a.i == b.i);
        val = CVal{!eq ? 1 : 0, nullptr, 0};
        return true;
      }
      case T_LT: val = CVal{(sg ? a.i < b.i : ua < ub) ? 1 : 0, nullptr, 0}; return true;
      case T_LE: val = CVal{(sg ? a.i <= b.i : ua <= ub) ? 1 : 0, nullptr, 0}; return true;
      case T_GT: val = CVal{(sg ? a.i > b.i : ua > ub) ? 1 : 0, nullptr, 0}; return true;
      case T_GE: val = CVal{(sg ? a.i >= b.i : ua >= ub) ? 1 : 0, nullptr, 0}; return true;
      default: return false;
      }
      val = CVal{(i64)wrap(r, ty), nullptr, 0};
      return true;
    }
    case EK::Block:
    case EK::If: {
      if (!e->st)
        return false;
      return selfS(selfS, selfE, fr, e->st, &val);
    }
    default: return false;
    }
  };
  auto evalS = [&](auto& selfS, auto& selfE, Frame& fr, const Stmt* s, CVal* tailOut) -> bool {
    if (!s || ++st.steps > 100000)
      return false;
    switch (s->k) {
    case SK::Assign: {
      if (!s->lhs)
        return false;
      CVal b;
      if (!selfE(selfE, selfS, fr, s->e, b))
        return false;
      if (s->lhs->k == EK::Name)
        return setVar(fr, s->lhs->var, b);
      if (s->lhs->k != EK::Field && s->lhs->k != EK::Deref)
        return false;
      CVal to;
      return selfE(selfE, selfS, fr, s->lhs->a, to) && put(to.obj, (u64)(to.off + (s->lhs->k == EK::Field ? (i64)s->lhs->ival : 0)), b, s->lhs->ty);
    }
    case SK::Block: {
      u32 mark = fr.env.n;
      for (u32 i = 0; i < s->body.n; i++) {
        CVal tv;
        bool isTail = tailOut && i + 1 == s->body.n;
        if (!selfS(selfS, selfE, fr, s->body[i], isTail ? tailOut : &tv))
          return false;
        if (fr.flow)
          break;
      }
      fr.env.n = mark;
      return true;
    }
    case SK::Let: {
      CVal v;
      if (s->e) {
        if (!selfE(selfE, selfS, fr, s->e, v))
          return false;
      } else if (s->var && isStruct(s->var->ty)) {
        v.obj = st.newObj();
      }
      declare(fr, s->var, v);
      return true;
    }
    case SK::Expr: {
      CVal v;
      if (!selfE(selfE, selfS, fr, s->e, v))
        return false;
      if (tailOut && s->tail)
        *tailOut = v;
      return true;
    }
    case SK::Return: {
      CVal v;
      if (s->e && !selfE(selfE, selfS, fr, s->lhs ? s->lhs : s->e, v))
        return false;
      fr.ret = v;
      fr.flow = 1;
      return true;
    }
    case SK::Break: fr.flow = 2; return true;
    case SK::Continue: fr.flow = 3; return true;
    case SK::If: {
      CVal c;
      if (!selfE(selfE, selfS, fr, s->e, c))
        return false;
      bool take = c.arr || c.obj >= 0 || c.i;
      if (take)
        return selfS(selfS, selfE, fr, s->then_, tailOut);
      if (s->else_)
        return selfS(selfS, selfE, fr, s->else_, tailOut);
      return true;
    }
    case SK::While: {
      for (;;) {
        CVal c;
        if (!selfE(selfE, selfS, fr, s->e, c))
          return false;
        if (!c.i)
          break;
        if (!selfS(selfS, selfE, fr, s->then_, nullptr))
          return false;
        if (fr.flow == 1)
          return true;
        if (fr.flow == 2) {
          fr.flow = 0;
          break;
        }
        if (fr.flow == 3)
          fr.flow = 0;
        if (s->else_ && !selfS(selfS, selfE, fr, s->else_, nullptr))
          return false;
      }
      return true;
    }
    default: return false;
    }
  };
  Frame fr;
  if (f) {
    for (u32 i = 0; i < args->n; i++) {
      CVal av;
      if (!evalE(evalE, evalS, fr, (*args)[i], av)) {
        if (hasEffects((*args)[i]))
          return false;
        av.valid = false;
      }
      declare(fr, f->params[i].var, av);
    }
    if (!evalS(evalS, evalE, fr, f->body, nullptr) || fr.flow != 1 || fr.ret.ref())
      return false;
    out = fr.ret.i;
    return true;
  }
  CVal res;
  if (!evalE(evalE, evalS, fr, topExpr, res) || res.arr || res.obj >= 0)
    return false;
  out = res.i;
  return true;
}

}  // namespace rivr_c
