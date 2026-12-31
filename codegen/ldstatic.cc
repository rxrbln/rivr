// rivr - x86-64 static executable and self-relocating PIE layout
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "codegen/ldelf.h"

namespace ldelf {
namespace {
enum { Write = 1,
       Alloc = 2,
       Exec = 4,
       Tls = 1024,
       NoBits = 8 };
enum { Abs64 = 1,
       Pc32 = 2,
       Plt32 = 4,
       Relative = 8,
       GotPc = 9,
       Abs32 = 10,
       Abs32S = 11,
       TpOff = 23,
       Pc64 = 24,
       GotX = 41,
       RexGotX = 42 };
bool gotRel(u32 t) { return t == GotPc || t == GotX || t == RexGotX; }
u32 priority(Name name) {
  u32 n = 0;
  for (char c : svSub(name, name.rfind('.') + 1)) {
    if (c < '0' || c > '9' || n > 65535)
      return 65535;
    n = n * 10 + c - '0';
  }
  return svSub(name, 0, 7) == ".ctors." || svSub(name, 0, 7) == ".dtors." ? 65535 - n : n;
}
}  // namespace

void staticImage(const Options& opts, Inputs& in, const Vec<Action>& actions) {
  Image image;
  image.inputs = &in;
  auto& out = image.sections;
  Vec<Section*> parts;
  Vec<Symbol*> got;
  Section common, table, weak;
  // A direct branch cannot reach zero from a high image. Keep the GOT
  // value null for address tests and route only calls through this thunk.
  static const u8 jumpZero[] = {0xff, 0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  auto weakCall = [](u32 type, const Symbol& s) {
    return type == Plt32 && s.bind == 2 && !s.sec && !s.common && !s.absolute;
  };
  common.name = "COMMON";
  common.flags = Alloc | Write;
  common.type = NoBits;
  table.name = ".got";
  table.flags = Alloc | Write;
  table.align = 8;
  // Script symbols get their addresses during layout, but already count
  // towards the space reserved for the PIE relocation table.
  auto relocatable = [&](const Symbol& s) {
    if (s.sec || s.common)
      return true;
    if (s.absolute && s.bind)
      for (auto& sym : in.synthetic)
        if (&s == &sym)
          return true;
    return false;
  };
  u32 relative = 0;
  for (Object& obj : in.objects)
    if (obj.active) {
      for (Symbol& s : obj.symbols)
        if (s.common && s.def == &s) {
          if (s.value > common.align)
            common.align = s.value;
          s.value = alignUp(common.size, s.value);
          if (s.value > UINT32_MAX || s.size > UINT32_MAX - s.value)
            fatal("ld: COMMON too large");
          common.size = s.value + s.size;
          s.sec = &common;
        }
      for (Section& s : obj.sections)
        if (s.live) {
          parts.push(&s);
          for (auto& r : s.rels) {
            Symbol& target = *r.sym->def;
            if (weakCall(r.type, target))
              weak.live = true;
            if (gotRel(r.type) && !target.got) {
              got.push(&target);
              target.got = got.n;
              if (relocatable(target))
                relative++;
            }
            if (r.type == Abs64 && relocatable(target))
              relative++;
          }
        }
    }
  if (weak.live) {
    weak.name = ".text";
    weak.flags = Alloc | Exec;
    weak.data = jumpZero;
    weak.size = sizeof jumpZero;
    parts.push(&weak);
  }
  if (common.size) {
    common.live = true;
    parts.push(&common);
  }
  if (got.n) {
    table.live = true;
    table.size = 8ull * got.n;
    parts.push(&table);
  }
  u64 dot = opts.pie ? 0 : opts.base, tp = 0;
  u32 current = 0, rela = 0, dyn = 0, strings = 0;
  Vec<Section> anchors;
  anchors.resize(actions.n + 4);
  // Place matched input sections in script order. Offsets are final before
  // any relocation is applied, including forward references and TLS.
  Vec<Section*> selected;
  for (const Action& a : actions) {
    if (a.kind == Set) {
      if (current && a.value < dot)
        fatal("ld: location counter moved backwards");
      dot = a.value;
      continue;
    }
    if (a.kind == Align) {
      if (a.value > UINT32_MAX || dot > UINT64_MAX - (a.value - 1))
        fatal("ld: invalid section alignment");
      dot = alignUp(dot, a.value);
      continue;
    }
    if (a.kind == Provide) {
      for (auto& s : in.synthetic)
        if (s.name == a.name) {
          s.sec = &anchors[current];
          s.value = dot - s.sec->addr;
          s.absolute = false;
        }
      continue;
    }
    if (a.kind == Start) {
      current = 0;
      if (a.name == "/DISCARD/")
        continue;
      if (!opts.pie && (a.name == ".rela.dyn" || a.name == ".dynamic"))
        continue;
      bool zero = a.name == ".bss" || a.name == ".tbss";
      u64 flags = Alloc;
      if (a.name == ".text")
        flags |= Exec;
      if (zero || a.name == ".data" || a.name == ".tdata" || a.name == ".dynamic" || a.name == ".got" || a.name == ".data.rel.ro")
        flags |= Write;
      if (a.name == ".tdata" || a.name == ".tbss")
        flags |= Tls;
      current = image.add(a.name, zero ? NoBits : 1, flags, a.value);
      Output& dst = out[current];
      if (a.value > UINT32_MAX || dot > UINT64_MAX - (a.value - 1))
        fatal("ld: invalid section alignment");
      dot = alignUp(dot, a.value);
      if (a.name == ".rela.dyn")
        dot = alignUp(dot, 8);
      dst.addr = dot;
      Section& anchor = anchors[current];
      anchor.addr = dot;
      anchor.out = current;
      anchor.live = true;
      if (a.name == ".rela.dyn") {
        rela = current;
        dst.type = 4;
        dst.entsize = 24;
        dst.align = 8;
        dst.size = 24ull * relative;
      }
      if (a.name == ".dynamic") {
        dyn = current;
        dst.type = 6;
        dst.entsize = 16;
        dst.size = 5 * 16;
      }
      dot += dst.size;
      if (current == rela) {
        u32 syms = image.add(".dynsym", 11, Alloc, 8, 24);
        out[rela].link = syms;
        out[syms].info = 1;
        out[syms].addr = dot;
        out[syms].data.resize(24);
        dot += 24;
        strings = image.add(".dynstr", 3, Alloc, 1);
        out[syms].link = strings;
        out[strings].addr = dot++;
        out[strings].data.resize(1);
      }
      continue;
    }
    if (!current)
      continue;
    Output& dst = out[current];
    selected.resize(0);
    for (auto* s : parts)
      if (!s->out && matches(s->name, a.name))
        selected.push(s);
    if (a.sort)
      msort(selected, [](Section* a, Section* b) { return priority(a->name) < priority(b->name); });
    for (Section* s : selected) {
      if ((s->flags & Tls) && s->align > opts.tlsLimit)
        fatal("ld: TLS alignment exceeds script limit");
      if (s->align > dst.align)
        dst.align = s->align;
      if (s->size > UINT32_MAX || s->align > UINT32_MAX || dot > UINT64_MAX - s->size - s->align)
        fatal("ld: section too large");
      dot = alignUp(dot, s->align);
      s->addr = dot;
      s->offset = dot - dst.addr;
      s->out = current;
      dot += s->size;
      dst.size = dot - dst.addr;
      dst.flags |= s->flags & (Write | Exec | Tls);
      if (dst.flags & Tls)
        tp = alignUp(dot, dst.align);
    }
  }
  for (Section* s : parts) {
    if (!s->out) {
      if (s->size)
        fatal("ld: unmapped section '%.*s'", (int)s->name.size(), s->name.data());
      continue;
    }
    Output& d = out[s->out];
    if (d.size > UINT32_MAX || s->offset > d.size || s->size > d.size - s->offset)
      fatal("ld: section too large");
    if (d.type == NoBits) {
      if (s->data && s->size)
        fatal("ld: initialized data in NOBITS");
      continue;
    }
    d.data.resize(d.size);
    if (s->data && s->size)
      memcpy(d.data.p + s->offset, s->data, s->size);
  }
  if (opts.pie) {
    if (!rela || !dyn)
      fatal("ld: PIE needs .rela.dyn and .dynamic");
    out[dyn].link = strings;
    auto& tags = out[dyn].data;
    auto tag = [&](u64 key, u64 value) {
      put64(tags, key);
      put64(tags, value);
    };
    tag(0x6ffffffb, 0x8000000);
    tag(7, out[rela].addr);
    tag(8, out[rela].size);
    tag(9, 24);
    tag(0, 0);
  }
  auto fix = [&](u64 place, u64 value) {
    if (!opts.pie)
      return;
    auto& bytes = out[rela].data;
    put64(bytes, place);
    put64(bytes, Relative);
    put64(bytes, value);
  };
  for (u32 i = 0; i < got.n; i++) {
    u64 value = address(*got[i]);
    setN(out[table.out].data.p + table.offset + i * 8, value, 8, false);
    if (got[i]->sec)
      fix(table.addr + i * 8, value);
  }
  for (Section* s : parts)
    for (auto& r : s->rels) {
      Symbol& target = *r.sym->def;
      if (target.sec && !target.sec->live)
        fatal("ld: reference in %.*s to discarded section %.*s (%.*s)", (int)s->name.size(), s->name.data(), (int)target.sec->name.size(), target.sec->name.data(), (int)target.name.size(), target.name.data());
      u64 place = s->addr + r.off, value = address(target) + r.add;
      u32 width = r.type == Abs64 || r.type == Pc64 ? 8 : 4;
      if (!s->data || s->size < width || r.off > s->size - width)
        fatal("ld: invalid relocation offset");
      if (r.type == Abs64) {
        if (target.sec)
          fix(place, value);
      } else if (weakCall(r.type, target))
        value = weak.addr + r.add - place;
      else if (r.type == Pc32 || r.type == Plt32 || r.type == Pc64)
        value -= place;
      else if (gotRel(r.type))
        value = table.addr + (target.got - 1) * 8 + r.add - place;
      else if (r.type == TpOff)
        value -= tp;
      else if ((r.type != Abs32 && r.type != Abs32S) || opts.pie)
        fatal("ld: unsupported static relocation %u", r.type);
      if (width == 4 && (r.type == Abs32 ? (u64)(u32)value : (u64)(i64)(i32)value) != value)
        fatal("ld: relocation %u out of range for '%.*s'", r.type, (int)target.name.size(), target.name.data());
      setN(out[s->out].data.p + s->offset + r.off, value, width, false);
    }
  if (!in.entry->sec->out || !(in.entry->sec->flags & Exec))
    fatal("ld: invalid ELF entry point");
  image.write(opts, address(*in.entry));
}
}  // namespace ldelf
