// rivr - diagnostics: errors, warnings and notes with source locations
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "diag.h"
#include <unistd.h>

namespace {

struct WarnInfo {
  const char* name;
  bool on;
};
const WarnInfo warnInfo[W_COUNT] = {
    {"unused-variable", true},
    {"unused-parameter", false},
    {"unused-function", false},
    {"unused-value", true},
    {"unreachable-code", true},
    {"tautological-compare", true},
    {"shift-count-overflow", true},
    {"division-by-zero", true},
    {"shadow", false},
    {"dangling", true},
    {"null-dereference", true},
    {"array-bounds", true},
    {"self-assign", true},
    {"sizeof-pointer", true},
    {"duplicated-branches", true},
    {"use-after-free", true},
    {"attributes", true},
    {"incompatible-pointer-types", true},
    {"discarded-qualifiers", true},
    {"excess-initializers", true},
    {"pointer-integer-compare", true},
    {"compare-distinct-pointer-types", true},
    {"return-mismatch", true},
    {"cpp", true},
};

struct State {
  bool init = false;
  bool on[W_COUNT];
  bool none = false, werror = false, color = false;
  u32 errors = 0, warnings = 0, limit = 20;
  // by file: the offset of each line's start, built at its first diagnostic
  Vec<Vec<u32>> lines;

  void setup() {
    if (init)
      return;
    init = true;
    for (u32 i = 0; i < W_COUNT; i++)
      on[i] = warnInfo[i].on;
    const char* term = getenv("TERM");
    color = isatty(2) && !getenv("NO_COLOR") && !(term && std::string_view(term) == "dumb");
  }
};
static thread_local State st;

const char* esc(const char* c) { return st.color ? c : ""; }

// the text without the mark of exact assembler names
Vec<char> message(const char* fmt, va_list ap) {
  va_list again;
  va_copy(again, ap);
  Vec<char> s;
  int len = vsnprintf(nullptr, 0, fmt, ap);
  s.resize(len > 0 ? (u32)len + 1 : 1);
  vsnprintf(s.begin(), s.n, fmt, again);
  va_end(again);
  u32 n = 0;
  for (char c : s)
    if (c != '\1')
      s[n++] = c;
  s.resize(n);
  return s;
}

void report(const char* kind, const char* color, const Loc& l, const char* flag, const char* fmt, va_list ap) {
  st.setup();
  Vec<char> msg = message(fmt, ap);
  if (StrBuf* tb = fatalTrapBuf()) {
    tb->put("rivr: ").put(kind).put(": ").put(msg.begin());
    if (flag)
      tb->put(" [").put(flag).put(']');
    tb->put('\n');
    return;
  }
  bool src = l.line > 0 && l.file < srcFiles.n;
  if (src)
    fprintf(stderr, "%s%s:%u:%u: ", esc("\033[1m"), srcFiles[l.file].name, l.line, l.col);
  else
    fprintf(stderr, "%srivr: ", esc("\033[1m"));
  fprintf(stderr, "%s%s:%s%s ", esc(color), kind, esc("\033[0m"), esc("\033[1m"));
  fputs(msg.begin(), stderr);
  if (flag)
    fprintf(stderr, " [%s]", flag);
  fprintf(stderr, "%s\n", esc("\033[0m"));
  if (!src)
    return;
  SrcFile& f = srcFiles[l.file];
  if (!f.len)
    return;
  if (st.lines.n < srcFiles.n)
    st.lines.resize(srcFiles.n);
  Vec<u32>& ls = st.lines[l.file];
  if (!ls.n) {
    ls.push(0u);
    for (u32 k = 0; k < f.len; k++)
      if (f.text[k] == '\n')
        ls.push(k + 1);
  }
  const char *end = f.text + f.len, *p = l.line <= ls.n ? f.text + ls[l.line - 1] : end;
  const char* e = p;
  while (e < end && *e != '\n')
    e++;
  fprintf(stderr, "  %.*s\n  ", (int)(e - p), p);
  // keep tabs so the caret lines up with the source line
  for (u32 c = 1; c < l.col && p + c - 1 < e; c++)
    fputc(p[c - 1] == '\t' ? '\t' : ' ', stderr);
  fprintf(stderr, "%s^%s\n", esc("\033[1;32m"), esc("\033[0m"));
}

void countError() {
  if (++st.errors >= st.limit && st.limit) {
    if (StrBuf* tb = fatalTrapBuf())
      tb->put("rivr: too many errors emitted, stopping now\n");
    else
      fprintf(stderr, "rivr: too many errors emitted, stopping now\n");
    exitOnErrors();
  }
}

}  // namespace

void verrorAt(const Loc& l, const char* fmt, va_list ap) {
  report("error", "\033[1;31m", l, nullptr, fmt, ap);
  countError();
}

void errorAt(const Loc& l, const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  verrorAt(l, fmt, ap);
  va_end(ap);
}

bool warnEnabled(Warn w) {
  st.setup();
  return !st.none && st.on[w];
}

void warnAt(Warn w, const Loc& l, const char* fmt, ...) {
  if (!warnEnabled(w))
    return;
  StrBuf flag;
  flag.put(st.werror ? "-Werror,-W" : "-W").put(warnInfo[w].name);
  va_list ap;
  va_start(ap, fmt);
  if (st.werror) {
    report("error", "\033[1;31m", l, flag.c_str(), fmt, ap);
    countError();
  } else {
    report("warning", "\033[1;35m", l, flag.c_str(), fmt, ap);
    st.warnings++;
  }
  va_end(ap);
}

void noteAt(const Loc& l, const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  report("note", "\033[1;36m", l, nullptr, fmt, ap);
  va_end(ap);
}

bool diagOption(std::string_view opt) {
  st.setup();
  if (opt == "-w") {
    st.none = true;
    return true;
  }
  if (opt == "-Werror") {
    st.werror = true;
    return true;
  }
  if (opt == "-Wno-error") {
    st.werror = false;
    return true;
  }
  if (opt == "-Wall") {
    for (u32 i = 0; i < W_COUNT; i++)
      st.on[i] = true;
    return true;
  }
  if (opt.size() < 3 || opt[0] != '-' || opt[1] != 'W')
    return false;
  bool on = true;
  std::string_view name = svSub(opt, 2);
  if (name.size() > 3 && svSub(name, 0, 3) == "no-") {
    on = false;
    name = svSub(name, 3);
  }
  for (u32 i = 0; i < W_COUNT; i++)
    if (name == warnInfo[i].name) {
      st.on[i] = on;
      return true;
    }
  return false;
}

void printWarnings(u32 col) {
  for (u32 i = 0; i < W_COUNT; i++) {
    std::string_view name = warnInfo[i].name;
    if (col + name.size() + 2 > 79)
      col = 1, fputs("\n ", stderr);
    col += (u32)name.size() + 2;
    fprintf(stderr, " %s%s", warnInfo[i].name, i + 1 < W_COUNT ? "," : "\n");
  }
}

void setErrorLimit(u32 n) { st.limit = n; }
u32 errorCount() { return st.errors; }
void resetDiagErrors() {
  st.errors = 0;
  st.warnings = 0;
}
void clearSrcFiles() {
  for (SrcFile& f : srcFiles)
    if (f.owned)
      free((void*)f.text);
  srcFiles.clear();
  st.lines.clear();
}

void exitOnErrors() {
  if (!st.errors)
    return;
  if (jmp_buf* env = fatalTrapEnv()) {
    if (StrBuf* tb = fatalTrapBuf())
      tb->putU64(st.errors).put(st.errors == 1 ? " error generated.\n" : " errors generated.\n");
    st.errors = 0;
    longjmp(*env, 1);
  }
  fprintf(stderr, "%u error%s generated.\n", st.errors, st.errors == 1 ? "" : "s");
  exit(1);
}
