// rivr - shared NEON widening/narrowing pattern recognition (arm and arm32)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "codegen/isel.h"

struct NeonShrn {
  static constexpr bool zeroInit = true;
  Inst* src = nullptr;
  u8 shift = 0, round = 0, sat = 0;
};

RIVR_NOINLINE inline bool neonSplatConst(Inst* x, u32 bits, u64 want) {
  if (x->op != ::Op::VSplat || !ISel::isC(x->args[0]))
    return false;
  u64 mask = lowMask(bits);
  return ((u64)x->args[0]->imm & mask) == (want & mask);
}

// t + (t >> k) uses the accumulator for both inputs of the shift and add.
RIVR_NOINLINE inline Inst* neonSra(Inst* i, const Vec<u8>& skip) {
  Inst* sum = i->op == ::Op::ShrL ? ISel::realUser(i) : i;
  if (!sum || sum->op != ::Op::Add || (skip.n && skip[sum->id]))
    return nullptr;
  for (u32 k = 0; k < 2; k++) {
    Inst* sh = sum->args[k];
    if ((i == sum || i == sh) && sh->op == ::Op::ShrL && sh->bb == sum->bb && sh->args[0] == sum->args[1 - k] &&
        ISel::isC(sh->args[1]) && sh->args[1]->imm > 0 && sh->args[1]->imm < 8 * laneBytes(sh->ty) &&
        ISel::realUsers(sh) == 1)
      return sh;
  }
  return nullptr;
}

// match shrn / rshrn: right shift (with optional rounding add in its sum tree) feeding a narrowing store
RIVR_NOINLINE inline bool neonMatchShrn(Inst* val, Block* b, u32 nbBits, Vec<u8>& skip, NeonShrn& out,
                                        Vec<Inst*>* bypass = nullptr) {
  if ((val->op != ::Op::ShrL && val->op != ::Op::ShrA) || val->bb != b || ISel::realUsers(val) != 1 ||
      !ISel::isC(val->args[1]))
    return false;
  i64 sh = val->args[1]->imm;
  if (sh < 1 || sh > (i64)nbBits)
    return false;
  Inst* src = val->args[0];
  u8 rnd = 0;
  u64 half = 1ull << (sh - 1);
  u32 steps = 0;
  auto findHalf = [&](auto& self, Inst* cur) -> bool {
    if (++steps > 32 || cur->bb != b || ISel::realUsers(cur) != 1 || skip[cur->id])
      return false;
    if (cur->op == ::Op::Add) {
      for (u32 j = 0; j < 2; j++)
        if (neonSplatConst(cur->args[j], 2 * nbBits, half)) {
          skip[cur->id] = 1;
          if (cur == src)
            src = cur->args[1 - j];
          else
            (*bypass)[cur->id] = cur->args[1 - j];
          rnd = 1;
          return true;
        }
      return bypass && (self(self, cur->args[0]) || self(self, cur->args[1]));
    }
    return bypass && cur->op == ::Op::Sub && self(self, cur->args[0]);
  };
  findHalf(findHalf, src);
  skip[val->id] = 1;
  out = NeonShrn{src, (u8)sh, rnd, 0};
  return true;
}

// match UMin (or SMin when allowSMin) clamping a value to (1 << dstBits) - 1
RIVR_NOINLINE inline Inst* neonMatchClamp(Inst* val, Block* b, u32 dstBits, bool allowSMin = false) {
  if ((val->op != ::Op::UMin && (!allowSMin || val->op != ::Op::SMin)) || val->bb != b || ISel::realUsers(val) != 1)
    return nullptr;
  u64 lim = (1ull << dstBits) - 1;
  u32 srcBits = 8 * laneBytes(val->ty);
  for (u32 j = 0; j < 2; j++)
    if (neonSplatConst(val->args[j], srcBits, lim))
      return val->args[1 - j];
  return nullptr;
}

// whether x (a narrow load, field, unpack, or constant splat) fits in narrow
// width N = 8 << (L - 1) with signedness sgn (0 unsigned, 1 signed)
RIVR_NOINLINE inline bool neonNarrowFit(Inst* x, u32 L, bool sgn) {
  u32 N = 8u << (L - 1);
  if (x->op == ::Op::VLoad || x->op == ::Op::VField || x->op == ::Op::VUnpack) {
    u32 s = (u32)__builtin_ctz(x->size);
    if (s >= L)
      return false;
    return s < L - 1 ? (sgn || !x->sign) : (bool)x->sign == sgn;
  }
  if (x->op == ::Op::VSplat && ISel::isC(x->args[0])) {
    u64 mask = lowMask(2 * N);
    u64 v = (u64)x->args[0]->imm & mask;
    if (!sgn)
      return v < (1ull << N);
    i64 sv = (i64)(v << (64 - 2 * N)) >> (64 - 2 * N);
    return sv >= -(1ll << (N - 1)) && sv < (1ll << (N - 1));
  }
  return false;
}
