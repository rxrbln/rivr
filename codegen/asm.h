// rivr - x86 assembly and relocatable objects
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "comp/util.h"

void writeDependencies(const char* output, bool phony, const Vec<const char*>& binaries = {});
int asmMain(int argc, char** argv);
namespace asx {
using Text = std::string_view;
struct Reloc {
  u32 at, sym, width;
  i64 add;
  bool pc;
};
struct Section {
  static constexpr bool relocatable = true;
  Text name;
  bool exec = false, write = false, bss = false;
  u32 align = 1;
  Vec<u8> data;
  Vec<Reloc> rel;
};
struct Symbol {
  Text name;
  u32 section = 0, size = 0, idx = 0;
  u64 value = 0;
  bool global = false, fn = false, constant = false, seen = false;
};
struct Expr {
  u64 value = 0;
  u32 sym = 0;
};
struct Cursor {
  Text rest;
  bool eat(Text s);
  Text word();
  Text next();
  void need(Text s);
};
struct Assembly {
  Vec<Section> sections;
  Vec<Symbol> symbols;
  Vec<u32> seq;
  Vec<const char*> dirs, binaries;
  u32 mode = 64, current = 0;
  bool first = true, coff = false, small = false, changed = false, final = false;
  Section& sec() { return sections[current]; }
  u32 offset() { return sec().data.n; }
  u32 symbol(Text name);
  Expr expr(Cursor& c, u32 prec = 0, u32 depth = 0);
  u64 number(Cursor& c);
  void byte(u8 n) { sec().data.push(n); }
  void field(Expr x, u32 bytes, bool pc = false, u32 tail = 0);
  void instruction(Text name, Cursor c);
  void assemble(const Vec<Text>& lines);
  void object(Vec<u8>& file);
};
[[noreturn]] void bad(const char* reason);
}  // namespace asx
