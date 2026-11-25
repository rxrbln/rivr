// rivr - recursive descent parser
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "ast.h"

struct Parser {
  Vec<Token>& t;
  Module& m;
  Arena& A;
  u32 i = 0;

  Parser(Vec<Token>& toks, Module& mod) : t(toks), m(mod), A(mod.A) {}

  Token& cur() { return t[i]; }
  bool is(Tok k) { return t[i].k == k; }
  bool accept(Tok k) { if (is(k)) { i++; return true; } return false; }
  Token& expect(Tok k) {
    if (!is(k)) errorAt(cur().loc, "expected '%s', found '%s'", tokName(k), tokName(cur().k));
    return t[i++];
  }
  Expr* mk(EK k, Loc l) { Expr* e = A.make<Expr>(); e->k = k; e->loc = l; return e; }
  Stmt* mks(SK k, Loc l) { Stmt* s = A.make<Stmt>(); s->k = k; s->loc = l; return s; }

  TypeExpr* type() {
    TypeExpr* te = A.make<TypeExpr>();
    te->loc = cur().loc;
    if (accept(T_STAR)) {
      te->k = TypeExpr::Ptr;
      te->elem = type();
    } else if (accept(T_LBRACK)) {
      te->k = TypeExpr::Array;
      te->elem = type();
      expect(T_SEMI);
      te->len = expect(T_INT).ival;
      expect(T_RBRACK);
    } else {
      te->name = expect(T_IDENT).sym;
    }
    return te;
  }

  static int prec(Tok k) {
    switch (k) {
    case T_OROR: return 1;
    case T_ANDAND: return 2;
    case T_EQ: case T_NE: case T_LT: case T_LE: case T_GT: case T_GE: return 3;
    case T_PIPE: return 4;
    case T_CARET: return 5;
    case T_AMP: return 6;
    case T_SHL: case T_SHR: return 7;
    case T_PLUS: case T_MINUS: return 8;
    case T_STAR: case T_SLASH: case T_PERCENT: return 9;
    default: return 0;
    }
  }

  Expr* expr() { return binary(1); }

  Expr* binary(int minp) {
    Expr* l = castExpr();
    for (;;) {
      Tok op = cur().k;
      int p = prec(op);
      if (!p || p < minp) return l;
      Loc lc = cur().loc;
      i++;
      Expr* r = binary(p + 1);
      if (p == 3 && prec(cur().k) == 3) errorAt(cur().loc, "comparison operators cannot be chained");
      Expr* e = mk(EK::Binary, lc);
      e->op = op; e->a = l; e->b = r;
      l = e;
    }
  }

  Expr* castExpr() {
    Expr* e = unary();
    while (is(T_AS)) {
      Expr* c = mk(EK::Cast, cur().loc);
      i++;
      c->a = e;
      c->te = type();
      e = c;
    }
    return e;
  }

  Expr* unary() {
    Loc l = cur().loc;
    Tok k = cur().k;
    if (k == T_MINUS || k == T_BANG || k == T_TILDE) {
      i++;
      Expr* a = unary();
      if (k == T_MINUS && a->k == EK::Int && !a->neg) { a->neg = true; a->loc = l; return a; }
      Expr* e = mk(EK::Unary, l);
      e->op = k; e->a = a;
      return e;
    }
    if (accept(T_STAR)) { Expr* e = mk(EK::Deref, l); e->a = unary(); return e; }
    if (accept(T_AMP)) { Expr* e = mk(EK::AddrOf, l); e->a = unary(); return e; }
    return postfix(primary());
  }

  Expr* postfix(Expr* e) {
    for (;;) {
      if (is(T_LBRACK)) {
        Expr* x = mk(EK::Index, cur().loc);
        i++;
        x->a = e;
        x->b = expr();
        expect(T_RBRACK);
        e = x;
      } else if (is(T_LPAREN) && e->k == EK::Name) {
        i++;
        e->k = EK::Call;
        Vec<Expr*> args;
        if (!is(T_RPAREN)) {
          do args.push(expr()); while (accept(T_COMMA));
        }
        expect(T_RPAREN);
        e->args = A.slice(args);
      } else {
        return e;
      }
    }
  }

  Expr* primary() {
    Token& tk = cur();
    Loc l = tk.loc;
    switch (tk.k) {
    case T_INT: { i++; Expr* e = mk(EK::Int, l); e->ival = tk.ival; return e; }
    case T_STR: { i++; Expr* e = mk(EK::Str, l); e->sym = tk.sym; return e; }
    case T_TRUE: case T_FALSE: { i++; Expr* e = mk(EK::Bool, l); e->ival = tk.k == T_TRUE; return e; }
    case T_IDENT: { i++; Expr* e = mk(EK::Name, l); e->sym = tk.sym; return e; }
    case T_LPAREN: { i++; Expr* e = expr(); expect(T_RPAREN); return e; }
    default: errorAt(l, "expected expression, found '%s'", tokName(tk.k));
    }
  }

  Stmt* block() {
    Stmt* s = mks(SK::Block, cur().loc);
    expect(T_LBRACE);
    Vec<Stmt*> body;
    while (!is(T_RBRACE)) {
      if (is(T_EOF)) errorAt(cur().loc, "unexpected end of file, expected '}'");
      body.push(stmt());
    }
    i++;
    s->body = A.slice(body);
    return s;
  }

  // binary operators that cannot start a statement
  static bool continuesExpr(Tok k) {
    switch (k) {
    case T_PLUS: case T_SLASH: case T_PERCENT: case T_PIPE: case T_CARET: case T_SHL: case T_SHR:
    case T_EQ: case T_NE: case T_LT: case T_LE: case T_GT: case T_GE: case T_ANDAND: case T_OROR:
    case T_AS:
      return true;
    default: return false;
    }
  }

  // a parenthesized condition may be followed by a single statement, an
  // unparenthesized one needs a block
  Expr* cond() {
    if (is(T_LPAREN)) {
      u32 j = i, depth = 0;
      for (; j < t.n && t[j].k != T_EOF; j++) {
        if (t[j].k == T_LPAREN) depth++;
        else if (t[j].k == T_RPAREN && !--depth) break;
      }
      if (j + 1 < t.n && t[j].k == T_RPAREN && !continuesExpr(t[j + 1].k)) {
        i++;
        Expr* e = expr();
        expect(T_RPAREN);
        return e;
      }
    }
    Expr* e = expr();
    if (!is(T_LBRACE)) errorAt(cur().loc, "expected '{' after condition, or put the condition in parentheses");
    return e;
  }

  // block or single statement, the latter gets its own scope
  Stmt* body() {
    if (is(T_LBRACE)) return block();
    Stmt* b = mks(SK::Block, cur().loc);
    Vec<Stmt*> one;
    one.push(stmt());
    b->body = A.slice(one);
    return b;
  }

  Stmt* ifStmt() {
    Stmt* s = mks(SK::If, cur().loc);
    expect(T_IF);
    s->e = cond();
    s->then_ = body();
    if (accept(T_ELSE)) s->else_ = body();
    return s;
  }

  static Tok compoundOp(Tok k) {
    switch (k) {
    case T_PLUSEQ: return T_PLUS;
    case T_MINUSEQ: return T_MINUS;
    case T_STAREQ: return T_STAR;
    case T_SLASHEQ: return T_SLASH;
    case T_PERCENTEQ: return T_PERCENT;
    case T_AMPEQ: return T_AMP;
    case T_PIPEEQ: return T_PIPE;
    case T_CARETEQ: return T_CARET;
    case T_SHLEQ: return T_SHL;
    case T_SHREQ: return T_SHR;
    default: return T_EOF;
    }
  }

  // skip over a type without diagnostics, false if it is not one
  bool skipType() {
    if (accept(T_STAR)) return skipType();
    if (accept(T_LBRACK))
      return skipType() && accept(T_SEMI) && accept(T_INT) && accept(T_RBRACK);
    return accept(T_IDENT);
  }

  // C-like declaration: a type followed by a name and '=' or ';'
  bool startsDecl() {
    Tok k = cur().k;
    if (k != T_IDENT && k != T_STAR && k != T_LBRACK) return false;
    u32 save = i;
    bool ok = skipType() && is(T_IDENT) && (t[i + 1].k == T_ASSIGN || t[i + 1].k == T_SEMI);
    i = save;
    return ok;
  }

  // [const] (type | auto) name [= expr];
  Stmt* decl() {
    Stmt* s = mks(SK::Let, cur().loc);
    s->mut = !accept(T_CONST);
    if (!accept(T_AUTO)) s->te = type();
    s->loc = cur().loc;
    s->name = expect(T_IDENT).sym;
    if (accept(T_ASSIGN)) s->e = expr();
    expect(T_SEMI);
    return s;
  }

  Stmt* stmt() {
    Loc l = cur().loc;
    switch (cur().k) {
    case T_LBRACE: return block();
    case T_IF: return ifStmt();
    case T_WHILE: {
      Stmt* s = mks(SK::While, l);
      i++;
      s->e = cond();
      s->then_ = body();
      return s;
    }
    case T_RETURN: {
      Stmt* s = mks(SK::Return, l);
      i++;
      if (!is(T_SEMI)) s->e = expr();
      expect(T_SEMI);
      return s;
    }
    case T_BREAK: case T_CONTINUE: {
      Stmt* s = mks(cur().k == T_BREAK ? SK::Break : SK::Continue, l);
      i++;
      expect(T_SEMI);
      return s;
    }
    case T_CONST: case T_AUTO: return decl();
    default: {
      if (startsDecl()) return decl();
      Expr* e = expr();
      Stmt* s;
      Tok op = compoundOp(cur().k);
      if (is(T_ASSIGN) || op != T_EOF) {
        s = mks(SK::Assign, cur().loc);
        i++;
        s->op = op;
        s->lhs = e;
        s->e = expr();
      } else {
        s = mks(SK::Expr, l);
        s->e = e;
      }
      expect(T_SEMI);
      return s;
    }
    }
  }

  Func* func() {
    Func* f = A.make<Func>();
    f->loc = cur().loc;
    expect(T_FN);
    // no return type when the name is directly followed by '('
    if (!(is(T_IDENT) && t[i + 1].k == T_LPAREN)) f->retTe = type();
    f->name = expect(T_IDENT).sym;
    expect(T_LPAREN);
    Vec<Param> ps;
    if (!is(T_RPAREN)) {
      do {
        Param p{};
        p.mut = !accept(T_CONST);
        p.te = type();
        p.loc = cur().loc;
        p.name = expect(T_IDENT).sym;
        ps.push(p);
      } while (accept(T_COMMA));
    }
    expect(T_RPAREN);
    f->params = A.slice(ps);
    f->body = body();
    return f;
  }

  void run() {
    while (!is(T_EOF)) {
      if (!is(T_FN)) errorAt(cur().loc, "expected 'fn', found '%s'", tokName(cur().k));
      Func* f = func();
      f->index = m.funcs.n;
      m.funcs.push(f);
    }
  }
};

void parseTokens(Vec<Token>& toks, Module& m) {
  Parser p(toks, m);
  p.run();
}
