// rivr - placement and relocation of compiled code
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "codegen/link.h"

Layout layoutAt(const Obj& o, u64 textVA, u64 page) {
  Layout L;
  L.textVA = textVA;
  L.roVA = textVA + alignUp(o.text.n, page);
  return L;
}

void link(Obj& o, Target& T, const Layout& L) {
  for (const Reloc& r : o.relocs) {
    u64 P = L.textVA + r.off;
    u64 S = (r.skind == RS_FUNC ? funcAddr(o, L, r.sym) : L.roVA + o.dataOff[r.sym]) + r.addend;
    T.applyReloc(o, r, P, S);
  }
}
