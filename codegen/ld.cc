// rivr - static x86-64 COFF linker, archive extraction and live sections
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "codegen/ld.h"
#include "comp/compile.h"
#include <cerrno>

namespace ld {
namespace {
enum { External = 2,
       Weak = 105,
       Comdat = 0x1000,
       Any = 2,
       SameSize = 3 };
struct Binding {
  Ref def, lazy;
};
struct Work {
  Object* obj;
  u32 section;
};

struct Link {
  const Options& opts;
  Vec<Binding> globals;
  Vec<Work> queue;

  Binding& lookup(Name name) {
    Sym id = strtab.intern(name);
    if (id >= globals.n)
      globals.resize(id + 1);
    return globals[id];
  }

  void mark(Object& obj, u32 sec) {
    Section& s = obj.sections[sec - 1];
    if (!s.live && !s.discarded) {
      s.live = true;
      queue.push(Work{&obj, sec});
    }
  }

  // Select a COMDAT by its first external symbol before installing its aliases.
  void activate(Object& obj) {
    obj.active = true;
    Vec<u8> selected;
    selected.resize(obj.sections.n);
    for (u32 i = 0; i < obj.symbols.n; i++) {
      Symbol& sym = obj.symbols[i];
      if (sym.storage != External || !sym.sec || sym.sec < -1)
        continue;
      Section* sec = sym.sec > 0 ? &obj.sections[sym.sec - 1] : nullptr;
      if (sec && sec->discarded)
        continue;
      Ref& prev = lookup(sym.name).def;
      if (sec && (sec->flags & Comdat) && !selected[sym.sec - 1]) {
        selected[sym.sec - 1] = 1;
        if (prev.obj) {
          i32 n = prev.obj->symbols[prev.index].sec;
          if (n > 0) {
            Section& other = prev.obj->sections[n - 1];
            if (sec->selection == other.selection &&
                (sec->selection == Any || (sec->selection == SameSize && sec->size == other.size))) {
              sec->discarded = true;
              continue;
            }
          }
        }
      }
      if (prev.obj)
        fatal("ld: duplicate symbol '%.*s' in %.*s and %.*s", (int)sym.name.size(), sym.name.data(),
              (int)obj.name.size(), obj.name.data(), (int)prev.obj->name.size(), prev.obj->name.data());
      prev = {&obj, i};
    }
    for (u32 i = 0; i < obj.sections.n; i++) {
      Section& s = obj.sections[i];
      if (s.parent) {
        Section& p = obj.sections[s.parent - 1];
        s.sibling = p.child;
        p.child = i + 1;
      } else if (!opts.gc || !(s.flags & Comdat))
        mark(obj, i + 1);
    }
  }

  Ref find(Name name) {
    Binding b = lookup(name);
    if (!b.def.obj && b.lazy.obj && !b.lazy.obj->active) {
      activate(*b.lazy.obj);
      b = lookup(name);
    }
    return b.def;
  }

  void follow(Object& obj, u32 i) {
    Symbol& src = obj.symbols[i];
    if (src.def.obj)
      return;
    for (u32 steps = 0;; steps++) {
      if (steps >= obj.symbols.n)
        fatal("ld: cyclic weak external");
      Symbol& sym = obj.symbols[i];
      Ref def{&obj, i};
      if (sym.storage == External || sym.storage == Weak) {
        if (sym.name == "__ImageBase" && !sym.sec) {
          src.def = def;
          return;
        }
        def = find(sym.name);
        if (!def.obj && sym.storage == Weak && sym.fallback < obj.symbols.n) {
          i = sym.fallback;
          continue;
        }
      }
      if (!def.obj || !def.obj->symbols[def.index].sec)
        fatal("ld: undefined symbol '%.*s' referenced by %.*s", (int)sym.name.size(), sym.name.data(),
              (int)obj.name.size(), obj.name.data());
      src.def = def;
      i32 sec = def.obj->symbols[def.index].sec;
      if (sec > 0)
        mark(*def.obj, sec);
      return;
    }
  }

  void link(Vec<Object>& objects) {
    // Object addresses stay stable from here on. Index every archive, but only
    // install definitions when a live reference extracts the member.
    for (Object& obj : objects) {
      obj.imageBase = opts.base;
      if (!obj.archive) {
        activate(obj);
        continue;
      }
      for (u32 i = 0; i < obj.symbols.n; i++) {
        Symbol& sym = obj.symbols[i];
        if (sym.storage == External && (sym.sec > 0 || sym.sec == -1)) {
          Ref& lazy = lookup(sym.name).lazy;
          if (!lazy.obj)
            lazy = {&obj, i};
        }
      }
    }
    Ref entry = find(opts.entry);
    if (!entry.obj || entry.obj->symbols[entry.index].sec <= 0)
      fatal("ld: undefined entry point '%.*s'", (int)opts.entry.size(), opts.entry.data());
    follow(*entry.obj, entry.index);
    for (u32 i = 0; i < queue.n; i++) {
      Work w = queue[i];
      Section& s = w.obj->sections[w.section - 1];
      for (u32 child = s.child; child; child = w.obj->sections[child - 1].sibling)
        mark(*w.obj, child);
      for (const Rel& r : s.rels)
        if (r.type)
          follow(*w.obj, r.sym);
    }
    writeImage(opts, objects, *entry.obj, entry.index);
  }
};
}  // namespace

Target resolve(Object& obj, u32 sym) {
  Ref ref = obj.symbols[sym].def;
  if (!ref.obj)
    fatal("ld: unresolved relocation");
  Symbol& s = ref.obj->symbols[ref.index];
  if (!s.sec && s.name == "__ImageBase")
    return {obj.imageBase, ~0u, 0};
  if (s.sec == -1)
    return {s.value, 0, 0};
  if (s.sec <= 0 || !ref.obj->sections[s.sec - 1].live)
    fatal("ld: reference to discarded or invalid section for %.*s in %.*s (%d)", (int)s.name.size(), s.name.data(), (int)ref.obj->name.size(), ref.obj->name.data(), s.sec);
  Section& section = ref.obj->sections[s.sec - 1];
  return {obj.imageBase + section.rva + s.value, section.out, section.offset + s.value};
}

int run(int argc, char** argv) {
  Options opts;
  Vec<Object> objects;
  Vec<char*> inputs;
  for (int i = 0; i < argc; i++) {
    Name a = argv[i];
    if (a == "--help" || a == "/?") {
      puts("usage: rivr ld /entry:NAME /out:FILE [options] OBJECT...\n"
           "  x86-64 COFF objects and archives to a freestanding PE32+ image\n"
           "  /subsystem:efi_application (default) or /subsystem:native\n"
           "  /base:ADDRESS  /opt:ref  /nodefaultlib  /fixed:no");
      return 0;
    }
    if (a == "/nodefaultlib" || a == "/fixed:no")
      continue;
    if (a == "/opt:ref")
      opts.gc = true;
    else if (a == "/subsystem:efi_application")
      opts.subsystem = 10;
    else if (a == "/subsystem:native")
      opts.subsystem = 1;
    else if (a.find("/entry:") == 0)
      opts.entry = svSub(a, 7);
    else if (a.find("/out:") == 0)
      opts.output = argv[i] + 5;
    else if (a.find("/base:") == 0) {
      char* end;
      errno = 0;
      opts.base = strtoull(argv[i] + 6, &end, 0);
      if (errno || *end || a.size() == 6 || a[6] < '0' || a[6] > '9' || (opts.base & 65535) || opts.base > UINT64_MAX - UINT32_MAX)
        fatal("ld: invalid image base '%s'", argv[i] + 6);
    } else {
      if (a.empty() || a.front() == '-' || (a.front() == '/' && a.find('/', 1) == Name::npos && a.find(':') != Name::npos))
        fatal("ld: unsupported option '%s'", argv[i]);
      u32 len;
      char* data = readFile(argv[i], len);
      inputs.push(data);
      readInput(a, Name(data, len), objects);
    }
  }
  if (opts.entry.empty() || !opts.output || !*opts.output || !objects.n)
    fatal("ld: expected /entry:NAME /out:FILE and input objects (see rivr ld /?)");
  Link link{opts, {}, {}};
  link.link(objects);
  for (char* input : inputs)
    free(input);
  return 0;
}
}  // namespace ld
