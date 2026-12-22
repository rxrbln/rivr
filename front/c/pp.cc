// rivr - C preprocessor (C11 5.1.1.2 and 6.10)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "c.h"
#include "codegen/target.h"
#include "comp/compile.h"
#include <float.h>
#include <sys/stat.h>
#include <unistd.h>

bool cNativeLongDouble(const Target& T) { return T.f128; }

CTry* cSfinaeJmp = nullptr;
CSaved* cSaved = nullptr;

void cError(const Loc& l, const char* fmt, ...) {
  if (cSfinaeJmp) {
    while (cSaved != cSfinaeJmp->saved)
      cSaved->undo(cSaved);
    longjmp(cSfinaeJmp->buf, 1);
  }
  va_list ap;
  va_start(ap, fmt);
  verrorAt(l, fmt, ap);
  va_end(ap);
  exitOnErrors();
  fatal("internal: error not counted");
}

namespace {

// Character classification table for O(1) lexer dispatch.
enum CharFlags : u8 {
  CF_IDSTART = 1,
  CF_DIGIT = 2,
  CF_IDCONT = 4,
};

struct CharTab {
  u8 f[256] = {};
  constexpr CharTab() {
    for (u32 c = 'a'; c <= 'z'; c++)
      f[c] = CF_IDSTART | CF_IDCONT;
    for (u32 c = 'A'; c <= 'Z'; c++)
      f[c] = CF_IDSTART | CF_IDCONT;
    f['_'] = f['$'] = CF_IDSTART | CF_IDCONT;
    for (u32 c = 0x80; c < 256; c++)
      f[c] = CF_IDSTART | CF_IDCONT;
    for (u32 c = '0'; c <= '9'; c++)
      f[c] = CF_DIGIT | CF_IDCONT;
  }
};
constexpr CharTab CT;

inline bool idStart(char c) { return (CT.f[(u8)c] & CF_IDSTART) != 0; }
inline bool isDigit(char c) { return (CT.f[(u8)c] & CF_DIGIT) != 0; }
inline bool idCont(char c) { return (CT.f[(u8)c] & CF_IDCONT) != 0; }

struct Punct {
  const char* s;
  u16 k;
};
constexpr Punct puncts[] = {
    {"...", T_ELLIPSIS}, {"<=>", C_SPACESHIP}, {"<<=", T_SHLEQ}, {">>=", T_SHREQ}, {"->", C_ARROW}, {"++", C_INC}, {"--", C_DEC}, {"<<", T_SHL}, {">>", T_SHR}, {"<=", T_LE}, {">=", T_GE}, {"==", T_EQ}, {"!=", T_NE}, {"&&", T_ANDAND}, {"||", T_OROR}, {"*=", T_STAREQ}, {"/=", T_SLASHEQ}, {"%=", T_PERCENTEQ}, {"+=", T_PLUSEQ}, {"-=", T_MINUSEQ}, {"&=", T_AMPEQ}, {"^=", T_CARETEQ}, {"|=", T_PIPEEQ}, {"##", C_PASTE}, {"::", C_DCOLON}, {"[", T_LBRACK}, {"]", T_RBRACK}, {"(", T_LPAREN}, {")", T_RPAREN}, {"{", T_LBRACE}, {"}", T_RBRACE}, {".", T_DOT}, {"&", T_AMP}, {"*", T_STAR}, {"+", T_PLUS}, {"-", T_MINUS}, {"~", T_TILDE}, {"!", T_BANG}, {"/", T_SLASH}, {"%", T_PERCENT}, {"<", T_LT}, {">", T_GT}, {"^", T_CARET}, {"|", T_PIPE}, {"?", C_QUEST}, {":", T_COLON}, {";", T_SEMI}, {"=", T_ASSIGN}, {",", T_COMMA}, {"#", C_HASH}};

struct PunctTab {
  static constexpr u32 N = sizeof(puncts) / sizeof(puncts[0]);
  u8 off[256] = {}, cnt[256] = {}, idx[N] = {}, len[N] = {};
  constexpr PunctTab() {
    for (u32 i = 0; i < N; i++) {
      u8 l = 0;
      while (puncts[i].s[l])
        l++;
      len[i] = l;
      cnt[(u8)puncts[i].s[0]]++;
    }
    u32 pos = 0;
    for (u32 c = 0; c < 256; c++) {
      off[c] = (u8)pos;
      for (u32 i = 0; i < N; i++)
        if ((u8)puncts[i].s[0] == c)
          idx[pos++] = (u8)i;
    }
  }
};
constexpr PunctTab PT;

// the tokens of a text; lines joined by a backslash count as one
struct Lexer {
  const char* p;
  const char* end;
  Loc loc;
  const char* line;
  const Sym* punctSym;
  StrBuf buf;
  bool cxx = false;

  Lexer(const char* t, u32 n, u32 file, const Sym* ps, bool cxx = false)
      : p(t), end(t + n), line(t), punctSym(ps), cxx(cxx) {
    loc.file = (u16)file;
    loc.line = 1;
  }
  inline bool isSplice() const {
    return p + 1 < end && *p == '\\' && (p[1] == '\n' || (p[1] == '\r' && p + 2 < end && p[2] == '\n'));
  }
  void splice() {
    while (isSplice()) {
      p += p[1] == '\n' ? 2 : 3;
      loc.line++;
      line = p;
    }
  }
  inline char cur() {
    if (p < end && *p == '\\')
      splice();
    return p < end ? *p : 0;
  }
  void take() { buf.put(*p++); }
  bool skipWs(bool& nl, bool& sp, bool commentNl = false) {
    char c = *p;
    if (c == '\n') {
      p++;
      loc.line++;
      line = p;
      nl = true;
    } else if (c == ' ' || (c >= '\t' && c <= '\r')) {
      p++;
      sp = true;
    } else if (c == '\\' && isSplice()) {
      splice();
    } else if (c == '/' && p + 1 < end && p[1] == '/') {
      p += 2;
      while (p < end && *p != '\n')
        if (*p == '\\' && isSplice())
          splice();
        else
          p++;
      if (commentNl)
        nl = false;
    } else if (c == '/' && p + 1 < end && p[1] == '*') {
      p += 2;
      while (p < end) {
        if (*p == '*' && p + 1 < end && p[1] == '/') {
          p += 2;
          break;
        }
        if (*p == '\n') {
          loc.line++;
          line = p + 1;
          if (commentNl)
            nl = true;
        }
        p++;
      }
      sp = true;
    } else {
      return false;
    }
    return true;
  }
  // Skip raw bytes inside an inactive #if branch until a '#' at the start of
  // a logical line (leaving p right after '#'), or return false at EOF.
  bool skipToHash(bool bol) {
    bool sp = false;
    while (p < end) {
      if (skipWs(bol, sp, true))
        continue;
      char c = *p;
      if (c == '#' && bol) {
        loc.col = (u32)(p - line) + 1;
        p++;
        return true;
      } else if (c == '"' || c == '\'') {
        bol = false;
        char q = *p++;
        while (p < end && *p != q && *p != '\n') {
          if (*p == '\\') {
            if (isSplice()) {
              splice();
              continue;
            }
            if (p + 1 < end)
              p++;
          }
          p++;
        }
        if (p < end && *p == q)
          p++;
      } else {
        bol = false;
        p++;
      }
    }
    return false;
  }
  bool next(CTok& t) {
    t = CTok();
    t.nl = p == line && loc.line == 1;
    while (p < end && skipWs(t.nl, t.sp))
      ;
    if (p >= end)
      return false;
    loc.col = (u32)(p - line) + 1;
    t.loc = loc;
    const char* s = p;
    char c = *p;
    // a string's or character's prefix (including C++ raw strings R"delim(...)delim")
    u32 pre = 0;
    if (c == 'L' || c == 'U')
      pre = 1;
    else if (c == 'u')
      pre = (p + 1 < end && p[1] == '8') ? 2 : 1;
    if (cxx && p + pre + 1 < end && p[pre] == 'R' && p[pre + 1] == '"') {
      const char* q = p + pre + 2;
      const char* ds = q;
      while (q < end && *q != '(' && *q != ')' && *q != '\\' && *q != ' ' && *q != '\t' && *q != '\n' && *q != '\r' &&
             (q - ds) < 16)
        q++;
      if (q < end && *q == '(') {
        std::string_view delim(ds, (size_t)(q - ds));
        q++;
        buf.clear();
        buf.put(std::string_view(s, pre));
        buf.put('"');
        bool closed = false;
        while (q < end) {
          if (*q == ')' && (size_t)(end - q) > delim.size() + 1 &&
              std::string_view(q + 1, delim.size()) == delim && q[1 + delim.size()] == '"') {
            q += 2 + delim.size();
            closed = true;
            break;
          }
          char ch = *q++;
          if (ch == '\r') {
            if (q < end && *q == '\n')
              q++;
            loc.line++;
            line = q;
            buf.put("\\n");
          } else if (ch == '\n') {
            loc.line++;
            line = q;
            buf.put("\\n");
          } else if (ch == '"' || ch == '\\') {
            buf.put('\\').put(ch);
          } else {
            buf.put(ch);
          }
        }
        if (!closed)
          cError(t.loc, "unterminated raw string literal");
        buf.put('"');
        p = q;
        t.k = T_STR;
        t.s = buf.intern();
        return true;
      }
    }
    if (pre && p + pre < end && (p[pre] == '"' || p[pre] == '\'')) {
      p += pre;
      c = *p;
    } else {
      pre = 0;
    }
    if (c == '"' || c == '\'') {
      char q = *p++;
      bool spliced = false;
      while (p < end && *p != q && *p != '\n') {
        if (*p == '\\') {
          if (isSplice()) {
            spliced = true;
            break;
          }
          if (p + 1 < end)
            p++;
        }
        p++;
      }
      if (!spliced) {
        if (p < end && *p == q) {
          p++;
          t.k = q == '"' ? (u16)T_STR : (u16)C_CHAR;
        } else {
          t.k = C_OTHER;
        }
        t.s = strtab.intern(s, (u32)(p - s));
      } else {
        buf.clear();
        buf.put(std::string_view(s, (size_t)(p - s)));
        while (cur() && *p != q && *p != '\n') {
          if (*p == '\\' && p + 1 < end) {
            take();
            cur();
          }
          take();
        }
        if (cur() == q)
          take();
        t.k = buf.size() > 1 && buf.back() == q ? (q == '"' ? (u16)T_STR : (u16)C_CHAR) : (u16)C_OTHER;
        t.s = buf.intern();
      }
      return true;
    }
    if (idStart(c)) {
      p++;
      while (p < end && idCont(*p))
        p++;
      if (p < end && *p == '\\' && isSplice()) {
        buf.clear();
        buf.put(std::string_view(s, (size_t)(p - s)));
        while (idCont(cur()))
          take();
        t.s = buf.intern();
      } else {
        t.s = strtab.intern(s, (u32)(p - s));
      }
      t.k = T_IDENT;
      return true;
    }
    if (isDigit(c) || (c == '.' && p + 1 < end && isDigit(p[1]))) {
      bool spliced = false;
      while (p < end) {
        char ch = *p;
        if (idCont(ch) || ch == '.') {
          bool e = ch == 'e' || ch == 'E' || ch == 'p' || ch == 'P';
          p++;
          if (e && p < end && (*p == '+' || *p == '-'))
            p++;
        } else if ((ch == '\\' && isSplice()) || (ch == '\'' && p + 1 < end && idCont(p[1]))) {
          spliced = true;
          break;
        } else {
          break;
        }
      }
      if (!spliced) {
        t.s = strtab.intern(s, (u32)(p - s));
      } else {
        buf.clear();
        buf.put(std::string_view(s, (size_t)(p - s)));
        for (;;) {
          char ch = cur();
          if (ch == '\'' && p + 1 < end && idCont(p[1])) {
            p++;
            continue;
          }
          if (!idCont(ch) && ch != '.')
            break;
          bool e = ch == 'e' || ch == 'E' || ch == 'p' || ch == 'P';
          take();
          if (e && (cur() == '+' || *p == '-'))
            take();
        }
        t.s = buf.intern();
      }
      t.k = C_NUM;
      return true;
    }
    // O(1) punctuator dispatch with pre-interned symbols
    u16 k = C_OTHER;
    u32 n = 1;
    for (u32 i = PT.off[(u8)c], e = i + PT.cnt[(u8)c]; i < e; i++) {
      u32 j = PT.idx[i], l = PT.len[j];
      const char* q = puncts[j].s;
      if (p + l <= end && (l == 1 || (p[1] == q[1] && (l == 2 || p[2] == q[2])))) {
        k = puncts[j].k;
        n = l;
        break;
      }
    }
    p += n;
    t.k = k;
    t.s = k != C_OTHER ? punctSym[k] : strtab.intern(s, 1);
    return true;
  }
};

enum Special : u8 { SP_NONE,
                    SP_FILE,
                    SP_LINE,
                    SP_COUNTER,
                    SP_DATE,
                    SP_TIME };

struct Macro {
  bool func = false, dots = false, hasPaste = false;
  u8 special = SP_NONE;
  Vec<Sym> params;  // the last one takes the variable arguments (dots)
  Vec<CTok> body;
};

struct File {
  const char* path;
  Sym pathSym;
  Lexer lx;
  CTok peek;
  bool hasPeek = false;
  // Multiple-Include Optimization (MI-opt):
  // 0 = before first token, 1 = inside top-level #ifndef/#if !defined guard,
  // 2 = after matching #endif, 3 = invalidated
  u8 guardState = 0;
  Sym guardSym = 0;
  struct Cond {
    bool taken, els;
  };
  Vec<Cond> conds;

  File(const char* path, Sym pathSym, const char* text, u32 len, u32 fileIdx, const Sym* ps, bool cxx = false)
      : path(path), pathSym(pathSym), lx(text, len, fileIdx, ps, cxx) {}
  // the physical line after 'at' counts as line 'line' of 'file' from here on
  void setLine(u32 line, u32 file, u32 at) {
    for (Loc* l : {&lx.loc, &peek.loc}) {
      l->line += line - (at + 1);
      l->file = (u16)file;
    }
  }
  bool nextTok(CTok& t) {
    if (hasPeek) {
      hasPeek = false;
      t = peek;
      return true;
    }
    return lx.next(t);
  }
  bool peekTok(CTok& t) {
    if (!hasPeek) {
      if (!lx.next(peek))
        return false;
      hasPeek = true;
    }
    t = peek;
    return true;
  }
};

struct PP {
  const Vec<const char*>& dirs;
  Vec<Macro*> macros;  // by name
  Arena A;
  // where tokens come from, innermost last: files, macro expansions and
  // tokens put back; a barrier's end is the end of the input
  struct Src {
    static constexpr bool relocatable = true;
    const CTok* p = nullptr;
    u32 n = 0, at = 0;
    File* f = nullptr;
    bool barrier = false;
  };
  Vec<Src> srcs;
  Vec<CTok> dirBuf;
  static constexpr Sym ONCE_GUARD = ~0u;
  Vec<u32> lineFiles;  // by name: the srcFiles index + 1 of #line's files
  // #pragma pack's largest member alignment (0 none), and the pushed ones
  struct Pack {
    Sym name;
    u32 al;
  };
  Vec<Pack> packs;
  u32 pack = 0;
  Vec<Sym> guardOf;  // by pathSym: 0 = none, ONCE_GUARD = #pragma once, else guard macro Sym
  u32 counter = 0, depth = 0, macroDepth = 0;
  Sym punctSym[C_OTHER + 1] = {};
  Sym sDefined, sVaArgs, sVaOpt, sHasInclude, sHasNext;
  Sym sHasBuiltin, sHasAttr, sHasCppAttr, sHasFeature, sHasExt, sIsIdent;
  Sym sIf, sIfdef, sIfndef, sElif, sElifdef, sElifndef, sElse, sEndif;
  Sym sInclude, sIncludeNext, sImport, sDefine, sUndef, sPragma, sOnce, sError, sWarning, sLine, sIdent;
  Sym sPack, sPush, sPop, sPragmaOp, sAttribute;
  bool unsignedChar = false;
  bool c23 = false;
  bool cxx = false;

  explicit PP(const Vec<const char*>& d) : dirs(d) {
    for (const Punct& x : puncts)
      punctSym[x.k] = strtab.intern(x.s);
    sDefined = strtab.intern("defined");
    sVaArgs = strtab.intern("__VA_ARGS__");
    sVaOpt = strtab.intern("__VA_OPT__");
    sHasInclude = strtab.intern("__has_include");
    sHasNext = strtab.intern("__has_include_next");
    sHasBuiltin = strtab.intern("__has_builtin");
    sHasAttr = strtab.intern("__has_attribute");
    sHasCppAttr = strtab.intern("__has_cpp_attribute");
    sHasFeature = strtab.intern("__has_feature");
    sHasExt = strtab.intern("__has_extension");
    sIsIdent = strtab.intern("__is_identifier");
    sIf = strtab.intern("if");
    sIfdef = strtab.intern("ifdef");
    sIfndef = strtab.intern("ifndef");
    sElif = strtab.intern("elif");
    sElifdef = strtab.intern("elifdef");
    sElifndef = strtab.intern("elifndef");
    sElse = strtab.intern("else");
    sEndif = strtab.intern("endif");
    sInclude = strtab.intern("include");
    sIncludeNext = strtab.intern("include_next");
    sImport = strtab.intern("import");
    sDefine = strtab.intern("define");
    sUndef = strtab.intern("undef");
    sPragma = strtab.intern("pragma");
    sOnce = strtab.intern("once");
    sError = strtab.intern("error");
    sWarning = strtab.intern("warning");
    sLine = strtab.intern("line");
    sIdent = strtab.intern("ident");
    sPack = strtab.intern("pack");
    sPush = strtab.intern("push");
    sPop = strtab.intern("pop");
    sPragmaOp = strtab.intern("_Pragma");
    sAttribute = strtab.intern("__attribute__");
    special("__FILE__", SP_FILE);
    special("__LINE__", SP_LINE);
    special("__COUNTER__", SP_COUNTER);
    special("__DATE__", SP_DATE);
    special("__TIME__", SP_TIME);
    hideSets.add();  // index 0 = empty hide set
  }
  Vec<Slice<Sym>> hideSets;
  bool hideHas(u32 hs, Sym s) const {
    if (!hs)
      return false;
    for (Sym x : hideSets[hs])
      if (x == s)
        return true;
    return false;
  }
  u32 hideMake(Vec<Sym>& v) {
    if (!v.n)
      return 0;
    Slice<Sym> sl = A.slice(v);
    u32 id = hideSets.n;
    hideSets.push(sl);
    return id;
  }
  u32 hideAdd(u32 hs, Sym s) {
    if (hideHas(hs, s))
      return hs;
    Vec<Sym> v;
    bool ins = false;
    for (Sym x : hideSets[hs]) {
      if (!ins && s < x) {
        v.push(s);
        ins = true;
      }
      v.push(x);
    }
    if (!ins)
      v.push(s);
    return hideMake(v);
  }
  u32 hideUnion(u32 a, u32 b) {
    if (!a)
      return b;
    if (!b || a == b)
      return a;
    Slice<Sym> sa = hideSets[a], sb = hideSets[b];
    Vec<Sym> v;
    u32 ia = 0, ib = 0;
    while (ia < sa.n && ib < sb.n) {
      if (sa[ia] == sb[ib]) {
        v.push(sa[ia++]);
        ib++;
      } else if (sa[ia] < sb[ib]) {
        v.push(sa[ia++]);
      } else {
        v.push(sb[ib++]);
      }
    }
    while (ia < sa.n)
      v.push(sa[ia++]);
    while (ib < sb.n)
      v.push(sb[ib++]);
    if (v.n == sa.n)
      return a;
    if (v.n == sb.n)
      return b;
    return hideMake(v);
  }
  u32 hideIntersect(u32 a, u32 b) {
    if (!a || !b)
      return 0;
    if (a == b)
      return a;
    Slice<Sym> sa = hideSets[a], sb = hideSets[b];
    Vec<Sym> v;
    u32 ia = 0, ib = 0;
    while (ia < sa.n && ib < sb.n) {
      if (sa[ia] == sb[ib]) {
        v.push(sa[ia++]);
        ib++;
      } else if (sa[ia] < sb[ib]) {
        ia++;
      } else {
        ib++;
      }
    }
    if (v.n == sa.n)
      return a;
    if (v.n == sb.n)
      return b;
    return hideMake(v);
  }
  void special(const char* n, u8 k) {
    Macro* m = A.make<Macro>();
    m->special = k;
    define(strtab.intern(n), m);
  }
  void define(Sym s, Macro* m) {
    if (macros.n <= s)
      macros.resize(s + 1);
    macros[s] = m;
  }
  Macro* macro(Sym s) { return s < macros.n ? macros[s] : nullptr; }
  void setGuard(Sym pathSym, Sym guard) {
    if (guardOf.n <= pathSym)
      guardOf.resize(pathSym + 1);
    if (guardOf[pathSym] != ONCE_GUARD)
      guardOf[pathSym] = guard;
  }
  Sym getGuard(Sym pathSym) const { return pathSym < guardOf.n ? guardOf[pathSym] : 0; }
  static bool isSym(const CTok& t, Sym s) { return t.k == T_IDENT && t.s == s; }

  // --- input ---
  void push(Vec<CTok>& v, bool barrier = false) {
    Src& s = srcs.add();
    Slice<CTok> k = A.slice(v);
    s.p = k.p;
    s.n = k.n;
    s.barrier = barrier;
  }
  void back(const CTok& t) {
    Src& s = srcs.add();
    CTok* p = A.make<CTok>(t);
    s.p = p;
    s.n = 1;
  }
  CTok raw() {
    while (srcs.n) {
      Src& s = srcs.back();
      if (s.f) {
        CTok t;
        if (s.f->nextTok(t))
          return t;
        if (s.f->conds.n)
          cError(s.f->lx.loc, "unterminated #if");
        if (s.f->guardState == 2 && s.f->guardSym)
          setGuard(s.f->pathSym, s.f->guardSym);
        depth--;
        srcs.pop();
        continue;
      }
      if (s.at < s.n) {
        CTok t = s.p[s.at++];
        if (s.at == s.n && !s.barrier)
          srcs.pop();
        return t;
      }
      if (s.barrier)
        break;
      srcs.pop();
    }
    return CTok();
  }
  // the rest of a directive's line
  void restOfLine(Vec<CTok>& out) {
    File* f = srcs.back().f;
    CTok t;
    while (f->peekTok(t) && !t.nl) {
      f->hasPeek = false;
      out.push(t);
    }
  }

  static Sym pathKey(const char* path) {
    struct stat st;
    if (stat(path, &st) == 0 && st.st_ino) {
      char buf[48];
      snprintf(buf, sizeof buf, "%llu:%llu", (unsigned long long)st.st_dev, (unsigned long long)st.st_ino);
      return strtab.intern(buf);
    }
    // Windows' stat() has no inode numbers
    char* r = realpath(path, nullptr);
    Sym s = strtab.intern(r ? r : path);
    free(r);
    return s;
  }
  static u32 addFile(const SrcFile& sf, const Loc& l) {
    if (srcFiles.n >= 65535)
      cError(l, "too many included files");
    srcFiles.push(sf);
    return srcFiles.n - 1;
  }
  void include(const char* path, const Loc& l) {
    // a header of mutually including files without guards
    const u32 maxDepth = 200;
    if (++depth > maxDepth)
      cError(l, "#include nested too deeply");
    Sym pathSym = pathKey(path);
    SrcFile sf;
    sf.name = path;
    u32 len;
    sf.text = readFile(path, len);
    sf.len = len;
    sf.owned = true;
    sf.imported = srcFiles.n > 0;
    File* f = A.make<File>(path, pathSym, sf.text, sf.len, addFile(sf, l), punctSym, cxx);
    Src& s = srcs.add();
    s.f = f;
  }
  static bool exists(const char* p) {
    struct stat st;
    return stat(p, &st) == 0 && !S_ISDIR(st.st_mode);
  }
  // the header's path: the includer's directory for "name", then the search
  // path; after: the directories behind the includer's (#include_next)
  const char* find(std::string_view name, bool quote, const char* from, bool after) {
    StrBuf b;
    if (name.size() && name[0] == '/') {
      b.put(name);
      return exists(b.c_str()) ? S(b.intern()) : nullptr;
    }
    std::string_view dir(from);
    size_t cut = dir.rfind('/');
    dir = cut == std::string_view::npos ? std::string_view(".") : dir.substr(0, cut);
    if (quote && !after) {
      b.put(dir).put('/').put(name);
      if (exists(b.c_str()))
        return S(b.intern());
    }
    u32 k = 0;
    if (after) {
      std::string_view fp(from);
      u32 best = dirs.n;
      size_t bestLen = 0;
      for (u32 j = 0; j < dirs.n; j++) {
        std::string_view d(dirs[j]);
        while (d.size() > 1 && d.back() == '/')
          d.remove_suffix(1);
        bool match = dir == d || (fp.size() > d.size() && fp.substr(0, d.size()) == d && fp[d.size()] == '/');
        if (match && d.size() >= bestLen) {
          best = j;
          bestLen = d.size();
        }
      }
      k = best < dirs.n ? best + 1 : dirs.n;
    }
    for (; k < dirs.n; k++) {
      b.clear();
      b.put(dirs[k]).put('/').put(name);
      if (exists(b.c_str()))
        return S(b.intern());
    }
    return nullptr;
  }
  File* curFile() {
    for (u32 k = srcs.n; k-- > 0;)
      if (srcs[k].f)
        return srcs[k].f;
    return nullptr;
  }
  // a header's name: "x", <x> or a macro giving one
  bool headerName(Vec<CTok>& v, StrBuf& name, bool& quote) {
    if (v.n && v[0].k != T_STR && v[0].k != T_LT) {
      Vec<CTok> e;
      expandAll(v, e);
      v = std::move(e);
    }
    if (!v.n)
      return false;
    quote = v[0].k == T_STR;
    if (quote) {
      std::string_view s = S(v[0].s);
      name.put(s.substr(1, s.size() - 2));
      return true;
    }
    if (v[0].k != T_LT)
      return false;
    u32 k = 1;
    for (; k < v.n && v[k].k != T_GT; k++) {
      if (k > 1 && v[k].sp)
        name.put(' ');
      name.put(S(v[k].s));
    }
    return k < v.n;
  }

  // --- macro expansion ---
  CTok mkTok(const CTok& at, u16 k, std::string_view s) {
    CTok t = at;
    t.k = k;
    t.s = strtab.intern(s);
    t.noexp = false;
    return t;
  }
  void spell(const Vec<CTok>& v, StrBuf& b) {
    for (u32 k = 0; k < v.n; k++) {
      if (k && (v[k].sp || v[k].nl))
        b.put(' ');
      b.put(S(v[k].s));
    }
  }
  static void quoteTo(std::string_view s, StrBuf& b) {
    for (char c : s) {
      if (c == '"' || c == '\\')
        b.put('\\');
      b.put(c);
    }
  }
  CTok stringize(const Vec<CTok>& v, const CTok& at) {
    StrBuf b;
    b.put('"');
    for (u32 k = 0; k < v.n; k++) {
      if (k && (v[k].sp || v[k].nl))
        b.put(' ');
      if (v[k].k == T_STR || v[k].k == C_CHAR)
        quoteTo(S(v[k].s), b);
      else
        b.put(S(v[k].s));
    }
    b.put('"');
    return mkTok(at, T_STR, b.sv());
  }
  void paste(CTok& a, const CTok& b) {
    StrBuf s;
    s.put(S(a.s)).put(S(b.s));
    const char* text = S(s.intern());
    Lexer lx(text, s.size(), a.loc.file, punctSym, cxx);
    CTok t, more;
    if (!lx.next(t) || lx.next(more))
      cError(a.loc, "pasting \"%s\" and \"%s\" does not give a token", S(a.s), S(b.s));
    t.loc = a.loc;
    t.sp = a.sp;
    t.nl = a.nl;
    t.hide = hideIntersect(a.hide, b.hide);
    a = t;
  }
  // v with all its macros replaced, as if it were the rest of the input
  void expandAll(Vec<CTok>& v, Vec<CTok>& out) {
    Src& s = srcs.add();
    s.p = v.p;
    s.n = v.n;
    s.barrier = true;
    u32 base = srcs.n;
    for (CTok t = next(); t.k != T_EOF; t = next())
      out.push(t);
    while (srcs.n >= base)
      srcs.pop();
  }
  void args(Macro* m, const CTok& name, Vec<Vec<CTok>>& out, CTok& rparen) {
    out.add();
    u32 nest = 0;
    for (;;) {
      CTok t = raw();
      if (t.k == T_EOF)
        cError(name.loc, "unterminated call of macro '%s'", S(name.s));
      if (t.k == T_RPAREN && !nest) {
        rparen = t;
        break;
      }
      if (t.k == T_COMMA && !nest && !(m->dots && out.n == m->params.n)) {
        out.add();
        continue;
      }
      nest += t.k == T_LPAREN;
      nest -= t.k == T_RPAREN;
      out.back().push(t);
    }
    if (!m->params.n && out.n == 1 && !out[0].n)
      out.clear();
    if (m->dots && out.n + 1 == m->params.n)
      out.add();
    if (out.n != m->params.n)
      cError(name.loc, "macro '%s' needs %u arguments, %u given", S(name.s), m->params.n, out.n);
  }
  i32 param(Macro* m, const CTok& t) {
    if (t.k == T_IDENT)
      for (u32 k = 0; k < m->params.n; k++)
        if (m->params[k] == t.s)
          return (i32)k;
    return -1;
  }
  // the body [from, to) with the arguments in place (6.10.3)
  void subst(Macro* m, u32 from, u32 to, Vec<Vec<CTok>>& av, Vec<CTok>& out) {
    const Vec<CTok>& b = m->body;
    bool glue = false;     // the next token joins the last one
    bool nothing = false;  // ... which was an empty argument
    auto add = [&](const CTok& t) {
      if (glue && out.n && !nothing)
        paste(out.back(), t);
      else
        out.push(t);
      glue = nothing = false;
    };
    for (u32 k = from; k < to; k++) {
      const CTok& t = b[k];
      if (t.k == C_HASH && m->func && k + 1 < to && param(m, b[k + 1]) >= 0) {
        add(stringize(av[(u32)param(m, b[++k])], t));
        continue;
      }
      if (t.k == C_PASTE && k > from) {
        glue = true;
        // GNU: ", ## args" drops the comma without arguments
        i32 p = k + 1 < to ? param(m, b[k + 1]) : -1;
        if (m->dots && p == (i32)m->params.n - 1 && out.n && out.back().k == T_COMMA) {
          k++;
          glue = false;
          if (!av[(u32)p].n)
            out.pop();
          else
            for (const CTok& x : av[(u32)p])
              out.push(x);
        }
        continue;
      }
      if (m->dots && t.k == T_IDENT && t.s == sVaOpt && k + 1 < to && b[k + 1].k == T_LPAREN) {
        u32 nest = 0, e = k + 1;
        for (; e < to; e++) {
          nest += b[e].k == T_LPAREN;
          if (b[e].k == T_RPAREN && !--nest)
            break;
        }
        Vec<CTok> v;
        if (av.back().n) {
          Vec<CTok> vaExp;
          expandAll(av.back(), vaExp);
          if (vaExp.n)
            subst(m, k + 2, e, av, v);
        }
        if (!v.n) {
          nothing = e + 1 < to && b[e + 1].k == C_PASTE && !(glue && out.n && !nothing);
          glue = false;
        } else {
          for (u32 j = 0; j < v.n; j++) {
            CTok x = v[j];
            if (!j) {
              x.sp = t.sp;
              add(x);
            } else {
              out.push(x);
            }
          }
        }
        k = e;
        continue;
      }
      i32 p = param(m, t);
      if (p < 0) {
        add(t);
        continue;
      }
      Vec<CTok>& a = av[(u32)p];
      bool joined = glue || (k + 1 < to && b[k + 1].k == C_PASTE);
      Vec<CTok> e;
      if (!joined)
        expandAll(a, e);
      const Vec<CTok>& v = joined ? a : e;
      if (!v.n) {
        // an empty operand of ##: the other one stays as it is
        nothing = k + 1 < to && b[k + 1].k == C_PASTE && !(glue && out.n && !nothing);
        glue = false;
        continue;
      }
      for (u32 j = 0; j < v.n; j++) {
        CTok x = v[j];
        if (!j) {
          x.sp = t.sp;
          add(x);
        } else {
          out.push(x);
        }
      }
    }
  }
  bool expand(const CTok& t, Macro* m) {
    if (m->special) {
      StrBuf b;
      u16 k = T_STR;
      switch (m->special) {
      case SP_FILE:
        b.put('"');
        quoteTo(srcFiles[t.loc.file].name, b);
        b.put('"');
        break;
      case SP_LINE:
        b.putU64(t.loc.line);
        k = C_NUM;
        break;
      case SP_COUNTER:
        b.putU64(counter++);
        k = C_NUM;
        break;
      // builds stay reproducible
      case SP_DATE: b.put("\"Jan  1 1970\""); break;
      default: b.put("\"00:00:00\""); break;
      }
      back(mkTok(t, k, b.sv()));
      return true;
    }
    if (!m->func && !m->hasPaste) {
      u32 n = m->body.n;
      if (!n)
        return true;
      u32 hs = hideAdd(t.hide, t.s);
      Slice<CTok> k = A.slice(m->body);
      for (u32 j = 0; j < n; j++) {
        k.p[j].loc = t.loc;
        k.p[j].nl = false;
        k.p[j].hide = hideUnion(k.p[j].hide, hs);
      }
      k.p[0].sp = t.sp;
      k.p[0].nl = t.nl;
      Src& s = srcs.add();
      s.p = k.p;
      s.n = n;
      return true;
    }
    if (macroDepth >= 256)
      cError(t.loc, "macro expansion nested too deeply");
    struct DepthGuard {
      u32& d;
      DepthGuard(u32& x) : d(x) { d++; }
      ~DepthGuard() { d--; }
    } _md(macroDepth);
    Vec<CTok> out;
    Vec<Vec<CTok>> av;
    CTok rparen;
    if (m->func) {
      CTok n = raw();
      if (n.k != T_LPAREN) {
        if (n.k != T_EOF)
          back(n);
        return false;
      }
      args(m, t, av, rparen);
    }
    u32 hs = hideAdd(m->func ? hideIntersect(t.hide, rparen.hide) : t.hide, t.s);
    subst(m, 0, m->body.n, av, out);
    for (CTok& x : out) {
      x.loc = t.loc;
      x.nl = false;
      x.hide = hideUnion(x.hide, hs);
    }
    if (out.n)
      out[0].sp = t.sp, out[0].nl = t.nl;
    push(out);
    return true;
  }
  static void spoilGuard(File* f) {
    if (f->guardState == 0 || f->guardState == 2)
      f->guardState = 3;
  }
  CTok next() {
    for (;;) {
      CTok t = raw();
      if (srcs.n && srcs.back().f) {
        if (t.k == C_HASH && t.nl) {
          directive();
          continue;
        }
        spoilGuard(srcs.back().f);
      }
      Macro* m = t.k == T_IDENT && !t.noexp ? macro(t.s) : nullptr;
      if (!m)
        return t;
      if (hideHas(t.hide, t.s)) {
        t.noexp = true;
        return t;
      }
      if (!expand(t, m))
        return t;
    }
  }

  // --- #if expressions (6.10.1) ---
  struct Val {
    u64 v = 0;
    bool uns = false;
  };
  struct Cond {
    const Vec<CTok>& t;
    u32 at = 0;
    Loc loc;
    u32 depth = 0;
    bool unsignedChar = false;
    bool c23 = false;
    bool cxx = false;
    struct Depth {
      Cond& c;
      Depth(Cond& x) : c(x) {
        if (++c.depth > 512)
          cError(c.loc, "#if expression nested too deeply");
      }
      ~Depth() { c.depth--; }
    };
    u16 k() { return at < t.n ? t[at].k : (u16)T_EOF; }
    Val prim(bool eval) {
      Depth _d(*this);
      Val r;
      if (at >= t.n)
        cError(loc, "#if without an expression");
      const CTok& x = t[at++];
      switch (x.k) {
      case T_LPAREN:
        r = tern(eval);
        // 6.6p3: a comma only where it is not evaluated
        while (!eval && k() == T_COMMA) {
          at++;
          r = tern(eval);
        }
        if (k() != T_RPAREN)
          cError(x.loc, "expected ')' in #if");
        at++;
        return r;
      case T_MINUS:
        r = prim(eval);
        r.v = 0 - r.v;
        return r;
      case T_PLUS: return prim(eval);
      case T_TILDE:
        r = prim(eval);
        r.v = ~r.v;
        return r;
      case T_BANG:
        r.v = !prim(eval).v;
        return r;
      case T_IDENT:
        if ((c23 || cxx) && std::string_view(S(x.s)) == "true")
          r.v = 1;
        return r;  // not a macro: 0 (C23/C++: true is 1, false is 0)
      case C_NUM: {
        const char* s = S(x.s);
        bool bin = s[0] == '0' && (s[1] == 'b' || s[1] == 'B');
        char* e;
        r.v = strtoull(bin ? s + 2 : s, &e, bin ? 2 : 0);
        if (bin && e == s + 2)
          cError(x.loc, "'%s' is no integer constant", s);
        for (; *e; e++) {
          r.uns |= *e == 'u' || *e == 'U';
          if (*e != 'u' && *e != 'U' && *e != 'l' && *e != 'L')
            cError(x.loc, "'%s' is no integer constant", s);
        }
        r.uns |= (i64)r.v < 0;
        return r;
      }
      case C_CHAR: {
        const char* s = S(x.s);
        bool wide = *s == 'L' || *s == 'u' || *s == 'U';
        while (*s != '\'')
          s++;
        s++;
        r.v = cCharValue(s, wide, unsignedChar);
        return r;
      }
      default: cError(x.loc, "'%s' is not valid in #if", S(x.s));
      }
    }
    Val bin(int min, bool eval) {
      Val a = prim(eval);
      for (;;) {
        u16 op = k();
        int p = op >= T_COUNT ? 0 : cPrec(op);
        if (!p || p < min)
          return a;
        Loc opLoc = t[at].loc;
        at++;
        bool rhsEval = eval && (op == T_ANDAND ? a.v != 0 : op == T_OROR ? a.v == 0
                                                                         : true);
        Val b = bin(p + 1, rhsEval);
        bool u = a.uns || b.uns;
        if ((op == T_SLASH || op == T_PERCENT) && !b.v) {
          if (eval)
            cError(opLoc, "division by zero in #if");
          a.v = 0;
          continue;
        }
        if (op == T_ANDAND)
          a.v = a.v && b.v;
        else if (op == T_OROR)
          a.v = a.v || b.v;
        else if (!foldTokInt((Tok)op, a.v, b.v, 64, op == T_SHR ? !a.uns : !u, a.v)) {
          if (op == T_SHL || op == T_SHR)
            a.v = (op == T_SHR && !a.uns && (i64)a.v < 0) ? ~(u64)0 : 0;
          else {
            if (eval)
              cError(opLoc, "invalid operation in #if");
            a.v = 0;
          }
        }
        if (op != T_SHL && op != T_SHR)
          a.uns = u && p != cPrec(T_EQ) && p != cPrec(T_LT) && op != T_ANDAND && op != T_OROR;
      }
    }
    Val tern(bool eval) {
      Depth _d(*this);
      Val c = bin(1, eval);
      if (k() != C_QUEST)
        return c;
      at++;
      Val a = tern(eval && c.v != 0);
      if (k() != T_COLON)
        cError(loc, "expected ':' in #if");
      at++;
      Val b = tern(eval && c.v == 0);
      a.uns = b.uns = a.uns || b.uns;
      return c.v ? a : b;
    }
  };
  bool isFeatureOp(Sym s) const {
    return s == sHasInclude || s == sHasNext || s == sHasBuiltin || s == sHasAttr || s == sHasCppAttr ||
           s == sHasFeature || s == sHasExt || s == sIsIdent;
  }

  bool condition(const Loc& l, Sym* guardOut = nullptr) {
    Vec<CTok> v, w, e;
    restOfLine(v);
    if (guardOut) {
      if (v.n == 3 && v[0].k == T_BANG && isSym(v[1], sDefined) && v[2].k == T_IDENT)
        *guardOut = v[2].s;
      else if (v.n == 5 && v[0].k == T_BANG && isSym(v[1], sDefined) && v[2].k == T_LPAREN &&
               v[3].k == T_IDENT && v[4].k == T_RPAREN)
        *guardOut = v[3].s;
    }
    auto hasBuiltin = [](std::string_view n) -> bool {
      static const char* const bs[] = {
          "__builtin_expect",
          "__builtin_unreachable",
          "__builtin_trap",
          "__builtin_clz",
          "__builtin_clzl",
          "__builtin_clzll",
          "__builtin_ctz",
          "__builtin_ctzl",
          "__builtin_ctzll",
          "__builtin_popcount",
          "__builtin_popcountl",
          "__builtin_popcountll",
          "__builtin_bswap16",
          "__builtin_bswap32",
          "__builtin_bswap64",
          "__builtin_memcpy",
          "__builtin_memmove",
          "__builtin_memset",
          "__builtin_memcmp",
          "__builtin_memchr",
          "__builtin_strlen",
          "__builtin_strcmp",
          "__builtin_strncmp",
          "__builtin_strcpy",
          "__builtin_strchr",
          "__builtin_alloca",
          "__builtin_offsetof",
          "__builtin_add_overflow",
          "__builtin_sub_overflow",
          "__builtin_mul_overflow",
          "__builtin_add_overflow_p",
          "__builtin_sub_overflow_p",
          "__builtin_mul_overflow_p",
          "__builtin_ffs",
          "__builtin_ffsl",
          "__builtin_ffsll",
          "__builtin_parity",
          "__builtin_parityl",
          "__builtin_parityll",
          "__builtin_constant_p",
          "__builtin_is_constant_evaluated",
          "__builtin_prefetch",
          "__builtin_huge_val",
          "__builtin_huge_valf",
          "__builtin_inf",
          "__builtin_inff",
          "__builtin_nan",
          "__builtin_nanf",
          "__builtin_fabs",
          "__builtin_fabsf",
          "__builtin_fabsl",
          "__builtin_sqrt",
          "__builtin_sqrtf",
          "__builtin_sqrtl",
          "__builtin_ceil",
          "__builtin_ceilf",
          "__builtin_floor",
          "__builtin_floorf",
          "__builtin_abort",
          "__builtin_vsnprintf",
          "__builtin_addressof",
          "__builtin_source_location",
          "__is_same",
          "__is_same_as",
          "__is_base_of",
          "__is_class",
          "__is_enum",
          "__is_union",
          "__is_empty",
          "__is_polymorphic",
          "__is_abstract",
          "__is_final",
          "__is_pod",
          "__is_trivial",
          "__is_standard_layout",
          "__is_literal_type",
          "__is_aggregate",
          "__is_trivially_copyable",
          "__is_trivially_destructible",
          "__is_trivially_constructible",
          "__is_trivially_assignable",
          "__has_trivial_constructor",
          "__has_trivial_copy",
          "__has_trivial_assign",
          "__has_trivial_destructor",
          "__has_virtual_destructor",
          "__has_unique_object_representations",
          "__is_constructible",
          "__is_assignable",
          "__is_nothrow_constructible",
          "__is_nothrow_assignable",
          "__is_convertible",
      };
      for (const char* b : bs)
        if (n == b)
          return true;
      return false;
    };
    auto hasAttr = [](std::string_view n) -> bool {
      if (n.size() > 4 && n.substr(0, 2) == "__" && n.substr(n.size() - 2) == "__")
        n = n.substr(2, n.size() - 4);
      static const char* const as[] = {"const", "pure", "returns_twice", "packed", "aligned", "always_inline", "gnu_inline", "may_alias", "noinline", "unused", "noreturn",
                                       "constructor", "destructor", "section", "deprecated", "visibility"};
      for (const char* a : as)
        if (n == a)
          return true;
      return false;
    };
    auto foldFeatureOps = [&](const Vec<CTok>& in, Vec<CTok>& out) {
      for (u32 k = 0; k < in.n; k++) {
        bool def = in[k].k == T_IDENT && in[k].s == sDefined;
        bool fop = in[k].k == T_IDENT && isFeatureOp(in[k].s);
        if (!def && !fop) {
          out.push(in[k]);
          continue;
        }
        CTok at = in[k];
        bool paren = k + 1 < in.n && in[k + 1].k == T_LPAREN, yes = false;
        k += 1 + paren;
        if (def) {
          if (k >= in.n || in[k].k != T_IDENT)
            cError(at.loc, "expected a name after 'defined'");
          yes = macro(in[k].s) || isFeatureOp(in[k].s);
          if (paren) {
            k++;
            if (k >= in.n || in[k].k != T_RPAREN)
              cError(at.loc, "expected ')' after 'defined('");
          }
        } else if (at.s == sHasInclude || at.s == sHasNext) {
          Vec<CTok> h;
          for (u32 nest = 0; k < in.n && (in[k].k != T_RPAREN || nest); k++) {
            nest += in[k].k == T_LPAREN;
            nest -= in[k].k == T_RPAREN;
            h.push(in[k]);
          }
          StrBuf name;
          bool quote = false;
          yes = headerName(h, name, quote) && find(name.sv(), quote, curFile()->path, at.s == sHasNext);
        } else {
          Sym arg = 0;
          for (u32 nest = 0; k < in.n && (in[k].k != T_RPAREN || nest); k++) {
            nest += in[k].k == T_LPAREN;
            nest -= in[k].k == T_RPAREN;
            if (!arg && in[k].k == T_IDENT)
              arg = in[k].s;
          }
          std::string_view sv = arg ? S(arg) : std::string_view();
          if (at.s == sHasBuiltin)
            yes = hasBuiltin(sv);
          else if (at.s == sHasAttr)
            yes = hasAttr(sv);
          else if (at.s == sIsIdent)
            yes = true;
        }
        out.push(mkTok(at, C_NUM, yes ? "1" : "0"));
      }
    };
    foldFeatureOps(v, w);
    expandAll(w, e);
    Vec<CTok> e2;
    foldFeatureOps(e, e2);
    if (cxx) {
      for (CTok& tk : e2) {
        if (tk.k != T_IDENT)
          continue;
        std::string_view sv = S(tk.s);
        if (sv == "and")
          tk.k = T_ANDAND;
        else if (sv == "or")
          tk.k = T_OROR;
        else if (sv == "not")
          tk.k = T_BANG;
        else if (sv == "bitand")
          tk.k = T_AMP;
        else if (sv == "bitor")
          tk.k = T_PIPE;
        else if (sv == "xor")
          tk.k = T_CARET;
        else if (sv == "compl")
          tk.k = T_TILDE;
        else if (sv == "not_eq")
          tk.k = T_NE;
      }
    }
    Cond c{e2, 0, l, 0, unsignedChar, c23, cxx};
    Val r = c.tern(true);
    if (c.at < e2.n)
      cError(e2[c.at].loc, "'%s' is not valid in #if", S(e2[c.at].s));
    return r.v != 0;
  }
  // skips to the branch of the conditional that is taken, or its end
  void skip() {
    File* f = srcs.back().f;
    u32 nest = 0;
    for (;;) {
      if (f->hasPeek) {
        CTok h = f->peek;
        f->hasPeek = false;
        if (h.k != C_HASH || !h.nl) {
          if (!f->lx.skipToHash(false))
            return;
        }
      } else {
        if (!f->lx.skipToHash(false))
          return;
      }
      CTok d;
      if (!f->peekTok(d))
        return;
      if (d.nl)
        continue;
      f->hasPeek = false;
      if (isSym(d, sIf) || isSym(d, sIfdef) || isSym(d, sIfndef)) {
        nest++;
      } else if (isSym(d, sEndif)) {
        if (!nest--) {
          if (f->conds.n == 1 && f->guardState == 1)
            f->guardState = 2;
          f->conds.pop();
          return;
        }
      } else if (!nest && (isSym(d, sElif) || isSym(d, sElifdef) || isSym(d, sElifndef) || isSym(d, sElse))) {
        if (f->conds.back().els)
          cError(d.loc, "#%s after #else", S(d.s));
        if (f->conds.n == 1 && f->guardState == 1)
          f->guardState = 3;
        if (isSym(d, sElse)) {
          f->conds.back().els = true;
          if (!f->conds.back().taken) {
            f->conds.back().taken = true;
            return;
          }
        } else if (!f->conds.back().taken) {
          bool yes = isSym(d, sElif) ? condition(d.loc) : ifdefCond(d, isSym(d, sElifdef));
          if (yes) {
            f->conds.back().taken = true;
            return;
          }
        }
      }
    }
  }

  bool ifdefCond(const CTok& d, bool isDef, Sym* nameOut = nullptr) {
    Vec<CTok> v;
    restOfLine(v);
    if (!v.n || v[0].k != T_IDENT)
      cError(d.loc, "#%s needs a name", S(d.s));
    if (nameOut)
      *nameOut = v[0].s;
    return (macro(v[0].s) || isFeatureOp(v[0].s)) == isDef;
  }

  void defineLine(Vec<CTok>& v, const Loc& l) {
    if (!v.n || v[0].k != T_IDENT)
      cError(l, "#define needs a name");
    Macro* m = A.make<Macro>();
    u32 k = 1;
    if (k < v.n && v[k].k == T_LPAREN && !v[k].sp) {
      m->func = true;
      k++;
      if (k < v.n && v[k].k != T_RPAREN) {
        for (;;) {
          if (k >= v.n)
            break;
          if (v[k].k == T_ELLIPSIS) {
            m->dots = true;
            m->params.push(sVaArgs);
            k++;
          } else if (v[k].k == T_IDENT) {
            Sym ps = v[k].s;
            for (Sym prev : m->params)
              if (prev == ps)
                cError(v[k].loc, "duplicate macro parameter '%s'", S(ps));
            m->params.push(ps);
            k++;
            // GNU: "args..." names them
            if (k < v.n && v[k].k == T_ELLIPSIS) {
              m->dots = true;
              k++;
            }
          } else {
            cError(v[k].loc, "expected a parameter name");
            break;
          }
          if (k < v.n && v[k].k == T_RPAREN)
            break;
          if (m->dots)
            cError(k < v.n ? v[k].loc : l, "'...' must be the last macro parameter");
          if (k >= v.n || v[k].k != T_COMMA)
            cError(k < v.n ? v[k].loc : l, "expected ',' or ')' in macro parameter list");
          k++;
        }
      }
      if (k >= v.n || v[k].k != T_RPAREN)
        cError(l, "expected ')' after the parameters of macro '%s'", S(v[0].s));
      else
        k++;
    }
    for (; k < v.n; k++) {
      if (v[k].k == C_PASTE)
        m->hasPaste = true;
      m->body.push(v[k]);
    }
    // <sys/cdefs.h> erases the attributes of compilers it does not know
    if (v[0].s != sAttribute || m->body.n)
      define(v[0].s, m);
  }

  // 6.10.4
  void line(Vec<CTok>& v, const Loc& l) {
    File* f = srcs.back().f;
    Vec<CTok> e;
    expandAll(v, e);
    if (!e.n || e[0].k != C_NUM)
      cError(l, "#line needs a line number");
    u32 file = f->lx.loc.file;
    if (e.n > 1) {
      std::string_view q = S(e[1].s);
      if (e[1].k != T_STR || q[0] != '"')
        cError(e[1].loc, "#line needs a file name after the number");
      Sym name = strtab.intern(q.substr(1, q.size() - 2));
      if (lineFiles.n <= name)
        lineFiles.resize(name + 1);
      if (!lineFiles[name])
        lineFiles[name] = addFile(SrcFile{S(name), "", 0, false, srcFiles[file].imported}, l) + 1;
      file = lineFiles[name] - 1;
    }
    f->setLine((u32)strtoul(S(e[0].s), nullptr, 10), file, v.n ? v.back().loc.line : l.line);
  }
  // pack(), pack(N), pack(push|pop[, NAME][, N]); other pragmas are ignored
  void pragma(Vec<CTok>& v, const Loc& l) {
    if (!v.n || !isSym(v[0], sPack))
      return;
    u32 k = 1, al = 0;
    Sym act = 0, name = 0;
    bool num = false, ok = k < v.n && v[k++].k == T_LPAREN;
    if (ok && k < v.n && (isSym(v[k], sPush) || isSym(v[k], sPop)))
      act = v[k++].s;
    bool sep = !act;
    for (; ok && k < v.n && v[k].k != T_RPAREN; sep = false) {
      if (!sep)
        ok = v[k++].k == T_COMMA && k < v.n;
      if (ok && v[k].k == C_NUM && !num) {
        char* end;
        al = (u32)strtoul(S(v[k++].s), &end, 0);
        num = true;
        ok = !*end && al <= 16 && !(al & (al - 1));
      } else {
        ok = ok && act && !name && !num && v[k].k == T_IDENT;
        name = ok ? v[k++].s : 0;
      }
    }
    if (!ok || k + 1 != v.n)
      cError(l, "malformed #pragma pack");
    if (act == sPush)
      packs.push(Pack{name, pack});
    if (act == sPop) {
      u32 n = packs.n;
      while (n && name && packs[n - 1].name != name)
        n--;
      if (!n)
        cError(l, "#pragma pack(pop) without its push");
      pack = packs[n - 1].al;
      packs.resize(n - 1);
    }
    if (num || !act)
      pack = al;
  }
  // 6.10.9: _Pragma ( "..." )
  void pragmaOp(const Loc& l) {
    CTok t[3];
    for (CTok& x : t)
      x = next();
    std::string_view s = S(t[1].s);
    if (t[0].k != T_LPAREN || t[1].k != T_STR || t[2].k != T_RPAREN)
      cError(l, "_Pragma needs a string in parentheses");
    StrBuf b;
    for (size_t k = s.find('"') + 1; k + 1 < s.size(); k++)
      b.put(s[s[k] == '\\' ? ++k : k]);
    const char* text = S(b.intern());
    Lexer lx(text, b.size(), l.file, punctSym, cxx);
    Vec<CTok> v;
    for (CTok x; lx.next(x);)
      v.push(x);
    pragma(v, l);
  }

  void directive() {
    File* f = srcs.back().f;
    CTok d;
    if (!f->peekTok(d) || d.nl)
      return;
    f->hasPeek = false;
    Vec<CTok>& v = dirBuf;
    v.clear();
    if (isSym(d, sIf) || isSym(d, sIfdef) || isSym(d, sIfndef)) {
      bool yes;
      Sym candGuard = 0;
      bool canGuard = f->guardState == 0 && !f->conds.n;
      if (isSym(d, sIf)) {
        yes = condition(d.loc, canGuard ? &candGuard : nullptr);
      } else {
        bool isDef = isSym(d, sIfdef);
        Sym nm = 0;
        yes = ifdefCond(d, isDef, &nm);
        if (canGuard && !isDef)
          candGuard = nm;
      }
      if (canGuard) {
        if (candGuard) {
          f->guardState = 1;
          f->guardSym = candGuard;
        } else {
          f->guardState = 3;
        }
      } else if (f->guardState == 2) {
        f->guardState = 3;
      }
      f->conds.push(File::Cond{yes, false});
      if (!yes)
        skip();
    } else if (isSym(d, sElif) || isSym(d, sElifdef) || isSym(d, sElifndef) || isSym(d, sElse)) {
      if (!f->conds.n)
        cError(d.loc, "#%s without #if", S(d.s));
      if (f->conds.back().els)
        cError(d.loc, "#%s after #else", S(d.s));
      if (isSym(d, sElse))
        f->conds.back().els = true;
      if (f->conds.n == 1 && f->guardState == 1)
        f->guardState = 3;
      skip();
    } else if (isSym(d, sEndif)) {
      if (!f->conds.n)
        cError(d.loc, "#endif without #if");
      if (f->conds.n == 1 && f->guardState == 1)
        f->guardState = 2;
      f->conds.pop();
      restOfLine(v);
    } else if (isSym(d, sInclude) || isSym(d, sIncludeNext) || isSym(d, sImport)) {
      spoilGuard(f);
      restOfLine(v);
      StrBuf name;
      bool quote = false;
      if (!headerName(v, name, quote))
        cError(d.loc, "#include needs \"FILE\" or <FILE>");
      const char* path = find(name.sv(), quote, f->path, isSym(d, sIncludeNext));
      if (!path)
        cError(d.loc, "'%s' not found", name.c_str());
      Sym p = pathKey(path);
      Sym g = getGuard(p);
      if (g == ONCE_GUARD || (g && macro(g)))
        return;
      include(path, d.loc);
    } else if (isSym(d, sDefine)) {
      spoilGuard(f);
      restOfLine(v);
      defineLine(v, d.loc);
    } else if (isSym(d, sUndef)) {
      spoilGuard(f);
      restOfLine(v);
      if (v.n && v[0].s < macros.n)
        macros[v[0].s] = nullptr;
    } else if (isSym(d, sPragma)) {
      restOfLine(v);
      if (v.n && isSym(v[0], sOnce))
        setGuard(f->pathSym, ONCE_GUARD);
      else
        pragma(v, d.loc);
    } else if (isSym(d, sError)) {
      restOfLine(v);
      StrBuf b;
      spell(v, b);
      cError(d.loc, "#error %s", b.c_str());
    } else if (isSym(d, sLine) || d.k == C_NUM) {
      if (d.k == C_NUM)  // # N "FILE", as preprocessed files have them
        v.push(d);
      restOfLine(v);
      line(v, d.loc);
    } else if (isSym(d, sWarning) || isSym(d, sIdent)) {
      restOfLine(v);
    } else {
      cError(d.loc, "unknown directive #%s", S(d.s));
    }
  }
};

}  // namespace

int cPrec(u16 k) {
  switch (k) {
  case T_OROR: return 1;
  case T_ANDAND: return 2;
  case T_PIPE: return 3;
  case T_CARET: return 4;
  case T_AMP: return 5;
  case T_EQ:
  case T_NE: return 6;
  case T_LT:
  case T_LE:
  case T_GT:
  case T_GE: return 7;
  case C_SPACESHIP: return 8;
  case T_SHL:
  case T_SHR: return 9;
  case T_PLUS:
  case T_MINUS: return 10;
  case T_STAR:
  case T_SLASH:
  case T_PERCENT: return 11;
  default: return 0;
  }
}

i64 cCharValue(const char* p, bool wide, bool unsignedChar) {
  u32 n = 0, v = 0;
  for (; *p != '\''; n++) {
    u32 c = wide ? cWideChar(p) : *p == '\\' ? cEscape(p)
                                             : (u8)*p++;
    v = wide ? c : v << 8 | (u8)c;
  }
  return wide ? (i64)v : n > 1      ? (i64)(i32)v
                     : unsignedChar ? (i64)(u8)v
                                    : (i64)(i8)v;
}

u32 cWideChar(const char*& p) {
  if (*p == '\\')
    return cEscape(p);
  u32 b0 = (u8)*p++, n = b0 >= 0xf0 ? 3 : b0 >= 0xe0 ? 2
                                      : b0 >= 0xc0   ? 1
                                                     : 0;
  for (u32 k = 0; k < n; k++)
    if (((u8)p[k] & 0xc0) != 0x80)
      return b0;
  u32 c = n ? b0 & (0x3fu >> n) : b0;
  for (; n; n--)
    c = c << 6 | ((u8)*p++ & 0x3f);
  return c;
}

u32 cEscape(const char*& p) {
  p++;
  char c = *p++;
  auto hex = [](char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10
                                                                                                     : -1; };
  u32 v = 0;
  switch (c) {
  case 'n': return '\n';
  case 't': return '\t';
  case 'r': return '\r';
  case 'a': return 7;
  case 'b': return 8;
  case 'f': return 12;
  case 'v': return 11;
  case 'e': return 27;
  case 'x':
    for (; hex(*p) >= 0; p++)
      v = v * 16 + (u32)hex(*p);
    return v;
  case 'u':
  case 'U':
    for (u32 k = c == 'u' ? 4 : 8; k && hex(*p) >= 0; k--, p++)
      v = v * 16 + (u32)hex(*p);
    return v;
  default: break;
  }
  if (c < '0' || c > '7')
    return (u8)c;
  v = (u32)(c - '0');
  for (u32 k = 0; k < 2 && *p >= '0' && *p <= '7'; k++)
    v = v * 8 + (u32)(*p++ - '0');
  return v;
}

void cPreprocess(const char* path, std::string_view defs, const Vec<const char*>& dirs,
                 const Vec<const char*>& includes, Vec<CTok>& out, Vec<PackAt>& packs, bool c23, bool cxx) {
  PP pp(dirs);
  pp.c23 = c23;
  pp.cxx = cxx;
  Lexer lx(defs.data(), (u32)defs.size(), 0, pp.punctSym);
  Vec<CTok> line;
  CTok t;
  for (bool more = lx.next(t); more;) {
    line.clear();
    do {
      line.push(t);
      more = lx.next(t);
    } while (more && !t.nl);
    if (line[0].k == T_MINUS && line.n >= 2) {
      if (line[1].s < pp.macros.n)
        pp.macros[line[1].s] = nullptr;
    } else
      pp.defineLine(line, line[0].loc);
  }
  pp.unsignedChar = pp.macro(strtab.intern("__CHAR_UNSIGNED__")) != nullptr;
  pp.include(path, Loc());
  // srcs is a stack: push -include headers in reverse so includes[0] runs first
  for (u32 k = includes.n; k-- > 0;) {
    const char* inc = includes[k];
    const char* found = pp.exists(inc) ? inc : pp.find(inc, true, path, false);
    if (!found)
      cError(Loc(), "cannot find header '%s'", inc);
    pp.include(found, Loc());
  }
  out.reserve(4096);
  for (t = pp.next(); t.k != T_EOF; t = pp.next()) {
    if (PP::isSym(t, pp.sPragmaOp)) {
      pp.pragmaOp(t.loc);
      continue;
    }
    if (pp.pack != (packs.n ? packs.back().al : 0))
      packs.push(PackAt{out.n, pp.pack});
    if (cxx && t.k == T_IDENT) {
      std::string_view sv = S(t.s);
      if (sv == "and")
        t.k = T_ANDAND;
      else if (sv == "or")
        t.k = T_OROR;
      else if (sv == "not")
        t.k = T_BANG;
      else if (sv == "bitand")
        t.k = T_AMP;
      else if (sv == "bitor")
        t.k = T_PIPE;
      else if (sv == "xor")
        t.k = T_CARET;
      else if (sv == "compl")
        t.k = T_TILDE;
      else if (sv == "and_eq")
        t.k = T_AMPEQ;
      else if (sv == "or_eq")
        t.k = T_PIPEEQ;
      else if (sv == "xor_eq")
        t.k = T_CARETEQ;
      else if (sv == "not_eq")
        t.k = T_NE;
    }
    out.push(t);
  }
}

void cPredefine(const Target& T, StrBuf& out, u32 cStd, bool cxx, u32 cxxStd) {
  auto def = [&](const char* n, const char* v = "1") { out.put(n).put(' ').put(v).put('\n'); };
  std::string_view n = T.name;
  auto isTarget = [&](std::string_view p) {
    return n == p || (n.size() > p.size() && n.substr(0, p.size()) == p && n[p.size()] == '-');
  };
  bool w64 = T.wordBits() == 64, l64 = w64 && !T.pe;
  bool atomics = hasAtomics(T.features);
  for (const char* s : {"__STDC__", "__STDC_HOSTED__", "__STDC_NO_COMPLEX__", "__STDC_NO_THREADS__", "__rivr__"})
    def(s);
  // the level of GNU C that headers and programs take for granted (as clang's), not on Windows
  if (!T.pe) {
    def("__GNUC__", "4");
    def("__GNUC_MINOR__", "2");
    def("__GNUC_PATCHLEVEL__", "1");
    def("__GNUC_STDC_INLINE__");
    def("__USER_LABEL_PREFIX__", T.macho ? "_" : "");
    def("__VERSION__", "\"4.2.1 rivr\"");
    if (cxx)
      def("__GNUG__", "4");
  }
  if (!atomics)
    def("__STDC_NO_ATOMICS__");
  // the memory orders of the __atomic builtins
  const char* orders[] = {"__ATOMIC_RELAXED", "__ATOMIC_CONSUME", "__ATOMIC_ACQUIRE", "__ATOMIC_RELEASE", "__ATOMIC_ACQ_REL", "__ATOMIC_SEQ_CST"};
  for (u32 k = 0; k < countof(orders); k++)
    out.put(orders[k]).put(' ').putU64(k).put('\n');
  // stdatomic.h's lock-free: atomic instructions (SPARC V7/V8's helpers take a lock)
  def("__rivr_atomic_lock_free", T.features & (FT_ATOMIC | FT_CAS) ? "2" : "0");
  if (cxx) {
    def("_GNU_SOURCE", "1");
    def("__EXCEPTIONS", "1");
    def("__cpp_exceptions", "199711L");
    def("__GXX_RTTI", "1");
    def("__GXX_WEAK__", "1");
    def("__cpp_rtti", "199711L");
    def("__cplusplus", cxxStd >= 2023   ? "202302L"
                       : cxxStd >= 2020 ? "202002L"
                       : cxxStd >= 2017 ? "201703L"
                       : cxxStd >= 2014 ? "201402L"
                       : cxxStd >= 2011 ? "201103L"
                                        : "199711L");
    if (cxxStd >= 2011) {
      def("__cpp_rvalue_references", "200610L");
      def("__cpp_variadic_templates", "200704L");
      def("__cpp_alias_templates", "200704L");
      def("__cpp_decltype", "200707L");
      def("__cpp_lambdas", "200907L");
      def("__cpp_range_based_for", "200907L");
      def("__cpp_static_assert", cxxStd >= 2017 ? "201411L" : "200410L");
      def("__cpp_constexpr", cxxStd >= 2023   ? "202211L"
                             : cxxStd >= 2020 ? "201907L"
                             : cxxStd >= 2017 ? "201603L"
                             : cxxStd >= 2014 ? "201304L"
                                              : "200704L");
    }
    if (cxxStd >= 2014) {
      def("__cpp_generic_lambdas", "201304L");
      def("__cpp_return_type_deduction", "201304L");
      def("__cpp_variable_templates", "201304L");
    }
    if (cxxStd >= 2017) {
      def("__cpp_inline_variables", "201606L");
      def("__cpp_if_constexpr", "201606L");
      def("__cpp_structured_bindings", "201606L");
      def("__cpp_fold_expressions", "201603L");
      def("__cpp_deduction_guides", "201703L");
      def("__cpp_nontype_template_parameter_auto", "201606L");
    }
    if (cxxStd >= 2020) {
      def("__cpp_concepts", "202002L");
      def("__cpp_consteval", "201811L");
      def("__cpp_constinit", "201907L");
      def("__cpp_constexpr_dynamic_alloc", "201907L");
      def("__cpp_char8_t", "201811L");
      def("__cpp_impl_three_way_comparison", "201907L");
      def("__cpp_designated_initializers", "201707L");
      def("__cpp_using_enum", "201907L");
    }
    if (cxxStd >= 2023) {
      def("__cpp_if_consteval", "202106L");
      def("__cpp_size_t_suffix", "202011L");
    }
  } else
    def("__STDC_VERSION__", cStd >= 2023 ? "202311L" : "201112L");
  def("__INT8_TYPE__", "signed char");
  def("__INT16_TYPE__", "short int");
  def("__INT32_TYPE__", "int");
  def("__INT64_TYPE__", l64 ? "long int" : "long long int");
  def("__UINT8_TYPE__", "unsigned char");
  def("__UINT16_TYPE__", "short unsigned int");
  def("__UINT32_TYPE__", "unsigned int");
  def("__UINT64_TYPE__", l64 ? "long unsigned int" : "long long unsigned int");
  def("__INT_LEAST8_TYPE__", "signed char");
  def("__INT_LEAST16_TYPE__", "short int");
  def("__INT_LEAST32_TYPE__", "int");
  def("__INT_LEAST64_TYPE__", l64 ? "long int" : "long long int");
  def("__UINT_LEAST8_TYPE__", "unsigned char");
  def("__UINT_LEAST16_TYPE__", "short unsigned int");
  def("__UINT_LEAST32_TYPE__", "unsigned int");
  def("__UINT_LEAST64_TYPE__", l64 ? "long unsigned int" : "long long unsigned int");
  def("__INT_FAST8_TYPE__", "signed char");
  def("__INT_FAST16_TYPE__", l64 ? "long int" : "int");
  def("__INT_FAST32_TYPE__", l64 ? "long int" : "int");
  def("__INT_FAST64_TYPE__", l64 ? "long int" : "long long int");
  def("__UINT_FAST8_TYPE__", "unsigned char");
  def("__UINT_FAST16_TYPE__", l64 ? "long unsigned int" : "unsigned int");
  def("__UINT_FAST32_TYPE__", l64 ? "long unsigned int" : "unsigned int");
  def("__UINT_FAST64_TYPE__", l64 ? "long unsigned int" : "long long unsigned int");
  def("__INTMAX_TYPE__", l64 ? "long int" : "long long int");
  def("__UINTMAX_TYPE__", l64 ? "long unsigned int" : "long long unsigned int");
  def("__INTPTR_TYPE__", l64 ? "long int" : "int");
  def("__UINTPTR_TYPE__", l64 ? "long unsigned int" : "unsigned int");
  def("__CHAR_BIT__", "8");
  def("__GCC_ATOMIC_TEST_AND_SET_TRUEVAL", "1");
  def("__GCC_ATOMIC_BOOL_LOCK_FREE", "2");
  def("__GCC_ATOMIC_CHAR_LOCK_FREE", "2");
  def("__GCC_ATOMIC_CHAR8_T_LOCK_FREE", "2");
  def("__GCC_ATOMIC_CHAR16_T_LOCK_FREE", "2");
  def("__GCC_ATOMIC_CHAR32_T_LOCK_FREE", "2");
  def("__GCC_ATOMIC_WCHAR_T_LOCK_FREE", "2");
  def("__GCC_ATOMIC_SHORT_LOCK_FREE", "2");
  def("__GCC_ATOMIC_INT_LOCK_FREE", "2");
  def("__GCC_ATOMIC_LONG_LOCK_FREE", "2");
  def("__GCC_ATOMIC_LLONG_LOCK_FREE", "2");
  def("__GCC_ATOMIC_POINTER_LOCK_FREE", "2");
  if (T.pe) {
    def("_WIN32");
    if (w64)
      def("_WIN64");
  } else if (T.macho) {
    def("__APPLE__");
    def("__MACH__");
  } else {
    for (const char* s : {"__linux__", "__linux", "__unix__", "__unix", "__ELF__"})
      def(s);
  }
  if (l64)
    def("__LP64__"), def("_LP64");
  def("__SIZEOF_SHORT__", "2");
  def("__SIZEOF_INT__", "4");
  def("__SIZEOF_LONG__", l64 ? "8" : "4");
  def("__SIZEOF_LONG_LONG__", "8");
  def("__SIZEOF_POINTER__", w64 ? "8" : "4");
  def("__SIZE_TYPE__", l64 ? "unsigned long" : w64 ? "unsigned long long"
                                                   : "unsigned int");
  def("__PTRDIFF_TYPE__", l64 ? "long" : w64 ? "long long"
                                             : "int");
  def("__UINTPTR_TYPE__", l64 ? "unsigned long" : w64 ? "unsigned long long"
                                                      : "unsigned int");
  def("__INTPTR_TYPE__", l64 ? "long" : w64 ? "long long"
                                            : "int");
  def("__INTMAX_TYPE__", l64 ? "long" : "long long");
  def("__UINTMAX_TYPE__", l64 ? "unsigned long" : "unsigned long long");
  def("__INTMAX_MAX__", l64 ? "9223372036854775807L" : "9223372036854775807LL");
  def("__UINTMAX_MAX__", l64 ? "18446744073709551615UL" : "18446744073709551615ULL");
  def("__SCHAR_MAX__", "127");
  def("__SHRT_MAX__", "32767");
  def("__INT_MAX__", "2147483647");
  def("__LONG_MAX__", l64 ? "9223372036854775807L" : "2147483647L");
  def("__LONG_LONG_MAX__", "9223372036854775807LL");
  def("__WCHAR_MAX__", T.pe ? "65535" : cUnsignedWchar(T) ? "4294967295U"
                                                          : "2147483647");
  def("__WCHAR_MIN__", T.pe || cUnsignedWchar(T) ? "0" : "(-__WCHAR_MAX__ - 1)");
  def("__WCHAR_WIDTH__", T.pe ? "16" : "32");
  def("__SIZE_MAX__", l64 ? "18446744073709551615UL" : w64 ? "18446744073709551615ULL"
                                                           : "4294967295U");
  def("__PTRDIFF_MAX__", l64 ? "9223372036854775807L" : w64 ? "9223372036854775807LL"
                                                            : "2147483647");
  def("__FLT_RADIX__", "2");
  def("__FLT_MANT_DIG__", "24");
  def("__FLT_DIG__", "6");
  def("__FLT_MIN_EXP__", "(-125)");
  def("__FLT_MAX_EXP__", "128");
  def("__FLT_MIN_10_EXP__", "(-37)");
  def("__FLT_MAX_10_EXP__", "38");
  def("__FLT_MIN__", "1.17549435082228750796873653722224568e-38F");
  def("__FLT_MAX__", "3.40282346638528859811704183484516925e+38F");
  def("__FLT_EPSILON__", "1.19209289550781250000000000000000000e-7F");
  def("__FLT_DENORM_MIN__", "1.40129846432481707092372958328991613e-45F");
  def("__FLT_HAS_INFINITY__", "1");
  def("__FLT_HAS_QUIET_NAN__", "1");
  def("__FLT_HAS_DENORM__", "1");
  def("__DBL_MANT_DIG__", "53");
  def("__DBL_DIG__", "15");
  def("__DBL_MIN_EXP__", "(-1021)");
  def("__DBL_MAX_EXP__", "1024");
  def("__DBL_MIN_10_EXP__", "(-307)");
  def("__DBL_MAX_10_EXP__", "308");
  def("__DBL_MIN__", "2.22507385850720138309023271733240406e-308");
  def("__DBL_MAX__", "1.79769313486231570814527423731704357e+308");
  def("__DBL_EPSILON__", "2.22044604925031308084726333618164062e-16");
  def("__DBL_DENORM_MIN__", "4.94065645841246544176568792868221372e-324");
  def("__DBL_HAS_INFINITY__", "1");
  def("__DBL_HAS_QUIET_NAN__", "1");
  def("__DBL_HAS_DENORM__", "1");
  bool ld80 = cNativeLongDouble(T);
  auto num = [&](const char* n, u64 v) { out.put(n).put(' ').putU64(v).put('\n'); };
  num("__SIZEOF_FLOAT__", 4);
  num("__SIZEOF_DOUBLE__", 8);
  num("__SIZEOF_LONG_DOUBLE__", cLongDouble(T).bits / 8);
  num("__SIZEOF_SIZE_T__", w64 ? 8 : 4);
  num("__SIZEOF_PTRDIFF_T__", w64 ? 8 : 4);
  num("__SIZEOF_WCHAR_T__", T.pe ? 2 : 4);
  num("__SIZEOF_WINT_T__", T.pe ? 2 : 4);
  num("__BIGGEST_ALIGNMENT__", cMaxAlign(T));
  def("__LDBL_MANT_DIG__", ld80 ? "64" : "53");
  def("__LDBL_DIG__", ld80 ? "18" : "15");
  def("__LDBL_DECIMAL_DIG__", ld80 ? "21" : "17");
  def("__LDBL_MIN_EXP__", ld80 ? "(-16381)" : "(-1021)");
  def("__LDBL_MAX_EXP__", ld80 ? "16384" : "1024");
  def("__LDBL_MIN_10_EXP__", ld80 ? "(-4931)" : "(-307)");
  def("__LDBL_MAX_10_EXP__", ld80 ? "4932" : "308");
  def("__LDBL_MIN__", ld80 ? "0x1p-16382L" : "2.22507385850720138309023271733240406e-308L");
  def("__LDBL_MAX__", ld80 ? "0x1.fffffffffffffffep16383L" : "1.79769313486231570814527423731704357e+308L");
  def("__LDBL_EPSILON__", ld80 ? "0x1p-63L" : "2.22044604925031308084726333618164062e-16L");
  def("__LDBL_DENORM_MIN__", ld80 ? "0x1p-16445L" : "4.94065645841246544176568792868221372e-324L");
  def("__LDBL_HAS_INFINITY__", "1");
  def("__LDBL_HAS_QUIET_NAN__", "1");
  def("__LDBL_HAS_DENORM__", "1");
  def("__SIZE_WIDTH__", w64 ? "64" : "32");
  def("__PTRDIFF_WIDTH__", w64 ? "64" : "32");
  def("__INTPTR_WIDTH__", w64 ? "64" : "32");
  def("__UINTPTR_WIDTH__", w64 ? "64" : "32");
  def("__SCHAR_WIDTH__", "8");
  def("__SHRT_WIDTH__", "16");
  def("__INT_WIDTH__", "32");
  def("__LONG_WIDTH__", l64 ? "64" : "32");
  def("__LONG_LONG_WIDTH__", "64");
  def("__WCHAR_TYPE__", T.pe ? "unsigned short" : cUnsignedWchar(T) ? "unsigned int"
                                                                    : "int");
  def("__WINT_TYPE__", T.pe ? "unsigned short" : T.macho ? "int"
                                                         : "unsigned int");
  def(T.bigEndian ? "__BIG_ENDIAN__" : "__LITTLE_ENDIAN__");
  def("__ORDER_LITTLE_ENDIAN__", "1234");
  def("__ORDER_BIG_ENDIAN__", "4321");
  def("__BYTE_ORDER__", T.bigEndian ? "4321" : "1234");
  static const struct {
    const char *target, *macro;
  } arch[] = {{"x86-64", "__x86_64__"}, {"x86-64", "__x86_64"}, {"x86-64", "__amd64__"}, {"i386", "__i386__"}, {"i386", "__i386"}, {"arm64", "__aarch64__"}, {"arm", "__arm__"}, {"arm", "__ARM_EABI__"}, {"arm", "__ARM_PCS_VFP"}, {"rv64", "__riscv"}, {"ppc", "__powerpc__"}, {"ppc", "__PPC__"}, {"ppc64", "__powerpc__"}, {"ppc64", "__powerpc64__"}, {"ppc64be", "__powerpc__"}, {"ppc64be", "__powerpc64__"}, {"mips", "__mips__"}, {"mipsel", "__mips__"}, {"mips64", "__mips__"}, {"mips64el", "__mips__"}, {"sparc", "__sparc__"}, {"sparc64", "__sparc__"}, {"sparc64", "__arch64__"}, {"alpha", "__alpha__"}, {"m68k", "__m68k__"}, {"hppa", "__hppa__"}, {"hppa64", "__hppa__"}, {"ia64", "__ia64__"}, {"sh4", "__sh__"}, {"i860", "__i860__"}};
  for (auto& a : arch)
    if (isTarget(a.target))
      def(a.macro);
  if (isTarget("rv64"))
    def("__riscv_xlen", "64"), def("__riscv_flen", "64"), def("__riscv_float_abi_double");
  if (isTarget("ppc64") || isTarget("ppc64be"))
    def("_CALL_ELF", "2");
  if (cUnsignedChar(T))
    def("__CHAR_UNSIGNED__");
}

// wchar_t is unsigned in Arm's ABIs (AAPCS32 8.1.1, AAPCS64 10.1.1), not on macOS
bool cUnsignedWchar(const Target& T) {
  return (T.cc == CC_AAPCS32 || T.cc == CC_AAPCS64) && !T.macho;
}

LongDouble cLongDouble(const Target& T) {
  switch (T.cc) {
  case CC_I386: return {96, 4};
  case CC_M68K: return {96, 2};
  case CC_SPARC32: return {128, 8};
  case CC_AAPCS32:
  case CC_O32:
  case CC_PA32:
  case CC_SH4:
  case CC_BPF: return {64, 0};
  case CC_AAPCS64: return {(u8)(T.macho ? 64 : 128), 0};
  default: return {128, 0};
  }
}

u32 cMaxAlign(const Target& T) {
  return T.cc == CC_AAPCS32 || T.cc == CC_O32 || T.cc == CC_SPARC32 || T.cc == CC_PA32 || T.cc == CC_SH4 ? 8 : 16;
}

// char is unsigned in the ABIs of Arm, PowerPC and RISC-V
bool cUnsignedChar(const Target& T) {
  std::string_view n = T.name;
  return n == "arm" || n.substr(0, 5) == "arm64" || n.substr(0, 4) == "rv64" || n.substr(0, 3) == "ppc";
}
