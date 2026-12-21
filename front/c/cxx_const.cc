// rivr - C/C++ front end (constexpr evaluation)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "parse_priv.h"

namespace rivr_c {

CParser::EvalFlow CParser::evalConstStmt(Stmt* s, ConstEnv& env, i64& retVal, bool& hasRet) {
  if (!s || ++env.steps > 10000)
    return EvalFlow::Fail;
  switch (s->k) {
  case SK::Block: {
    u32 mark = env.vars.n;
    for (Stmt* sub : s->body) {
      EvalFlow fl = evalConstStmt(sub, env, retVal, hasRet);
      if (fl != EvalFlow::Next) {
        env.vars.n = mark;
        return fl;
      }
    }
    env.vars.n = mark;
    return EvalFlow::Next;
  }
  case SK::Let: {
    i64 v = 0;
    if (s->e) {
      if (!evalConstExpr(s->e, env, v)) {
        if (s->e->ty && s->e->ty->plain()->kind == Type::Struct && s->e->ty->plain()->sd->fields.n == 0)
          v = 0;
        else
          return EvalFlow::Fail;
      }
    }
    if (s->var)
      env.vars.push(makePair(s->var, v));
    return EvalFlow::Next;
  }
  case SK::Expr: {
    i64 v = 0;
    if (s->e) {
      if ((s->e->k == EK::Call || s->e->k == EK::Block) && s->e->ty && s->e->ty->plain()->kind == Type::Void) {
        evalConstExpr(s->e, env, v);
      } else if (s->e->ty && s->e->ty->plain()->kind != Type::Void) {
        if (!evalConstExpr(s->e, env, v)) {
          if (!(s->e->ty->plain()->kind == Type::Struct && s->e->ty->plain()->sd->fields.n == 0))
            return EvalFlow::Fail;
        }
      }
    }
    return EvalFlow::Next;
  }
  case SK::Assign: {
    i64 rv_ = 0;
    if (!evalConstExpr(s->e, env, rv_)) {
      if (s->e && s->e->ty && s->e->ty->plain()->kind == Type::Struct && s->e->ty->plain()->sd->fields.n == 0)
        rv_ = 0;
      else
        return EvalFlow::Fail;
    }
    Expr* dst = s->lhs;
    while (dst && dst->k == EK::Field)
      dst = dst->a;
    if (dst && dst->k == EK::Deref) {
      i64 ptrVal = 0;
      if (evalConstExpr(dst->a, env, ptrVal) && ptrVal) {
        env.set((Var*)(uintptr_t)ptrVal, rv_);
        return EvalFlow::Next;
      }
      return EvalFlow::Fail;
    }
    if (dst && dst->k == EK::Name && dst->var) {
      Var* target = dst->var;
      i64 ptrVal = 0;
      if (s->lhs != dst && target->ty->plain()->kind == Type::Ptr && env.find(target, ptrVal) && ptrVal)
        target = (Var*)(uintptr_t)ptrVal;
      env.set(target, rv_);
      return EvalFlow::Next;
    }
    return EvalFlow::Fail;
  }
  case SK::If: {
    i64 c = 0;
    if (!evalConstExpr(s->e, env, c))
      return EvalFlow::Fail;
    if (s->tail)
      c = !c;  // C++23 if [!] consteval: invert runtime condition for constexpr eval
    return c ? evalConstStmt(s->then_, env, retVal, hasRet)
             : (s->else_ ? evalConstStmt(s->else_, env, retVal, hasRet) : EvalFlow::Next);
  }
  case SK::While: {
    for (;;) {
      if (++env.steps > 10000)
        return EvalFlow::Fail;
      if (!s->tail && s->e) {
        i64 c = 0;
        if (!evalConstExpr(s->e, env, c))
          return EvalFlow::Fail;
        if (!c)
          break;
      }
      EvalFlow fl = evalConstStmt(s->then_, env, retVal, hasRet);
      if (fl == EvalFlow::Return || fl == EvalFlow::Fail)
        return fl;
      if (fl == EvalFlow::Break)
        break;
      if (s->else_) {
        EvalFlow sfl = evalConstStmt(s->else_, env, retVal, hasRet);
        if (sfl == EvalFlow::Fail)
          return sfl;
      }
      if (s->tail && s->e) {
        i64 c = 0;
        if (!evalConstExpr(s->e, env, c))
          return EvalFlow::Fail;
        if (!c)
          break;
      }
    }
    return EvalFlow::Next;
  }
  case SK::Break: return EvalFlow::Break;
  case SK::Continue: return EvalFlow::Continue;
  case SK::Return: {
    if (s->e) {
      if (!evalConstExpr(s->e, env, retVal)) {
        if (s->e->ty && s->e->ty->plain()->kind == Type::Struct && s->e->ty->plain()->sd->fields.n == 0)
          retVal = 0;
        else
          return EvalFlow::Fail;
      }
      hasRet = true;
    }
    return EvalFlow::Return;
  }
  default: return EvalFlow::Fail;
  }
}

bool CParser::evalConstExpr(Expr* e, ConstEnv& env, i64& v) {
  if (!e || ++env.steps > 10000)
    return false;
  switch (e->k) {
  case EK::Int:
  case EK::Bool: v = (i64)e->ival; return true;
  case EK::Null: v = 0; return true;
  case EK::Index: {
    Expr* base = e->a;
    while (base && (base->k == EK::AddrOf || base->k == EK::Cast))
      base = base->a;
    if (base && base->k == EK::Str) {
      i64 idx = 0;
      if (evalConstExpr(e->b, env, idx) && idx >= 0) {
        std::string_view sv = strtab.str(base->sym);
        if ((u64)idx <= sv.size()) {
          u8 ch = (u64)idx < sv.size() ? (u8)sv[(size_t)idx] : 0;
          v = (e->ty && e->ty->plain()->sign) ? (i64)(i8)ch : (i64)ch;
          return true;
        }
      }
    }
    return false;
  }
  case EK::Name:
    if (e->var && env.find(e->var, v))
      return true;
    if (e->var && e->var->value && e->var->value->k == EK::Int) {
      v = (i64)e->var->value->ival;
      return true;
    }
    return false;
  case EK::AddrOf: {
    if (e->a && e->a->k == EK::Name && e->a->var) {
      v = (i64)(uintptr_t)e->a->var;
      return true;
    }
    if (e->a && (e->a->k == EK::Call || e->a->k == EK::Block || e->a->k == EK::StructLit)) {
      i64 rv_ = 0;
      if (evalConstExpr(e->a, env, rv_)) {
        Var* synth = (Var*)e->a;
        env.vars.push(makePair(synth, rv_));
        v = (i64)(uintptr_t)synth;
        return true;
      }
    }
    Address a;
    if (lvAddress(e->a, a) && !a.any()) {
      v = a.off;
      return true;
    }
    return false;
  }
  case EK::Deref: {
    i64 p = 0;
    if (evalConstExpr(e->a, env, p) && p)
      return env.find((Var*)(uintptr_t)p, v);
    return false;
  }
  case EK::Field: {
    if (e->a && e->a->ty && e->a->ty->plain()->kind == Type::Ptr) {
      i64 p = 0;
      if (evalConstExpr(e->a, env, p) && p)
        return env.find((Var*)(uintptr_t)p, v);
      return false;
    }
    return evalConstExpr(e->a, env, v);
  }
  case EK::StructLit: {
    if (!e->args.n) {
      v = 0;
      return true;
    }
    if (e->args.n == 1)
      return e->args[0] ? evalConstExpr(e->args[0], env, v) : (v = 0, true);
    return false;
  }
  case EK::Cast:
    if (e->a->ty->isFloat() || e->ty->isFloat() || !evalConstExpr(e->a, env, v))
      return false;
    v = (i64)wrap((u64)v, e->ty);
    return true;
  case EK::Unary: {
    i64 a = 0;
    if (!evalConstExpr(e->a, env, a))
      return false;
    if (e->op == T_MINUS)
      v = (i64)wrap((u64)-a, e->ty);
    else if (e->op == T_TILDE)
      v = (i64)wrap(~(u64)a, e->ty);
    else if (e->op == T_BANG)
      v = a == 0 ? 1 : 0;
    else
      return false;
    return true;
  }
  case EK::Binary: {
    i64 a = 0, b = 0;
    if (!evalConstExpr(e->a, env, a))
      return false;
    if (e->op == T_ANDAND) {
      if (!a) {
        v = 0;
        return true;
      }
      if (!evalConstExpr(e->b, env, b))
        return false;
      v = b != 0 ? 1 : 0;
      return true;
    }
    if (e->op == T_OROR) {
      if (a) {
        v = 1;
        return true;
      }
      if (!evalConstExpr(e->b, env, b))
        return false;
      v = b != 0 ? 1 : 0;
      return true;
    }
    if (!evalConstExpr(e->b, env, b))
      return false;
    bool uns = e->a->ty && !e->a->ty->plain()->sign;
    u64 ua = (u64)a, ub = (u64)b;
    switch (e->op) {
    case T_PLUS: v = (i64)wrap(ua + ub, e->ty); return true;
    case T_MINUS: v = (i64)wrap(ua - ub, e->ty); return true;
    case T_STAR: v = (i64)wrap(ua * ub, e->ty); return true;
    case T_SLASH:
      if (!b || (!uns && a == INT64_MIN && b == -1))
        return false;
      v = uns ? (i64)wrap(ua / ub, e->ty) : (i64)wrap((u64)(a / b), e->ty);
      return true;
    case T_PERCENT:
      if (!b || (!uns && a == INT64_MIN && b == -1))
        return false;
      v = uns ? (i64)wrap(ua % ub, e->ty) : (i64)wrap((u64)(a % b), e->ty);
      return true;
    case T_AMP: v = (i64)wrap(ua & ub, e->ty); return true;
    case T_PIPE: v = (i64)wrap(ua | ub, e->ty); return true;
    case T_CARET: v = (i64)wrap(ua ^ ub, e->ty); return true;
    case T_SHL: v = (i64)wrap(ua << (ub & 63), e->ty); return true;
    case T_SHR: v = uns ? (i64)wrap(ua >> (ub & 63), e->ty) : (i64)wrap((u64)(a >> (ub & 63)), e->ty); return true;
    case T_EQ: v = a == b; return true;
    case T_NE: v = a != b; return true;
    case T_LT: v = uns ? (ua < ub) : (a < b); return true;
    case T_LE: v = uns ? (ua <= ub) : (a <= b); return true;
    case T_GT: v = uns ? (ua > ub) : (a > b); return true;
    case T_GE: v = uns ? (ua >= ub) : (a >= b); return true;
    default: return false;
    }
  }
  case EK::If: {
    if (!e->st || e->st->k != SK::If)
      return false;
    i64 c = 0;
    if (!evalConstExpr(e->st->e, env, c))
      return false;
    Stmt* br = c ? e->st->then_ : e->st->else_;
    if (!br || br->k != SK::Expr || !br->e)
      return false;
    return evalConstExpr(br->e, env, v);
  }
  case EK::Block: {
    if (!e->st || e->st->k != SK::Block || !e->st->body.n)
      return false;
    u32 n = e->st->body.n;
    for (u32 i = 0; i + 1 < n; i++) {
      i64 dummy = 0;
      bool hasRet = false;
      if (evalConstStmt(e->st->body[i], env, dummy, hasRet) == EvalFlow::Fail)
        return false;
    }
    Stmt* last = e->st->body[n - 1];
    return last->k == SK::Expr && last->e && evalConstExpr(last->e, env, v);
  }
  case EK::Call: {
    Func* fn_ = e->fn ? e->fn : (e->a && e->a->k == EK::Name ? e->a->fn : nullptr);
    if (e->builtin || !fn_ || !fn_->body || env.depth >= 64)
      return false;
    if (fn_->params.n != e->args.n)
      return false;
    Vec<i64> avals;
    for (u32 i = 0; i < e->args.n; i++) {
      i64 av = 0;
      Type* pt = fn_->params[i].var->ty->plain();
      if (!evalConstExpr(e->args[i], env, av)) {
        if ((pt->kind == Type::Struct && pt->sd->fields.n == 0) ||
            (i == 0 && pt->kind == Type::Ptr && pt->elem && pt->elem->plain()->kind == Type::Struct &&
             pt->elem->plain()->sd->fields.n == 0 && e->args[0]->k != EK::Call))
          av = 0;
        else
          return false;
      }
      avals.push(av);
    }
    u32 mark = env.vars.n;
    for (u32 i = 0; i < fn_->params.n; i++)
      env.vars.push(makePair(fn_->params[i].var, avals[i]));
    env.depth++;
    i64 rv_ = 0;
    bool hasRet = false;
    EvalFlow fl = evalConstStmt(fn_->body, env, rv_, hasRet);
    env.depth--;
    env.vars.n = mark;
    if (fl == EvalFlow::Return && hasRet) {
      v = rv_;
      return true;
    }
    if (fl == EvalFlow::Next || (fl == EvalFlow::Return && !hasRet)) {
      v = 0;
      return fn_->ty->elem->plain()->kind == Type::Void;
    }
    return false;
  }
  default: return false;
  }
}

bool CParser::evalInt(Expr* e, i64& v) {
  switch (e->k) {
  case EK::Int:
  case EK::Bool: v = (i64)e->ival; return true;
  case EK::Null: v = 0; return true;
  case EK::Index: {
    Expr* base = e->a;
    while (base && (base->k == EK::AddrOf || base->k == EK::Cast))
      base = base->a;
    if (base && base->k == EK::Str) {
      i64 idx = 0;
      if (evalInt(e->b, idx) && idx >= 0) {
        std::string_view sv = strtab.str(base->sym);
        if ((u64)idx <= sv.size()) {
          u8 ch = (u64)idx < sv.size() ? (u8)sv[(size_t)idx] : 0;
          v = (e->ty && e->ty->plain()->sign) ? (i64)(i8)ch : (i64)ch;
          return true;
        }
      }
    }
    return false;
  }
  case EK::Name:
    if (e->var && e->var->value && e->var->value->k == EK::Int) {
      v = (i64)e->var->value->ival;
      return true;
    }
    return false;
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
  case EK::Call:
  case EK::Block: {
    ConstEnv env;
    return evalConstExpr(e, env, v);
  }
  default: return false;
  }
}

bool CParser::cxxEvalConstCore(Func* f, const Vec<Expr*>* args, const Expr* topExpr, i64& out) const {
  if (f && (!f->body || !args || f->params.n != args->n))
    return false;
  struct CVal {
    i64 i = 0;
    const Expr* arr = nullptr;
    i64 off = 0;
    i32 obj = -1;
    bool valid = true;
  };
  struct State {
    Vec<Pair<u32, Pair<u64, CVal>>> fields;
    u32 nextObj = 1;
    u32 steps = 0;
    u32 callDepth = 0;
    i32 newObj() { return (i32)nextObj++; }
    void setField(u32 obj, u64 off, CVal v) {
      for (u32 i = 0; i < fields.n; i++)
        if (fields[i].first == obj && fields[i].second.first == off) {
          fields[i].second.second = v;
          return;
        }
      fields.push(makePair(obj, makePair(off, v)));
    }
    CVal getField(u32 obj, u64 off) const {
      for (u32 i = 0; i < fields.n; i++)
        if (fields[i].first == obj && fields[i].second.first == off)
          return fields[i].second.second;
      return CVal{};
    }
  };
  struct Frame {
    Vec<Pair<Var*, CVal>> env;
    u8 flow = 0;  // 0=normal, 1=return, 2=break, 3=continue
    CVal ret;
    i32 sretObj = -1;
  };
  State st;
  auto getVar = [](Frame& fr, Var* v, CVal& val) -> bool {
    for (u32 i = fr.env.n; i-- > 0;)
      if (fr.env[i].first == v) {
        if (!fr.env[i].second.valid)
          return false;
        val = fr.env[i].second;
        return true;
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
  auto setVar = [](Frame& fr, Var* v, CVal val) -> bool {
    for (u32 i = fr.env.n; i-- > 0;)
      if (fr.env[i].first == v) {
        fr.env[i].second = val;
        return true;
      }
    return false;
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
    switch (e->k) {
    case EK::Int:
    case EK::Bool: val = CVal{(i64)e->ival, nullptr, 0}; return true;
    case EK::Null: val = CVal{0, nullptr, 0}; return true;
    case EK::Str:
    case EK::ArrayLit: val = CVal{0, e, 0}; return true;
    case EK::Name: return getVar(fr, e->var, val);
    case EK::AddrOf:
      if (e->a && (e->a->k == EK::Str || e->a->k == EK::ArrayLit)) {
        val = CVal{0, e->a, 0};
        return true;
      }
      if (e->a && e->a->k == EK::Name) {
        if (!getVar(fr, e->a->var, val))
          return false;
        if (!val.arr && val.obj < 0) {
          i32 oid = st.newObj();
          st.setField((u32)oid, 0, val);
          val = CVal{0, nullptr, 0, oid};
        }
        return true;
      }
      if (e->a && e->a->k == EK::Index) {
        CVal b, idx;
        if (!selfE(selfE, selfS, fr, e->a->a, b) || !selfE(selfE, selfS, fr, e->a->b, idx))
          return false;
        val = CVal{0, b.arr, b.off + idx.i, b.obj};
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
        return true;
      }
      return readElem(p.arr, p.off, e->ty->plain(), val);
    }
    case EK::Index: {
      CVal b, idx;
      if (!selfE(selfE, selfS, fr, e->a, b) || !selfE(selfE, selfS, fr, e->b, idx))
        return false;
      return readElem(b.arr, b.off + idx.i, e->ty->plain(), val);
    }
    case EK::Field: {
      CVal b;
      if (!selfE(selfE, selfS, fr, e->a, b))
        return false;
      if (b.obj >= 0) {
        val = st.getField((u32)b.obj, (u64)(b.off + (i64)e->ival));
        return true;
      }
      if (!b.arr || b.arr->k != EK::StructLit)
        return false;
      Type* st_ = e->a->ty->plain();
      if (st_->kind == Type::Ptr)
        st_ = st_->elem->plain();
      if (st_->kind != Type::Struct)
        return false;
      const StructDecl* sd = st_->sd;
      for (u32 fi = 0; fi < sd->fields.n && fi < b.arr->args.n; fi++)
        if (sd->fields[fi].off == e->ival)
          return selfE(selfE, selfS, fr, b.arr->args[fi], val);
      return false;
    }
    case EK::Call: {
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
        if (a0.arr->k == EK::Str) {
          i64 len = (i64)strtab.len(a0.arr->sym) - a0.off;
          val = CVal{len >= 0 ? len : 0, nullptr, 0};
          return true;
        }
        if (a0.arr->k == EK::ArrayLit) {
          i64 len = 0;
          for (u32 wi = (u32)(a0.off >= 0 ? a0.off : 0); wi < a0.arr->args.n; wi++, len++)
            if (a0.arr->args[wi]->k == EK::Int && a0.arr->args[wi]->ival == 0)
              break;
          val = CVal{len, nullptr, 0};
          return true;
        }
        return false;
      }
      if (!e->fn || !e->fn->body || e->fn->params.n != e->args.n || st.callDepth >= 64)
        return false;
      Frame child;
      if (e->ty->plain()->kind == Type::Struct)
        child.sretObj = st.newObj();
      for (u32 i = 0; i < e->args.n; i++) {
        CVal av;
        if (!selfE(selfE, selfS, fr, e->args[i], av))
          av.valid = false;
        child.env.push(makePair(e->fn->params[i].var, av));
      }
      st.callDepth++;
      bool ok = selfS(selfS, selfE, child, e->fn->body, nullptr);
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
        if (!a.i) {
          val = CVal{0, nullptr, 0};
          return true;
        }
        CVal b;
        if (!selfE(selfE, selfS, fr, e->b, b))
          return false;
        val = CVal{b.i != 0 ? 1 : 0, nullptr, 0};
        return true;
      }
      if (e->op == T_OROR) {
        if (a.i) {
          val = CVal{1, nullptr, 0};
          return true;
        }
        CVal b;
        if (!selfE(selfE, selfS, fr, e->b, b))
          return false;
        val = CVal{b.i != 0 ? 1 : 0, nullptr, 0};
        return true;
      }
      CVal b;
      if (!selfE(selfE, selfS, fr, e->b, b))
        return false;
      Type* at = e->a->ty->plain();
      Type* ty = e->ty->plain();
      bool sg = at->sign;
      u64 ua = (u64)a.i, ub = (u64)b.i, r = 0;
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
    case SK::Defer: return true;
    case SK::Assign: {
      if (!s->lhs)
        return false;
      CVal b;
      if (!selfE(selfE, selfS, fr, s->e, b))
        return false;
      if (s->lhs->k == EK::Name)
        return setVar(fr, s->lhs->var, b);
      if (s->lhs->k == EK::Field) {
        CVal base;
        if (!selfE(selfE, selfS, fr, s->lhs->a, base) || base.obj < 0)
          return false;
        st.setField((u32)base.obj, (u64)(base.off + (i64)s->lhs->ival), b);
        return true;
      }
      return false;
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
      } else if (s->var && s->var->ty->plain()->kind == Type::Struct) {
        v.obj = st.newObj();
      }
      fr.env.push(makePair(s->var, v));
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
      if (s->e && !selfE(selfE, selfS, fr, s->e, v))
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
      if (!tailOut && s->tail)
        take = !take;  // C++23 if [!] consteval: invert runtime condition for constexpr eval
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
      if (!evalE(evalE, evalS, fr, (*args)[i], av))
        av.valid = false;
      fr.env.push(makePair(f->params[i].var, av));
    }
    if (!evalS(evalS, evalE, fr, f->body, nullptr) || fr.flow != 1)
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
