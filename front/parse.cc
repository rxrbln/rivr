// rivr - recursive descent parser
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "ast.h"

struct Parser {
  Vec<Token>& t;
  Module& m;
  Arena& A;
  u32 i = 0;
  bool panic = false;  // after an error, until resynchronized
  u32 stmtStart = 0;   // first token of the statement being parsed
  Tok tailEnd = T_EOF;  // the next statement may give a value without ';' before this

  Parser(Vec<Token>& toks, Module& mod) : t(toks), m(mod), A(mod.A) {}

  Token& cur() { return t[i]; }
  Token& at(u32 k) { return t[k < t.n ? k : t.n - 1]; }
  bool is(Tok k) { return t[i].k == k; }
  bool accept(Tok k) { if (is(k)) { i++; return true; } return false; }

  // in a statement the lexer already complained about, errors are follow-ons
  bool lexBad() {
    for (u32 k = stmtStart; k <= i && k < t.n; k++)
      if (t[k].bad) return true;
    return false;
  }
  void err(Loc l, const char* fmt, ...) __attribute__((format(printf, 3, 4))) {
    if (!panic && !lexBad()) {
      va_list ap;
      va_start(ap, fmt);
      verrorAt(l, fmt, ap);
      va_end(ap);
    }
    panic = true;
  }
  const char* desc(Token& tk) {
    static char buf[96];
    switch (tk.k) {
    case T_IDENT: snprintf(buf, sizeof buf, "identifier '%s'", S(tk.sym)); break;
    case T_INT: snprintf(buf, sizeof buf, "integer literal"); break;
    case T_FLOAT: snprintf(buf, sizeof buf, "floating-point literal"); break;
    case T_STR: snprintf(buf, sizeof buf, "string literal"); break;
    case T_EOF: snprintf(buf, sizeof buf, "end of file"); break;
    default: snprintf(buf, sizeof buf, "'%s'", tokName(tk.k));
    }
    return buf;
  }
  // a missing token is reported but not consumed; closing tokens are
  // expected right after the previous token
  Token& expect(Tok k) {
    if (is(k)) return t[i++];
    Loc l = cur().loc;
    if (i && (k == T_SEMI || k == T_RPAREN || k == T_RBRACK)) {
      Token& p = at(i - 1);
      l = p.loc;
      l.col += p.len;
    }
    err(l, "expected '%s', found %s", tokName(k), desc(cur()));
    return cur();
  }

  // skip to the end of the current statement: past ';' or before '}'
  void sync() {
    if (i && (at(i - 1).k == T_SEMI || at(i - 1).k == T_RBRACE)) return;
    u32 depth = 0;
    while (!is(T_EOF)) {
      Tok k = cur().k;
      if (k == T_LBRACE) depth++;
      else if (k == T_RBRACE) { if (!depth) return; depth--; }
      i++;
      if ((k == T_SEMI && !depth) || (k == T_RBRACE && !depth)) return;
    }
  }
  Expr* mk(EK k, Loc l) { Expr* e = A.make<Expr>(); e->k = k; e->loc = l; return e; }
  Stmt* mks(SK k, Loc l) { Stmt* s = A.make<Stmt>(); s->k = k; s->loc = l; return s; }

  TypeExpr* type() {
    TypeExpr* te = A.make<TypeExpr>();
    te->loc = cur().loc;
    if (accept(T_STAR)) {
      te->k = TypeExpr::Ptr;
      te->elem = type();
    } else if (accept(T_VOLATILE)) {
      te->k = TypeExpr::Volatile;
      te->elem = type();
    } else if (accept(T_FN)) {
      // fn R(A, B): a function's address, R absent for none; fn (R, S)(A)
      // with several results
      te->k = TypeExpr::Fn;
      if (!is(T_LPAREN)) te->elem = type();
      else if (resultList()) {
        Loc l = cur().loc;
        i++;
        Vec<TypeExpr*> rs;
        do rs.push(type()); while (accept(T_COMMA));
        expect(T_RPAREN);
        te->elem = A.make<TypeExpr>();
        te->elem->k = TypeExpr::Multi;
        te->elem->loc = l;
        te->elem->params = A.slice(rs);
      }
      expect(T_LPAREN);
      Vec<TypeExpr*> ps;
      if (!is(T_RPAREN))
        do ps.push(type()); while (accept(T_COMMA));
      expect(T_RPAREN);
      te->params = A.slice(ps);
    } else if (accept(T_LBRACK)) {
      te->k = TypeExpr::Array;
      te->elem = type();
      expect(T_SEMI);
      te->lenExpr = expr();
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
    case T_SHL: case T_SHR: case T_ROTL: case T_ROTR: return 7;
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
      if (p == 3 && prec(cur().k) == 3) err(cur().loc, "comparison operators cannot be chained");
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
      if (k == T_MINUS && (a->k == EK::Int || a->k == EK::Float) && !a->neg) { a->neg = true; a->loc = l; return a; }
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
      } else if (is(T_DOT)) {
        Expr* x = mk(EK::Field, cur().loc);
        i++;
        x->a = e;
        x->sym = expect(T_IDENT).sym;
        e = x;
      } else if (is(T_LPAREN)) {
        // a name calls a function or a function value; other callees are a
        Expr* x = e;
        if (e->k != EK::Name) { x = mk(EK::Call, cur().loc); x->a = e; }
        i++;
        x->k = EK::Call;
        Vec<Expr*> args;
        if (!is(T_RPAREN)) {
          do args.push(expr()); while (accept(T_COMMA));
        }
        expect(T_RPAREN);
        x->args = A.slice(args);
        e = x;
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
    case T_FLOAT: { i++; Expr* e = mk(EK::Float, l); e->sym = tk.sym; return e; }
    case T_STR: { i++; Expr* e = mk(EK::Str, l); e->sym = tk.sym; return e; }
    case T_TRUE: case T_FALSE: { i++; Expr* e = mk(EK::Bool, l); e->ival = tk.k == T_TRUE; return e; }
    case T_NULL: i++; return mk(EK::Null, l);
    case T_IDENT: { i++; Expr* e = mk(EK::Name, l); e->sym = tk.sym; return e; }
    case T_LPAREN: { i++; Expr* e = expr(); expect(T_RPAREN); return e; }
    case T_LBRACE: { Expr* e = mk(EK::Block, l); e->st = block(); return e; }
    case T_LBRACK: {
      i++;
      Expr* e = mk(EK::ArrayLit, l);
      Vec<Expr*> el;
      while (!is(T_RBRACK) && !is(T_EOF)) {
        el.push(expr());
        if (!accept(T_COMMA)) break;
      }
      expect(T_RBRACK);
      e->args = A.slice(el);
      return e;
    }
    case T_IF: { Expr* e = mk(EK::If, l); e->st = ifExpr(); return e; }
    case T_SIZEOF: case T_ALIGNOF: {
      i++;
      Expr* e = mk(EK::SizeOf, l);
      e->op = tk.k;
      expect(T_LPAREN);
      e->te = type();
      expect(T_RPAREN);
      return e;
    }
    default:
      err(l, "expected expression, found %s", desc(tk));
      return mk(EK::Int, l);
    }
  }

  // statement with error recovery, always makes progress
  Stmt* stmtRecover() {
    u32 before = i, outer = stmtStart;
    stmtStart = i;
    Stmt* s = stmt();
    stmtStart = outer;
    if (panic) {
      sync();
      if (i == before && !is(T_RBRACE) && !is(T_EOF)) i++;
      panic = false;
    }
    return s;
  }

  Stmt* block() {
    Stmt* s = mks(SK::Block, cur().loc);
    expect(T_LBRACE);
    Vec<Stmt*> body;
    while (!is(T_RBRACE)) {
      if (is(T_EOF)) { err(cur().loc, "unexpected end of file, expected '}'"); break; }
      tailEnd = T_RBRACE;
      body.push(stmtRecover());
    }
    s->end = cur().loc;
    accept(T_RBRACE);
    s->body = A.slice(body);
    s->tail = body.n && valued(body.back());
    return s;
  }

  // the statement can give the value of its block
  static bool valued(Stmt* s) {
    switch (s->k) {
    case SK::Expr: case SK::Block: return s->tail;
    case SK::If: return s->then_->tail;
    default: return false;
    }
  }

  // binary operators that cannot start a statement
  static bool continuesExpr(Tok k) {
    switch (k) {
    case T_PLUS: case T_SLASH: case T_PERCENT: case T_PIPE: case T_CARET: case T_SHL: case T_SHR:
    case T_ROTL: case T_ROTR:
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
    if (!is(T_LBRACE)) err(cur().loc, "expected '{' after condition, or put the condition in parentheses");
    return e;
  }

  Stmt* wrap(Stmt* one) {
    Stmt* b = mks(SK::Block, one->loc);
    Vec<Stmt*> v;
    v.push(one);
    b->body = A.slice(v);
    b->tail = valued(one);
    return b;
  }

  // block or single statement, the latter gets its own scope; a single
  // expression followed by end gives the value without ';'
  Stmt* body(Tok end = T_EOF) {
    if (is(T_LBRACE)) return block();
    tailEnd = end;
    return wrap(stmt());
  }

  Stmt* ifStmt(Tok end) {
    Stmt* s = mks(SK::If, cur().loc);
    expect(T_IF);
    s->e = cond();
    s->then_ = body(T_ELSE);
    if (accept(T_ELSE)) s->else_ = body(end);
    return s;
  }

  // if as a value: each branch is a block or a single expression
  Stmt* exprBody() {
    if (is(T_LBRACE)) return block();
    Stmt* s = mks(SK::Expr, cur().loc);
    s->e = expr();
    s->tail = true;
    return wrap(s);
  }
  Stmt* ifExpr() {
    Stmt* s = mks(SK::If, cur().loc);
    expect(T_IF);
    s->e = cond();
    s->then_ = exprBody();
    if (accept(T_ELSE)) s->else_ = exprBody();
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
    case T_ROTLEQ: return T_ROTL;
    case T_ROTREQ: return T_ROTR;
    default: return T_EOF;
    }
  }

  // at '(' of fn (R, S)(A): the parentheses are followed by another '('
  bool resultList() {
    u32 j = i, depth = 0;
    for (;; j++) {
      Tok k = at(j).k;
      if (k == T_EOF || k == T_SEMI || k == T_LBRACE) return false;
      if (k == T_LPAREN) depth++;
      else if (k == T_RPAREN && !--depth) break;
    }
    return at(j + 1).k == T_LPAREN;
  }
  // the result type of a function, a list of several separated by ','
  TypeExpr* resultType() {
    TypeExpr* r = type();
    if (!is(T_COMMA)) return r;
    TypeExpr* te = A.make<TypeExpr>();
    te->k = TypeExpr::Multi;
    te->loc = r->loc;
    Vec<TypeExpr*> rs;
    rs.push(r);
    while (accept(T_COMMA)) rs.push(type());
    te->params = A.slice(rs);
    return te;
  }

  // skip over a type without diagnostics, false if it is not one
  bool skipType() {
    if (accept(T_STAR) || accept(T_VOLATILE)) return skipType();
    if (accept(T_FN)) {
      if (is(T_LPAREN) && resultList()) {
        i++;
        do if (!skipType()) return false; while (accept(T_COMMA));
        if (!accept(T_RPAREN)) return false;
      } else if (!is(T_LPAREN) && !skipType()) return false;
      if (!accept(T_LPAREN)) return false;
      if (accept(T_RPAREN)) return true;
      do if (!skipType()) return false; while (accept(T_COMMA));
      return accept(T_RPAREN);
    }
    if (accept(T_LBRACK)) {
      if (!skipType() || !accept(T_SEMI)) return false;
      // the length: tokens up to the matching ']'
      for (u32 depth = 0;; i++) {
        Tok k = cur().k;
        if (k == T_EOF || k == T_SEMI || k == T_LBRACE || k == T_RBRACE) return false;
        if (k == T_LBRACK || k == T_LPAREN) depth++;
        else if (k == T_RPAREN && !depth--) return false;
        else if (k == T_RBRACK && !depth--) { i++; return true; }
      }
    }
    return accept(T_IDENT);
  }

  // C-like declaration: a type followed by a name and '=' or ';'
  bool startsDecl() {
    Tok k = cur().k;
    if (k != T_IDENT && k != T_STAR && k != T_LBRACK && k != T_VOLATILE && k != T_FN) return false;
    u32 save = i;
    bool ok = skipType() && is(T_IDENT) && (at(i + 1).k == T_ASSIGN || at(i + 1).k == T_SEMI || at(i + 1).k == T_LPAREN || at(i + 1).k == T_COMMA);
    i = save;
    return ok;
  }

  // [const] (type | auto) name [= expr];, or several from a call:
  // [const] [type | auto] name, ... = call; (a name alone takes its result's
  // type, '_' discards it)
  Stmt* decl() {
    Stmt* s = mks(SK::Let, cur().loc);
    s->mut = !accept(T_CONST);
    if (!accept(T_AUTO)) s->te = type();
    s->loc = cur().loc;
    s->name = expect(T_IDENT).sym;
    if (is(T_COMMA)) {
      Stmt* all = mks(SK::Let, s->loc);
      Vec<Stmt*> vs;
      vs.push(s);
      while (accept(T_COMMA)) {
        Stmt* v = mks(SK::Let, cur().loc);
        v->mut = !accept(T_CONST);
        bool typed = !accept(T_AUTO) && !(is(T_IDENT) && (at(i + 1).k == T_COMMA || at(i + 1).k == T_ASSIGN));
        if (typed) v->te = type();
        v->loc = cur().loc;
        v->name = expect(T_IDENT).sym;
        vs.push(v);
      }
      all->body = A.slice(vs);
      expect(T_ASSIGN);
      all->e = expr();
      expect(T_SEMI);
      return all;
    }
    if (accept(T_ASSIGN)) s->e = expr();
    else if (accept(T_LPAREN)) {
      // T x(args): constructed
      s->ctor = true;
      Vec<Expr*> args;
      if (!is(T_RPAREN))
        do args.push(expr()); while (accept(T_COMMA));
      expect(T_RPAREN);
      s->cargs = A.slice(args);
    }
    expect(T_SEMI);
    return s;
  }

  Stmt* stmt() {
    Loc l = cur().loc;
    Tok end = tailEnd;
    tailEnd = T_EOF;
    switch (cur().k) {
    case T_LBRACE: return block();
    case T_IF: return ifStmt(end);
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
      // return a, b; of a function with several results
      if (is(T_COMMA)) {
        Vec<Expr*> vs;
        vs.push(s->e);
        while (accept(T_COMMA)) vs.push(expr());
        s->list = A.slice(vs);
        s->e = nullptr;
      }
      expect(T_SEMI);
      return s;
    }
    // switch e { case 1, 2: stmts  default: stmts }, no fallthrough
    case T_SWITCH: {
      Stmt* s = mks(SK::Switch, l);
      i++;
      s->e = cond();
      expect(T_LBRACE);
      Vec<Case> cs;
      while (!is(T_RBRACE) && !is(T_EOF) && !panic) {
        Case c;
        c.loc = cur().loc;
        if (!accept(T_DEFAULT)) {
          expect(T_CASE);
          Vec<Expr*> ls;
          do ls.push(expr()); while (accept(T_COMMA));
          c.labels = A.slice(ls);
        }
        expect(T_COLON);
        Stmt* b = mks(SK::Block, cur().loc);
        Vec<Stmt*> body;
        while (!is(T_CASE) && !is(T_DEFAULT) && !is(T_RBRACE) && !is(T_EOF) && !panic) body.push(stmtRecover());
        b->body = A.slice(body);
        b->end = cur().loc;
        c.body = b;
        cs.push(c);
      }
      s->end = cur().loc;
      expect(T_RBRACE);
      s->cases = A.slice(cs);
      return s;
    }
    case T_BREAK: case T_CONTINUE: {
      Stmt* s = mks(cur().k == T_BREAK ? SK::Break : SK::Continue, l);
      i++;
      if (is(T_IDENT)) s->name = t[i++].sym;
      expect(T_SEMI);
      return s;
    }
    case T_CONST: case T_AUTO: return decl();
    case T_FOR: return forStmt(l);
    case T_DEFER: {
      Stmt* s = mks(SK::Defer, l);
      i++;
      s->then_ = body();
      return s;
    }
    // name: a label of the loop that follows
    case T_IDENT:
      if (at(i + 1).k == T_COLON) {
        Sym name = cur().sym;
        i += 2;
        if (!is(T_WHILE) && !is(T_FOR)) { err(cur().loc, "a label must be followed by a loop, found %s", desc(cur())); return mks(SK::Block, l); }
        Stmt* s = stmt();
        (s->k == SK::Block ? s->body[s->body.n - 1] : s)->name = name;
        return s;
      }
      [[fallthrough]];
    default:
      if (startsDecl()) return decl();
      return simple(l, end, true);
    }
  }

  // an expression or assignment statement, ending with ';' when semi
  Stmt* simple(Loc l, Tok end, bool semi) {
    Expr* e = expr();
    Stmt* s;
    Tok op = compoundOp(cur().k);
    // a, b = call;: several targets of a call's results
    if (is(T_COMMA)) {
      s = mks(SK::Assign, cur().loc);
      Vec<Expr*> ts;
      ts.push(e);
      while (accept(T_COMMA)) ts.push(expr());
      s->list = A.slice(ts);
      s->loc = cur().loc;
      expect(T_ASSIGN);
      s->e = expr();
      if (semi) expect(T_SEMI);
      return s;
    }
    if (is(T_ASSIGN) || op != T_EOF) {
      s = mks(SK::Assign, cur().loc);
      i++;
      s->op = op;
      s->lhs = e;
      s->e = expr();
    } else {
      s = mks(SK::Expr, l);
      s->e = e;
      // an expression ending its block without ';' is the block's value
      if (end != T_EOF && is(end)) { s->tail = true; return s; }
    }
    if (semi) expect(T_SEMI);
    return s;
  }

  // for (init; cond; step) body: a block of init and a while with the step,
  // which continue runs too; a missing condition is true
  Stmt* forStmt(Loc l) {
    i++;
    expect(T_LPAREN);
    Stmt* b = mks(SK::Block, l);
    Vec<Stmt*> v;
    if (!accept(T_SEMI)) {
      Loc il = cur().loc;
      if (is(T_CONST) || is(T_AUTO) || startsDecl()) v.push(decl());
      else v.push(simple(il, T_EOF, true));
    }
    Stmt* w = mks(SK::While, l);
    if (is(T_SEMI)) { w->e = mk(EK::Bool, cur().loc); w->e->ival = 1; }
    else w->e = expr();
    expect(T_SEMI);
    if (!is(T_RPAREN)) w->else_ = simple(cur().loc, T_EOF, false);
    expect(T_RPAREN);
    w->then_ = body();
    v.push(w);
    b->body = A.slice(v);
    b->end = w->then_->end;
    return b;
  }

  Func* func() {
    Func* f = A.make<Func>();
    f->inlineHint = accept(T_INLINE);
    f->loc = cur().loc;
    expect(T_FN);
    // no return type when the name is directly followed by '('
    if (!(is(T_IDENT) && at(i + 1).k == T_LPAREN)) f->retTe = resultType();
    f->name = expect(T_IDENT).sym;
    params(f, nullptr);
    f->body = body();
    return f;
  }
  // (params) of f, after 'this' of a member function of d
  void params(Func* f, StructDecl* d) {
    expect(T_LPAREN);
    Vec<Param> ps;
    if (d) {
      Param p{};
      p.mut = false;
      p.loc = f->loc;
      p.name = strtab.intern("this");
      p.te = A.make<TypeExpr>();
      p.te->k = TypeExpr::Ptr;
      p.te->loc = f->loc;
      p.te->elem = A.make<TypeExpr>();
      p.te->elem->loc = f->loc;
      p.te->elem->name = d->name;
      ps.push(p);
    }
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
  }
  Sym memberSym(Sym s, const char* m, u32 n = ~0u) {
    std::string x = std::string(S(s)) + "." + m;
    if (n != ~0u) x += "." + std::to_string(n);
    return strtab.intern(x.c_str());
  }

  // struct Name { [private] type field; [private] [static] fn ...;
  // [private] Name(...) {...}; [private] ~Name() {...} }, union likewise:
  // members are public unless private; the member functions are functions
  // of the module, named Name.member
  StructDecl* structDecl() {
    StructDecl* d = A.make<StructDecl>();
    d->isUnion = accept(T_UNION);
    if (!d->isUnion) expect(T_STRUCT);
    d->loc = cur().loc;
    d->name = expect(T_IDENT).sym;
    // struct Derived : Base
    if (accept(T_COLON)) {
      d->baseLoc = cur().loc;
      d->baseName = expect(T_IDENT).sym;
    }
    expect(T_LBRACE);
    Vec<Field> fs;
    while (!is(T_RBRACE) && !is(T_EOF) && !panic) {
      if (is(T_PUB)) { err(cur().loc, "struct members are public, 'private' makes one private"); i++; }
      bool pub = !accept(T_PRIVATE);
      // a field of a function type is a type, a name and ';'
      u32 save = i;
      bool fnField = is(T_FN) && skipType() && is(T_IDENT) && at(i + 1).k == T_SEMI;
      i = save;
      if (!fnField && (is(T_STATIC) || is(T_VIRTUAL) || is(T_FN) || is(T_INLINE))) {
        bool virt = accept(T_VIRTUAL);
        bool st = !virt && accept(T_STATIC);
        Func* f = A.make<Func>();
        f->inlineHint = accept(T_INLINE);
        f->loc = cur().loc;
        expect(T_FN);
        if (!(is(T_IDENT) && at(i + 1).k == T_LPAREN)) f->retTe = resultType();
        f->mname = expect(T_IDENT).sym;
        f->name = memberSym(d->name, S(f->mname));
        params(f, st ? nullptr : d);
        f->isVirtual = virt;
        f->body = body();
        member(d, f, st ? MK_STATIC : MK_METHOD, pub);
        continue;
      }
      if (is(T_TILDE) || (is(T_IDENT) && cur().sym == d->name && at(i + 1).k == T_LPAREN)) {
        bool dtor = accept(T_TILDE);
        Func* f = A.make<Func>();
        f->loc = cur().loc;
        Token& n = expect(T_IDENT);
        if (n.k == T_IDENT && n.sym != d->name) err(n.loc, "a destructor is named after its struct, '~%s'", S(d->name));
        params(f, d);
        if (dtor && f->params.n > 1) err(f->loc, "a destructor takes no parameters");
        // Name(params) : Base(args) { ... }
        if (!dtor && accept(T_COLON)) {
          Token& b = expect(T_IDENT);
          if (b.k == T_IDENT && b.sym != d->baseName) err(b.loc, "'%s' is not the base of '%s'", S(b.sym), S(d->name));
          expect(T_LPAREN);
          Vec<Expr*> args;
          if (!is(T_RPAREN))
            do args.push(expr()); while (accept(T_COMMA));
          expect(T_RPAREN);
          f->baseCall = true;
          f->baseArgs = A.slice(args);
        }
        f->mname = d->name;
        f->name = dtor ? memberSym(d->name, (std::string("~") + S(d->name)).c_str()) : memberSym(d->name, S(d->name), f->params.n - 1);
        f->body = body();
        member(d, f, dtor ? MK_DTOR : MK_CTOR, pub);
        continue;
      }
      Field f;
      f.pub = pub;
      f.te = type();
      f.loc = cur().loc;
      f.name = expect(T_IDENT).sym;
      expect(T_SEMI);
      fs.push(f);
    }
    expect(T_RBRACE);
    d->fields = A.slice(fs);
    return d;
  }

  void member(StructDecl* d, Func* f, u8 kind, bool pub) {
    f->owner = d;
    f->member = kind;
    f->mpub = pub;
    f->index = m.funcs.n;
    m.funcs.push(f);
    d->funcs.push(f);
    if (kind == MK_DTOR) {
      if (d->dtor) err(f->loc, "'%s' has more than one destructor", S(d->name));
      d->dtor = f;
    }
  }

  // enum [base] Name { Item [= value], ... }
  EnumDecl* enumDecl() {
    EnumDecl* d = A.make<EnumDecl>();
    expect(T_ENUM);
    if (at(i + 1).k != T_LBRACE) d->base = type();
    d->loc = cur().loc;
    d->name = expect(T_IDENT).sym;
    expect(T_LBRACE);
    Vec<EnumItem> items;
    while (!is(T_RBRACE) && !is(T_EOF) && !panic) {
      EnumItem it;
      it.loc = cur().loc;
      it.name = expect(T_IDENT).sym;
      if (accept(T_ASSIGN)) it.value = expr();
      items.push(it);
      if (!accept(T_COMMA)) break;
    }
    expect(T_RBRACE);
    d->items = A.slice(items);
    return d;
  }

  // 'pub', 'fn', 'struct', 'union' and 'enum' only appear at the top level, so they are resync points
  void skipToFn() {
    while (!is(T_EOF) && !is(T_FN) && !is(T_INLINE) && !is(T_STRUCT) && !is(T_UNION) && !is(T_ENUM) && !is(T_PUB)) i++;
    panic = false;
  }

  void run() {
    while (!is(T_EOF)) {
      stmtStart = i;
      // pub: exported and visible in all files
      bool pub = accept(T_PUB);
      if (pub && !is(T_STRUCT) && !is(T_UNION) && !is(T_ENUM) && !is(T_FN) && !is(T_INLINE) && !is(T_CONST) && !is(T_AUTO) && !startsDecl()) {
        err(cur().loc, "'pub' must be followed by a function, type or global, found %s", desc(cur()));
        skipToFn();
        continue;
      }
      if (is(T_STRUCT) || is(T_UNION)) {
        m.structs.push(structDecl());
        m.structs.back()->pub = pub;
        if (panic) skipToFn();
        continue;
      }
      if (is(T_ENUM)) {
        m.enums.push(enumDecl());
        m.enums.back()->pub = pub;
        if (panic) skipToFn();
        continue;
      }
      if (is(T_CONST) || is(T_AUTO) || startsDecl()) {
        m.globals.push(decl());
        m.globals.back()->pub = pub;
        if (panic) skipToFn();
        continue;
      }
      if (!is(T_FN) && !(is(T_INLINE) && at(i + 1).k == T_FN)) {
        err(cur().loc, "expected 'fn', 'struct', 'union', 'enum' or a declaration, found %s", desc(cur()));
        skipToFn();
        continue;
      }
      Func* f = func();
      f->pub = pub;
      f->index = m.funcs.n;
      m.funcs.push(f);
      if (panic) skipToFn();
    }
  }
};

void parseTokens(Vec<Token>& toks, Module& m) {
  Parser p(toks, m);
  p.run();
}
