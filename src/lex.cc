// rivr - lexer
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "lex.h"

static const char* names[T_COUNT] = {
  "end of file", "identifier", "integer", "string",
  "fn", "let", "var", "if", "else", "while", "return", "break", "continue",
  "true", "false", "as",
  "(", ")", "{", "}", "[", "]", ",", ";", ":", "->",
  "+", "-", "*", "/", "%", "&", "|", "^", "~", "!",
  "<<", ">>", "==", "!=", "<", "<=", ">", ">=", "&&", "||",
  "=", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<=", ">>=",
};

const char* tokName(Tok t) { return t < T_COUNT ? names[t] : "?"; }

static bool isIdStart(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
static bool isDigit(char c) { return c >= '0' && c <= '9'; }
static int digitVal(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

struct Lexer {
  u32 fid;
  const char* s;
  u32 n, i = 0, line = 1, lineStart = 0;
  Loc loc(u32 pos) { return Loc{fid, line, pos - lineStart + 1}; }

  void skip() {
    while (i < n) {
      char c = s[i];
      if (c == '\n') { i++; line++; lineStart = i; }
      else if (c == ' ' || c == '\t' || c == '\r') i++;
      else if (c == '/' && i + 1 < n && s[i + 1] == '/') { while (i < n && s[i] != '\n') i++; }
      else if (c == '/' && i + 1 < n && s[i + 1] == '*') {
        Loc l = loc(i);
        i += 2;
        while (i + 1 < n && !(s[i] == '*' && s[i + 1] == '/')) {
          if (s[i] == '\n') { line++; lineStart = i + 1; }
          i++;
        }
        if (i + 1 >= n) errorAt(l, "unterminated comment");
        i += 2;
      } else break;
    }
  }

  u8 escape() {
    Loc l = loc(i);
    char c = s[i++];
    if (c != '\\') return (u8)c;
    if (i >= n) errorAt(l, "bad escape");
    c = s[i++];
    switch (c) {
    case 'n': return '\n';
    case 't': return '\t';
    case 'r': return '\r';
    case '0': return 0;
    case '\\': return '\\';
    case '\'': return '\'';
    case '"': return '"';
    case 'x': {
      int h = i < n ? digitVal(s[i]) : -1, lo = i + 1 < n ? digitVal(s[i + 1]) : -1;
      if (h < 0 || lo < 0) errorAt(l, "bad \\x escape");
      i += 2;
      return (u8)(h * 16 + lo);
    }
    }
    errorAt(l, "unknown escape '\\%c'", c);
  }

  void run(Vec<Token>& out) {
    static const struct { const char* s; Tok t; } kws[] = {
      {"fn", T_FN}, {"let", T_LET}, {"var", T_VAR}, {"if", T_IF}, {"else", T_ELSE},
      {"while", T_WHILE}, {"return", T_RETURN}, {"break", T_BREAK}, {"continue", T_CONTINUE},
      {"true", T_TRUE}, {"false", T_FALSE}, {"as", T_AS},
    };
    // longest punctuators first
    static const struct { const char* s; Tok t; } puncts[] = {
      {"<<=", T_SHLEQ}, {">>=", T_SHREQ},
      {"->", T_ARROW}, {"<<", T_SHL}, {">>", T_SHR}, {"==", T_EQ}, {"!=", T_NE}, {"<=", T_LE},
      {">=", T_GE}, {"&&", T_ANDAND}, {"||", T_OROR}, {"+=", T_PLUSEQ}, {"-=", T_MINUSEQ},
      {"*=", T_STAREQ}, {"/=", T_SLASHEQ}, {"%=", T_PERCENTEQ}, {"&=", T_AMPEQ}, {"|=", T_PIPEEQ},
      {"^=", T_CARETEQ},
      {"(", T_LPAREN}, {")", T_RPAREN}, {"{", T_LBRACE}, {"}", T_RBRACE}, {"[", T_LBRACK},
      {"]", T_RBRACK}, {",", T_COMMA}, {";", T_SEMI}, {":", T_COLON}, {"+", T_PLUS},
      {"-", T_MINUS}, {"*", T_STAR}, {"/", T_SLASH}, {"%", T_PERCENT}, {"&", T_AMP},
      {"|", T_PIPE}, {"^", T_CARET}, {"~", T_TILDE}, {"!", T_BANG}, {"<", T_LT}, {">", T_GT},
      {"=", T_ASSIGN},
    };
    for (;;) {
      skip();
      Token t;
      t.loc = loc(i);
      if (i >= n) { out.push(t); return; }
      char c = s[i];
      if (isIdStart(c)) {
        u32 b = i;
        while (i < n && (isIdStart(s[i]) || isDigit(s[i]))) i++;
        t.k = T_IDENT;
        for (auto& k : kws)
          if (strlen(k.s) == i - b && !memcmp(k.s, s + b, i - b)) t.k = k.t;
        if (t.k == T_IDENT) t.sym = strtab.intern(s + b, i - b);
      } else if (isDigit(c)) {
        int base = 10;
        if (c == '0' && i + 1 < n && (s[i + 1] == 'x' || s[i + 1] == 'X')) { base = 16; i += 2; }
        else if (c == '0' && i + 1 < n && s[i + 1] == 'b') { base = 2; i += 2; }
        else if (c == '0' && i + 1 < n && s[i + 1] == 'o') { base = 8; i += 2; }
        u64 v = 0;
        bool any = false;
        while (i < n) {
          if (s[i] == '_') { i++; continue; }
          int d = digitVal(s[i]);
          if (d < 0 || d >= base) break;
          if (v > (UINT64_MAX - (u64)d) / (u64)base) errorAt(t.loc, "integer literal too large");
          v = v * base + d;
          any = true;
          i++;
        }
        if (!any) errorAt(t.loc, "malformed integer literal");
        if (i < n && (isIdStart(s[i]) || isDigit(s[i]))) errorAt(loc(i), "invalid digit or suffix in literal");
        t.k = T_INT;
        t.ival = v;
      } else if (c == '\'') {
        i++;
        if (i >= n || s[i] == '\'' || s[i] == '\n') errorAt(t.loc, "empty character literal");
        t.k = T_INT;
        t.ival = escape();
        if (i >= n || s[i] != '\'') errorAt(t.loc, "unterminated character literal");
        i++;
      } else if (c == '"') {
        i++;
        Vec<char> buf;
        while (i < n && s[i] != '"') {
          if (s[i] == '\n') errorAt(t.loc, "unterminated string literal");
          buf.push((char)escape());
        }
        if (i >= n) errorAt(t.loc, "unterminated string literal");
        i++;
        t.k = T_STR;
        t.sym = strtab.intern(buf.p ? buf.p : "", buf.n);
      } else {
        bool found = false;
        for (auto& p : puncts) {
          u32 l = (u32)strlen(p.s);
          if (i + l <= n && !memcmp(p.s, s + i, l)) { t.k = p.t; i += l; found = true; break; }
        }
        if (!found) errorAt(t.loc, "unexpected character '%c'", c);
      }
      out.push(t);
    }
  }
};

void lexFile(u32 file, Vec<Token>& out) {
  Lexer L;
  L.fid = file;
  L.s = srcFiles[file].text;
  L.n = srcFiles[file].len;
  L.run(out);
}
