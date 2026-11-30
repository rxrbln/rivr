// rivr - generics overlay: instantiation of generic functions and structs
// on the tokens, before parsing
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// A top-level `fn R name<T, U>(...)` or `struct Name<T> { ... }` (also
// union) is a generic: its tokens leave the file. Each use `Name<args>`, a
// generic's name visible from the file (its own, else a pub one) followed
// by `<`, becomes one identifier named by its text (`Pair<i64>`), and the
// first use of these arguments appends an instance: the declaration's
// tokens under that name, every parameter replaced by its argument's
// tokens, to the generic's file. In an instance the generic's bare name
// is the instance (constructors, recursion). Instances are expanded in
// turn, so the parser and checker only see ordinary declarations
// (monomorphization, as C++ templates and Rust generics).
#include "ast.h"

namespace {

struct Generic {
  Sym name = 0;
  u32 file = 0;
  bool pub = false;
  Vec<Sym> params;
  Vec<Token> toks;   // the declaration without its parameter list
  u32 nameAt = 0;    // the name's token in toks
  i32 nextSame = -1;
};

struct Instance { u32 gen; Sym name; i32 nextSame; };

const u32 MAX_DEPTH = 1u << 6;

struct Expander {
  Vec<Vec<Token>>& files;
  Vec<Generic> gens;
  Vec<i32> genBySym, instBySym;
  Vec<Instance> insts;
  Vec<Vec<Token>> extra;  // per file: the instances to append
  u32 taken = 0;          // the '>' of the '>>' or '>>>' at the cursor used

  explicit Expander(Vec<Vec<Token>>& f) : files(f) {}

  static i32 at(Vec<i32>& by, Sym s) {
    if (by.n <= s) { u32 n = by.n; by.resize(strtab.size() > s ? strtab.size() : s + 1); for (u32 k = n; k < by.n; k++) by[k] = -1; }
    return by[s];
  }
  static void set(Vec<i32>& by, Sym s, i32 v) { at(by, s); by[s] = v; }

  // the generic a name means in file: the file's own, else a pub one
  i32 lookup(Sym s, u32 file) {
    i32 pub = -1;
    for (i32 g = at(genBySym, s); g >= 0; g = gens[(u32)g].nextSame) {
      if (gens[(u32)g].file == file) return g;
      if (gens[(u32)g].pub) pub = g;
    }
    return pub;
  }

  // the end of a balanced group opening at k ('(' or '{'), past its closer
  static u32 group(const Vec<Token>& v, u32 k) {
    Tok o = v[k].k, c = o == T_LPAREN ? T_RPAREN : o == T_LBRACK ? T_RBRACK : T_RBRACE;
    u32 d = 0;
    for (; k < v.n && v[k].k != T_EOF; k++) {
      if (v[k].k == o) d++;
      else if (v[k].k == c && !--d) return k + 1;
    }
    return k;
  }
  // a parameter list '<' T, U '>' at k: its names and the index past '>'
  static bool paramList(const Vec<Token>& v, u32 k, Vec<Sym>& ps, u32& end) {
    if (k >= v.n || v[k].k != T_LT) return false;
    ps.clear();
    for (k++;; k += 2) {
      if (k + 1 >= v.n || v[k].k != T_IDENT) return false;
      ps.push(v[k].sym);
      if (v[k + 1].k == T_GT) { end = k + 2; return true; }
      if (v[k + 1].k != T_COMMA) return false;
    }
  }

  // a generic declaration at k (top level): records it and gives its end
  bool declaration(const Vec<Token>& v, u32 file, u32 k, u32& end) {
    u32 j = k;
    bool pub = v[j].k == T_PUB;
    if (pub) j++;
    if (v[j].k == T_INLINE) j++;
    Vec<Sym> ps;
    u32 nameAt, plEnd;
    if (v[j].k == T_STRUCT || v[j].k == T_UNION) {
      nameAt = j + 1;
      if (v[nameAt].k != T_IDENT || !paramList(v, nameAt + 1, ps, plEnd)) return false;
      u32 b = plEnd;
      while (b < v.n && v[b].k != T_LBRACE && v[b].k != T_SEMI && v[b].k != T_EOF) b++;
      if (b >= v.n || v[b].k != T_LBRACE) return false;
      end = group(v, b);
    } else if (v[j].k == T_FN) {
      // the parameters' '(': past function types of the result (fn R(A),
      // fn (R, S)(A)); generic when the name before it has a list
      u32 p = j + 1;
      for (; p < v.n; p++) {
        Tok t = v[p].k;
        if (t == T_LBRACE || t == T_SEMI || t == T_EOF) return false;
        if (t == T_FN) {
          while (p + 1 < v.n && v[p + 1].k != T_LPAREN && v[p + 1].k != T_LBRACE && v[p + 1].k != T_SEMI) p++;
          if (p + 1 < v.n && v[p + 1].k == T_LPAREN) {
            p = group(v, p + 1);
            if (p < v.n && v[p].k == T_LPAREN) p = group(v, p);
            p--;
          }
          continue;
        }
        if (t == T_LPAREN) break;
      }
      if (p >= v.n || v[p - 1].k != T_GT) return false;
      u32 lt = p - 1;
      while (lt > j && v[lt].k != T_LT) lt--;
      nameAt = lt - 1;
      if (v[nameAt].k != T_IDENT || !paramList(v, lt, ps, plEnd) || plEnd != p) return false;
      u32 b = group(v, p);
      if (b < v.n && v[b].k == T_LBRACE) end = group(v, b);
      else {
        u32 d = 0;
        for (end = b; end < v.n && v[end].k != T_EOF; end++) {
          if (v[end].k == T_LBRACE) d++;
          else if (v[end].k == T_RBRACE) d--;
          else if (v[end].k == T_SEMI && !d) { end++; break; }
        }
      }
    } else return false;
    Generic g;
    g.name = v[nameAt].sym;
    g.file = file;
    g.pub = pub;
    for (u32 a = 0; a < ps.n; a++)
      for (u32 b = 0; b < a; b++)
        if (ps[a] == ps[b]) errorAt(v[nameAt].loc, "type parameter '%s' of '%s' appears twice", S(ps[a]), S(g.name));
    g.params = static_cast<Vec<Sym>&&>(ps);
    u32 lt = nameAt + 1;
    for (u32 x = k; x < end; x++) {
      if (x >= lt && x < plEnd) continue;
      if (x == nameAt) g.nameAt = g.toks.n;
      g.toks.push(v[x]);
    }
    for (i32 o = at(genBySym, g.name); o >= 0; o = gens[(u32)o].nextSame)
      if (gens[(u32)o].file == file || (gens[(u32)o].pub && pub)) {
        errorAt(v[nameAt].loc, "generic '%s' is declared twice", S(g.name));
        noteAt(gens[(u32)o].toks[gens[(u32)o].nameAt].loc, "previous definition is here");
      }
    g.nextSame = at(genBySym, g.name);
    set(genBySym, g.name, (i32)gens.n);
    gens.push(static_cast<Generic&&>(g));
    return true;
  }

  // the text of type argument tokens, words apart by a space
  static void text(const Vec<Token>& a, std::string& s) {
    bool word = false;
    for (const Token& t : a) {
      bool w = t.k == T_IDENT || t.k == T_INT || (t.k >= T_FN && t.k <= T_AS) || (t.k >= T_STRUCT && t.k != T_DOT);
      if (w && word) s += ' ';
      if (t.k == T_IDENT) s += S(t.sym);
      else if (t.k == T_INT) s += std::to_string(t.ival);
      else s += tokName(t.k);
      if (t.k == T_COMMA || t.k == T_SEMI) s += ' ';
      word = w;
    }
  }

  // a use of generic g at v[k] (its name; '<' follows): the arguments up
  // to the closing '>' (their own uses expanded), one identifier for out
  Token use(const Vec<Token>& v, u32& k, u32 file, u32 depth, u32 g) {
    Token id = v[k];
    Loc l = v[k].loc;
    k += 2;
    Vec<Vec<Token>> args;
    args.add();
    u32 d = 0;
    for (;;) {
      if (k >= v.n || v[k].k == T_EOF || (!d && v[k].k == T_SEMI) || v[k].k == T_LBRACE) {
        errorAt(l, "expected '>' after the type arguments of '%s'", S(gens[g].name));
        id.bad = true;
        return id;
      }
      const Token& t = v[k];
      // '>>' and '>>>' close two and three lists, the inner ones first
      u32 closes = t.k == T_GT ? 1 : t.k == T_SHR ? 2 : t.k == T_ROTR ? 3 : 0;
      if (!d && closes) {
        if (++taken == closes) { taken = 0; k++; }
        break;
      }
      if (!d && t.k == T_COMMA) { args.add(); k++; continue; }
      if (t.k == T_LPAREN || t.k == T_LBRACK) d++;
      if ((t.k == T_RPAREN || t.k == T_RBRACK) && d) d--;
      i32 h = t.k == T_IDENT && k + 1 < v.n && v[k + 1].k == T_LT ? lookup(t.sym, file) : -1;
      if (h >= 0) {
        Token in = use(v, k, file, depth, (u32)h);
        args.back().push(in);
        continue;
      }
      args.back().push(t);
      k++;
    }
    Generic& G = gens[g];
    for (Vec<Token>& a : args)
      if (!a.n) { errorAt(l, "empty type argument of '%s'", S(G.name)); id.bad = true; return id; }
    if (args.n != G.params.n) {
      errorAt(l, "'%s' takes %u type argument%s, given %u", S(G.name), G.params.n, G.params.n == 1 ? "" : "s", args.n);
      id.bad = true;
      return id;
    }
    std::string s = S(G.name);
    s += '<';
    for (u32 a = 0; a < args.n; a++) {
      if (a) s += ", ";
      text(args[a], s);
    }
    s += '>';
    Sym name = strtab.intern(s);
    id.sym = name;
    // the use's extent on its line, for locations after it
    const Token& last = v[k - 1];
    if (last.loc.line == l.line && last.loc.file == l.file) id.len = last.loc.col + last.len - l.col;
    for (i32 x = at(instBySym, name); x >= 0; x = insts[(u32)x].nextSame)
      if (insts[(u32)x].gen == g) return id;
    if (depth >= MAX_DEPTH) {
      errorAt(l, "instances of '%s' nested more than %u deep", S(G.name), MAX_DEPTH);
      return id;
    }
    insts.push(Instance{g, name, at(instBySym, name)});
    set(instBySym, name, (i32)insts.n - 1);
    instantiate(g, args, name, depth + 1);
    return id;
  }

  // the declaration of g for args, named name, expanded into its file
  void instantiate(u32 g, const Vec<Vec<Token>>& args, Sym name, u32 depth) {
    Vec<Token> body;
    const Generic& G = gens[g];
    for (u32 x = 0; x < G.toks.n; x++) {
      Token t = G.toks[x];
      if (x == G.nameAt) { t.sym = name; body.push(t); continue; }
      u32 p = G.params.n;
      if (t.k == T_IDENT && !(x && G.toks[x - 1].k == T_DOT))
        for (p = 0; p < G.params.n && G.params[p] != t.sym; p++) {}
      if (p == G.params.n) { body.push(t); continue; }
      for (Token a : args[p]) { a.loc = t.loc; body.push(a); }
    }
    Token eof;
    eof.k = T_EOF;
    body.push(eof);
    u32 file = gens[g].file;
    Vec<Token> out;
    scan(body, file, depth, (i32)g, name, out);
    for (Token& t : out) extra[file].push(t);
  }

  // v with its uses expanded into out; self: the generic v instantiates,
  // whose bare name means the instance
  void scan(const Vec<Token>& v, u32 file, u32 depth, i32 self, Sym inst, Vec<Token>& out) {
    for (u32 k = 0; k < v.n && v[k].k != T_EOF;) {
      const Token& t = v[k];
      if (t.k != T_IDENT) { out.push(t); k++; continue; }
      bool lt = k + 1 < v.n && v[k + 1].k == T_LT;
      if (self >= 0 && t.sym == gens[(u32)self].name && !lt) {
        Token x = t;
        x.sym = inst;
        out.push(x);
        k++;
        continue;
      }
      i32 g = lt ? lookup(t.sym, file) : -1;
      if (g < 0) { out.push(t); k++; continue; }
      out.push(use(v, k, file, depth, (u32)g));
      if (taken) { errorAt(v[k].loc, "unexpected '>'"); taken = 0; k++; }
    }
  }

  void run() {
    extra.resize(files.n);
    // the generics leave their files, all known before any use
    Vec<Vec<Token>> rest;
    rest.resize(files.n);
    for (u32 f = 0; f < files.n; f++) {
      Vec<Token>& v = files[f];
      u32 depth = 0, end;
      for (u32 k = 0; k < v.n;) {
        if (!depth && declaration(v, f, k, end)) { k = end; continue; }
        if (v[k].k == T_LBRACE) depth++;
        else if (v[k].k == T_RBRACE && depth) depth--;
        rest[f].push(v[k++]);
      }
    }
    if (!gens.n) return;
    for (u32 f = 0; f < files.n; f++) {
      Vec<Token> out;
      scan(rest[f], f, 0, -1, 0, out);
      files[f] = static_cast<Vec<Token>&&>(out);
    }
    // the instances last, then each file's end
    for (u32 f = 0; f < files.n; f++) {
      for (Token& t : extra[f]) files[f].push(t);
      files[f].push(rest[f].back());
    }
  }
};

} // namespace

void expandGenerics(Vec<Vec<Token>>& files) {
  Expander e(files);
  e.run();
}
