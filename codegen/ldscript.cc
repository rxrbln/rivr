// rivr - userspace ELF linker scripts, section placement and symbol definitions
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "codegen/ldelf.h"

namespace ldelf {
namespace {
struct Script {
  Name rest, token;
  Vec<Action>& actions;

  [[noreturn]] void error(const char* expected) const {
    fatal("ld: linker script: expected %s near '%.*s'", expected, (int)token.size(), token.data() ? token.data() : "");
  }

  static bool initial(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '.' || c == '$';
  }

  void next() {
    for (;;) {
      while (!rest.empty() && (rest.front() == ' ' || (rest.front() >= '\t' && rest.front() <= '\r')))
        rest.remove_prefix(1);
      if (svSub(rest, 0, 2) != "/*")
        break;
      size_t end = rest.find("*/", 2);
      if (end == Name::npos)
        fatal("ld: unterminated linker script comment");
      rest.remove_prefix(end + 2);
    }
    size_t n = 0;
    if (svSub(rest, 0, 9) == "/DISCARD/")
      n = 9;
    else if (!rest.empty() && rest.front() == '"') {
      n = rest.find('"', 1);
      if (n == Name::npos)
        fatal("ld: unterminated linker script string");
      n++;
    } else {
      for (char c : rest) {
        if (!initial(c) && !(c >= '0' && c <= '9') && c != '*')
          break;
        n++;
      }
      if (!n && !rest.empty())
        n = 1;
    }
    token = svSub(rest, 0, n);
    rest.remove_prefix(n);
  }
  bool take(Name text) {
    if (token != text)
      return false;
    next();
    return true;
  }
  void expect(const char* text) {
    if (!take(text))
      error(text);
  }
  Name name(bool wildcard = false) {
    Name s = token;
    if (s.empty() || !initial(s.front()))
      error("a name");
    size_t star = s.find('*');
    if (star != Name::npos && (!wildcard || star != s.size() - 1))
      error("a name or trailing wildcard");
    next();
    return s;
  }
  u64 number() {
    Name s = token;
    u32 base = 10;
    if (svSub(s, 0, 2) == "0x" || svSub(s, 0, 2) == "0X") {
      s.remove_prefix(2);
      base = 16;
    }
    if (s.empty())
      error("a number");
    u64 n = 0;
    for (char c : s) {
      u32 digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
                                               : c >= 'A' && c <= 'F'   ? c - 'A' + 10
                                                                        : 16;
      if (digit >= base || n > (UINT64_MAX - digit) / base)
        error("a 64-bit number");
      n = n * base + digit;
    }
    next();
    return n;
  }
  u64 alignment() {
    expect("(");
    u64 n = number();
    if (!isPow2(n))
      fatal("ld: alignment must be a power of two");
    expect(")");
    return n;
  }
  bool assignment() {
    if (take(".")) {
      expect("=");
      if (take("ALIGN"))
        actions.push(Action{Align, {}, alignment()});
      else
        actions.push(Action{Set, {}, number()});
    } else if (take("PROVIDE") || take("PROVIDE_HIDDEN")) {
      expect("(");
      actions.push(Action{Provide, name()});
      expect("=");
      expect(".");
      expect(")");
    } else
      return false;
    expect(";");
    return true;
  }
  void section() {
    Name output = token == "/DISCARD/" ? token : name();
    if (output == "/DISCARD/")
      next();
    expect(":");
    actions.push(Action{Start, output, take("ALIGN") ? alignment() : 1});
    expect("{");
    while (!take("}")) {
      if (assignment())
        continue;
      bool keep = take("KEEP");
      if (keep)
        expect("(");
      expect("*");
      expect("(");
      while (!take(")")) {
        bool sort = take("SORT_BY_INIT_PRIORITY");
        if (sort)
          expect("(");
        actions.push(Action{Match, name(true), 0, keep, sort});
        if (sort)
          expect(")");
      }
      if (keep)
        expect(")");
    }
  }
};
}  // namespace

void parseScript(Name bytes, Options& opts, Vec<Action>& actions) {
  Script s{bytes, {}, actions};
  s.next();
  if (s.take("ENTRY")) {
    s.expect("(");
    opts.entry = s.name();
    s.expect(")");
  }
  s.expect("SECTIONS");
  s.expect("{");
  while (!s.take("}")) {
    if (s.take("ASSERT")) {
      for (const char* word : {"(", "MAX", "(", "ALIGNOF", "(", ".tdata", ")", ",", "ALIGNOF", "(", ".tbss", ")", ")", "<", "="})
        s.expect(word);
      u64 limit = s.number();
      if (limit < opts.tlsLimit)
        opts.tlsLimit = limit;
      s.expect(",");
      if (s.token.empty() || s.token.front() != '"')
        s.error("an assertion message");
      s.next();
      s.expect(")");
    } else if (!s.assignment())
      s.section();
  }
  if (!s.token.empty())
    s.error("end of file");
}
}  // namespace ldelf
