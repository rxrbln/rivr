// rivr - C preprocessor (C11 5.1.1.2 and 6.10)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "c.h"
#include "codegen/m68k/m68k.h"
#include "codegen/mips/mips.h"
#include "codegen/riscv/riscv.h"
#include "codegen/x86/x86.h"
#include "comp/compile.h"
#include <errno.h>
#include <float.h>
#include <sys/stat.h>
#include <unistd.h>

CTry* cSfinaeJmp = nullptr;
CSaved* cSaved = nullptr;

bool cIntSuffix(const char* s, bool& uns, u32* longs) {
  bool u = false;
  u32 l = 0;
  char lc = 0;
  for (; *s; s++)
    if ((*s | 32) == 'u') {
      if (u)
        return false;
      u = true;
    } else if ((*s | 32) == 'l') {
      if (l == 2 || (l == 1 && (*s != lc || (s[-1] | 32) != 'l')))
        return false;
      lc = *s;
      l++;
    } else
      return false;
  uns |= u;
  if (longs)
    *longs += l;
  return true;
}

void cError(const Loc& l, const char* fmt, ...) {
  if (cSfinaeJmp) {
    while (cSaved != cSfinaeJmp->saved) {
      CSaved* s = cSaved;
      cSaved = s->up;
      s->undo(s);
    }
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
    {"...", T_ELLIPSIS}, {"<=>", C_SPACESHIP}, {"<<=", T_SHLEQ}, {">>=", T_SHREQ}, {"->", C_ARROW}, {"++", C_INC}, {"--", C_DEC}, {"<<", T_SHL}, {">>", T_SHR}, {"<=", T_LE}, {">=", T_GE}, {"==", T_EQ}, {"!=", T_NE}, {"&&", T_ANDAND}, {"||", T_OROR}, {"*=", T_STAREQ}, {"/=", T_SLASHEQ}, {"%=", T_PERCENTEQ}, {"+=", T_PLUSEQ}, {"-=", T_MINUSEQ}, {"&=", T_AMPEQ}, {"^=", T_CARETEQ}, {"|=", T_PIPEEQ}, {"%:%:", C_PASTE}, {"%:", C_HASH}, {"<:", T_LBRACK}, {":>", T_RBRACK}, {"<%", T_LBRACE}, {"%>", T_RBRACE}, {"##", C_PASTE}, {"::", C_DCOLON}, {"[", T_LBRACK}, {"]", T_RBRACK}, {"(", T_LPAREN}, {")", T_RPAREN}, {"{", T_LBRACE}, {"}", T_RBRACE}, {".", T_DOT}, {"&", T_AMP}, {"*", T_STAR}, {"+", T_PLUS}, {"-", T_MINUS}, {"~", T_TILDE}, {"!", T_BANG}, {"/", T_SLASH}, {"%", T_PERCENT}, {"<", T_LT}, {">", T_GT}, {"^", T_CARET}, {"|", T_PIPE}, {"?", C_QUEST}, {":", T_COLON}, {";", T_SEMI}, {"=", T_ASSIGN}, {",", T_COMMA}, {"#", C_HASH}};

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
  // a universal character name (C11 6.4.3)
  inline bool isUcn() const { return p + 2 < end && *p == '\\' && (p[1] == 'u' || p[1] == 'U') && (isDigit(p[2]) || ((p[2] | 32) >= 'a' && (p[2] | 32) <= 'f')); }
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
      Loc from = loc;
      from.col = (u32)(p - line) + 1;
      p += 2;
      for (;;) {
        if (p >= end)
          cError(from, "a comment without its end");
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
      if (bol && (c == '#' || (c == '%' && p + 1 < end && p[1] == ':'))) {
        loc.col = (u32)(p - line) + 1;
        p += c == '#' ? 1 : 2;
        return true;
      } else if (idStart(c)) {
        bol = false;
        if (cxx && (c == 'R' || c == 'L' || c == 'U' || c == 'u')) {
          u32 pre = c == 'R' ? 0 : (c == 'u' && p + 1 < end && p[1] == '8') ? 2
                                                                            : 1;
          if (p + pre + 1 < end && p[pre] == 'R' && p[pre + 1] == '"') {
            const char* q = p + pre + 2;
            const char* ds = q;
            while (q < end && *q != '(' && *q != ')' && *q != '\\' && *q != ' ' && *q != '\t' && *q != '\n' && *q != '\r' &&
                   (q - ds) < 16)
              q++;
            if (q < end && *q == '(') {
              std::string_view delim(ds, (size_t)(q - ds));
              q++;
              while (q < end) {
                if (*q == ')' && (size_t)(end - q) > delim.size() + 1 &&
                    std::string_view(q + 1, delim.size()) == delim && q[1 + delim.size()] == '"') {
                  q += 2 + delim.size();
                  break;
                }
                char ch = *q++;
                if (ch == '\r') {
                  if (q < end && *q == '\n')
                    q++;
                  loc.line++;
                  line = q;
                } else if (ch == '\n') {
                  loc.line++;
                  line = q;
                }
              }
              p = q;
              continue;
            }
          }
        }
        while (p < end && idCont(*p))
          p++;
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
          if (p < end)
            take();
        }
        bool closed = false;
        if (cur() == q) {
          take();
          closed = true;
        }
        t.k = closed ? (q == '"' ? (u16)T_STR : (u16)C_CHAR) : (u16)C_OTHER;
        t.s = buf.intern();
      }
      return true;
    }
    if (idStart(c) || isUcn()) {
      while (p < end && idCont(*p))
        p++;
      if (p < end && *p == '\\' && (isSplice() || isUcn())) {
        buf.clear();
        buf.put(std::string_view(s, (size_t)(p - s)));
        for (char ch; idCont(ch = cur()) || isUcn();)
          if (ch == '\\')
            cPutUtf8(buf, cEscape(p));
          else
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
          if (e) {
            char next = cur();
            if (next == '+' || next == '-')
              take();
          }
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
      if (p + l <= end && (l == 1 || (p[1] == q[1] && (l == 2 || (p[2] == q[2] && (l == 3 || p[3] == q[3])))))) {
        // C++ [lex.pptoken]: <:: is < and :: before anything but : and >
        if (cxx && puncts[j].k == T_LBRACK && l == 2 && p + 3 < end && p[2] == ':' && p[3] != ':' && p[3] != '>')
          continue;
        k = puncts[j].k;
        n = l;
        break;
      }
    }
    p += n;
    t.k = k;
    t.s = k == C_OTHER || (n > 1 && (*s == '%' || *s == '<' || *s == ':')) ? strtab.intern(s, n) : punctSym[k];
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
  bool active = false;  // its expansion is read: its name in it stays (6.10.3.4p2)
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

// C++'s alternative spellings of operators
void altToken(CTok& t) {
  static constexpr struct {
    std::string_view name;
    u16 op;
  } alts[] = {{"and", T_ANDAND}, {"or", T_OROR}, {"not", T_BANG}, {"bitand", T_AMP}, {"bitor", T_PIPE}, {"xor", T_CARET}, {"compl", T_TILDE}, {"and_eq", T_AMPEQ}, {"or_eq", T_PIPEEQ}, {"xor_eq", T_CARETEQ}, {"not_eq", T_NE}};
  if (t.k != T_IDENT)
    return;
  std::string_view sv = S(t.s);
  for (const auto& a : alts)
    if (sv == a.name) {
      t.k = a.op;
      return;
    }
}

struct PP {
  const Target* target = nullptr;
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
    Macro* m = nullptr;          // expanded, active until the end
    const CTok* name = nullptr;  // of an object-like one: the tokens are its body's
    Vec<CTok>* own = nullptr;    // holds the tokens
  };
  Vec<Src> srcs;
  Vec<Vec<CTok>*> buffers;  // unused ones
  bool gap = false;         // white space came before a macro that gave nothing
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
  Vec<Pair<Sym, Macro*>> pushed;  // #pragma push_macro
  Vec<Sym> guardOf;               // by pathSym: 0 = none, ONCE_GUARD = #pragma once, else guard macro Sym
  u32 counter = 0, depth = 0, macroDepth = 0;
  static constexpr u64 MAX_EXP_TOKENS = 64ull << 20;
  u64 expTokens = 0;
  Sym punctSym[C_OTHER + 1] = {};
  Sym sDefined, sVaArgs, sVaOpt, sHasInclude, sHasNext;
  Sym sEmbed, sHasEmbed;
  u32 inArgs = 0;  // of macro calls
  Sym sHasBuiltin, sHasAttr, sHasCAttr, sHasCppAttr, sHasFeature, sHasExt, sIsIdent;
  Sym sIf, sIfdef, sIfndef, sElif, sElifdef, sElifndef, sElse, sEndif;
  Sym sInclude, sIncludeNext, sImport, sDefine, sUndef, sPragma, sOnce, sError, sWarning, sLine, sIdent;
  Sym sPack, sPush, sPop, sPushMacro, sPopMacro, sPragmaOp, sAttribute;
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
    sEmbed = strtab.intern("embed");
    sHasEmbed = strtab.intern("__has_embed");
    sHasBuiltin = strtab.intern("__has_builtin");
    sHasAttr = strtab.intern("__has_attribute");
    sHasCAttr = strtab.intern("__has_c_attribute");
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
    sPushMacro = strtab.intern("push_macro");
    sPopMacro = strtab.intern("pop_macro");
    sPragmaOp = strtab.intern("_Pragma");
    sAttribute = strtab.intern("__attribute__");
    special("__FILE__", SP_FILE);
    special("__LINE__", SP_LINE);
    special("__COUNTER__", SP_COUNTER);
    special("__DATE__", SP_DATE);
    special("__TIME__", SP_TIME);
  }
  ~PP() {
    while (srcs.n)
      pop();
    for (Vec<CTok>* b : buffers)
      delete b;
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
  Src& push(Vec<CTok>& v) {
    Vec<CTok>* b = buffers.n ? buffers.back() : new Vec<CTok>;
    if (buffers.n)
      buffers.pop();
    std::swap(*b, v);
    Src& s = srcs.add();
    s.p = b->p;
    s.n = b->n;
    s.own = b;
    return s;
  }
  void back(const CTok& t) {
    Vec<CTok> v;
    v.push(t);
    push(v);
  }
  void pop() {
    Src& s = srcs.back();
    if (s.m)
      s.m->active = false;
    if (s.own) {
      s.own->clear();
      buffers.push(s.own);
    }
    srcs.pop();
  }
  // the next token; the source of the last one is on srcs until then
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
        if (s.name) {
          t.loc = s.name->loc;
          t.nl = s.at == 1 && s.name->nl;
          if (s.at == 1)
            t.sp = s.name->sp;
        }
        return t;
      }
      if (s.barrier)
        break;
      pop();
    }
    return CTok();
  }
  // the next one behind directives, which may also be within a macro's arguments
  CTok fetch() {
    for (;;) {
      CTok t = raw();
      if (!srcs.n || !srcs.back().f)
        return t;
      if (t.k != C_HASH || !t.nl) {
        spoilGuard(srcs.back().f);
        return t;
      }
      directive();
    }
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

  static Sym pathKey(const char* path, const struct stat* st = nullptr) {
    struct stat bufSt;
    if (!st && stat(path, &bufSt) == 0)
      st = &bufSt;
    if (st && st->st_ino) {
      char buf[48];
      snprintf(buf, sizeof buf, "%llu:%llu", (unsigned long long)st->st_dev, (unsigned long long)st->st_ino);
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
  void include(const char* path, const Loc& l, Sym pathSym = 0) {
    // a header of mutually including files without guards
    const u32 maxDepth = 200;
    if (++depth > maxDepth)
      cError(l, "#include nested too deeply");
    if (!pathSym)
      pathSym = pathKey(path);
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
  static bool exists(const char* p, struct stat* out = nullptr) {
    struct stat st;
    if (stat(p, &st) != 0 || S_ISDIR(st.st_mode))
      return false;
    if (out)
      *out = st;
    return true;
  }
  // the header's path: the includer's directory for "name", then the search
  // path; after: the directories behind the includer's (#include_next)
  const char* find(std::string_view name, bool quote, const char* from, bool after, Sym* key = nullptr) {
    auto found = [&](const StrBuf& b, const struct stat& st) {
      const char* p = S(b.intern());
      if (key)
        *key = pathKey(p, &st);
      return p;
    };
    struct stat st;
    StrBuf b;
    if (name.size() && name[0] == '/') {
      b.put(name);
      return exists(b.c_str(), &st) ? found(b, st) : nullptr;
    }
    std::string_view dir(from);
    size_t cut = dir.rfind('/');
    dir = cut == std::string_view::npos ? std::string_view(".") : dir.substr(0, cut);
    if (quote && !after) {
      b.put(dir).put('/').put(name);
      if (exists(b.c_str(), &st))
        return found(b, st);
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
      if (exists(b.c_str(), &st))
        return found(b, st);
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
      if (s.size() < 2 || s[0] != '"' || s.back() != '"')
        return false;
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

  // --- #embed (C23 6.10.4) ---
  struct Embed {
    Sym bytes = 0;
    u32 n = 0;
    Vec<CTok> prefix, suffix, ifEmpty;
  };
  // what the header name and parameters v give, as __has_embed says it: 0 nothing
  // (with ask also for unknown parameters, else an error), 1 bytes, 2 none
  char embedOf(Vec<CTok>& v, const Loc& l, bool ask, Embed& e) {
    StrBuf name;
    bool quote = false;
    if (!headerName(v, name, quote))
      cError(l, "#embed needs \"FILE\" or <FILE>");
    u32 k = 0;
    while (!quote && v[k].k != T_GT)
      k++;
    u64 limit = ~0ull;
    for (k++; k < v.n;) {
      const CTok& p = v[k];
      StrBuf nm;
      for (; k < v.n && (v[k].k == T_IDENT || v[k].k == C_DCOLON || v[k].k == T_COLON); k++)
        nm.put(S(v[k].s));
      std::string_view n = nm.sv();
      if (n.size() > 4 && n.substr(0, 2) == "__" && n.substr(n.size() - 2) == "__")
        n = n.substr(2, n.size() - 4);
      Vec<CTok> arg;
      const bool args = k < v.n && v[k].k == T_LPAREN;
      for (u32 nest = 0; args && k < v.n;) {
        nest += v[k].k == T_LPAREN;
        nest -= v[k].k == T_RPAREN;
        if (!nest)
          break;
        arg.push(v[k++]);
      }
      if (args && k++ >= v.n)
        cError(p.loc, "unbalanced '('");
      Vec<CTok>* to = n == "prefix" ? &e.prefix : n == "suffix" ? &e.suffix
                                              : n == "if_empty" ? &e.ifEmpty
                                                                : nullptr;
      if (!args || (!to && n != "limit")) {
        if (ask)
          return 0;
        cError(p.loc, "unknown #embed parameter '%s'", nm.size() ? nm.c_str() : S(p.s));
      }
      if (to) {
        to->clear();
        for (u32 j = 1; j < arg.n; j++)
          to->push(arg[j]);
        continue;
      }
      arg.push(mkTok(p, T_RPAREN, ")"));
      Vec<CTok> x;
      expandAll(arg, x);
      Cond c{x, 0, p.loc, 0, unsignedChar, c23, cxx};
      Val r = c.tern(true);
      if (c.at < x.n || (!r.uns && (i64)r.v < 0))
        cError(p.loc, "limit needs a constant that is not negative");
      limit = r.v;
    }
    const char* path = find(name.sv(), quote, curFile()->path, false);
    FILE* in = path ? fopen(path, "rb") : nullptr;
    if (!in && ask)
      return 0;
    if (!in)
      cError(l, "'%s' not found", name.c_str());
    // it may be a device without an end
    StrBuf bytes;
    char part[64 * 1024];
    for (u64 want = ask && limit ? 1 : limit; want;) {
      size_t n = fread(part, 1, want < sizeof part ? (size_t)want : sizeof part, in);
      if (!n)
        break;
      if (n > INT32_MAX - (size_t)bytes.size()) {
        fclose(in);
        cError(l, "'%s' is too large", path);
      }
      bytes.put(std::string_view(part, n));
      want -= n;
    }
    const bool failed = ferror(in);
    fclose(in);
    if (failed)
      cError(l, "cannot read '%s'", path);
    e.n = bytes.size();
    e.bytes = e.n && !ask ? strtab.intern(bytes.sv()) : 0;
    return e.n ? 1 : 2;
  }
  void embed(Vec<CTok>& v, const CTok& at) {
    Embed e;
    Vec<CTok> out;
    if (embedOf(v, at.loc, false, e) == 1) {
      out = std::move(e.prefix);
      CTok t = at;
      t.k = C_EMBED;
      t.s = e.bytes;
      if (inArgs)
        embedTokens(t, out);
      else
        out.push(t);
      for (const CTok& x : e.suffix)
        out.push(x);
    } else {
      out = std::move(e.ifEmpty);
    }
    for (CTok& x : out)
      x.nl = false;
    if (out.n)
      push(out);
  }
  void embedTokens(const CTok& t, Vec<CTok>& out) {
    const char* p = S(t.s);
    for (u32 k = 0, n = strtab.len(t.s); k < n; k++) {
      if (k)
        out.push(mkTok(t, T_COMMA, ","));
      out.push(mkTok(t, C_NUM, S(strtab.internf("%u", (u8)p[k]))));
    }
  }
  // does an element of an initializer list start behind out (as the one token C_EMBED)?
  static bool atElement(const Vec<CTok>& out) {
    if (!out.n || (out[out.n - 1].k != T_LBRACE && out[out.n - 1].k != T_COMMA))
      return false;
    u32 nest = 0;
    for (u32 k = out.n; k-- > 0;)
      if (u16 t = out[k].k; t == T_RBRACE || t == T_RPAREN || t == T_RBRACK)
        nest++;
      else if ((t == T_LBRACE || t == T_LPAREN || t == T_LBRACK) && !nest--)
        return t == T_LBRACE && k && out[k - 1].k != T_IDENT;
    return false;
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
    a = t;
  }
  // v with all its macros replaced, as if it were the rest of the input
  void expandAll(Vec<CTok>& v, Vec<CTok>& out) {
    bool before = gap;
    gap = false;
    Src& s = srcs.add();
    s.p = v.p;
    s.n = v.n;
    s.barrier = true;
    u32 base = srcs.n;
    for (CTok t = next(); t.k != T_EOF; t = next())
      out.push(t);
    while (srcs.n >= base)
      pop();
    gap = before;
  }
  // the arguments of a call; false for ones without the variable ones (GNU)
  bool args(Macro* m, const CTok& name, Vec<Vec<CTok>>& out) {
    out.add();
    inArgs++;
    u32 nest = 0;
    for (;;) {
      CTok t = fetch();
      if (t.k == T_EOF)
        cError(name.loc, "unterminated call of macro '%s'", S(name.s));
      if (t.k == T_RPAREN && !nest)
        break;
      if (t.k == T_COMMA && !nest && !(m->dots && out.n == m->params.n)) {
        out.add();
        continue;
      }
      nest += t.k == T_LPAREN;
      nest -= t.k == T_RPAREN;
      out.back().push(t);
    }
    inArgs--;
    if (!m->params.n && out.n == 1 && !out[0].n)
      out.clear();
    bool all = !m->dots || (out.n == m->params.n && (out.n > 1 || out[0].n));
    if (m->dots && out.n + 1 == m->params.n)
      out.add();
    if (out.n != m->params.n)
      cError(name.loc, "macro '%s' needs %u arguments, %u given", S(name.s), m->params.n, out.n);
    return all;
  }
  i32 param(Macro* m, const CTok& t) {
    if (t.k == T_IDENT)
      for (u32 k = 0; k < m->params.n; k++)
        if (m->params[k] == t.s)
          return (i32)k;
    return -1;
  }
  void countExp(u64 n, const Loc& l) {
    if ((expTokens += n) > MAX_EXP_TOKENS)
      cError(l, "macro expansion exceeded token limit");
  }
  // the body [from, to) with the arguments in place (6.10.3)
  void subst(Macro* m, u32 from, u32 to, Vec<Vec<CTok>>& av, bool all, Vec<CTok>& out, const Loc& loc,
             Vec<Vec<CTok>>& expArgs, Vec<u8>& hasExp, bool inVaOpt = false) {
    const Vec<CTok>& b = m->body;
    bool glue = false;     // the next token joins the last one
    bool nothing = false;  // ... which was an empty argument
    bool space = false;    // an empty one had white space before it
    auto expandArg = [&](u32 p) -> const Vec<CTok>& {
      if (!hasExp.n) {
        expArgs.resize(av.n);
        hasExp.resize(av.n);
      }
      if (!hasExp[p]) {
        hasExp[p] = 1;
        if (av[p].n)
          expandAll(av[p], expArgs[p]);
      }
      return expArgs[p];
    };
    auto add = [&](const CTok& t) {
      countExp(1, loc);
      if (glue && out.n && !nothing && cxx && out.back().k == T_STR && t.k == T_IDENT) {
        out.push(t);  // a user-defined literal's suffix is a token of its own
        out.back().sp = false;
      } else if (glue && out.n && !nothing) {
        paste(out.back(), t);
      } else {
        out.push(t);
        out.back().sp |= space;
      }
      glue = nothing = space = false;
    };
    auto addAll = [&](const Vec<CTok>& v, const CTok& at) {
      if (v.n > 1)
        countExp(v.n - 1, loc);
      for (u32 j = 0; j < v.n; j++)
        if (j) {
          out.push(v[j]);
        } else {
          CTok x = v[j];
          x.sp = at.sp;
          add(x);
        }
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
          if (!all)
            out.pop();
          Vec<CTok>& a = av[(u32)p];
          if (a.n) {
            if (k + 1 < to && b[k + 1].k == C_PASTE) {
              countExp(a.n, loc);
              for (const CTok& x : a)
                out.push(x);
            } else {
              const Vec<CTok>& e = expandArg((u32)p);
              if (!e.n) {
                space |= a[0].sp;
              } else {
                countExp(e.n, loc);
                u32 at = out.n;
                for (const CTok& x : e)
                  out.push(x);
                out[at].sp |= a[0].sp;
              }
            }
          }
        }
        continue;
      }
      if (m->dots && t.k == T_IDENT && t.s == sVaOpt && k + 1 < to && b[k + 1].k == T_LPAREN) {
        if (inVaOpt)
          cError(t.loc, "__VA_OPT__ cannot be nested");
        u32 nest = 0, e = k + 1;
        for (; e < to; e++) {
          nest += b[e].k == T_LPAREN;
          if (b[e].k == T_RPAREN && !--nest)
            break;
        }
        if (e >= to)
          cError(t.loc, "unterminated __VA_OPT__");
        Vec<CTok> v;
        if (av.back().n && expandArg(av.n - 1).n)
          subst(m, k + 2, e, av, all, v, loc, expArgs, hasExp, true);
        if (!v.n) {
          nothing = e + 1 < to && b[e + 1].k == C_PASTE && !(glue && out.n && !nothing);
          glue = false;
          space |= t.sp;
        }
        addAll(v, t);
        k = e;
        continue;
      }
      i32 p = param(m, t);
      if (p < 0) {
        add(t);
        continue;
      }
      bool joined = glue || (k + 1 < to && b[k + 1].k == C_PASTE);
      const Vec<CTok>& v = joined ? av[(u32)p] : expandArg((u32)p);
      if (!v.n) {
        // an empty operand of ##: the other one stays as it is
        nothing = k + 1 < to && b[k + 1].k == C_PASTE && !(glue && out.n && !nothing);
        glue = false;
        space |= t.sp;
      }
      addAll(v, t);
    }
  }
  void subst(Macro* m, u32 from, u32 to, Vec<Vec<CTok>>& av, bool all, Vec<CTok>& out, const Loc& loc) {
    Vec<Vec<CTok>> expArgs;
    Vec<u8> hasExp;
    subst(m, from, to, av, all, out, loc, expArgs, hasExp);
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
      countExp(m->body.n ? m->body.n : 1, t.loc);
      gap |= !m->body.n && (t.sp || t.nl);
      if (!m->body.n)
        return true;
      Src& s = srcs.add();
      s.p = m->body.p;
      s.n = m->body.n;
      s.name = A.make<CTok>(t);
      s.m = m;
      m->active = true;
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
    bool all = true;
    if (m->func) {
      CTok n = fetch();
      if (n.k != T_LPAREN) {
        if (n.k != T_EOF)
          back(n);
        return false;
      }
      all = args(m, t, av);
    }
    countExp(1, t.loc);
    subst(m, 0, m->body.n, av, all, out, t.loc);
    for (CTok& x : out) {
      x.loc = t.loc;
      x.nl = false;
    }
    if (!out.n)
      return gap |= t.sp || t.nl, true;
    out[0].sp = t.sp;
    out[0].nl = t.nl;
    push(out).m = m;
    m->active = true;
    return true;
  }
  static void spoilGuard(File* f) {
    if (f->guardState == 0 || f->guardState == 2)
      f->guardState = 3;
  }
  CTok next() {
    for (;;) {
      CTok t = fetch();
      t.sp |= gap;
      gap = false;
      Macro* m = t.k == T_IDENT && !t.noexp ? macro(t.s) : nullptr;
      if (!m)
        return t;
      if (m->active) {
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
        const char* start = bin ? s + 2 : s;
        char* e;
        errno = 0;
        r.v = strtoull(start, &e, bin ? 2 : 0);
        if (e == start)
          cError(x.loc, "'%s' is no integer constant", s);
        if (errno)
          cError(x.loc, "'%s' is too large", s);
        if (std::string_view x = e; !cxx && x.size() > 1) {
          bool un = (x[0] | 32) == 'u', back = !un && (x.back() | 32) == 'u';
          x = x.substr(un, x.size() - un - back);
          if (x == "wb" || x == "WB") {
            r.uns = un || back;
            e += strlen(e);
          }
        }
        if (!cIntSuffix(e, r.uns))
          cError(x.loc, "'%s' is no integer constant", s);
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
    return s == sHasInclude || s == sHasNext || s == sHasEmbed || s == sHasBuiltin || s == sHasAttr || s == sHasCppAttr || (s == sHasCAttr && !cxx) ||
           s == sHasFeature || s == sHasExt || s == sIsIdent;
  }

  // the version of a standard attribute [[n]] (C23 6.7.13.2, [cpp.cond]), null for others
  const char* standardAttribute(std::string_view n) const {
    static constexpr struct {
      std::string_view name;
      const char *c, *cxx;
    } as[] = {{"deprecated", "201904L", "201309L"}, {"fallthrough", "201910L", "201603L"}, {"maybe_unused", "202106L", "201603L"}, {"nodiscard", "202003L", "201907L"}, {"noreturn", "202202L", "200809L"}, {"_Noreturn", "202202L", nullptr}, {"unsequenced", "202207L", nullptr}, {"reproducible", "202207L", nullptr}, {"likely", nullptr, "201803L"}, {"unlikely", nullptr, "201803L"}, {"no_unique_address", nullptr, "201803L"}, {"carries_dependency", nullptr, "200809L"}, {"assume", nullptr, "202207L"}};
    if (n.size() > 4 && n.substr(0, 2) == "__" && n.substr(n.size() - 2) == "__")
      n = n.substr(2, n.size() - 4);
    for (auto& a : as)
      if (n == a.name)
        return cxx ? a.cxx : a.c;
    return nullptr;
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
        const char* since = "1";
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
        } else if (at.s == sHasInclude || at.s == sHasNext || at.s == sHasEmbed) {
          Vec<CTok> h;
          for (u32 nest = 0; k < in.n && (in[k].k != T_RPAREN || nest); k++) {
            nest += in[k].k == T_LPAREN;
            nest -= in[k].k == T_RPAREN;
            h.push(in[k]);
          }
          StrBuf name;
          bool quote = false;
          if (at.s == sHasEmbed) {
            Embed e;
            const char has = embedOf(h, at.loc, true, e);
            yes = has;
            since = has == 2 ? "2" : "1";
          } else
            yes = headerName(h, name, quote) && find(name.sv(), quote, curFile()->path, at.s == sHasNext);
        } else {
          // NAME or, of an attribute, SCOPE::NAME
          Sym arg = 0, scope = 0;
          for (u32 nest = 0; k < in.n && (in[k].k != T_RPAREN || nest); k++) {
            nest += in[k].k == T_LPAREN;
            nest -= in[k].k == T_RPAREN;
            if (!nest && in[k].k == T_IDENT) {
              scope = arg;
              arg = in[k].s;
            }
          }
          std::string_view sv = arg ? S(arg) : std::string_view();
          if (at.s == sHasBuiltin)
            yes = arg && cHasBuiltin(arg, *target, cxx);
          else if (at.s == sHasAttr)
            yes = cHasAttribute(sv, *target, cxx);
          else if (at.s == sHasCAttr || at.s == sHasCppAttr)
            yes = !scope ? (since = standardAttribute(sv)) != nullptr
                         : (std::string_view(S(scope)) == "gnu" || std::string_view(S(scope)) == "__gnu__") && cHasAttribute(sv, *target, cxx);
          else if (at.s == sIsIdent)
            yes = true;
        }
        out.push(mkTok(at, C_NUM, yes ? since : "0"));
      }
    };
    foldFeatureOps(v, w);
    expandAll(w, e);
    Vec<CTok> e2;
    foldFeatureOps(e, e2);
    if (cxx)
      for (CTok& tk : e2)
        altToken(tk);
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
  // push_macro("NAME"), pop_macro("NAME"): the definition of NAME, or that it has none
  void pragmaMacro(const Vec<CTok>& v, const Loc& l) {
    std::string_view s = v.n > 2 && v[2].k == T_STR ? S(v[2].s) : std::string_view();
    if (v.n < 4 || v[1].k != T_LPAREN || s.size() < 3 || s[0] != '"' || v[3].k != T_RPAREN)
      cError(l, "malformed #pragma %s", S(v[0].s));
    Sym name = strtab.intern(s.substr(1, s.size() - 2));
    if (isSym(v[0], sPushMacro)) {
      pushed.push(makePair(name, macro(name)));
      return;
    }
    u32 n = pushed.n;
    while (n && pushed[n - 1].first != name)
      n--;
    if (!n)
      return;
    define(name, pushed[n - 1].second);
    for (; n < pushed.n; n++)
      pushed[n - 1] = pushed[n];
    pushed.pop();
  }
  // pack(), pack(N), pack(push|pop[, NAME][, N]), its macros replaced; other pragmas are ignored
  void pragma(Vec<CTok>& in, const Loc& l) {
    if (in.n && (isSym(in[0], sPushMacro) || isSym(in[0], sPopMacro)))
      pragmaMacro(in, l);
    if (!in.n || !isSym(in[0], sPack))
      return;
    Vec<CTok> v;
    expandAll(in, v);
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
      Sym p = 0;
      const char* path = find(name.sv(), quote, f->path, isSym(d, sIncludeNext), &p);
      if (!path)
        cError(d.loc, "'%s' not found", name.c_str());
      Sym g = getGuard(p);
      if (g == ONCE_GUARD || (g && macro(g)))
        return;
      include(path, d.loc, p);
    } else if (isSym(d, sEmbed)) {
      spoilGuard(f);
      Vec<CTok> w;
      restOfLine(w);
      embed(w, d);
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
      if (v.n && isSym(v[0], sOnce)) {
        setGuard(f->pathSym, ONCE_GUARD);
      } else {
        spoilGuard(f);
        pragma(v, d.loc);
      }
    } else if (isSym(d, sError) || isSym(d, sWarning)) {
      spoilGuard(f);
      restOfLine(v);
      StrBuf b;
      spell(v, b);
      if (isSym(d, sError))
        cError(d.loc, "#error %s", b.c_str());
      else
        warnAt(W_CPP, d.loc, "#warning %s", b.c_str());
    } else if (isSym(d, sLine) || d.k == C_NUM) {
      spoilGuard(f);
      if (d.k == C_NUM)  // # N "FILE", as preprocessed files have them
        v.push(d);
      restOfLine(v);
      line(v, d.loc);
    } else if (isSym(d, sIdent)) {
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
  for (; *p && *p != '\''; n++) {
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

void cPutUtf8(StrBuf& b, u32 c) {
  if (c < 0x80) {
    b.put((char)c);
    return;
  }
  u32 n = c >= 0x10000 ? 3 : c >= 0x800 ? 2
                                        : 1;
  b.put((char)(0xff00 >> (n + 1) | c >> 6 * n));
  while (n--)
    b.put((char)(0x80 | (c >> 6 * n & 0x3f)));
}

u32 cEscape(const char*& p) {
  p++;
  if (!*p)
    return 0;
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
                 const Vec<const char*>& includes, Vec<CTok>& out, Vec<PackAt>& packs, const Target& T, bool c23, bool cxx) {
  PP pp(dirs);
  pp.target = &T;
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
    Sym p = 0;
    struct stat st;
    const char* found = pp.exists(inc, &st) ? (p = PP::pathKey(inc, &st), inc) : pp.find(inc, true, path, false, &p);
    if (!found)
      cError(Loc(), "cannot find header '%s'", inc);
    pp.include(found, Loc(), p);
  }
  // what C++ declares by itself, called where no malloc is known
  if (const Macro* h = cxx ? pp.macro(strtab.intern("__STDC_HOSTED__")) : nullptr; h && h->body.n == 1 && std::string_view(S(h->body[0].s)) == "0") {
    Sym p = 0;
    if (const char* found = pp.find("__new.h", true, path, false, &p))
      pp.include(found, Loc(), p);
  }
  out.reserve(4096);
  for (t = pp.next(); t.k != T_EOF; t = pp.next()) {
    if (t.k == C_EMBED && (cxx || !PP::atElement(out))) {
      pp.embedTokens(t, out);
      continue;
    }
    if (out.n && out.back().k == C_EMBED && t.k != T_COMMA && t.k != T_RBRACE) {
      CTok e = out.back();
      out.pop();
      pp.embedTokens(e, out);
    }
    if (PP::isSym(t, pp.sPragmaOp)) {
      pp.pragmaOp(t.loc);
      continue;
    }
    if (pp.pack != (packs.n ? packs.back().al : 0))
      packs.push(PackAt{out.n, pp.pack});
    if (cxx)
      altToken(t);
    out.push(t);
  }
}

u32 cIntBits(const Target& T, CInt t) {
  switch (t & ~1) {
  case C_SCHAR: return 8;
  case C_SHORT: return 16;
  case C_INT: return T.wordBits() == 16 ? 16 : 32;
  case C_LONG: return T.ptrBits() == 64 && !T.pe ? 64 : 32;
  default: return 64;
  }
}

// as the system's compilers have them: GCC with glibc or newlib (Blackfin), clang on macOS;
// wchar_t is unsigned in Arm's ABIs (AAPCS32 8.1.1, AAPCS64 10.1.1)
CIntTypes cIntTypes(const Target& T) {
  const bool l64 = cIntBits(T, C_LONG) == 64, i16 = cIntBits(T, C_INT) == 16, newlib = T.cc == CC_BFIN;
  CIntTypes t;
  t.diff = l64 || newlib || T.cc == CC_AVR32 ? C_LONG : T.ptrBits() == 64 ? C_LLONG
                                                                          : C_INT;
  t.intptr = T.macho ? C_LONG : t.diff;
  t.size = cUnsigned(t.intptr);
  t.intmax = l64 ? C_LONG : C_LLONG;
  if (T.pe)
    t.wchar = C_USHORT;
  else if (T.macho)
    t.wchar = C_INT;
  else if (T.cc == CC_AAPCS32 || T.cc == CC_AAPCS64)
    t.wchar = C_UINT;
  else if (T.ptrBits() == 32 && (T.cc == CC_I386 || T.cc == CC_SYSV_X64 || T.cc == CC_PPC32 || T.cc == CC_M68K || T.cc == CC_PA32 || T.cc == CC_SH4))
    t.wchar = C_LONG;
  else
    t.wchar = C_INT;
  t.wint = T.pe ? C_USHORT : T.macho ? C_INT
                                     : C_UINT;
  t.int16 = i16 ? C_INT : C_SHORT;
  t.int32 = i16 || newlib ? C_LONG : C_INT;
  t.int64 = l64 && !T.macho ? C_LONG : C_LLONG;
  t.fast8 = newlib ? C_INT : C_SCHAR;
  t.fast16 = T.macho ? C_SHORT : l64 ? C_LONG
                                     : C_INT;
  t.fast32 = i16 || (l64 && !T.macho) ? C_LONG : C_INT;
  t.sigAtomic = i16 ? C_SCHAR : C_INT;
  return t;
}

// the integer types with their sizes, limits, widths and constants' suffixes
static void cIntMacros(const Target& T, StrBuf& out) {
  static const char* const spelled[] = {"signed char", "unsigned char", "short int", "short unsigned int", "int",
                                        "unsigned int", "long int", "long unsigned int", "long long int", "long long unsigned int"};
  const CIntTypes ct = cIntTypes(T);
  auto unsign = [&](CInt t) { return (t & 1) && cIntBits(T, t) >= cIntBits(T, C_INT) ? "U" : ""; };
  auto suffix = [&](CInt t) { return t >= C_LLONG ? "LL" : t >= C_LONG ? "L"
                                                                       : ""; };
  // __[U]NAME[n]WHAT
  auto name = [&](CInt t, const char* s, u32 n, const char* what) -> StrBuf& {
    out.put(t & 1 && *s == 'I' ? "__U" : "__").put(s);
    return (n ? out.putU64(n) : out).put(what);
  };
  auto limits = [&](const char* s, CInt t, u32 n = 0) {
    name(t, s, n, "_MAX__ ").putU64(~0ull >> (64 - cIntBits(T, t) + !(t & 1))).put(unsign(t)).put(suffix(t)).put('\n');
    name(t, s, n, "_WIDTH__ ").putU64(cIntBits(T, t)).put('\n');
  };
  auto type = [&](const char* s, CInt t, u32 n = 0) {
    name(t, s, n, "_TYPE__ ").put(spelled[t]).put('\n');
    limits(s, t, n);
  };
  auto pair = [&](const char* s, CInt t, u32 n = 0) { type(s, t, n), type(s, cUnsigned(t), n); };
  auto constant = [&](const char* s, CInt t, u32 n = 0) {
    const bool bare = !*unsign(t) && !*suffix(t);
    name(t, s, n, "_C(c) c").put(bare ? "" : " ## ").put(unsign(t)).put(suffix(t)).put('\n');
  };
  auto exact = [&](const char* s, CInt t, u32 n = 0) { pair(s, t, n), constant(s, t, n), constant(s, cUnsigned(t), n); };
  auto minimum = [&](const char* s, CInt t) {
    name(C_INT, s, 0, "_MIN__ ");
    if (t & 1)
      out.put('0').put(unsign(t)).put('\n');
    else
      out.put("(-__").put(s).put("_MAX__ - 1)\n");
  };
  auto bytes = [&](const char* s, CInt t) { out.put("__SIZEOF_").put(s).put("__ ").putU64(cIntBits(T, t) / 8).put('\n'); };
  limits("SCHAR", C_SCHAR);
  limits("SHRT", C_SHORT), bytes("SHORT", C_SHORT);
  limits("INT", C_INT), bytes("INT", C_INT);
  limits("LONG", C_LONG), bytes("LONG", C_LONG);
  limits("LONG_LONG", C_LLONG), bytes("LONG_LONG", C_LLONG);
  const CInt fixed[] = {C_SCHAR, ct.int16, ct.int32, ct.int64}, fast[] = {ct.fast8, ct.fast16, ct.fast32, ct.int64};
  for (u32 k = 0; k < countof(fixed); k++) {
    exact("INT", fixed[k], 8 << k);
    pair("INT_LEAST", fixed[k], 8 << k);
    pair("INT_FAST", fast[k], 8 << k);
  }
  exact("INTMAX", ct.intmax);
  pair("INTPTR", ct.intptr);
  type("SIZE", ct.size), bytes("SIZE_T", ct.size), bytes("POINTER", ct.size);
  type("PTRDIFF", ct.diff), bytes("PTRDIFF_T", ct.diff);
  type("WCHAR", ct.wchar), minimum("WCHAR", ct.wchar), bytes("WCHAR_T", ct.wchar);
  type("WINT", ct.wint), minimum("WINT", ct.wint), bytes("WINT_T", ct.wint);
  type("SIG_ATOMIC", ct.sigAtomic), minimum("SIG_ATOMIC", ct.sigAtomic);
  out.put("__CHAR16_TYPE__ ").put(spelled[cUnsigned(ct.int16)]).put('\n');
  out.put("__CHAR32_TYPE__ ").put(spelled[cUnsigned(ct.int32)]).put('\n');
}

void cPredefine(const Target& T, StrBuf& out, u32 cStd, bool cxx, u32 cxxStd) {
  auto def = [&](const char* n, const char* v = "1") { out.put(n).put(' ').put(v).put('\n'); };
  std::string_view n = T.name;
  auto isTarget = [&](std::string_view p) {
    return n == p || (n.size() > p.size() && n.substr(0, p.size()) == p && n[p.size()] == '-');
  };
  const bool p64 = T.ptrBits() == 64, l64 = cIntBits(T, C_LONG) == 64, i16 = cIntBits(T, C_INT) == 16;
  bool atomics = hasAtomics(T.features);
  for (const char* s : {"__STDC__", "__STDC_HOSTED__", "__rivr__"})
    def(s);
  if (!T.tls.set)
    def("__STDC_NO_THREADS__");
  // the level of GNU C whose builtins and extensions programs and headers may take for
  // granted: GCC 7.5 (before __builtin_tgmath); not on Windows
  // a zero as wide as a pointer
  if (cxx)
    def("__null", p64 && !l64 ? "0LL" : i16 ? "0"
                                            : "0L");
  if (!T.pe) {
    def("__GNUC__", "7");
    def("__GNUC_MINOR__", "5");
    def("__GNUC_PATCHLEVEL__", "0");
    def("__GNUC_STDC_INLINE__");
    def("__USER_LABEL_PREFIX__", T.macho ? "_" : "");
    def("__VERSION__", "\"7.5.0 rivr\"");
    if (cxx)
      def("__GNUG__", "7");
  }
  def("__STDC_EMBED_NOT_FOUND__", "0");
  def("__STDC_EMBED_FOUND__", "1");
  def("__STDC_EMBED_EMPTY__", "2");
  if (!atomics)
    def("__STDC_NO_ATOMICS__");
  // the memory orders of the __atomic builtins
  const char* orders[] = {"__ATOMIC_RELAXED", "__ATOMIC_CONSUME", "__ATOMIC_ACQUIRE", "__ATOMIC_RELEASE", "__ATOMIC_ACQ_REL", "__ATOMIC_SEQ_CST"};
  for (u32 k = 0; k < countof(orders); k++)
    out.put(orders[k]).put(' ').putU64(k).put('\n');
  // stdatomic.h's lock-free: atomic instructions (SPARC V7/V8's helpers take a lock)
  if (cxx) {
    def("_GNU_SOURCE", "1");
    def("__EXCEPTIONS", "1");
    def("__cpp_exceptions", "199711L");
    def("__cpp_threadsafe_static_init", "200806L");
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
      def("__cpp_aligned_new", "201606L");
      out.put("__STDCPP_DEFAULT_NEW_ALIGNMENT__ ").putU64(cNewAlign(T)).put('\n');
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
  } else if (cStd >= 1999)
    def("__STDC_VERSION__", cStd >= 2023 ? "202311L" : cStd >= 2017 ? "201710L"
                                                   : cStd >= 2011   ? "201112L"
                                                                    : "199901L");
  def("__CHAR_BIT__", "8");
  cIntMacros(T, out);
  const u32 maxAtom = (T.features & (FT_ATOMIC | FT_CAS)) ? T.wordBits() / 8 : 0;
  auto lockFree = [&](u32 sz) { return sz <= maxAtom ? "2" : "0"; };
  def("__GCC_ATOMIC_TEST_AND_SET_TRUEVAL", "1");
  def("__GCC_ATOMIC_BOOL_LOCK_FREE", lockFree(1));
  def("__GCC_ATOMIC_CHAR_LOCK_FREE", lockFree(1));
  def("__GCC_ATOMIC_CHAR8_T_LOCK_FREE", lockFree(1));
  def("__GCC_ATOMIC_CHAR16_T_LOCK_FREE", lockFree(2));
  def("__GCC_ATOMIC_CHAR32_T_LOCK_FREE", lockFree(4));
  def("__GCC_ATOMIC_WCHAR_T_LOCK_FREE", lockFree(cIntBits(T, cIntTypes(T).wchar) / 8));
  def("__GCC_ATOMIC_SHORT_LOCK_FREE", lockFree(2));
  def("__GCC_ATOMIC_INT_LOCK_FREE", lockFree(i16 ? 2 : 4));
  def("__GCC_ATOMIC_LONG_LOCK_FREE", lockFree(l64 ? 8 : 4));
  def("__GCC_ATOMIC_LLONG_LOCK_FREE", lockFree(8));
  def("__GCC_ATOMIC_POINTER_LOCK_FREE", lockFree(T.ptrBits() / 8));
  if (T.pe) {
    def("_WIN32");
    if (p64)
      def("_WIN64");
    // the Windows compilers' keywords, as MinGW's gcc has them
    def("__declspec(x)", "__attribute__((x))");
    def("__int8", "char");
    def("__int16", "short");
    def("__int32", "int");
    def("__int64", "long long");
    // and what Microsoft's own headers need (without them no unnamed structs, no POSIX names)
    def("_MSC_EXTENSIONS");
    def("_CRT_DECLARE_NONSTDC_NAMES");
    def("_FORCENAMELESSUNION");
    def("DECLSPEC_SELECTANY", "__declspec(selectany)");
    def("__forceinline", "__inline__ __attribute__((__always_inline__))");
    for (const char* s : {"__pragma(x)", "__ptr32", "__ptr64", "__unaligned", "__w64"})
      def(s, "");
    def(p64 ? "_M_X64" : "_M_IX86", p64 ? "100" : "600");
    if (p64)
      def("_M_AMD64", "100");
    for (const char* s : {"cdecl", "stdcall", "fastcall", "thiscall"})
      for (const char* u : {"_", "__"})
        out.put(u).put(s).put(" __attribute__((").put(s).put("))\n");
  } else if (T.macho) {
    def("__APPLE__");
    def("__MACH__");
    def("__APPLE_CC__");
    if (isTarget("arm64-macos"))
      def("__arm64__"), def("__arm64");
    if (isTarget("ppc-macos"))
      def("__ppc__"), def("__POWERPC__");
  } else if (T.hunk) {
    for (const char* s : {"__amigaos__", "__amiga__", "__AMIGA__", "__m68k__"})
      def(s);
  } else if (i16) {
    def("__ELF__");
  } else {
    for (const char* s : {"__unix__", "__unix", "__ELF__"})
      def(s);
    if (n.find("-krnl") == std::string_view::npos)
      def("__linux__"), def("__linux"), def("__gnu_linux__");
    // glibc renames functions by these where the compiler is none it knows
    def("__REDIRECT(name,proto,alias)", "name proto __asm__(#alias)");
    def("__ASMNAME(cname)", "cname");
    for (const char* s : {"", "NL"})
      out.put("__REDIRECT_NTH").put(s).put("(name,proto,alias) name proto ").put(cxx ? "__THROW" : "").put(cxx ? s : "").put(" __asm__(#alias) ").put(cxx ? "" : "__THROW").put(cxx ? "" : s).put("\n");
  }
  if (l64)
    def("__LP64__"), def("_LP64");
  if (T.wordBits() == 64) {
    def("__SIZEOF_INT128__", "16");
    // libstdc++'s traits and overloads for it
    if (cxx)
      def("__GLIBCXX_TYPE_INT_N_0", "__int128"), def("__GLIBCXX_BITSIZE_INT_N_0", "128");
  }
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
  auto num = [&](const char* n, u64 v) { out.put(n).put(' ').putU64(v).put('\n'); };
  def("__STDC_UTF_16__");
  def("__STDC_UTF_32__");
  def("__FLT_EVAL_METHOD__", T.excessFloat ? "2" : "0");
  def("__FINITE_MATH_ONLY__", "0");
  def("__FLT_DECIMAL_DIG__", "9");
  def("__DBL_DECIMAL_DIG__", "17");
  def("__DECIMAL_DIG__", "__LDBL_DECIMAL_DIG__");
  // the widths with atomic instructions
  for (u32 b = 1; (T.features & (FT_ATOMIC | FT_CAS)) && b <= T.wordBits() / 8; b *= 2)
    out.put("__GCC_HAVE_SYNC_COMPARE_AND_SWAP_").putU64(b).put(" 1\n");
  num("__SIZEOF_FLOAT__", 4);
  num("__SIZEOF_DOUBLE__", 8);
  num("__SIZEOF_LONG_DOUBLE__", cLongDouble(T).bits / 8);
  if (T.longDouble64 && (isTarget("i386") || isTarget("x86-64") || isTarget("x32")))
    def("__LONG_DOUBLE_64__");
  if (T.longDouble == RF_IBM)
    def("__LONG_DOUBLE_IBM128__", "1"), def("__LONGDOUBLE128", "1");
  if (lateLongDouble(T))
    def("__LONG_DOUBLE_128__", "1");  // glibc's headers read it
  num("__BIGGEST_ALIGNMENT__", cMaxAlign(T));
  // of the formats from double on (the 68881's exponent 0 is a normal number's too)
  static const char* const names[] = {"MANT_DIG", "DIG", "DECIMAL_DIG", "MIN_EXP", "MAX_EXP", "MIN_10_EXP", "MAX_10_EXP", "MIN", "MAX", "EPSILON", "DENORM_MIN"};
  static const char* const values[][countof(names)] = {
      {"53", "15", "17", "(-1021)", "1024", "(-307)", "308", "0x1p-1022L", "0x1.fffffffffffffp1023L", "0x1p-52L", "0x1p-1074L"},
      {"64", "18", "21", "(-16381)", "16384", "(-4931)", "4932", "0x1p-16382L", "0x1.fffffffffffffffep16383L", "0x1p-63L", "0x1p-16445L"},
      {"64", "18", "21", "(-16382)", "16384", "(-4931)", "4932", "0x1p-16383L", "0x1.fffffffffffffffep16383L", "0x1p-63L", "0x1p-16446L"},
      {"113", "33", "36", "(-16381)", "16384", "(-4931)", "4932", "0x1p-16382L", "0x1.ffffffffffffffffffffffffffffp16383L", "0x1p-112L", "0x1p-16494L"},
      {"106", "31", "33", "(-968)", "1024", "(-291)", "308", "0x1p-969L", "0x1.fffffffffffff7ffffffffffff8p1023L", "0x1p-1074L", "0x1p-1074L"}};
  for (u32 k = 0; k < countof(names); k++)
    out.put("__LDBL_").put(names[k]).put("__ ").put(values[cLongDouble(T).bits > 64 ? T.longDouble - RF_64 : 0][k]).put('\n');
  def("__LDBL_HAS_INFINITY__", "1");
  def("__LDBL_HAS_QUIET_NAN__", "1");
  def("__LDBL_HAS_DENORM__", "1");
  if (!cxx)
    def("__BITINT_MAXWIDTH__", "64");
  def(T.bigEndian ? "__BIG_ENDIAN__" : "__LITTLE_ENDIAN__");
  def("__ORDER_LITTLE_ENDIAN__", "1234");
  def("__ORDER_BIG_ENDIAN__", "4321");
  def("__ORDER_PDP_ENDIAN__", "3412");
  def("__BYTE_ORDER__", T.bigEndian ? "4321" : "1234");
  def("__FLOAT_WORD_ORDER__", "__BYTE_ORDER__");
  static const struct {
    const char *target, *names;
  } arch[] = {{"x86-64", "__x86_64__ __x86_64 __amd64__ __amd64"},
              {"x32", "__x86_64__ __x86_64 __amd64__ __amd64 __ILP32__ _ILP32"},
              {"i386", "__i386__ __i386 __ILP32__ _ILP32"},
              {"arm64", "__aarch64__ __AARCH64EL__ __ARM_ARCH_ISA_A64 __ARM_64BIT_STATE __ARM_PCS_AAPCS64"},
              {"arm", "__arm__ __ARMEL__ __ARM_EABI__ __ARM_ARCH_7A__ __ARM_ARCH_ISA_ARM __ARM_32BIT_STATE"},
              {"rv64", "__riscv"},
              {"rv32", "__riscv __ILP32__ _ILP32"},
              {"ppc", "__powerpc__ __PPC__"},
              {"ppc64", "__powerpc__ __powerpc64__"},
              {"ppc64be", "__powerpc__ __powerpc64__"},
              {"mips", "__mips__ __MIPSEB __MIPSEB__ _MIPSEB"},
              {"mipsel", "__mips__ __MIPSEL __MIPSEL__ _MIPSEL"},
              {"mips64", "__mips__ __mips64 __MIPSEB __MIPSEB__ _MIPSEB"},
              {"mips64el", "__mips__ __mips64 __MIPSEL __MIPSEL__ _MIPSEL"},
              {"sparc", "__sparc__ __sparc"},
              {"sparc64", "__sparc__ __sparc __arch64__ __sparc_v9__"},
              {"alpha", "__alpha__ __alpha __alpha_bwx__"},
              {"m68k", "__m68k__"},
              {"hppa", "__hppa__ __hppa _PA_RISC1_1"},
              {"hppa64", "__hppa__ __hppa _PA_RISC2_0"},
              {"ia64", "__ia64__ __ia64"},
              {"sh4", "__sh__ __SH4__ __SH_FPU_ANY__ __SH_FPU_DOUBLE__"},
              {"i860", "__i860__"},
              {"bfin", "__bfin__ __bfin __BFIN__ __BFIN __ADSPBLACKFIN__ __ADSPLPBLACKFIN__"},
              {"avr", "__AVR__ __AVR_ATmega2560__ __AVR_3_BYTE_PC__"},
              {"avr32", "__avr32__ __AVR32__ __AVR32_AP7000__ __BIG_ENDIAN__"}};
  for (auto& a : arch)
    if (isTarget(a.target))
      for (std::string_view names = a.names; !names.empty();) {
        size_t end = std::min(names.find(' '), names.size());
        out.put(names.substr(0, end)).put(" 1\n");
        names.remove_prefix(std::min(end + 1, names.size()));
      }
  if (i16)
    def("__AVR_ARCH__", "6");
  if (isTarget("arm") || isTarget("arm64"))
    def("__ARM_ARCH", p64 ? "8" : "7"), def("__ARM_ARCH_PROFILE", "65");  // 'A'
  if (isTarget("arm") && !T.softFloat)
    def("__ARM_PCS_VFP"), def("__ARM_FP", "12");
  // glibc's fenv_t and jmp_buf hold the unit's registers with it
  if (T.cc == CC_M68K) {
    if (!T.softFloat)
      def("__HAVE_68881__");
    def("__mc68000__"), def("__mc68000");
    if (T.ext & m68k::EXT_060)
      def("__mc68060__"), def("__mc68060");
    else if (T.ext & m68k::EXT_040)
      def("__mc68040__"), def("__mc68040");
    else if (T.ext & m68k::EXT_020)
      def("__mc68020__"), def("__mc68020");
    def("__REGISTER_PREFIX__", "%");
  }
  // the instructions that lib/c's headers of intrinsic functions have
  if (x86::vecMachine(T)) {
    using namespace x86;
    const bool sse2 = T.vec.casts;
    const bool avx512 = T.ext & EXT_AVX512, avx2 = avx512 || (T.ext & EXT_AVX2), avx = avx2 || (T.ext & EXT_AVX);
    const bool sse42 = avx || (T.ext & EXT_SSE42), sse41 = sse42 || (T.ext & EXT_SSE41), ssse3 = sse41 || (T.ext & EXT_SSSE3);
    const struct {
      const char* name;
      bool on;
    } units[] = {{"__MMX__", true},
                 {"__SSE__", sse2},
                 {"__SSE2__", sse2},
                 {"__SSE3__", ssse3 || (T.ext & EXT_SSE3)},
                 {"__SSSE3__", ssse3},
                 {"__SSE4_1__", sse41},
                 {"__SSE4_2__", sse42},
                 {"__AVX__", avx},
                 {"__AVX2__", avx2},
                 {"__AVX512F__", avx512},
                 {"__AVX512BW__", avx512},
                 {"__AVX512CD__", avx512},
                 {"__AVX512DQ__", avx512},
                 {"__AVX512VL__", avx512},
                 {"__AVX512VNNI__", avx512 && (T.ext & EXT_AVX512VNNI)},
                 {"__FMA__", avx && (T.features & FT_FMA) && !(T.ext & EXT_FMA4)},
                 {"__F16C__", avx && (T.features & FT_F16CVT)},
                 {"__BMI__", (T.ext & EXT_BMI) != 0},
                 {"__BMI2__", (T.ext & EXT_BMI2) != 0},
                 {"__LZCNT__", (T.ext & EXT_LZCNT) != 0},
                 {"__POPCNT__", sse42 || (T.ext & EXT_POPCNT)},
                 {"__PCLMUL__", (T.ext & EXT_PCLMUL) != 0},
                 {"__AES__", (T.ext & EXT_AES) != 0},
                 {"__SHA__", (T.ext & EXT_SHA) != 0},
                 {"__MOVBE__", (T.ext & EXT_MOVBE) != 0}};
    for (auto& u : units)
      if (u.on)
        def(u.name);
  }
  if (T.cc == CC_O32 || isTarget("mips64") || isTarget("mips64el")) {
    def("__mips", p64 ? "4" : "2");
    def(p64 ? "_ABI64" : "_ABIO32", p64 ? "3" : "1");
    def("_MIPS_SIM", p64 ? "_ABI64" : "_ABIO32");
    def("_MIPS_SZINT", "32");
    def("_MIPS_SZLONG", l64 ? "64" : "32");
    def("_MIPS_SZPTR", p64 ? "64" : "32");
    def("_MIPS_FPSET", p64 ? "32" : "16");
    def("__mips_fpr", p64 ? "64" : "32");
    if (T.ext & (mips::EXT_R1 | mips::EXT_R2))
      def("__mips_isa_rev", T.ext & mips::EXT_R2 ? "2" : "1");
    def(T.softFloat ? "__mips_soft_float" : "__mips_hard_float");
  }
  if (isTarget("rv64")) {
    def("__riscv_xlen", "64");
    if (!T.softFloat)
      def("__riscv_flen", T.softDouble ? "32" : "64");
    def(T.softFloat ? "__riscv_float_abi_soft" : T.softDouble ? "__riscv_float_abi_single"
                                                              : "__riscv_float_abi_double");
  }
  if (isTarget("rv32")) {
    def("__riscv_xlen", "32");
    if (T.cc != CC_ILP32)
      def("__riscv_flen", T.cc == CC_ILP32D ? "64" : "32");
    def(T.cc == CC_ILP32D ? "__riscv_float_abi_double" : T.cc == CC_ILP32F ? "__riscv_float_abi_single"
                                                                           : "__riscv_float_abi_soft");
  }
  if (isTarget("rv64") || isTarget("rv32")) {
    if (T.features & FT_MUL)
      def("__riscv_mul");
    if (T.features & FT_DIV)
      def("__riscv_div"), def("__riscv_muldiv");
    if (atomics)
      def("__riscv_atomic");
    if (T.ext & riscv::EXT_F)
      def("__riscv_fdiv"), def("__riscv_fsqrt");
    if (T.ext & riscv::EXT_C)
      def("__riscv_compressed");
    // the extensions with their versions (RISC-V C API); without the vector
    // ones, as code that asks for them takes its intrinsic functions
    def("__riscv_arch_test");
    for (std::string_view s = &T.riscvArch[4]; !s.empty();) {
      size_t n = std::min(s.find('_'), s.size());
      std::string_view name = s.substr(0, n - 3);
      if (name[0] != 'v' && name.substr(0, 2) != "zv")
        out.put("__riscv_").put(name).put(' ').put(s[n - 3]).put("00").put(s[n - 1]).put("000\n");
      s.remove_prefix(std::min(n + 1, s.size()));
    }
  }
  if (T.features & FT_FMA)
    def("__FP_FAST_FMA"), def("__FP_FAST_FMAF");
  if (T.cc == CC_PPC32 || T.cc == CC_ELFV2) {
    def("_ARCH_PPC");
    if (T.cc == CC_ELFV2) {
      for (const char* n : {"__PPC__", "__PPC64__", "_ARCH_PPC64", "_ARCH_PPCGR", "_ARCH_PWR4"})
        def(n);
      if (T.features & FT_FSQRT)
        def("_ARCH_PPCSQ");
      def("_CALL_ELF", "2");
    } else if (!T.macho)
      def("__PPC"), def("__powerpc"), def("_CALL_SYSV");
    if (!T.macho)
      def(T.bigEndian ? "_BIG_ENDIAN" : "_LITTLE_ENDIAN");
  }
  if (cUnsignedChar(T))
    def("__CHAR_UNSIGNED__");
}

bool lateLongDouble(const Target& T) {
  return T.longDouble == RF_IBM || (T.longDouble == RF_QUAD && (T.cc == CC_ALPHA || T.cc == CC_SPARC32));
}

LongDouble cLongDouble(const Target& T) {
  if (T.pe || T.longDouble64)
    return {64, 0};
  switch (T.cc) {
  case CC_I386: return {96, 4};
  case CC_M68K: return T.softFloat ? LongDouble{64, 0} : LongDouble{96, 2};
  case CC_SPARC32: return {128, 8};
  case CC_AAPCS32:
  case CC_O32:
  case CC_PA32:
  case CC_SH4:
  case CC_BFIN:
  case CC_I860:
  case CC_BPF:
  case CC_AVR32:
  case CC_AVR: return {64, 0};
  case CC_AAPCS64: return {(u8)(T.macho ? 64 : 128), 0};
  default: return {128, 0};
  }
}

u32 cNewAlign(const Target& T) { return T.pe && T.ptrBits() == 32 ? 8 : std::max(cMaxAlign(T), T.ptrBits() / 8); }

u32 cMaxAlign(const Target& T) {
  switch (T.cc) {
  case CC_AVR: return 1;
  case CC_M68K: return 2;
  case CC_BFIN:
  case CC_AVR32:
  case CC_SH4: return 4;
  case CC_AAPCS32:
  case CC_O32:
  case CC_SPARC32:
  case CC_PA32: return 8;
  default: return 16;
  }
}

// char is unsigned in the ABIs of Arm, PowerPC and RISC-V, not on macOS
bool cUnsignedChar(const Target& T) {
  std::string_view n = T.name;
  return !T.macho && (n == "avr32" || n.substr(0, 3) == "arm" || n.substr(0, 2) == "rv" || n.substr(0, 3) == "ppc");
}
