// rivr - x86-64 ELF shared objects and dynamically linked PIEs (System V AMD64 ABI)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "codegen/ldelf.h"
#include "codegen/link.h"

namespace ldelf {
namespace {
enum : u32 {
  Abs64 = 1,
  Pc32 = 2,
  Plt32 = 4,
  GlobDat = 6,
  Relative = 8,
  GotPcRel = 9,
  TpOff64 = 18,
  GotTpOff = 22,
  TpOff32 = 23,
  GotPcRelX = 41,
  RexGotPcRelX = 42
};
enum : u32 { Write = 1,
             Alloc = 2,
             Exec = 4,
             Tls = 1024,
             NoBits = 8,
             Init = 14,
             Fini = 15 };
constexpr u32 Page = 4096, SymSize = 24, RelaSize = 24, Stub = 6;

u32 displacement(u64 v) {
  if ((u64)(i64)(i32)v != v)
    fatal("ld: x86-64 displacement out of range");
  return (u32)v;
}

u32 priority(Name name) {
  size_t at = name.find('.', 1);
  if (at == Name::npos)
    return 65535;
  u32 n = 0;
  for (char c : svSub(name, at + 1))
    if (c < '0' || c > '9' || (n = n * 10 + c - '0') > 65535)
      return 65535;
  return n;
}

struct Slot {
  Symbol* sym;
  bool tls;
};
}  // namespace

void dynamic(const Options& opts, Inputs& in) {
  Image image;
  image.inputs = &in;
  auto& out = image.sections;
  if (!opts.interp.empty()) {
    u32 idx = image.add(".interp", 1, Alloc, 1);
    putZStr(out[idx].data, opts.interp);
  }
  u32 versym = 0, verneed = 0;
  for (auto& obj : in.objects)
    if (obj.versions.n) {
      versym = image.add(".gnu.version", 0x6fffffff, Alloc, 2, 2);
      verneed = image.add(".gnu.version_r", 0x6ffffffe, Alloc, 4);
      break;
    }
  u32 dynsym = image.add(".dynsym", 11, Alloc, 8, SymSize), hash = image.add(".hash", 5, Alloc, 4, 4),
      dynstr = image.add(".dynstr", 3, Alloc, 1), rela = image.add(".rela.dyn", 4, Alloc, 8, RelaSize),
      ro = image.add(".rodata", 1, Alloc, 8), text = image.add(".text", 1, Alloc | Exec, 16),
      plt = image.add(".plt", 1, Alloc | Exec, 16), dyn = image.add(".dynamic", 6, Alloc | Write, 8, 16),
      got = image.add(".got", 1, Alloc | Write, 8, 8), init = image.add(".init_array", Init, Alloc | Write, 8, 8),
      fini = image.add(".fini_array", Fini, Alloc | Write, 8, 8), relro = image.add(".data.rel.ro", 1, Alloc | Write, 8),
      data = image.add(".data", 1, Alloc | Write, 8), tdata = image.add(".tdata", 1, Alloc | Write | Tls, 1),
      tbss = image.add(".tbss", NoBits, Alloc | Write | Tls, 1), bss = image.add(".bss", NoBits, Alloc | Write, 8);
  out[dynsym].link = out[dyn].link = dynstr;
  out[dynsym].info = 1;
  out[hash].link = out[rela].link = dynsym;
  Section start, end;
  start.live = end.live = true;
  start.out = init;
  end.out = fini;
  for (Symbol& sym : in.synthetic) {
    if (sym.name == "__init_array_start" || sym.name == "__init_array_end")
      sym.sec = &start;
    else if (sym.name == "__fini_array_start" || sym.name == "__fini_array_end")
      sym.sec = &end;
    if (sym.sec)
      sym.absolute = false;
  }

  Vec<Section*> pieces;
  Vec<Symbol*> symbols;
  Vec<Slot> slots;
  Vec<Symbol*> stubs;
  auto include = [&](Symbol& sym) {
    if (!sym.dyn) {
      symbols.push(&sym);
      sym.dyn = symbols.n;
    }
  };
  auto external = [&](const Symbol& sym) {
    return (!sym.sec && !sym.absolute) || (opts.shared && sym.bind && sym.visibility == 0);
  };
  for (Object& obj : in.objects) {
    if (!obj.active || obj.shared)
      continue;
    for (Symbol& sym : obj.symbols)
      if (opts.shared && sym.bind && sym.def == &sym && (sym.visibility == 0 || sym.visibility == 3) &&
          ((sym.sec && sym.sec->live) || sym.absolute))
        include(sym);
    for (Section& s : obj.sections) {
      if (!s.live)
        continue;
      if (s.flags & Tls)
        s.out = s.type == NoBits ? tbss : tdata;
      else if (s.type == NoBits)
        s.out = bss;
      else if (s.flags & Exec)
        s.out = text;
      else if (!(s.flags & Write))
        s.out = ro;
      else if (s.type == Init || s.type == Fini)
        s.out = s.type == Init ? init : fini;
      else
        s.out = svSub(s.name, 0, 12) == ".data.rel.ro" ? relro : data;
      pieces.push(&s);
      for (const Rel& r : s.rels) {
        Symbol& sym = *r.sym->def;
        // Imported bindings describe our references, not the provider's definition.
        if (sym.imported && (!sym.dyn || r.sym->bind != 2))
          sym.bind = r.sym->bind;
        bool ext = external(sym);
        if (ext)
          include(sym);
        switch (r.type) {
        case Abs64:
          if (ext || !sym.absolute) {
            if (!(s.flags & Write))
              fatal("ld: dynamic relocation in read-only section");
            out[rela].size += RelaSize;
          }
          break;
        case Plt32:
          if (!ext)
            break;
          if (!sym.plt) {
            stubs.push(&sym);
            sym.plt = stubs.n;
          }
          [[fallthrough]];
        case GotPcRel:
        case GotPcRelX:
        case RexGotPcRelX:
        case GotTpOff: {
          bool tls = r.type == GotTpOff;
          u32& slot = tls ? sym.tls : sym.got;
          if (!slot) {
            slots.push(Slot{&sym, tls});
            slot = slots.n;
            if (tls || ext || !sym.absolute)
              out[rela].size += RelaSize;
          }
          break;
        }
        case Pc32:
        case TpOff32:
          if (ext || (opts.shared && r.type == TpOff32))
            fatal("ld: non-PIC relocation against '%.*s'", (int)sym.name.size(), sym.name.data());
          break;
        default:
          fatal("ld: unsupported dynamic x86-64 relocation %u", r.type);
        }
      }
    }
  }

  msort(pieces, [](Section* a, Section* b) {
    if (a->out != b->out)
      return a->out < b->out;
    return (a->type == Init || a->type == Fini) && priority(a->name) < priority(b->name);
  });
  for (Section* s : pieces) {
    Output& dst = out[s->out];
    if (s->align > dst.align)
      dst.align = s->align;
    s->offset = alignUp(dst.size, s->align);
    if (s->align > UINT32_MAX || s->offset > UINT32_MAX || s->size > UINT32_MAX - s->offset)
      fatal("ld: dynamic section too large");
    dst.size = s->offset + s->size;
    if (dst.type != NoBits) {
      padTo(dst.data, s->offset);
      appendBytes(dst.data, s->data, s->size);
    }
  }
  out[got].size = 8ull * slots.n;
  out[plt].size = (u64)Stub * stubs.n;
  auto& strings = out[dynstr].data;
  auto& syms = out[dynsym].data;
  auto& table = out[hash].data;
  strings.push((u8)0);
  u32 count = symbols.n + 1, buckets = count / 2 + 1;
  put32(table, buckets);
  put32(table, count);
  padTo(table, 8 + 4ull * (buckets + count));
  padTo(syms, SymSize);
  for (Symbol* s : symbols) {
    u32 name = putZStr(strings, s->name);
    put32(syms, name);
    syms.push((u8)((s->bind << 4) | s->type));
    syms.push((u8)(s->imported ? 0 : s->visibility));
    put16(syms, s->sec ? s->sec->out : s->absolute ? 0xfff1
                                                   : 0);
    put64(syms, 0);
    put64(syms, s->imported ? 0 : s->size);
    u8* bucket = table.p + 8 + 4 * (elfHash((const char*)strings.p + name) % buckets);
    setN(table.p + 8 + 4 * (buckets + s->dyn), getN(bucket, 4, false), 4, false);
    setN(bucket, s->dyn, 4, false);
  }

  // Translate each provider's local version indices to output indices.
  u32 providers = 0;
  if (versym) {
    out[versym].link = dynsym;
    out[verneed].link = dynstr;
    auto& ids = out[versym].data;
    auto& needs = out[verneed].data;
    put16(ids, 0);
    for (u32 i = 1; i < count; i++)
      put16(ids, 1);
    u32 next = 2, prev = 0;
    for (auto& obj : in.objects)
      if (obj.versions.n) {
        Vec<u32> map;
        map.resize(obj.versions.n);
        u32 base = needs.n, n = 0;
        for (auto& s : obj.symbols)
          if (s.dyn && s.version) {
            u32& id = map[s.version];
            if (!id) {
              if (next >= 0x8000)
                fatal("ld: too many symbol versions");
              if (!n) {
                if (providers++)
                  setN(needs.p + prev + 12, base - prev, 4, false);
                prev = base;
                put16(needs, 1);
                put16(needs, 0);
                put32(needs, putZStr(strings, obj.soname));
                put32(needs, 16);
                put32(needs, 0);
              } else
                setN(needs.p + needs.n - 4, 16, 4, false);
              id = next++;
              Name name = obj.versions[s.version];
              put32(needs, elfHash(name.data()));
              put16(needs, 0);
              put16(needs, id);
              put32(needs, putZStr(strings, name));
              put32(needs, 0);
              n++;
            }
            setN(ids.p + 2 * s.dyn, id, 2, false);
          }
        if (n)
          setN(needs.p + base + 2, n, 2, false);
      }
    out[verneed].info = providers;
  }
  auto& tags = out[dyn].data;
  auto tag = [&](u64 key, u64 value) {
    put64(tags, key);
    put64(tags, value);
  };
  for (Name name : in.needed)
    tag(1, putZStr(strings, name));
  if (!opts.soname.empty())
    tag(14, putZStr(strings, opts.soname));
  // Pointer tags start as section indices until the layout is fixed.
  auto ptr = [&](u32 key, u32 index) { tag(key, index); };
  u32 first = tags.n;
  ptr(4, hash);
  ptr(5, dynstr);
  ptr(6, dynsym);
  if (out[rela].size)
    ptr(7, rela);
  if (out[init].size)
    ptr(25, init);
  if (out[fini].size)
    ptr(26, fini);
  if (providers) {
    ptr(0x6ffffff0, versym);
    ptr(0x6ffffffe, verneed);
  }
  u32 last = tags.n;
  if (providers)
    tag(0x6fffffff, providers);
  tag(10, strings.n);
  tag(11, SymSize);
  if (out[rela].size) {
    tag(8, out[rela].size);
    tag(9, RelaSize);
  }
  if (out[init].size)
    tag(27, out[init].size);
  if (out[fini].size)
    tag(28, out[fini].size);
  tag(30, 8);  // DF_BIND_NOW
  tag(0x6ffffffb, opts.pie ? 0x08000001 : 1);
  tag(0, 0);
  u64 va = Page;
  for (u32 i = 1; i < out.n; i++) {
    Output& d = out[i];
    if (i == text || i == dyn || i == data)
      va = alignUp(va, Page);
    d.addr = alignUp(va, d.align);
    if (!d.size)
      d.size = d.data.n;
    va = d.addr + d.size;
    if (va > UINT32_MAX)
      fatal("ld: dynamic image too large");
  }
  image.relroStart = out[dyn].addr;
  // End the protected range on a page boundary, before writable data.
  image.relroEnd = alignUp(out[relro].addr + out[relro].size, Page);
  out[relro].size = image.relroEnd - out[relro].addr;
  padTo(out[relro].data, out[relro].size);
  for (u32 p = first + 8; p < last; p += 16)
    setN(tags.p + p, out[getN(tags.p + p, 8, false)].addr, 8, false);
  for (Section* s : pieces)
    s->addr = out[s->out].addr + s->offset;
  start.addr = out[init].addr;
  end.addr = out[fini].addr;
  for (Symbol& s : in.synthetic)
    if (s.name == "__init_array_end" || s.name == "__fini_array_end")
      s.value = out[s.sec->out].size;
  u64 tlsBase = out[tdata].size ? out[tdata].addr : out[tbss].addr;
  u64 tlsAlign = out[tdata].align > out[tbss].align ? out[tdata].align : out[tbss].align;
  u64 tp = tlsBase + alignUp(out[tbss].addr + out[tbss].size - tlsBase, tlsAlign);
  for (Symbol* s : symbols)
    if (s->sec || s->absolute)
      setN(syms.p + SymSize * s->dyn + 8, address(*s) - (s->type == 6 ? tlsBase : 0), 8, false);

  auto fix = [&](u64 site, Symbol& sym, u32 type, i64 add) {
    Vec<u8>& rel = out[rela].data;
    bool ext = external(sym);
    put64(rel, site);
    put64(rel, ext ? ((u64)sym.dyn << 32) | type : (u64)(type == TpOff64 ? TpOff64 : Relative));
    put64(rel, ext ? add : address(sym) + add - (type == TpOff64 ? tlsBase : 0));
  };
  for (Slot slot : slots) {
    Symbol& sym = *slot.sym;
    u64 site = out[got].addr + out[got].data.n;
    if (slot.tls || external(sym) || !sym.absolute)
      fix(site, sym, slot.tls ? TpOff64 : GlobDat, 0);
    put64(out[got].data, sym.absolute ? sym.value : 0);
  }
  auto gotAddr = [&](u32 slot) { return out[got].addr + 8ull * (slot - 1); };
  // Eager binding lets a PLT jump use the same GOT entry as an address load.
  for (Symbol* s : stubs) {
    Vec<u8>& bytes = out[plt].data;
    u64 next = out[plt].addr + bytes.n + Stub;
    put16(bytes, 0x25ff);
    put32(bytes, displacement(gotAddr(s->got) - next));
  }
  for (Section* s : pieces)
    for (const Rel& r : s->rels) {
      u32 width = r.type == Abs64 ? 8 : 4;
      if (!s->data || r.off > s->size || width > s->size - r.off)
        fatal("ld: invalid dynamic relocation offset");
      Symbol& sym = *r.sym->def;
      u64 site = s->addr + r.off, value = address(sym);
      u8* p = out[s->out].data.p + s->offset + r.off;
      if (r.type == Abs64) {
        if (external(sym) || !sym.absolute)
          fix(site, sym, Abs64, r.add);
        else
          setN(p, value + r.add, 8, false);
        continue;
      }
      if (r.type == Plt32 && sym.plt)
        value = out[plt].addr + (u64)Stub * (sym.plt - 1);
      else if (r.type == GotPcRel || r.type == GotPcRelX || r.type == RexGotPcRelX || r.type == GotTpOff)
        value = gotAddr(r.type == GotTpOff ? sym.tls : sym.got);
      setN(p, displacement(value + r.add - (r.type == TpOff32 ? tp : site)), 4, false);
    }
  image.write(opts, in.entry ? address(*in.entry) : 0);
}
}  // namespace ldelf
