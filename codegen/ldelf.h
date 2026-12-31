// rivr - x86-64 ELF linker
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "codegen/ldreader.h"
namespace ld {
int stub(int argc, char** argv);
}
namespace ldelf {
using ld::Name;
struct Section;
struct Symbol {
  Name name;
  Section* sec = nullptr;
  Symbol* def = nullptr;  // resolved definition or self for unresolved imports
  u64 value = 0, size = 0;
  u16 version = 0;
  u8 bind = 0, type = 0, visibility = 0;
  bool absolute = false, common = false, imported = false;
  u32 dyn = 0, got = 0, plt = 0, tls = 0;
};
struct Rel {
  u64 off;
  i64 add;
  u32 type;
  Symbol* sym;
};
struct Section {
  static constexpr bool relocatable = true;
  Name name;
  const u8* data = nullptr;
  u64 size = 0, align = 1, flags = 0;
  u32 type = 0;
  Vec<Rel> rels;
  Name group;
  bool live = false, discarded = false;
  u64 addr = 0, offset = 0;
  u32 out = 0;
};
struct Object {
  static constexpr bool relocatable = true;
  Name name, soname;
  Vec<Name> versions;
  Vec<Section> sections;
  Vec<Symbol> symbols;
  bool archive = false, active = false, shared = false;
};
struct Options {
  const char* output = nullptr;
  Name entry = "_start", soname, interp;
  bool gc = false, shared = false, pie = false;
  u64 base = 0x400000;
  u64 tlsLimit = ~0ull;
};
struct Inputs {
  Vec<Object> objects;
  Vec<Symbol> synthetic;
  Vec<Name> needed;
  Symbol* entry = nullptr;
};
void readInput(Name path, Name bytes, Vec<Object>& objects);
void dynamic(const Options& opts, Inputs& in);
bool accepts(int argc, char** argv);
int run(int argc, char** argv);

struct Output {
  static constexpr bool relocatable = true;
  Name name;
  u32 type = 1;
  u64 flags = 0, align = 1, entsize = 0;
  u32 link = 0, info = 0;
  u64 addr = 0, size = 0;
  Vec<u8> data;
};
struct Image {
  Inputs* inputs = nullptr;
  u64 relroStart = 0, relroEnd = 0;
  Vec<Output> sections;  // section zero included
  Image() { sections.add(); }
  u32 add(Name name, u32 type, u64 flags, u64 align, u64 entsize = 0);
  void write(const Options& opts, u64 entry);
};
inline u64 address(const Symbol& s) { return s.value + (s.sec ? s.sec->addr : 0); }

enum Kind { Start,
            Match,
            Align,
            Provide,
            Set };
struct Action {
  Kind kind;
  Name name;
  u64 value = 0;
  bool keep = false, sort = false;
};
bool matches(Name name, Name pattern);
void staticImage(const Options&, Inputs&, const Vec<Action>&);
void parseScript(Name bytes, Options& opts, Vec<Action>& actions);
}  // namespace ldelf
