// rivr - constant expressions of a front end, run on their IR
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "ast.h"
#include "comp/ir.h"

struct ConstHooks {
  virtual Expr* value(Var* v) = 0;   // the literal of a constant object, or null
  virtual void use(Func* f) = 0;     // into the module's list
  virtual void define(Func* f) = 0;  // the body of a function that waits for its definition
};
// a constant's bytes, with the addresses in them
struct ConstData {
  struct Ref {
    u64 off;
    Func* fn;
    Var* var;  // without either: the string sym
    Sym sym;
    i64 addend;
  };
  Vec<u8> data;
  Vec<Ref> refs;
};
struct ConstEval {
  // runs f, which only writes the variable to; where: is it in a manifestly
  // constant-evaluated context ([expr.const])
  virtual bool run(Func& f, Var& to, bool where, u32 steps, ConstData& out) = 0;
};
ConstEval* newConstEval(Module& m, const Target& T, ConstHooks& hooks);
