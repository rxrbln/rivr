// rivr - ELF symbol selection and live sections
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "codegen/ldelf.h"
#include "comp/compile.h"

namespace ldelf {
bool matches(Name name, Name pattern) {
  if (pattern.empty() || pattern.back() != '*')
    return name == pattern;
  pattern.remove_suffix(1);
  return svSub(name, 0, pattern.size()) == pattern;
}
namespace {
struct Binding {
  Symbol* def = nullptr;
  Object* lazy = nullptr;
  Object* group = nullptr;
  bool referenced = false;
};
bool defined(const Symbol& s) {
  return (s.sec && !s.sec->discarded) || s.absolute || s.common || s.imported;
}

struct Link {
  Options opts;
  Inputs in;
  Vec<Action> actions;
  Vec<Binding> globals;
  Vec<Section*> queue;
  Vec<char*> files;
  ~Link() {
    for (char* f : files)
      free(f);
  }
  Name read(const char* path) {
    u32 len;
    char* file = readFile(path, len);
    files.push(file);
    return Name(file, len);
  }
  Binding& lookup(Name name) {
    u32 id = strtab.intern(name);
    if (id >= globals.n)
      globals.resize(id + 1);
    return globals[id];
  }
  void mark(Section* s) {
    if (s && !s->live && !s->discarded) {
      s->live = true;
      queue.push(s);
    }
  }
  void activate(Object& o) {
    o.active = true;
    for (auto& s : o.sections) {
      if (s.discarded)
        continue;
      if (!s.group.empty()) {
        auto& owner = lookup(s.group).group;
        if (!owner)
          owner = &o;
        if (owner != &o)
          s.discarded = true;
      }
      bool root = !opts.gc || (s.flags & 0x200000);
      bool discard = false;
      for (auto& a : actions) {
        if (a.kind == Start)
          discard = a.name == "/DISCARD/";
        if (a.kind == Match && matches(s.name, a.name)) {
          if (discard)
            s.discarded = true;
          if (a.keep)
            root = true;
          break;
        }
      }
      if (root)
        mark(&s);
    }
    for (Symbol& s : o.symbols) {
      if (!s.bind || !defined(s))
        continue;
      Binding& binding = lookup(s.name);
      Symbol*& old = binding.def;
      if (old) {
        if (s.imported)
          continue;
        if (!old->imported) {
          if (s.bind == 2)
            continue;
          if (old->bind != 2) {
            if (s.common) {
              if (old->common) {
                if (s.size > old->size)
                  old->size = s.size;
                if (s.value > old->value)
                  old->value = s.value;
              }
              continue;
            }
            if (!old->common)
              fatal("ld: duplicate symbol '%.*s'", (int)s.name.size(), s.name.data());
          }
        }
      }
      old = &s;
      if (binding.referenced)
        mark(s.sec);
    }
  }
  Symbol* find(Name name, bool extract) {
    Binding b = lookup(name);
    if (extract && !b.def && b.lazy && !b.lazy->active) {
      activate(*b.lazy);
      b = lookup(name);
    }
    return b.def;
  }
  void provide(Name name) {
    if (lookup(name).def)
      return;
    auto& s = in.synthetic.add();
    s.name = name;
    s.def = &s;
    s.bind = 1;
    s.visibility = 2;
    s.absolute = true;
    lookup(name).def = &s;
  }
  void link() {
    bool dyn = opts.shared || !opts.interp.empty();
    for (Object& o : in.objects) {
      if (o.shared) {
        if (!dyn)
          fatal("ld: shared input requires a dynamic link");
        in.needed.push(o.soname);
      }
      if (!o.archive)
        activate(o);
      else
        for (Symbol& s : o.symbols)
          if (s.bind && defined(s)) {
            auto& lazy = lookup(s.name).lazy;
            if (!lazy)
              lazy = &o;
          }
    }
    in.synthetic.reserve(actions.n + 4);
    for (auto& a : actions)
      if (a.kind == Provide)
        provide(a.name);
    if (dyn)
      for (auto name : {"__init_array_start", "__init_array_end", "__fini_array_start", "__fini_array_end"})
        provide(name);
    if (!opts.shared) {
      in.entry = find(opts.entry, true);
      if (!in.entry || !in.entry->sec)
        fatal("ld: missing entry '%.*s'", (int)opts.entry.size(), opts.entry.data());
      mark(in.entry->sec);
    }
    for (u32 i = 0; i < queue.n; i++) {
      Section& sec = *queue[i];
      for (auto& r : sec.rels) {
        Symbol& s = *r.sym;
        if (s.bind)
          lookup(s.name).referenced = true;
        Symbol* d = s.bind ? find(s.name, s.bind != 2) : &s;
        if (!d) {
          if (s.bind != 2 && (!opts.shared || s.visibility == 2))
            fatal("ld: undefined symbol '%.*s' in %.*s", (int)s.name.size(), s.name.data(), (int)sec.name.size(), sec.name.data());
          continue;
        }
        mark(d->sec);
      }
    }
    // Extraction may replace an earlier weak definition. Bind only once the
    // set of archive members is final.
    for (Object& o : in.objects)
      if (o.active)
        for (Symbol& s : o.symbols) {
          s.def = s.bind ? lookup(s.name).def : &s;
          if (!s.def)
            s.def = &s;
        }
    if (dyn)
      dynamic(opts, in);
    else
      staticImage(opts, in, actions);
  }
};
}  // namespace

// ELF options use dashes. Do not treat an absolute input path as a slash option.
bool accepts(int argc, char** argv) {
  for (int i = 0; i < argc; i++)
    if (argv[i][0] == '-')
      return true;
  return !argc;
}

int run(int argc, char** argv) {
  for (int i = 0; i < argc; i++) {
    Name arg = argv[i];
    if (arg == "--help") {
      puts("usage: rivr ld -o FILE [-T SCRIPT] [--gc-sections] [-pie | -shared] OBJECT... (x86-64 ELF)\n"
           "       rivr ld -m elf_i386 --oformat binary -Ttext 0 -o FILE OBJECT (boot stub)\n"
           "For PE/COFF builds, use rivr ld /? for PE options.");
      return 0;
    }
    if (arg == "-m" && i + 1 < argc && Name(argv[i + 1]) == "elf_i386")
      return ld::stub(argc, argv);
  }
  Link l;
  Options& opts = l.opts;
  const char* script = nullptr;
  Name entry;
  for (int i = 0; i < argc; i++) {
    Name a = argv[i];
    auto next = [&]() {
      if (++i >= argc)
        fatal("ld: missing argument for %s", argv[i - 1]);
      return argv[i];
    };
    if (a == "-o")
      opts.output = next();
    else if (a == "-T")
      script = next();
    else if (a == "-e")
      entry = next();
    else if (a == "--gc-sections")
      opts.gc = true;
    else if (a == "-nostdlib" || a == "--no-dynamic-linker")
      continue;
    else if (a == "-pie")
      opts.pie = true;
    else if (a == "-shared")
      opts.shared = true;
    else if (a == "-z") {
      Name z = next();
      if (z != "now" && z != "max-page-size=4096")
        fatal("ld: unsupported -z %s", argv[i]);
    } else if (a == "-m") {
      if (Name(next()) != "elf_x86_64")
        fatal("ld: unsupported emulation");
    } else if (a.find("--soname=") == 0)
      opts.soname = svSub(a, 9);
    else if (a.find("--dynamic-linker=") == 0)
      opts.interp = svSub(a, 17);
    else if (a.empty() || a.front() == '-')
      fatal("ld: unsupported ELF option %s", argv[i]);
    else
      readInput(a, l.read(argv[i]), l.in.objects);
  }
  if (!opts.output || !l.in.objects.n)
    fatal("ld: expected -o FILE and ELF inputs");
  if ((opts.pie && opts.shared) || (!opts.interp.empty() && !opts.pie) || (!opts.soname.empty() && !opts.shared))
    fatal("ld: incompatible ELF output options");
  if (opts.shared || !opts.interp.empty()) {
    if (script || opts.gc)
      fatal("ld: scripts and GC are unsupported for dynamic linking");
  } else {
    Name layout = script ? l.read(script) : Name(R"(
      SECTIONS {
        .text : ALIGN(4096) { *(.text .text.* .ltext .ltext.*) }
        .rodata : ALIGN(4096) { *(.rodata .rodata.* .lrodata .lrodata.*) }
        .rela.dyn : ALIGN(8) { *(.rela.dyn) }
        .dynamic : ALIGN(4096) { *(.dynamic) }
        .data : ALIGN(4096) {
          PROVIDE(__init_array_start = .); KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*))) KEEP(*(.init_array))
          PROVIDE(__init_array_end = .); PROVIDE(__fini_array_start = .);
          KEEP(*(SORT_BY_INIT_PRIORITY(.fini_array.*))) KEEP(*(.fini_array)) PROVIDE(__fini_array_end = .);
          *(.got .data .data.* .ldata .ldata.*)
        }
        .tdata : ALIGN(64) { *(.tdata .tdata.*) }
        .tbss : ALIGN(64) { *(.tbss .tbss.*) }
        .bss : ALIGN(4096) { *(.bss .bss.* .lbss .lbss.* COMMON) }
      })");
    parseScript(layout, opts, l.actions);
  }
  if (!entry.empty())
    opts.entry = entry;
  l.link();
  return 0;
}
}  // namespace ldelf
