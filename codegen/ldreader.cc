// rivr - bounded object file reads and regular archive traversal
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "codegen/ldreader.h"

namespace ld {
u32 Reader::decimal(Name field) const {
  if (field.empty())
    error("missing decimal field");
  u64 n = 0;
  for (char c : field)
    if (c < '0' || c > '9' || (n = n * 10 + c - '0') > UINT32_MAX)
      error("invalid decimal field");
  return (u32)n;
}

void Reader::each(void* ctx, void (*visit)(const Reader&, void*)) const {
  constexpr u32 MEMBER = 60;
  if (svSub(bytes, 0, 8) != "!<arch>\n") {
    visit(*this, ctx);
    return;
  }
  Name names;
  for (u64 off = 8; off < bytes.size();) {
    const char* p = (const char*)at(off, MEMBER);
    if (Name(p + 58, 2) != "`\n")
      error("invalid archive header");
    Name name(p, 16), length(p + 48, 10);
    while (!name.empty() && name.back() == ' ')
      name.remove_suffix(1);
    while (!length.empty() && length.back() == ' ')
      length.remove_suffix(1);
    u32 size = decimal(length);
    off += MEMBER;
    Name member((const char*)at(off, size), size);
    off += (u64)size + (size & 1);
    if (name == "/" || name == "/SYM64/")
      continue;
    if (name == "//") {
      names = member;
      continue;
    }
    if (svSub(name, 0, 3) == "#1/") {
      u32 len = decimal(svSub(name, 3));
      if (len > size)
        error("invalid archive name length");
      name = svSub(member, 0, len);
      name = svSub(name, 0, name.find('\0'));
      member.remove_prefix(len);
    } else if (!name.empty() && name.front() == '/') {
      u32 pos = decimal(svSub(name, 1));
      if (pos >= names.size())
        error("invalid archive name offset");
      name = svSub(names, pos);
      size_t end = name.find_first_of(Name("\n\0", 2));
      if (end == Name::npos)
        error("unterminated archive name");
      name = svSub(name, 0, end);
    }
    if (!name.empty() && name.back() == '/')
      name.remove_suffix(1);
    if (name.empty())
      error("empty archive name");
    if (name != "__.SYMDEF" && name != "__.SYMDEF SORTED")
      visit(Reader{name, member, true}, ctx);
  }
}
}  // namespace ld
