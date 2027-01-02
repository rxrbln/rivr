// rivr - compiler from bytecode to machine code
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "examples/vm/jsjit.h"

// --- High-Performance RIR SSA JIT Compiler (using librivr.a) ---

// before or after each instruction of block b
void LocalLiveness::fill(u32 b) {
  cached = b;
  rows.resize((size_t)(bbStart[b + 1] - bbStart[b]) * words);
  std::vector<u64> live(out.begin() + (ptrdiff_t)((size_t)b * words), out.begin() + (ptrdiff_t)((size_t)(b + 1) * words));
  for (u32 k = bbStart[b + 1]; k-- > bbStart[b];) {
    const BcInst& bi = fn->code[k];
    const u32 l = bi.imm;
    u64* row = &rows[(size_t)(k - bbStart[b]) * words];
    for (u32 w = 0; w < words; w++)
      row[w] = live[w] | always_[w];
    if (l >= fn->nlocals)
      continue;
    if (writes(bi))
      live[l / 64] &= ~(1ULL << (l % 64));
    else if (reads(bi)) {
      live[l / 64] |= 1ULL << (l % 64);
      row[l / 64] |= 1ULL << (l % 64);
    }
  }
}

u32 JitLower::getWasmCallSig(u8 fastKind) {
  u32 idx = (u32)(fastKind - 1);
  if (wasmCallSig[idx] != UINT32_MAX)
    return wasmCallSig[idx];
  bool isI32 = (fastKind == 1 || fastKind == 2);
  u32 nArgs = (fastKind == 1 || fastKind == 3) ? 1u : 2u;
  Vec<AbiArg> abiP;
  abiP.resize(1 + nArgs);
  abiP[0].ty = IT_W;
  abiP[0].size = M.wordBits / 8;
  for (u32 k = 0; k < nArgs; k++) {
    abiP[1 + k].ty = isI32 ? IT_W : IT_F64;
    abiP[1 + k].size = isI32 ? kPtrSz : 8;
  }
  AbiArg abiR;
  abiR.ty = isI32 ? IT_W : IT_F64;
  abiR.size = isI32 ? kPtrSz : 8;
  AbiSig asig;
  abiSignature(M, abiP, abiR, asig);
  CallSig cs;
  cs.locs = std::move(asig.locs);
  cs.rets = std::move(asig.rets);
  cs.locFirst = std::move(asig.locFirst);
  cs.retTy.push(abiR.ty);
  cs.argStack = asig.argStack;
  cs.pop = asig.pop;
  wasmCallSig[idx] = M.sigs.n;
  M.sigs.push(std::move(cs));
  return wasmCallSig[idx];
}

u32 JitLower::getJitEntryCallSig() {
  ranCode = true;  // a function of the script is called
  if (jitEntryCallSig != UINT32_MAX)
    return jitEntryCallSig;
  Vec<AbiArg> abiP;
  abiP.resize(5);
  const u8 pTys[5] = {IT_W, IT_W, kValTy, IT_W, IT_W};
  const u32 pSzs[5] = {kPtrSz, kPtrSz, 8u, kPtrSz, kPtrSz};
  for (int si = 0; si < 5; si++) {
    abiP[si].ty = pTys[si];
    abiP[si].size = pSzs[si];
  }
  AbiArg abiR;
  abiR.ty = kValTy;
  abiR.size = 8u;
  AbiSig asig;
  abiSignature(M, abiP, abiR, asig);
  CallSig cs;
  cs.locs = std::move(asig.locs);
  cs.rets = std::move(asig.rets);
  cs.locFirst = std::move(asig.locFirst);
  cs.retTy.push(kValTy);
  cs.argStack = asig.argStack;
  cs.pop = asig.pop;
  jitEntryCallSig = M.sigs.n;
  M.sigs.push(std::move(cs));
  return jitEntryCallSig;
}

u32 JitLower::getJitFastCallSig(u32 argc) {
  ranCode = true;  // a function of the script is called
  if (jitFastCallSig[argc] != UINT32_MAX)
    return jitFastCallSig[argc];
  Vec<AbiArg> abiP;
  abiP.resize(3u + argc);
  abiP[0].ty = IT_W;
  abiP[0].size = kPtrSz;
  abiP[1].ty = IT_W;
  abiP[1].size = kPtrSz;
  abiP[2].ty = kValTy;
  abiP[2].size = 8u;
  for (u32 k = 0; k < argc; k++) {
    abiP[3u + k].ty = kValTy;
    abiP[3u + k].size = 8u;
  }
  AbiArg abiR;
  abiR.ty = kValTy;
  abiR.size = 8u;
  AbiSig asig;
  abiSignature(M, abiP, abiR, asig);
  CallSig cs;
  cs.locs = std::move(asig.locs);
  cs.rets = std::move(asig.rets);
  cs.locFirst = std::move(asig.locFirst);
  cs.retTy.push(kValTy);
  cs.argStack = asig.argStack;
  cs.pop = asig.pop;
  jitFastCallSig[argc] = M.sigs.n;
  M.sigs.push(std::move(cs));
  return jitFastCallSig[argc];
}

bool JitLower::isSpecializableHoMethod(const JSProto* M, u32 cbParam, int depth, bool allowDeleg) {
  if (depth > 2 || !M || M->hasTry || M->isAsync || M->isGen || M->hasRest || M->hasArguments ||
      M->nparams == 0 || M->nparams > 4 || cbParam >= M->nparams || M->code.empty() || M->code.size() > 96u)
    return false;
  const auto& cc = M->code;
  u32 n = (u32)cc.size();
  std::vector<u8> ldr(n, 0);
  ldr[0] = 1;
  for (u32 pc = 0; pc < n; pc++) {
    BcOp op = cc[pc].op;
    if (op == BcOp::DirectEval || op == BcOp::WithObj || op == BcOp::WithHas)
      return false;
    if (op == BcOp::Jmp || op == BcOp::JmpFalse || op == BcOp::JmpTrue || op == BcOp::JmpNotNullish) {
      if (cc[pc].imm < n)
        ldr[cc[pc].imm] = 1;
      if (pc + 1 < n)
        ldr[pc + 1] = 1;
    } else if (op == BcOp::Switch) {
      for (u32 t : M->switches[cc[pc].imm].uniqueTargets)
        if (t < n)
          ldr[t] = 1;
      if (pc + 1 < n)
        ldr[pc + 1] = 1;
    }
  }
  auto anyTainted = [](const std::vector<u8>& v) -> bool {
    for (u8 t : v)
      if (t)
        return true;
    return false;
  };
  bool hasUse = false;
  std::vector<u8> sim;
  for (u32 pc = 0; pc < n; pc++) {
    if (ldr[pc]) {
      if (anyTainted(sim))
        return false;
      sim.clear();
    }
    const BcInst& in = cc[pc];
    if ((in.op == BcOp::StoreLocal || in.op == BcOp::AllocUpval || in.op == BcOp::LoadCell || in.op == BcOp::StoreCell) &&
        in.imm == cbParam)
      return false;
    if (in.op == BcOp::LoadLocal) {
      sim.push_back(in.imm == cbParam ? 1 : 0);
    } else if (in.op == BcOp::Dup) {
      if (!sim.empty() && sim.back())
        return false;
      sim.push_back(0);
    } else if (in.op == BcOp::Pop) {
      if (!sim.empty())
        sim.pop_back();
    } else if (in.op == BcOp::CallVal) {
      u32 ac = in.aux;
      if (sim.size() >= ac + 1) {
        for (u32 k = 0; k < ac; k++)
          if (sim[sim.size() - ac + k])
            return false;
        if (sim[sim.size() - ac - 1])
          hasUse = true;
        sim.resize(sim.size() - ac - 1);
        sim.push_back(0);
      } else {
        if (anyTainted(sim))
          return false;
        sim.clear();
        sim.push_back(0);
      }
    } else if (in.op == BcOp::CallMethod) {
      u32 ac = in.aux;
      if (sim.size() >= ac + 2) {
        if (sim[sim.size() - ac - 1] || sim[sim.size() - ac - 2])
          return false;
        int cbArg = -1;
        for (u32 k = 0; k < ac; k++) {
          if (sim[sim.size() - ac + k]) {
            if (!allowDeleg || cbArg >= 0)
              return false;
            cbArg = (int)k;
          }
        }
        if (cbArg >= 0) {
          const CallIC& cic = jitUse(M)->callICs[in.imm];
          if (cic.mega || cic.count != 1 || !isTag(cic.targets[0], TAG_FUNC))
            return false;
          JSProto* tgt = asPtr<JSClosure>(cic.targets[0])->proto;
          if (!tgt || tgt == M || !isSpecializableHoMethod(tgt, (u32)cbArg, depth + 1, allowDeleg))
            return false;
          hasUse = true;
        }
        sim.resize(sim.size() - ac - 2);
        sim.push_back(0);
      } else {
        if (anyTainted(sim))
          return false;
        sim.clear();
        sim.push_back(0);
      }
    } else if (in.op == BcOp::Jmp || in.op == BcOp::JmpFalse || in.op == BcOp::JmpTrue ||
               in.op == BcOp::JmpNotNullish || in.op == BcOp::Switch || in.op == BcOp::Ret || in.op == BcOp::Throw) {
      if (anyTainted(sim))
        return false;
      sim.clear();
    } else {
      int del = stackDelta(M, in);
      int pops = 1 - del;
      if (in.op == BcOp::Swap || in.op == BcOp::Dup2 || in.op == BcOp::SetHomeObj)
        pops = 2;
      else if (in.op == BcOp::StoreLocal || in.op == BcOp::StoreCell || in.op == BcOp::StoreUpval || in.op == BcOp::StoreGlobal)
        pops = 1;
      else if (in.op == BcOp::SetProp)
        pops = 2;
      else if (in.op == BcOp::SetElem)
        pops = 3;
      if (pops > (int)sim.size()) {
        if (anyTainted(sim))
          return false;
      } else {
        for (int k = 0; k < pops; k++)
          if (sim[sim.size() - 1 - (size_t)k])
            return false;
      }
      while (del < 0 && !sim.empty()) {
        sim.pop_back();
        del++;
      }
      if (del > 0)
        for (int k = 0; k < del; k++)
          sim.push_back(0);
      else if (!sim.empty() && in.op != BcOp::StoreLocal && in.op != BcOp::StoreCell &&
               in.op != BcOp::StoreUpval && in.op != BcOp::StoreGlobal)
        sim.back() = 0;
    }
  }
  return hasUse && !anyTainted(sim);
}

u32 JitLower::requestHoSpec(JSProto* method, u32 cbParam, JSProto* cbProto, bool& outCanAlloc) {
  u64 key = ((u64)method->id << 32) | ((u64)(cbParam & 15u) << 28) | ((u64)cbProto->id & 0x0fffffffULL);
  if (auto it = specHoFuncs.find(key); it != specHoFuncs.end()) {
    outCanAlloc = it->second.second;
    return it->second.first;
  }
  if (pendingHoSpecs.size() >= 24u)
    return UINT32_MAX;
  bool cbAlloc = batchMap.count(cbProto) ? batchMap.at(cbProto).canAlloc : (cbProto->jitEntry ? cbProto->jitCanAlloc : true);
  bool mAlloc = batchMap.count(method) ? batchMap.at(method).canAlloc : true;
  outCanAlloc = mAlloc || cbAlloc;
  std::string nm = "js_ho_" + std::to_string(method->id) + "_" + std::to_string(cbProto->id) + "_" + std::to_string(cbParam);
  IRFunc* sf = vmAddIRFunc(M, nm.c_str(), kValTy, {IT_W, IT_W, kValTy}, false);
  for (u32 k = 0; k < method->nparams; k++)
    sf->paramTy.push(kValTy);
  sf->nparams = sf->paramTy.n;
  vmEnableJitCC(M, sf);
  sf->softInline = true;
  if (method->code.size() <= 56u)
    sf->inlineHint = true;
  specHoFuncs[key] = {sf->index, outCanAlloc};
  pendingHoSpecs.push_back({method, sf, cbParam, cbProto, outCanAlloc});
  return sf->index;
}

u8 JitLower::shapeSlotTbaa(u32 sid, u32 slot) const {
  if (sid < rt.shapes.size() && !rt.shapes[sid].multiProto && rt.shapes[sid].uniqueProto) {
    JSObject* up = rt.shapes[sid].uniqueProto;
    u32 pid = 0;
    if (up != rt.objProto) {
      u32 rsid = rt.findProtoRootShape(up);
      pid = rsid ? (rsid + 1u) : 1u;
    }
    u32 h = (pid * 37u) ^ ((slot & 15u) * 17u);
    return (u8)(TC_OBJ_SLOT_BASE + (h % 192u));
  }
  return TC_ANY;
}

u8 JitLower::shapesSlotTbaa(const std::vector<u32>& sids, u32 slot) const {
  if (sids.empty())
    return TC_ANY;
  u32 s0 = sids[0];
  if (s0 >= rt.shapes.size() || rt.shapes[s0].multiProto || !rt.shapes[s0].uniqueProto)
    return TC_ANY;
  JSObject* p0 = rt.shapes[s0].uniqueProto;
  for (size_t i = 1; i < sids.size(); i++) {
    u32 si = sids[i];
    if (si >= rt.shapes.size() || rt.shapes[si].multiProto || rt.shapes[si].uniqueProto != p0)
      return TC_ANY;
  }
  return shapeSlotTbaa(s0, slot);
}

void JitLower::PlaceMarks::mark(u32 off) {
  lastOff = off;
  u32 id;
  if (off >= SmallU32Map::TOMB) {
    if (!noneId) {
      jl.places.push_back(CodePlace{proto, off, parent});
      noneId = (u32)jl.places.size();
    }
    id = noneId;
  } else {
    id = known.find(off);
    if (id == SmallU32Map::EMPTY) {
      jl.places.push_back(CodePlace{proto, off, parent});
      id = (u32)jl.places.size();
      known.set(off, id);
    }
  }
  auto& l = jl.pmMarks;
  if (l.empty() || l.back().second != id)
    l.push_back({f->nextId, id});
}

void JitLower::PlaceMarks::at(u32 pc) {
  const size_t n = jl.pmOffs.size();
  u32 off = ~0u;
  if (offsBase < n) {
    const auto* p = jl.pmOffs.data();
    if (offCur > offsBase && p[offCur - 1].first > pc) {
      auto beg = jl.pmOffs.begin() + (ptrdiff_t)offsBase;
      const auto it = std::upper_bound(beg, jl.pmOffs.end(), std::make_pair(pc, ~0u));
      offCur = (size_t)(it - jl.pmOffs.begin());
    } else {
      while (offCur < n && p[offCur].first <= pc)
        offCur++;
    }
    if (offCur > offsBase)
      off = p[offCur - 1].second;
  }
  if (off != lastOff)
    mark(off);
}

JitLower::PlaceMarks::~PlaceMarks() {
  jl.pmOffs.resize(offsBase);
  jl.placeMarks = outer;
  if (inlined) {
    jl.pmMarks.push_back({f->nextId, parent});
    return;
  }
  const auto& marks = jl.pmMarks;
  const size_t mn = marks.size();
  if (!mn)
    return;
  size_t mi = 0;
  for (Block* b : f->blocks)
    for (Inst* i : b->insts)
      if (i->op == Op::Call || i->op == Op::CallInd) {
        u32 iid = i->id;
        if (iid < marks[0].first)
          continue;
        if (iid < marks[mi].first) {
          const auto it = std::upper_bound(marks.begin(), marks.end(), std::make_pair(iid, ~0u));
          mi = (size_t)(it - marks.begin()) - 1;
        } else {
          while (mi + 1 < mn && marks[mi + 1].first <= iid)
            mi++;
        }
        u32 id = marks[mi].second;
        // The interpreter goes on with this activation: it has an entry of its own
        if (i->op == Op::Call && ((u32)i->imm == jl.h[H_BAILOUT] || (u32)i->imm == jl.h[H_CALLINTERP]))
          id = jl.places[id - 1].parent;
        i->loc.line = id ? id + 1 : JitCode::NO_PLACE;
      }
}

bool JitLower::isConstRetMethod(const JSProto* p, JSVal* outVal) {
  if (!p || p->isLazy || p->hasTry || p->isAsync || p->isGen || p->hasRest || p->hasArguments || p->usesNewTarget)
    return false;
  if (p->code.size() == 1 && p->code[0].op == BcOp::Ret) {
    if (outVal)
      *outVal = JS_UNDEF;
    return true;
  }
  if (p->code.size() == 2 && p->code[1].op == BcOp::Ret) {
    const BcInst& b0 = p->code[0];
    if (b0.op == BcOp::PushVal) {
      if (outVal)
        *outVal = p->vals[b0.imm];
      return true;
    }
    if (b0.op == BcOp::PushNum) {
      if (outVal)
        *outVal = fromNum(p->nums[b0.imm]);
      return true;
    }
  }
  return false;
}

auto JitLower::directNat(const JSRuntime& rt, JSVal callee) -> const DirectNat* {
  static const DirectNat kNats[] = {
      {"js_n_map_get", natMapGet, NK_MAP, 0},
      {"js_n_map_has", natMapHas, NK_MAP, 0},
      {"js_n_map_set", natMapSet, NK_MAP, DirectNat::MAY_ALLOC},
      {"js_n_map_delete", natMapDelete, NK_MAP, 0},
      {"js_n_set_has", natSetHas, NK_SET, 0},
      {"js_n_set_add", natSetAdd, NK_SET, DirectNat::MAY_ALLOC},
      {"js_n_set_delete", natSetDelete, NK_SET, 0},
      {"js_n_wm_get", natWeakMapGet, NK_WEAKMAP, 0},
      {"js_n_wm_has", natWeakMapHas, NK_WEAKMAP, 0},
      {"js_n_wm_set", natWeakMapSet, NK_WEAKMAP, DirectNat::MAY_ALLOC},
      {"js_n_wm_delete", natWeakMapDelete, NK_WEAKMAP, 0},
      {"js_n_ws_has", natWeakSetHas, NK_WEAKSET, 0},
      {"js_n_ws_add", natWeakSetAdd, NK_WEAKSET, DirectNat::MAY_ALLOC},
      {"js_n_ws_delete", natWeakSetDelete, NK_WEAKSET, 0},
      {"js_n_lower", natStrCase<false, false>, DirectNat::STR, DirectNat::MAY_ALLOC},
      {"js_n_upper", natStrCase<true, false>, DirectNat::STR, DirectNat::MAY_ALLOC},
      {"js_n_trim", natStrTrimEnds<true, true>, DirectNat::STR, DirectNat::MAY_ALLOC},
      {"js_n_trim_start", natStrTrimEnds<true, false>, DirectNat::STR, DirectNat::MAY_ALLOC},
      {"js_n_trim_end", natStrTrimEnds<false, true>, DirectNat::STR, DirectNat::MAY_ALLOC},
      {"js_n_str_cpat", natStrCodePointAt, DirectNat::STR, DirectNat::PRIMS | DirectNat::MAY_ALLOC},
      {"js_n_str_at", natStrAt, DirectNat::STR, DirectNat::PRIMS | DirectNat::MAY_ALLOC},
      {"js_n_str_starts", natStrStartsWith, DirectNat::STR, DirectNat::PRIMS | DirectNat::MAY_ALLOC},
      {"js_n_str_ends", natStrEndsWith, DirectNat::STR, DirectNat::PRIMS | DirectNat::MAY_ALLOC},
      {"js_n_str_includes", natStrIncludes, DirectNat::STR, DirectNat::PRIMS | DirectNat::MAY_ALLOC},
      {"js_n_str_last", natStrLastIndexOf, DirectNat::STR, DirectNat::PRIMS | DirectNat::MAY_ALLOC},
      {"js_n_asin", natMath1<std::asin>, DirectNat::ANY, DirectNat::NUMS},
      {"js_n_acos", natMath1<std::acos>, DirectNat::ANY, DirectNat::NUMS},
      {"js_n_atan", natMath1<std::atan>, DirectNat::ANY, DirectNat::NUMS},
      {"js_n_atan2", natMathAtan2, DirectNat::ANY, DirectNat::NUMS},
      {"js_n_expm1", natMath1<std::expm1>, DirectNat::ANY, DirectNat::NUMS},
      {"js_n_log2", natMath1<std::log2>, DirectNat::ANY, DirectNat::NUMS},
      {"js_n_log10", natMath1<std::log10>, DirectNat::ANY, DirectNat::NUMS},
      {"js_n_log1p", natMath1<std::log1p>, DirectNat::ANY, DirectNat::NUMS},
      {"js_n_cbrt", natMath1<jsCbrt>, DirectNat::ANY, DirectNat::NUMS},
      {"js_n_sinh", natMath1<std::sinh>, DirectNat::ANY, DirectNat::NUMS},
      {"js_n_cosh", natMath1<std::cosh>, DirectNat::ANY, DirectNat::NUMS},
      {"js_n_tanh", natMath1<std::tanh>, DirectNat::ANY, DirectNat::NUMS},
      {"js_n_round", natMathRound, DirectNat::ANY, DirectNat::NUMS},
      {"js_n_trunc", natMathTrunc, DirectNat::ANY, DirectNat::NUMS},
      {"js_n_sign", natMathSign, DirectNat::ANY, DirectNat::NUMS},
      {"js_n_clz32", natMathClz32, DirectNat::ANY, DirectNat::NUMS},
      {"js_n_imul", natMathImul, DirectNat::ANY, DirectNat::NUMS},
      {"js_n_fround", natMathFround, DirectNat::ANY, DirectNat::NUMS},
      {"js_n_min", natMathMin, DirectNat::ANY, DirectNat::NUMS},
      {"js_n_max", natMathMax, DirectNat::ANY, DirectNat::NUMS},
      {"js_n_random", natMathRandom, DirectNat::ANY, 0},
      {"js_n_is_int", natNumIsInt, DirectNat::ANY, 0},
      {"js_n_is_safe", natNumIsSafeInt, DirectNat::ANY, 0},
      {"js_n_is_finite", natNumIsFinite, DirectNat::ANY, 0},
      {"js_n_is_nan", natNumIsNaN, DirectNat::ANY, 0},
  };
  if (!isTag(callee, TAG_FUNC))
    return nullptr;
  const JSClosure* cl = asPtr<JSClosure>(callee);
  if (cl->proto || !cl->native || cl->nupvals || (cl->flags & CL_NEW_ONLY) || rt.needsRealm(cl))
    return nullptr;
  for (const DirectNat& d : kNats)
    if (d.fn == cl->native)
      return &d;
  return nullptr;
}

// The others can run code of the script: accessors, a Proxy, valueOf, toString, iterators, callbacks
bool JitLower::runsNoCode(u32 id) {
  switch (id) {
  case H_FMOD:
  case H_POW:
  case H_SIN:
  case H_COS:
  case H_SINCOS:
  case H_TAN:
  case H_EXP:
  case H_LOG:
  case H_MAKEITER:
  case H_BAILOUT:
  case H_MAPSET:
  case H_TYPEOF:
  case H_TRUTHY:
  case H_NEWINST:
  case H_NEWO:
  case H_NEWA:
  case H_ALLOCUV:
  case H_CLOSURE:
  case H_MAT_CL:
  case H_SETHOME:
  case H_MAKEARGS:
  case H_GETNT:
  case H_REST:
  case H_PUSH:
  case H_PACK_I32_ARR:
  case H_STAMP_ARR_OBJ_MONO:
  case H_STRSLICE_ASCII:
  case H_STR_CHARCODEAT:
  case H_STR_CHARAT:
  case H_STR_INDEXOF:
  case H_ITERLEN:
  case H_SLICEREST:
  case H_HASPRIV:
  case H_NEWREGEX:
  case H_THROW:
  case H_THROW_TDZ:
  case H_THROW_CONST:
  case H_COERCE_THIS:
  case H_CHECK_DEADLINE:
  case H_PROMOTE_TIER2:
  case H_PROMOTE_TIER3:
  case H_ARR_FILL_I32:
  case H_ARR_COPY_I32:
  case H_MARK_OBJ_POLY:
  case H_TRY_ENTER:
  case H_TRY_SETJMP:
    return true;
  default:
    return false;
  }
}

u32 JitLower::getH(u32 id) {
  ranCode |= !runsNoCode(id);
  if (h[id] != UINT32_MAX)
    return h[id];
  static const VmHostDesc kDesc[H_COUNT] = {
      {"js_getprop", (void*)&js_getprop, kValTy, 3, {IT_W, kValTy, IT_W}},
      {"js_setprop", (void*)&js_setprop, kValTy, 4, {IT_W, kValTy, IT_W, kValTy}},
      {"js_setprop_strict", (void*)&js_setprop_strict, kValTy, 4, {IT_W, kValTy, IT_W, kValTy}},
      {"js_delprop", (void*)&js_delprop, kValTy, 4, {IT_W, kValTy, IT_W, IT_W}},
      {"js_getelem", (void*)&js_getelem, kValTy, 4, {IT_W, kValTy, kValTy, IT_W}},
      {"js_setelem", (void*)&js_setelem, kValTy, 5, {IT_W, kValTy, kValTy, kValTy, IT_W}},
      {"js_setelem_strict", (void*)&js_setelem_strict, kValTy, 5, {IT_W, kValTy, kValTy, kValTy, IT_W}},
      {"js_delelem", (void*)&js_delelem, kValTy, 4, {IT_W, kValTy, kValTy, IT_W}},
      {"js_binop", fromClean<&js_binop>(), kValTy, 4, {IT_W, IT_W, kValTy, kValTy}},
      {"js_concat3", fromClean<&js_concat3>(), kValTy, 4, {IT_W, kValTy, kValTy, kValTy}},
      {"js_unop", (void*)&js_unop, kValTy, 3, {IT_W, IT_W, kValTy}},
      {"js_fmod", (void*)&js_fmod, IT_F64, 2, {IT_F64, IT_F64}},
      {"js_pow", (void*)&js_pow, IT_F64, 2, {IT_F64, IT_F64}},
      {"js_sin", (void*)&js_sin, IT_F64, 1, {IT_F64}},
      {"js_cos", (void*)&js_cos, IT_F64, 1, {IT_F64}},
      {"js_sincos", (void*)&js_sincos, IT_F64, 2, {IT_F64, IT_W}},
      {"js_tan", (void*)&js_tan, IT_F64, 1, {IT_F64}},
      {"js_exp", (void*)&js_exp, IT_F64, 1, {IT_F64}},
      {"js_log", (void*)&js_log, IT_F64, 1, {IT_F64}},
      {"js_gen_next", (void*)&js_gen_next, kValTy, 3, {IT_W, kValTy, kValTy}},
      {"js_make_iter_result", fromClean<&js_make_iter_result>(), kValTy, 3, {IT_W, kValTy, IT_W}},
      {"js_call_interp", (void*)&js_call_interp, kValTy, 5, {IT_W, IT_W, kValTy, IT_W, IT_W}},
      {"js_bailout", (void*)&js_bailout, kValTy, 5, {IT_W, IT_W, kValTy, kValTy, IT_W}},
      {"js_map_set", (void*)&js_map_set, kValTy, 4, {IT_W, kValTy, kValTy, kValTy}},
      {"js_tonum", (void*)&js_tonum, IT_F64, 2, {IT_W, kValTy}},
      {"js_typeof", (void*)&js_typeof, kValTy, 2, {IT_W, kValTy}},
      {"js_truthy", (void*)&js_truthy, IT_W, 1, {kValTy}},
      {"js_new_inst", fromClean<&js_new_inst>(), kValTy, 2, {IT_W, IT_W}},
      {"js_new_obj", fromClean<&js_new_obj>(), kValTy, 4, {IT_W, IT_W, IT_W, IT_W}},
      {"js_new_arr", fromClean<&js_new_arr>(), kValTy, 3, {IT_W, IT_W, IT_W}},
      {"js_new_typed", fromClean<&js_new_typed>(), kValTy, 3, {IT_W, IT_W, kValTy}},
      {"js_alloc_upval", fromClean<&js_alloc_upval>(), kValTy, 1, {IT_W}},
      {"js_closure", fromClean<&js_closure>(), kValTy, 4, {IT_W, IT_W, IT_W, IT_W}},
      {"js_materialize_cl", (void*)&js_materialize_cl, kValTy, 2, {IT_W, kValTy}},
      {"js_set_class_proto", (void*)&js_set_class_proto, kValTy, 3, {IT_W, kValTy, kValTy}},
      {"js_set_home_obj", (void*)&js_set_home_obj, kValTy, 3, {IT_W, kValTy, kValTy}},
      {"js_get_super_prop", (void*)&js_get_super_prop, kValTy, 4, {IT_W, IT_W, kValTy, IT_W}},
      {"js_get_super_elem", (void*)&js_get_super_elem, kValTy, 4, {IT_W, IT_W, kValTy, kValTy}},
      {"js_make_arguments", fromClean<&js_make_arguments>(), kValTy, 5, {IT_W, IT_W, IT_W, IT_W, IT_W}},
      {"js_args_elem_slow", (void*)&js_args_elem_slow, kValTy, 6, {IT_W, IT_W, IT_W, IT_W, IT_W, kValTy}},
      {"js_get_new_target", (void*)&js_get_new_target, kValTy, 2, {IT_W, IT_W}},
      {"js_call_val", fromClean<&js_call_val>(), kValTy, 6, {IT_W, kValTy, kValTy, IT_W, IT_W, IT_W}},
      {"js_call_val_scope", fromClean<&js_call_val_scope>(), kValTy, 6, {IT_W, kValTy, kValTy, IT_W, IT_W, IT_W}},
      {"js_construct", fromClean<&js_construct>(), kValTy, 5, {IT_W, kValTy, IT_W, IT_W, IT_W}},
      {"js_call_super", (void*)&js_call_super, kValTy, 6, {IT_W, IT_W, kValTy, IT_W, IT_W, kValTy}},
      {"js_call_super_spread", (void*)&js_call_super_spread, kValTy, 5, {IT_W, IT_W, kValTy, kValTy, kValTy}},
      {"js_spread", (void*)&js_spread, kValTy, 4, {IT_W, kValTy, kValTy, kValTy}},
      {"js_call_spread", (void*)&js_call_spread, kValTy, 6, {IT_W, IT_W, kValTy, kValTy, kValTy, IT_W}},
      {"js_call_spread_scope", (void*)&js_call_spread_scope, kValTy, 6, {IT_W, IT_W, kValTy, kValTy, kValTy, IT_W}},
      {"js_collect_rest", fromClean<&js_collect_rest>(), kValTy, 4, {IT_W, IT_W, IT_W, IT_W}},
      {"js_arr_push", fromClean<&js_arr_push>(), kValTy, 3, {IT_W, kValTy, kValTy}},
      {"js_pack_i32_arr", (void*)&js_pack_i32_arr, IT_VOID, 2, {IT_W, IT_W}},
      {"js_stamp_arr_obj_mono", (void*)&js_stamp_arr_obj_mono, IT_W, 3, {IT_W, IT_W, IT_W}},
      {"js_str_slice", fromClean<&js_str_slice>(), kValTy, 5, {IT_W, kValTy, kValTy, kValTy, IT_W}},
      {"js_str_slice_ascii", (void*)&hostStrSliceAscii, kValTy, 4, {IT_W, IT_W, IT_W, kValTy}},
      {"js_str_append_owned", fromClean<&js_str_append_owned>(), kValTy, 3, {IT_W, kValTy, kValTy}},
      {"js_str_charcodeat", (void*)&js_str_charcodeat, kValTy, 3, {IT_W, kValTy, kValTy}},
      {"js_str_charat", (void*)&js_str_charat, kValTy, 3, {IT_W, kValTy, kValTy}},
      {"js_str_indexof", (void*)&js_str_indexof, kValTy, 4, {IT_W, kValTy, kValTy, kValTy}},
      {"js_re_exec", (void*)&js_re_exec, kValTy, 3, {IT_W, kValTy, kValTy}},
      {"js_re_test", (void*)&js_re_test, kValTy, 3, {IT_W, kValTy, kValTy}},
      {"js_str_replace", (void*)&js_str_replace, kValTy, 4, {IT_W, kValTy, kValTy, kValTy}},
      {"js_str_le32_slow", (void*)&js_str_le32_slow, kValTy, 4, {IT_W, kValTy, kValTy, IT_W}},
      {"js_u8_le32_slow", (void*)&js_u8_le32_slow, kValTy, 4, {IT_W, kValTy, kValTy, IT_W}},
      {"js_get_keys", fromClean<&js_get_keys>(), kValTy, 2, {IT_W, kValTy}},
      {"js_iter_start", (void*)&js_iter_start, kValTy, 3, {IT_W, kValTy, IT_W}},
      {"js_iter_len", (void*)&js_iter_len, kValTy, 2, {IT_W, kValTy}},
      {"js_get_iter", (void*)&js_get_iter, kValTy, 3, {IT_W, kValTy, IT_W}},
      {"js_direct_eval", (void*)&js_direct_eval, kValTy, 6, {IT_W, IT_W, kValTy, IT_W, IT_W, IT_W}},
      {"js_iter_track", (void*)&js_iter_track, kValTy, 3, {IT_W, kValTy, IT_W}},
      {"js_with_obj", (void*)&js_with_obj, kValTy, 2, {IT_W, kValTy}},
      {"js_with_has", (void*)&js_with_has, kValTy, 4, {IT_W, kValTy, IT_W, IT_W}},
      {"js_slice_rest", fromClean<&js_slice_rest>(), kValTy, 3, {IT_W, kValTy, IT_W}},
      {"js_obj_rest", (void*)&js_obj_rest, kValTy, 4, {IT_W, kValTy, IT_W, IT_W}},
      {"js_copy_props", (void*)&js_copy_props, kValTy, 3, {IT_W, kValTy, kValTy}},
      {"js_def_accessor", (void*)&js_def_accessor, kValTy, 5, {IT_W, kValTy, IT_W, kValTy, IT_W}},
      {"js_def_accessor_dyn", (void*)&js_def_accessor_dyn, kValTy, 5, {IT_W, kValTy, kValTy, kValTy, IT_W}},
      {"js_dyn_import", (void*)&js_dyn_import, kValTy, 3, {IT_W, kValTy, IT_W}},
      {"js_has_priv", (void*)&js_has_priv, kValTy, 3, {IT_W, kValTy, IT_W}},
      {"js_new_regex", (void*)&js_new_regex, kValTy, 3, {IT_W, IT_W, IT_W}},
      {"js_tostr", fromClean<&js_tostr>(), kValTy, 2, {IT_W, kValTy}},
      {"js_tokey", fromClean<&js_tokey>(), kValTy, 2, {IT_W, kValTy}},
      {"js_concat", fromClean<&js_concat>(), kValTy, 3, {IT_W, IT_W, IT_W}},
      {"js_throw", (void*)&js_throw, kValTy, 2, {IT_W, kValTy}},
      {"js_throw_tdz", (void*)&js_throw_tdz, kValTy, 2, {IT_W, IT_W}},
      {"js_throw_const", (void*)&js_throw_const, kValTy, 2, {IT_W, IT_W}},
      {"js_store_global_tdz", (void*)&js_store_global_tdz, kValTy, 4, {IT_W, IT_W, kValTy, IT_W}},
      {"js_coerce_sloppy_this", (void*)&js_coerce_sloppy_this, kValTy, 2, {IT_W, kValTy}},
      {"js_del_global", (void*)&js_del_global, kValTy, 2, {IT_W, IT_W}},
      {"js_call_apply_args_jit", (void*)&js_call_apply_args_jit, kValTy, 6, {IT_W, IT_W, IT_W, IT_W, IT_W, IT_W}},
      {"js_check_deadline", (void*)&js_check_deadline, kValTy, 1, {IT_W}},
      {"js_promote_tier2", (void*)&js_promote_tier2, IT_W, 2, {IT_W, IT_W}},
      {"js_promote_tier3", (void*)&js_promote_tier3, IT_W, 2, {IT_W, IT_W}},
      {"js_arr_fill_i32", (void*)&js_arr_fill_i32, IT_W, 5, {IT_W, kValTy, kValTy, IT_W, IT_W}},
      {"js_arr_copy_i32", (void*)&js_arr_copy_i32, IT_W, 5, {IT_W, kValTy, kValTy, kValTy, IT_W}},
      {"js_ta_copy_fwd", (void*)&js_ta_copy_fwd, IT_W, 5, {IT_W, kValTy, kValTy, kValTy, kValTy}},
      {"js_arr_foreach_get", (void*)&js_arr_foreach_get, kValTy, 3, {IT_W, kValTy, IT_W}},
      {"js_mark_obj_slot_poly", (void*)&js_mark_obj_slot_poly, IT_VOID, 3, {IT_W, IT_W, IT_W}},
      {"js_try_enter", (void*)&js_try_enter, kValTy, 4, {IT_W, IT_W, IT_W, IT_W}},
      {"_setjmp", (void*)&_setjmp, IT_W, 1, {IT_W}},
      {"js_try_caught", (void*)&js_try_caught, IT_W, 2, {IT_W, IT_W}},
  };
  return vmGetHost(M, syms, kDesc, h, id, id >= H_FMOD && id <= H_LOG);
}

// Delegate IR emission to shared VmIRBuilder (vm_jit.h) via packed register-only wrappers
// (avoids stack-spilled args and VmIRBuilder stack temporaries across ~2,000 IR call sites).
[[gnu::noinline]] Inst* JitLower::kW(IRFunc* f, Block* b, i64 v) { return VmIRBuilder{f}.cW(b, v); }

[[gnu::noinline]] Inst* JitLower::kVal(IRFunc* f, Block* b, i64 v) { return VmIRBuilder{f}.cVal(b, v); }

[[gnu::noinline]] Inst* JitLower::kF(IRFunc* f, Block* b, double d) { return VmIRBuilder{f}.cF(b, d); }

[[gnu::noinline]] Inst* JitLower::argW(IRFunc* f, Block* b, u32 i) { return VmIRBuilder{f}.arg(b, i, IT_W); }

[[gnu::noinline]] Inst* JitLower::argVal(IRFunc* f, Block* b, u32 i) { return VmIRBuilder{f}.arg(b, i, kValTy); }

[[gnu::noinline]] Inst* JitLower::unPacked(IRFunc* f, Block* b, Inst* a, u32 opTy) {
  return VmIRBuilder{f}.un(b, (Op)(opTy & 0xffu), (u8)(opTy >> 8), a);
}

[[gnu::noinline]] Inst* JitLower::binPacked(IRFunc* f, Block* b, Inst* a, Inst* y, u32 opTy) {
  return VmIRBuilder{f}.bin(b, (Op)(opTy & 0xffu), (u8)(opTy >> 8), a, y);
}

[[gnu::noinline]] Inst* JitLower::elemPtr(IRFunc* f, Block* b, Inst* base, Inst* idx, u32 sh) {
  return VmIRBuilder{f}.elemPtr(b, base, truncW(f, b, idx), sh);
}

[[gnu::noinline]] Inst* JitLower::ldPacked(IRFunc* f, Block* b, Inst* p, u32 meta) {
  u8 tc = (u8)(meta >> 24);
  Inst* r = VmIRBuilder{f}.ld(b, p, (u8)(meta & 0xffu), tc, (u8)((meta >> 8) & 0xffu), ((meta >> 16) & 1u) != 0);
  if (tc == TC_EPOCH || tc == TC_GLOBAL)
    r->ptr = true;
  return r;
}

[[gnu::noinline]] void JitLower::stPacked(IRFunc* f, Block* b, Inst* p, Inst* v, u32 meta) {
  VmIRBuilder{f}.st(b, p, v, (u8)(meta >> 8), (u8)(meta & 0xffu));
}

[[gnu::noinline]] Inst* JitLower::ldOffPacked(IRFunc* f, Block* b, Inst* p, i64 off, u32 meta) {
  u8 tc = (u8)(meta >> 24);
  Inst* r = VmIRBuilder{f}.ldOff(b, p, off, (u8)(meta & 0xffu), tc, (u8)((meta >> 8) & 0xffu), ((meta >> 16) & 1u) != 0);
  if (tc == TC_EPOCH || tc == TC_GLOBAL)
    r->ptr = true;
  return r;
}

[[gnu::noinline]] void JitLower::stOffPacked(IRFunc* f, Block* b, Inst* p, i64 off, Inst* v, u32 meta) {
  VmIRBuilder{f}.stOff(b, p, off, v, (u8)(meta >> 8), (u8)(meta & 0xffu));
}

[[gnu::noinline]] Inst* JitLower::binC(IRFunc* f, Block* b, Op op, Inst* a, i64 imm) {
  bool isCmp = (op == Op::Eq || op == Op::Ne || op == Op::LtS || op == Op::LeS || op == Op::LtU || op == Op::LeU);
  bool isShift = (op == Op::Shl || op == Op::ShrL || op == Op::ShrA);
  u8 kTy = isShift ? (u8)IT_W : a->ty;
  u8 rTy = isCmp ? (u8)IT_W : a->ty;
  return bin(f, b, op, rTy, a, f->emitConstEnd(b, imm, kTy));
}

// JSRuntime::dictHit(): the entry of `pid` in the table of an object; `b` goes on where it is
Inst* JitLower::dictEntry(IRFunc* f, Block*& b, Inst* obj, const PropIC* ic, u32 pid, Block* bMiss) {
  Block *bObj = f->newBlock(nullptr), *bDict = f->newBlock(nullptr), *bIn = f->newBlock(nullptr), *bHit = f->newBlock(nullptr);
  condBr(f, b, tagEq(f, b, obj, TAG_OBJ), bObj, bMiss, 999);
  Inst* p = ptrOf(f, bObj, obj);
  Inst* fl = ldOff(f, bObj, p, (i64)offsetof(JSObject, flags), IT_W, 4, false, TC_OBJ_FLAGS);
  condBr(f, bObj, binC(f, bObj, Op::Eq, binC(f, bObj, Op::And, fl, OBJ_DICT | OBJ_PROXY | OBJ_ODD), OBJ_DICT), bDict, bMiss, 999);
  Inst* d = ldOffPtr(f, bDict, p, (i64)offsetof(JSObject, slots), TC_OBJ_SLOTS_PTR);
  Inst* idx = ld(f, bDict, kW(f, bDict, (i64)(uintptr_t)&ic->dictIdx), IT_W, 4, false, TC_DICT_META);
  condBr(f, bDict, binW(f, bDict, Op::LtU, idx, ldOff(f, bDict, d, (i64)offsetof(JSDict, cap), IT_W, 4, false, TC_DICT_META)), bIn, bMiss, 999);
  static_assert(sizeof(JSDict::Entry) == 16);
  Inst* e = elemPtr(f, bIn, ldOffPtr(f, bIn, d, (i64)offsetof(JSDict, tbl), TC_DICT_META), idx, 4);
  condBr(f, bIn, binC(f, bIn, Op::Eq, ldOff(f, bIn, e, (i64)offsetof(JSDict::Entry, pid), IT_W, 4, false, TC_DICT_ENT), (i64)pid), bHit, bMiss, 999);
  b = bHit;
  return e;
}

[[gnu::noinline]] Inst* JitLower::emitTaAddr(IRFunc* f, Block* b, Inst* dp, Inst* idx, u32 k) {
  Inst* iw = truncW(f, b, idx);
  if (k == TA_U8 || k == TA_I8)
    return binW(f, b, Op::Add, dp, iw);
  u32 sh = (k == TA_F64) ? 3u : (k == TA_I16 || k == TA_U16) ? 1u
                                                             : 2u;
  return elemPtr(f, b, dp, iw, sh);
}

[[gnu::noinline]] Inst* JitLower::emitTaLoad(IRFunc* f, Block* b, u32 k, Inst* addr, bool rawInt) {
  if (k == TA_F64)
    return ld(f, b, addr, IT_F64, 8, false, TC_TA_DATA);
  if (k == TA_F32)
    return un(f, b, Op::FConv, IT_F64, ld(f, b, addr, IT_F32, 4, false, TC_TA_DATA));
  bool isUnsigned = (k == TA_U32 || k == TA_U16 || k == TA_U8);
  Inst* iv = k == TA_I32   ? ld(f, b, addr, IT_W, 4, true, TC_TA_DATA)
             : k == TA_U32 ? ld(f, b, addr, IT_W, 4, false, TC_TA_DATA)
             : k == TA_I16 ? ld(f, b, addr, IT_W, 2, true, TC_TA_DATA)
             : k == TA_U16 ? ld(f, b, addr, IT_W, 2, false, TC_TA_DATA)
             : k == TA_I8  ? ld(f, b, addr, IT_W, 1, true, TC_TA_DATA)
                           : ld(f, b, addr, IT_W, 1, false, TC_TA_DATA);
  if (rawInt)
    return isUnsigned ? zext64(f, b, iv) : sext64(f, b, iv);
  return isUnsigned ? uToF(f, b, iv) : iToF(f, b, iv);
}

[[gnu::noinline]] void JitLower::emitTaStore(IRFunc* f, Block* b, u32 k, Inst* addr, Inst* val) {
  if (k == TA_F64)
    st(f, b, addr, val, 8, TC_TA_DATA);
  else if (k == TA_F32)
    st(f, b, addr, un(f, b, Op::FConv, IT_F32, val), 4, TC_TA_DATA);
  else
    st(f, b, addr, truncW(f, b, val), (k == TA_U8 || k == TA_I8) ? 1 : (k == TA_I16 || k == TA_U16) ? 2
                                                                                                    : 4,
       TC_TA_DATA);
}

[[gnu::noinline, gnu::cold]] Inst* JitLower::emitWord32Op(IRFunc* f, Block* b, Inst* addr, bool isSet, bool isSigned,
                                                       bool constLeKnown, bool constLe, Inst* leArg, Inst* valI) {
  bool hostLE = hostIsLittleEndian();
  auto maybeSwap = [&](Inst* w) -> Inst* {
    if (constLeKnown) {
      if (constLe != hostLE) {
        Inst* bs = un(f, b, Op::Bswap, IT_W, w);
        bs->imm = 32;
        return bs;
      }
      return w;
    }
    Inst* bs = un(f, b, Op::Bswap, IT_W, w);
    bs->imm = 32;
    return sel(f, b, binC(f, b, Op::Eq, leArg, (i64)JS_TRUE), hostLE ? w : bs, hostLE ? bs : w, IT_W);
  };
  if (isSet) {
    st(f, b, addr, maybeSwap(ext32(f, b, Op::ZExt, truncW(f, b, valI))), 4, TC_TA_DATA);
    return nullptr;
  }
  Inst* gv = maybeSwap(ld(f, b, addr, IT_W, 4, false, TC_TA_DATA));
  Inst* fv = isSigned ? iToF(f, b, ext32(f, b, Op::SExt, gv)) : uToF(f, b, ext32(f, b, Op::ZExt, gv));
  return bitcastW(f, b, fv);
}

[[gnu::noinline]] Inst* JitLower::emitIntCmp(IRFunc* f, Block* b, u32 sub, Inst* a, Inst* y) {
  if constexpr (!kVmIs64) {
    if (a->ty != y->ty) {
      a = sext64(f, b, a);
      y = sext64(f, b, y);
    }
  }
  return (sub == B_EQ || sub == B_SEQ)   ? binW(f, b, Op::Eq, a, y)
         : (sub == B_NE || sub == B_SNE) ? binW(f, b, Op::Ne, a, y)
         : (sub == B_LT)                 ? binW(f, b, Op::LtS, a, y)
         : (sub == B_LE)                 ? binW(f, b, Op::LeS, a, y)
         : (sub == B_GT)                 ? binW(f, b, Op::LtS, y, a)
                                         : binW(f, b, Op::LeS, y, a);
}

[[gnu::noinline]] Inst* JitLower::emitFpCmp(IRFunc* f, Block* b, u32 sub, Inst* af, Inst* bf) {
  return (sub == B_EQ || sub == B_SEQ)   ? binW(f, b, Op::FEq, af, bf)
         : (sub == B_NE || sub == B_SNE) ? binW(f, b, Op::FNe, af, bf)
         : (sub == B_LT)                 ? binW(f, b, Op::FLt, af, bf)
         : (sub == B_LE)                 ? binW(f, b, Op::FLe, af, bf)
         : (sub == B_GT)                 ? binW(f, b, Op::FLt, bf, af)
                                         : binW(f, b, Op::FLe, bf, af);
}

[[gnu::noinline, gnu::cold]] auto JitLower::foldIvBinOp(u32 sub, const IvExpr& aIv, bool aIsConst, double aVal, int aLoc, bool aCanInv,
                                                       const IvExpr& bIv, bool bIsConst, double bVal, int bLoc, bool bCanInv) -> IvExpr {
  IvExpr res{};
  if (sub == B_ADD || sub == B_SUB) {
    if (aIv.valid && aIv.rshift == 0 && bIsConst && bVal >= -1024 && bVal <= 1024 && (double)(i32)bVal == bVal) {
      res = aIv;
      res.off += (sub == B_ADD ? (i32)bVal : -(i32)bVal);
    } else if (sub == B_ADD && bIv.valid && bIv.rshift == 0 && aIsConst && aVal >= -1024 && aVal <= 1024 && (double)(i32)aVal == aVal) {
      res = bIv;
      res.off += (i32)aVal;
    } else if (sub == B_ADD && aIv.valid && aIv.rshift == 0 && aIv.invLoc < 0 && bCanInv) {
      res = aIv;
      res.invLoc = bLoc;
    } else if (sub == B_ADD && bIv.valid && bIv.rshift == 0 && bIv.invLoc < 0 && aCanInv) {
      res = bIv;
      res.invLoc = aLoc;
    }
  } else if (sub == B_MUL) {
    if (aIv.valid && aIv.scale == 1 && aIv.invLoc < 0 && aIv.off == 0 && aIv.rshift == 0 &&
        bIsConst && (bVal == 2.0 || bVal == 4.0)) {
      res = aIv;
      res.scale = (i32)bVal;
    } else if (bIv.valid && bIv.scale == 1 && bIv.invLoc < 0 && bIv.off == 0 && bIv.rshift == 0 &&
               aIsConst && (aVal == 2.0 || aVal == 4.0)) {
      res = bIv;
      res.scale = (i32)aVal;
    }
  } else if (sub == B_SHL) {
    if (aIv.valid && aIv.scale == 1 && aIv.invLoc < 0 && aIv.off == 0 && aIv.rshift == 0 &&
        bIsConst && (bVal == 1.0 || bVal == 2.0)) {
      res = aIv;
      res.scale = 1 << (i32)bVal;
    }
  } else if (sub == B_SHR || sub == B_USHR) {
    if (aIv.valid && aIv.scale == 1 && aIv.invLoc < 0 && aIv.rshift == 0 &&
        bIsConst && bVal >= 0.0 && bVal <= 30.0 && (double)(i32)bVal == bVal) {
      res = aIv;
      res.rshift = (u8)bVal;
    }
  }
  return res;
}

[[gnu::noinline]] Inst* JitLower::br(IRFunc* f, Block* from, Block* to) { return VmIRBuilder{f}.br(from, to); }

[[gnu::noinline]] Inst* JitLower::condBr(IRFunc* f, Block* from, Inst* c, Block* t, Block* e, u32 prob) {
  return VmIRBuilder{f}.condBr(from, c, t, e, prob);
}

[[gnu::noinline]] Inst* JitLower::sel(IRFunc* f, Block* b, Inst* c, Inst* t, Inst* e, u8 ty) {
  return VmIRBuilder{f}.sel(b, c, t, e, ty == 0xff ? t->ty : ty);
}

[[gnu::noinline]] Inst* JitLower::boxBool(IRFunc* f, Block* b, Inst* c) {
  return sel(f, b, c, kVal(f, b, (i64)JS_TRUE), kVal(f, b, (i64)JS_FALSE), kValTy);
}

[[gnu::noinline]] Inst* JitLower::phi2(IRFunc* f, Block* b, u8 ty, Inst* a, Inst* y) { return VmIRBuilder{f}.phi2(b, ty, a, y); }

[[gnu::noinline]] Inst* JitLower::callV(IRFunc* f, Block* b, u32 idx, const std::vector<Inst*>& args, u8 retTy, u32 aux) {
  Inst* c = f->emitEnd(b, Op::Call, retTy);
  c->imm = idx;
  c->aux |= aux;
  for (Inst* a : args)
    addArg(c, a);
  return c;
}

[[gnu::noinline]] Inst* JitLower::callH(IRFunc* f, Block* b, u32 idx, std::initializer_list<Inst*> args, u8 retTy) {
  return VmIRBuilder{f}.call(b, idx, retTy, args);
}

[[gnu::noinline]] void JitLower::splitFastSlow(IRFunc* f, Block* cur, Inst* cond, u32 prob, Block*& bF, Block*& bS, Block*& bM) {
  bF = f->newBlock(nullptr);
  bS = f->newBlock(nullptr);
  bM = f->newBlock(nullptr);
  condBr(f, cur, cond, bF, bS, prob);
}

[[gnu::noinline]] Inst* JitLower::joinFastSlow(IRFunc* f, Block*& cur, Block* eF, Inst* rF, Block* eS, Inst* rS, Block* bM, u8 resTy) {
  br(f, eF, bM);
  br(f, eS, bM);
  cur = bM;
  return phi2(f, bM, resTy, rF, rS);
}

u8 JitLower::classifyMathNat(JSNativeFn fn, u32 ac) {
  if (!fn)
    return MN_NONE;
  if (ac == 1) {
    if (fn == natMathSqrt)
      return MN_SQRT;
    if (fn == natMathAbs)
      return MN_ABS;
    if (fn == natMathFloor)
      return MN_FLOOR;
    if (fn == natMathCeil)
      return MN_CEIL;
    if (fn == natMathSin)
      return MN_SIN;
    if (fn == natMathCos)
      return MN_COS;
    if (fn == natMathTan)
      return MN_TAN;
    if (fn == natMathExp)
      return MN_EXP;
    if (fn == natMathLog)
      return MN_LOG;
  } else if (ac == 2 && fn == natMathPow) {
    return MN_POW;
  }
  return MN_NONE;
}

Inst* JitLower::emitFastPowF64(IRFunc* f, Block*& b, Inst* a0, Inst* a1) {
  if (a1 && a1->op == Op::Const) {
    double ev = 0.0;
    std::memcpy(&ev, &a1->imm, 8);
    if (ev == 2.0)
      return bin(f, b, Op::FMul, IT_F64, a0, a0);
    if (ev == 0.5)
      return fastSlow(
          f, b, bin(f, b, Op::FLt, IT_W, kF(f, b, 0.0), a0),
          [&](Block*& bf) { return un(f, bf, Op::FSqrt, IT_F64, a0); },
          [&](Block*& bs) { return callH(f, bs, getH(H_POW), {a0, a1}, IT_F64); },
          950, IT_F64);
  }
  if (a0 && a0->op == Op::Const)
    return callH(f, b, getH(H_POW), {a0, a1}, IT_F64);
  Inst* isPosZero = binC(f, b, Op::Eq, bitcastW(f, b, a0), 0);
  Inst* expPos = bin(f, b, Op::FLt, IT_W, kF(f, b, 0.0), a1);
  return fastSlow(
      f, b, binW(f, b, Op::And, isPosZero, expPos),
      [&](Block*& bf) { return kF(f, bf, 0.0); },
      [&](Block*& bs) { return callH(f, bs, getH(H_POW), {a0, a1}, IT_F64); },
      500, IT_F64);
}

Inst* JitLower::emitMathNatCall(IRFunc* f, Block*& b, u8 mn, Inst* a0, Inst* a1) {
  if (mn <= MN_CEIL) {
    u32 msub = mn == MN_SQRT ? M_SQRT : mn == MN_ABS ? M_ABS
                                    : mn == MN_FLOOR ? M_FLOOR
                                                     : M_CEIL;
    return emitMathOp(f, b, msub, IT_F64, a0);
  }
  if (mn == MN_POW)
    return emitFastPowF64(f, b, a0, a1);
  u32 hid = mn == MN_SIN ? H_SIN : mn == MN_COS ? H_COS
                               : mn == MN_TAN   ? H_TAN
                               : mn == MN_EXP   ? H_EXP
                                                : H_LOG;
  return callH(f, b, getH(hid), {a0}, IT_F64);
}

[[gnu::noinline, gnu::cold]] auto JitLower::emitHashProbe0(IRFunc* f, Block* bHash, Inst* mp, Inst* key, bool isSet, bool sepStrOk,
                                                         Block* bFallback, u32 nonEmpProb) -> HashProbeRes {
  HashProbeRes res;
  Block *bStrH = f->newBlock(nullptr), *bOthH = f->newBlock(nullptr), *bOthH2 = f->newBlock(nullptr),
        *bProbe = f->newBlock(nullptr), *bNonEmp = f->newBlock(nullptr), *bProbe2 = f->newBlock(nullptr),
        *bStrCmp = f->newBlock(nullptr), *bStrCmp2 = f->newBlock(nullptr), *bStrCmp3 = f->newBlock(nullptr);
  res.bHit = f->newBlock(nullptr);
  res.bEmpty = f->newBlock(nullptr);
  res.bStrOk = sepStrOk ? f->newBlock(nullptr) : res.bHit;
  condBr(f, bHash, tagEq(f, bHash, key, TAG_STR), bStrH, bOthH, 500);
  Inst* spH = ptrOf(f, bStrH, key);
  Block* bStrH2 = f->newBlock(nullptr);
  Inst* sflH = ldOff(f, bStrH, spH, (i64)offsetof(JSString, flags), IT_W, 4, false, TC_ANY);
  condBr(f, bStrH, bin(f, bStrH, Op::Ne, IT_W, bin(f, bStrH, Op::And, IT_W, sflH, kW(f, bStrH, STR_HAS_HASH)), kW(f, bStrH, 0)), bStrH2, bFallback, 999);
  Inst* hStr = bin(f, bStrH2, Op::Xor, IT_W,
                   ldOff(f, bStrH2, spH, (i64)offsetof(JSString, hash), IT_W, 4, false, TC_ANY),
                   kW(f, bStrH2, (i64)0x9e3779b9u));
  br(f, bStrH2, bProbe);
  Inst* isN = isNumIR(f, bOthH, key);
  Inst* df = un(f, bOthH, Op::Bitcast, IT_F64, key);
  Inst* othOk = bin(f, bOthH, Op::Or, IT_W, bin(f, bOthH, Op::Eq, IT_W, isN, kW(f, bOthH, 0)), bin(f, bOthH, Op::FEq, IT_W, df, df));
  if (rt.hasAnyBigInt)
    othOk = bin(f, bOthH, Op::And, IT_W, othOk, bin(f, bOthH, Op::Eq, IT_W, isBigIntPtrIR(f, bOthH, key), kW(f, bOthH, 0)));
  condBr(f, bOthH, othOk, bOthH2, bFallback, 999);
  Inst* kNorm = sel(f, bOthH2, bin(f, bOthH2, Op::Eq, IT_W, key, kVal(f, bOthH2, (i64)0x8000000000000000ULL)),
                    kVal(f, bOthH2, 0), key, kValTy);
  Inst* kFold = bin(f, bOthH2, Op::Xor, kValTy, kNorm, bin(f, bOthH2, Op::ShrL, kValTy, kNorm, kW(f, bOthH2, 32)));
  Inst* hx = bin(f, bOthH2, Op::Mul, kValTy, kFold, kVal(f, bOthH2, (i64)0x9e3779b97f4a7c15ULL));
  Inst* hOth = ext32(f, bOthH2, Op::ZExt, truncW(f, bOthH2, bin(f, bOthH2, Op::Xor, kValTy, hx, bin(f, bOthH2, Op::ShrL, kValTy, hx, kW(f, bOthH2, 32)))));
  br(f, bOthH2, bProbe);
  Inst* hPhi = phi2(f, bProbe, IT_W, hStr, hOth);
  res.kPhi = phi2(f, bProbe, kValTy, key, kNorm);
  Inst* bktMask = ldOff(f, bProbe, mp, (i64)offsetof(JSMap, bktMask), IT_W, 4, false, TC_HASH_META);
  Inst* bktPtr = ldOffPtr(f, bProbe, mp, (i64)offsetof(JSMap, buckets), TC_HASH_META);
  Inst* slot = bin(f, bProbe, Op::And, IT_W, hPhi, bktMask);
  res.bktSlotAddr = bin(f, bProbe, Op::Add, IT_W, bktPtr, bin(f, bProbe, Op::Shl, IT_W, slot, kW(f, bProbe, 2)));
  res.bVal = ld(f, bProbe, res.bktSlotAddr, IT_W, 4, false, TC_HASH_DATA);
  condBr(f, bProbe, bin(f, bProbe, Op::Ne, IT_W, res.bVal, kW(f, bProbe, 0)), bNonEmp, res.bEmpty, nonEmpProb);
  condBr(f, bNonEmp, bin(f, bNonEmp, Op::Ne, IT_W, res.bVal, kW(f, bNonEmp, (i64)0xffffffffu)), bProbe2, bFallback, 999);
  Inst* entPtr = ldOffPtr(f, bProbe2, mp, (i64)offsetof(JSMap, entries), TC_HASH_META);
  res.ep = bin(f, bProbe2, Op::Add, IT_W, entPtr,
               bin(f, bProbe2, Op::Shl, IT_W, bin(f, bProbe2, Op::Sub, IT_W, res.bVal, kW(f, bProbe2, 1)), kW(f, bProbe2, isSet ? 3 : 4)));
  Inst* ek = ldVal(f, bProbe2, res.ep, TC_HASH_DATA);
  condBr(f, bProbe2, bin(f, bProbe2, Op::Eq, IT_W, ek, res.kPhi), res.bHit, bStrCmp, 700);
  condBr(f, bStrCmp, bin(f, bStrCmp, Op::And, IT_W, tagEq(f, bStrCmp, key, TAG_STR), tagEq(f, bStrCmp, ek, TAG_STR)), bStrCmp2, bFallback, 900);
  Inst* sa = ptrOf(f, bStrCmp2, key);
  Inst* sb = ptrOf(f, bStrCmp2, ek);
  Inst* la = ldOff(f, bStrCmp2, sa, (i64)offsetof(JSString, len), IT_W, 4, false, TC_RO);
  Inst* lb = ldOff(f, bStrCmp2, sb, (i64)offsetof(JSString, len), IT_W, 4, false, TC_RO);
  Inst* ha = ldOff(f, bStrCmp2, sa, (i64)offsetof(JSString, hash), IT_W, 4, false, TC_RO);
  Inst* hb = ldOff(f, bStrCmp2, sb, (i64)offsetof(JSString, hash), IT_W, 4, false, TC_RO);
  Inst* metaOk = bin(f, bStrCmp2, Op::And, IT_W,
                     bin(f, bStrCmp2, Op::And, IT_W, bin(f, bStrCmp2, Op::Eq, IT_W, ha, hb), bin(f, bStrCmp2, Op::Eq, IT_W, la, lb)),
                     bin(f, bStrCmp2, Op::LeU, IT_W, la, kW(f, bStrCmp2, STR_INLINE_MAX)));
  condBr(f, bStrCmp2, metaOk, bStrCmp3, bFallback, 950);
  Inst* d0 = bin(f, bStrCmp3, Op::Xor, kValTy,
                 ldOffVal(f, bStrCmp3, sa, (i64)offsetof(JSString, inlineBuf), TC_RO),
                 ldOffVal(f, bStrCmp3, sb, (i64)offsetof(JSString, inlineBuf), TC_RO));
  Inst* d1 = bin(f, bStrCmp3, Op::Xor, kValTy,
                 ldOffVal(f, bStrCmp3, sa, (i64)offsetof(JSString, inlineBuf) + 8, TC_RO),
                 ldOffVal(f, bStrCmp3, sb, (i64)offsetof(JSString, inlineBuf) + 8, TC_RO));
  Inst* d2 = bin(f, bStrCmp3, Op::Xor, kValTy,
                 ldOffVal(f, bStrCmp3, sa, (i64)offsetof(JSString, inlineBuf) + 16, TC_RO),
                 ldOffVal(f, bStrCmp3, sb, (i64)offsetof(JSString, inlineBuf) + 16, TC_RO));
  condBr(f, bStrCmp3, bin(f, bStrCmp3, Op::Eq, IT_W, bin(f, bStrCmp3, Op::Or, kValTy, bin(f, bStrCmp3, Op::Or, kValTy, d0, d1), d2), kVal(f, bStrCmp3, 0)),
         res.bStrOk, bFallback, 950);
  return res;
}

[[gnu::noinline]] Inst* JitLower::isNumIR(IRFunc* f, Block* b, Inst* v) { return bin(f, b, Op::LtU, IT_W, v, kVal(f, b, (i64)TAG_PRIM)); }

[[gnu::noinline]] Inst* JitLower::isBoolIR(IRFunc* f, Block* b, Inst* v) {
  return bin(f, b, Op::Eq, IT_W, bin(f, b, Op::And, kValTy, bin(f, b, Op::Sub, kValTy, v, kVal(f, b, (i64)JS_FALSE)), kVal(f, b, (i64)~2ULL)), kVal(f, b, 0));
}

[[gnu::noinline]] Inst* JitLower::tagEq(IRFunc* f, Block* b, Inst* v, JSVal t) {
  return bin(f, b, Op::Eq, IT_W, bin(f, b, Op::And, kValTy, v, kVal(f, b, (i64)TAG_MASK)), kVal(f, b, (i64)t));
}

[[gnu::noinline]] Inst* JitLower::isObjectLikeIR(IRFunc* f, Block* b, Inst* v) {
  Inst* tag = bin(f, b, Op::And, kValTy, v, kVal(f, b, (i64)TAG_MASK));
  Inst* isObj = bin(f, b, Op::Eq, IT_W, tag, kVal(f, b, (i64)TAG_OBJ));
  Inst* isFn = bin(f, b, Op::Eq, IT_W, tag, kVal(f, b, (i64)TAG_FUNC));
  Inst* isArr = bin(f, b, Op::Eq, IT_W, tag, kVal(f, b, (i64)TAG_ARR));
  Inst* isTa = bin(f, b, Op::Eq, IT_W, tag, kVal(f, b, (i64)TAG_TYPED));
  return binW(f, b, Op::Or, binW(f, b, Op::Or, isObj, isFn), binW(f, b, Op::Or, isArr, isTa));
}

[[gnu::noinline]] Inst* JitLower::isBigIntPtrIR(IRFunc* f, Block* b, Inst* v) {
  return bin(f, b, Op::Eq, IT_W, bin(f, b, Op::And, kValTy, v, kVal(f, b, (i64)BIGINT_MASK)), kVal(f, b, (i64)TAG_BIGINT_PREFIX));
}

[[gnu::noinline]] Inst* JitLower::ptrOf(IRFunc* f, Block* b, Inst* v) {
  if constexpr (kVmIs64)
    return bin(f, b, Op::And, IT_W, v, kW(f, b, (i64)PTR_MASK));
  else
    return truncW(f, b, v);
}

[[gnu::noinline]] Inst* JitLower::boxPtr(IRFunc* f, Block* b, Inst* p, JSVal tag) {
  if constexpr (kVmIs64)
    return bin(f, b, Op::Or, IT_W, p, kW(f, b, (i64)tag));
  else
    return bin(f, b, Op::Or, kValTy, zext64(f, b, p), kVal(f, b, (i64)tag));
}

[[gnu::noinline]] Inst* JitLower::fToI(IRFunc* f, Block* b, Inst* x) { return VmIRBuilder{f}.fToI(b, x, true, kValTy); }

[[gnu::noinline]] Inst* JitLower::fToW(IRFunc* f, Block* b, Inst* x) { return VmIRBuilder{f}.fToI(b, x, true, IT_W); }

// n with |x| < 2^n, as far as the instructions show it
u32 JitLower::magBits(const Inst* x, u32 depth) {
  constexpr u32 kAny = 4096;
  if (depth > 8)
    return kAny;
  auto arg = [&](u32 k) { return magBits(x->args[k], depth + 1); };
  switch (x->op) {
  case Op::Const:
    if (isFloatTy(x->ty)) {
      double d;
      memcpy(&d, &x->imm, 8);
      return x->ty != IT_F64 || !std::isfinite(d) ? kAny : (u32)std::max(0, std::ilogb(d) + 1);
    }
    return x->imm == INT64_MIN ? 64 : 64 - (u32)__builtin_clzll((u64)std::abs(x->imm) | 1);
  case Op::IToF: return x->args.n == 1 && x->sign ? arg(0) : kAny;
  case Op::FNeg:
  case Op::FAbs: return arg(0);
  case Op::FAdd:
  case Op::FSub: return std::max(arg(0), arg(1)) + 1;
  case Op::FMul: return arg(0) + arg(1);
  case Op::Select: return std::max(arg(1), arg(2));
  case Op::ShrL: return x->args[0]->op == Op::ZExt ? arg(0) : 64;
  case Op::SExt:
  case Op::ZExt: return x->imm && x->imm < 64 ? (u32)x->imm : 64;
  case Op::Load:
    // A local that is kept as an integer is exact, and so below 2^53
    return isFloatTy(x->ty) ? kAny : x->tc == TC_LOCAL_W  ? 53
                                 : x->size && x->size < 8 ? 8u * x->size
                                                          : 64;
  default: return isFloatTy(x->ty) ? kAny : 64;
  }
}

// x has no fraction, as far as the instructions show it; nanOk: or is NaN or infinite
bool JitLower::isWhole(const Inst* x, bool nanOk, u32 depth) {
  if (depth > 8 || x->ty != IT_F64)
    return false;
  auto arg = [&](u32 k) { return isWhole(x->args[k], nanOk, depth + 1); };
  switch (x->op) {
  case Op::Const: {
    double d;
    memcpy(&d, &x->imm, 8);
    return std::isfinite(d) && d == std::trunc(d);
  }
  case Op::IToF: return true;
  case Op::FRound: return nanOk || arg(0);
  case Op::FNeg:
  case Op::FAbs: return arg(0);
  case Op::FAdd:
  case Op::FSub:
  case Op::FMul: return (nanOk || magBits(x) < 1024) && arg(0) && arg(1);
  case Op::Select: return arg(1) && arg(2);
  case Op::Phi:
    if (x->args.n < 2 || x->args.n != x->bb->preds.n)
      return false;
    for (u32 k = 0; k < x->args.n; k++)
      if (!arg(k))
        return false;
    return true;
  case Op::Call: {
    double d = 0;
    if (x->imm != (i64)h[H_FMOD] || !arg(0) || !arg(1))
      return false;
    if (x->args[1]->op == Op::Const)
      memcpy(&d, &x->args[1]->imm, 8);
    return nanOk || d != 0;
  }
  case Op::Bitcast: {
    // The remainder with the sign of the dividend, of emitFmodF64()
    const Inst* o = x->args[0];
    return o->op == Op::Or && o->args[1]->op == Op::And && o->args[1]->args[1]->op == Op::Const && o->args[1]->args[1]->imm == INT64_MIN &&
           o->args[0]->op == Op::Bitcast && isWhole(o->args[0]->args[0], nanOk, depth + 1);
  }
  default: return false;
  }
}

// An integer with the low 32 bits of ToInt32(x). expandToInt32() adds the numbers from 2^63 on
[[gnu::noinline]] Inst* JitLower::fToI32(IRFunc* f, Block* b, Inst* x) {
  if (x->op == Op::Const && x->ty == IT_F64) {
    double d;
    memcpy(&d, &x->imm, 8);
    return kVal(f, b, vmToInt32(d));
  }
  if (x->op == Op::IToF && x->args.n == 1 && x->sign && magBits(x->args[0]) <= 63)
    return x->args[0];
  Inst* r = fToI(f, b, x);
  r->aux = magBits(x) > 63;
  return r;
}

void JitLower::expandToInt32(IRFunc* f) {
  for (u32 bi = 0; bi < f->blocks.n; bi++) {
    Block* b = f->blocks[bi];
    for (u32 k = 0; k < b->insts.n; k++) {
      Inst* iv = b->insts[k];
      if (iv->op != Op::FToI || !iv->aux)
        continue;
      iv->aux = 0;
      Block *rest = f->newBlock(b), *big = f->newBlock(b);
      rest->isDeopt = big->isDeopt = b->isDeopt;
      for (u32 j = k + 1; j < b->insts.n; j++) {
        b->insts[j]->bb = rest;
        rest->insts.push(b->insts[j]);
      }
      b->insts.n = k + 1;
      for (Block* s : b->succs) {
        rest->succs.push(s);
        for (Block*& p : s->preds)
          if (p == b)
            p = rest;
      }
      b->succs.clear();
      Inst *x = iv->args[0], *r = f->emitAt(rest, 0, Op::Phi, kValTy);
      replaceAllUses(iv, r);
      // A 64-bit processor gives the least or the greatest integer for what does not fit
      Inst* fits = kVmIs64 ? bin(f, b, Op::LtU, IT_W, kW(f, b, 1), binC(f, b, Op::Sub, iv, INT64_MAX))
                           : bin(f, b, Op::FLt, IT_W, un(f, b, Op::FAbs, IT_F64, x), kF(f, b, 0x1p63));
      condBr(f, b, fits, rest, big, 999);
      // The mantissa shifted by the exponent, which is 11 or more here, without what is above
      Inst* bits = bitcastW(f, big, x);
      Inst* sh = truncW(f, big, binC(f, big, Op::Sub, binC(f, big, Op::And, binC(f, big, Op::ShrL, bits, 52), 0x7ff), 1075));
      Inst* man = binC(f, big, Op::Or, binC(f, big, Op::And, bits, (1LL << 52) - 1), 1LL << 52);
      Inst* low = sel(f, big, binC(f, big, Op::LtU, sh, 32), bin(f, big, Op::Shl, kValTy, man, binC(f, big, Op::And, sh, 31)), kVal(f, big, 0));
      Inst* neg = binC(f, big, Op::ShrA, bits, 63);
      low = bin(f, big, Op::Sub, kValTy, bin(f, big, Op::Xor, kValTy, low, neg), neg);
      br(f, big, rest);
      addArg(r, iv);
      addArg(r, low);
      f->cfgEpoch++;
      break;
    }
  }
}

[[gnu::noinline]] Inst* JitLower::iToF(IRFunc* f, Block* b, Inst* x) { return VmIRBuilder{f}.iToF(b, x, true, IT_F64); }

[[gnu::noinline]] Inst* JitLower::uToF(IRFunc* f, Block* b, Inst* x) { return VmIRBuilder{f}.iToF(b, x, false, IT_F64); }

[[gnu::noinline]] Inst* JitLower::ext32(IRFunc* f, Block* b, Op op, Inst* x) {
  if constexpr (kVmIs64)
    return VmIRBuilder{f}.ext(b, op, x, 32);
  if (x->ty == IT_W)
    return x;
  return op == Op::SExt ? sext64(f, b, truncW(f, b, x)) : zext64(f, b, truncW(f, b, x));
}

[[gnu::noinline]] Inst* JitLower::emitFpBinOp(IRFunc* f, Block* b, u32 sub, u8 ty, Inst* a, Inst* y) {
  Op op = sub == B_ADD ? Op::FAdd : sub == B_SUB ? Op::FSub
                                : sub == B_MUL   ? Op::FMul
                                                 : Op::FDiv;
  return bin(f, b, op, ty, a, y);
}

[[gnu::noinline]] Inst* JitLower::emitBitwiseInt(IRFunc* f, Block* b, u32 sub, Inst* ai, Inst* bi) {
  if constexpr (kVmIs64) {
    if (sub <= B_AND)
      return ext32(f, b, Op::SExt, bin(f, b, sub == B_OR ? Op::Or : sub == B_XOR ? Op::Xor
                                                                                 : Op::And,
                                       IT_W, ai, bi));
    Inst* sh = bin(f, b, Op::And, IT_W, bi, kW(f, b, 31));
    return sub == B_USHR  ? bin(f, b, Op::ShrL, IT_W, ext32(f, b, Op::ZExt, ai), sh)
           : sub == B_SHR ? bin(f, b, Op::ShrA, IT_W, ext32(f, b, Op::SExt, ai), sh)
                          : ext32(f, b, Op::SExt, bin(f, b, Op::Shl, IT_W, ai, sh));
  } else {
    Inst* aw = truncW(f, b, ai);
    Inst* bw = truncW(f, b, bi);
    if (sub <= B_AND)
      return sext64(f, b, bin(f, b, sub == B_OR ? Op::Or : sub == B_XOR ? Op::Xor
                                                                        : Op::And,
                              IT_W, aw, bw));
    Inst* sh = bin(f, b, Op::And, IT_W, bw, kW(f, b, 31));
    if (sub == B_USHR)
      return zext64(f, b, bin(f, b, Op::ShrL, IT_W, aw, sh));
    return sext64(f, b, bin(f, b, sub == B_SHR ? Op::ShrA : Op::Shl, IT_W, aw, sh));
  }
}

[[gnu::noinline]] Inst* JitLower::emitBinF64(IRFunc* f, Block* b, u32 sub, Inst* af, Inst* bf) {
  if (sub <= B_DIV)
    return emitFpBinOp(f, b, sub, IT_F64, af, bf);
  return iToF(f, b, emitBitwiseInt(f, b, sub, fToI32(f, b, af), fToI32(f, b, bf)));
}

// Exact bit-identical inline fmod for positive integer domain (0 <= a < 2^52 on 64-bit, 0 <= a < 2^31 on 32-bit);
// uses native word Op::RemS (3-cycle magic multiply-shift for constant divisors!) and falls back
// to std::fmod (H_FMOD) on negatives (-0.0 included), non-integers, or out-of-range values.
Inst* JitLower::emitFmodF64(IRFunc* f, Block*& cur, Inst* af, Inst* bf) {
  i64 constDiv = 0;
  if (bf->op == Op::Const) {
    double bd = 0.0;
    memcpy(&bd, &bf->imm, 8);
    if (bd >= 1.0 && bd <= 2147483647.0 && bd == std::floor(bd))
      constDiv = (i64)bd;
  } else if (bf->op == Op::IToF && bf->args.n == 1 && bf->args[0]->op == Op::Const) {
    i64 bv = bf->args[0]->imm;
    if (bv >= 1 && bv <= 2147483647)
      constDiv = bv;
  }
  if (constDiv > 0 && (constDiv & (constDiv - 1)) == 0) {
    // Exact IEEE-754 fmod for any finite `af` (positive or negative) and positive power-of-2 constant divisor.
    Inst* aBits = bitcastW(f, cur, af);
    Inst* absBits = bin(f, cur, Op::And, kValTy, aBits, kVal(f, cur, (i64)0x7fffffffffffffffULL));
    Inst* isFin = bin(f, cur, Op::LtU, IT_W, absBits, kVal(f, cur, (i64)0x7ff0000000000000ULL));
    double bd = (double)constDiv;
    return fastSlow(f, cur, isFin, [&](Block*& bl) {
      Inst* q = un(f, bl, Op::FRound, IT_F64, bin(f, bl, Op::FMul, IT_F64, af, kF(f, bl, 1.0 / bd)));
      q->imm = FR_TRUNC;
      Inst* rem = bin(f, bl, Op::FSub, IT_F64, af, bin(f, bl, Op::FMul, IT_F64, q, kF(f, bl, bd)));
      Inst* sign = bin(f, bl, Op::And, kValTy, aBits, kVal(f, bl, (i64)0x8000000000000000ULL));
      return bitcastF(f, bl, bin(f, bl, Op::Or, kValTy, bitcastW(f, bl, rem), sign)); }, [&](Block*& bl) { return callH(f, bl, getH(H_FMOD), {af, bf}, IT_F64); }, 999, IT_F64);
  }
  Inst* ai = fToW(f, cur, af);
  i64 maxBits = kVmIs64 ? (i64)0x4330000000000000ULL : (i64)0x41e0000000000000ULL;
  Inst* aOk = bin(f, cur, Op::And, IT_W,
                  bin(f, cur, Op::LtU, IT_W, bitcastW(f, cur, af), kVal(f, cur, maxBits)),
                  bin(f, cur, Op::FEq, IT_W, iToF(f, cur, ai), af));
  Inst* ok = aOk;
  Inst* bi = nullptr;
  if (!constDiv) {
    bi = fToW(f, cur, bf);
    ok = bin(f, cur, Op::And, IT_W, aOk,
             bin(f, cur, Op::And, IT_W,
                 bin(f, cur, Op::And, IT_W,
                     bin(f, cur, Op::LeS, IT_W, kW(f, cur, 1), bi),
                     bin(f, cur, Op::LeS, IT_W, bi, kW(f, cur, 2147483647))),
                 bin(f, cur, Op::FEq, IT_W, iToF(f, cur, bi), bf)));
  }
  return fastSlow(f, cur, ok, [&](Block*& bl) {
    Inst* div = constDiv ? kW(f, bl, constDiv) : bi;
    Inst* r = bin(f, bl, Op::RemS, IT_W, ai, div);
    r->noOvf = true;
    return iToF(f, bl, r); }, [&](Block*& bl) { return callH(f, bl, getH(H_FMOD), {af, bf}, IT_F64); }, 999, IT_F64);
}

Inst* JitLower::emitMathOp(IRFunc* f, Block* b, u32 sub, u8 ty, Inst* a, Inst* y) {
  if (sub <= M_CEIL) {
    Inst* r = un(f, b, sub == M_SQRT ? Op::FSqrt : sub == M_ABS ? Op::FAbs
                                                                : Op::FRound,
                 ty, a);
    if (sub == M_FLOOR)
      r->imm = FR_FLOOR;
    else if (sub == M_CEIL)
      r->imm = FR_CEIL;
    return r;
  }
  if (sub == M_FROUND)
    return un(f, b, Op::FConv, IT_F64, un(f, b, Op::FConv, IT_F32, a));
  if (sub == M_CLZ32) {
    Inst* c = un(f, b, Op::Clz, IT_W, ext32(f, b, Op::ZExt, truncW(f, b, fToI32(f, b, a))));
    c->imm = 32;
    return iToF(f, b, c);
  }
  if (sub == M_IMUL)
    return iToF(f, b, ext32(f, b, Op::SExt, bin(f, b, Op::Mul, IT_W, truncW(f, b, fToI32(f, b, a)), truncW(f, b, fToI32(f, b, y)))));
  Inst* r = bin(f, b, sub == M_MIN ? Op::FMin : Op::FMax, ty, a, y);
  r->imm = FMM_IEEE;
  return r;
}

Inst* JitLower::loadLocalF64Guarded(IRFunc* f, Block*& cur, Block* failB, u32 loc,
                                 const std::vector<Inst*>& localPtrs, const std::vector<bool>& numLoc,
                                 const std::vector<u8>& intLoc) {
  if (intLoc[loc] == 1)
    return iToF(f, cur, ldVal(f, cur, localPtrs[loc], TC_LOCAL_W));
  if (intLoc[loc] == 2) {
    Inst* iv0 = ldVal(f, cur, localPtrs[loc], TC_LOCAL_W);
    emitGuard(f, cur, failB, bin(f, cur, Op::Ne, IT_W, iv0, kVal(f, cur, (i64)JS_UNDEF)));
    return iToF(f, cur, iv0);
  }
  if (numLoc[loc])
    return ld(f, cur, localPtrs[loc], IT_F64, 8, false, TC_LOCAL_F);
  Inst* v = ldVal(f, cur, localPtrs[loc], TC_LOCAL_W);
  emitGuard(f, cur, failB, isNumIR(f, cur, v));
  return un(f, cur, Op::Bitcast, IT_F64, v);
}

bool JitLower::guardCountedIvBound(IRFunc* f, Block*& cur, Block* failB, const ForLoopHint& lp,
                                const std::vector<Inst*>& localPtrs, const std::vector<bool>& numLoc,
                                const std::vector<u8>& intLoc, bool checkNonNegIv,
                                Inst*& ivI, Inst*& bnI, Inst** outIvF) {
  if (lp.boundUpval != UINT32_MAX)
    return false;
  if (lp.boundLocal == UINT32_MAX && (double)(i64)lp.boundConst != lp.boundConst)
    return false;
  Inst* ivF = nullptr;
  if (intLoc[lp.ivLocal] == 1) {
    ivI = ldVal(f, cur, localPtrs[lp.ivLocal], TC_LOCAL_W);
    if (checkNonNegIv)
      emitGuard(f, cur, failB, bin(f, cur, Op::LeS, IT_W, kVal(f, cur, 0), ivI));
    if (outIvF)
      ivF = iToF(f, cur, ivI);
  } else if (intLoc[lp.ivLocal] == 2) {
    ivI = ldVal(f, cur, localPtrs[lp.ivLocal], TC_LOCAL_W);
    Inst* cond = bin(f, cur, Op::Ne, IT_W, ivI, kVal(f, cur, (i64)JS_UNDEF));
    if (checkNonNegIv)
      cond = bin(f, cur, Op::And, IT_W, cond, bin(f, cur, Op::LeS, IT_W, kVal(f, cur, 0), ivI));
    emitGuard(f, cur, failB, cond);
    if (outIvF)
      ivF = iToF(f, cur, ivI);
  } else {
    ivF = loadLocalF64Guarded(f, cur, failB, lp.ivLocal, localPtrs, numLoc, intLoc);
    ivI = fToI(f, cur, ivF);
    Inst* cond = bin(f, cur, Op::FEq, IT_W, iToF(f, cur, ivI), ivF);
    if (checkNonNegIv)
      cond = bin(f, cur, Op::And, IT_W, cond, bin(f, cur, Op::LeS, IT_W, kVal(f, cur, 0), ivI));
    emitGuard(f, cur, failB, cond);
  }
  if (outIvF)
    *outIvF = ivF;
  if (lp.boundLocal != UINT32_MAX) {
    if (intLoc[lp.boundLocal] == 1) {
      bnI = ldVal(f, cur, localPtrs[lp.boundLocal], TC_LOCAL_W);
    } else if (intLoc[lp.boundLocal] == 2) {
      bnI = ldVal(f, cur, localPtrs[lp.boundLocal], TC_LOCAL_W);
      emitGuard(f, cur, failB, bin(f, cur, Op::Ne, IT_W, bnI, kVal(f, cur, (i64)JS_UNDEF)));
    } else {
      Inst* bnF = loadLocalF64Guarded(f, cur, failB, lp.boundLocal, localPtrs, numLoc, intLoc);
      bnI = fToI(f, cur, bnF);
      emitGuard(f, cur, failB, bin(f, cur, Op::FEq, IT_W, iToF(f, cur, bnI), bnF));
    }
  } else {
    bnI = kVal(f, cur, (i64)lp.boundConst);
  }
  return true;
}

// Check if a small function is pure numeric (straight-line f64 -> f64, e.g. spectralnorm A(i, j))
bool JitLower::isPureNumeric(const JSProto* p) {
  if (p->hasTry || p->hasRest || !p->upvalDescs.empty() || !p->evalSites.empty() || p->nparams > 4 || p->code.size() > 64 || p->code.empty() || p->nlocals > 64)
    return false;
  u32 n = (u32)p->code.size();
  // Locals with a value on all paths, any other one is undefined and not a number
  std::vector<u64> isSet(n, ~0ull);
  isSet[0] = (1ull << p->nparams) - 1;
  std::vector<int> depth(n, -1);
  std::vector<u32> mask(n, 0);  // bit i = 1 if stack slot i is IT_W bool, 0 if IT_F64
  u64 sets = 0;
  auto join = [&](u32 tgt, int d, u32 m) -> bool {
    if (tgt >= n || d < 0 || d > 24)
      return false;
    isSet[tgt] &= sets;
    if (depth[tgt] < 0) {
      depth[tgt] = d;
      mask[tgt] = m;
      return true;
    }
    return depth[tgt] == d && mask[tgt] == m;
  };
  depth[0] = 0;
  bool hasRet = false;
  for (u32 pc = 0; pc < n; pc++) {
    if (depth[pc] < 0)
      continue;
    int d = depth[pc];
    u32 m = mask[pc];
    const BcInst& in = p->code[pc];
    sets = isSet[pc];
    if (in.op == BcOp::LoadLocal && !((sets >> in.imm) & 1u))
      return false;
    if (in.op == BcOp::StoreLocal)
      sets |= 1ull << in.imm;
    auto topIsBool = [&]() { return d > 0 && ((m >> (d - 1)) & 1u) != 0; };
    auto pushT = [&](bool isB) -> bool {
      if (d >= 24)
        return false;
      if (isB)
        m |= (1u << d);
      else
        m &= ~(1u << d);
      d++;
      return true;
    };
    if (in.op == BcOp::PushNum || in.op == BcOp::LoadLocal) {
      if (!pushT(false) || !join(pc + 1, d, m))
        return false;
    } else if (in.op == BcOp::StoreLocal) {
      if (d < 1 || topIsBool() || !join(pc + 1, d, m))
        return false;
    } else if (in.op == BcOp::Pop) {
      if (d < 1)
        return false;
      d--;
      if (!join(pc + 1, d, m))
        return false;
    } else if (in.op == BcOp::Dup) {
      if (d < 1)
        return false;
      bool b = topIsBool();
      if (!pushT(b) || !join(pc + 1, d, m))
        return false;
    } else if (in.op == BcOp::BinOp) {
      if (d < 2 || topIsBool() || ((m >> (d - 2)) & 1u) != 0)
        return false;
      if (in.imm <= B_USHR && in.imm != B_MOD && in.imm != B_POW) {
        d--;
        m &= ~(1u << (d - 1));
        if (!join(pc + 1, d, m))
          return false;
      } else if ((in.imm >= B_LT && in.imm <= B_GE) || in.imm == B_EQ || in.imm == B_SEQ || in.imm == B_NE || in.imm == B_SNE) {
        d--;
        m |= (1u << (d - 1));
        if (!join(pc + 1, d, m))
          return false;
      } else {
        return false;
      }
    } else if (in.op == BcOp::UnOp) {
      if (d < 1)
        return false;
      if (in.imm == U_NEG || isUnPos(in.imm) || in.imm == U_BNOT) {
        if (topIsBool() || !join(pc + 1, d, m))
          return false;
      } else if (in.imm == U_NOT) {
        m |= (1u << (d - 1));
        if (!join(pc + 1, d, m))
          return false;
      } else {
        return false;
      }
    } else if (in.op == BcOp::Math) {
      int pops = in.imm > M_CLZ32 ? 2 : 1;
      if (d < pops || topIsBool() || (pops == 2 && ((m >> (d - 2)) & 1u) != 0))
        return false;
      if (pops == 2)
        d--;
      m &= ~(1u << (d - 1));
      if (!join(pc + 1, d, m))
        return false;
    } else if (in.op == BcOp::Jmp) {
      if (in.imm <= pc || !join(in.imm, d, m))
        return false;
    } else if (in.op == BcOp::JmpFalse || in.op == BcOp::JmpTrue) {
      if (d < 1 || in.imm <= pc)
        return false;
      d--;
      if (!join(in.imm, d, m) || !join(pc + 1, d, m))
        return false;
    } else if (in.op == BcOp::Ret) {
      if (d < 1 || topIsBool())
        return false;
      hasRet = true;
    } else {
      return false;
    }
  }
  return hasRet;
}

void JitLower::emitPureNumeric(const JSProto* jf, IRFunc* f) {
  u32 n = (u32)jf->code.size();
  std::vector<u8> leader(n, 0);
  leader[0] = 1;
  bool hasBranch = false;
  for (u32 pc = 0; pc < n; pc++) {
    const BcInst& in = jf->code[pc];
    if (in.op == BcOp::Jmp || in.op == BcOp::JmpFalse || in.op == BcOp::JmpTrue) {
      hasBranch = true;
      if (in.imm < n)
        leader[in.imm] = 1;
      if (in.op != BcOp::Jmp && pc + 1 < n)
        leader[pc + 1] = 1;
    }
  }
  if (!hasBranch) {
    Block* b = f->newBlock(nullptr);
    std::vector<Inst*> locs(jf->nlocals, kF(f, b, 0.0));
    for (u32 i = 0; i < jf->nparams; i++) {
      Inst* a = f->emitEnd(b, Op::Arg, IT_F64);
      a->imm = i;
      locs[i] = a;
    }
    std::vector<Inst*> st;
    for (const BcInst& in : jf->code) {
      if (in.op == BcOp::PushNum)
        st.push_back(kF(f, b, jf->nums[in.imm]));
      else if (in.op == BcOp::Pop)
        st.pop_back();
      else if (in.op == BcOp::Dup)
        st.push_back(st.back());
      else if (in.op == BcOp::LoadLocal)
        st.push_back(locs[in.imm]);
      else if (in.op == BcOp::StoreLocal)
        locs[in.imm] = st.back();
      else if (in.op == BcOp::BinOp) {
        Inst* y = st.back();
        st.pop_back();
        st.back() = emitBinF64(f, b, in.imm, st.back(), y);
      } else if (in.op == BcOp::UnOp) {
        if (in.imm == U_NEG)
          st.back() = un(f, b, Op::FNeg, IT_F64, st.back());
        else if (in.imm == U_BNOT)
          st.back() = iToF(f, b, ext32(f, b, Op::SExt, un(f, b, Op::Not, IT_W, fToI32(f, b, st.back()))));
      } else if (in.op == BcOp::Math) {
        if (in.imm <= M_CLZ32)
          st.back() = emitMathOp(f, b, in.imm, IT_F64, st.back());
        else {
          Inst* y = st.back();
          st.pop_back();
          st.back() = emitMathOp(f, b, in.imm, IT_F64, st.back(), y);
        }
      } else if (in.op == BcOp::Ret) {
        f->emitEnd(b, Op::Ret, IT_VOID, IRFunc::zeroLoc, st.back());
        return;
      }
    }
    f->emitEnd(b, Op::Ret, IT_VOID, IRFunc::zeroLoc, kF(f, b, 0.0));
    return;
  }
  // Forward-branch pure numeric DAG (e.g. uint, min, max, clamp, abs)
  std::vector<int> depth(n, -1);
  std::vector<u32> mask(n, 0);
  depth[0] = 0;
  int maxDepth = 0;
  for (u32 pc = 0; pc < n; pc++) {
    if (depth[pc] < 0)
      continue;
    int d = depth[pc];
    u32 m = mask[pc];
    const BcInst& in = jf->code[pc];
    if (in.op == BcOp::PushNum || in.op == BcOp::LoadLocal) {
      m &= ~(1u << d++);
    } else if (in.op == BcOp::Pop) {
      d--;
    } else if (in.op == BcOp::Dup) {
      if ((m >> (d - 1)) & 1u)
        m |= (1u << d);
      else
        m &= ~(1u << d);
      d++;
    } else if (in.op == BcOp::BinOp) {
      d--;
      if (in.imm <= B_USHR)
        m &= ~(1u << (d - 1));
      else
        m |= (1u << (d - 1));
    } else if (in.op == BcOp::UnOp && in.imm == U_NOT) {
      m |= (1u << (d - 1));
    } else if (in.op == BcOp::Math && in.imm > M_CLZ32) {
      d--;
      m &= ~(1u << (d - 1));
    } else if (in.op == BcOp::Jmp) {
      depth[in.imm] = d;
      mask[in.imm] = m;
      continue;
    } else if (in.op == BcOp::JmpFalse || in.op == BcOp::JmpTrue) {
      d--;
      depth[in.imm] = d;
      mask[in.imm] = m;
      depth[pc + 1] = d;
      mask[pc + 1] = m;
      continue;
    } else if (in.op == BcOp::Ret) {
      continue;
    }
    if (d > maxDepth)
      maxDepth = d;
    if (pc + 1 < n) {
      depth[pc + 1] = d;
      mask[pc + 1] = m;
    }
  }
  Block* entry = f->newBlock(nullptr);
  std::vector<Inst*> locSlots(jf->nlocals, nullptr), stSlots((size_t)maxDepth, nullptr);
  VmIRBuilder ib{f};
  for (u32 i = 0; i < jf->nlocals; i++)
    locSlots[i] = ib.slot(entry, 8, 8);
  for (int i = 0; i < maxDepth; i++)
    stSlots[(size_t)i] = ib.slot(entry, 8, 8);
  for (u32 i = 0; i < jf->nparams; i++) {
    Inst* a = f->emitEnd(entry, Op::Arg, IT_F64);
    a->imm = i;
    st(f, entry, locSlots[i], a, 8, TC_LOCAL_F);
  }
  Inst* z0 = kF(f, entry, 0.0);
  for (u32 i = jf->nparams; i < jf->nlocals; i++)
    st(f, entry, locSlots[i], z0, 8, TC_LOCAL_F);
  std::vector<Block*> bbs(n, nullptr);
  for (u32 pc = 0; pc < n; pc++)
    if (leader[pc] && depth[pc] >= 0)
      bbs[pc] = f->newBlock(nullptr);
  br(f, entry, bbs[0]);
  for (u32 startPc = 0; startPc < n; startPc++) {
    if (!bbs[startPc])
      continue;
    Block* b = bbs[startPc];
    std::vector<Inst*> stV;
    std::vector<u8> stB;
    for (int i = 0; i < depth[startPc]; i++) {
      bool isB = ((mask[startPc] >> i) & 1u) != 0;
      stB.push_back(isB ? 1 : 0);
      stV.push_back(isB ? ldPtr(f, b, stSlots[(size_t)i], TC_LOCAL_W) : ld(f, b, stSlots[(size_t)i], IT_F64, 8, false, TC_LOCAL_F));
    }
    auto flushSt = [&](Block* blk) {
      for (size_t i = 0; i < stV.size(); i++)
        if (stB[i])
          stPtr(f, blk, stSlots[i], stV[i], TC_LOCAL_W);
        else
          st(f, blk, stSlots[i], stV[i], 8, TC_LOCAL_F);
    };
    bool term = false;
    for (u32 pc = startPc; pc < n && (pc == startPc || !leader[pc]); pc++) {
      const BcInst& in = jf->code[pc];
      if (in.op == BcOp::PushNum) {
        stV.push_back(kF(f, b, jf->nums[in.imm]));
        stB.push_back(0);
      } else if (in.op == BcOp::LoadLocal) {
        stV.push_back(ld(f, b, locSlots[in.imm], IT_F64, 8, false, TC_LOCAL_F));
        stB.push_back(0);
      } else if (in.op == BcOp::StoreLocal) {
        st(f, b, locSlots[in.imm], stV.back(), 8, TC_LOCAL_F);
      } else if (in.op == BcOp::Pop) {
        stV.pop_back();
        stB.pop_back();
      } else if (in.op == BcOp::Dup) {
        stV.push_back(stV.back());
        stB.push_back(stB.back());
      } else if (in.op == BcOp::BinOp) {
        Inst* y = stV.back();
        stV.pop_back();
        stB.pop_back();
        Inst* x = stV.back();
        if (in.imm <= B_USHR) {
          stV.back() = emitBinF64(f, b, in.imm, x, y);
          stB.back() = 0;
        } else {
          Inst* c = nullptr;
          if (in.imm == B_LT)
            c = bin(f, b, Op::FLt, IT_W, x, y);
          else if (in.imm == B_LE)
            c = bin(f, b, Op::FLe, IT_W, x, y);
          else if (in.imm == B_GT)
            c = bin(f, b, Op::FLt, IT_W, y, x);
          else if (in.imm == B_GE)
            c = bin(f, b, Op::FLe, IT_W, y, x);
          else if (in.imm == B_EQ || in.imm == B_SEQ)
            c = bin(f, b, Op::FEq, IT_W, x, y);
          else
            c = binC(f, b, Op::Xor, bin(f, b, Op::FEq, IT_W, x, y), 1);
          stV.back() = c;
          stB.back() = 1;
        }
      } else if (in.op == BcOp::UnOp) {
        if (in.imm == U_NEG)
          stV.back() = un(f, b, Op::FNeg, IT_F64, stV.back());
        else if (in.imm == U_BNOT)
          stV.back() = iToF(f, b, ext32(f, b, Op::SExt, un(f, b, Op::Not, IT_W, fToI32(f, b, stV.back()))));
        else if (in.imm == U_NOT) {
          Inst* cond = stB.back() ? stV.back()
                                  : binW(f, b, Op::Or, bin(f, b, Op::FLt, IT_W, stV.back(), kF(f, b, 0.0)),
                                         bin(f, b, Op::FLt, IT_W, kF(f, b, 0.0), stV.back()));
          stV.back() = binC(f, b, Op::Xor, cond, 1);
          stB.back() = 1;
        }
      } else if (in.op == BcOp::Math) {
        if (in.imm <= M_CLZ32) {
          stV.back() = emitMathOp(f, b, in.imm, IT_F64, stV.back());
        } else {
          Inst* y = stV.back();
          stV.pop_back();
          stB.pop_back();
          stV.back() = emitMathOp(f, b, in.imm, IT_F64, stV.back(), y);
        }
        stB.back() = 0;
      } else if (in.op == BcOp::Jmp) {
        flushSt(b);
        br(f, b, bbs[in.imm]);
        term = true;
        break;
      } else if (in.op == BcOp::JmpFalse || in.op == BcOp::JmpTrue) {
        Inst* cv = stV.back();
        bool isB = stB.back() != 0;
        stV.pop_back();
        stB.pop_back();
        Inst* cond = isB ? cv
                         : binW(f, b, Op::Or, bin(f, b, Op::FLt, IT_W, cv, kF(f, b, 0.0)),
                                bin(f, b, Op::FLt, IT_W, kF(f, b, 0.0), cv));
        flushSt(b);
        if (in.op == BcOp::JmpFalse)
          condBr(f, b, cond, bbs[pc + 1], bbs[in.imm], 500);
        else
          condBr(f, b, cond, bbs[in.imm], bbs[pc + 1], 500);
        term = true;
        break;
      } else if (in.op == BcOp::Ret) {
        f->emitEnd(b, Op::Ret, IT_VOID, IRFunc::zeroLoc, stV.back());
        term = true;
        break;
      }
    }
    if (!term) {
      u32 nextPc = startPc + 1;
      while (nextPc < n && !leader[nextPc])
        nextPc++;
      if (nextPc < n && bbs[nextPc]) {
        flushSt(b);
        br(f, b, bbs[nextPc]);
      } else {
        f->emitEnd(b, Op::Ret, IT_VOID, IRFunc::zeroLoc, kF(f, b, 0.0));
      }
    }
  }
}

Inst* JitLower::emitTruthy(IRFunc* f, Block*& cur, Inst* v, bool isBool) {
  if (isBool)
    return bin(f, cur, Op::Eq, IT_W, v, kVal(f, cur, (i64)JS_TRUE));
  // Fast path for truthiness: keep booleans/objects out of the FP domain (avoids int->XMM crossing and NaN ucomisd),
  // and check TAG_STR inline via JSString::len != 0 (zero C calls!).
  return fastSlow(
      f, cur, isNumIR(f, cur, v),
      [&](Block*& b) {
        Inst *d = un(f, b, Op::Bitcast, IT_F64, v), *z = kF(f, b, 0.0);
        return bin(f, b, Op::Or, IT_W, bin(f, b, Op::FLt, IT_W, d, z), bin(f, b, Op::FLt, IT_W, z, d));
      },
      [&](Block*& b) {
        return fastSlow(
            f, b, tagEq(f, b, v, TAG_STR),
            [&](Block*& bs) {
              Inst* sp = ptrOf(f, bs, v);
              return binC(f, bs, Op::Ne, ldOff(f, bs, sp, (i64)offsetof(JSString, len), IT_W, 4, false, TC_RO), 0);
            },
            [&](Block*& bo) { return bin(f, bo, Op::LeU, IT_W, kVal(f, bo, (i64)JS_TRUE), v); }, 2, IT_W);
      },
      500, IT_W);
}

void JitLower::emitDeadlineTick(IRFunc* f, Block*& cur, i64 mask) {
  if (!emitDeadline)
    return;
  Inst* cntPtr = kW(f, cur, (i64)(uintptr_t)&rt.execTickCounter);
  Inst* cnt = ld(f, cur, cntPtr, IT_W, 4, false, TC_EPOCH);
  Inst* nxt = binC(f, cur, Op::Add, cnt, 1);
  st(f, cur, cntPtr, nxt, 4, TC_EPOCH);
  Inst* masked = binC(f, cur, Op::And, nxt, mask);
  Block* bChk = f->newBlock(nullptr);
  Block* bCont = f->newBlock(nullptr);
  condBr(f, cur, binC(f, cur, Op::Eq, masked, 0), bChk, bCont, 1);
  callH(f, bChk, getH(H_CHECK_DEADLINE), {kW(f, bChk, (i64)(uintptr_t)&rt)});
  br(f, bChk, bCont);
  cur = bCont;
}

// Hoisted-bounds unboxed TypedArray + numeric loop JIT (Float64Array, Float32Array, Int32Array, Uint32Array, Uint8Array!)
// Supports `<`/`<=`, constant or variable positive step, affine (`scale*iv + invLoc + off`) & shift (`iv >>> k`)
// indexing (including body-local aliases like `const k2 = k + half`), native IT_W bitwise/shift chains, and pure-numeric calls!
[[gnu::cold]] bool JitLower::tryEmitUnboxedLoop(const JSProto* jf, IRFunc* f, const ForLoopHint& lp, Block* pre, Block* genHdr, Block* endBlk,
                                      const std::vector<Inst*>& localPtrs, const std::vector<bool>& numLoc,
                                      const std::vector<u8>& intLoc, const std::vector<u8>& taLoc,
                                      const std::vector<Inst*>& taDataSlots, const std::vector<Inst*>& taLenSlots,
                                      bool& guessedKind) {
  guessedKind = false;
  if (lp.isForOf || lp.boundUpval != UINT32_MAX)
    return false;
  const auto& code = jf->code;
  auto isSupportedTa = [](u32 k) { return k <= TA_I8; };
  struct IvRange {
    i32 scale = 1;
    int invLoc = -1;
    u8 rshift = 0;
    i32 minOff = 0, maxOff = 0;
  };
  auto isValidUnboxCallee = [&](JSVal tv, u32 ac) -> bool {
    if (!isTag(tv, TAG_FUNC))
      return false;
    JSClosure* ccl = asPtr<JSClosure>(tv);
    if (ccl->proto)
      return ccl->proto->nparams == ac && numFuncs.count(ccl->proto) > 0;
    return classifyMathNat(ccl->native, ac) != MN_NONE;
  };
  std::unordered_map<u32, u32> taKind, taAlias;
  std::unordered_map<u32, std::vector<IvRange>> taIvRanges;
  std::unordered_set<u32> taIndirect, invIntLocSet;
  std::unordered_map<u32, JSVal> globalCalleeGuards;  // gid -> expected closure JSVal
  std::unordered_map<u32, JSVal> localCalleeGuards;   // loc -> expected single closure JSVal
  int unswitchLoc = -1;
  JSVal unswitchTgt[2] = {JS_UNDEF, JS_UNDEF};
  std::unordered_map<u32, int> callCalleeLoc;  // call pc -> invariant local (-1 if global)
  bool hasMathNativeCall = false;
  std::vector<u32> liveIn, written;
  std::vector<bool> wrBefore(jf->nlocals), isIn(jf->nlocals), isWr(jf->nlocals);
  std::unordered_map<u32, IvExpr> locAff;
  // Detect compiler-generated loop-local aliases (`LoadLocal src; StoreLocal tmp; Pop;` from `a[i] op= v`)
  {
    // a load ahead of the store sees the value of the previous iteration, as one outside the body does
    std::vector<u32> inStores(jf->nlocals, 0), outLoads(jf->nlocals, 0);
    for (u32 pc = 0; pc < (u32)code.size(); pc++) {
      if (pc >= lp.bodyPc && pc < lp.stepPc) {
        if (code[pc].op == BcOp::StoreLocal)
          inStores[code[pc].imm]++;
        else if (code[pc].op == BcOp::LoadLocal && !inStores[code[pc].imm])
          outLoads[code[pc].imm]++;
      } else if (code[pc].op == BcOp::LoadLocal) {
        outLoads[code[pc].imm]++;
      }
    }
    for (u32 pc = lp.bodyPc; pc + 2 < lp.stepPc; pc++) {
      if (code[pc].op == BcOp::LoadLocal && code[pc + 1].op == BcOp::StoreLocal && code[pc + 2].op == BcOp::Pop) {
        u32 src = code[pc].imm, dst = code[pc + 1].imm;
        if (dst != src && dst != lp.ivLocal && dst != lp.boundLocal && dst != lp.stepLocal &&
            inStores[dst] == 1 && outLoads[dst] == 0 && inStores[src] == 0)
          taAlias[dst] = src;
      }
    }
  }
  bool anyWrite = false;
  auto noteIn = [&](int loc) {
    if (loc >= 0 && (u32)loc != lp.ivLocal && !wrBefore[(u32)loc] && !isIn[(u32)loc]) {
      isIn[(u32)loc] = true;
      liveIn.push_back((u32)loc);
    }
  };
  struct SimItem {
    int loc = -1;
    IvExpr iv{};
    bool isConst = false;
    double cval = 0.0;
    u32 globId = UINT32_MAX;
  };
  std::vector<SimItem> sim;
  for (u32 pc = lp.bodyPc; pc < lp.stepPc; pc++) {
    const BcInst& in = code[pc];
    if (in.op == BcOp::PushNum) {
      sim.push_back(SimItem{-1, IvExpr{}, true, jf->nums[in.imm], UINT32_MAX});
    } else if (in.op == BcOp::Pop && !sim.empty()) {
      sim.pop_back();
    } else if (in.op == BcOp::Dup && !sim.empty()) {
      sim.push_back(sim.back());
    } else if (in.op == BcOp::LoadLocal) {
      u32 eff = taAlias.count(in.imm) ? taAlias[in.imm] : in.imm;
      IvExpr iv{};
      if (eff == lp.ivLocal)
        iv = IvExpr{true, 1, -1, 0, 0};
      else if (auto it = locAff.find(eff); it != locAff.end())
        iv = it->second;
      sim.push_back(SimItem{(int)eff, iv, false, 0.0, UINT32_MAX});
    } else if (in.op == BcOp::LoadGlobal) {
      sim.push_back(SimItem{-1, IvExpr{}, false, 0.0, in.imm});
    } else if (in.op == BcOp::StoreLocal && !sim.empty() && in.imm != lp.ivLocal &&
               in.imm != lp.boundLocal && in.imm != lp.stepLocal) {
      if (taAlias.count(in.imm))
        continue;
      if (sim.back().globId != UINT32_MAX)
        return false;
      noteIn(sim.back().loc);
      IvExpr rhsIv = sim.back().iv;
      if (rhsIv.valid && !isIn[in.imm])
        locAff[in.imm] = rhsIv;
      else
        locAff.erase(in.imm);
      sim.back() = SimItem{(int)in.imm, rhsIv.valid && !isIn[in.imm] ? rhsIv : IvExpr{}, false, 0.0, UINT32_MAX};
      wrBefore[in.imm] = true;
      anyWrite = true;
      if (!isWr[in.imm]) {
        isWr[in.imm] = true;
        written.push_back(in.imm);
      }
    } else if ((in.op == BcOp::BinOp && in.imm <= B_USHR && in.imm != B_MOD && in.imm != B_POW) ||
               (in.op == BcOp::Math && in.imm >= M_MIN)) {
      if (sim.size() < 2)
        return false;
      SimItem b = sim.back();
      sim.pop_back();
      SimItem a = sim.back();
      if (a.globId != UINT32_MAX || b.globId != UINT32_MAX)
        return false;
      noteIn(a.loc);
      noteIn(b.loc);
      bool aCanInv = a.loc >= 0 && !a.iv.valid && !isWr[(u32)a.loc] && (u32)a.loc != lp.ivLocal;
      bool bCanInv = b.loc >= 0 && !b.iv.valid && !isWr[(u32)b.loc] && (u32)b.loc != lp.ivLocal;
      IvExpr resIv = in.op == BcOp::BinOp
                         ? foldIvBinOp(in.imm, a.iv, a.isConst, a.cval, a.loc, aCanInv, b.iv, b.isConst, b.cval, b.loc, bCanInv)
                         : IvExpr{};
      sim.back() = SimItem{-1, resIv, false, 0.0, UINT32_MAX};
    } else if ((in.op == BcOp::UnOp && (in.imm == U_NEG || isUnPos(in.imm) || in.imm == U_BNOT)) ||
               (in.op == BcOp::Math && in.imm <= M_CLZ32)) {
      if (sim.empty() || sim.back().globId != UINT32_MAX)
        return false;
      noteIn(sim.back().loc);
      sim.back() = SimItem{};
    } else if (in.op == BcOp::CallVal) {
      u32 argc = in.aux;
      if (sim.size() < argc + 1)
        return false;
      const CallIC& cic = jitUse(jf)->callICs[in.imm];
      if (cic.mega || cic.count == 0 || cic.count > 2)
        return false;
      for (u8 ti = 0; ti < cic.count; ti++) {
        if (!isValidUnboxCallee(cic.targets[ti], argc))
          return false;
        if (!asPtr<JSClosure>(cic.targets[ti])->proto)
          hasMathNativeCall = true;
      }
      SimItem callee = sim[sim.size() - argc - 1];
      if (callee.globId != UINT32_MAX) {
        if (cic.count != 1)
          return false;
        if (globalCalleeGuards.count(callee.globId) && globalCalleeGuards[callee.globId] != cic.targets[0])
          return false;
        globalCalleeGuards[callee.globId] = cic.targets[0];
        callCalleeLoc[pc] = -1;
      } else if (callee.loc >= 0 && !callee.iv.valid && (u32)callee.loc != lp.ivLocal && !isWr[(u32)callee.loc]) {
        u32 cloc = (u32)callee.loc;
        if (cic.count == 1) {
          if (unswitchLoc == (int)cloc) {
            if (cic.targets[0] != unswitchTgt[0] && cic.targets[0] != unswitchTgt[1])
              return false;
          } else if (localCalleeGuards.count(cloc) && localCalleeGuards[cloc] != cic.targets[0]) {
            return false;
          } else {
            localCalleeGuards[cloc] = cic.targets[0];
          }
        } else {
          // 2-target invariant callback parameter -> loop unswitching in preheader!
          if (unswitchLoc >= 0 && unswitchLoc != (int)cloc)
            return false;
          if (unswitchLoc < 0) {
            unswitchLoc = (int)cloc;
            unswitchTgt[0] = cic.targets[0];
            unswitchTgt[1] = cic.targets[1];
            localCalleeGuards.erase(cloc);
          } else if (!((cic.targets[0] == unswitchTgt[0] && cic.targets[1] == unswitchTgt[1]) ||
                       (cic.targets[0] == unswitchTgt[1] && cic.targets[1] == unswitchTgt[0]))) {
            return false;
          }
        }
        callCalleeLoc[pc] = (int)cloc;
      } else {
        return false;
      }
      for (u32 k = 0; k < argc; k++) {
        const SimItem& a = sim[sim.size() - argc + k];
        if (a.globId != UINT32_MAX)
          return false;
        noteIn(a.loc);
      }
      sim.resize(sim.size() - argc);
      sim.back() = SimItem{};
    } else if (in.op == BcOp::GetElem || in.op == BcOp::SetElem) {
      bool isSet = in.op == BcOp::SetElem;
      if (sim.size() < (isSet ? 3u : 2u))
        return false;
      if (isSet) {
        if (sim.back().globId != UINT32_MAX)
          return false;
        noteIn(sim.back().loc);
        sim.pop_back();
        anyWrite = true;
      }
      SimItem idx = sim.back();
      sim.pop_back();
      SimItem arr = sim.back();
      if (arr.loc < 0 || arr.iv.valid || arr.globId != UINT32_MAX)
        return false;
      if (!idx.iv.valid && (isSet || anyWrite || idx.globId != UINT32_MAX))
        return false;
      u32 aloc = (u32)arr.loc;
      u8 th = aloc < taLoc.size() ? (taLoc[aloc] & 0x7f) : 0x7f;
      u32 rawK = isSupportedTa(th) ? (u32)th : jf->elemICs[in.imm].kind;
      if (rawK == IC_UNINIT) {
        rawK = TA_F64;  // guarded below by runtime TAG_TYPED && kind == TA_F64 check!
        guessedKind = true;
      }
      if (!isSupportedTa(rawK))
        return false;
      if (taKind.count(aloc) && taKind[aloc] != rawK)
        return false;
      taKind[aloc] = rawK;
      if (idx.iv.valid) {
        if (idx.iv.invLoc >= 0)
          invIntLocSet.insert((u32)idx.iv.invLoc);
        auto& vec = taIvRanges[aloc];
        bool merged = false;
        for (auto& rg : vec) {
          if (rg.scale == idx.iv.scale && rg.invLoc == idx.iv.invLoc && rg.rshift == idx.iv.rshift) {
            rg.minOff = std::min(rg.minOff, idx.iv.off);
            rg.maxOff = std::max(rg.maxOff, idx.iv.off);
            merged = true;
            break;
          }
        }
        if (!merged)
          vec.push_back(IvRange{idx.iv.scale, idx.iv.invLoc, idx.iv.rshift, idx.iv.off, idx.iv.off});
      } else {
        noteIn(idx.loc);
        taIndirect.insert(aloc);
      }
      sim.back() = SimItem{};
    } else {
      return false;
    }
  }
  if (!sim.empty())
    return false;
  for (auto& [loc, _] : taKind)
    if (isWr[loc] || isIn[loc])
      return false;
  for (auto& [loc, _] : localCalleeGuards)
    if (isWr[loc] || isIn[loc] || taKind.count(loc))
      return false;
  if (unswitchLoc >= 0 && (isWr[(u32)unswitchLoc] || isIn[(u32)unswitchLoc] || taKind.count((u32)unswitchLoc)))
    return false;
  for (u32 iloc : invIntLocSet)
    if (isWr[iloc] || taKind.count(iloc))
      return false;

  Block* cur = pre;
  Inst *ivI = nullptr, *ivF = nullptr, *bnI = nullptr;
  if (!guardCountedIvBound(f, cur, genHdr, lp, localPtrs, numLoc, intLoc, true, ivI, bnI, &ivF))
    return false;
  Op cmpOp = lp.isLe ? Op::LeS : Op::LtS;
  // Short-circuit 0-iteration loops before hoisted bounds checks so `ivI <= lastIv` always holds below!
  Block* checkB = f->newBlock(nullptr);
  condBr(f, cur, bin(f, cur, cmpOp, IT_W, ivI, bnI), checkB, endBlk, 999);
  cur = checkB;

  Inst* ivSlot = mkEntrySlot(f);
  Inst* ivfSlot = mkEntrySlot(f);
  std::unordered_map<u32, Inst*> numSlots, intSlots, taData, taLen, invIntVals;
  for (u32 loc : liveIn)
    if (intLoc[loc] == IL_EXACT)
      intSlots[loc] = mkEntrySlot(f);
    else
      numSlots[loc] = mkEntrySlot(f);
  for (u32 loc : written) {
    if (!numSlots.count(loc) && !intSlots.count(loc)) {
      if (intLoc[loc] == IL_EXACT)
        intSlots[loc] = mkEntrySlot(f);
      else
        numSlots[loc] = mkEntrySlot(f);
    }
  }

  Inst *stI = nullptr, *stF = nullptr;
  if (lp.stepLocal != UINT32_MAX) {
    if (intLoc[lp.stepLocal] == 1) {
      stI = ldVal(f, cur, localPtrs[lp.stepLocal], TC_LOCAL_W);
      emitGuard(f, cur, genHdr, bin(f, cur, Op::LtS, IT_W, kVal(f, cur, 0), stI));
      stF = iToF(f, cur, stI);
    } else {
      stF = loadLocalF64Guarded(f, cur, genHdr, lp.stepLocal, localPtrs, numLoc, intLoc);
      stI = fToI(f, cur, stF);
      emitGuard(f, cur, genHdr, bin(f, cur, Op::And, IT_W, bin(f, cur, Op::FEq, IT_W, iToF(f, cur, stI), stF), bin(f, cur, Op::LtS, IT_W, kVal(f, cur, 0), stI)));
    }
  } else {
    stI = kVal(f, cur, lp.stepConst);
    stF = kF(f, cur, (double)lp.stepConst);
  }

  // Hoisted invariant integer offset guards (e.g. `half` in FFT `re[k + half]`)
  for (u32 iloc : invIntLocSet) {
    if (intLoc[iloc] == IL_EXACT) {
      invIntVals[iloc] = ldVal(f, cur, localPtrs[iloc], TC_LOCAL_W);
    } else {
      Inst* vf = loadLocalF64Guarded(f, cur, genHdr, iloc, localPtrs, numLoc, intLoc);
      Inst* vi = fToI(f, cur, vf);
      emitGuard(f, cur, genHdr, bin(f, cur, Op::FEq, IT_W, iToF(f, cur, vi), vf));
      invIntVals[iloc] = vi;
    }
  }

  // Hoisted global & monomorphic local callee guards (e.g. A in spectralnorm, callback f)
  for (auto& [gid, expected] : globalCalleeGuards) {
    Inst* gv = ldVal(f, cur, kW(f, cur, (i64)(uintptr_t)rt.globalSlotAddr(gid)), TC_GLOBAL);
    emitGuard(f, cur, genHdr, bin(f, cur, Op::Eq, IT_W, gv, kVal(f, cur, (i64)expected)));
  }
  for (auto& [cloc, expected] : localCalleeGuards) {
    Inst* lv = ldVal(f, cur, localPtrs[cloc], TC_LOCAL_W);
    emitGuard(f, cur, genHdr, bin(f, cur, Op::Eq, IT_W, lv, kVal(f, cur, (i64)expected)));
  }

  // Hoisted TypedArray type + exact affine/shift bounds checks!
  // For strided loops (`step > 1`), exact last iteration index is `bnIncl - ((bnIncl - ivI) % step)`.
  Inst* bnIncl = lp.isLe ? bnI : bin(f, cur, Op::Sub, kValTy, bnI, kVal(f, cur, 1));
  Inst* lastIv = bnIncl;
  if (lp.stepLocal != UINT32_MAX || lp.stepConst > 1) {
    Inst* span = bin(f, cur, Op::Sub, kValTy, bnIncl, ivI);
    Inst* rem = nullptr;
    if constexpr (kVmIs64) {
      rem = bin(f, cur, Op::RemU, IT_W, span, stI);
    } else {
      emitGuard(f, cur, genHdr, bin(f, cur, Op::And, IT_W, bin(f, cur, Op::LeU, IT_W, span, kVal(f, cur, 0x7fffffffLL)), bin(f, cur, Op::LeU, IT_W, stI, kVal(f, cur, 0x7fffffffLL))));
      rem = zext64(f, cur, bin(f, cur, Op::RemU, IT_W, truncW(f, cur, span), truncW(f, cur, stI)));
    }
    lastIv = bin(f, cur, Op::Sub, kValTy, bnIncl, rem);
  }
  auto evalIvAt = [&](Block* b, const IvExpr& e, Inst* v, bool applyShift) -> Inst* {
    Inst* r = v;
    if (e.scale == 2)
      r = bin(f, b, Op::Shl, kValTy, r, kW(f, b, 1));
    else if (e.scale == 4)
      r = bin(f, b, Op::Shl, kValTy, r, kW(f, b, 2));
    if (e.invLoc >= 0)
      r = bin(f, b, Op::Add, kValTy, r, invIntVals[(u32)e.invLoc]);
    if (e.off != 0)
      r = bin(f, b, Op::Add, kValTy, r, kVal(f, b, e.off));
    if (applyShift && e.rshift > 0)
      r = bin(f, b, Op::ShrL, kValTy, r, kW(f, b, e.rshift));
    return r;
  };
  bool allUnitPlain = true;
  for (auto& [loc, k] : taKind) {
    Inst *len = nullptr, *dp = nullptr;
    if (taDataSlots[loc] && (taLoc[loc] & 0x80) && (taLoc[loc] & 0x7f) == k) {
      len = ldPtr(f, cur, taLenSlots[loc], TC_LOCAL_W);
      dp = ldPtr(f, cur, taDataSlots[loc], TC_LOCAL_W);
    } else {
      Inst* av = ldVal(f, cur, localPtrs[loc], TC_LOCAL_W);
      emitGuard(f, cur, genHdr, tagEq(f, cur, av, TAG_TYPED));
      Inst* ap = ptrOf(f, cur, av);
      emitGuard(f, cur, genHdr, bin(f, cur, Op::Eq, IT_W, ld(f, cur, ap, IT_W, 4, false, TC_RO), kW(f, cur, k)));
      len = ldOff(f, cur, ap, (i64)offsetof(JSTypedArray, len), IT_W, 4, false, TC_RO);
      dp = ldOffPtr(f, cur, ap, (i64)offsetof(JSTypedArray, data), TC_RO);
    }
    Inst* len64 = zext64(f, cur, len);
    taLen[loc] = len64;
    if (auto it = taIvRanges.find(loc); it != taIvRanges.end()) {
      for (const IvRange& rg : it->second) {
        if (rg.scale != 1 || rg.invLoc >= 0 || rg.rshift != 0)
          allUnitPlain = false;
        if (rg.minOff < 0 || rg.invLoc >= 0) {
          Inst* minBase = evalIvAt(cur, IvExpr{true, rg.scale, rg.invLoc, rg.minOff, rg.rshift}, ivI, false);
          emitGuard(f, cur, genHdr, bin(f, cur, Op::LeS, IT_W, kVal(f, cur, 0), minBase));
        }
        Inst* maxIdx = evalIvAt(cur, IvExpr{true, rg.scale, rg.invLoc, rg.maxOff, rg.rshift}, lastIv, true);
        emitGuard(f, cur, genHdr, bin(f, cur, Op::LtS, IT_W, maxIdx, len64));
      }
    }
    taData[loc] = dp;
  }
  for (u32 loc : liveIn)
    if (intSlots.count(loc)) {
      stVal(f, cur, intSlots[loc], ldVal(f, cur, localPtrs[loc], TC_LOCAL_W), TC_LOCAL_W);
    } else {
      Inst* lv = loadLocalF64Guarded(f, cur, genHdr, loc, localPtrs, numLoc, intLoc);
      st(f, cur, numSlots[loc], lv, 8, TC_LOCAL_F);
    }
  stVal(f, cur, ivSlot, ivI, TC_LOCAL_W);
  st(f, cur, ivfSlot, ivF, 8, TC_LOCAL_F);
  Block *fHdr = f->newBlock(nullptr), *fExit = f->newBlock(nullptr);
  Block* bailB = taIndirect.empty() ? nullptr : f->newBlock(nullptr);

  // General fixed-width IT_VF64 vector loop (e.g. 8-wide AVX-512 / 4-wide AVX2) for unit-stride
  // pure-Float64Array loops with non-overlapping stores + pure-numeric callees. No sums: JavaScript fixes their order.
  u32 vecLanes = vmSimdF64Lanes(T, VC_FLOAT);
  bool canVecF64 = vecLanes >= 2 && lp.stepLocal == UINT32_MAX && lp.stepConst == 1 && taIndirect.empty() &&
                   allUnitPlain && !hasMathNativeCall && unswitchLoc < 0 && written.empty();
  std::unordered_set<u32> taReadSet, taWriteSet;
  if (canVecF64) {
    for (auto& [loc, k] : taKind)
      if (k != TA_F64)
        canVecF64 = false;
    auto checkPureVecProto = [&](const JSProto* cp) -> bool {
      for (const BcInst& bi : cp->code) {
        if (bi.op == BcOp::BinOp && bi.imm > B_DIV)
          return false;
        if (bi.op == BcOp::UnOp && bi.imm != U_NEG && !isUnPos(bi.imm))
          return false;
        if (bi.op == BcOp::Math && (bi.imm == M_FROUND || bi.imm == M_CLZ32 || bi.imm == M_IMUL))
          return false;
      }
      return true;
    };
    // Verify every body op is pure f64
    std::vector<int> vsim;  // >=0 local, -2 ta, -1 expr
    for (u32 pc = lp.bodyPc; pc < lp.stepPc && canVecF64; pc++) {
      const BcInst& bi = code[pc];
      if (bi.op == BcOp::PushNum) {
        vsim.push_back(-1);
      } else if (bi.op == BcOp::Pop) {
        vsim.pop_back();
      } else if (bi.op == BcOp::Dup) {
        vsim.push_back(vsim.back());
      } else if (bi.op == BcOp::LoadGlobal) {
        vsim.push_back(-1);
      } else if (bi.op == BcOp::LoadLocal) {
        u32 eff = taAlias.count(bi.imm) ? taAlias[bi.imm] : bi.imm;
        vsim.push_back((int)eff);
      } else if (bi.op == BcOp::StoreLocal) {
        if (taAlias.count(bi.imm))
          continue;
        canVecF64 = false;
      } else if (bi.op == BcOp::BinOp) {
        if (bi.imm > B_DIV) {
          canVecF64 = false;
          break;
        }
        vsim.pop_back();
        vsim.back() = -1;
      } else if (bi.op == BcOp::UnOp) {
        if (bi.imm != U_NEG && !isUnPos(bi.imm))
          canVecF64 = false;
        vsim.back() = -1;
      } else if (bi.op == BcOp::Math) {
        if (bi.imm == M_FROUND || bi.imm == M_CLZ32 || bi.imm == M_IMUL)
          canVecF64 = false;
        if (bi.imm >= M_MIN)
          vsim.pop_back();
        vsim.back() = -1;
      } else if (bi.op == BcOp::CallVal) {
        JSProto* cp = asPtr<JSClosure>(jitUse(jf)->callICs[bi.imm].targets[0])->proto;
        if (!checkPureVecProto(cp))
          canVecF64 = false;
        vsim.resize(vsim.size() - bi.aux);
        vsim.back() = -1;
      } else if (bi.op == BcOp::GetElem) {
        vsim.pop_back();
        taReadSet.insert((u32)vsim.back());
        vsim.back() = -1;
      } else if (bi.op == BcOp::SetElem) {
        vsim.pop_back();
        vsim.pop_back();
        taWriteSet.insert((u32)vsim.back());
        vsim.back() = -1;
      }
    }
    for (u32 al : taWriteSet)
      if (taReadSet.count(al))
        canVecF64 = false;
  }

  if (canVecF64) {
    auto emitVecPureProto = [&](Block* b, const JSProto* cp, const std::vector<Inst*>& vargs) -> Inst* {
      std::vector<Inst*> vlocs(cp->nlocals, vmEmitVSplatF64(f, b, 0.0));
      for (u32 k = 0; k < cp->nparams; k++)
        vlocs[k] = vargs[k];
      std::vector<Inst*> vst;
      for (const BcInst& bi : cp->code) {
        if (bi.op == BcOp::PushNum)
          vst.push_back(vmEmitVSplatF64(f, b, cp->nums[bi.imm]));
        else if (bi.op == BcOp::Pop)
          vst.pop_back();
        else if (bi.op == BcOp::Dup)
          vst.push_back(vst.back());
        else if (bi.op == BcOp::LoadLocal)
          vst.push_back(vlocs[bi.imm]);
        else if (bi.op == BcOp::StoreLocal)
          vlocs[bi.imm] = vst.back();
        else if (bi.op == BcOp::BinOp) {
          Inst* y = vst.back();
          vst.pop_back();
          vst.back() = emitFpBinOp(f, b, bi.imm, IT_VF64, vst.back(), y);
        } else if (bi.op == BcOp::UnOp) {
          if (bi.imm == U_NEG)
            vst.back() = un(f, b, Op::FNeg, IT_VF64, vst.back());
        } else if (bi.op == BcOp::Math) {
          if (bi.imm <= M_CEIL)
            vst.back() = emitMathOp(f, b, bi.imm, IT_VF64, vst.back());
          else {
            Inst* y = vst.back();
            vst.pop_back();
            vst.back() = emitMathOp(f, b, bi.imm, IT_VF64, vst.back(), y);
          }
        } else if (bi.op == BcOp::Ret) {
          return vst.back();
        }
      }
      return vmEmitVSplatF64(f, b, 0.0);
    };

    Block *vPre = f->newBlock(nullptr), *vHdr = f->newBlock(nullptr),
          *vBody = f->newBlock(nullptr), *vExit = f->newBlock(nullptr);
    Block* vChunkHdr = emitDeadline ? f->newBlock(nullptr) : nullptr;
    Inst* endEx = lp.isLe ? bin(f, cur, Op::Add, kValTy, bnI, kVal(f, cur, 1)) : bnI;
    Inst* vecLim = bin(f, cur, Op::Sub, kValTy, endEx, kVal(f, cur, vecLanes));
    Inst* canRunVec = bin(f, cur, Op::LeS, IT_W, ivI, vecLim);
    // Guard non-aliasing between any written and read TypedArrays
    for (u32 w : taWriteSet)
      for (u32 r : taReadSet)
        canRunVec = bin(f, cur, Op::And, IT_W, canRunVec, bin(f, cur, Op::Ne, IT_W, taData[w], taData[r]));
    condBr(f, cur, canRunVec, emitDeadline ? vChunkHdr : vPre, fHdr, 999);

    Inst* vIterLim = vecLim;
    Inst* vIvStartF = ivF;
    if (emitDeadline) {
      Inst* ivNow = ldVal(f, vChunkHdr, ivSlot, TC_LOCAL_W);
      vIvStartF = iToF(f, vChunkHdr, ivNow);
      Inst* cRaw = binC(f, vChunkHdr, Op::Add, ivNow, 65536);
      vIterLim = sel(f, vChunkHdr, bin(f, vChunkHdr, Op::LtS, IT_W, cRaw, vecLim), cRaw, vecLim, kValTy);
      br(f, vChunkHdr, vPre);
    }

    Inst* vRamp = vmEmitVecRampF64(f, vPre, vecLanes);
    Inst* vIvInit = bin(f, vPre, Op::FAdd, IT_VF64, vmEmitVSplatF64(f, vPre, vIvStartF), vRamp);
    Inst* vZero = vmEmitVSplatF64(f, vPre, 0.0);
    Inst* vStep = vmEmitVSplatF64(f, vPre, (double)vecLanes);
    std::unordered_map<u32, Inst*> vLiveIn;
    for (u32 loc : liveIn) {
      Inst* lv = intSlots.count(loc) ? iToF(f, vPre, ldVal(f, vPre, intSlots[loc], TC_LOCAL_W))
                                     : ld(f, vPre, numSlots[loc], IT_F64, 8, false, TC_LOCAL_F);
      vLiveIn[loc] = vmEmitVSplatF64(f, vPre, lv);
    }
    br(f, vPre, vHdr);

    // Keep vector induction variable in an SSA Phi (registers, no stack spills)
    Inst* vIvPhi = f->emitEnd(vHdr, Op::Phi, IT_VF64);
    Inst* vIvI = ldVal(f, vHdr, ivSlot, TC_LOCAL_W);
    condBr(f, vHdr, bin(f, vHdr, Op::LeS, IT_W, vIvI, vIterLim), vBody, vExit, 999);
    Inst* vIvF = vIvPhi;
    struct VLoopItem {
      Inst* vec = nullptr;
      int taLoc = -1;
      bool isIv = false;
      i32 ivOff = 0;
    };
    std::vector<VLoopItem> vstk;
    auto asV = [&](const VLoopItem& it) -> Inst* {
      if (it.vec)
        return it.vec;
      if (it.isIv)
        return it.ivOff ? bin(f, vBody, Op::FAdd, IT_VF64, vIvF, vmEmitVSplatF64(f, vBody, (double)it.ivOff)) : vIvF;
      return vZero;
    };
    for (u32 pc = lp.bodyPc; pc < lp.stepPc; pc++) {
      const BcInst& bi = code[pc];
      if (bi.op == BcOp::PushNum) {
        vstk.push_back(VLoopItem{vmEmitVSplatF64(f, vBody, jf->nums[bi.imm]), -1, false, 0});
      } else if (bi.op == BcOp::Pop) {
        vstk.pop_back();
      } else if (bi.op == BcOp::Dup) {
        vstk.push_back(vstk.back());
      } else if (bi.op == BcOp::LoadGlobal) {
        vstk.push_back(VLoopItem{});
      } else if (bi.op == BcOp::LoadLocal) {
        u32 eff = taAlias.count(bi.imm) ? taAlias[bi.imm] : bi.imm;
        if (eff == lp.ivLocal)
          vstk.push_back(VLoopItem{nullptr, -1, true, 0});
        else if (taKind.count(eff))
          vstk.push_back(VLoopItem{nullptr, (int)eff, false, 0});
        else if (localCalleeGuards.count(eff))
          vstk.push_back(VLoopItem{});
        else
          vstk.push_back(VLoopItem{vLiveIn[eff], -1, false, 0});
      } else if (bi.op == BcOp::StoreLocal) {
        continue;  // of an alias, see above
      } else if (bi.op == BcOp::BinOp) {
        VLoopItem b = vstk.back();
        vstk.pop_back();
        VLoopItem a = vstk.back();
        if ((bi.imm == B_ADD || bi.imm == B_SUB) && a.isIv && b.vec &&
            b.vec->op == Op::VSplat && b.vec->args[0]->op == Op::Const) {
          double cv = 0.0;
          memcpy(&cv, &b.vec->args[0]->imm, 8);
          if (cv >= -1024 && cv <= 1024 && (double)(i32)cv == cv) {
            vstk.back() = VLoopItem{nullptr, -1, true, a.ivOff + (bi.imm == B_ADD ? (i32)cv : -(i32)cv)};
            continue;
          }
        }
        vstk.back() = VLoopItem{emitFpBinOp(f, vBody, bi.imm, IT_VF64, asV(a), asV(b)), -1, false, 0};
      } else if (bi.op == BcOp::UnOp) {
        Inst* a = asV(vstk.back());
        vstk.back() = VLoopItem{bi.imm == U_NEG ? un(f, vBody, Op::FNeg, IT_VF64, a) : a, -1, false, 0};
      } else if (bi.op == BcOp::Math) {
        if (bi.imm <= M_CEIL)
          vstk.back() = VLoopItem{emitMathOp(f, vBody, bi.imm, IT_VF64, asV(vstk.back())), -1, false, 0};
        else {
          Inst* b = asV(vstk.back());
          vstk.pop_back();
          vstk.back() = VLoopItem{emitMathOp(f, vBody, bi.imm, IT_VF64, asV(vstk.back()), b), -1, false, 0};
        }
      } else if (bi.op == BcOp::CallVal) {
        u32 argc = bi.aux;
        JSProto* cp = asPtr<JSClosure>(jitUse(jf)->callICs[bi.imm].targets[0])->proto;
        std::vector<Inst*> ca;
        for (u32 k = 0; k < argc; k++)
          ca.push_back(asV(vstk[vstk.size() - argc + k]));
        Inst* r = emitVecPureProto(vBody, cp, ca);
        vstk.resize(vstk.size() - argc);
        vstk.back() = VLoopItem{r, -1, false, 0};
      } else if (bi.op == BcOp::GetElem || bi.op == BcOp::SetElem) {
        bool isSet = bi.op == BcOp::SetElem;
        VLoopItem valItem;
        if (isSet) {
          valItem = vstk.back();
          vstk.pop_back();
        }
        VLoopItem idxItem = vstk.back();
        vstk.pop_back();
        u32 al = (u32)vstk.back().taLoc;
        Inst* effIv = idxItem.ivOff ? bin(f, vBody, Op::Add, kValTy, vIvI, kVal(f, vBody, idxItem.ivOff)) : vIvI;
        Inst* addr = elemPtr(f, vBody, taData[al], effIv, 3);
        if (isSet) {
          Inst* vv = asV(valItem);
          vmEmitVStore(f, vBody, addr, vv, vecLanes, TC_TA_DATA);
          vstk.back() = VLoopItem{vv, -1, false, 0};
        } else {
          vstk.back() = VLoopItem{vmEmitVLoad(f, vBody, addr, vecLanes, TC_TA_DATA), -1, false, 0};
        }
      }
    }
    stVal(f, vBody, ivSlot, bin(f, vBody, Op::Add, kValTy, vIvI, kVal(f, vBody, vecLanes)), TC_LOCAL_W);
    Inst* vIvNext = bin(f, vBody, Op::FAdd, IT_VF64, vIvF, vStep);
    br(f, vBody, vHdr);
    addArg(vIvPhi, vIvInit);
    addArg(vIvPhi, vIvNext);
    Inst* vIvAfter = ldVal(f, vExit, ivSlot, TC_LOCAL_W);
    st(f, vExit, ivfSlot, iToF(f, vExit, vIvAfter), 8, TC_LOCAL_F);
    if (emitDeadline) {
      Block* vChk = f->newBlock(nullptr);
      condBr(f, vExit, bin(f, vExit, Op::LeS, IT_W, vIvAfter, vecLim), vChk, fHdr, 1);
      callH(f, vChk, getH(H_CHECK_DEADLINE), {kW(f, vChk, (i64)(uintptr_t)&rt)});
      br(f, vChk, vChunkHdr);
    } else {
      br(f, vExit, fHdr);
    }
  }

  auto emitScalarUnboxed = [&](Block* hdrB, Block* exitB, Block* bailOut, JSVal unswChosen) __attribute__((noinline, cold)) {
    Block* bodyB = f->newBlock(nullptr);
    Block* inHdr = hdrB;
    Block* inExit = exitB;
    Inst* inBn = bnI;
    if (emitDeadline) {
      Block *cPre = f->newBlock(nullptr), *cLatch = f->newBlock(nullptr), *cChk = f->newBlock(nullptr);
      inHdr = f->newBlock(nullptr);
      inExit = cLatch;
      Inst* iv0 = ldVal(f, hdrB, ivSlot, TC_LOCAL_W);
      condBr(f, hdrB, bin(f, hdrB, cmpOp, IT_W, iv0, bnI), cPre, exitB, 999);
      Inst* cRaw = binC(f, cPre, Op::Add, iv0, 65536);
      inBn = sel(f, cPre, bin(f, cPre, Op::LtS, IT_W, cRaw, bnI), cRaw, bnI, kValTy);
      br(f, cPre, inHdr);
      Inst* ivAfter = ldVal(f, cLatch, ivSlot, TC_LOCAL_W);
      condBr(f, cLatch, bin(f, cLatch, cmpOp, IT_W, ivAfter, bnI), cChk, exitB, 1);
      callH(f, cChk, getH(H_CHECK_DEADLINE), {kW(f, cChk, (i64)(uintptr_t)&rt)});
      br(f, cChk, hdrB);
    }
    Inst* iv = ldVal(f, inHdr, ivSlot, TC_LOCAL_W);
    condBr(f, inHdr, bin(f, inHdr, cmpOp, IT_W, iv, inBn), bodyB, inExit, 999);
    Block* curB = bodyB;
    Inst* ivfVal = nullptr;
    auto getIvf = [&]() -> Inst* {
      if (!ivfVal) {
        ivfVal = ld(f, bodyB, ivfSlot, IT_F64, 8, false, TC_LOCAL_F);
        if (curB != bodyB)  // its branch is there already
          std::swap(bodyB->insts.p[bodyB->insts.n - 1], bodyB->insts.p[bodyB->insts.n - 2]);
      }
      return ivfVal;
    };
    struct FItem {
      Inst* val = nullptr;
      Inst* intVal = nullptr;
      int taLoc = -1;
      int srcLoc = -1;
      IvExpr iv{};
      bool isConst = false;
      bool isIntConst = false;
      double cval = 0.0;
    };
    std::vector<FItem> fst;
    std::unordered_map<u32, IvExpr> bodyLocIv;
    auto asI = [&](const FItem& it) -> Inst* {
      if (it.intVal)
        return it.intVal;
      if (it.iv.valid)
        return evalIvAt(curB, it.iv, iv, true);
      if (it.isIntConst)
        return kVal(f, curB, (i64)it.cval);
      return fToI(f, curB, it.val ? it.val : kF(f, curB, it.cval));
    };
    auto asI32 = [&](const FItem& it) -> Inst* {
      return it.intVal || it.iv.valid || it.isIntConst ? asI(it) : fToI32(f, curB, it.val ? it.val : kF(f, curB, it.cval));
    };
    auto asF = [&](const FItem& it) -> Inst* {
      if (it.val)
        return it.val;
      if (it.intVal)
        return iToF(f, curB, it.intVal);
      if (it.iv.valid) {
        if (it.iv.isUnitPlain()) {
          Inst* vf = getIvf();
          return it.iv.off ? bin(f, curB, Op::FAdd, IT_F64, vf, kF(f, curB, (double)it.iv.off)) : vf;
        }
        return iToF(f, curB, evalIvAt(curB, it.iv, iv, true));
      }
      return kF(f, curB, it.cval);
    };
    auto isPureIntItem = [](const FItem& it) {
      return !it.val && (it.intVal != nullptr || it.iv.valid || it.isIntConst);
    };
    for (u32 pc = lp.bodyPc; pc < lp.stepPc; pc++) {
      const BcInst& in = code[pc];
      if (in.op == BcOp::PushNum) {
        double cv = jf->nums[in.imm];
        bool isIc = cv >= -2147483648.0 && cv <= 4294967295.0 && cv == (double)(i64)cv && !std::signbit(cv);
        fst.push_back(FItem{isIc ? nullptr : kF(f, curB, cv), nullptr, -1, -1, IvExpr{}, true, isIc, cv});
      } else if (in.op == BcOp::Pop) {
        fst.pop_back();
      } else if (in.op == BcOp::Dup) {
        fst.push_back(fst.back());
      } else if (in.op == BcOp::LoadGlobal) {
        fst.push_back(FItem{});  // placeholder for CallVal callee
      } else if (in.op == BcOp::LoadLocal) {
        u32 eff = taAlias.count(in.imm) ? taAlias[in.imm] : in.imm;
        if (eff == lp.ivLocal)
          fst.push_back(FItem{nullptr, nullptr, -1, (int)eff, IvExpr{true, 1, -1, 0, 0}, false, false, 0.0});
        else if (taKind.count(eff))
          fst.push_back(FItem{nullptr, nullptr, (int)eff, (int)eff, IvExpr{}, false, false, 0.0});
        else if (localCalleeGuards.count(eff) || (int)eff == unswitchLoc)
          fst.push_back(FItem{nullptr, nullptr, -1, (int)eff, IvExpr{}, false, false, 0.0});
        else if (intSlots.count(eff))
          fst.push_back(FItem{nullptr, ldVal(f, curB, intSlots[eff], TC_LOCAL_W), -1, (int)eff,
                              bodyLocIv.count(eff) ? bodyLocIv[eff] : IvExpr{}, false, false, 0.0});
        else if (!numSlots.count(eff))  // only copied to an alias
          fst.push_back(FItem{nullptr, nullptr, -1, (int)eff, IvExpr{}, false, false, 0.0});
        else {
          IvExpr lv = bodyLocIv.count(eff) ? bodyLocIv[eff] : IvExpr{};
          fst.push_back(FItem{ld(f, curB, numSlots[eff], IT_F64, 8, false, TC_LOCAL_F), nullptr, -1, (int)eff, lv, false, false, 0.0});
        }
      } else if (in.op == BcOp::StoreLocal) {
        if (taAlias.count(in.imm))
          continue;
        IvExpr rhsIv = (fst.back().iv.valid && !isIn[in.imm]) ? fst.back().iv : IvExpr{};
        if (rhsIv.valid)
          bodyLocIv[in.imm] = rhsIv;
        else
          bodyLocIv.erase(in.imm);
        if (intSlots.count(in.imm)) {
          Inst* vi = asI(fst.back());
          stVal(f, curB, intSlots[in.imm], vi, TC_LOCAL_W);
          fst.back() = FItem{nullptr, vi, -1, (int)in.imm, rhsIv, false, false, 0.0};
        } else {
          Inst* vf = asF(fst.back());
          st(f, curB, numSlots[in.imm], vf, 8, TC_LOCAL_F);
          fst.back() = FItem{vf, nullptr, -1, (int)in.imm, rhsIv, false, false, 0.0};
        }
      } else if (in.op == BcOp::BinOp) {
        FItem b = fst.back();
        fst.pop_back();
        FItem a = fst.back();
        bool aCanInv = a.srcLoc >= 0 && invIntVals.count((u32)a.srcLoc) != 0;
        bool bCanInv = b.srcLoc >= 0 && invIntVals.count((u32)b.srcLoc) != 0;
        IvExpr resIv = foldIvBinOp(in.imm, a.iv, a.isConst, a.cval, a.srcLoc, aCanInv, b.iv, b.isConst, b.cval, b.srcLoc, bCanInv);
        if (resIv.valid)
          fst.back() = FItem{nullptr, nullptr, -1, -1, resIv, false, false, 0.0};
        else if (in.imm >= B_OR && in.imm <= B_USHR)
          fst.back() = FItem{nullptr, emitBitwiseInt(f, curB, in.imm, asI32(a), asI32(b)), -1, -1, IvExpr{}, false, false, 0.0};
        else if ((in.imm == B_ADD || in.imm == B_SUB) && isPureIntItem(a) && isPureIntItem(b))
          fst.back() = FItem{nullptr, bin(f, curB, in.imm == B_ADD ? Op::Add : Op::Sub, kValTy, asI(a), asI(b)), -1, -1, IvExpr{}, false, false, 0.0};
        else
          fst.back() = FItem{emitBinF64(f, curB, in.imm, asF(a), asF(b)), nullptr, -1, -1, IvExpr{}, false, false, 0.0};
      } else if (in.op == BcOp::UnOp) {
        if (in.imm == U_BNOT) {
          fst.back() = FItem{nullptr, sext64(f, curB, ext32(f, curB, Op::SExt, un(f, curB, Op::Not, IT_W, truncW(f, curB, asI32(fst.back()))))), -1, -1, IvExpr{}, false, false, 0.0};
        } else if (isUnPos(in.imm)) {
          // keep as-is
        } else {
          fst.back() = FItem{un(f, curB, Op::FNeg, IT_F64, asF(fst.back())), nullptr, -1, -1, IvExpr{}, false, false, 0.0};
        }
      } else if (in.op == BcOp::Math) {
        if (in.imm == M_CLZ32) {
          Inst* c = un(f, curB, Op::Clz, IT_W, ext32(f, curB, Op::ZExt, truncW(f, curB, asI32(fst.back()))));
          c->imm = 32;
          fst.back() = FItem{nullptr, zext64(f, curB, c), -1, -1, IvExpr{}, false, false, 0.0};
        } else if (in.imm == M_IMUL) {
          FItem b = fst.back();
          fst.pop_back();
          fst.back() = FItem{nullptr, sext64(f, curB, ext32(f, curB, Op::SExt, bin(f, curB, Op::Mul, IT_W, truncW(f, curB, asI32(fst.back())), truncW(f, curB, asI32(b))))), -1, -1, IvExpr{}, false, false, 0.0};
        } else if (in.imm <= M_CLZ32) {
          fst.back() = FItem{emitMathOp(f, curB, in.imm, IT_F64, asF(fst.back())), nullptr, -1, -1, IvExpr{}, false, false, 0.0};
        } else {
          Inst* b = asF(fst.back());
          fst.pop_back();
          fst.back() = FItem{emitMathOp(f, curB, in.imm, IT_F64, asF(fst.back()), b), nullptr, -1, -1, IvExpr{}, false, false, 0.0};
        }
      } else if (in.op == BcOp::CallVal) {
        u32 argc = in.aux;
        int cloc = callCalleeLoc[pc];
        JSVal tgt = (cloc >= 0 && cloc == unswitchLoc) ? unswChosen : jitUse(jf)->callICs[in.imm].targets[0];
        JSClosure* tcl = asPtr<JSClosure>(tgt);
        std::vector<Inst*> ca;
        for (u32 k = 0; k < argc; k++)
          ca.push_back(asF(fst[fst.size() - argc + k]));
        Inst* res = nullptr;
        if (tcl->proto) {
          res = f->emitEnd(curB, Op::Call, IT_F64);
          res->imm = numFuncs.at(tcl->proto);
          res->vol = true;
          for (Inst* a : ca)
            addArg(res, a);
        } else {
          u8 mn = classifyMathNat(tcl->native, argc);
          res = emitMathNatCall(f, curB, mn, ca[0], argc > 1 ? ca[1] : nullptr);
        }
        fst.resize(fst.size() - argc);
        fst.back() = FItem{res, nullptr, -1, -1, IvExpr{}, false, false, 0.0};
      } else if (in.op == BcOp::GetElem || in.op == BcOp::SetElem) {
        bool isSet = in.op == BcOp::SetElem;
        FItem valItem;
        if (isSet) {
          valItem = fst.back();
          fst.pop_back();
        }
        FItem idxItem = fst.back();
        fst.pop_back();
        u32 al = (u32)fst.back().taLoc, k = taKind[al];
        Inst* effIv = nullptr;
        if (idxItem.iv.valid) {
          effIv = evalIvAt(curB, idxItem.iv, iv, true);
        } else {
          effIv = asI(idxItem);
          Block* okB = f->newBlock(nullptr);
          condBr(f, curB, bin(f, curB, Op::LtU, IT_W, effIv, taLen[al]), okB, bailOut, 999);
          curB = okB;
        }
        Inst* addr = emitTaAddr(f, curB, taData[al], effIv, k);
        if (isSet) {
          if (k == TA_F64 || k == TA_F32) {
            Inst* vf = asF(valItem);
            emitTaStore(f, curB, k, addr, vf);
            fst.back() = FItem{vf, nullptr, -1, -1, IvExpr{}, false, false, 0.0};
          } else {
            Inst* vi = (k == TA_U8 && valItem.isConst) ? kVal(f, curB, (i32)valItem.cval & 0xff) : asI32(valItem);
            emitTaStore(f, curB, k, addr, vi);
            fst.back() = FItem{nullptr, vi, -1, -1, IvExpr{}, k == TA_U8 && valItem.isConst, k == TA_U8 && valItem.isIntConst, valItem.cval};
          }
        } else if (k == TA_F64 || k == TA_F32) {
          fst.back() = FItem{emitTaLoad(f, curB, k, addr, false), nullptr, -1, -1, IvExpr{}, false, false, 0.0};
        } else {
          fst.back() = FItem{nullptr, emitTaLoad(f, curB, k, addr, true), -1, -1, IvExpr{}, false, false, 0.0};
        }
      }
    }
    stVal(f, curB, ivSlot, bin(f, curB, Op::Add, kValTy, iv, stI), TC_LOCAL_W);
    if (ivfVal)
      st(f, curB, ivfSlot, bin(f, curB, Op::FAdd, IT_F64, ivfVal, stF), 8, TC_LOCAL_F);
    br(f, curB, inHdr);
  };

  if (unswitchLoc >= 0) {
    // Unswitch loop in preheader: 1 guard outside the loop selects direct-call inner loop!
    Block *uChk1 = f->newBlock(nullptr), *uHdr1 = f->newBlock(nullptr);
    Inst* fv = ldVal(f, cur, localPtrs[(u32)unswitchLoc], TC_LOCAL_W);
    condBr(f, cur, bin(f, cur, Op::Eq, IT_W, fv, kVal(f, cur, (i64)unswitchTgt[0])), fHdr, uChk1, 500);
    condBr(f, uChk1, bin(f, uChk1, Op::Eq, IT_W, fv, kVal(f, uChk1, (i64)unswitchTgt[1])), uHdr1, genHdr, 999);
    emitScalarUnboxed(fHdr, fExit, bailB, unswitchTgt[0]);
    emitScalarUnboxed(uHdr1, fExit, bailB, unswitchTgt[1]);
  } else {
    if (!canVecF64)
      br(f, cur, fHdr);
    emitScalarUnboxed(fHdr, fExit, bailB, JS_UNDEF);
  }
  auto emitWb = [&](Block* blk, Block* target) {
    storeBackLocalInt(f, blk, lp.ivLocal, ldVal(f, blk, ivSlot, TC_LOCAL_W), localPtrs, numLoc, intLoc);
    for (u32 loc : written)
      if (intSlots.count(loc))
        storeBackLocalInt(f, blk, loc, ldVal(f, blk, intSlots[loc], TC_LOCAL_W), localPtrs, numLoc, intLoc);
      else
        storeBackLocalF64(f, blk, loc, ld(f, blk, numSlots[loc], IT_F64, 8, false, TC_LOCAL_F), localPtrs, numLoc, intLoc);
    br(f, blk, target);
  };
  emitWb(fExit, endBlk);
  if (bailB)
    emitWb(bailB, genHdr);
  return true;
}

// Hoisted-bounds unboxed `for (const x of arr/typedArray)` loop JIT!
// Eliminates iterator/len checks & per-element boxing;
[[gnu::cold]] bool JitLower::tryEmitForOfFastLoop(const JSProto* jf, IRFunc* f, const ForLoopHint& lp, Block* pre, Block* genHdr, Block* endBlk,
                                        const std::vector<Inst*>& localPtrs, const std::vector<bool>& numLoc,
                                        const std::vector<u8>& intLoc, const std::vector<u8>& taLoc,
                                        const std::vector<Inst*>& taDataSlots, const std::vector<Inst*>& taLenSlots,
                                        bool& guessedKind) {
  guessedKind = false;
  if (!lp.isForOf || lp.iterLocal == UINT32_MAX || lp.elemLocal == UINT32_MAX || lp.boundLocal == UINT32_MAX)
    return false;
  const auto& code = jf->code;
  // Find the GetElem IC in the for..of header to specialize for JSArray vs TypedArray
  u32 obsKind = IC_UNINIT;
  for (u32 pc = lp.headerPc; pc < lp.bodyPc; pc++)
    if (code[pc].op == BcOp::GetElem) {
      obsKind = jf->elemICs[code[pc].imm].kind;
      break;
    }
  u8 th = lp.iterLocal < taLoc.size() ? (taLoc[lp.iterLocal] & 0x7f) : 0x7f;
  if (th <= TA_I8)
    obsKind = th;
  if (obsKind == IC_UNINIT) {
    obsKind = EK_ARR;
    guessedKind = true;
  }
  if (obsKind != EK_ARR && obsKind > TA_I8)
    return false;

  std::vector<u32> liveIn, written;
  std::vector<bool> wrBefore(jf->nlocals), isIn(jf->nlocals), isWr(jf->nlocals);
  auto noteIn = [&](int loc) {
    if (loc >= 0 && (u32)loc != lp.elemLocal && (u32)loc != lp.ivLocal && (u32)loc != lp.boundLocal &&
        (u32)loc != lp.iterLocal && !wrBefore[(u32)loc] && !isIn[(u32)loc]) {
      isIn[(u32)loc] = true;
      liveIn.push_back((u32)loc);
    }
  };
  std::vector<int> sim;
  for (u32 pc = lp.bodyPc; pc < lp.stepPc; pc++) {
    const BcInst& in = code[pc];
    if (in.op == BcOp::PushNum) {
      sim.push_back(-1);
    } else if (in.op == BcOp::Pop && !sim.empty()) {
      sim.pop_back();
    } else if (in.op == BcOp::Dup && !sim.empty()) {
      sim.push_back(sim.back());
    } else if (in.op == BcOp::LoadLocal) {
      if (in.imm == lp.iterLocal || in.imm == lp.ivLocal || in.imm == lp.boundLocal)
        return false;
      sim.push_back((int)in.imm);
    } else if (in.op == BcOp::StoreLocal && !sim.empty() && in.imm != lp.elemLocal &&
               in.imm != lp.iterLocal && in.imm != lp.ivLocal && in.imm != lp.boundLocal) {
      noteIn(sim.back());
      sim.back() = (int)in.imm;
      wrBefore[in.imm] = true;
      if (!isWr[in.imm]) {
        isWr[in.imm] = true;
        written.push_back(in.imm);
      }
    } else if ((in.op == BcOp::BinOp && in.imm <= B_USHR && in.imm != B_MOD && in.imm != B_POW) ||
               (in.op == BcOp::Math && in.imm >= M_MIN)) {
      if (sim.size() < 2)
        return false;
      noteIn(sim.back());
      sim.pop_back();
      noteIn(sim.back());
      sim.back() = -1;
    } else if ((in.op == BcOp::UnOp && (in.imm == U_NEG || isUnPos(in.imm) || in.imm == U_BNOT)) ||
               (in.op == BcOp::Math && in.imm <= M_CLZ32)) {
      if (sim.empty())
        return false;
      noteIn(sim.back());
      sim.back() = -1;
    } else {
      return false;
    }
  }
  if (!sim.empty())
    return false;

  Block* cur = pre;
  Inst *ivI = nullptr, *bnI = nullptr;
  if (!guardCountedIvBound(f, cur, genHdr, lp, localPtrs, numLoc, intLoc, true, ivI, bnI))
    return false;
  // Guard len >= 0 (indexed container, not lazy iterator protocol!)
  emitGuard(f, cur, genHdr, bin(f, cur, Op::LeS, IT_W, kVal(f, cur, 0), bnI));
  Block* checkB = f->newBlock(nullptr);
  condBr(f, cur, bin(f, cur, Op::LtS, IT_W, ivI, bnI), checkB, endBlk, 999);
  cur = checkB;

  Inst* iterV = ldVal(f, cur, localPtrs[lp.iterLocal], TC_LOCAL_W);
  Inst *dp = nullptr, *contLen = nullptr;
  if (obsKind == EK_ARR) {
    emitGuard(f, cur, genHdr, tagEq(f, cur, iterV, TAG_ARR));
    Inst* ap = ptrOf(f, cur, iterV);
    contLen = zext64(f, cur, ldOff(f, cur, ap, (i64)offsetof(JSArray, len), IT_W, 4, false, TC_ARR_HDR));
    emitGuard(f, cur, genHdr, bin(f, cur, Op::LeS, IT_W, bnI, contLen));
    dp = ldPtr(f, cur, ap, TC_ARR_HDR);
  } else if (taDataSlots[lp.iterLocal] && (taLoc[lp.iterLocal] & 0x80) && (taLoc[lp.iterLocal] & 0x7f) == obsKind) {
    contLen = zext64(f, cur, ldPtr(f, cur, taLenSlots[lp.iterLocal], TC_LOCAL_W));
    emitGuard(f, cur, genHdr, bin(f, cur, Op::LeS, IT_W, bnI, contLen));
    dp = ldPtr(f, cur, taDataSlots[lp.iterLocal], TC_LOCAL_W);
  } else {
    emitGuard(f, cur, genHdr, tagEq(f, cur, iterV, TAG_TYPED));
    Inst* tp = ptrOf(f, cur, iterV);
    emitGuard(f, cur, genHdr, bin(f, cur, Op::Eq, IT_W, ld(f, cur, tp, IT_W, 4, false, TC_RO), kW(f, cur, obsKind)));
    contLen = zext64(f, cur, ldOff(f, cur, tp, (i64)offsetof(JSTypedArray, len), IT_W, 4, false, TC_RO));
    emitGuard(f, cur, genHdr, bin(f, cur, Op::LeS, IT_W, bnI, contLen));
    dp = ldOffPtr(f, cur, tp, (i64)offsetof(JSTypedArray, data), TC_RO);
  }

  Inst* ivSlot = mkEntrySlot(f);
  std::unordered_map<u32, Inst*> numSlots, intSlots;
  for (u32 loc : liveIn)
    if (intLoc[loc] == IL_EXACT)
      intSlots[loc] = mkEntrySlot(f);
    else
      numSlots[loc] = mkEntrySlot(f);
  for (u32 loc : written)
    if (!numSlots.count(loc) && !intSlots.count(loc)) {
      if (intLoc[loc] == IL_EXACT)
        intSlots[loc] = mkEntrySlot(f);
      else
        numSlots[loc] = mkEntrySlot(f);
    }
  for (u32 loc : liveIn)
    if (intSlots.count(loc)) {
      stVal(f, cur, intSlots[loc], ldVal(f, cur, localPtrs[loc], TC_LOCAL_W), TC_LOCAL_W);
    } else {
      Inst* lv = loadLocalF64Guarded(f, cur, genHdr, loc, localPtrs, numLoc, intLoc);
      st(f, cur, numSlots[loc], lv, 8, TC_LOCAL_F);
    }
  stVal(f, cur, ivSlot, ivI, TC_LOCAL_W);

  Block *fHdr = f->newBlock(nullptr), *fBody = f->newBlock(nullptr), *fExit = f->newBlock(nullptr);
  Block* bailB = (obsKind == EK_ARR) ? f->newBlock(nullptr) : nullptr;

  br(f, cur, fHdr);

  Block* forOfInHdr = fHdr;
  Block* forOfInExit = fExit;
  Inst* forOfInBn = bnI;
  if (emitDeadline) {
    Block *cPre = f->newBlock(nullptr), *cLatch = f->newBlock(nullptr), *cChk = f->newBlock(nullptr);
    forOfInHdr = f->newBlock(nullptr);
    forOfInExit = cLatch;
    Inst* iv0 = ldVal(f, fHdr, ivSlot, TC_LOCAL_W);
    condBr(f, fHdr, bin(f, fHdr, Op::LtS, IT_W, iv0, bnI), cPre, fExit, 999);
    Inst* cRaw = binC(f, cPre, Op::Add, iv0, 65536);
    forOfInBn = sel(f, cPre, bin(f, cPre, Op::LtS, IT_W, cRaw, bnI), cRaw, bnI, kValTy);
    br(f, cPre, forOfInHdr);
    Inst* ivAfter = ldVal(f, cLatch, ivSlot, TC_LOCAL_W);
    condBr(f, cLatch, bin(f, cLatch, Op::LtS, IT_W, ivAfter, bnI), cChk, fExit, 1);
    callH(f, cChk, getH(H_CHECK_DEADLINE), {kW(f, cChk, (i64)(uintptr_t)&rt)});
    br(f, cChk, fHdr);
  }
  Inst* iv = ldVal(f, forOfInHdr, ivSlot, TC_LOCAL_W);
  condBr(f, forOfInHdr, bin(f, forOfInHdr, Op::LtS, IT_W, iv, forOfInBn), fBody, forOfInExit, 999);
  Block* curB = fBody;
  Inst *elemF = nullptr, *elemI = nullptr;
  if (obsKind == EK_ARR) {
    Inst* raw = ldVal(f, curB, elemPtr(f, curB, dp, iv, 3), TC_ARR_DATA);
    Block* okB = f->newBlock(nullptr);
    condBr(f, curB, isNumIR(f, curB, raw), okB, bailB, 999);
    curB = okB;
    elemF = bitcastF(f, curB, raw);
  } else {
    Inst* addr = emitTaAddr(f, curB, dp, iv, obsKind);
    if (obsKind == TA_F64 || obsKind == TA_F32)
      elemF = emitTaLoad(f, curB, obsKind, addr, false);
    else
      elemI = emitTaLoad(f, curB, obsKind, addr, true);
  }
  struct OfItem {
    Inst* vf = nullptr;
    Inst* vi = nullptr;
    bool isIntC = false;
    double cv = 0.0;
  };
  std::vector<OfItem> fst;
  auto asI = [&](const OfItem& it) -> Inst* {
    if (it.vi)
      return it.vi;
    if (it.isIntC)
      return kVal(f, curB, (i64)it.cv);
    return fToI(f, curB, it.vf ? it.vf : kF(f, curB, it.cv));
  };
  auto asI32 = [&](const OfItem& it) -> Inst* { return it.vi || it.isIntC ? asI(it) : fToI32(f, curB, it.vf ? it.vf : kF(f, curB, it.cv)); };
  auto asF = [&](const OfItem& it) -> Inst* {
    if (it.vf)
      return it.vf;
    if (it.vi)
      return iToF(f, curB, it.vi);
    return kF(f, curB, it.cv);
  };
  for (u32 pc = lp.bodyPc; pc < lp.stepPc; pc++) {
    const BcInst& in = code[pc];
    if (in.op == BcOp::PushNum) {
      double cv = jf->nums[in.imm];
      bool isIc = cv >= -2147483648.0 && cv <= 4294967295.0 && cv == (double)(i64)cv && !std::signbit(cv);
      fst.push_back(OfItem{isIc ? nullptr : kF(f, curB, cv), nullptr, isIc, cv});
    } else if (in.op == BcOp::Pop) {
      fst.pop_back();
    } else if (in.op == BcOp::Dup) {
      fst.push_back(fst.back());
    } else if (in.op == BcOp::LoadLocal) {
      if (in.imm == lp.elemLocal)
        fst.push_back(OfItem{elemF, elemI, false, 0.0});
      else if (intSlots.count(in.imm))
        fst.push_back(OfItem{nullptr, ldVal(f, curB, intSlots[in.imm], TC_LOCAL_W), false, 0.0});
      else
        fst.push_back(OfItem{ld(f, curB, numSlots[in.imm], IT_F64, 8, false, TC_LOCAL_F), nullptr, false, 0.0});
    } else if (in.op == BcOp::StoreLocal) {
      if (intSlots.count(in.imm)) {
        Inst* vi = asI(fst.back());
        stVal(f, curB, intSlots[in.imm], vi, TC_LOCAL_W);
        fst.back() = OfItem{nullptr, vi, false, 0.0};
      } else {
        Inst* vf = asF(fst.back());
        st(f, curB, numSlots[in.imm], vf, 8, TC_LOCAL_F);
        fst.back() = OfItem{vf, nullptr, false, 0.0};
      }
    } else if (in.op == BcOp::BinOp) {
      OfItem b = fst.back();
      fst.pop_back();
      OfItem a = fst.back();
      if (in.imm >= B_OR && in.imm <= B_USHR)
        fst.back() = OfItem{nullptr, emitBitwiseInt(f, curB, in.imm, asI32(a), asI32(b)), false, 0.0};
      else if ((in.imm == B_ADD || in.imm == B_SUB) && !a.vf && !b.vf && (a.vi || a.isIntC) && (b.vi || b.isIntC))
        fst.back() = OfItem{nullptr, bin(f, curB, in.imm == B_ADD ? Op::Add : Op::Sub, kValTy, asI(a), asI(b)), false, 0.0};
      else
        fst.back() = OfItem{emitBinF64(f, curB, in.imm, asF(a), asF(b)), nullptr, false, 0.0};
    } else if (in.op == BcOp::UnOp) {
      if (in.imm == U_BNOT)
        fst.back() = OfItem{nullptr, sext64(f, curB, ext32(f, curB, Op::SExt, un(f, curB, Op::Not, IT_W, truncW(f, curB, asI32(fst.back()))))), false, 0.0};
      else if (in.imm == U_NEG)
        fst.back() = OfItem{un(f, curB, Op::FNeg, IT_F64, asF(fst.back())), nullptr, false, 0.0};
    } else if (in.op == BcOp::Math) {
      if (in.imm == M_CLZ32) {
        Inst* c = un(f, curB, Op::Clz, IT_W, ext32(f, curB, Op::ZExt, truncW(f, curB, asI32(fst.back()))));
        c->imm = 32;
        fst.back() = OfItem{nullptr, zext64(f, curB, c), false, 0.0};
      } else if (in.imm == M_IMUL) {
        OfItem b = fst.back();
        fst.pop_back();
        fst.back() = OfItem{nullptr, sext64(f, curB, ext32(f, curB, Op::SExt, bin(f, curB, Op::Mul, IT_W, truncW(f, curB, asI32(fst.back())), truncW(f, curB, asI32(b))))), false, 0.0};
      } else if (in.imm <= M_CLZ32) {
        fst.back() = OfItem{emitMathOp(f, curB, in.imm, IT_F64, asF(fst.back())), nullptr, false, 0.0};
      } else {
        Inst* b = asF(fst.back());
        fst.pop_back();
        fst.back() = OfItem{emitMathOp(f, curB, in.imm, IT_F64, asF(fst.back()), b), nullptr, false, 0.0};
      }
    }
  }
  stVal(f, curB, ivSlot, bin(f, curB, Op::Add, kValTy, iv, kVal(f, curB, 1)), TC_LOCAL_W);
  br(f, curB, forOfInHdr);
  auto emitWb = [&](Block* blk, Block* target) {
    storeBackLocalInt(f, blk, lp.ivLocal, ldVal(f, blk, ivSlot, TC_LOCAL_W), localPtrs, numLoc, intLoc);
    for (u32 loc : written)
      if (intSlots.count(loc))
        storeBackLocalInt(f, blk, loc, ldVal(f, blk, intSlots[loc], TC_LOCAL_W), localPtrs, numLoc, intLoc);
      else
        storeBackLocalF64(f, blk, loc, ld(f, blk, numSlots[loc], IT_F64, 8, false, TC_LOCAL_F), localPtrs, numLoc, intLoc);
    br(f, blk, target);
  };
  emitWb(fExit, endBlk);
  if (bailB)
    emitWb(bailB, genHdr);
  return true;
}

// General outer-loop lockstep IT_VF64 SPMD vectorizer (8-wide AVX-512 / 4-wide AVX2):
// Vectorizes counted unit-stride outer `for` loops whose body contains a bounded pure-FP inner
// early-exit loop (no memory writes/calls in the inner loop — e.g. escape-time fractals,
// ray-marching, iterative root-finding), running `lanes` outer iterations in lockstep with
// VAll early exit once all lanes escape, followed by a lane-by-lane scalar epilogue and
// scalar remainder loop for trailing iterations!
[[gnu::cold]] bool JitLower::tryEmitLockstepSpmdLoop(const JSProto* jf, IRFunc* f, const ForLoopHint& lp, Block* pre, Block* genHdr,
                                           Block* endBlk, const std::vector<Inst*>& localPtrs,
                                           const std::vector<bool>& numLoc, const std::vector<u8>& intLoc) {
  u32 vecLanes = vmSimdF64Lanes(T, VC_FLOAT | VC_LOGIC | VC_CMP | VC_LT);
  if (vecLanes < 2 || lp.stepLocal != UINT32_MAX || lp.stepConst != 1)
    return false;
  const auto& code = jf->code;

  // Locate a bounded unit-stride inner ForLoopHint strictly inside [lp.bodyPc, lp.stepPc)
  const ForLoopHint* inLp = nullptr;
  for (const auto& cand : jf->loops) {
    if (cand.headerPc > lp.bodyPc && cand.endPc <= lp.stepPc &&
        cand.boundLocal == UINT32_MAX && cand.boundConst > 0 &&
        (double)(i64)cand.boundConst == cand.boundConst &&
        cand.stepLocal == UINT32_MAX && cand.stepConst == 1) {
      if (inLp)
        return false;  // single inner loop only
      inLp = &cand;
    }
  }
  if (!inLp || inLp->ivLocal == lp.ivLocal || inLp->ivLocal == lp.boundLocal ||
      (emitDeadline && inLp->boundConst > 65536.0))
    return false;

  // 1. Validate Segment 1 (pre-inner setup: [lp.bodyPc, inLp->headerPc)):
  //    pure FP ops + flag initialization (`flagLoc = false/true`) + `inLp->ivLocal = 0`!
  u32 flagLoc = UINT32_MAX;
  JSVal initFlagVal = JS_FALSE, setFlagVal = JS_TRUE;
  std::unordered_set<u32> innerFpLocs, invFpLocs;
  std::vector<int> sim;
  for (u32 pc = lp.bodyPc; pc < inLp->headerPc; pc++) {
    const BcInst& bi = code[pc];
    if (bi.op == BcOp::PushNum) {
      sim.push_back(0);
    } else if (bi.op == BcOp::PushVal) {
      JSVal v = jf->vals[bi.imm];
      if (v != JS_FALSE && v != JS_TRUE)
        return false;
      if (pc + 2 < inLp->headerPc && code[pc + 1].op == BcOp::StoreLocal && code[pc + 2].op == BcOp::Pop && flagLoc == UINT32_MAX) {
        flagLoc = code[pc + 1].imm;
        initFlagVal = v;
        setFlagVal = (v == JS_FALSE) ? JS_TRUE : JS_FALSE;
        pc += 2;
        continue;
      }
      return false;
    } else if (bi.op == BcOp::Pop && !sim.empty()) {
      sim.pop_back();
    } else if (bi.op == BcOp::Dup && !sim.empty()) {
      sim.push_back(sim.back());
    } else if (bi.op == BcOp::LoadLocal) {
      if (bi.imm == flagLoc || bi.imm == inLp->ivLocal)
        return false;
      if (bi.imm != lp.ivLocal && !innerFpLocs.count(bi.imm))
        invFpLocs.insert(bi.imm);
      sim.push_back(0);
    } else if (bi.op == BcOp::StoreLocal && !sim.empty()) {
      if (bi.imm == lp.ivLocal || bi.imm == lp.boundLocal || bi.imm == flagLoc || invFpLocs.count(bi.imm))
        return false;
      if (bi.imm == inLp->ivLocal) {
        if (pc == lp.bodyPc || code[pc - 1].op != BcOp::PushNum || jf->nums[code[pc - 1].imm] != 0.0)
          return false;
      } else {
        innerFpLocs.insert(bi.imm);
      }
    } else if (bi.op == BcOp::BinOp && bi.imm <= B_DIV && sim.size() >= 2) {
      sim.pop_back();
    } else if (bi.op == BcOp::UnOp && (bi.imm == U_NEG || isUnPos(bi.imm)) && !sim.empty()) {
    } else if (bi.op == BcOp::Math && bi.imm <= M_MAX && bi.imm != M_FROUND && bi.imm != M_CLZ32 && bi.imm != M_IMUL) {
      if (bi.imm >= M_MIN) {
        if (sim.size() < 2)
          return false;
        sim.pop_back();
      }
      if (sim.empty())
        return false;
    } else {
      return false;
    }
  }
  if (!sim.empty() || flagLoc == UINT32_MAX)
    return false;

  // 2. Validate Segment 2 (inner early-exit body: [inLp->bodyPc, inLp->stepPc)):
  if (inLp->stepPc < inLp->bodyPc + 6)
    return false;
  u32 condBrPc = inLp->stepPc - 5;
  if (code[condBrPc].op != BcOp::JmpFalse || code[condBrPc].imm != inLp->stepPc ||
      code[condBrPc + 1].op != BcOp::PushVal || jf->vals[code[condBrPc + 1].imm] != setFlagVal ||
      code[condBrPc + 2].op != BcOp::StoreLocal || code[condBrPc + 2].imm != flagLoc ||
      code[condBrPc + 3].op != BcOp::Pop ||
      code[condBrPc + 4].op != BcOp::Jmp || code[condBrPc + 4].imm != inLp->endPc ||
      code[condBrPc - 1].op != BcOp::BinOp ||
      code[condBrPc - 1].imm < B_LT || code[condBrPc - 1].imm > B_GE)
    return false;
  u32 exitCmpSub = code[condBrPc - 1].imm;
  sim.clear();
  for (u32 pc = inLp->bodyPc; pc < condBrPc - 1; pc++) {
    const BcInst& bi = code[pc];
    if (bi.op == BcOp::PushNum) {
      sim.push_back(0);
    } else if (bi.op == BcOp::Pop && !sim.empty()) {
      sim.pop_back();
    } else if (bi.op == BcOp::Dup && !sim.empty()) {
      sim.push_back(sim.back());
    } else if (bi.op == BcOp::LoadLocal) {
      if (bi.imm == flagLoc || bi.imm == inLp->ivLocal)
        return false;
      if (bi.imm != lp.ivLocal && !innerFpLocs.count(bi.imm))
        invFpLocs.insert(bi.imm);
      sim.push_back(0);
    } else if (bi.op == BcOp::StoreLocal && !sim.empty()) {
      if (bi.imm == lp.ivLocal || bi.imm == lp.boundLocal || bi.imm == flagLoc || bi.imm == inLp->ivLocal || invFpLocs.count(bi.imm))
        return false;
      innerFpLocs.insert(bi.imm);
    } else if (bi.op == BcOp::BinOp && bi.imm <= B_DIV && sim.size() >= 2) {
      sim.pop_back();
    } else if (bi.op == BcOp::UnOp && (bi.imm == U_NEG || isUnPos(bi.imm)) && !sim.empty()) {
    } else if (bi.op == BcOp::Math && bi.imm <= M_MAX && bi.imm != M_FROUND && bi.imm != M_CLZ32 && bi.imm != M_IMUL) {
      if (bi.imm >= M_MIN) {
        if (sim.size() < 2)
          return false;
        sim.pop_back();
      }
      if (sim.empty())
        return false;
    } else {
      return false;
    }
  }
  if (sim.size() != 2)
    return false;

  // 3. Validate Segment 3 (post-inner scalar epilogue: [inLp->endPc, lp.stepPc)):
  u32 epBeg = inLp->endPc, epEnd = lp.stepPc;
  bool epReadsIv = false;
  std::vector<bool> epLeader(epEnd - epBeg + 1, false);
  epLeader[0] = true;
  epLeader[epEnd - epBeg] = true;
  for (u32 pc = epBeg; pc < epEnd; pc++) {
    const BcInst& bi = code[pc];
    if (bi.op == BcOp::PushNum || bi.op == BcOp::PushVal || bi.op == BcOp::Pop || bi.op == BcOp::Dup)
      continue;
    if (bi.op == BcOp::LoadLocal) {
      if (innerFpLocs.count(bi.imm) || bi.imm == inLp->ivLocal)
        return false;
      if (bi.imm == lp.ivLocal)
        epReadsIv = true;
      continue;
    }
    if (bi.op == BcOp::StoreLocal) {
      if (bi.imm == lp.ivLocal || bi.imm == lp.boundLocal || invFpLocs.count(bi.imm) || innerFpLocs.count(bi.imm))
        return false;
      if (intLoc[bi.imm] == IL_NONE && !numLoc[bi.imm] && bi.imm != flagLoc)
        return false;
      continue;
    }
    if (bi.op == BcOp::BinOp && bi.imm <= B_GE && bi.imm != B_POW)
      continue;
    if (bi.op == BcOp::UnOp && (bi.imm == U_NOT || bi.imm == U_NEG || isUnPos(bi.imm) || bi.imm == U_BNOT))
      continue;
    if (bi.op == BcOp::Jmp || bi.op == BcOp::JmpFalse || bi.op == BcOp::JmpTrue) {
      if (bi.imm < epBeg || bi.imm > epEnd)
        return false;
      epLeader[bi.imm - epBeg] = true;
      if (pc + 1 <= epEnd)
        epLeader[pc + 1 - epBeg] = true;
      continue;
    }
    return false;
  }

  for (u32 pc = epBeg; pc < epEnd; pc++) {
    const BcInst& bi = code[pc];
    if (bi.op == BcOp::LoadLocal && bi.imm != flagLoc && bi.imm != lp.ivLocal &&
        intLoc[bi.imm] == IL_NONE && !numLoc[bi.imm])
      return false;
  }

  // Preheader guards (fallback to genHdr on any unexpected type/bounds)
  Block* cur = pre;
  Inst *ivI = nullptr, *ivF = nullptr, *bnI = nullptr;
  if (!guardCountedIvBound(f, cur, genHdr, lp, localPtrs, numLoc, intLoc, true, ivI, bnI, &ivF))
    return false;

  u32 totalLanes = vecLanes * 2;
  Inst* ivSlot = mkEntrySlot(f);
  Inst* laneSlot = mkEntrySlot(f);
  Inst* escBufSlot = mkEntrySlot(f, totalLanes * 8, 64);
  std::vector<u32> kPhiLocs;
  {
    std::unordered_set<u32> kWr, kRdBeforeWr;
    for (u32 pc = inLp->bodyPc; pc < condBrPc - 1; pc++) {
      const BcInst& bi = code[pc];
      if (bi.op == BcOp::LoadLocal && innerFpLocs.count(bi.imm) && !kWr.count(bi.imm))
        kRdBeforeWr.insert(bi.imm);
      else if (bi.op == BcOp::StoreLocal && innerFpLocs.count(bi.imm))
        kWr.insert(bi.imm);
    }
    for (u32 loc : innerFpLocs)
      if (kWr.count(loc) && kRdBeforeWr.count(loc))
        kPhiLocs.push_back(loc);
  }

  std::unordered_map<u32, Inst*> vInv;
  for (u32 loc : invFpLocs)
    vInv[loc] = vmEmitVSplatF64(f, cur, loadLocalF64Guarded(f, cur, genHdr, loc, localPtrs, numLoc, intLoc));

  Inst* endEx = lp.isLe ? bin(f, cur, Op::Add, kValTy, bnI, kVal(f, cur, 1)) : bnI;
  Inst* vecLim = bin(f, cur, Op::Sub, kValTy, endEx, kVal(f, cur, totalLanes));
  emitGuard(f, cur, genHdr, bin(f, cur, Op::LeS, IT_W, ivI, vecLim));

  Inst* vRamp = vmEmitVecRampF64(f, cur, vecLanes);
  stVal(f, cur, ivSlot, ivI, TC_LOCAL_W);
  Inst* vIvInit = bin(f, cur, Op::FAdd, IT_VF64, vmEmitVSplatF64(f, cur, ivF), vRamp);
  Inst* vStep1 = vmEmitVSplatF64(f, cur, (double)vecLanes);
  Inst* vStep2 = vmEmitVSplatF64(f, cur, (double)totalLanes);
  Inst* vZero = vmEmitVSplatF64(f, cur, 0.0);

  Block *sHdr = f->newBlock(nullptr), *sSetup = f->newBlock(nullptr),
        *kHdr = f->newBlock(nullptr), *kBody = f->newBlock(nullptr), *kStep = f->newBlock(nullptr),
        *sPost = f->newBlock(nullptr), *lHdr = f->newBlock(nullptr), *lBody = f->newBlock(nullptr),
        *lStep = f->newBlock(nullptr), *sStep = f->newBlock(nullptr), *sExit = f->newBlock(nullptr);
  br(f, cur, sHdr);

  // Outer SPMD header: while (iv <= vecLim), 2x unrolled independent vector groups for ILP
  Inst* vCurIv0 = f->emitEnd(sHdr, Op::Phi, IT_VF64);
  Inst* curIv = ldVal(f, sHdr, ivSlot, TC_LOCAL_W);
  condBr(f, sHdr, bin(f, sHdr, Op::LeS, IT_W, curIv, vecLim), sSetup, sExit, 999);

  auto emitVecRange = [&](Block* b, u32 pcA, u32 pcB, Inst* vIvLane, std::unordered_map<u32, Inst*>& curV, std::vector<Inst*>& vstk,
                          std::unordered_map<Inst*, Inst*>* sqCache = nullptr) {
    for (u32 pc = pcA; pc < pcB; pc++) {
      const BcInst& bi = code[pc];
      if (bi.op == BcOp::PushNum) {
        vstk.push_back(vmEmitVSplatF64(f, b, jf->nums[bi.imm]));
      } else if (bi.op == BcOp::PushVal) {
        pc += 2;
      } else if (bi.op == BcOp::Pop) {
        vstk.pop_back();
      } else if (bi.op == BcOp::Dup) {
        vstk.push_back(vstk.back());
      } else if (bi.op == BcOp::LoadLocal) {
        if (bi.imm == lp.ivLocal)
          vstk.push_back(vIvLane);
        else if (innerFpLocs.count(bi.imm))
          vstk.push_back(curV[bi.imm]);
        else
          vstk.push_back(vInv[bi.imm]);
      } else if (bi.op == BcOp::StoreLocal) {
        if (bi.imm != inLp->ivLocal)
          curV[bi.imm] = vstk.back();
      } else if (bi.op == BcOp::BinOp) {
        Inst* y = vstk.back();
        vstk.pop_back();
        Inst* x = vstk.back();
        if (sqCache && bi.imm == B_MUL && x == y) {
          auto it = sqCache->find(x);
          if (it != sqCache->end()) {
            vstk.back() = it->second;
            continue;
          }
          Inst* sq = emitFpBinOp(f, b, bi.imm, IT_VF64, x, y);
          (*sqCache)[x] = sq;
          vstk.back() = sq;
        } else {
          vstk.back() = emitFpBinOp(f, b, bi.imm, IT_VF64, x, y);
        }
      } else if (bi.op == BcOp::UnOp) {
        if (bi.imm == U_NEG)
          vstk.back() = un(f, b, Op::FNeg, IT_VF64, vstk.back());
      } else if (bi.op == BcOp::Math) {
        if (bi.imm <= M_CEIL) {
          vstk.back() = emitMathOp(f, b, bi.imm, IT_VF64, vstk.back());
        } else {
          Inst* y = vstk.back();
          vstk.pop_back();
          vstk.back() = emitMathOp(f, b, bi.imm, IT_VF64, vstk.back(), y);
        }
      }
    }
  };

  // Segment 1: Vector setup for both independent vector groups in pure SSA
  Inst* vCurIv1 = bin(f, sSetup, Op::FAdd, IT_VF64, vCurIv0, vStep1);
  std::unordered_map<u32, Inst*> setupV0, setupV1;
  for (u32 loc : innerFpLocs) {
    setupV0[loc] = vZero;
    setupV1[loc] = vZero;
  }
  {
    std::vector<Inst*> vstk0, vstk1;
    emitVecRange(sSetup, lp.bodyPc, inLp->headerPc, vCurIv0, setupV0, vstk0);
    emitVecRange(sSetup, lp.bodyPc, inLp->headerPc, vCurIv1, setupV1, vstk1);
  }
  Inst* kInit0 = kW(f, sSetup, 0);

  // Segment 2: 2x-ILP lockstep inner vector loop in pure SSA Phis with 2-step unroll,
  // sqPhi cross-iteration square reuse, and VAll early exit!
  i64 maxK = (i64)inLp->boundConst;
  i64 earlyTrip = inLp->isLe ? (maxK + 1) : maxK;
  i64 unrollEarly = (earlyTrip >= 4 && (earlyTrip & 1) == 0) ? 2 : 1;

  Inst* kPhi = f->emitEnd(kHdr, Op::Phi, IT_W);
  Inst* vEscPhi0 = f->emitEnd(kHdr, Op::Phi, IT_VF64);
  Inst* vEscPhi1 = f->emitEnd(kHdr, Op::Phi, IT_VF64);
  std::unordered_map<u32, Inst*> kPhi0, kPhi1, kCurV0 = setupV0, kCurV1 = setupV1;
  for (u32 loc : kPhiLocs) {
    Inst* vp0 = f->emitEnd(kHdr, Op::Phi, IT_VF64);
    Inst* vp1 = f->emitEnd(kHdr, Op::Phi, IT_VF64);
    kPhi0[loc] = vp0;
    kCurV0[loc] = vp0;
    kPhi1[loc] = vp1;
    kCurV1[loc] = vp1;
  }
  Inst* newEsc0 = vEscPhi0;
  Inst* newEsc1 = vEscPhi1;
  std::unordered_map<Inst*, Inst*> sqCache0, sqCache1;
  {
    auto mkVCmp = [&](Inst* va, Inst* vb) -> Inst* {
      return (exitCmpSub == B_LT)   ? bin(f, kBody, Op::FLt, IT_VF64, va, vb)
             : (exitCmpSub == B_LE) ? bin(f, kBody, Op::FLe, IT_VF64, va, vb)
             : (exitCmpSub == B_GT) ? bin(f, kBody, Op::FLt, IT_VF64, vb, va)
                                    : bin(f, kBody, Op::FLe, IT_VF64, vb, va);
    };
    for (i64 step = 0; step < unrollEarly; step++) {
      std::vector<Inst*> vstk0, vstk1;
      emitVecRange(kBody, inLp->bodyPc, condBrPc - 1, vCurIv0, kCurV0, vstk0, &sqCache0);
      emitVecRange(kBody, inLp->bodyPc, condBrPc - 1, vCurIv1, kCurV1, vstk1, &sqCache1);
      newEsc0 = bin(f, kBody, Op::Or, IT_VF64, newEsc0, mkVCmp(vstk0[0], vstk0[1]));
      newEsc1 = bin(f, kBody, Op::Or, IT_VF64, newEsc1, mkVCmp(vstk1[0], vstk1[1]));
    }
    // Cross-iteration square reuse: carry `x*x` in a loop Phi when both entry `x` and exit `next_x` are squared.
    auto hoistSqPhi = [&](std::unordered_map<u32, Inst*>& phis, std::unordered_map<u32, Inst*>& initV,
                          std::unordered_map<u32, Inst*>& exitV, std::unordered_map<Inst*, Inst*>& sqc) {
      for (u32 loc : kPhiLocs) {
        Inst* p = phis[loc];
        Inst* nx = exitV[loc];
        if (p == nx)
          continue;
        auto itE = sqc.find(p), itX = sqc.find(nx);
        if (itE == sqc.end() || itX == sqc.end() || itE->second == itX->second)
          continue;
        Inst* entrySq = itE->second;
        Inst* exitSq = itX->second;
        Inst* sqInit = bin(f, sSetup, Op::FMul, IT_VF64, initV[loc], initV[loc]);
        Inst* sqPhi = f->emitEnd(kHdr, Op::Phi, IT_VF64);
        addArg(sqPhi, sqInit);
        addArg(sqPhi, exitSq);
        replaceAllUses(entrySq, sqPhi);
      }
    };
    hoistSqPhi(kPhi0, setupV0, kCurV0, sqCache0);
    hoistSqPhi(kPhi1, setupV1, kCurV1, sqCache1);
    // Emit kHdr branch BEFORE kBody branch so sPost pred 0 = kHdr (vEscPhi) and pred 1 = kBody (newEsc)!
    br(f, sSetup, kHdr);
    condBr(f, kHdr, bin(f, kHdr, inLp->isLe ? Op::LeS : Op::LtS, IT_W, kPhi, kW(f, kHdr, maxK)), kBody, sPost, 990);
    Inst* allDone = un(f, kBody, Op::VAll, IT_W, bin(f, kBody, Op::And, IT_VF64, newEsc0, newEsc1));
    condBr(f, kBody, allDone, sPost, kStep, 100);
  }
  Inst* kNext = bin(f, kStep, Op::Add, IT_W, kPhi, kW(f, kStep, unrollEarly));
  br(f, kStep, kHdr);
  addArg(kPhi, kInit0);
  addArg(kPhi, kNext);
  addArg(vEscPhi0, vZero);
  addArg(vEscPhi0, newEsc0);
  addArg(vEscPhi1, vZero);
  addArg(vEscPhi1, newEsc1);
  for (u32 loc : kPhiLocs) {
    addArg(kPhi0[loc], setupV0[loc]);
    addArg(kPhi0[loc], kCurV0[loc]);
    addArg(kPhi1[loc], setupV1[loc]);
    addArg(kPhi1[loc], kCurV1[loc]);
  }

  // Segment 3: Merge escape masks via Phis, store to escBufSlot, run scalar epilogue
  Inst* finalEsc0 = f->emitEnd(sPost, Op::Phi, IT_VF64);
  Inst* finalEsc1 = f->emitEnd(sPost, Op::Phi, IT_VF64);
  addArg(finalEsc0, vEscPhi0);
  addArg(finalEsc0, newEsc0);
  addArg(finalEsc1, vEscPhi1);
  addArg(finalEsc1, newEsc1);
  vmEmitVStore(f, sPost, escBufSlot, finalEsc0, vecLanes, TC_LOCAL_W);
  vmEmitVStore(f, sPost, bin(f, sPost, Op::Add, IT_W, escBufSlot, kW(f, sPost, (i64)vecLanes * 8)), finalEsc1, vecLanes, TC_LOCAL_W);
  stPtr(f, sPost, laneSlot, kW(f, sPost, 0), TC_LOCAL_W);
  br(f, sPost, lHdr);

  Inst* curLane = ldPtr(f, lHdr, laneSlot, TC_LOCAL_W);
  condBr(f, lHdr, bin(f, lHdr, Op::LtS, IT_W, curLane, kW(f, lHdr, totalLanes)), lBody, sStep, 999);
  Inst* laneMask = ldVal(f, lBody, elemPtr(f, lBody, escBufSlot, curLane, 3), TC_LOCAL_W);
  Inst* laneFlag = sel(f, lBody, bin(f, lBody, Op::Ne, IT_W, laneMask, kVal(f, lBody, 0)),
                       kVal(f, lBody, (i64)setFlagVal), kVal(f, lBody, (i64)initFlagVal), kValTy);
  stVal(f, lBody, localPtrs[flagLoc], laneFlag, TC_LOCAL_W);
  if (epReadsIv)
    storeBackLocalInt(f, lBody, lp.ivLocal, bin(f, lBody, Op::Add, kValTy, curIv, zext64(f, lBody, curLane)), localPtrs, numLoc, intLoc);

  // Lower structured scalar epilogue [epBeg, epEnd) jumping into lStep
  std::vector<Block*> epBB(epEnd - epBeg + 1, nullptr);
  for (u32 i = 0; i < epEnd - epBeg; i++)
    if (epLeader[i])
      epBB[i] = f->newBlock(nullptr);
  epBB[epEnd - epBeg] = lStep;
  br(f, lBody, epBB[0]);

  // Identify single-def entry-block numeric constant locals (e.g. `const mod = 2147483647;`)
  // so `% mod` folds to magic multiply instead of hardware idiv even across OSR!
  std::vector<uint8_t> hasConstNum(jf->nlocals, 0);
  std::vector<double> constNumVal(jf->nlocals, 0.0);
  {
    std::vector<u32> scnt(jf->nlocals, 0), dpc(jf->nlocals, UINT32_MAX);
    std::vector<uint8_t> badC(jf->nlocals, 0);
    for (u32 i = 0; i < jf->nparams && i < jf->nlocals; i++)
      badC[i] = 1;
    u32 firstCtrl = (u32)code.size();
    for (u32 i = 0; i < (u32)code.size(); i++) {
      const BcInst& bi = code[i];
      if (bi.op == BcOp::Jmp || bi.op == BcOp::JmpFalse || bi.op == BcOp::JmpTrue || bi.op == BcOp::JmpNotNullish) {
        if (i < firstCtrl)
          firstCtrl = i;
        if (bi.imm < firstCtrl)
          firstCtrl = bi.imm;
      } else if (bi.op == BcOp::Switch) {
        if (i < firstCtrl)
          firstCtrl = i;
        for (u32 t : jf->switches[bi.imm].uniqueTargets)
          if (t < firstCtrl)
            firstCtrl = t;
      }
      if (bi.op == BcOp::AllocUpval || bi.op == BcOp::LoadCell || bi.op == BcOp::StoreCell || bi.op == BcOp::MakeArguments)
        badC[bi.imm] = 1;
      else if (bi.op == BcOp::CollectRest)
        badC[bi.aux] = 1;
      else if (bi.op == BcOp::StoreLocal) {
        scnt[bi.imm]++;
        dpc[bi.imm] = i;
      }
    }
    for (u32 i = 0; i < jf->nlocals; i++) {
      if (!badC[i] && scnt[i] == 1 && dpc[i] > 0 && dpc[i] < firstCtrl && code[dpc[i] - 1].op == BcOp::PushNum) {
        hasConstNum[i] = 1;
        constNumVal[i] = jf->nums[code[dpc[i] - 1].imm];
      }
    }
  }

  for (u32 sOff = 0; sOff < epEnd - epBeg; sOff++) {
    if (!epBB[sOff])
      continue;
    Block* ec = epBB[sOff];
    struct EItem {
      Inst* val = nullptr;
      u8 kind = VK_ANY;
      Inst* rawCond = nullptr;
    };
    std::vector<EItem> est;
    auto eAsF = [&](Block* b, const EItem& v) -> Inst* {
      if (v.kind == VK_NUM)
        return v.val;
      if (v.kind == VK_INT)
        return iToF(f, b, v.val);
      return un(f, b, Op::Bitcast, IT_F64, v.val);
    };
    u32 pc = epBeg + sOff;
    bool eterm = false;
    for (; pc < epEnd && (pc == epBeg + sOff || !epLeader[pc - epBeg]) && !eterm; pc++) {
      const BcInst& bi = code[pc];
      if (bi.op == BcOp::PushNum) {
        double cv = jf->nums[bi.imm];
        if (cv >= -1073741824.0 && cv <= 1073741824.0 && cv == (double)(i32)cv && !std::signbit(cv))
          est.push_back({kVal(f, ec, (i32)cv), VK_INT, nullptr});
        else
          est.push_back({kF(f, ec, cv), VK_NUM, nullptr});
      } else if (bi.op == BcOp::PushVal) {
        JSVal v = jf->vals[bi.imm];
        est.push_back({kVal(f, ec, (i64)v), (v == JS_TRUE || v == JS_FALSE) ? VK_BOOL : VK_ANY, nullptr});
      } else if (bi.op == BcOp::Pop) {
        est.pop_back();
      } else if (bi.op == BcOp::Dup) {
        est.push_back(est.back());
      } else if (bi.op == BcOp::LoadLocal) {
        if (bi.imm == flagLoc)
          est.push_back({ldVal(f, ec, localPtrs[bi.imm], TC_LOCAL_W), VK_BOOL, nullptr});
        else if (hasConstNum[bi.imm]) {
          double cv = constNumVal[bi.imm];
          if (intLoc[bi.imm] == IL_EXACT && cv >= -2147483648.0 && cv <= 2147483647.0 && cv == (double)(i32)cv && !std::signbit(cv))
            est.push_back({kVal(f, ec, (i32)cv), VK_INT, nullptr});
          else
            est.push_back({kF(f, ec, cv), VK_NUM, nullptr});
        } else if (intLoc[bi.imm] == IL_EXACT)
          est.push_back({ldVal(f, ec, localPtrs[bi.imm], TC_LOCAL_W), VK_INT, nullptr});
        else
          est.push_back({ld(f, ec, localPtrs[bi.imm], IT_F64, 8, false, TC_LOCAL_F), VK_NUM, nullptr});
      } else if (bi.op == BcOp::StoreLocal) {
        const EItem& sv = est.back();
        if (bi.imm == flagLoc)
          stVal(f, ec, localPtrs[bi.imm], sv.val, TC_LOCAL_W);
        else if (intLoc[bi.imm] == IL_EXACT)
          stVal(f, ec, localPtrs[bi.imm], sv.kind == VK_INT ? sv.val : fToI(f, ec, eAsF(ec, sv)), TC_LOCAL_W);
        else
          st(f, ec, localPtrs[bi.imm], eAsF(ec, sv), 8, TC_LOCAL_F);
      } else if (bi.op == BcOp::BinOp) {
        EItem vb = est.back();
        est.pop_back();
        EItem va = est.back();
        u32 sub = bi.imm;
        if (va.kind == VK_INT && vb.kind == VK_INT && (sub == B_ADD || sub == B_SUB || (sub >= B_EQ && sub <= B_GE))) {
          if (sub == B_ADD || sub == B_SUB)
            est.back() = {bin(f, ec, sub == B_ADD ? Op::Add : Op::Sub, kValTy, va.val, vb.val), VK_INT, nullptr};
          else {
            Inst* c = emitIntCmp(f, ec, sub, va.val, vb.val);
            est.back() = {boxBool(f, ec, c), VK_BOOL, c};
          }
        } else if (sub == B_MOD) {
          est.back() = {emitFmodF64(f, ec, eAsF(ec, va), eAsF(ec, vb)), VK_NUM, nullptr};
        } else if (sub < B_EQ) {
          est.back() = {emitBinF64(f, ec, sub, eAsF(ec, va), eAsF(ec, vb)), VK_NUM, nullptr};
        } else {
          Inst *af = eAsF(ec, va), *bf = eAsF(ec, vb);
          Inst* c = emitFpCmp(f, ec, sub, af, bf);
          est.back() = {boxBool(f, ec, c), VK_BOOL, c};
        }
      } else if (bi.op == BcOp::UnOp) {
        EItem va = est.back();
        if (bi.imm == U_NOT) {
          Inst* t = va.rawCond ? va.rawCond
                    : va.kind == VK_BOOL
                        ? bin(f, ec, Op::Eq, IT_W, va.val, kVal(f, ec, (i64)JS_TRUE))
                    : va.kind == VK_INT
                        ? bin(f, ec, Op::Ne, IT_W, va.val, kVal(f, ec, 0))
                        : bin(f, ec, Op::Or, IT_W, bin(f, ec, Op::FLt, IT_W, va.val, kF(f, ec, 0.0)), bin(f, ec, Op::FLt, IT_W, kF(f, ec, 0.0), va.val));
          Inst* nt = bin(f, ec, Op::Eq, IT_W, t, kW(f, ec, 0));
          est.back() = {boxBool(f, ec, nt), VK_BOOL, nt};
        } else if (bi.imm == U_NEG) {
          est.back() = {un(f, ec, Op::FNeg, IT_F64, eAsF(ec, va)), VK_NUM, nullptr};
        } else if (bi.imm == U_BNOT) {
          est.back() = {sext64(f, ec, ext32(f, ec, Op::SExt, un(f, ec, Op::Not, IT_W, truncW(f, ec, va.kind == VK_INT ? va.val : fToI32(f, ec, eAsF(ec, va)))))), VK_INT, nullptr};
        }
      } else if (bi.op == BcOp::Jmp) {
        br(f, ec, epBB[bi.imm - epBeg]);
        eterm = true;
      } else if (bi.op == BcOp::JmpFalse || bi.op == BcOp::JmpTrue) {
        EItem cv = est.back();
        est.pop_back();
        Inst* cond = cv.rawCond ? cv.rawCond
                     : cv.kind == VK_BOOL
                         ? bin(f, ec, Op::Eq, IT_W, cv.val, kVal(f, ec, (i64)JS_TRUE))
                     : cv.kind == VK_INT
                         ? bin(f, ec, Op::Ne, IT_W, cv.val, kVal(f, ec, 0))
                         : bin(f, ec, Op::Or, IT_W, bin(f, ec, Op::FLt, IT_W, cv.val, kF(f, ec, 0.0)), bin(f, ec, Op::FLt, IT_W, kF(f, ec, 0.0), cv.val));
        Block *bT = epBB[(bi.op == BcOp::JmpTrue ? bi.imm : pc + 1) - epBeg],
              *bF = epBB[(bi.op == BcOp::JmpTrue ? pc + 1 : bi.imm) - epBeg];
        // If-convert short pure-arith one-sided `if` diamonds to branchless Select (avoids ~300k branch misses!).
        u32 tgt = bi.imm;
        bool canIfConv = (tgt > pc + 1 && tgt <= epEnd && tgt - (pc + 1) <= 24 && est.empty());
        for (u32 k = pc + 1; canIfConv && k < tgt; k++) {
          if (k > pc + 1 && epLeader[k - epBeg])
            canIfConv = false;
          const BcInst& kb = code[k];
          if (kb.op == BcOp::Jmp || kb.op == BcOp::JmpFalse || kb.op == BcOp::JmpTrue)
            canIfConv = false;
          else if (kb.op == BcOp::BinOp && (kb.imm == B_DIV || kb.imm == B_MOD || kb.imm >= B_OR))
            canIfConv = false;
          else if (kb.op == BcOp::StoreLocal && kb.imm == flagLoc)
            canIfConv = false;
        }
        if (canIfConv) {
          Inst* pred = (bi.op == BcOp::JmpFalse) ? cond : bin(f, ec, Op::Eq, IT_W, cond, kW(f, ec, 0));
          std::vector<EItem> ist;
          for (u32 k = pc + 1; k < tgt; k++) {
            const BcInst& kb = code[k];
            if (kb.op == BcOp::PushNum) {
              double cv = jf->nums[kb.imm];
              if (cv >= -1073741824.0 && cv <= 1073741824.0 && cv == (double)(i32)cv && !std::signbit(cv))
                ist.push_back({kVal(f, ec, (i32)cv), VK_INT, nullptr});
              else
                ist.push_back({kF(f, ec, cv), VK_NUM, nullptr});
            } else if (kb.op == BcOp::Pop) {
              ist.pop_back();
            } else if (kb.op == BcOp::Dup) {
              ist.push_back(ist.back());
            } else if (kb.op == BcOp::LoadLocal) {
              if (intLoc[kb.imm] == IL_EXACT)
                ist.push_back({ldVal(f, ec, localPtrs[kb.imm], TC_LOCAL_W), VK_INT, nullptr});
              else
                ist.push_back({ld(f, ec, localPtrs[kb.imm], IT_F64, 8, false, TC_LOCAL_F), VK_NUM, nullptr});
            } else if (kb.op == BcOp::StoreLocal) {
              const EItem& sv = ist.back();
              if (intLoc[kb.imm] == IL_EXACT) {
                Inst* oldV = ldVal(f, ec, localPtrs[kb.imm], TC_LOCAL_W);
                Inst* newV = sv.kind == VK_INT ? sv.val : fToI(f, ec, eAsF(ec, sv));
                stVal(f, ec, localPtrs[kb.imm], sel(f, ec, pred, newV, oldV, kValTy), TC_LOCAL_W);
              } else {
                Inst* oldV = ld(f, ec, localPtrs[kb.imm], IT_F64, 8, false, TC_LOCAL_F);
                Inst* newV = eAsF(ec, sv);
                st(f, ec, localPtrs[kb.imm], sel(f, ec, pred, newV, oldV, IT_F64), 8, TC_LOCAL_F);
              }
            } else if (kb.op == BcOp::BinOp) {
              EItem vb = ist.back();
              ist.pop_back();
              EItem va = ist.back();
              if (va.kind == VK_INT && vb.kind == VK_INT && (kb.imm == B_ADD || kb.imm == B_SUB))
                ist.back() = {bin(f, ec, kb.imm == B_ADD ? Op::Add : Op::Sub, kValTy, va.val, vb.val), VK_INT, nullptr};
              else
                ist.back() = {emitBinF64(f, ec, kb.imm, eAsF(ec, va), eAsF(ec, vb)), VK_NUM, nullptr};
            } else if (kb.op == BcOp::UnOp && kb.imm == U_NEG) {
              ist.back() = {un(f, ec, Op::FNeg, IT_F64, eAsF(ec, ist.back())), VK_NUM, nullptr};
            }
          }
          epBB[pc + 1 - epBeg] = nullptr;
          br(f, ec, epBB[tgt - epBeg]);
        } else {
          condBr(f, ec, cond, bT, bF);
        }
        eterm = true;
      }
    }
    if (!eterm)
      br(f, ec, epBB[pc - epBeg]);
  }

  stPtr(f, lStep, laneSlot, bin(f, lStep, Op::Add, IT_W, curLane, kW(f, lStep, 1)), TC_LOCAL_W);
  br(f, lStep, lHdr);

  // Outer SPMD step & scalar remainder handoff
  stVal(f, sStep, ivSlot, bin(f, sStep, Op::Add, kValTy, curIv, kVal(f, sStep, totalLanes)), TC_LOCAL_W);
  Inst* vNextIv = bin(f, sStep, Op::FAdd, IT_VF64, vCurIv0, vStep2);
  Block* sStepOut = sStep;
  emitDeadlineTick(f, sStepOut, 0x3FF);
  br(f, sStepOut, sHdr);
  addArg(vCurIv0, vIvInit);
  addArg(vCurIv0, vNextIv);

  storeBackLocalInt(f, sExit, lp.ivLocal, ldVal(f, sExit, ivSlot, TC_LOCAL_W), localPtrs, numLoc, intLoc);
  br(f, sExit, genHdr);
  usedSpmdLoop = true;
  return true;
}

// General hoisted object-array numeric loop: hoists JSArray header/data/bounds, numFieldEpoch,
// invariant object shape/flags guards, and promotes loop-invariant object fields into scalar f64
// registers across the inner loop (with a single cold bailout outside the loop).
[[gnu::cold]] bool JitLower::tryEmitObjArrayLoop(const JSProto* jf, IRFunc* f, const ForLoopHint& lp, Block* pre, Block* genHdr,
                                       Block* endBlk, const std::vector<Inst*>& localPtrs, const std::vector<bool>& numLoc,
                                       const std::vector<u8>& intLoc, const ValidatedObjArr* prior) {
  if (lp.stepLocal != UINT32_MAX || lp.stepConst != 1 || lp.bodyPc >= lp.stepPc)
    return false;
  const auto& code = jf->code;
  struct AItem {
    enum Kind : u8 { A_NUM,
                     A_LOC,
                     A_ELEM } kind = A_NUM;
    u32 loc = UINT32_MAX;
  };
  u32 arrLoc = UINT32_MAX, elemLoc = UINT32_MAX, elemShape = UINT32_MAX;
  bool elemWritten = false;
  std::unordered_set<u32> writtenLocs, readBeforeWrite, redLocs, tmpLocs, invNumLocs;
  std::unordered_map<u32, u32> invObjShape;
  std::unordered_map<u32, bool> invObjWritten;
  std::vector<u32> elemWrPids;
  std::unordered_map<u32, std::vector<u32>> invObjWrPids;
  std::vector<std::pair<u32, u32>> invObjFields, invObjWrittenFields;
  auto addField = [](std::vector<std::pair<u32, u32>>& v, u32 loc, u32 sl) {
    for (auto& p : v)
      if (p.first == loc && p.second == sl)
        return;
    v.push_back({loc, sl});
  };
  auto noteNumRead = [&](const AItem& it) -> bool {
    if (it.kind == AItem::A_ELEM)
      return false;
    if (it.kind == AItem::A_LOC) {
      if (it.loc == lp.ivLocal)
        return true;
      if (it.loc == arrLoc || it.loc == elemLoc || invObjShape.count(it.loc))
        return false;
      if (!writtenLocs.count(it.loc)) {
        readBeforeWrite.insert(it.loc);
        invNumLocs.insert(it.loc);
      }
    }
    return true;
  };

  std::vector<AItem> stk;
  for (u32 pc = lp.bodyPc; pc < lp.stepPc; pc++) {
    const BcInst& bi = code[pc];
    if (bi.op == BcOp::PushNum) {
      stk.push_back({AItem::A_NUM, UINT32_MAX});
    } else if (bi.op == BcOp::Pop) {
      if (stk.empty())
        return false;
      stk.pop_back();
    } else if (bi.op == BcOp::Dup) {
      if (stk.empty())
        return false;
      stk.push_back(stk.back());
    } else if (bi.op == BcOp::LoadLocal) {
      if (bi.imm == elemLoc)
        stk.push_back({AItem::A_ELEM, bi.imm});
      else if (writtenLocs.count(bi.imm))
        stk.push_back({AItem::A_NUM, UINT32_MAX});
      else
        stk.push_back({AItem::A_LOC, bi.imm});
    } else if (bi.op == BcOp::StoreLocal) {
      if (stk.empty() || bi.imm == lp.ivLocal || bi.imm == arrLoc)
        return false;
      AItem top = stk.back();
      if (top.kind == AItem::A_ELEM) {
        if ((elemLoc != UINT32_MAX && elemLoc != bi.imm) || invObjShape.count(bi.imm) || invNumLocs.count(bi.imm))
          return false;
        elemLoc = bi.imm;
        writtenLocs.insert(bi.imm);
        stk.back() = {AItem::A_ELEM, bi.imm};
      } else {
        if (bi.imm == elemLoc || invObjShape.count(bi.imm) || !noteNumRead(top))
          return false;
        if (readBeforeWrite.count(bi.imm)) {
          redLocs.insert(bi.imm);
          invNumLocs.erase(bi.imm);
        } else if (!redLocs.count(bi.imm)) {
          tmpLocs.insert(bi.imm);
        }
        writtenLocs.insert(bi.imm);
        stk.back() = {AItem::A_NUM, UINT32_MAX};
      }
    } else if (bi.op == BcOp::GetElem) {
      if (stk.size() < 2)
        return false;
      AItem idx = stk.back();
      stk.pop_back();
      AItem arr = stk.back();
      if (idx.kind != AItem::A_LOC || idx.loc != lp.ivLocal)
        return false;
      if (arr.kind != AItem::A_LOC || arr.loc == lp.ivLocal || writtenLocs.count(arr.loc) ||
          invObjShape.count(arr.loc) || invNumLocs.count(arr.loc))
        return false;
      const ElemIC& eic = jf->elemICs[bi.imm];
      if (eic.kind != EK_ARR)
        return false;
      if (arrLoc != UINT32_MAX && arrLoc != arr.loc)
        return false;
      arrLoc = arr.loc;
      stk.back() = {AItem::A_ELEM, UINT32_MAX};
    } else if (bi.op == BcOp::GetProp || bi.op == BcOp::SetProp) {
      bool isSet = (bi.op == BcOp::SetProp);
      if (stk.size() < (isSet ? 2u : 1u))
        return false;
      if (isSet) {
        AItem val = stk.back();
        stk.pop_back();
        if (!noteNumRead(val))
          return false;
      }
      const PropIC& pic = jitUse(jf)->propICs[bi.imm];
      if (pic.mega || pic.count != 1 || pic.entries[0].kind != PK_OWN || pic.entries[0].slot >= INLINE_SLOTS)
        return false;
      u32 sid = pic.entries[0].shapeId, sl = pic.entries[0].slot;
      if (sid >= rt.shapes.size() || (rt.shapes[sid].nonNumMask & (1ULL << sl)) != 0)
        return false;
      AItem obj = stk.back();
      if (obj.kind == AItem::A_ELEM) {
        if (elemShape != UINT32_MAX && elemShape != sid)
          return false;
        elemShape = sid;
        if (isSet) {
          elemWritten = true;
          elemWrPids.push_back(pic.propId);
        }
      } else if (obj.kind == AItem::A_LOC && obj.loc != lp.ivLocal && obj.loc != arrLoc &&
                 !writtenLocs.count(obj.loc) && !invNumLocs.count(obj.loc)) {
        auto it = invObjShape.find(obj.loc);
        if (it != invObjShape.end() && it->second != sid)
          return false;
        invObjShape[obj.loc] = sid;
        addField(invObjFields, obj.loc, sl);
        if (isSet) {
          invObjWritten[obj.loc] = true;
          invObjWrPids[obj.loc].push_back(pic.propId);
          addField(invObjWrittenFields, obj.loc, sl);
        }
      } else {
        return false;
      }
      stk.back() = {AItem::A_NUM, UINT32_MAX};
    } else if (bi.op == BcOp::BinOp) {
      if (stk.size() < 2 || (bi.imm != B_ADD && bi.imm != B_SUB && bi.imm != B_MUL && bi.imm != B_DIV))
        return false;
      AItem b = stk.back();
      stk.pop_back();
      AItem a = stk.back();
      if (!noteNumRead(a) || !noteNumRead(b))
        return false;
      stk.back() = {AItem::A_NUM, UINT32_MAX};
    } else if (bi.op == BcOp::UnOp) {
      if (stk.empty() || (bi.imm != U_NEG && !isUnPos(bi.imm)))
        return false;
      if (!noteNumRead(stk.back()))
        return false;
      stk.back() = {AItem::A_NUM, UINT32_MAX};
    } else if (bi.op == BcOp::Math) {
      if (bi.imm > M_MAX)
        return false;
      u32 ar = bi.imm <= M_CEIL ? 1u : 2u;
      if (stk.size() < ar)
        return false;
      if (ar == 2) {
        AItem b = stk.back();
        stk.pop_back();
        if (!noteNumRead(b))
          return false;
      }
      if (!noteNumRead(stk.back()))
        return false;
      stk.back() = {AItem::A_NUM, UINT32_MAX};
    } else {
      return false;
    }
  }
  if (!stk.empty() || arrLoc == UINT32_MAX || elemShape == UINT32_MAX)
    return false;

  // Ensure elemLoc is dead outside loop; promote any tmpLoc read outside loop to redLocs.
  for (u32 pc = 0; pc < (u32)code.size(); pc++) {
    if (pc >= lp.bodyPc && pc < lp.stepPc)
      continue;
    if (code[pc].op == BcOp::LoadLocal) {
      u32 l = code[pc].imm;
      if (l == elemLoc)
        return false;
      if (tmpLocs.count(l)) {
        tmpLocs.erase(l);
        redLocs.insert(l);
      }
    }
  }

  Block* cur = pre;
  Inst *ivI = nullptr, *bnI = nullptr, *arrData = nullptr;
  Op cmpOp = lp.isLe ? Op::LeS : Op::LtS;
  std::unordered_map<u32, Inst*> invF64, redSlots, tmpSlots, invObjPtr;
  std::unordered_map<u64, Inst*> promSlots;
  auto fieldKey = [](u32 loc, u32 sl) -> u64 { return ((u64)loc << 32) | sl; };

  bool usePrior = prior && prior->validSlot && prior->arrLoc == arrLoc && prior->boundLocal == lp.boundLocal &&
                  prior->boundConst == lp.boundConst && prior->isLe == lp.isLe && prior->elemShape == elemShape &&
                  (!elemWritten || prior->checkedWritable) && invObjShape.empty() && redLocs.empty();
  if (usePrior)
    for (u32 loc : invNumLocs)
      if (!prior->invNumSlots.count(loc)) {
        usePrior = false;
        break;
      }
  if (usePrior) {
    emitGuard(f, cur, genHdr, bin(f, cur, Op::Ne, IT_W, ldPtr(f, cur, prior->validSlot, TC_LOCAL_W), kW(f, cur, 0)));
    if (intLoc[lp.ivLocal] == IL_EXACT) {
      ivI = ldVal(f, cur, localPtrs[lp.ivLocal], TC_LOCAL_W);
    } else {
      Inst* ivF = loadLocalF64Guarded(f, cur, genHdr, lp.ivLocal, localPtrs, numLoc, intLoc);
      ivI = fToI(f, cur, ivF);
      emitGuard(f, cur, genHdr, bin(f, cur, Op::FEq, IT_W, iToF(f, cur, ivI), ivF));
    }
    emitGuard(f, cur, genHdr, bin(f, cur, Op::Eq, IT_W, ivI, ldVal(f, cur, prior->startIvSlot, TC_LOCAL_W)));
    bnI = ldVal(f, cur, prior->bnSlot, TC_LOCAL_W);
    arrData = ldPtr(f, cur, prior->arrDataSlot, TC_LOCAL_W);
    for (u32 loc : invNumLocs)
      invF64[loc] = ld(f, cur, prior->invNumSlots.at(loc), IT_F64, 8, false, TC_LOCAL_F);
    for (u32 loc : tmpLocs)
      tmpSlots[loc] = mkEntrySlot(f);
    Block* nonEmpty = f->newBlock(nullptr);
    condBr(f, cur, bin(f, cur, cmpOp, IT_W, ivI, bnI), nonEmpty, endBlk, 999);
    cur = nonEmpty;
  } else {
    if (!guardCountedIvBound(f, cur, genHdr, lp, localPtrs, numLoc, intLoc, false, ivI, bnI))
      return false;

    Block* nonEmpty = f->newBlock(nullptr);
    condBr(f, cur, bin(f, cur, cmpOp, IT_W, ivI, bnI), nonEmpty, endBlk, 900);
    cur = nonEmpty;

    // Guard non-negative start, JSArray tag, bounds <= arr->len, and numFieldEpoch ONCE!
    emitGuard(f, cur, genHdr, bin(f, cur, Op::LeS, IT_W, kVal(f, cur, 0), ivI));
    Inst* arrV = ldVal(f, cur, localPtrs[arrLoc], TC_LOCAL_W);
    emitGuard(f, cur, genHdr, tagEq(f, cur, arrV, TAG_ARR));
    Inst* arrPtr = ptrOf(f, cur, arrV);
    Inst* arrLen = zext64(f, cur, ldOff(f, cur, arrPtr, (i64)offsetof(JSArray, len), IT_W, 4, false, TC_ARR_HDR));
    Inst* endEx = lp.isLe ? bin(f, cur, Op::Add, kValTy, bnI, kVal(f, cur, 1)) : bnI;
    emitGuard(f, cur, genHdr, bin(f, cur, Op::LeS, IT_W, endEx, arrLen));
    arrData = ldPtr(f, cur, arrPtr, TC_ARR_HDR);
    emitGuard(f, cur, genHdr, bin(f, cur, Op::Eq, IT_W, ldVal(f, cur, kW(f, cur, (i64)(uintptr_t)&rt.numFieldEpoch), TC_EPOCH), kVal(f, cur, (i64)rt.numFieldEpoch)));

    // Guard and unbox invariant numeric locals & reduction locals
    for (u32 loc : invNumLocs)
      invF64[loc] = loadLocalF64Guarded(f, cur, genHdr, loc, localPtrs, numLoc, intLoc);
    for (u32 loc : redLocs) {
      Inst* s = mkEntrySlot(f);
      redSlots[loc] = s;
      Inst* rv = loadLocalF64Guarded(f, cur, genHdr, loc, localPtrs, numLoc, intLoc);
      st(f, cur, s, rv, 8, TC_LOCAL_F);
    }
    for (u32 loc : tmpLocs)
      tmpSlots[loc] = mkEntrySlot(f);

    // Guard invariant objects ONCE and promote all accessed fields to scalar f64 slots (registers!)
    for (auto& [loc, sid] : invObjShape) {
      Inst* ov = ldVal(f, cur, localPtrs[loc], TC_LOCAL_W);
      emitGuard(f, cur, genHdr, tagEq(f, cur, ov, TAG_OBJ));
      Inst* op = ptrOf(f, cur, ov);
      Inst* ok = bin(f, cur, Op::Eq, IT_W, ext32(f, cur, Op::ZExt, ld(f, cur, op, IT_W, 4, false, TC_OBJ_SHAPE)), kW(f, cur, sid));
      if (invObjWritten[loc] && rt.shapes[sid].hasSlowSet) {
        Inst* fl = ext32(f, cur, Op::ZExt, ldOff(f, cur, op, (i64)offsetof(JSObject, flags), IT_W, 4, false, TC_OBJ_FLAGS));
        ok = binW(f, cur, Op::And, ok, areFreeWrites(f, cur, fl, invObjWrPids[loc]));
      }
      emitGuard(f, cur, genHdr, ok);
      invObjPtr[loc] = op;
    }
    for (auto [loc, sl] : invObjFields) {
      Inst* s = mkEntrySlot(f);
      promSlots[fieldKey(loc, sl)] = s;
      Inst* fa = bin(f, cur, Op::Add, IT_W, invObjPtr[loc], kW(f, cur, (i64)(offsetof(JSObject, inlineSlots) + sl * 8)));
      st(f, cur, s, ld(f, cur, fa, IT_F64, 8, false, shapeSlotTbaa(invObjShape[loc], sl)), 8, TC_LOCAL_F);
    }
  }

  Inst* ivSlot = mkEntrySlot(f);
  stVal(f, cur, ivSlot, ivI, TC_LOCAL_W);
  Block *fHdr = f->newBlock(nullptr), *fBody = f->newBlock(nullptr),
        *fExit = f->newBlock(nullptr), *bailB = usePrior ? nullptr : f->newBlock(nullptr);
  br(f, cur, fHdr);

  // Loop header: pure integer compare (strip-mined under emitDeadline to keep inner body call-free!)
  Block* objInHdr = fHdr;
  Block* objInExit = fExit;
  Inst* objInBn = bnI;
  if (emitDeadline) {
    Block *cPre = f->newBlock(nullptr), *cLatch = f->newBlock(nullptr), *cChk = f->newBlock(nullptr);
    objInHdr = f->newBlock(nullptr);
    objInExit = cLatch;
    Inst* iv0 = ldVal(f, fHdr, ivSlot, TC_LOCAL_W);
    condBr(f, fHdr, bin(f, fHdr, cmpOp, IT_W, iv0, bnI), cPre, fExit, 999);
    Inst* cRaw = binC(f, cPre, Op::Add, iv0, 65536);
    objInBn = sel(f, cPre, bin(f, cPre, Op::LtS, IT_W, cRaw, bnI), cRaw, bnI, kValTy);
    br(f, cPre, objInHdr);
    Inst* ivAfter = ldVal(f, cLatch, ivSlot, TC_LOCAL_W);
    condBr(f, cLatch, bin(f, cLatch, cmpOp, IT_W, ivAfter, bnI), cChk, fExit, 1);
    callH(f, cChk, getH(H_CHECK_DEADLINE), {kW(f, cChk, (i64)(uintptr_t)&rt)});
    br(f, cChk, fHdr);
  }
  Inst* iv = ldVal(f, objInHdr, ivSlot, TC_LOCAL_W);
  condBr(f, objInHdr, bin(f, objInHdr, cmpOp, IT_W, iv, objInBn), fBody, objInExit, 999);

  // Loop body: load elem, guard elem tag/shape/flags/non-aliasing BEFORE any mutation (elided when usePrior!)
  Block* b = fBody;
  Inst* elVal = ldVal(f, b, elemPtr(f, b, arrData, iv, 3), TC_ARR_DATA);
  if (!usePrior) {
    Block* ok = f->newBlock(nullptr);
    condBr(f, b, tagEq(f, b, elVal, TAG_OBJ), ok, bailB, 999);
    b = ok;
  }
  Inst* elPtr = ptrOf(f, b, elVal);
  if (!usePrior) {
    Inst* ok = bin(f, b, Op::Eq, IT_W, ext32(f, b, Op::ZExt, ld(f, b, elPtr, IT_W, 4, false, TC_OBJ_SHAPE)), kW(f, b, elemShape));
    if (elemWritten && rt.shapes[elemShape].hasSlowSet) {
      Inst* fl = ext32(f, b, Op::ZExt, ldOff(f, b, elPtr, (i64)offsetof(JSObject, flags), IT_W, 4, false, TC_OBJ_FLAGS));
      ok = binW(f, b, Op::And, ok, areFreeWrites(f, b, fl, elemWrPids));
    }
    for (auto& [loc, op] : invObjPtr)
      if (elemWritten || invObjWritten[loc])
        ok = bin(f, b, Op::And, IT_W, ok, bin(f, b, Op::Ne, IT_W, elPtr, op));
    Block* okB = f->newBlock(nullptr);
    condBr(f, b, ok, okB, bailB, 999);
    b = okB;
  }

  // Pure FP straight-line body using promoted invariant fields (registers) & direct elem inline slots!
  struct EItem {
    Inst* val = nullptr;
    bool isElem = false;
    u32 objLoc = UINT32_MAX;
  };
  std::vector<EItem> est;
  for (u32 pc = lp.bodyPc; pc < lp.stepPc; pc++) {
    const BcInst& bi = code[pc];
    if (bi.op == BcOp::PushNum) {
      est.push_back({kF(f, b, jf->nums[bi.imm]), false, UINT32_MAX});
    } else if (bi.op == BcOp::Pop) {
      est.pop_back();
    } else if (bi.op == BcOp::Dup) {
      est.push_back(est.back());
    } else if (bi.op == BcOp::LoadLocal) {
      if (bi.imm == lp.ivLocal)
        est.push_back({iToF(f, b, iv), false, UINT32_MAX});
      else if (bi.imm == elemLoc)
        est.push_back({nullptr, true, UINT32_MAX});
      else if (bi.imm == arrLoc)
        est.push_back({nullptr, false, UINT32_MAX});
      else if (invObjShape.count(bi.imm))
        est.push_back({nullptr, false, bi.imm});
      else if (redSlots.count(bi.imm))
        est.push_back({ld(f, b, redSlots[bi.imm], IT_F64, 8, false, TC_LOCAL_F), false, UINT32_MAX});
      else if (tmpSlots.count(bi.imm))
        est.push_back({ld(f, b, tmpSlots[bi.imm], IT_F64, 8, false, TC_LOCAL_F), false, UINT32_MAX});
      else
        est.push_back({invF64[bi.imm], false, UINT32_MAX});
    } else if (bi.op == BcOp::StoreLocal) {
      if (bi.imm == elemLoc)
        continue;
      Inst* v = est.back().val;
      if (redSlots.count(bi.imm))
        st(f, b, redSlots[bi.imm], v, 8, TC_LOCAL_F);
      else
        st(f, b, tmpSlots[bi.imm], v, 8, TC_LOCAL_F);
    } else if (bi.op == BcOp::GetElem) {
      est.pop_back();
      est.back() = {nullptr, true, UINT32_MAX};
    } else if (bi.op == BcOp::GetProp) {
      u32 sl = jitUse(jf)->propICs[bi.imm].entries[0].slot;
      EItem obj = est.back();
      if (obj.isElem) {
        Inst* fa = bin(f, b, Op::Add, IT_W, elPtr, kW(f, b, (i64)(offsetof(JSObject, inlineSlots) + sl * 8)));
        est.back() = {ld(f, b, fa, IT_F64, 8, false, shapeSlotTbaa(elemShape, sl)), false, UINT32_MAX};
      } else {
        est.back() = {ld(f, b, promSlots[fieldKey(obj.objLoc, sl)], IT_F64, 8, false, TC_LOCAL_F), false, UINT32_MAX};
      }
    } else if (bi.op == BcOp::SetProp) {
      u32 sl = jitUse(jf)->propICs[bi.imm].entries[0].slot;
      Inst* v = est.back().val;
      est.pop_back();
      EItem obj = est.back();
      if (obj.isElem) {
        Inst* fa = bin(f, b, Op::Add, IT_W, elPtr, kW(f, b, (i64)(offsetof(JSObject, inlineSlots) + sl * 8)));
        st(f, b, fa, v, 8, shapeSlotTbaa(elemShape, sl));
      } else {
        st(f, b, promSlots[fieldKey(obj.objLoc, sl)], v, 8, TC_LOCAL_F);
      }
      est.back() = {v, false, UINT32_MAX};
    } else if (bi.op == BcOp::BinOp) {
      Inst* y = est.back().val;
      est.pop_back();
      est.back() = {emitFpBinOp(f, b, bi.imm, IT_F64, est.back().val, y), false, UINT32_MAX};
    } else if (bi.op == BcOp::UnOp) {
      if (bi.imm == U_NEG)
        est.back().val = un(f, b, Op::FNeg, IT_F64, est.back().val);
    } else if (bi.op == BcOp::Math) {
      if (bi.imm <= M_CEIL) {
        est.back() = {emitMathOp(f, b, bi.imm, IT_F64, est.back().val), false, UINT32_MAX};
      } else {
        Inst* y = est.back().val;
        est.pop_back();
        est.back() = {emitMathOp(f, b, bi.imm, IT_F64, est.back().val, y), false, UINT32_MAX};
      }
    }
  }
  stVal(f, b, ivSlot, bin(f, b, Op::Add, kValTy, iv, kVal(f, b, 1)), TC_LOCAL_W);
  br(f, b, objInHdr);

  // Shared writeback helper for both normal exit (fExit -> endBlk) and cold bail (bailB -> genHdr)
  auto emitWriteback = [&](Block* wb, Block* target) {
    for (auto [loc, sl] : invObjWrittenFields) {
      Inst* fa = bin(f, wb, Op::Add, IT_W, invObjPtr[loc], kW(f, wb, (i64)(offsetof(JSObject, inlineSlots) + sl * 8)));
      st(f, wb, fa, ld(f, wb, promSlots[fieldKey(loc, sl)], IT_F64, 8, false, TC_LOCAL_F), 8, shapeSlotTbaa(invObjShape[loc], sl));
    }
    for (u32 loc : redLocs)
      storeBackLocalF64(f, wb, loc, ld(f, wb, redSlots[loc], IT_F64, 8, false, TC_LOCAL_F), localPtrs, numLoc, intLoc);
    storeBackLocalInt(f, wb, lp.ivLocal, ldVal(f, wb, ivSlot, TC_LOCAL_W), localPtrs, numLoc, intLoc);
    br(f, wb, target);
  };
  emitWriteback(fExit, endBlk);
  if (bailB)
    emitWriteback(bailB, genHdr);
  return true;
}

// General pairwise nested object-array loop:
//   for (i = 0; i < n; i++) { const bi = arr[i]; ...; for (j = i+1; j < n; j++) { const bj = arr[j]; ... } }
// Hoists JSArray header/data/bounds, numFieldEpoch, and runs an O(n) pre-validation pass over
// arr[i0..endEx-1] ONCE before the outer loop, eliminating all O(n^2) tag/shape/flags guards
// inside both loops and promoting outer-element fields into XMM registers across the inner loop!
[[gnu::cold]] bool JitLower::tryEmitNestedObjArrayLoop(const JSProto* jf, IRFunc* f, const ForLoopHint& lp, Block* pre, Block* genHdr,
                                             Block* endBlk, const std::vector<Inst*>& localPtrs, const std::vector<bool>& numLoc,
                                             const std::vector<u8>& intLoc, ValidatedObjArr* outVal) {
  if (lp.stepLocal != UINT32_MAX || lp.stepConst != 1 || lp.bodyPc >= lp.stepPc)
    return false;
  const ForLoopHint* inLp = nullptr;
  for (const ForLoopHint& cand : jf->loops) {
    if (cand.headerPc > lp.bodyPc && cand.endPc <= lp.stepPc) {
      if (inLp)
        return false;
      inLp = &cand;
    }
  }
  if (!inLp || inLp->stepLocal != UINT32_MAX || inLp->stepConst != 1 || inLp->endPc != lp.stepPc)
    return false;
  if (inLp->boundLocal != lp.boundLocal || inLp->boundConst != lp.boundConst || inLp->isLe != lp.isLe)
    return false;
  if (inLp->ivLocal == lp.ivLocal)
    return false;

  const auto& code = jf->code;
  u32 arrLoc = UINT32_MAX, outerObjLoc = UINT32_MAX, innerObjLoc = UINT32_MAX, elemShape = UINT32_MAX;
  bool outerWritten = false, innerWritten = false;
  std::vector<u32> elemWrPids;
  std::unordered_set<u32> outerSetupLocs, innerTmpLocs, redLocs, invNumLocs, readBeforeWrite;
  std::vector<u32> outerFieldSlots, outerWrittenSlots;
  auto addSlot = [](std::vector<u32>& v, u32 sl) {
    for (u32 x : v)
      if (x == sl)
        return;
    v.push_back(sl);
  };

  // Pass 1A: Analyze outer setup [lp.bodyPc, inLp->headerPc)
  struct AItem {
    enum Kind : u8 { A_NUM,
                     A_LOC,
                     A_OUTER_OBJ,
                     A_INNER_OBJ,
                     A_JINIT } kind = A_NUM;
    u32 loc = UINT32_MAX;
    i32 off = 0;
  };
  bool hasJInit = false;
  i32 jInitOff = 0;
  bool jInitFromI = false;
  std::vector<AItem> stk;
  auto noteReadOuter = [&](const AItem& it) -> bool {
    if (it.kind == AItem::A_OUTER_OBJ || it.kind == AItem::A_INNER_OBJ)
      return false;
    if (it.kind == AItem::A_LOC) {
      if (it.loc == lp.ivLocal)
        return true;
      if (it.loc == arrLoc || it.loc == outerObjLoc || it.loc == inLp->ivLocal)
        return false;
      if (!outerSetupLocs.count(it.loc)) {
        readBeforeWrite.insert(it.loc);
        invNumLocs.insert(it.loc);
      }
    }
    return true;
  };
  for (u32 pc = lp.bodyPc; pc < inLp->headerPc; pc++) {
    const BcInst& bi = code[pc];
    if (bi.op == BcOp::PushNum) {
      double cv = jf->nums[bi.imm];
      if (cv == (double)(i32)cv && cv >= -16 && cv <= 16)
        stk.push_back({AItem::A_NUM, UINT32_MAX, (i32)cv});
      else
        stk.push_back({AItem::A_NUM, UINT32_MAX, INT32_MIN});
    } else if (bi.op == BcOp::Pop) {
      if (stk.empty())
        return false;
      stk.pop_back();
    } else if (bi.op == BcOp::Dup) {
      if (stk.empty())
        return false;
      stk.push_back(stk.back());
    } else if (bi.op == BcOp::LoadLocal) {
      if (bi.imm == outerObjLoc)
        stk.push_back({AItem::A_OUTER_OBJ, bi.imm, 0});
      else if (outerSetupLocs.count(bi.imm))
        stk.push_back({AItem::A_NUM, UINT32_MAX, INT32_MIN});
      else
        stk.push_back({AItem::A_LOC, bi.imm, 0});
    } else if (bi.op == BcOp::StoreLocal) {
      if (stk.empty() || bi.imm == lp.ivLocal || bi.imm == arrLoc)
        return false;
      AItem top = stk.back();
      if (bi.imm == inLp->ivLocal) {
        if (top.kind == AItem::A_JINIT) {
          jInitFromI = true;
          jInitOff = top.off;
        } else if (top.kind == AItem::A_LOC && top.loc == lp.ivLocal) {
          jInitFromI = true;
          jInitOff = 0;
        } else if (top.kind == AItem::A_NUM && top.off == 0) {
          jInitFromI = false;
          jInitOff = 0;
        } else {
          return false;
        }
        hasJInit = true;
        stk.back() = {AItem::A_NUM, UINT32_MAX, INT32_MIN};
      } else if (top.kind == AItem::A_OUTER_OBJ) {
        if (outerObjLoc != UINT32_MAX && outerObjLoc != bi.imm)
          return false;
        outerObjLoc = bi.imm;
        stk.back() = {AItem::A_OUTER_OBJ, bi.imm, 0};
      } else {
        if (bi.imm == outerObjLoc || !noteReadOuter(top))
          return false;
        if (readBeforeWrite.count(bi.imm)) {
          redLocs.insert(bi.imm);
          invNumLocs.erase(bi.imm);
        } else if (!redLocs.count(bi.imm)) {
          outerSetupLocs.insert(bi.imm);
        }
        stk.back() = {AItem::A_NUM, UINT32_MAX, INT32_MIN};
      }
    } else if (bi.op == BcOp::GetElem) {
      if (stk.size() < 2)
        return false;
      AItem idx = stk.back();
      stk.pop_back();
      AItem arr = stk.back();
      if (idx.kind != AItem::A_LOC || idx.loc != lp.ivLocal)
        return false;
      if (arr.kind != AItem::A_LOC || arr.loc == lp.ivLocal || outerSetupLocs.count(arr.loc) || invNumLocs.count(arr.loc))
        return false;
      if (jf->elemICs[bi.imm].kind != EK_ARR)
        return false;
      if (arrLoc != UINT32_MAX && arrLoc != arr.loc)
        return false;
      arrLoc = arr.loc;
      stk.back() = {AItem::A_OUTER_OBJ, UINT32_MAX, 0};
    } else if (bi.op == BcOp::GetProp) {
      if (stk.empty() || stk.back().kind != AItem::A_OUTER_OBJ)
        return false;
      const PropIC& pic = jitUse(jf)->propICs[bi.imm];
      if (pic.mega || pic.count != 1 || pic.entries[0].kind != PK_OWN || pic.entries[0].slot >= INLINE_SLOTS)
        return false;
      u32 sid = pic.entries[0].shapeId, sl = pic.entries[0].slot;
      if (sid >= rt.shapes.size() || (rt.shapes[sid].nonNumMask & (1ULL << sl)) != 0)
        return false;
      if (elemShape != UINT32_MAX && elemShape != sid)
        return false;
      elemShape = sid;
      stk.back() = {AItem::A_NUM, UINT32_MAX, INT32_MIN};
    } else if (bi.op == BcOp::BinOp) {
      if (stk.size() < 2 || (bi.imm != B_ADD && bi.imm != B_SUB && bi.imm != B_MUL && bi.imm != B_DIV))
        return false;
      AItem b = stk.back();
      stk.pop_back();
      AItem a = stk.back();
      if (bi.imm == B_ADD && a.kind == AItem::A_LOC && a.loc == lp.ivLocal && b.kind == AItem::A_NUM && b.off >= 0 && b.off <= 4) {
        stk.back() = {AItem::A_JINIT, UINT32_MAX, b.off};
      } else {
        if (!noteReadOuter(a) || !noteReadOuter(b))
          return false;
        stk.back() = {AItem::A_NUM, UINT32_MAX, INT32_MIN};
      }
    } else if (bi.op == BcOp::UnOp) {
      if (stk.empty() || (bi.imm != U_NEG && !isUnPos(bi.imm)) || !noteReadOuter(stk.back()))
        return false;
      stk.back() = {AItem::A_NUM, UINT32_MAX, INT32_MIN};
    } else if (bi.op == BcOp::Math) {
      if (bi.imm > M_MAX)
        return false;
      u32 ar = bi.imm <= M_CEIL ? 1u : 2u;
      if (stk.size() < ar)
        return false;
      if (ar == 2) {
        AItem b = stk.back();
        stk.pop_back();
        if (!noteReadOuter(b))
          return false;
      }
      if (!noteReadOuter(stk.back()))
        return false;
      stk.back() = {AItem::A_NUM, UINT32_MAX, INT32_MIN};
    } else {
      return false;
    }
  }
  if (!stk.empty() || !hasJInit || arrLoc == UINT32_MAX || outerObjLoc == UINT32_MAX)
    return false;

  // Pass 1B: Analyze inner body [inLp->bodyPc, inLp->stepPc)
  std::unordered_set<u32> innerWrittenLocs;
  auto noteReadInner = [&](const AItem& it) -> bool {
    if (it.kind == AItem::A_OUTER_OBJ || it.kind == AItem::A_INNER_OBJ)
      return false;
    if (it.kind == AItem::A_LOC) {
      if (it.loc == lp.ivLocal || it.loc == inLp->ivLocal || outerSetupLocs.count(it.loc) || redLocs.count(it.loc))
        return true;
      if (it.loc == arrLoc || it.loc == outerObjLoc || it.loc == innerObjLoc)
        return false;
      if (!innerWrittenLocs.count(it.loc)) {
        readBeforeWrite.insert(it.loc);
        invNumLocs.insert(it.loc);
      }
    }
    return true;
  };
  for (u32 pc = inLp->bodyPc; pc < inLp->stepPc; pc++) {
    const BcInst& bi = code[pc];
    if (bi.op == BcOp::PushNum) {
      stk.push_back({AItem::A_NUM, UINT32_MAX, 0});
    } else if (bi.op == BcOp::Pop) {
      if (stk.empty())
        return false;
      stk.pop_back();
    } else if (bi.op == BcOp::Dup) {
      if (stk.empty())
        return false;
      stk.push_back(stk.back());
    } else if (bi.op == BcOp::LoadLocal) {
      if (bi.imm == outerObjLoc)
        stk.push_back({AItem::A_OUTER_OBJ, bi.imm, 0});
      else if (bi.imm == innerObjLoc)
        stk.push_back({AItem::A_INNER_OBJ, bi.imm, 0});
      else if (innerWrittenLocs.count(bi.imm) || outerSetupLocs.count(bi.imm))
        stk.push_back({AItem::A_NUM, UINT32_MAX, 0});
      else
        stk.push_back({AItem::A_LOC, bi.imm, 0});
    } else if (bi.op == BcOp::StoreLocal) {
      if (stk.empty() || bi.imm == lp.ivLocal || bi.imm == inLp->ivLocal || bi.imm == arrLoc ||
          bi.imm == outerObjLoc || outerSetupLocs.count(bi.imm))
        return false;
      AItem top = stk.back();
      if (top.kind == AItem::A_INNER_OBJ) {
        if (innerObjLoc != UINT32_MAX && innerObjLoc != bi.imm)
          return false;
        innerObjLoc = bi.imm;
        innerWrittenLocs.insert(bi.imm);
        stk.back() = {AItem::A_INNER_OBJ, bi.imm, 0};
      } else {
        if (bi.imm == innerObjLoc || !noteReadInner(top))
          return false;
        if (readBeforeWrite.count(bi.imm) || redLocs.count(bi.imm)) {
          redLocs.insert(bi.imm);
          invNumLocs.erase(bi.imm);
        } else {
          innerTmpLocs.insert(bi.imm);
        }
        innerWrittenLocs.insert(bi.imm);
        stk.back() = {AItem::A_NUM, UINT32_MAX, 0};
      }
    } else if (bi.op == BcOp::GetElem) {
      if (stk.size() < 2)
        return false;
      AItem idx = stk.back();
      stk.pop_back();
      AItem arr = stk.back();
      if (idx.kind != AItem::A_LOC || idx.loc != inLp->ivLocal)
        return false;
      if (arr.kind != AItem::A_LOC || arr.loc != arrLoc)
        return false;
      if (jf->elemICs[bi.imm].kind != EK_ARR)
        return false;
      stk.back() = {AItem::A_INNER_OBJ, UINT32_MAX, 0};
    } else if (bi.op == BcOp::GetProp || bi.op == BcOp::SetProp) {
      bool isSet = (bi.op == BcOp::SetProp);
      if (stk.size() < (isSet ? 2u : 1u))
        return false;
      if (isSet) {
        AItem val = stk.back();
        stk.pop_back();
        if (!noteReadInner(val))
          return false;
      }
      const PropIC& pic = jitUse(jf)->propICs[bi.imm];
      if (pic.mega || pic.count != 1 || pic.entries[0].kind != PK_OWN || pic.entries[0].slot >= INLINE_SLOTS)
        return false;
      u32 sid = pic.entries[0].shapeId, sl = pic.entries[0].slot;
      if (sid >= rt.shapes.size() || (rt.shapes[sid].nonNumMask & (1ULL << sl)) != 0)
        return false;
      if (elemShape != UINT32_MAX && elemShape != sid)
        return false;
      elemShape = sid;
      if (isSet)
        elemWrPids.push_back(pic.propId);
      AItem obj = stk.back();
      if (obj.kind == AItem::A_INNER_OBJ) {
        if (isSet)
          innerWritten = true;
      } else if (obj.kind == AItem::A_OUTER_OBJ) {
        addSlot(outerFieldSlots, sl);
        if (isSet) {
          outerWritten = true;
          addSlot(outerWrittenSlots, sl);
        }
      } else {
        return false;
      }
      stk.back() = {AItem::A_NUM, UINT32_MAX, 0};
    } else if (bi.op == BcOp::BinOp) {
      if (stk.size() < 2 || (bi.imm != B_ADD && bi.imm != B_SUB && bi.imm != B_MUL && bi.imm != B_DIV))
        return false;
      AItem b = stk.back();
      stk.pop_back();
      AItem a = stk.back();
      if (!noteReadInner(a) || !noteReadInner(b))
        return false;
      stk.back() = {AItem::A_NUM, UINT32_MAX, 0};
    } else if (bi.op == BcOp::UnOp) {
      if (stk.empty() || (bi.imm != U_NEG && !isUnPos(bi.imm)) || !noteReadInner(stk.back()))
        return false;
      stk.back() = {AItem::A_NUM, UINT32_MAX, 0};
    } else if (bi.op == BcOp::Math) {
      if (bi.imm > M_MAX)
        return false;
      u32 ar = bi.imm <= M_CEIL ? 1u : 2u;
      if (stk.size() < ar)
        return false;
      if (ar == 2) {
        AItem b = stk.back();
        stk.pop_back();
        if (!noteReadInner(b))
          return false;
      }
      if (!noteReadInner(stk.back()))
        return false;
      stk.back() = {AItem::A_NUM, UINT32_MAX, 0};
    } else {
      return false;
    }
  }
  if (!stk.empty() || elemShape == UINT32_MAX)
    return false;

  // Ensure outerObjLoc, innerObjLoc, outerSetupLocs, innerTmpLocs are dead outside the outer loop
  for (u32 pc = 0; pc < (u32)code.size(); pc++) {
    if (pc >= lp.bodyPc && pc < lp.stepPc)
      continue;
    if (code[pc].op == BcOp::LoadLocal) {
      u32 l = code[pc].imm;
      if (l == outerObjLoc || l == innerObjLoc || l == inLp->ivLocal || outerSetupLocs.count(l) || innerTmpLocs.count(l))
        return false;
    }
  }

  Block* cur = pre;
  if (outVal) {
    *outVal = {};
    outVal->validSlot = mkEntrySlot(f, kPtrSz, kPtrSz);
    outVal->arrDataSlot = mkEntrySlot(f, kPtrSz, kPtrSz);
    outVal->bnSlot = mkEntrySlot(f);
    outVal->startIvSlot = mkEntrySlot(f);
    stPtr(f, cur, outVal->validSlot, kW(f, cur, 0), TC_LOCAL_W);
  }
  Inst *ivI = nullptr, *bnI = nullptr;
  if (!guardCountedIvBound(f, cur, genHdr, lp, localPtrs, numLoc, intLoc, false, ivI, bnI))
    return false;

  Op cmpOp = lp.isLe ? Op::LeS : Op::LtS;
  Block* nonEmpty = f->newBlock(nullptr);
  condBr(f, cur, bin(f, cur, cmpOp, IT_W, ivI, bnI), nonEmpty, endBlk, 999);
  cur = nonEmpty;

  emitGuard(f, cur, genHdr, bin(f, cur, Op::LeS, IT_W, kVal(f, cur, 0), ivI));
  Inst* arrV = ldVal(f, cur, localPtrs[arrLoc], TC_LOCAL_W);
  emitGuard(f, cur, genHdr, tagEq(f, cur, arrV, TAG_ARR));
  Inst* arrPtr = ptrOf(f, cur, arrV);
  Inst* arrLen = zext64(f, cur, ldOff(f, cur, arrPtr, (i64)offsetof(JSArray, len), IT_W, 4, false, TC_ARR_HDR));
  Inst* endEx = lp.isLe ? bin(f, cur, Op::Add, kValTy, bnI, kVal(f, cur, 1)) : bnI;
  emitGuard(f, cur, genHdr, bin(f, cur, Op::LeS, IT_W, endEx, arrLen));
  if (emitDeadline)
    emitGuard(f, cur, genHdr, bin(f, cur, Op::LeS, IT_W, endEx, kVal(f, cur, 65536)));
  Inst* arrData = ldPtr(f, cur, arrPtr, TC_ARR_HDR);
  emitGuard(f, cur, genHdr, bin(f, cur, Op::Eq, IT_W, ldVal(f, cur, kW(f, cur, (i64)(uintptr_t)&rt.numFieldEpoch), TC_EPOCH), kVal(f, cur, (i64)rt.numFieldEpoch)));

  std::unordered_map<u32, Inst*> invF64, redSlots, setupSlots, tmpSlots, promSlots;
  for (u32 loc : invNumLocs)
    invF64[loc] = loadLocalF64Guarded(f, cur, genHdr, loc, localPtrs, numLoc, intLoc);
  for (u32 loc : redLocs) {
    Inst* s = mkEntrySlot(f);
    redSlots[loc] = s;
    Inst* rv = loadLocalF64Guarded(f, cur, genHdr, loc, localPtrs, numLoc, intLoc);
    st(f, cur, s, rv, 8, TC_LOCAL_F);
  }
  for (u32 loc : outerSetupLocs)
    setupSlots[loc] = mkEntrySlot(f);
  for (u32 loc : innerTmpLocs)
    tmpSlots[loc] = mkEntrySlot(f);
  for (u32 sl : outerFieldSlots)
    promSlots[sl] = mkEntrySlot(f);

  // O(n) pre-validation pass over arr[kStart..endEx-1]: proves EVERY element has TAG_OBJ,
  // exact elemShape, and OBJ_SLOW_SET == 0 BEFORE any mutation! When j > i always and
  // outer fields are promoted across writes, also prove pairwise distinctness in the
  // preheader so the hot inner j-loop is a single branch-free block with no alias duplicate!
  bool needPromAlias = !outerFieldSlots.empty() && (outerWritten || innerWritten);
  bool precheckDistinct = needPromAlias && jInitFromI && jInitOff >= 1;
  Inst* chkStart = jInitFromI ? ivI : kVal(f, cur, 0);
  Inst* chkSlot = mkEntrySlot(f);
  Block *chkInit = f->newBlock(nullptr), *chkHdr = f->newBlock(nullptr), *chkBody = f->newBlock(nullptr),
        *chkOk = f->newBlock(nullptr), *chkDone = f->newBlock(nullptr), *oStart = f->newBlock(nullptr);
  // 1-entry epoch-versioned homogeneous-distinct array cache: skips O(n^2) precheck in 4 cycles
  // on repeated calls over an unmodified array (e.g. nbody advance(bodies, dt))!
  Inst* curMetaEp = ldVal(f, cur, kW(f, cur, (i64)(uintptr_t)&rt.objMetaEpoch), TC_EPOCH);
  Inst* cachedArr = ldPtr(f, cur, kW(f, cur, (i64)(uintptr_t)&rt.valArr), TC_EPOCH);
  Inst* cachedSh = ld(f, cur, kW(f, cur, (i64)(uintptr_t)&rt.valShape), IT_W, 4, false, TC_EPOCH);
  Inst* cachedLen = zext64(f, cur, ld(f, cur, kW(f, cur, (i64)(uintptr_t)&rt.valLen), IT_W, 4, false, TC_EPOCH));
  Inst* cachedEp = ldVal(f, cur, kW(f, cur, (i64)(uintptr_t)&rt.valEpoch), TC_EPOCH);
  Inst* cacheHit = bin(f, cur, Op::And, IT_W,
                       bin(f, cur, Op::And, IT_W, bin(f, cur, Op::Eq, IT_W, arrPtr, cachedArr),
                           bin(f, cur, Op::Eq, IT_W, cachedSh, kW(f, cur, elemShape))),
                       bin(f, cur, Op::And, IT_W,
                           bin(f, cur, Op::And, IT_W, bin(f, cur, Op::Eq, IT_W, chkStart, kVal(f, cur, 0)),
                               bin(f, cur, Op::Eq, IT_W, endEx, cachedLen)),
                           bin(f, cur, Op::Eq, IT_W, curMetaEp, cachedEp)));
  condBr(f, cur, cacheHit, oStart, chkInit, 950);
  stVal(f, chkInit, chkSlot, chkStart, TC_LOCAL_W);
  br(f, chkInit, chkHdr);
  Inst* ck = ldVal(f, chkHdr, chkSlot, TC_LOCAL_W);
  condBr(f, chkHdr, bin(f, chkHdr, Op::LtS, IT_W, ck, endEx), chkBody, chkDone, 999);
  Inst* cv = ldVal(f, chkBody, elemPtr(f, chkBody, arrData, ck, 3), TC_ARR_DATA);
  condBr(f, chkBody, tagEq(f, chkBody, cv, TAG_OBJ), chkOk, genHdr, 999);
  Inst* cp = ptrOf(f, chkOk, cv);
  Inst* cok = bin(f, chkOk, Op::Eq, IT_W, ext32(f, chkOk, Op::ZExt, ld(f, chkOk, cp, IT_W, 4, false, TC_OBJ_SHAPE)), kW(f, chkOk, elemShape));
  if ((outerWritten || innerWritten) && rt.shapes[elemShape].hasSlowSet) {
    Inst* fl = ext32(f, chkOk, Op::ZExt, ldOff(f, chkOk, cp, (i64)offsetof(JSObject, flags), IT_W, 4, false, TC_OBJ_FLAGS));
    cok = binW(f, chkOk, Op::And, cok, areFreeWrites(f, chkOk, fl, elemWrPids));
  }
  Block* chkStep = f->newBlock(nullptr);
  if (precheckDistinct) {
    Inst* dupSlot = mkEntrySlot(f);
    Block *dInit = f->newBlock(nullptr), *dHdr = f->newBlock(nullptr), *dBody = f->newBlock(nullptr), *dNext = f->newBlock(nullptr);
    condBr(f, chkOk, cok, dInit, genHdr, 999);
    stVal(f, dInit, dupSlot, chkStart, TC_LOCAL_W);
    br(f, dInit, dHdr);
    Inst* dm = ldVal(f, dHdr, dupSlot, TC_LOCAL_W);
    condBr(f, dHdr, bin(f, dHdr, Op::LtS, IT_W, dm, ck), dBody, chkStep, 900);
    Inst* mv = ldVal(f, dBody, elemPtr(f, dBody, arrData, dm, 3), TC_ARR_DATA);
    condBr(f, dBody, bin(f, dBody, Op::Ne, IT_W, mv, cv), dNext, genHdr, 999);
    stVal(f, dNext, dupSlot, bin(f, dNext, Op::Add, kValTy, dm, kVal(f, dNext, 1)), TC_LOCAL_W);
    br(f, dNext, dHdr);
  } else {
    condBr(f, chkOk, cok, chkStep, genHdr, 999);
  }
  stVal(f, chkStep, chkSlot, bin(f, chkStep, Op::Add, kValTy, ck, kVal(f, chkStep, 1)), TC_LOCAL_W);
  Block* chkStepOut = chkStep;
  emitDeadlineTick(f, chkStepOut, 0x3FF);
  br(f, chkStepOut, chkHdr);
  if (precheckDistinct && (outerWritten || innerWritten)) {
    Block* chkStore = f->newBlock(nullptr);
    condBr(f, chkDone, bin(f, chkDone, Op::Eq, IT_W, chkStart, kVal(f, chkDone, 0)), chkStore, oStart, 950);
    stPtr(f, chkStore, kW(f, chkStore, (i64)(uintptr_t)&rt.valArr), arrPtr, TC_EPOCH);
    st(f, chkStore, kW(f, chkStore, (i64)(uintptr_t)&rt.valShape), kW(f, chkStore, elemShape), 4, TC_EPOCH);
    st(f, chkStore, kW(f, chkStore, (i64)(uintptr_t)&rt.valLen), truncW(f, chkStore, endEx), 4, TC_EPOCH);
    stVal(f, chkStore, kW(f, chkStore, (i64)(uintptr_t)&rt.valEpoch), curMetaEp, TC_EPOCH);
    Inst* afl = ldOff(f, chkStore, arrPtr, (i64)offsetof(JSArray, flags), IT_W, 4, false, TC_ARR_HDR);
    stOff(f, chkStore, arrPtr, (i64)offsetof(JSArray, flags), bin(f, chkStore, Op::Or, IT_W, afl, kW(f, chkStore, ARR_VAL_CACHED)), 4, TC_ARR_HDR);
    br(f, chkStore, oStart);
  } else {
    br(f, chkDone, oStart);
  }

  // Outer loop: ZERO guards on arr/bi/bj/shape/flags/epoch!
  if (outVal) {
    outVal->endPc = lp.endPc;
    outVal->arrLoc = arrLoc;
    outVal->boundLocal = lp.boundLocal;
    outVal->boundConst = lp.boundConst;
    outVal->isLe = lp.isLe;
    outVal->elemShape = elemShape;
    outVal->checkedWritable = (outerWritten || innerWritten) && !rt.shapes[elemShape].hasSlowSet;
    stPtr(f, oStart, outVal->validSlot, kW(f, oStart, 1), TC_LOCAL_W);
    stPtr(f, oStart, outVal->arrDataSlot, arrData, TC_LOCAL_W);
    stVal(f, oStart, outVal->bnSlot, bnI, TC_LOCAL_W);
    stVal(f, oStart, outVal->startIvSlot, chkStart, TC_LOCAL_W);
    for (auto& [loc, fv] : invF64) {
      Inst* s = mkEntrySlot(f);
      st(f, oStart, s, fv, 8, TC_LOCAL_F);
      outVal->invNumSlots[loc] = s;
    }
  }
  Inst* iSlot = mkEntrySlot(f);
  Inst* jSlot = mkEntrySlot(f);
  stVal(f, oStart, iSlot, ivI, TC_LOCAL_W);
  Block *oHdr = f->newBlock(nullptr), *oBody = f->newBlock(nullptr),
        *jHdr = f->newBlock(nullptr), *jBody = f->newBlock(nullptr),
        *jStep = f->newBlock(nullptr), *oStep = f->newBlock(nullptr), *oExit = f->newBlock(nullptr);
  br(f, oStart, oHdr);

  Inst* iv = ldVal(f, oHdr, iSlot, TC_LOCAL_W);
  condBr(f, oHdr, bin(f, oHdr, cmpOp, IT_W, iv, bnI), oBody, oExit, 999);

  Inst* biVal = ldVal(f, oBody, elemPtr(f, oBody, arrData, iv, 3), TC_ARR_DATA);
  Inst* biPtr = ptrOf(f, oBody, biVal);

  // Emit outer setup [lp.bodyPc, inLp->headerPc)
  {
    std::vector<Inst*> ost;
    for (u32 pc = lp.bodyPc; pc < inLp->headerPc; pc++) {
      const BcInst& bi = code[pc];
      if (bi.op == BcOp::PushNum) {
        ost.push_back(kF(f, oBody, jf->nums[bi.imm]));
      } else if (bi.op == BcOp::Pop) {
        ost.pop_back();
      } else if (bi.op == BcOp::Dup) {
        ost.push_back(ost.back());
      } else if (bi.op == BcOp::LoadLocal) {
        if (bi.imm == lp.ivLocal)
          ost.push_back(iToF(f, oBody, iv));
        else if (bi.imm == arrLoc || bi.imm == outerObjLoc)
          ost.push_back(nullptr);
        else if (redSlots.count(bi.imm))
          ost.push_back(ld(f, oBody, redSlots[bi.imm], IT_F64, 8, false, TC_LOCAL_F));
        else if (setupSlots.count(bi.imm))
          ost.push_back(ld(f, oBody, setupSlots[bi.imm], IT_F64, 8, false, TC_LOCAL_F));
        else
          ost.push_back(invF64[bi.imm]);
      } else if (bi.op == BcOp::StoreLocal) {
        if (bi.imm == outerObjLoc || bi.imm == inLp->ivLocal)
          continue;
        if (redSlots.count(bi.imm))
          st(f, oBody, redSlots[bi.imm], ost.back(), 8, TC_LOCAL_F);
        else
          st(f, oBody, setupSlots[bi.imm], ost.back(), 8, TC_LOCAL_F);
      } else if (bi.op == BcOp::GetElem) {
        ost.pop_back();
        ost.back() = nullptr;
      } else if (bi.op == BcOp::GetProp) {
        u32 sl = jitUse(jf)->propICs[bi.imm].entries[0].slot;
        Inst* fa = bin(f, oBody, Op::Add, IT_W, biPtr, kW(f, oBody, (i64)(offsetof(JSObject, inlineSlots) + sl * 8)));
        ost.back() = ld(f, oBody, fa, IT_F64, 8, false, shapeSlotTbaa(elemShape, sl));
      } else if (bi.op == BcOp::BinOp) {
        Inst* y = ost.back();
        ost.pop_back();
        ost.back() = emitFpBinOp(f, oBody, bi.imm, IT_F64, ost.back(), y);
      } else if (bi.op == BcOp::UnOp) {
        if (bi.imm == U_NEG)
          ost.back() = un(f, oBody, Op::FNeg, IT_F64, ost.back());
      } else if (bi.op == BcOp::Math) {
        if (bi.imm <= M_CEIL) {
          ost.back() = emitMathOp(f, oBody, bi.imm, IT_F64, ost.back());
        } else {
          Inst* y = ost.back();
          ost.pop_back();
          ost.back() = emitMathOp(f, oBody, bi.imm, IT_F64, ost.back(), y);
        }
      }
    }
  }
  for (u32 sl : outerFieldSlots) {
    Inst* fa = bin(f, oBody, Op::Add, IT_W, biPtr, kW(f, oBody, (i64)(offsetof(JSObject, inlineSlots) + sl * 8)));
    st(f, oBody, promSlots[sl], ld(f, oBody, fa, IT_F64, 8, false, shapeSlotTbaa(elemShape, sl)), 8, TC_LOCAL_F);
  }
  Inst* jInit = jInitFromI ? (jInitOff ? bin(f, oBody, Op::Add, kValTy, iv, kVal(f, oBody, jInitOff)) : iv) : kVal(f, oBody, jInitOff);
  stVal(f, oBody, jSlot, jInit, TC_LOCAL_W);

  // Optional 2-lane lockstep IT_VF64 vector inner j-loop (vsqrtpd + vdivpd on bj0/bj1,
  // exact sequential lane-0/lane-1 updates on promoted outer fields, scalar tail in jHdr)!
  bool canVec2F64 = precheckDistinct && redLocs.empty() && !outerFieldSlots.empty() &&
                    vmSimdF64Lanes(T, VC_FLOAT) >= 2 && T.vec.slp && T.vec.lanes >= 16 &&
                    ((T.vec.caps[IT_VF64 - IT_V8] & (VC_FADD | VC_FMUL | VC_FDIV | VC_FSQRT)) ==
                     (VC_FADD | VC_FMUL | VC_FDIV | VC_FSQRT));
  if (canVec2F64) {
    std::unordered_set<u32> outWrSet(outerWrittenSlots.begin(), outerWrittenSlots.end());
    struct VChk {
      enum K : u8 { VEC,
                    PREF,
                    PUPD,
                    BREF,
                    BUPD,
                    OUTER,
                    INNER,
                    IV } k = VEC;
      u32 sl = 0;
    };
    std::vector<VChk> vst;
    for (u32 pc = inLp->bodyPc; pc < inLp->stepPc && canVec2F64; pc++) {
      const BcInst& bi = code[pc];
      if (bi.op == BcOp::PushNum) {
        vst.push_back({VChk::VEC, 0});
      } else if (bi.op == BcOp::Pop) {
        if (vst.empty())
          canVec2F64 = false;
        else
          vst.pop_back();
      } else if (bi.op == BcOp::Dup) {
        if (vst.empty() || vst.back().k == VChk::PREF || vst.back().k == VChk::PUPD || vst.back().k == VChk::IV)
          canVec2F64 = false;
        else
          vst.push_back(vst.back());
      } else if (bi.op == BcOp::LoadLocal) {
        if (bi.imm == inLp->ivLocal)
          vst.push_back({VChk::IV, 0});
        else if (bi.imm == outerObjLoc)
          vst.push_back({VChk::OUTER, 0});
        else if (bi.imm == innerObjLoc)
          vst.push_back({VChk::INNER, 0});
        else
          vst.push_back({VChk::VEC, 0});
      } else if (bi.op == BcOp::StoreLocal) {
        if (bi.imm == innerObjLoc)
          continue;
        if (vst.empty() || vst.back().k == VChk::PREF || vst.back().k == VChk::PUPD ||
            vst.back().k == VChk::OUTER || vst.back().k == VChk::INNER || vst.back().k == VChk::IV)
          canVec2F64 = false;
        else
          vst.back() = {VChk::VEC, 0};
      } else if (bi.op == BcOp::GetElem) {
        if (vst.size() < 2 || vst.back().k != VChk::IV)
          canVec2F64 = false;
        else {
          vst.pop_back();
          vst.back() = {VChk::INNER, 0};
        }
      } else if (bi.op == BcOp::GetProp) {
        u32 sl = jitUse(jf)->propICs[bi.imm].entries[0].slot;
        if (vst.back().k == VChk::OUTER)
          vst.back() = {VChk::PREF, sl};
        else if (vst.back().k == VChk::INNER)
          vst.back() = {VChk::BREF, sl};
        else
          canVec2F64 = false;
      } else if (bi.op == BcOp::SetProp) {
        u32 sl = jitUse(jf)->propICs[bi.imm].entries[0].slot;
        VChk val = vst.back();
        vst.pop_back();
        VChk obj = vst.back();
        if (obj.k == VChk::OUTER) {
          if (val.k != VChk::PUPD || val.sl != sl)
            canVec2F64 = false;
        } else if (obj.k == VChk::INNER) {
          if (val.k == VChk::PREF || val.k == VChk::PUPD || val.k == VChk::OUTER || val.k == VChk::INNER || val.k == VChk::IV)
            canVec2F64 = false;
        } else {
          canVec2F64 = false;
        }
        vst.back() = {VChk::VEC, 0};
      } else if (bi.op == BcOp::BinOp) {
        VChk rhs = vst.back();
        vst.pop_back();
        VChk lhs = vst.back();
        if (rhs.k == VChk::IV || lhs.k == VChk::IV)
          canVec2F64 = false;
        else if (rhs.k == VChk::PREF && outWrSet.count(rhs.sl))
          canVec2F64 = false;
        else if (rhs.k == VChk::PUPD || lhs.k == VChk::PUPD)
          canVec2F64 = false;
        else if (lhs.k == VChk::PREF && outWrSet.count(lhs.sl))
          if (bi.imm == B_ADD || bi.imm == B_SUB)
            vst.back() = {VChk::PUPD, lhs.sl};
          else
            canVec2F64 = false;
        else if (lhs.k == VChk::BREF && (bi.imm == B_ADD || bi.imm == B_SUB))
          vst.back() = {VChk::BUPD, lhs.sl};
        else
          vst.back() = {VChk::VEC, 0};
      } else if (bi.op == BcOp::UnOp) {
        if (vst.back().k == VChk::PUPD || vst.back().k == VChk::IV || (vst.back().k == VChk::PREF && outWrSet.count(vst.back().sl)))
          canVec2F64 = false;
        else
          vst.back() = {VChk::VEC, 0};
      } else if (bi.op == BcOp::Math) {
        if (bi.imm != M_SQRT || vst.back().k == VChk::PUPD || vst.back().k == VChk::IV || (vst.back().k == VChk::PREF && outWrSet.count(vst.back().sl)))
          canVec2F64 = false;
        else
          vst.back() = {VChk::VEC, 0};
      } else {
        canVec2F64 = false;
      }
    }
    if (!vst.empty())
      canVec2F64 = false;
  }

  if (canVec2F64) {
    usedVec2ObjLoop = true;
    auto emitVecLoop = [&](u32 W, Block* vHdr, Block* nextHdr) __attribute__((noinline, cold)) {
      Block* vBody = f->newBlock(nullptr);
      Inst* jvV = ldVal(f, vHdr, jSlot, TC_LOCAL_W);
      Inst* jvEnd = bin(f, vHdr, Op::Add, kValTy, jvV, kVal(f, vHdr, (i64)(W - 1)));
      condBr(f, vHdr, bin(f, vHdr, cmpOp, IT_W, jvEnd, bnI), vBody, nextHdr, 900);
      Inst* p0A = elemPtr(f, vBody, arrData, jvV, 3);
      Inst* bjPtr[4] = {};
      for (u32 m = 0; m < W; m++)
        bjPtr[m] = ptrOf(f, vBody, m ? ldOffVal(f, vBody, p0A, (i64)m * 8, TC_ARR_DATA) : ldVal(f, vBody, p0A, TC_ARR_DATA));
      auto packField = [&](u32 sl) -> Inst* {
        i64 off = (i64)(offsetof(JSObject, inlineSlots) + sl * 8);
        Inst* vals[4] = {};
        for (u32 m = 0; m < W; m++)
          vals[m] = ldOff(f, vBody, bjPtr[m], off, IT_F64, 8, false, shapeSlotTbaa(elemShape, sl));
        return W == 4 ? vmEmitVPack4(f, vBody, vals[0], vals[1], vals[2], vals[3])
                      : vmEmitVPack2(f, vBody, vals[0], vals[1]);
      };
      struct VE {
        enum K : u8 { VEC,
                      PREF,
                      PUPD,
                      BREF,
                      BUPD,
                      OUTER,
                      INNER } k = VEC;
        Inst* v = nullptr;
        u32 sl = 0;
        u32 sub = 0;
      };
      std::unordered_map<u32, Inst*> vTmp, vSplatSetup, vSplatInv;
      auto toVec = [&](const VE& e) -> Inst* {
        if (e.k == VE::BREF)
          return packField(e.sl);
        if (e.k == VE::BUPD)
          return emitFpBinOp(f, vBody, e.sub, IT_VF64, packField(e.sl), e.v);
        if (e.k == VE::PREF)
          return vmEmitVSplatF64(f, vBody, ld(f, vBody, promSlots[e.sl], IT_F64, 8, false, TC_LOCAL_F));
        return e.v;
      };
      std::vector<VE> vst;
      for (u32 pc = inLp->bodyPc; pc < inLp->stepPc; pc++) {
        const BcInst& bi = code[pc];
        if (bi.op == BcOp::PushNum) {
          vst.push_back({VE::VEC, vmEmitVSplatF64(f, vBody, jf->nums[bi.imm]), 0, 0});
        } else if (bi.op == BcOp::Pop) {
          vst.pop_back();
        } else if (bi.op == BcOp::Dup) {
          vst.push_back(vst.back());
        } else if (bi.op == BcOp::LoadLocal) {
          if (bi.imm == lp.ivLocal) {
            vst.push_back({VE::VEC, vmEmitVSplatF64(f, vBody, iToF(f, vBody, iv)), 0, 0});
          } else if (bi.imm == inLp->ivLocal) {
            vst.push_back({VE::VEC, nullptr, 0, 0});
          } else if (bi.imm == outerObjLoc) {
            vst.push_back({VE::OUTER, nullptr, 0, 0});
          } else if (bi.imm == innerObjLoc) {
            vst.push_back({VE::INNER, nullptr, 0, 0});
          } else if (bi.imm == arrLoc) {
            vst.push_back({VE::VEC, nullptr, 0, 0});
          } else if (setupSlots.count(bi.imm)) {
            auto it = vSplatSetup.find(bi.imm);
            Inst* sp = it != vSplatSetup.end() ? it->second : (vSplatSetup[bi.imm] = vmEmitVSplatF64(f, vBody, ld(f, vBody, setupSlots[bi.imm], IT_F64, 8, false, TC_LOCAL_F)));
            vst.push_back({VE::VEC, sp, 0, 0});
          } else if (tmpSlots.count(bi.imm)) {
            vst.push_back({VE::VEC, vTmp[bi.imm], 0, 0});
          } else {
            auto it = vSplatInv.find(bi.imm);
            Inst* sp = it != vSplatInv.end() ? it->second : (vSplatInv[bi.imm] = vmEmitVSplatF64(f, vBody, invF64[bi.imm]));
            vst.push_back({VE::VEC, sp, 0, 0});
          }
        } else if (bi.op == BcOp::StoreLocal) {
          if (bi.imm == innerObjLoc)
            continue;
          Inst* vv = toVec(vst.back());
          vTmp[bi.imm] = vv;
          vst.back() = {VE::VEC, vv, 0, 0};
        } else if (bi.op == BcOp::GetElem) {
          vst.pop_back();
          vst.back() = {VE::INNER, nullptr, 0, 0};
        } else if (bi.op == BcOp::GetProp) {
          u32 sl = jitUse(jf)->propICs[bi.imm].entries[0].slot;
          vst.back() = vst.back().k == VE::OUTER ? VE{VE::PREF, nullptr, sl, 0} : VE{VE::BREF, nullptr, sl, 0};
        } else if (bi.op == BcOp::SetProp) {
          u32 sl = jitUse(jf)->propICs[bi.imm].entries[0].slot;
          VE val = vst.back();
          vst.pop_back();
          VE obj = vst.back();
          if (obj.k == VE::OUTER) {
            st(f, vBody, promSlots[sl], val.v, 8, TC_LOCAL_F);
          } else {
            i64 off = (i64)(offsetof(JSObject, inlineSlots) + sl * 8);
            if (val.k == VE::BUPD && val.sl == sl) {
              for (u32 m = 0; m < W; m++) {
                Inst* fm = ldOff(f, vBody, bjPtr[m], off, IT_F64, 8, false, shapeSlotTbaa(elemShape, sl));
                stOff(f, vBody, bjPtr[m], off, emitFpBinOp(f, vBody, val.sub, IT_F64, fm, vmEmitVExtract(f, vBody, val.v, m)), 8, shapeSlotTbaa(elemShape, sl));
              }
            } else {
              Inst* vv = toVec(val);
              for (u32 m = 0; m < W; m++)
                stOff(f, vBody, bjPtr[m], off, vmEmitVExtract(f, vBody, vv, m), 8, shapeSlotTbaa(elemShape, sl));
            }
          }
          vst.back() = {VE::VEC, nullptr, 0, 0};
        } else if (bi.op == BcOp::BinOp) {
          VE rhs = vst.back();
          vst.pop_back();
          VE lhs = vst.back();
          if (lhs.k == VE::PREF && (bi.imm == B_ADD || bi.imm == B_SUB) &&
              std::find(outerWrittenSlots.begin(), outerWrittenSlots.end(), lhs.sl) != outerWrittenSlots.end()) {
            Inst* rv = toVec(rhs);
            Inst* acc = ld(f, vBody, promSlots[lhs.sl], IT_F64, 8, false, TC_LOCAL_F);
            for (u32 m = 0; m < W; m++)
              acc = emitFpBinOp(f, vBody, bi.imm, IT_F64, acc, vmEmitVExtract(f, vBody, rv, m));
            vst.back() = {VE::PUPD, acc, lhs.sl, bi.imm};
          } else if (lhs.k == VE::BREF && (bi.imm == B_ADD || bi.imm == B_SUB)) {
            vst.back() = {VE::BUPD, toVec(rhs), lhs.sl, bi.imm};
          } else {
            vst.back() = {VE::VEC, emitFpBinOp(f, vBody, bi.imm, IT_VF64, toVec(lhs), toVec(rhs)), 0, 0};
          }
        } else if (bi.op == BcOp::UnOp) {
          if (bi.imm == U_NEG)
            vst.back() = {VE::VEC, un(f, vBody, Op::FNeg, IT_VF64, toVec(vst.back())), 0, 0};
        } else if (bi.op == BcOp::Math) {
          vst.back() = {VE::VEC, un(f, vBody, Op::FSqrt, IT_VF64, toVec(vst.back())), 0, 0};
        }
      }
      stVal(f, vBody, jSlot, bin(f, vBody, Op::Add, kValTy, jvV, kVal(f, vBody, (i64)W)), TC_LOCAL_W);
      br(f, vBody, vHdr);
    };
    Block* v2Hdr = f->newBlock(nullptr);
    br(f, oBody, v2Hdr);
    emitVecLoop(2, v2Hdr, jHdr);
  } else {
    br(f, oBody, jHdr);
  }

  // Inner loop: pure integer compare, direct ptr load, ZERO shape/tag/flags guards!
  Inst* jv = ldVal(f, jHdr, jSlot, TC_LOCAL_W);
  condBr(f, jHdr, bin(f, jHdr, cmpOp, IT_W, jv, bnI), jBody, oStep, 999);
  Inst* bjVal = ldVal(f, jBody, elemPtr(f, jBody, arrData, jv, 3), TC_ARR_DATA);
  Inst* bjPtr = ptrOf(f, jBody, bjVal);

  auto emitInner = [&](Block* b, bool useProm) {
    struct EItem {
      Inst* val = nullptr;
      u8 objK = 0;  // 0=num, 1=outer, 2=inner
    };
    std::vector<EItem> est;
    for (u32 pc = inLp->bodyPc; pc < inLp->stepPc; pc++) {
      const BcInst& bi = code[pc];
      if (bi.op == BcOp::PushNum) {
        est.push_back({kF(f, b, jf->nums[bi.imm]), 0});
      } else if (bi.op == BcOp::Pop) {
        est.pop_back();
      } else if (bi.op == BcOp::Dup) {
        est.push_back(est.back());
      } else if (bi.op == BcOp::LoadLocal) {
        if (bi.imm == lp.ivLocal)
          est.push_back({iToF(f, b, iv), 0});
        else if (bi.imm == inLp->ivLocal)
          est.push_back({iToF(f, b, jv), 0});
        else if (bi.imm == outerObjLoc)
          est.push_back({nullptr, 1});
        else if (bi.imm == innerObjLoc)
          est.push_back({nullptr, 2});
        else if (bi.imm == arrLoc)
          est.push_back({nullptr, 0});
        else if (redSlots.count(bi.imm))
          est.push_back({ld(f, b, redSlots[bi.imm], IT_F64, 8, false, TC_LOCAL_F), 0});
        else if (setupSlots.count(bi.imm))
          est.push_back({ld(f, b, setupSlots[bi.imm], IT_F64, 8, false, TC_LOCAL_F), 0});
        else if (tmpSlots.count(bi.imm))
          est.push_back({ld(f, b, tmpSlots[bi.imm], IT_F64, 8, false, TC_LOCAL_F), 0});
        else
          est.push_back({invF64[bi.imm], 0});
      } else if (bi.op == BcOp::StoreLocal) {
        if (bi.imm == innerObjLoc)
          continue;
        Inst* v = est.back().val;
        if (redSlots.count(bi.imm))
          st(f, b, redSlots[bi.imm], v, 8, TC_LOCAL_F);
        else
          st(f, b, tmpSlots[bi.imm], v, 8, TC_LOCAL_F);
      } else if (bi.op == BcOp::GetElem) {
        est.pop_back();
        est.back() = {nullptr, 2};
      } else if (bi.op == BcOp::GetProp) {
        u32 sl = jitUse(jf)->propICs[bi.imm].entries[0].slot;
        u8 ok = est.back().objK;
        if (ok == 1 && useProm) {
          est.back() = {ld(f, b, promSlots[sl], IT_F64, 8, false, TC_LOCAL_F), 0};
        } else {
          Inst* base = (ok == 1) ? biPtr : bjPtr;
          Inst* fa = bin(f, b, Op::Add, IT_W, base, kW(f, b, (i64)(offsetof(JSObject, inlineSlots) + sl * 8)));
          est.back() = {ld(f, b, fa, IT_F64, 8, false, shapeSlotTbaa(elemShape, sl)), 0};
        }
      } else if (bi.op == BcOp::SetProp) {
        u32 sl = jitUse(jf)->propICs[bi.imm].entries[0].slot;
        Inst* v = est.back().val;
        est.pop_back();
        u8 ok = est.back().objK;
        if (ok == 1 && useProm) {
          st(f, b, promSlots[sl], v, 8, TC_LOCAL_F);
        } else {
          Inst* base = (ok == 1) ? biPtr : bjPtr;
          Inst* fa = bin(f, b, Op::Add, IT_W, base, kW(f, b, (i64)(offsetof(JSObject, inlineSlots) + sl * 8)));
          st(f, b, fa, v, 8, shapeSlotTbaa(elemShape, sl));
        }
        est.back() = {v, 0};
      } else if (bi.op == BcOp::BinOp) {
        Inst* y = est.back().val;
        est.pop_back();
        est.back() = {emitFpBinOp(f, b, bi.imm, IT_F64, est.back().val, y), 0};
      } else if (bi.op == BcOp::UnOp) {
        if (bi.imm == U_NEG)
          est.back().val = un(f, b, Op::FNeg, IT_F64, est.back().val);
      } else if (bi.op == BcOp::Math) {
        if (bi.imm <= M_CEIL) {
          est.back() = {emitMathOp(f, b, bi.imm, IT_F64, est.back().val), 0};
        } else {
          Inst* y = est.back().val;
          est.pop_back();
          est.back() = {emitMathOp(f, b, bi.imm, IT_F64, est.back().val, y), 0};
        }
      }
    }
  };

  if (needPromAlias && !precheckDistinct) {
    Block *fastJ = f->newBlock(nullptr), *aliasJ = f->newBlock(nullptr);
    condBr(f, jBody, bin(f, jBody, Op::Ne, IT_W, bjPtr, biPtr), fastJ, aliasJ, 999);
    emitInner(fastJ, true);
    br(f, fastJ, jStep);
    // Exact fallback when arr[i] === arr[j] (duplicate object pointer in array)
    for (u32 sl : outerWrittenSlots) {
      Inst* fa = bin(f, aliasJ, Op::Add, IT_W, biPtr, kW(f, aliasJ, (i64)(offsetof(JSObject, inlineSlots) + sl * 8)));
      st(f, aliasJ, fa, ld(f, aliasJ, promSlots[sl], IT_F64, 8, false, TC_LOCAL_F), 8, shapeSlotTbaa(elemShape, sl));
    }
    emitInner(aliasJ, false);
    for (u32 sl : outerFieldSlots) {
      Inst* fa = bin(f, aliasJ, Op::Add, IT_W, biPtr, kW(f, aliasJ, (i64)(offsetof(JSObject, inlineSlots) + sl * 8)));
      st(f, aliasJ, promSlots[sl], ld(f, aliasJ, fa, IT_F64, 8, false, shapeSlotTbaa(elemShape, sl)), 8, TC_LOCAL_F);
    }
    br(f, aliasJ, jStep);
  } else {
    emitInner(jBody, true);
    br(f, jBody, jStep);
  }

  stVal(f, jStep, jSlot, bin(f, jStep, Op::Add, kValTy, jv, kVal(f, jStep, 1)), TC_LOCAL_W);
  br(f, jStep, jHdr);

  for (u32 sl : outerWrittenSlots) {
    Inst* fa = bin(f, oStep, Op::Add, IT_W, biPtr, kW(f, oStep, (i64)(offsetof(JSObject, inlineSlots) + sl * 8)));
    st(f, oStep, fa, ld(f, oStep, promSlots[sl], IT_F64, 8, false, TC_LOCAL_F), 8, shapeSlotTbaa(elemShape, sl));
  }
  stVal(f, oStep, iSlot, bin(f, oStep, Op::Add, kValTy, iv, kVal(f, oStep, 1)), TC_LOCAL_W);
  Block* oStepOut = oStep;
  emitDeadlineTick(f, oStepOut, 0x3F);
  br(f, oStepOut, oHdr);

  for (u32 loc : redLocs)
    storeBackLocalF64(f, oExit, loc, ld(f, oExit, redSlots[loc], IT_F64, 8, false, TC_LOCAL_F), localPtrs, numLoc, intLoc);
  storeBackLocalInt(f, oExit, lp.ivLocal, ldVal(f, oExit, iSlot, TC_LOCAL_W), localPtrs, numLoc, intLoc);
  br(f, oExit, endBlk);
  return true;
}

int JitLower::stackDelta(const JSProto* jf, const BcInst& in) {
  switch (in.op) {
  case BcOp::PushNum:
  case BcOp::PushVal:
  case BcOp::PushThis:
  case BcOp::Dup:
  case BcOp::LoadLocal:
  case BcOp::LoadCell:
  case BcOp::LoadUpval:
  case BcOp::LoadGlobal:
  case BcOp::GetThrown:
  case BcOp::Closure:
  case BcOp::GetSuperProp:
  case BcOp::GetNewTarget:
  case BcOp::DelGlobal:
  case BcOp::NewRegex: return 1;
  case BcOp::Dup2: return 2;
  case BcOp::Pop:
  case BcOp::Switch:
  case BcOp::BinOp:
  case BcOp::SetClassProto:
  case BcOp::SetProp:
  case BcOp::GetElem:
  case BcOp::ArgsElem:
  case BcOp::DelElem:
  case BcOp::ArrPush:
  case BcOp::CopyProps:
  case BcOp::DefAccessor:
  case BcOp::DirectEval:
  case BcOp::IterTrack: return -1;
  case BcOp::SetElem:
  case BcOp::DefAccessorDyn: return -2;
  case BcOp::NewObj: return 1 - (int)jf->objLits[in.imm].size();
  case BcOp::NewArr:
  case BcOp::Concat: return 1 - (int)in.imm;
  case BcOp::CallVal:
  case BcOp::Construct: return -(int)in.aux;
  case BcOp::CallMethod: return -1 - (int)in.aux;
  case BcOp::CallSuper: return -(int)in.imm;
  case BcOp::CallSpread: return -2;
  case BcOp::Math: return in.imm <= M_CLZ32 ? 0 : -1;
  default: return 0;
  }
}

[[gnu::cold]] bool JitLower::protoReturnsBool(const JSProto* p, const JSRuntime* rtPtr,
                                           std::vector<std::pair<u32, u64>>* watchBools) {
  if (!p || p->code.empty() || p->code.size() > 64u || p->hasTry || p->isGen || p->isAsync)
    return false;
  u32 n = (u32)p->code.size();
  std::vector<u8> ldr(n, 0);
  ldr[0] = 1;
  for (u32 k = 0; k < n; k++) {
    BcOp op = p->code[k].op;
    if (op == BcOp::Jmp || op == BcOp::JmpFalse || op == BcOp::JmpTrue || op == BcOp::JmpNotNullish) {
      if (p->code[k].imm < n)
        ldr[p->code[k].imm] = 1;
      if (k + 1 < n)
        ldr[k + 1] = 1;
    } else if (op == BcOp::Switch) {
      return false;
    }
  }
  std::vector<u8> st(n, 0), seen(n, 0);
  seen[0] = 1;
  bool hasRet = false;
  for (int it = 0, chg = 1; chg && it < 8; it++) {
    chg = 0;
    for (u32 s = 0; s < n; s++) {
      if (!ldr[s] || !seen[s])
        continue;
      std::vector<u8> stk;
      if (st[s] == 1)
        stk.push_back(1);
      else if (st[s] == 2)
        stk.push_back(0);
      auto popB = [&]() -> u8 {
        if (stk.empty())
          return 0;
        u8 v = stk.back();
        stk.pop_back();
        return v;
      };
      auto mergeB = [&](u32 dst, u8 v) {
        if (dst >= n)
          return;
        if (!seen[dst]) {
          seen[dst] = 1;
          st[dst] = v;
          chg = 1;
        } else if (st[dst] != v && st[dst] != 2) {
          st[dst] = 2;
          chg = 1;
        }
      };
      for (u32 pc = s; pc < n; pc++) {
        if (pc > s && ldr[pc]) {
          mergeB(pc, stk.empty() ? 0 : (stk.back() ? 1 : 2));
          break;
        }
        const BcInst& in = p->code[pc];
        if (in.op == BcOp::Ret) {
          if (stk.empty() || !stk.back())
            return false;
          hasRet = true;
          break;
        }
        if (in.op == BcOp::Throw)
          break;
        if (in.op == BcOp::Dup)
          stk.push_back(stk.empty() ? 0 : stk.back());
        else if (in.op == BcOp::Pop)
          popB();
        else if (in.op == BcOp::PushVal) {
          JSVal v = p->vals[in.imm];
          stk.push_back((v == JS_TRUE || v == JS_FALSE) ? 1 : 0);
        } else if (in.op == BcOp::BinOp) {
          popB();
          popB();
          stk.push_back((in.imm >= B_EQ && in.imm <= B_FORIN) ? 1 : 0);
        } else if (in.op == BcOp::UnOp) {
          popB();
          stk.push_back(in.imm == U_NOT ? 1 : 0);
        } else if (in.op == BcOp::GetProp && rtPtr && watchBools) {
          popB();
          const PropIC& gic = p->propICs[in.imm];
          bool allBool = !gic.mega && gic.count > 0;
          for (u8 gi = 0; allBool && gi < gic.count; gi++) {
            const PropICEntry& ge = gic.entries[gi];
            if (ge.kind != PK_OWN || ge.slot >= 64u || (rtPtr->shapes[ge.shapeId].nonBoolMask & (1ULL << ge.slot)))
              allBool = false;
          }
          if (allBool) {
            for (u8 gi = 0; gi < gic.count; gi++)
              watchBools->push_back({gic.entries[gi].shapeId, 1ULL << gic.entries[gi].slot});
            stk.push_back(1);
          } else {
            stk.push_back(0);
          }
        } else if (in.op == BcOp::Jmp) {
          mergeB(in.imm, stk.empty() ? 0 : (stk.back() ? 1 : 2));
          break;
        } else if (in.op == BcOp::JmpFalse || in.op == BcOp::JmpTrue || in.op == BcOp::JmpNotNullish) {
          popB();
          u8 tv = stk.empty() ? 0 : (stk.back() ? 1 : 2);
          mergeB(in.imm, tv);
          mergeB(pc + 1, tv);
          break;
        } else {
          int d = stackDelta(p, in);
          while (d < 0 && !stk.empty()) {
            stk.pop_back();
            d++;
          }
          if (d > 0)
            for (int j = 0; j < d; j++)
              stk.push_back(0);
          else if (!stk.empty() && in.op != BcOp::StoreLocal && in.op != BcOp::StoreCell &&
                   in.op != BcOp::StoreUpval && in.op != BcOp::StoreGlobal)
            stk.back() = 0;
        }
      }
    }
  }
  return hasRet;
}

bool JitLower::arrProtoClean() const {
  auto isNumKey = [&](u32 pid) -> bool {
    if (pid >= rt.propNames.size())
      return true;
    const std::string& nm = rt.propNames[pid];
    return !nm.empty() && ((nm[0] >= '0' && nm[0] <= '9') || nm[0] == '-' || nm == "NaN" || nm == "Infinity");
  };
  auto chkObj = [&](JSObject* o) -> bool {
    if (!o || (o->flags & OBJ_PROXY))
      return false;
    if (o->flags & OBJ_DICT) {
      JSDict* d = (JSDict*)o->slots;
      for (u32 i = 0; i < d->cap; i++)
        if (d->tbl[i].pid != JSDict::EMPTY && d->tbl[i].pid != JSDict::TOMB && isNumKey(d->tbl[i].pid))
          return false;
    } else {
      for (u32 pid : rt.shapes[o->shapeId].propOrder)
        if (isNumKey(pid))
          return false;
    }
    if (o->flags & OBJ_HAS_ACC) {
      if (auto it = rt.accessors.find(o); it != rt.accessors.end())
        for (auto& [pid, _] : it->second)
          if (isNumKey(pid))
            return false;
    }
    return true;
  };
  return rt.arrProto && rt.objProto && rt.arrProto->proto == rt.objProto && rt.objProto->proto == nullptr &&
         chkObj(rt.arrProto) && chkObj(rt.objProto);
}

bool JitLower::noHeapArrStore(const JSProto* p) {
  const auto& c = p->code;
  u32 n = (u32)c.size();
  for (u32 k = 0; k < n; k++) {
    BcOp op = c[k].op;
    switch (op) {
    case BcOp::LoadLocal:
    case BcOp::StoreLocal:
    case BcOp::LoadUpval:
    case BcOp::PushNum:
    case BcOp::PushThis:
    case BcOp::Pop:
    case BcOp::Dup:
    case BcOp::Dup2:
    case BcOp::Swap:
    case BcOp::BinOp:
    case BcOp::UnOp:
    case BcOp::Math:
    case BcOp::Jmp:
    case BcOp::JmpFalse:
    case BcOp::JmpTrue:
    case BcOp::JmpNotNullish:
    case BcOp::Switch:
    case BcOp::Ret:
    case BcOp::GetElem:
    case BcOp::SetElem:
      if (op == BcOp::BinOp && (c[k].imm >= B_INSTANCEOF))
        return false;
      break;
    case BcOp::PushVal:
      if (isHeapVal(p->vals[c[k].imm]))
        return false;
      break;
    default:
      return false;
    }
  }
  return true;
}

// Find the bytecode pc in the same basic block that pops the stack value produced at prodPc (or UINT32_MAX).
u32 JitLower::findBlockConsumer(const JSProto* jf, const std::vector<bool>& leader, u32 prodPc) {
  const auto& c = jf->code;
  u32 n = (u32)c.size();
  int d = 0;
  for (u32 q = prodPc + 1; q < n && !leader[q]; q++) {
    const BcInst& bi = c[q];
    int pops = 0;
    switch (bi.op) {
    case BcOp::BinOp: pops = 2; break;
    case BcOp::UnOp: pops = 1; break;
    case BcOp::Math: pops = (bi.imm > M_CLZ32) ? 2 : 1; break;
    case BcOp::StoreLocal:
      if (d == 0)
        return q;
      pops = 0;
      break;
    case BcOp::Pop:
    case BcOp::JmpFalse:
    case BcOp::JmpTrue:
    case BcOp::JmpNotNullish:
    case BcOp::Switch:
    case BcOp::Ret:
    case BcOp::Throw: pops = 1; break;
    case BcOp::GetElem:
    case BcOp::ArgsElem: pops = 2; break;
    case BcOp::SetElem: pops = 3; break;
    case BcOp::GetProp:
    case BcOp::ArgsLen: pops = 1; break;
    case BcOp::SetProp: pops = 2; break;
    case BcOp::Dup:
      if (d == 0)
        return UINT32_MAX;
      pops = 0;
      break;
    case BcOp::Dup2:
    case BcOp::Swap:
      if (d <= 1)
        return UINT32_MAX;
      pops = 0;
      break;
    case BcOp::Jmp: return UINT32_MAX;
    default: {
      int del = stackDelta(jf, bi);
      if (del < 0 && d + del < 0)
        return q;
      d += del;
      continue;
    }
    }
    if (d < pops)
      return q;
    if (bi.op == BcOp::JmpFalse || bi.op == BcOp::JmpTrue || bi.op == BcOp::JmpNotNullish ||
        bi.op == BcOp::Switch || bi.op == BcOp::Ret || bi.op == BcOp::Throw)
      return UINT32_MAX;
    d += stackDelta(jf, bi);
  }
  return UINT32_MAX;
}

// Unified forward lattice pass inferring TypedArray, exact-int/TA-int, f64-number, and bool locals in one pass.
// The number of the try around each instruction that is reached, for JSProto::tryRegions; ~0u elsewhere.
// Empty if the operands or the try at an instruction depend on the way to it
std::vector<u32> JitLower::findTryRegions(const JSProto* p, std::vector<JSProto::TryRegion>& regions) {
  const u32 n = (u32)p->code.size();
  regions.clear();
  for (u32 pc = 0; pc < n; pc++)
    if (p->code[pc].op == BcOp::PushTry)
      regions.push_back({pc, p->code[pc].imm, 0, 0});
  std::vector<int> dep(n, -1);
  std::vector<u32> at(n, ~0u), wl = {0u};
  dep[0] = 0;
  at[0] = 0;
  bool ok = true;
  const auto go = [&](u32 t, int d, u32 region) {
    if (t >= n || d < 0) {
      ok = false;
    } else if (dep[t] < 0) {
      dep[t] = d;
      at[t] = region;
      wl.push_back(t);
    } else if (dep[t] != d || at[t] != region) {
      ok = false;
    }
  };
  while (ok && !wl.empty()) {
    const u32 pc = wl.back();
    wl.pop_back();
    const int d = dep[pc];
    const u32 region = at[pc];
    const BcInst& in = p->code[pc];
    if (in.op == BcOp::PushTry) {
      const auto it = std::lower_bound(regions.begin(), regions.end(), pc, [](const JSProto::TryRegion& t, u32 x) { return t.pushPc < x; });
      it->outer = region;
      it->depth = region ? regions[region - 1].depth + 1 : 1;
      ok = d == 0;
      go(in.imm, 0, region);
      go(pc + 1, d, (u32)(it - regions.begin()) + 1);
    } else if (in.op == BcOp::PopTry) {
      if ((ok = region != 0))
        go(pc + 1, d, regions[region - 1].outer);
    } else if (in.op == BcOp::Jmp) {
      go(in.imm, d, region);
    } else if (in.op == BcOp::Switch) {
      for (u32 t : p->switches[in.imm].uniqueTargets)
        go(t, d - 1, region);
    } else if (in.op == BcOp::JmpFalse || in.op == BcOp::JmpTrue || in.op == BcOp::JmpNotNullish) {
      go(in.imm, d - 1, region);
      go(pc + 1, d - 1, region);
    } else if (in.op != BcOp::Ret && in.op != BcOp::Throw) {
      go(pc + 1, d + stackDelta(p, in), region);
    }
  }
  if (!ok)
    at.clear();
  return at;
}

// The only outermost PushTry, if it runs once at most; otherwise UINT32_MAX
u32 JitLower::findSingleTry(const JSProto* p, const std::vector<JSProto::TryRegion>& regions) {
  u32 at = UINT32_MAX;
  for (const JSProto::TryRegion& t : regions)
    if (t.depth == 1 && std::exchange(at, t.pushPc) != UINT32_MAX)
      return UINT32_MAX;
  if (at == UINT32_MAX)
    return at;
  std::vector<bool> seen(p->code.size(), false);
  std::vector<u32> wl;
  const auto go = [&](u32 t) {
    if (t < seen.size() && !seen[t]) {
      seen[t] = true;
      wl.push_back(t);
    }
  };
  go(at + 1);
  go(p->code[at].imm);
  while (!wl.empty()) {
    const u32 pc = wl.back();
    const BcInst& in = p->code[pc];
    wl.pop_back();
    if (in.op == BcOp::Switch)
      for (u32 t : p->switches[in.imm].uniqueTargets)
        go(t);
    if (in.op == BcOp::Jmp || in.op == BcOp::JmpFalse || in.op == BcOp::JmpTrue || in.op == BcOp::JmpNotNullish || in.op == BcOp::PushTry)
      go(in.imm);
    if (in.op != BcOp::Jmp && in.op != BcOp::Switch && in.op != BcOp::Ret && in.op != BcOp::Throw)
      go(pc + 1);
  }
  return seen[at] ? UINT32_MAX : at;
}

// For each PushTry the locals that the interpreter may read when an error goes to its handler; of 64 locals at most
std::vector<u64> JitLower::localsOfHandlers(const JSProto* jf) {
  const auto& code = jf->code;
  const u32 n = (u32)code.size();
  std::vector<u64> live(n + 1, 0);
  const auto at = [&](u32 pc) { return live[std::min(pc, n)]; };
  for (bool chg = true; chg;) {
    chg = false;
    for (u32 pc = n; pc-- > 0;) {
      const BcInst& in = code[pc];
      u64 v = in.op == BcOp::Jmp || in.op == BcOp::Ret || in.op == BcOp::Throw ? 0 : at(in.op == BcOp::Switch ? jf->switches[in.imm].defPc : pc + 1);
      if (in.op == BcOp::Switch)
        for (u32 t : jf->switches[in.imm].uniqueTargets)
          v |= at(t);
      else if (in.op == BcOp::Jmp || in.op == BcOp::JmpFalse || in.op == BcOp::JmpTrue || in.op == BcOp::JmpNotNullish || in.op == BcOp::PushTry)
        v |= at(in.imm);
      else if ((in.op == BcOp::StoreLocal || in.op == BcOp::AllocUpval) && in.imm < 64)
        v &= ~(1ULL << in.imm);
      else if ((in.op == BcOp::LoadLocal || in.op == BcOp::LoadCell || in.op == BcOp::StoreCell) && in.imm < 64)
        v |= 1ULL << in.imm;
      else if (in.op == BcOp::Closure)
        for (const UpvalDesc& d : jf->subProtos[in.imm]->upvalDescs)
          if (d.inLocal && d.idx < 64)
            v |= 1ULL << d.idx;
      chg |= v != live[pc];
      live[pc] = v;
    }
  }
  std::vector<u64> out(n, 0);
  for (u32 pc = 0; pc < n; pc++)
    if (code[pc].op == BcOp::PushTry)
      out[pc] = at(code[pc].imm);
  return out;
}

[[gnu::cold]] auto JitLower::inferLocalTypes(const JSProto* jf, bool hasBigInt, u32 assumedNumParams,
                                                u32 entryNumArrMask, u32 coercedI32Params,
                                                const std::unordered_map<u32, u8>* globalTaKinds,
                                                const std::unordered_map<u32, u8>* upvalTaKinds,
                                                u64 hoistedIntUvMask, u32 assumedI32Params,
                                                u64 pureIntArrLocMask, JSRuntime* rtPtr,
                                                bool allowWasmI32, bool specTaInBounds,
                                                const std::unordered_set<u32>* specI32Globals,
                                                const std::unordered_set<u32>* specNumGlobals,
                                                bool specWatchedNumProps) -> LocalTypes {
  u32 n = (u32)jf->code.size(), nl = jf->nlocals;
  LocalTypes out{std::vector<bool>(nl, false), std::vector<u8>(nl, 0x7f), std::vector<u8>(nl, IL_NONE),
                 std::vector<bool>(nl, false), std::vector<u8>(nl, 64), std::vector<u8>(nl, 0), 0u, 0u, 0u};
  if (nl == 0 || n == 0)
    return out;

  std::vector<bool> bad(nl, false), taBad(nl, false), taSeen(nl, false), leader(n, false);
  std::vector<u32> storeCnt(nl, 0), defPc(nl, UINT32_MAX);
  leader[0] = true;
  for (u32 i = 0; i < jf->nparams && i < nl; i++) {
    taBad[i] = true;
    if (i >= 32 || !((assumedNumParams | coercedI32Params | assumedI32Params) & (1u << i)))
      bad[i] = true;
  }
  std::vector<JSProto::TryRegion> regions;
  const std::vector<u32> regionAt = jf->hasTry ? findTryRegions(jf, regions) : std::vector<u32>();
  for (u32 pc = 0; pc < n; pc++) {
    const BcInst& in = jf->code[pc];
    if (in.op == BcOp::Jmp || in.op == BcOp::JmpFalse || in.op == BcOp::JmpTrue || in.op == BcOp::JmpNotNullish || in.op == BcOp::PushTry) {
      if (in.imm < n)
        leader[in.imm] = true;
      if (pc + 1 < n)
        leader[pc + 1] = true;
    } else if (in.op == BcOp::Switch) {
      for (u32 t : jf->switches[in.imm].uniqueTargets)
        if (t < n)
          leader[t] = true;
      if (pc + 1 < n)
        leader[pc + 1] = true;
    } else if ((in.op == BcOp::Ret || in.op == BcOp::Throw) && pc + 1 < n) {
      leader[pc + 1] = true;
    } else if (in.op == BcOp::PopTry && pc + 1 < n) {
      leader[pc + 1] = true;
    }
    if (in.op == BcOp::AllocUpval || in.op == BcOp::LoadCell || in.op == BcOp::StoreCell) {
      bad[in.imm] = taBad[in.imm] = true;
    } else if (in.op == BcOp::CollectRest) {
      bad[in.aux] = taBad[in.aux] = true;
    } else if (in.op == BcOp::MakeArguments) {
      bad[in.imm] = taBad[in.imm] = true;
    } else if (in.op == BcOp::StoreLocal) {
      storeCnt[in.imm]++;
      defPc[in.imm] = pc;
      if (pc > 0 && jf->code[pc - 1].op == BcOp::NewTyped && jf->code[pc - 1].imm <= TA_I8) {
        u8 k = (u8)jf->code[pc - 1].imm;
        if (!taSeen[in.imm]) {
          taSeen[in.imm] = true;
          out.taLoc[in.imm] = k;
        } else if (out.taLoc[in.imm] != k) {
          taBad[in.imm] = true;
        }
      } else {
        taBad[in.imm] = true;
      }
    }
  }
  // Mark TypedArray locals proven initialized before any use (entry block or single dominating def)
  std::vector<bool> taDom(nl, false), loadedBefore(nl, false);
  for (u32 pc = 0; pc < n; pc++) {
    if (pc > 0 && leader[pc])
      break;
    const BcInst& in = jf->code[pc];
    if (in.op == BcOp::LoadLocal && !taDom[in.imm])
      loadedBefore[in.imm] = true;
    if (in.op == BcOp::StoreLocal && !taBad[in.imm] && taSeen[in.imm] && !loadedBefore[in.imm])
      taDom[in.imm] = true;
    if (in.op == BcOp::Jmp || in.op == BcOp::JmpFalse || in.op == BcOp::JmpTrue ||
        in.op == BcOp::JmpNotNullish || in.op == BcOp::Switch || in.op == BcOp::Ret || in.op == BcOp::Throw || in.op == BcOp::PushTry)
      break;
  }
  for (u32 i = 0; i < nl; i++) {
    if (taBad[i] || !taSeen[i] || taDom[i] || storeCnt[i] != 1)
      continue;
    u32 dp = defPc[i];
    bool dom = true;
    for (u32 pc = 0; pc < n && dom; pc++) {
      const BcInst& in = jf->code[pc];
      if (in.op == BcOp::LoadLocal && in.imm == i && pc < dp)
        dom = false;
      if (in.op == BcOp::Jmp || in.op == BcOp::JmpFalse || in.op == BcOp::JmpTrue || in.op == BcOp::JmpNotNullish || in.op == BcOp::PushTry) {
        if ((pc < dp && in.imm > dp) || (pc > dp && in.imm <= dp))
          dom = false;
      } else if (in.op == BcOp::Switch) {
        for (u32 t : jf->switches[in.imm].uniqueTargets)
          if ((pc < dp && t > dp) || (pc > dp && t <= dp))
            dom = false;
      }
    }
    if (dom)
      taDom[i] = true;
  }
  for (u32 i = 0; i < nl; i++)
    if (taBad[i] || !taSeen[i])
      out.taLoc[i] = 0x7f;
    else if (taDom[i] && !jf->hasTry)
      out.taLoc[i] |= 0x80;
  // Propagate proven TypedArray types through single-def copy / IterStart temps (e.g. `for (const x of f64)`!)
  for (u32 pc = 0; pc < n; pc++) {
    const BcInst& in = jf->code[pc];
    if (in.op != BcOp::StoreLocal || out.taLoc[in.imm] != 0x7f || storeCnt[in.imm] != 1)
      continue;
    u32 srcLoc = UINT32_MAX;
    if (pc >= 2 && jf->code[pc - 1].op == BcOp::IterStart && jf->code[pc - 2].op == BcOp::LoadLocal)
      srcLoc = jf->code[pc - 2].imm;
    else if (pc >= 1 && jf->code[pc - 1].op == BcOp::LoadLocal)
      srcLoc = jf->code[pc - 1].imm;
    if (srcLoc < nl && (out.taLoc[srcLoc] & 0x7f) <= TA_I8)
      out.taLoc[in.imm] = out.taLoc[srcLoc] & 0x7f;
  }

  // Locals whose every LoadLocal is strictly consumed by numeric arithmetic (so undefined -> NaN is exact)
  std::vector<bool> strictNumUseLoc(nl, !hasBigInt && entryNumArrMask != 0);
  if (!hasBigInt && entryNumArrMask != 0) {
    for (u32 i = 0; i < jf->nparams && i < nl; i++)
      strictNumUseLoc[i] = false;
    for (u32 pc = 0; pc < n; pc++) {
      const BcInst& in = jf->code[pc];
      if (in.op == BcOp::AllocUpval || in.op == BcOp::LoadCell || in.op == BcOp::StoreCell || in.op == BcOp::MakeArguments)
        strictNumUseLoc[in.imm] = false;
      else if (in.op == BcOp::CollectRest)
        strictNumUseLoc[in.aux] = false;
      else if (in.op == BcOp::LoadLocal && strictNumUseLoc[in.imm]) {
        u32 cp = findBlockConsumer(jf, leader, pc);
        bool ok = false;
        if (cp < n) {
          const BcInst& cb = jf->code[cp];
          if (cb.op == BcOp::BinOp && ((cb.imm >= B_SUB && cb.imm <= B_USHR) || (cb.imm >= B_LT && cb.imm <= B_GE)))
            ok = true;
          else if (cb.op == BcOp::UnOp && (cb.imm == U_NEG || isUnPos(cb.imm) || cb.imm == U_BNOT))
            ok = true;
          else if (cb.op == BcOp::Math)
            ok = true;
          else if (cb.op == BcOp::BinOp && cb.imm == B_ADD) {
            // Ensure the B_ADD itself is consumed by a strict numeric op (so string concat is impossible!)
            u32 q2 = cp;
            for (int hop = 0; hop < 4 && q2 < n; hop++) {
              q2 = findBlockConsumer(jf, leader, q2);
              if (q2 >= n)
                break;
              const BcInst& c2 = jf->code[q2];
              if (c2.op == BcOp::BinOp && ((c2.imm >= B_SUB && c2.imm <= B_USHR) || (c2.imm >= B_LT && c2.imm <= B_GE))) {
                ok = true;
                break;
              }
              if (c2.op == BcOp::UnOp && (c2.imm == U_NEG || isUnPos(c2.imm) || c2.imm == U_BNOT)) {
                ok = true;
                break;
              }
              if (c2.op == BcOp::Math) {
                ok = true;
                break;
              }
              if (!(c2.op == BcOp::BinOp && c2.imm == B_ADD))
                break;
            }
          }
        }
        if (!ok)
          strictNumUseLoc[in.imm] = false;
      }
    }
  }

  // Check if a StoreLocal's value is only ever read by bitwise integer ops (so NaN and undefined both map to 0).
  std::vector<u8> locLiveIn(nl, 0);
  if (!hasBigInt && pureIntArrLocMask != 0) {
    for (u32 start = 0; start < n; start++) {
      if (!leader[start])
        continue;
      std::vector<u8> def(nl, 0);
      for (u32 q = start; q < n && (q == start || !leader[q]); q++) {
        const BcInst& bi = jf->code[q];
        if (bi.op == BcOp::LoadLocal && !def[bi.imm])
          locLiveIn[bi.imm] = 1;
        else if (bi.op == BcOp::StoreLocal)
          def[bi.imm] = 1;
        else if (bi.op == BcOp::AllocUpval || bi.op == BcOp::LoadCell || bi.op == BcOp::StoreCell || bi.op == BcOp::MakeArguments)
          locLiveIn[bi.imm] = 1;
        else if (bi.op == BcOp::CollectRest)
          locLiveIn[bi.aux] = 1;
      }
    }
  }
  auto isStoreOnlyBitwise = [&](u32 pcS) -> bool {
    u32 loc = jf->code[pcS].imm;
    if (loc < jf->nparams || locLiveIn[loc])
      return false;
    for (u32 q = pcS + 1; q < n && !leader[q]; q++) {
      const BcInst& bi = jf->code[q];
      if (bi.op == BcOp::StoreLocal && bi.imm == loc)
        return true;
      if (bi.op == BcOp::LoadLocal && bi.imm == loc) {
        u32 cp = findBlockConsumer(jf, leader, q);
        if (cp >= n || !((jf->code[cp].op == BcOp::BinOp && jf->code[cp].imm >= B_OR && jf->code[cp].imm <= B_USHR) ||
                         (jf->code[cp].op == BcOp::UnOp && jf->code[cp].imm == U_BNOT)))
          return false;
      }
    }
    return true;
  };

  // Combined lattice per local:
  //   0=UNREACH, 1=UNINIT, 2=I32, 3=CTR, 4=NUM, 5=TA_INT (i32|undef), 6=BOOL, 7=ANY
  enum Lat : u8 { LT_UNREACH = 0,
                  LT_UNINIT = 1,
                  LT_I32 = 2,
                  LT_CTR = 3,
                  LT_NUM = 4,
                  LT_TA_INT = 5,
                  LT_BOOL = 6,
                  LT_ANY = 7 };
  struct SVal {
    u8 k = LT_ANY;
    bool isSmallC = false;
    u8 taK = 0x7f;
    int loc = -1, relA = -1, relB = -1;
    bool isSmallPos = false;
    bool isMulCtr = false;
    u8 bits = 64;
    i64 constInt = 0;
    bool hasConst = false;
    bool isNonNeg = false;
    bool isWideAdd = false;
    int relBoundLoc = -1;
    u8 relBoundBits = 64;
    bool isNum() const { return k == LT_I32 || k == LT_CTR || k == LT_NUM; }
  };
  auto joinLat = [](u8 a, u8 b) -> u8 {
    if (a == LT_UNREACH)
      return b;
    if (b == LT_UNREACH || a == b)
      return a;
    if (a == LT_ANY || b == LT_ANY)
      return LT_ANY;
    if (a == LT_UNINIT || b == LT_UNINIT)
      return LT_UNINIT;
    if (a == LT_BOOL || b == LT_BOOL)
      return LT_ANY;
    if (a == LT_TA_INT || b == LT_TA_INT)
      return (a == LT_I32 || b == LT_I32 || a == LT_CTR || b == LT_CTR) ? LT_TA_INT : LT_ANY;
    if (a == LT_NUM || b == LT_NUM)
      return LT_NUM;
    return LT_CTR;
  };

  std::vector<u32> blockOf(n, UINT32_MAX);
  std::vector<u32> blockStart;
  blockStart.reserve(n / 6 + 4);
  for (u32 pc = 0; pc < n; pc++)
    if (leader[pc]) {
      blockOf[pc] = (u32)blockStart.size();
      blockStart.push_back(pc);
    }
  u32 numB = (u32)blockStart.size();
  std::vector<u8> st((size_t)numB * nl, LT_UNREACH);
  std::vector<u8> stBits((size_t)numB * nl, 0);
  std::vector<u8> stNonNeg((size_t)numB * nl, 0);
  std::vector<std::vector<SVal>> stStk(numB);
  std::vector<u8> reached(numB, 0);
  std::vector<u8> dirty(numB, 0);
  reached[0] = 1;
  dirty[0] = 1;
  for (u32 i = 0; i < nl; i++) {
    bool isI32P = (i < jf->nparams && i < 32 && ((coercedI32Params | assumedI32Params) & (1u << i)));
    st[i] = bad[i] ? LT_ANY
                   : (isI32P                                                          ? LT_I32
                      : (i < jf->nparams && i < 32 && (assumedNumParams & (1u << i))) ? LT_NUM
                                                                                      : LT_UNINIT);
    stBits[i] = isI32P ? 32 : 0;
  }
  const auto mergeLocal = [&](u32 db, u32 i, u8 lat, u8 bits, u8 nonNeg) {
    const size_t at = (size_t)db * nl + i;
    const u8 m = joinLat(st[at], lat), nn = stNonNeg[at] & nonNeg;
    const u8 mb = (bits > 38 && bits > stBits[at]) ? 50 : std::min<u8>(50, std::max(stBits[at], bits));
    const bool chg = m != st[at] || mb != stBits[at] || nn != stNonNeg[at];
    st[at] = m;
    stBits[at] = mb;
    stNonNeg[at] = nn;
    return chg;
  };
  auto merge = [&](u32 dst, const std::vector<u8>& cur, const std::vector<u8>& curB, const std::vector<u8>& curNN,
                   const std::vector<SVal>& curStk) -> bool {
    if (dst >= n)
      return false;
    u32 db = blockOf[dst];
    if (db == UINT32_MAX)
      return false;
    size_t off = (size_t)db * nl;
    if (!reached[db]) {
      reached[db] = 1;
      dirty[db] = 1;
      if (nl) {
        std::memcpy(st.data() + off, cur.data(), nl);
        std::memcpy(stBits.data() + off, curB.data(), nl);
        std::memcpy(stNonNeg.data() + off, curNN.data(), nl);
      }
      stStk[db] = curStk;
      for (SVal& sv : stStk[db]) {
        sv.loc = sv.relA = sv.relB = -1;
        sv.hasConst = false;
      }
      return true;
    }
    bool chg = false;
    for (u32 i = 0; i < nl; i++)
      chg |= mergeLocal(db, i, cur[i], curB[i], curNN[i]);
    if (!stStk[db].empty()) {
      if (stStk[db].size() != curStk.size()) {
        stStk[db].clear();
        chg = true;
      } else {
        for (size_t si = 0; si < curStk.size(); si++) {
          SVal& d = stStk[db][si];
          const SVal& s = curStk[si];
          u8 nk = joinLat(d.k, s.k);
          bool isI = (nk == LT_I32 || nk == LT_CTR || nk == LT_TA_INT);
          u8 nb = isI ? std::min<u8>(50, std::max(d.bits, s.bits)) : 64;
          bool nNN = d.isNonNeg && s.isNonNeg;
          bool nMul = d.isMulCtr || s.isMulCtr;
          bool nWide = d.isWideAdd || s.isWideAdd;
          u8 nTa = (d.taK == s.taK) ? d.taK : (u8)0x7f;
          if (nk != d.k || nb != d.bits || nNN != d.isNonNeg || nMul != d.isMulCtr || nWide != d.isWideAdd || nTa != d.taK) {
            d.k = nk;
            d.bits = nb;
            d.isNonNeg = nNN;
            d.isMulCtr = nMul;
            d.isWideAdd = nWide;
            d.taK = nTa;
            d.isSmallC = d.isSmallC && s.isSmallC;
            d.isSmallPos = d.isSmallPos && s.isSmallPos;
            d.hasConst = false;
            chg = true;
          }
        }
      }
    }
    if (chg)
      dirty[db] = 1;
    return chg;
  };

  // An error at any instruction of a try goes to its handler
  bool handlerChg = false;
  const std::vector<SVal> noStk;
  auto simBlock = [&](u32 start, std::vector<u8>& cur, std::vector<u8>& curB, std::vector<u8>& curNN,
                      std::vector<SVal>& stk, bool verify,
                      std::vector<bool>& numOk, std::vector<bool>& intOk, std::vector<bool>& boolOk,
                      std::vector<bool>& hasStore, std::vector<u8>& maxInt, std::vector<u8>& maxBits,
                      std::vector<u8>& nonNegOk,
                      std::vector<bool>& hasMulCtr, std::vector<bool>& hasWideAdd,
                      int& relA, int& relB, int& relBoundLoc, u8& relBoundBits) -> u32 {
    relA = relB = relBoundLoc = -1;
    relBoundBits = 64;
    auto popV = [&]() -> SVal {
      if (stk.empty())
        return {};
      SVal v = stk.back();
      stk.pop_back();
      return v;
    };
    auto topV = [&]() -> SVal { return stk.empty() ? SVal{} : stk.back(); };
    u32 pc = start;
    const u32 handler = !verify && !regionAt.empty() && regionAt[start] - 1u < regions.size() ? regions[regionAt[start] - 1].catchPc : UINT32_MAX;
    const auto storedInTry = [&] {
      if (handler != UINT32_MAX && pc > start && jf->code[pc - 1].op == BcOp::StoreLocal) {
        const u32 i = jf->code[pc - 1].imm, db = blockOf[handler];
        if (mergeLocal(db, i, cur[i], curB[i], curNN[i]))
          dirty[db] = handlerChg = true;
      }
    };
    if (handler != UINT32_MAX)
      handlerChg |= merge(handler, cur, curB, curNN, noStk);
    for (; pc < n && (pc == start || !leader[pc]); pc++) {
      storedInTry();
      const BcInst& in = jf->code[pc];
      switch (in.op) {
      case BcOp::PushNum: {
        double d = jf->nums[in.imm];
        bool notNegZero = !(d == 0.0 && std::signbit(d));
        bool isI32 = !hasBigInt && d >= -2147483648.0 && d <= 2147483647.0 && d == (double)(i32)d && notNegZero;
        bool isU32 = !hasBigInt && !isI32 && d > 2147483647.0 && d <= 4294967295.0 && d == (double)(u32)d;
        i64 ci = isI32 ? (i64)(i32)d : (isU32 ? (i64)(u32)d : 0);
        u8 cb = 64;
        if (isI32) {
          u64 mag = ci < 0 ? (u64)(-ci) : (u64)ci;
          cb = mag == 0 ? 1 : (u8)(64 - __builtin_clzll(mag));
        } else if (isU32) {
          cb = 33;
        }
        stk.push_back({isI32 ? (u8)LT_I32 : isU32 ? (u8)LT_CTR
                                                  : (u8)LT_NUM,
                       isI32 && d >= -16.0 && d <= 16.0, 0x7f, -1, -1, -1, false, false, cb, ci, isI32 || isU32,
                       (isI32 && ci >= 0) || isU32});
        break;
      }
      case BcOp::PushVal: {
        JSVal v = jf->vals[in.imm];
        stk.push_back({(v == JS_TRUE || v == JS_FALSE) ? (u8)LT_BOOL : (u8)LT_ANY});
        break;
      }
      case BcOp::PushThis:
      case BcOp::LoadCell:
      case BcOp::GetThrown:
      case BcOp::Closure:
      case BcOp::GetSuperProp:
      case BcOp::GetNewTarget:
      case BcOp::NewRegex:
        stk.push_back({});
        break;
      case BcOp::LoadUpval: {
        if (!hasBigInt && in.imm < 64 && (hoistedIntUvMask & (1ULL << in.imm))) {
          stk.push_back({LT_I32, false, 0x7f, -1, -1, -1, true, false});
          break;
        }
        u8 tk = 0x7f;
        if (upvalTaKinds)
          if (auto it = upvalTaKinds->find(in.imm); it != upvalTaKinds->end())
            tk = (u8)(0x80 | it->second);
        stk.push_back({LT_ANY, false, tk});
        break;
      }
      case BcOp::LoadGlobal: {
        if (rtPtr && rtPtr->mayFoldGlobal(pc) && !rtPtr->isGlobalDeleted(in.imm) && jf->evalSites.empty() &&
            in.imm < rtPtr->globalConst.size() &&
            (rtPtr->globalConst[in.imm] == 1 ||
             (rtPtr->globalConst[in.imm] <= 2 && in.imm < rtPtr->globalMutInFn.size() && rtPtr->globalMutInFn[in.imm] <= 3 &&
              in.imm < rtPtr->globalMutCount.size() && rtPtr->globalMutCount[in.imm] <= 2 &&
              in.imm < rtPtr->globalJitMut.size() && !rtPtr->globalJitMut[in.imm]))) {
          JSVal gv = *rtPtr->globalSlotAddr(in.imm);
          if (isNum(gv)) {
            rtPtr->noteGlobalFolded(in.imm);
            double d = asNum(gv);
            bool notNZ = !(d == 0.0 && std::signbit(d));
            bool isI32 = !hasBigInt && d >= -2147483648.0 && d <= 2147483647.0 && d == (double)(i32)d && notNZ;
            i64 ci = isI32 ? (i64)(i32)d : 0;
            u64 mag = ci < 0 ? (u64)(-ci) : (u64)ci;
            u8 cb = isI32 ? (mag == 0 ? 1 : (u8)(64 - __builtin_clzll(mag))) : 64;
            stk.push_back({isI32 ? (u8)LT_I32 : (u8)LT_NUM, isI32 && d >= -16.0 && d <= 16.0, 0x7f, -1, -1, -1,
                           isI32 && ci >= 1 && ci <= 65535, false, cb, ci, isI32, isI32 && ci >= 0});
            break;
          }
          if (gv == JS_TRUE || gv == JS_FALSE) {
            rtPtr->noteGlobalFolded(in.imm);
            stk.push_back({LT_BOOL, false, 0x7f});
            break;
          }
        }
        if (specI32Globals && specI32Globals->count(in.imm)) {
          stk.push_back({LT_I32, false, 0x7f, -1, -1, -1, false, false, 32});
          break;
        }
        if (specNumGlobals && specNumGlobals->count(in.imm)) {
          stk.push_back({LT_NUM, false, 0x7f, -1, -1, -1, false, false, 64});
          break;
        }
        u8 tk = 0x7f;
        if (globalTaKinds)
          if (auto it = globalTaKinds->find(in.imm); it != globalTaKinds->end())
            tk = (u8)(0x80 | it->second);
        stk.push_back({LT_ANY, false, tk});
        break;
      }
      case BcOp::Pop: popV(); break;
      case BcOp::Dup: stk.push_back(topV()); break;
      case BcOp::Dup2: {
        SVal b = stk.size() >= 1 ? stk[stk.size() - 1] : SVal{};
        SVal a = stk.size() >= 2 ? stk[stk.size() - 2] : SVal{};
        stk.push_back(a);
        stk.push_back(b);
        break;
      }
      case BcOp::Swap:
        if (stk.size() >= 2)
          std::swap(stk[stk.size() - 1], stk[stk.size() - 2]);
        break;
      case BcOp::LoadLocal: {
        u8 lk = cur[in.imm];
        bool isN = (lk == LT_I32 || lk == LT_CTR || lk == LT_NUM);
        bool isI = (!hasBigInt && (lk == LT_I32 || lk == LT_CTR || lk == LT_TA_INT));
        if (verify) {
          if (!isN)
            numOk[in.imm] = false;
          if (!isI)
            intOk[in.imm] = false;
          if (lk != LT_BOOL)
            boolOk[in.imm] = false;
        }
        u8 lb = isI ? (curB[in.imm] ? curB[in.imm] : (lk == LT_I32 || lk == LT_TA_INT ? 32 : 50)) : 64;
        stk.push_back({(lk >= LT_I32 && lk <= LT_BOOL) ? lk : (u8)LT_ANY, false, out.taLoc[in.imm], (int)in.imm, -1, -1, false,
                       hasMulCtr.size() > in.imm && hasMulCtr[in.imm], lb, 0, false, curNN[in.imm] != 0,
                       hasWideAdd.size() > in.imm && hasWideAdd[in.imm]});
        break;
      }
      case BcOp::StoreLocal: {
        for (SVal& sv : stk) {
          if (sv.loc == (int)in.imm)
            sv.loc = -1;
          if (sv.relA == (int)in.imm)
            sv.relA = -1;
          if (sv.relB == (int)in.imm)
            sv.relB = -1;
        }
        SVal v = topV();
        if (verify)
          hasStore[in.imm] = true;
        if (!bad[in.imm]) {
          u8 nk = (v.k >= LT_I32 && v.k <= LT_BOOL) ? v.k : (u8)LT_ANY;
          cur[in.imm] = nk;
          u8 nb = (nk == LT_I32 || nk == LT_CTR || nk == LT_TA_INT) ? std::min<u8>(50, v.bits) : 64;
          curB[in.imm] = nb;
          curNN[in.imm] = v.isNonNeg ? 1 : 0;
          if (v.isMulCtr && hasMulCtr.size() > in.imm)
            hasMulCtr[in.imm] = true;
          if (v.isWideAdd && hasWideAdd.size() > in.imm)
            hasWideAdd[in.imm] = true;
          if (verify) {
            if (nk != LT_I32 && nk != LT_CTR && nk != LT_NUM)
              numOk[in.imm] = false;
            if (hasBigInt || (nk != LT_I32 && nk != LT_CTR && nk != LT_TA_INT))
              intOk[in.imm] = false;
            else {
              if (nk > maxInt[in.imm])
                maxInt[in.imm] = nk;
              if (nb > maxBits[in.imm])
                maxBits[in.imm] = nb;
            }
            if (!v.isNonNeg)
              nonNegOk[in.imm] = 0;
            if (nk != LT_BOOL)
              boolOk[in.imm] = false;
          }
        }
        break;
      }
      case BcOp::BinOp: {
        SVal b = popV(), a = popV();
        u32 sub = in.imm;
        u8 rk = LT_ANY;
        int rA = -1, rB = -1, rBLoc = -1;
        u8 rBBits = 64;
        bool mulC = false;
        bool wideA = false;
        u8 rbits = 64;
        bool rNN = false;
        if (sub >= B_EQ && sub <= B_FORIN) {
          rk = LT_BOOL;
          if (!hasBigInt && sub >= B_LT && sub <= B_GE) {
            rA = a.loc;
            rB = b.loc;
            if ((sub == B_LT || sub == B_LE) && a.loc >= 0 && (b.k == LT_I32 || b.k == LT_CTR) && b.isNonNeg && b.bits <= 32) {
              rBLoc = a.loc;
              rBBits = b.bits;
            }
          }
        } else if (!hasBigInt) {
          if (sub == B_OR || sub == B_XOR || sub == B_AND || sub == B_SHL || sub == B_SHR) {
            rk = LT_I32;
            rbits = 32;
            if (sub == B_AND) {
              if (b.hasConst && b.constInt >= 0 && b.constInt <= 0x7fffffffLL) {
                rbits = b.constInt == 0 ? 1 : (u8)(64 - __builtin_clzll((u64)b.constInt));
                rNN = true;
              } else if (a.hasConst && a.constInt >= 0 && a.constInt <= 0x7fffffffLL) {
                rbits = a.constInt == 0 ? 1 : (u8)(64 - __builtin_clzll((u64)a.constInt));
                rNN = true;
              }
            } else if (sub == B_SHR && b.hasConst && b.constInt >= 1 && b.constInt <= 31) {
              rbits = (u8)(32 - (u32)b.constInt);
            }
          } else if (sub == B_USHR) {
            rk = LT_CTR;
            rbits = (b.hasConst && b.constInt >= 1 && b.constInt <= 31) ? (u8)(32 - (u32)b.constInt) : 33;
            rNN = true;
          } else if ((sub == B_ADD || sub == B_SUB) && a.k == LT_I32 && b.k == LT_I32) {
            rk = LT_CTR;
            wideA = !a.isSmallC && !b.isSmallC;
            rbits = (u8)std::min<u32>(33, std::max(a.bits, b.bits) + 1);
            rNN = (sub == B_ADD && a.isNonNeg && b.isNonNeg);
          } else if ((sub == B_ADD || sub == B_SUB) && a.k == LT_CTR && b.isSmallC) {
            rk = LT_CTR;
            mulC = a.isMulCtr;
            wideA = a.isWideAdd;
            rbits = (u8)std::min<u32>(50, a.bits + 1);
            rNN = (sub == B_ADD && a.isNonNeg && b.isNonNeg);
          } else if (sub == B_ADD && b.k == LT_CTR && a.isSmallC) {
            rk = LT_CTR;
            mulC = b.isMulCtr;
            wideA = b.isWideAdd;
            rbits = (u8)std::min<u32>(50, b.bits + 1);
            rNN = (b.isNonNeg && a.isNonNeg);
          } else if ((sub == B_ADD || sub == B_SUB) && (a.k == LT_I32 || a.k == LT_CTR) &&
                     (b.k == LT_I32 || b.k == LT_CTR) && std::max(a.bits, b.bits) <= 48) {
            rk = LT_CTR;
            mulC = a.isMulCtr || b.isMulCtr;
            wideA = true;
            rbits = (u8)(std::max(a.bits, b.bits) + 1);
            rNN = (sub == B_ADD && a.isNonNeg && b.isNonNeg);
          } else if ((sub == B_ADD || sub == B_SUB) && pureIntArrLocMask != 0 &&
                     (a.k == LT_I32 || a.k == LT_CTR || a.k == LT_TA_INT) &&
                     (b.k == LT_I32 || b.k == LT_CTR || b.k == LT_TA_INT) &&
                     (a.k == LT_TA_INT || b.k == LT_TA_INT) && std::max(a.bits, b.bits) <= 44) {
            bool bitCons = false;
            u32 q2 = pc;
            for (int hop = 0; hop < 4 && q2 < n; hop++) {
              q2 = findBlockConsumer(jf, leader, q2);
              if (q2 >= n)
                break;
              const BcInst& c2 = jf->code[q2];
              if ((c2.op == BcOp::BinOp && c2.imm >= B_OR && c2.imm <= B_USHR) ||
                  (c2.op == BcOp::UnOp && c2.imm == U_BNOT) ||
                  (c2.op == BcOp::StoreLocal && isStoreOnlyBitwise(q2))) {
                bitCons = true;
                break;
              }
              if (!(c2.op == BcOp::BinOp && (c2.imm == B_ADD || c2.imm == B_SUB)))
                break;
            }
            if (bitCons) {
              rk = LT_TA_INT;
              rbits = (u8)(std::max(a.bits, b.bits) + 1);
            }
          } else if (sub == B_MUL && ((a.isSmallPos && (b.k == LT_I32 || (b.k == LT_CTR && !b.isMulCtr))) ||
                                      (b.isSmallPos && (a.k == LT_I32 || (a.k == LT_CTR && !a.isMulCtr))))) {
            rk = LT_CTR;
            mulC = true;
            rbits = 50;
          } else if (sub == B_MUL && ((a.k == LT_I32 && b.k == LT_I32 && a.bits <= 22 && b.bits <= 22) ||
                                      ((a.k == LT_I32 || a.k == LT_CTR) && (b.k == LT_I32 || b.k == LT_CTR) &&
                                       a.isNonNeg && b.isNonNeg && (u32)a.bits + (u32)b.bits <= 48u))) {
            bool noNZ = a.isNonNeg && b.isNonNeg;
            if (!noNZ) {
              u32 cp = findBlockConsumer(jf, leader, pc);
              if (cp < n && jf->code[cp].op == BcOp::BinOp &&
                  (jf->code[cp].imm == B_ADD || (jf->code[cp].imm >= B_OR && jf->code[cp].imm <= B_USHR)))
                noNZ = true;
            }
            if (noNZ) {
              rk = LT_CTR;
              mulC = true;
              rbits = (u8)(a.bits + b.bits);
              rNN = a.isNonNeg && b.isNonNeg;
            } else {
              rk = LT_NUM;
            }
          } else if (sub == B_MOD && (a.k == LT_I32 || a.k == LT_CTR) && a.isNonNeg && a.bits <= 52 &&
                     b.hasConst && b.constInt > 0 && b.constInt <= 0x7fffffffLL) {
            rk = LT_I32;
            rbits = b.bits;
            rNN = true;
          } else if ((sub >= B_SUB && sub <= B_USHR) || (sub == B_ADD && a.isNum() && b.isNum()))
            rk = LT_NUM;
        } else if (sub <= B_USHR && a.isNum() && b.isNum()) {
          rk = LT_NUM;
        }
        stk.push_back({rk, false, 0x7f, -1, rA, rB, false, mulC, rbits, 0, false, rNN, wideA, rBLoc, rBBits});
        break;
      }
      case BcOp::UnOp: {
        SVal a = popV();
        if (!hasBigInt && isUnPos(in.imm) && (a.k == LT_I32 || a.k == LT_CTR)) {
          stk.push_back({a.k, a.isSmallC, 0x7f, a.loc, -1, -1, a.isSmallPos, a.isMulCtr, a.bits, a.constInt,
                         a.hasConst, a.isNonNeg, a.isWideAdd});
          break;
        }
        u8 rk = LT_ANY;
        if (in.imm == U_NOT)
          rk = LT_BOOL;
        else if (!hasBigInt) {
          if (in.imm == U_BNOT)
            rk = LT_I32;
          else if (isUnPos(in.imm))
            rk = LT_NUM;
          else if (in.imm == U_NEG)
            rk = LT_NUM;
        } else if (in.imm == U_POS || ((in.imm == U_NEG || in.imm == U_BNOT || in.imm == U_TONUMERIC) && a.isNum())) {
          rk = LT_NUM;
        }
        stk.push_back({rk, false, 0x7f});
        break;
      }
      case BcOp::Math:
        if (in.imm > M_CLZ32)
          popV();
        popV();
        stk.push_back({(!hasBigInt && (in.imm == M_IMUL || in.imm == M_CLZ32)) ? (u8)LT_I32 : (u8)LT_NUM, false, 0x7f});
        break;
      case BcOp::IterLen:
        popV();
        stk.push_back({hasBigInt ? (u8)LT_NUM : (u8)LT_I32, false, 0x7f});
        break;
      case BcOp::ArgsLen:
        popV();
        stk.push_back({hasBigInt ? (u8)LT_NUM : (u8)LT_I32, false, 0x7f, -1, -1, -1, true, false});
        break;
      case BcOp::ArgsElem:
        popV();
        popV();
        stk.push_back({});
        break;
      case BcOp::SetElem: {
        SVal v = popV();
        popV();
        popV();
        stk.push_back({(v.k >= LT_I32 && v.k <= LT_TA_INT) ? v.k : (u8)LT_ANY, false, 0x7f});
        break;
      }
      case BcOp::GetElem: {
        SVal idx = popV(), arr = popV();
        u8 tk = arr.taK & 0x7f;
        bool provenTa = !hasBigInt && (arr.taK & 0x80) != 0 && (idx.isNum() || idx.k == LT_TA_INT);
        u8 eicK = (!provenTa && specTaInBounds && !hasBigInt && !jf->noSpecDeopt && !jf->sawTaOob &&
                   in.imm < jf->elemICs.size() && !jf->elemICs[in.imm].sawOob && !jf->elemICs[in.imm].noDeopt &&
                   jf->elemICs[in.imm].kind >= TA_I32 && jf->elemICs[in.imm].kind <= TA_I8)
                      ? (u8)jf->elemICs[in.imm].kind
                      : 0x7fu;
        u8 effTk = provenTa ? tk : eicK;
        if (specTaInBounds && (provenTa || eicK <= TA_I8) && (idx.k == LT_I32 || idx.k == LT_CTR) && effTk <= TA_I8) {
          if (effTk == TA_F32 || effTk == TA_F64) {
            stk.push_back({LT_NUM, false, 0x7f});
          } else {
            u8 rk = (effTk == TA_U32) ? (u8)LT_CTR : (u8)LT_I32;
            u8 rb = (effTk == TA_I8) ? 8 : (effTk == TA_U8) ? 9
                                       : (effTk == TA_I16)  ? 16
                                       : (effTk == TA_U16)  ? 17
                                       : (effTk == TA_I32)  ? 32
                                                            : 33;
            bool rnn = (effTk == TA_U8 || effTk == TA_U16 || effTk == TA_U32);
            stk.push_back({rk, false, 0x7f, -1, -1, -1, false, false, rb, 0, false, rnn});
          }
          break;
        }
        bool pTa = provenTa && (tk == TA_I32 || tk == TA_U8 || tk == TA_U32 || tk == TA_I16 || tk == TA_U16 || tk == TA_I8);
        bool pIntArr = !hasBigInt && arr.loc >= 0 && arr.loc < 64 && (pureIntArrLocMask & (1ULL << arr.loc)) && (idx.isNum() || idx.k == LT_TA_INT);
        bool pNumArr = !hasBigInt &&
                       ((arr.loc >= 0 && arr.loc < 32 && (entryNumArrMask & (1u << arr.loc)) && idx.isNum()) ||
                        (provenTa && (tk == TA_F32 || tk == TA_F64))) &&
                       pc + 1 < n && !leader[pc + 1] && jf->code[pc + 1].op == BcOp::StoreLocal &&
                       strictNumUseLoc[jf->code[pc + 1].imm];
        bool isTaInt = pTa || pIntArr;
        stk.push_back({isTaInt ? (u8)LT_TA_INT : (pNumArr ? (u8)LT_NUM : (u8)LT_ANY), false, 0x7f, -1, -1, -1, false, false, isTaInt ? (u8)32 : (u8)64});
        break;
      }
      case BcOp::JmpFalse:
      case BcOp::JmpTrue: {
        SVal top = popV();
        relA = top.relA;
        relB = top.relB;
        relBoundLoc = top.relBoundLoc;
        relBoundBits = top.relBoundBits;
        return pc;
      }
      case BcOp::JmpNotNullish:
      case BcOp::Switch:
        popV();
        return pc;
      case BcOp::Jmp:
      case BcOp::Ret:
      case BcOp::Throw:
        return pc;
      case BcOp::GetProp: {
        popV();
        if (specTaInBounds && !hasBigInt && rtPtr && !jf->noSpecDeopt && in.imm < jf->propICs.size()) {
          const PropIC& pic = jitUse(jf)->propICs[in.imm];
          if (pic.propId == rtPtr->propLength && !pic.mega && pic.count == 0 && !(pic.icFlags & IC_NO_DEOPT)) {
            u8 lk = pic.icFlags & (4u | 8u | IC_LEN_TA);
            if (lk == IC_LEN_TA || lk == 4u) {
              stk.push_back({LT_CTR, false, 0x7f, -1, -1, -1, false, false, 32, 0, false, true});
              break;
            }
          }
        }
        if (specWatchedNumProps && !hasBigInt && rtPtr && in.imm < jf->propICs.size()) {
          const PropIC& pic = jitUse(jf)->propICs[in.imm];
          bool allNum = !pic.mega && pic.count > 0;
          for (u8 i = 0; i < pic.count && allNum; i++) {
            const PropICEntry& e = pic.entries[i];
            if (e.kind != PK_OWN || rtPtr->isShapeSlotNonNum(e.shapeId, e.slot))
              allNum = false;
          }
          if (allNum) {
            stk.push_back({LT_NUM, false, 0x7f, -1, -1, -1, false, false, 64});
            break;
          }
        }
        stk.push_back({});
        break;
      }
      case BcOp::CallVal:
      case BcOp::CallMethod: {
        if (specWatchedNumProps && !hasBigInt && rtPtr && in.imm < jf->callICs.size()) {
          const CallIC& cic = jitUse(jf)->callICs[in.imm];
          if (!cic.mega && cic.count == 1) {
            bool retNum = (in.op == BcOp::CallVal && in.aux == 1 && rtPtr->fnParseInt != JS_UNDEF && cic.targets[0] == rtPtr->fnParseInt);
            if (!retNum && isTag(cic.targets[0], TAG_FUNC)) {
              JSClosure* tcl = asPtr<JSClosure>(cic.targets[0]);
              if ((tcl->proto && isPureNumeric(tcl->proto)) ||
                  (!tcl->proto && tcl->native && (classifyMathNat(tcl->native, 1) != MN_NONE || tcl->native == natMathPow)))
                retNum = true;
            }
            if (retNum) {
              u32 pops = in.aux + (in.op == BcOp::CallMethod ? 2u : 1u);
              for (u32 k = 0; k < pops; k++)
                popV();
              stk.push_back({LT_NUM, false, 0x7f, -1, -1, -1, false, false, 64});
              break;
            }
          }
        }
// Compile once-per-runtime out-of-line leaf megamorphic property lookup/store stubs
// (`js_mega_get_obj`, `js_mega_get_any`, `js_mega_set_num`, `js_mega_set_any`) into `codeArenas.cold`,
// shrinking hot-loop machine code and keeping callee-saved registers live across megamorphic probes.
[[gnu::cold]] void JSRuntime::ensureMegaStubs() {
  if (megaGetObjStub || !jitTarget || !megaGetCache || !megaSetCache)
    return;
  using J = JitLower;
  Target& T = *jitTarget;
  IRModule M;
  vmInitModule(M, T);
  Vec<JitSym> syms;
  vmRegLegalizeHelpers(M, syms, T);

  auto emitKeyOk = [](IRFunc* f, Block* b, Inst* ent, Inst* sid, Inst* pid, i64 pidOff) -> Inst* {
    if constexpr (kVmIs64)
      return J::binW(f, b, Op::Eq, J::ldVal(f, b, ent, J::TC_HASH_DATA), vmEmitPackedMegaKey(f, b, sid, pid));
    else
      return J::binW(f, b, Op::And,
                     J::binW(f, b, Op::Eq, J::ld(f, b, ent, IT_W, 4, false, J::TC_HASH_DATA), sid),
                     J::binW(f, b, Op::Eq, J::ldOff(f, b, ent, pidOff, IT_W, 4, false, J::TC_HASH_DATA), pid));
  };

  auto buildMegaGet = [&](const char* name, bool allowFunc) {
    IRFunc* f = vmAddIRFunc(M, name, kVmValTy, {kVmValTy, IT_W}, true);
    f->nothrow = true;
    Block *b0 = f->newBlock(nullptr), *bChk = f->newBlock(nullptr), *bHit = f->newBlock(nullptr),
          *bOwn = f->newBlock(nullptr), *bProto = f->newBlock(nullptr), *bPHit = f->newBlock(nullptr),
          *bMiss = f->newBlock(nullptr);
    Inst* obj = f->emitEnd(b0, Op::Arg, kVmValTy);
    obj->imm = 0;
    Inst* pid = f->emitEnd(b0, Op::Arg, IT_W);
    pid->imm = 1;
    Block* bNotObj = allowFunc ? f->newBlock(nullptr) : bMiss;
    J::condBr(f, b0, J::tagEq(f, b0, obj, TAG_OBJ), bChk, bNotObj, 950);

    Inst* p = J::ptrOf(f, bChk, obj);
    Inst* fl = J::ldOff(f, bChk, p, (i64)offsetof(JSObject, flags), IT_W, 4, false, J::TC_OBJ_FLAGS);
    Inst* sid = J::ld(f, bChk, p, IT_W, 4, false, J::TC_OBJ_SHAPE);
    Inst* hIdx = J::binC(f, bChk, Op::And,
                         J::binW(f, bChk, Op::Xor, J::binC(f, bChk, Op::Mul, sid, (i64)2654435761u),
                                 J::binC(f, bChk, Op::Mul, pid, (i64)40503u)),
                         (i64)MEGA_GET_MASK);
    Inst* me = J::elemPtr(f, bChk, J::kW(f, bChk, (i64)(uintptr_t)megaGetCache.get()), hIdx, 5);
    Inst* ok = J::binW(f, bChk, Op::And,
                       J::binW(f, bChk, Op::And,
                               J::flagMaskZero(f, bChk, fl, OBJ_PROXY | OBJ_HAS_ACC | OBJ_ODD | OBJ_DICT | OBJ_EXOTIC_PROTO),
                               J::binC(f, bChk, Op::Ne, pid, (i64)0xffffffffu)),
                       emitKeyOk(f, bChk, me, sid, pid, (i64)offsetof(MegaGetEntry, pid)));
    J::condBr(f, bChk, ok, bHit, bMiss, 900);

    Inst* mk = J::ldOff(f, bHit, me, (i64)offsetof(MegaGetEntry, kind), IT_W, 1, false, J::TC_HASH_DATA);
    J::condBr(f, bHit, J::binC(f, bHit, Op::Eq, mk, PK_OWN), bOwn, bProto, 800);
    Inst* msl = J::ldOff(f, bOwn, me, (i64)offsetof(MegaGetEntry, slot), IT_W, 2, false, J::TC_HASH_DATA);
    Inst* sp = J::ldOffPtr(f, bOwn, p, (i64)offsetof(JSObject, slots), J::TC_OBJ_SLOTS_PTR);
    VmIRBuilder{f}.ret(bOwn, J::ldVal(f, bOwn, J::elemPtr(f, bOwn, sp, msl, 3), TC_ANY));

    Inst* epPtr = J::elemPtr(f, bProto, J::kW(f, bProto, (i64)(uintptr_t)&protoPropEpoch[0]),
                             J::binC(f, bProto, Op::And, pid, (i64)(PROTO_PROP_EPOCHS - 1u)), 3);
    Inst* epLo = kVmIs64 ? J::ext32(f, bProto, Op::ZExt, J::ldVal(f, bProto, epPtr, J::TC_EPOCH))
                         : J::truncW(f, bProto, J::ldVal(f, bProto, epPtr, J::TC_EPOCH));
    Inst* pOk = J::binW(f, bProto, Op::And, J::binC(f, bProto, Op::Eq, mk, PK_PROTO),
                        J::binW(f, bProto, Op::And,
                                J::binW(f, bProto, Op::Eq, J::ldOffPtr(f, bProto, me, (i64)offsetof(MegaGetEntry, proto), J::TC_HASH_DATA),
                                        J::ldOffPtr(f, bProto, p, (i64)offsetof(JSObject, proto), J::TC_OBJ_PROTO)),
                                J::binW(f, bProto, Op::Eq, J::ldOff(f, bProto, me, (i64)offsetof(MegaGetEntry, epoch), IT_W, 4, false, J::TC_HASH_DATA),
                                        epLo)));
    J::condBr(f, bProto, pOk, bPHit, bMiss, 900);
    VmIRBuilder{f}.ret(bPHit, J::ldOffVal(f, bPHit, me, (i64)offsetof(MegaGetEntry, cachedVal), J::TC_HASH_DATA));

    if (allowFunc) {
      Block *bFnPr = f->newBlock(nullptr), *bFnProbe = f->newBlock(nullptr), *bFnHit = f->newBlock(nullptr);
      J::condBr(f, bNotObj, J::tagEq(f, bNotObj, obj, TAG_FUNC), bFnPr, bMiss, 500);
      Inst* fnPr = J::ldOffPtr(f, bFnPr, J::ptrOf(f, bFnPr, obj), (i64)offsetof(JSClosure, props), TC_ANY);
      J::condBr(f, bFnPr, J::binC(f, bFnPr, Op::Ne, fnPr, 0), bFnProbe, bMiss, 900);
      Inst* fnFl = J::ldOff(f, bFnProbe, fnPr, (i64)offsetof(JSObject, flags), IT_W, 4, false, J::TC_OBJ_FLAGS);
      Inst* fnSid = J::ld(f, bFnProbe, fnPr, IT_W, 4, false, J::TC_OBJ_SHAPE);
      Inst* fnIdx = J::binC(f, bFnProbe, Op::And,
                            J::binW(f, bFnProbe, Op::Xor, J::binC(f, bFnProbe, Op::Mul, fnSid, (i64)2654435761u),
                                    J::binC(f, bFnProbe, Op::Mul, pid, (i64)40503u)),
                            (i64)MEGA_GET_MASK);
      Inst* fnMe = J::elemPtr(f, bFnProbe, J::kW(f, bFnProbe, (i64)(uintptr_t)megaGetCache.get()), fnIdx, 5);
      Inst* fnOk = J::binW(f, bFnProbe, Op::And,
                           J::binW(f, bFnProbe, Op::And,
                                   J::flagMaskZero(f, bFnProbe, fnFl, OBJ_PROXY | OBJ_HAS_ACC | OBJ_ODD | OBJ_DICT),
                                   emitKeyOk(f, bFnProbe, fnMe, fnSid, pid, (i64)offsetof(MegaGetEntry, pid))),
                           J::binC(f, bFnProbe, Op::Eq, J::ldOff(f, bFnProbe, fnMe, (i64)offsetof(MegaGetEntry, kind), IT_W, 1, false, J::TC_HASH_DATA), PK_OWN));
      J::condBr(f, bFnProbe, fnOk, bFnHit, bMiss, 900);
      Inst* fnSl = J::ldOff(f, bFnHit, fnMe, (i64)offsetof(MegaGetEntry, slot), IT_W, 2, false, J::TC_HASH_DATA);
      Inst* fnSp = J::ldOffPtr(f, bFnHit, fnPr, (i64)offsetof(JSObject, slots), J::TC_OBJ_SLOTS_PTR);
      VmIRBuilder{f}.ret(bFnHit, J::ldVal(f, bFnHit, J::elemPtr(f, bFnHit, fnSp, fnSl, 3), TC_ANY));
    }

    VmIRBuilder{f}.ret(bMiss, J::kVal(f, bMiss, (i64)JS_RET_SENTINEL));
  };

  auto buildMegaSet = [&](const char* name, bool knownNum) {
    IRFunc* f = vmAddIRFunc(M, name, IT_W, {kVmValTy, IT_W, kVmValTy}, true);
    f->nothrow = true;
    Block *b0 = f->newBlock(nullptr), *bChk = f->newBlock(nullptr), *bHit = f->newBlock(nullptr),
          *bTrans = f->newBlock(nullptr), *bTransDo = f->newBlock(nullptr), *bStore = f->newBlock(nullptr),
          *bMiss = f->newBlock(nullptr);
    Inst* obj = f->emitEnd(b0, Op::Arg, kVmValTy);
    obj->imm = 0;
    Inst* pid = f->emitEnd(b0, Op::Arg, IT_W);
    pid->imm = 1;
    Inst* val = f->emitEnd(b0, Op::Arg, kVmValTy);
    val->imm = 2;
    J::condBr(f, b0, J::tagEq(f, b0, obj, TAG_OBJ), bChk, bMiss, 950);

    Inst* p = J::ptrOf(f, bChk, obj);
    Inst* fl = J::ldOff(f, bChk, p, (i64)offsetof(JSObject, flags), IT_W, 4, false, J::TC_OBJ_FLAGS);
    Inst* sid = J::ld(f, bChk, p, IT_W, 4, false, J::TC_OBJ_SHAPE);
    Inst* hIdx = J::binC(f, bChk, Op::And,
                         J::binW(f, bChk, Op::Xor, J::binC(f, bChk, Op::Mul, sid, (i64)2654435761u),
                                 J::binC(f, bChk, Op::Mul, pid, (i64)40503u)),
                         (i64)MEGA_SET_MASK);
    Inst* ms = J::elemPtr(f, bChk, J::kW(f, bChk, (i64)(uintptr_t)megaSetCache.get()), hIdx, 4);
    Inst* ok = J::binW(f, bChk, Op::And, J::flagMaskZero(f, bChk, fl, OBJ_SLOW_SET),
                       emitKeyOk(f, bChk, ms, sid, pid, (i64)offsetof(MegaSetEntry, pid)));
    Inst* msSt = J::ldOff(f, bChk, ms, (i64)offsetof(MegaSetEntry, nonNumOk), IT_W, 1, false, J::TC_HASH_DATA);
    if (knownNum) {
      ok = J::binW(f, bChk, Op::And, ok, J::binC(f, bChk, Op::Ne, msSt, 0));
    } else {
      Inst* nnOk = J::binW(f, bChk, Op::Or, J::binC(f, bChk, Op::Eq, msSt, 2),
                           J::binW(f, bChk, Op::And, J::binC(f, bChk, Op::Eq, msSt, 1), J::isNumIR(f, bChk, val)));
      ok = J::binW(f, bChk, Op::And, ok, nnOk);
    }
    J::condBr(f, bChk, ok, bHit, bMiss, 950);

    Inst* msl = J::ldOff(f, bHit, ms, (i64)offsetof(MegaSetEntry, slot), IT_W, 2, false, J::TC_HASH_DATA);
    Inst* isTr = J::ldOff(f, bHit, ms, (i64)offsetof(MegaSetEntry, isTrans), IT_W, 1, false, J::TC_HASH_DATA);
    J::condBr(f, bHit, J::binC(f, bHit, Op::Eq, isTr, 0), bStore, bTrans, 850);

    Inst* mcap = J::ldOff(f, bTrans, p, (i64)offsetof(JSObject, cap), IT_W, 4, false, J::TC_OBJ_SHAPE);
    Inst* trOk = J::binW(f, bTrans, Op::And, J::binC(f, bTrans, Op::Eq, isTr, 1),
                         J::binW(f, bTrans, Op::And, J::flagMaskZero(f, bTrans, fl, OBJ_ODD), J::binW(f, bTrans, Op::LtU, msl, mcap)));
    J::condBr(f, bTrans, trOk, bTransDo, bMiss, 999);
    Inst* nsid = J::ldOff(f, bTransDo, ms, (i64)offsetof(MegaSetEntry, newShapeId), IT_W, 4, false, J::TC_HASH_DATA);
    J::st(f, bTransDo, p, nsid, 4, J::TC_OBJ_SHAPE);
    Inst* mepAddr = J::kW(f, bTransDo, (i64)(uintptr_t)&objMetaEpoch);
    J::stVal(f, bTransDo, mepAddr, J::binVal(f, bTransDo, Op::Add, J::ldVal(f, bTransDo, mepAddr, J::TC_EPOCH), J::kVal(f, bTransDo, 1)), J::TC_EPOCH);
    J::stPtr(f, bTransDo, J::kW(f, bTransDo, (i64)(uintptr_t)&valArr), J::kW(f, bTransDo, 0), J::TC_EPOCH);
    J::br(f, bTransDo, bStore);

    Inst* sp = J::ldOffPtr(f, bStore, p, (i64)offsetof(JSObject, slots), J::TC_OBJ_SLOTS_PTR);
    J::stVal(f, bStore, J::elemPtr(f, bStore, sp, msl, 3), val, TC_ANY);
    if (!knownNum) {
      J::emitSlabWriteBarrier<ObjSlabPool>(f, bStore, p);
      J::stOff(f, bStore, p, (i64)offsetof(JSObject, flags), J::binC(f, bStore, Op::Or, fl, OBJ_HAS_HEAP), 4, J::TC_OBJ_FLAGS);
    }
    VmIRBuilder{f}.ret(bStore, J::kW(f, bStore, 1));
    VmIRBuilder{f}.ret(bMiss, J::kW(f, bMiss, 0));
  };

  buildMegaGet("js_mega_get_obj", false);
  buildMegaGet("js_mega_get_any", true);
  buildMegaSet("js_mega_set_num", true);
  buildMegaSet("js_mega_set_any", false);

  if (verifyIr)
    J::verifyIrTypes(M);
  CompileOptions opt;
  opt.optLevel = 2;
  opt.jitFast = false;
  opt.strictAlias = 1;
  opt.mathErrno = false;
  opt.verifyIr = verifyIr;
  opt.dumpIr = false;
  auto img = std::make_unique<JitImage>();
  Obj o;
  StrBuf err;
  if (jitCompileIR(M, T, opt, *img, o, &err, &syms, nullptr, &codeArenas.cold)) {
    void* g0 = img->lookup(o, "js_mega_get_obj");
    void* g1 = img->lookup(o, "js_mega_get_any");
    void* s0 = img->lookup(o, "js_mega_set_num");
    void* s1 = img->lookup(o, "js_mega_set_any");
    if (g0 && g1 && s0 && s1) {
      megaGetObjStub = g0;
      megaGetAnyStub = g1;
      megaSetNumStub = s0;
      megaSetAnyStub = s1;
      megaStubImg = std::move(img);
    }
  }
}

#ifdef RIVR_JS_WASM
        if (allowWasmI32 && !hasBigInt && rtPtr && in.imm < jitUse(jf)->callICs.size()) {
          const CallIC& cic = jitUse(jf)->callICs[in.imm];
          if (!cic.mega && cic.count == 1) {
            if (JSWasmFunc* wf = asWasmFuncVal(cic.targets[0]);
                wf && wf->noTrap && wf->directFn && wf->inst && wf->fastKind >= 1 && wf->fastKind <= 4) {
              u32 wantArgc = (wf->fastKind == 1 || wf->fastKind == 3) ? 1u : 2u;
              bool isI32 = (wf->fastKind == 1 || wf->fastKind == 2);
              if (in.aux == wantArgc) {
                u32 pops = in.aux + (in.op == BcOp::CallMethod ? 2u : 1u);
                for (u32 k = 0; k < pops; k++)
                  popV();
                stk.push_back({isI32 ? (u8)LT_I32 : (u8)LT_NUM, false, 0x7f, -1, -1, -1, false, false,
                               isI32 ? (u8)32 : (u8)64});
                break;
              }
            }
          }
        }
#endif
        int del = stackDelta(jf, in);
        while (del < 0 && !stk.empty()) {
          stk.pop_back();
          del++;
        }
        stk.push_back({});
        break;
      }
      default: {
        int del = stackDelta(jf, in);
        while (del < 0 && !stk.empty()) {
          stk.pop_back();
          del++;
        }
        if (del > 0)
          for (int k = 0; k < del; k++)
            stk.push_back({});
        else if (!stk.empty() && in.op != BcOp::StoreCell && in.op != BcOp::StoreUpval && in.op != BcOp::StoreGlobal)
          stk.back() = {};
        break;
      }
      }
    }
    storedInTry();
    return pc;
  };

  std::vector<bool> d1, d2, d3, d5, hasMulCtr(nl, false), hasWideAdd(nl, false);
  std::vector<u8> d4, d6, d7;
  std::vector<u8> cur(nl), curB(nl), curNN(nl), tCur(nl), tCurB(nl);
  std::vector<SVal> curStk;
  curStk.reserve(16);
  for (bool chg = true; chg;) {
    chg = false;
    for (u32 bi = 0; bi < numB; bi++) {
      if (!dirty[bi] || !reached[bi])
        continue;
      dirty[bi] = 0;
      u32 start = blockStart[bi];
      size_t off = (size_t)bi * nl;
      if (nl) {
        std::memcpy(cur.data(), st.data() + off, nl);
        std::memcpy(curB.data(), stBits.data() + off, nl);
        std::memcpy(curNN.data(), stNonNeg.data() + off, nl);
      }
      curStk = stStk[bi];
      int relA = -1, relB = -1, relBLoc = -1;
      u8 relBBits = 64;
      u32 endPc = simBlock(start, cur, curB, curNN, curStk, false, d1, d2, d5, d3, d4, d6, d7, hasMulCtr, hasWideAdd, relA, relB, relBLoc, relBBits);
      chg |= std::exchange(handlerChg, false);
      if (endPc < n) {
        const BcInst& in = jf->code[endPc];
        if (in.op == BcOp::Jmp)
          chg |= merge(in.imm, cur, curB, curNN, curStk);
        else if (in.op == BcOp::Switch) {
          for (u32 t : jf->switches[in.imm].uniqueTargets)
            chg |= merge(t, cur, curB, curNN, curStk);
        } else if (in.op == BcOp::JmpFalse || in.op == BcOp::JmpTrue || in.op == BcOp::JmpNotNullish) {
          if ((in.op == BcOp::JmpFalse || in.op == BcOp::JmpTrue) && (relA >= 0 || relB >= 0 || relBLoc >= 0)) {
            if (nl) {
              std::memcpy(tCur.data(), cur.data(), nl);
              std::memcpy(tCurB.data(), curB.data(), nl);
            }
            if (relA >= 0 && tCur[(u32)relA] == LT_TA_INT)
              tCur[(u32)relA] = LT_CTR;
            if (relB >= 0 && tCur[(u32)relB] == LT_TA_INT)
              tCur[(u32)relB] = LT_CTR;
            if (relBLoc >= 0 && curNN[(u32)relBLoc] && tCurB[(u32)relBLoc] > relBBits)
              tCurB[(u32)relBLoc] = relBBits;
            chg |= merge(in.imm, in.op == BcOp::JmpTrue ? tCur : cur, in.op == BcOp::JmpTrue ? tCurB : curB, curNN, curStk);
            chg |= merge(endPc + 1, in.op == BcOp::JmpFalse ? tCur : cur, in.op == BcOp::JmpFalse ? tCurB : curB, curNN, curStk);
          } else {
            chg |= merge(in.imm, cur, curB, curNN, curStk);
            chg |= merge(endPc + 1, cur, curB, curNN, curStk);
          }
        } else if (in.op != BcOp::Ret && in.op != BcOp::Throw) {
          chg |= merge(endPc, cur, curB, curNN, curStk);
        }
      }
    }
  }

  std::vector<bool> numOk(nl, true), intOk(nl, !hasBigInt), boolOk(nl, true), hasStore(nl, false);
  std::vector<u8> maxInt(nl, 0), maxBits(nl, 0), nonNegOk(nl, 1);
  for (u32 i = 0; i < nl; i++) {
    if (bad[i])
      numOk[i] = intOk[i] = boolOk[i] = false;
    if (i < jf->nparams || bad[i]) {
      boolOk[i] = false;
      nonNegOk[i] = 0;
    }
  }
  for (u32 bi = 0; bi < numB; bi++) {
    if (!reached[bi])
      continue;
    u32 start = blockStart[bi];
    size_t off = (size_t)bi * nl;
    if (nl) {
      std::memcpy(cur.data(), st.data() + off, nl);
      std::memcpy(curB.data(), stBits.data() + off, nl);
      std::memcpy(curNN.data(), stNonNeg.data() + off, nl);
    }
    curStk = stStk[bi];
    int rA = -1, rB = -1, rBL = -1;
    u8 rBB = 64;
    simBlock(start, cur, curB, curNN, curStk, true, numOk, intOk, boolOk, hasStore, maxInt, maxBits, nonNegOk, hasMulCtr, hasWideAdd, rA, rB, rBL, rBB);
  }
  for (u32 i = 0; i < nl; i++) {
    u8 effBits = maxBits[i] ? maxBits[i] : ((maxInt[i] == LT_I32) ? 32 : (hasMulCtr[i] ? 50 : 33));
    if (maxInt[i] == LT_CTR && !hasMulCtr[i] && !hasWideAdd[i])
      effBits = std::min<u8>(effBits, 33);
    bool isCoercedI32 = (i < jf->nparams && i < 32 && (coercedI32Params & (1u << i)) && !bad[i]);
    if (isCoercedI32) {
      if (intOk[i] && maxInt[i] != LT_TA_INT) {
        out.intLoc[i] = IL_EXACT;
        out.intBits[i] = effBits;
        out.verifiedI32Params |= (1u << i);
      }
      continue;
    }
    bool isAssumedI32 = (i < jf->nparams && i < 32 && (assumedI32Params & (1u << i)) && !bad[i]);
    if (isAssumedI32) {
      if (intOk[i] && maxInt[i] != LT_TA_INT) {
        out.intLoc[i] = IL_EXACT;
        out.intBits[i] = std::max<u8>(32, effBits);
        out.verifiedI32Params |= (1u << i);
        out.verifiedExactI32Params |= (1u << i);
      } else if (numOk[i]) {
        out.numLoc[i] = true;
        out.verifiedNumParams |= (1u << i);
      }
      continue;
    }
    bool isAssumedParam = (i < jf->nparams && i < 32 && (assumedNumParams & (1u << i)) && !bad[i]);
    if (isAssumedParam) {
      if (numOk[i]) {
        out.numLoc[i] = true;
        out.verifiedNumParams |= (1u << i);
      }
      continue;
    }
    if (!hasStore[i])
      continue;
    if (intOk[i]) {
      out.intLoc[i] = (maxInt[i] == LT_TA_INT) ? IL_TA_INT : IL_EXACT;
      if (maxInt[i] != LT_TA_INT) {
        out.intBits[i] = effBits;
        out.intNonNeg[i] = nonNegOk[i];
      }
    } else if (numOk[i])
      out.numLoc[i] = true;
    else if (boolOk[i])
      out.boolLoc[i] = true;
  }
  return out;
}

bool JitLower::matchSimpleCtorBody(const JSProto* cp, u32 initSid, u32& finalSid, std::vector<SimpleInitField>& fields,
                         SimpleCtorInfo* meta, u32 depth,
                         const std::vector<JSVal>* knownArgs, u32 knownMask) const {
  const auto& cc = cp->code;
  if (cp->hasTry || cp->hasRest || cp->hasLoops || cp->hasArguments || cp->usesNewTarget ||
      cc.size() < 2 || cc.back().op != BcOp::Ret || cc[cc.size() - 2].op != BcOp::PushVal ||
      cp->vals[cc[cc.size() - 2].imm] != JS_UNDEF)
    return false;
  auto constOf = [&](const BcInst& bi, JSVal& out) -> bool {
    if (bi.op == BcOp::PushNum) {
      out = fromNum(cp->nums[bi.imm]);
      return true;
    }
    if (bi.op == BcOp::PushVal) {
      out = cp->vals[bi.imm];
      return true;
    }
    return false;
  };
  auto isSimplePrim = [](JSVal v) {
    return isNum(v) || v == JS_UNDEF || v == JS_NULL || v == JS_TRUE || v == JS_FALSE;
  };
  auto primTruthy = [](JSVal v) -> bool {
    if (isNum(v)) {
      double d = asNum(v);
      return d != 0.0 && !std::isnan(d);
    }
    return v == JS_TRUE;
  };
  std::vector<u8> pDefMode(cp->nparams, 0);
  std::vector<JSVal> pDefVal(cp->nparams, JS_UNDEF);
  std::vector<JSVal> locKnown(cp->nparams, JS_UNDEF);
  u32 locKnownMask = 0;
  if (knownArgs) {
    for (u32 k = 0; k < cp->nparams && k < 32; k++) {
      if (k < knownArgs->size()) {
        if (knownMask & (1u << k)) {
          locKnown[k] = (*knownArgs)[k];
          locKnownMask |= (1u << k);
        }
      } else {
        locKnown[k] = JS_UNDEF;
        locKnownMask |= (1u << k);
      }
    }
  }
  size_t p = 0, end = cc.size() - 2;
  // Match leading param default guards: `if (!r) r = 0.0;` or ES6 default params `r = 0.0`
  while (p < end) {
    JSVal dv = JS_UNDEF;
    if (p + 6 <= end && cc[p].op == BcOp::LoadLocal && cc[p].imm < cp->nparams &&
        cc[p + 1].op == BcOp::UnOp && cc[p + 1].imm == U_NOT &&
        cc[p + 2].op == BcOp::JmpFalse && cc[p + 2].imm == p + 6 &&
        constOf(cc[p + 3], dv) && cc[p + 4].op == BcOp::StoreLocal && cc[p + 4].imm == cc[p].imm &&
        cc[p + 5].op == BcOp::Pop && pDefMode[cc[p].imm] == 0) {
      u32 pi = cc[p].imm;
      pDefMode[pi] = 1;
      pDefVal[pi] = dv;
      if (pi < 32 && (locKnownMask & (1u << pi)) && isSimplePrim(locKnown[pi]) && !primTruthy(locKnown[pi]))
        locKnown[pi] = dv;
      p += 6;
      continue;
    }
    if (p + 7 <= end && cc[p].op == BcOp::LoadLocal && cc[p].imm < cp->nparams &&
        cc[p + 1].op == BcOp::PushVal && cp->vals[cc[p + 1].imm] == JS_UNDEF &&
        cc[p + 2].op == BcOp::BinOp && cc[p + 2].imm == B_SEQ &&
        cc[p + 3].op == BcOp::JmpFalse && cc[p + 3].imm == p + 7 &&
        constOf(cc[p + 4], dv) && cc[p + 5].op == BcOp::StoreLocal && cc[p + 5].imm == cc[p].imm &&
        cc[p + 6].op == BcOp::Pop && pDefMode[cc[p].imm] == 0) {
      u32 pi = cc[p].imm;
      pDefMode[pi] = 2;
      pDefVal[pi] = dv;
      if (pi < 32 && (locKnownMask & (1u << pi)) && locKnown[pi] == JS_UNDEF)
        locKnown[pi] = dv;
      p += 7;
      continue;
    }
    break;
  }
  auto evalPrimBin = [&](u32 sub, JSVal a, JSVal b, JSVal& out) -> bool {
    if (!isSimplePrim(a) || !isSimplePrim(b))
      return false;
    if (sub == B_SEQ || sub == B_SNE) {
      bool eq = (isNum(a) && isNum(b)) ? (asNum(a) == asNum(b)) : (a == b);
      out = (eq ^ (sub == B_SNE)) ? JS_TRUE : JS_FALSE;
      return true;
    }
    if (sub == B_EQ || sub == B_NE) {
      bool eq = (isNum(a) && isNum(b))                                                 ? (asNum(a) == asNum(b))
                : ((a == JS_NULL && b == JS_UNDEF) || (a == JS_UNDEF && b == JS_NULL)) ? true
                                                                                       : (a == b);
      if (a == JS_TRUE || a == JS_FALSE || b == JS_TRUE || b == JS_FALSE)
        return false;
      out = (eq ^ (sub == B_NE)) ? JS_TRUE : JS_FALSE;
      return true;
    }
    if (isNum(a) && isNum(b) && sub >= B_LT && sub <= B_GE) {
      double x = asNum(a), y = asNum(b);
      bool r = (sub == B_LT) ? (x < y) : (sub == B_LE) ? (x <= y)
                                     : (sub == B_GT)   ? (x > y)
                                                       : (x >= y);
      out = r ? JS_TRUE : JS_FALSE;
      return true;
    }
    return false;
  };
  u32 sid = initSid;
  fields.clear();
  while (p < end) {
    // Constant-branch dead-code skipping when knownArgs fold a guard condition statically (e.g. `if (p) { ... }`)
    if (locKnownMask && cc[p].op != BcOp::PushThis) {
      size_t cq = p;
      std::vector<JSVal> cstk;
      bool jumped = false;
      for (u32 st = 0; st < 16 && cq < end; st++) {
        const BcInst& bi = cc[cq];
        JSVal cv = JS_UNDEF;
        if (constOf(bi, cv) && isSimplePrim(cv)) {
          cstk.push_back(cv);
          cq++;
        } else if (bi.op == BcOp::LoadLocal && bi.imm < cp->nparams && bi.imm < 32 &&
                   (locKnownMask & (1u << bi.imm)) && isSimplePrim(locKnown[bi.imm])) {
          cstk.push_back(locKnown[bi.imm]);
          cq++;
        } else if (bi.op == BcOp::UnOp && bi.imm == U_NOT && !cstk.empty()) {
          cstk.back() = primTruthy(cstk.back()) ? JS_FALSE : JS_TRUE;
          cq++;
        } else if (bi.op == BcOp::BinOp && cstk.size() >= 2) {
          JSVal rb = cstk.back();
          cstk.pop_back();
          JSVal rr = JS_UNDEF;
          if (!evalPrimBin(bi.imm, cstk.back(), rb, rr))
            break;
          cstk.back() = rr;
          cq++;
        } else if ((bi.op == BcOp::JmpFalse || bi.op == BcOp::JmpTrue) && cstk.size() == 1 &&
                   bi.imm > cq && bi.imm <= end) {
          bool tr = primTruthy(cstk.back());
          bool take = (bi.op == BcOp::JmpFalse) ? !tr : tr;
          p = take ? bi.imm : (cq + 1);
          jumped = true;
          break;
        } else {
          break;
        }
      }
      if (jumped)
        continue;
      return false;
    }
    if (cc[p].op != BcOp::PushThis)
      return false;
    SimpleInitField sf;
    size_t setPc = 0;
    JSVal cv = JS_UNDEF;
    if (p + 4 <= end && cc[p + 2].op == BcOp::SetProp && cc[p + 3].op == BcOp::Pop) {
      if (cc[p + 1].op == BcOp::LoadLocal && cc[p + 1].imm < cp->nparams) {
        sf.kind = SF_PARAM;
        sf.paramIdx = (int)cc[p + 1].imm;
        sf.defMode = pDefMode[cc[p + 1].imm];
        sf.defVal = pDefVal[cc[p + 1].imm];
      } else if (constOf(cc[p + 1], cv)) {
        sf.kind = SF_CONST;
        sf.constVal = cv;
      } else if (meta && cc[p + 1].op == BcOp::NewArr && cc[p + 1].imm == 0) {
        sf.kind = SF_NEW_ARR;
        meta->hasNestedAlloc = true;
      } else {
        return false;
      }
      setPc = p + 2;
      p += 4;
    } else if (p + 8 <= end && cc[p + 1].op == BcOp::LoadLocal && cc[p + 1].imm < cp->nparams &&
               cc[p + 2].op == BcOp::JmpFalse && cc[p + 2].imm == p + 5 &&
               cc[p + 3].op == BcOp::LoadLocal && cc[p + 3].imm == cc[p + 1].imm &&
               cc[p + 4].op == BcOp::Jmp && cc[p + 4].imm == p + 6 &&
               constOf(cc[p + 5], cv) && cc[p + 6].op == BcOp::SetProp && cc[p + 7].op == BcOp::Pop &&
               pDefMode[cc[p + 1].imm] == 0) {
      // Ternary `this.x = (x ? x : c);`
      sf.kind = SF_PARAM;
      sf.paramIdx = (int)cc[p + 1].imm;
      sf.defMode = 1;
      sf.defVal = cv;
      setPc = p + 6;
      p += 8;
    } else if (p + 8 <= end && cc[p + 1].op == BcOp::LoadLocal && cc[p + 1].imm < cp->nparams &&
               cc[p + 2].op == BcOp::Dup && cc[p + 3].op == BcOp::JmpTrue && cc[p + 3].imm == p + 6 &&
               cc[p + 4].op == BcOp::Pop && constOf(cc[p + 5], cv) &&
               cc[p + 6].op == BcOp::SetProp && cc[p + 7].op == BcOp::Pop &&
               pDefMode[cc[p + 1].imm] == 0) {
      // Short-circuit `this.x = x || c;`
      sf.kind = SF_PARAM;
      sf.paramIdx = (int)cc[p + 1].imm;
      sf.defMode = 1;
      sf.defVal = cv;
      setPc = p + 6;
      p += 8;
    } else {
      // Try general constant-argument partial evaluation of `this.p = <expr>;` (e.g. ternary, new Array(const), new NestedCtor(...))
      bool foldedExpr = false;
      if (meta && cp->evalSites.empty()) {
        struct EvalSlot {
          u8 kind = 0;  // 0=const JSVal, 1=new Array(arrLen), 2=new NestedCtor
          JSVal v = JS_UNDEF;
          u32 arrLen = 0;
          std::shared_ptr<SimpleCtorInfo> nested;
          std::vector<std::pair<int, JSVal>> nestedArgs;
        };
        std::vector<EvalSlot> estk;
        std::vector<std::pair<u32, JSVal>> tmpGlobals;
        std::vector<JSObject*> tmpProtos;
        std::vector<std::pair<Upval*, JSVal>> tmpUvs;
        std::vector<JSClosure*> tmpNoProps;
        std::vector<std::pair<JSClosure*, JSVal>> tmpSupers;
        bool tmpFnProto = false;
        size_t q = p + 1;
        bool okE = true;
        for (u32 st = 0; st < 48 && q < end; st++) {
          const BcInst& bi = cc[q];
          if (bi.op == BcOp::SetProp && q + 1 < end && cc[q + 1].op == BcOp::Pop && estk.size() == 1) {
            const EvalSlot& res = estk[0];
            if (res.kind == 0) {
              sf.kind = SF_CONST;
              sf.constVal = res.v;
            } else if (res.kind == 1) {
              sf.kind = SF_NEW_ARR;
              sf.arrLen = res.arrLen;
              meta->hasNestedAlloc = true;
            } else {
              sf.kind = SF_NEW_CTOR;
              sf.nestedCtor = res.nested;
              sf.nestedArgs = res.nestedArgs;
              meta->hasNestedAlloc = true;
            }
            for (auto& g : tmpGlobals)
              meta->globalGuards.push_back(g);
            for (JSObject* mo : tmpProtos)
              meta->protoMarkObjs.push_back(mo);
            for (auto& u : tmpUvs)
              meta->extUvGuards.push_back(u);
            for (JSClosure* nc : tmpNoProps)
              meta->noPropsGuards.push_back(nc);
            for (auto& sg : tmpSupers)
              meta->superCtorGuards.push_back(sg);
            if (tmpFnProto)
              meta->needsFnProtoMark = true;
            setPc = q;
            p = q + 2;
            foldedExpr = true;
            break;
          }
          JSVal ecv = JS_UNDEF;
          if (constOf(bi, ecv)) {
            estk.push_back({0, ecv, 0, nullptr, {}});
            q++;
          } else if (bi.op == BcOp::LoadLocal && bi.imm < cp->nparams && bi.imm < 32 &&
                     (locKnownMask & (1u << bi.imm))) {
            estk.push_back({0, locKnown[bi.imm], 0, nullptr, {}});
            q++;
          } else if (bi.op == BcOp::LoadGlobal && !rt.isGlobalDeleted(bi.imm) && bi.imm < rt.globals.size() && rt.globals[bi.imm] != JS_TDZ &&
                     (bi.imm >= rt.globalMutInFn.size() || !rt.globalMutInFn[bi.imm])) {
            JSVal gv = rt.globals[bi.imm];
            tmpGlobals.push_back({bi.imm, gv});
            estk.push_back({0, gv, 0, nullptr, {}});
            q++;
          } else if (bi.op == BcOp::LoadUpval && jitUse(cp)->singleClosure && bi.imm < 64 &&
                     ((cp->constUpvalMask | cp->iifeConstUpvalMask) & (1ULL << bi.imm)) &&
                     bi.imm < jitUse(cp)->singleClosure->nupvals && jitUse(cp)->singleClosure->upvals[bi.imm]) {
            Upval* uv = jitUse(cp)->singleClosure->upvals[bi.imm];
            tmpUvs.push_back({uv, uv->val});
            estk.push_back({0, uv->val, 0, nullptr, {}});
            q++;
          } else if (bi.op == BcOp::GetProp && !estk.empty() && estk.back().kind == 0) {
            JSVal curV = estk.back().v;
            JSObject* o = isTag(curV, TAG_OBJ)    ? asPtr<JSObject>(curV)
                          : isTag(curV, TAG_FUNC) ? asPtr<JSClosure>(curV)->props
                                                  : nullptr;
            if (!o || (o->flags & (OBJ_PROXY | OBJ_HAS_ACC | OBJ_DICT))) {
              okE = false;
              break;
            }
            const PropIC& gic = jitUse(cp)->propICs[bi.imm];
            JSVal nv = rt.peekProp(o, gic.propId);
            if (nv == JS_UNDEF) {
              okE = false;
              break;
            }
            tmpProtos.push_back(o);
            estk.back().v = nv;
            q++;
          } else if (bi.op == BcOp::Dup && !estk.empty()) {
            estk.push_back(estk.back());
            q++;
          } else if (bi.op == BcOp::Pop && !estk.empty()) {
            estk.pop_back();
            q++;
          } else if (bi.op == BcOp::UnOp && bi.imm == U_NOT && !estk.empty() && estk.back().kind == 0 &&
                     isSimplePrim(estk.back().v)) {
            estk.back().v = primTruthy(estk.back().v) ? JS_FALSE : JS_TRUE;
            q++;
          } else if (bi.op == BcOp::BinOp && estk.size() >= 2 && estk.back().kind == 0 &&
                     estk[estk.size() - 2].kind == 0) {
            JSVal rb = estk.back().v;
            estk.pop_back();
            JSVal rr = JS_UNDEF;
            if (!evalPrimBin(bi.imm, estk.back().v, rb, rr)) {
              okE = false;
              break;
            }
            estk.back().v = rr;
            q++;
          } else if (bi.op == BcOp::Jmp && bi.imm > q && bi.imm <= end) {
            q = bi.imm;
          } else if ((bi.op == BcOp::JmpFalse || bi.op == BcOp::JmpTrue) && !estk.empty() &&
                     estk.back().kind == 0 && isSimplePrim(estk.back().v) && bi.imm > q && bi.imm <= end) {
            bool tr = primTruthy(estk.back().v);
            estk.pop_back();
            bool take = (bi.op == BcOp::JmpFalse) ? !tr : tr;
            q = take ? bi.imm : (q + 1);
          } else if (bi.op == BcOp::NewArr && bi.imm == 0) {
            estk.push_back({1, JS_UNDEF, 0, nullptr, {}});
            q++;
          } else if (bi.op == BcOp::Construct && estk.size() >= (size_t)bi.aux + 1) {
            u32 ac = bi.aux;
            const CallIC& cic = jitUse(cp)->callICs[bi.imm];
            const EvalSlot& cal = estk[estk.size() - ac - 1];
            if (cic.mega || cic.count != 1 || cal.kind != 0 || cal.v != cic.targets[0]) {
              okE = false;
              break;
            }
            if (cal.v == fromPtr(TAG_FUNC, rt.arrayCtor)) {
              if (ac == 0) {
                estk.resize(estk.size() - 1);
                estk.push_back({1, JS_UNDEF, 0, nullptr, {}});
                q++;
              } else if (ac == 1 && estk.back().kind == 0 && isNum(estk.back().v)) {
                double d = asNum(estk.back().v);
                u32 al = (u32)d;
                if (d >= 0.0 && d <= (double)ARR_INLINE_CAP && (double)al == d) {
                  estk.resize(estk.size() - 2);
                  estk.push_back({1, JS_UNDEF, al, nullptr, {}});
                  q++;
                } else {
                  okE = false;
                  break;
                }
              } else {
                okE = false;
                break;
              }
            } else if (depth < 2 && isTag(cal.v, TAG_FUNC) && ac <= 6) {
              bool allConstA = true;
              std::vector<JSVal> nKnown;
              std::vector<std::pair<int, JSVal>> nargs;
              for (u32 k = 0; k < ac; k++) {
                const EvalSlot& as = estk[estk.size() - ac + k];
                if (as.kind != 0) {
                  allConstA = false;
                  break;
                }
                nKnown.push_back(as.v);
                nargs.push_back({-1, as.v});
              }
              if (!allConstA) {
                okE = false;
                break;
              }
              u32 nKnownMask = ac ? ((1u << ac) - 1u) : 0u;
              JSClosure* ncl = asPtr<JSClosure>(cal.v);
              SimpleCtorInfo nested;
              if (!resolveSimpleCtor(ncl, nested, depth + 1, &nKnown, nKnownMask)) {
                okE = false;
                break;
              }
              if (ncl->props)
                tmpProtos.push_back(ncl->props);
              if (nested.isForwardCtor) {
                tmpFnProto = true;
                if (nested.tgtCl->props)
                  tmpProtos.push_back(nested.tgtCl->props);
                else
                  tmpNoProps.push_back(nested.tgtCl);
                if (nested.guardSelfUv)
                  tmpUvs.push_back({nested.guardSelfUv, nested.expectedSelfFn});
              }
              for (auto& g : nested.globalGuards)
                tmpGlobals.push_back(g);
              for (JSObject* mo : nested.protoMarkObjs)
                tmpProtos.push_back(mo);
              for (auto& u : nested.extUvGuards)
                tmpUvs.push_back(u);
              for (JSClosure* nc : nested.noPropsGuards)
                tmpNoProps.push_back(nc);
              for (auto& sg : nested.superCtorGuards)
                tmpSupers.push_back(sg);
              if (nested.needsFnProtoMark)
                tmpFnProto = true;
              estk.resize(estk.size() - ac - 1);
              estk.push_back({2, JS_UNDEF, 0, std::make_shared<SimpleCtorInfo>(std::move(nested)), std::move(nargs)});
              q++;
            } else {
              okE = false;
              break;
            }
          } else {
            okE = false;
            break;
          }
        }
        (void)okE;
      }
      if (foldedExpr) {
        // handled above
      } else if (meta && cp->evalSites.empty() && p + 3 < end &&
                 ((cc[p + 1].op == BcOp::LoadGlobal && !rt.isGlobalDeleted(cc[p + 1].imm) && cc[p + 1].imm < rt.globals.size() && rt.globals[cc[p + 1].imm] != JS_TDZ) ||
                  (cc[p + 1].op == BcOp::LoadUpval && jitUse(cp)->singleClosure && cc[p + 1].imm < 64 &&
                   ((cp->constUpvalMask | cp->iifeConstUpvalMask) & (1ULL << cc[p + 1].imm)) &&
                   cc[p + 1].imm < jitUse(cp)->singleClosure->nupvals && jitUse(cp)->singleClosure->upvals[cc[p + 1].imm]))) {
        // Match `this.p = Global/Upval.Prop`, `this.p = new Array()`, or `this.p = new NestedCtor(const/param...)`
        bool isUvBase = (cc[p + 1].op == BcOp::LoadUpval);
        u32 gid = cc[p + 1].imm;
        Upval* baseUv = isUvBase ? jitUse(cp)->singleClosure->upvals[gid] : nullptr;
        JSVal gv = isUvBase ? baseUv->val : rt.globals[gid];
        JSVal curV = gv;
        size_t q = p + 2;
        std::vector<JSObject*> chainMarks;
        bool chainOk = true;
        while (q < end && cc[q].op == BcOp::GetProp) {
          JSObject* o = isTag(curV, TAG_OBJ)    ? asPtr<JSObject>(curV)
                        : isTag(curV, TAG_FUNC) ? asPtr<JSClosure>(curV)->props
                                                : nullptr;
          if (!o || (o->flags & (OBJ_PROXY | OBJ_HAS_ACC | OBJ_DICT))) {
            chainOk = false;
            break;
          }
          const PropIC& gic = jitUse(cp)->propICs[cc[q].imm];
          JSVal nv = rt.peekProp(o, gic.propId);
          if (nv == JS_UNDEF) {
            chainOk = false;
            break;
          }
          chainMarks.push_back(o);
          curV = nv;
          q++;
        }
        if (!chainOk)
          return false;
        auto addBaseGuard = [&]() {
          if (isUvBase)
            meta->extUvGuards.push_back({baseUv, gv});
          else
            meta->globalGuards.push_back({gid, gv});
        };
        if (q + 2 <= end && cc[q].op == BcOp::SetProp && cc[q + 1].op == BcOp::Pop) {
          sf.kind = SF_CONST;
          sf.constVal = curV;
          addBaseGuard();
          for (JSObject* mo : chainMarks)
            meta->protoMarkObjs.push_back(mo);
          setPc = q;
          p = q + 2;
        } else if (q + 3 <= end && cc[q].op == BcOp::Construct && cc[q].aux == 0 &&
                   cc[q + 1].op == BcOp::SetProp && cc[q + 2].op == BcOp::Pop &&
                   curV == fromPtr(TAG_FUNC, rt.arrayCtor)) {
          const CallIC& cic = jitUse(cp)->callICs[cc[q].imm];
          if (cic.mega || cic.count != 1 || cic.targets[0] != curV)
            return false;
          sf.kind = SF_NEW_ARR;
          meta->hasNestedAlloc = true;
          addBaseGuard();
          for (JSObject* mo : chainMarks)
            meta->protoMarkObjs.push_back(mo);
          setPc = q + 1;
          p = q + 3;
        } else if (depth < 2 && isTag(curV, TAG_FUNC)) {
          std::vector<std::pair<int, JSVal>> nargs;
          size_t aq = q;
          while (aq < end && nargs.size() < 6 && cc[aq].op != BcOp::Construct) {
            JSVal acv = JS_UNDEF;
            if (constOf(cc[aq], acv)) {
              nargs.push_back({-1, acv});
              aq++;
            } else if (cc[aq].op == BcOp::LoadLocal && cc[aq].imm < cp->nparams && pDefMode[cc[aq].imm] == 0) {
              nargs.push_back({(int)cc[aq].imm, JS_UNDEF});
              aq++;
            } else {
              break;
            }
          }
          if (!(aq + 3 <= end && cc[aq].op == BcOp::Construct && cc[aq].aux == nargs.size() &&
                cc[aq + 1].op == BcOp::SetProp && cc[aq + 2].op == BcOp::Pop))
            return false;
          const CallIC& cic = jitUse(cp)->callICs[cc[aq].imm];
          if (cic.mega || cic.count != 1 || cic.targets[0] != curV)
            return false;
          JSClosure* ncl = asPtr<JSClosure>(curV);
          std::vector<JSVal> nKnown;
          u32 nKnownMask = 0;
          for (size_t ki = 0; ki < nargs.size() && ki < 32; ki++) {
            if (nargs[ki].first < 0) {
              nKnown.push_back(nargs[ki].second);
              nKnownMask |= (1u << ki);
            } else if ((u32)nargs[ki].first < 32 && (locKnownMask & (1u << (u32)nargs[ki].first))) {
              nKnown.push_back(locKnown[(u32)nargs[ki].first]);
              nKnownMask |= (1u << ki);
            } else {
              nKnown.push_back(JS_UNDEF);
            }
          }
          SimpleCtorInfo nested;
          if (!resolveSimpleCtor(ncl, nested, depth + 1, &nKnown, nKnownMask))
            return false;
          sf.kind = SF_NEW_CTOR;
          sf.nestedArgs = std::move(nargs);
          meta->hasNestedAlloc = true;
          addBaseGuard();
          for (JSObject* mo : chainMarks)
            meta->protoMarkObjs.push_back(mo);
          if (ncl->props)
            meta->protoMarkObjs.push_back(ncl->props);
          if (nested.isForwardCtor) {
            meta->needsFnProtoMark = true;
            if (nested.tgtCl->props)
              meta->protoMarkObjs.push_back(nested.tgtCl->props);
            else
              meta->noPropsGuards.push_back(nested.tgtCl);
            if (nested.guardSelfUv)
              meta->extUvGuards.push_back({nested.guardSelfUv, nested.expectedSelfFn});
          }
          for (auto& g : nested.globalGuards)
            meta->globalGuards.push_back(g);
          for (JSObject* mo : nested.protoMarkObjs)
            meta->protoMarkObjs.push_back(mo);
          for (auto& u : nested.extUvGuards)
            meta->extUvGuards.push_back(u);
          for (JSClosure* nc : nested.noPropsGuards)
            meta->noPropsGuards.push_back(nc);
          for (auto& sg : nested.superCtorGuards)
            meta->superCtorGuards.push_back(sg);
          if (nested.needsFnProtoMark)
            meta->needsFnProtoMark = true;
          sf.nestedCtor = std::make_shared<SimpleCtorInfo>(std::move(nested));
          setPc = aq + 1;
          p = aq + 3;
        } else {
          return false;
        }
      } else {
        return false;
      }
    }
    const PropIC& pic = jitUse(cp)->propICs[cc[setPc].imm];
    if (pic.mega || pic.count != 1 || pic.entries[0].kind != PK_TRANS ||
        pic.entries[0].shapeId != sid || rt.shapes[pic.entries[0].newShapeId].nslots > INLINE_SLOTS)
      return false;
    sf.propId = pic.propId;
    sf.slot = pic.entries[0].slot;
    sid = pic.entries[0].newShapeId;
    fields.push_back(std::move(sf));
  }
  if (fields.empty() && end != 0)
    return false;
  finalSid = sid;
  return true;
}

bool JitLower::isForwardCtorAllowed(JSClosure* ccl, JSObject* po, bool markConst, Upval** outSelfUv,
                          bool* outStaticNonEmpty) const {
  if (outSelfUv)
    *outSelfUv = nullptr;
  if (outStaticNonEmpty)
    *outStaticNonEmpty = false;
  u32 uv = ccl->proto->forwardCtorSelfUv;
  if (uv == UINT32_MAX)
    return true;
  if (uv >= 64 || !ccl->proto->evalSites.empty() || !ccl->props || rt.anyFuncOwnApply ||
      ccl->nupvals <= uv || !ccl->upvals[uv] || ccl->upvals[uv]->val != fromPtr(TAG_FUNC, ccl))
    return false;
  bool isConstUv = (((ccl->proto->constUpvalMask | ccl->proto->iifeConstUpvalMask) & (1ULL << uv)) != 0);
  if (!isConstUv) {
    if (!outSelfUv)
      return false;
    *outSelfUv = ccl->upvals[uv];
  }
  if (!ccl->proto->forwardCtorStatic && rt.peekProp(po, rt.propConstructor) != fromPtr(TAG_FUNC, ccl))
    return false;
  if (ccl->props->flags & (OBJ_PROXY | OBJ_HAS_ACC | OBJ_DICT | OBJ_CONST_TAINTED))
    return false;
  JSVal sv = rt.peekProp(ccl->props, ccl->proto->forwardCtorPropId);
  if (!isTag(sv, TAG_FUNC))
    return false;
  JSClosure* ecl = asPtr<JSClosure>(sv);
  if (ccl->proto->forwardCtorStatic) {
    if (!ecl->proto || ecl->proto->isLazy || ecl->proto->usesNewTarget || (ecl->props && rt.objHasOwn(ecl->props, rt.propApply)))
      return false;
  } else {
    if (!ecl->proto || ecl->proto->isLazy || ecl->proto->hasTry || ecl->proto->usesNewTarget ||
        (ecl->props && rt.objHasOwn(ecl->props, rt.propApply)))
      return false;
    bool isEmptyStatic = (ecl->proto->code.size() == 2 && ecl->proto->code[0].op == BcOp::PushVal &&
                          ecl->proto->vals[ecl->proto->code[0].imm] == JS_UNDEF && ecl->proto->code[1].op == BcOp::Ret);
    if (!isEmptyStatic) {
      if (!outStaticNonEmpty)
        return false;
      *outStaticNonEmpty = true;
    }
  }
  if (markConst)
    rt.watchConstObjProp(ccl->props, ccl->proto->forwardCtorPropId);
  return true;
}

bool JitLower::resolveSimpleCtorWithProto(JSClosure* ccl, JSObject* po, u32 initSid, SimpleCtorInfo& out, u32 depth,
                                const std::vector<JSVal>* knownArgs, u32 knownMask) const {
  if (!ccl || !ccl->props || !ccl->proto || ccl->proto->isLazy || ccl->proto->usesUserNewTarget || depth > 4)
    return false;
  if (ccl->proto->isDerivedCtor) {
    const JSProto* cp = ccl->proto;
    if (cp->hasTry || cp->hasRest || cp->hasLoops || cp->hasArguments || !cp->evalSites.empty() ||
        cp->derivedThisLocal == UINT32_MAX || !isTag(ccl->superCtor, TAG_FUNC))
      return false;
    JSClosure* scl = asPtr<JSClosure>(ccl->superCtor);
    const auto& cc = cp->code;
    // Match derived ctor prologue: PushThis; StoreLocal(derivedThis); Pop; GetNewTarget; StoreLocal(nt); Pop
    if (cc.size() < 12 || cc[0].op != BcOp::PushThis || cc[1].op != BcOp::StoreLocal ||
        cc[1].imm != cp->derivedThisLocal || cc[2].op != BcOp::Pop ||
        cc[3].op != BcOp::GetNewTarget || cc[4].op != BcOp::StoreLocal || cc[5].op != BcOp::Pop)
      return false;
    u32 ntLoc = cc[4].imm;
    // Expect epilogue: LoadLocal(derivedThisLocal); Ret (or PushVal(JS_UNDEF); Ret)
    size_t end = cc.size();
    if (cc[end - 1].op != BcOp::Ret)
      return false;
    if (cc[end - 2].op == BcOp::LoadLocal && cc[end - 2].imm == cp->derivedThisLocal)
      end -= 2;
    else if (cc[end - 2].op == BcOp::PushVal && cp->vals[cc[end - 2].imm] == JS_UNDEF)
      end -= 2;
    else
      return false;
    if (end < 10 || cc[end - 1].op != BcOp::Pop || cc[end - 2].op != BcOp::StoreLocal ||
        cc[end - 2].imm != cp->derivedThisLocal || cc[end - 3].op != BcOp::CallSuper ||
        cc[end - 4].op != BcOp::LoadLocal || cc[end - 4].imm != ntLoc)
      return false;
    u32 superAc = cc[end - 3].imm;
    if (superAc > 6)
      return false;
    size_t argEnd = end - 4;
    auto constOf = [&](const BcInst& bi, JSVal& ov) -> bool {
      if (bi.op == BcOp::PushNum) {
        ov = fromNum(cp->nums[bi.imm]);
        return true;
      }
      if (bi.op == BcOp::PushVal) {
        ov = cp->vals[bi.imm];
        return true;
      }
      return false;
    };
    auto isSimplePrim = [](JSVal v) {
      return isNum(v) || v == JS_UNDEF || v == JS_NULL || v == JS_TRUE || v == JS_FALSE;
    };
    auto primTruthy = [](JSVal v) -> bool {
      if (isNum(v)) {
        double d = asNum(v);
        return d != 0.0 && !std::isnan(d);
      }
      return v == JS_TRUE;
    };
    std::vector<JSVal> locKnown(cp->nparams, JS_UNDEF);
    u32 locKnownMask = 0;
    if (knownArgs) {
      for (u32 k = 0; k < cp->nparams && k < 32; k++) {
        if (k < knownArgs->size()) {
          if (knownMask & (1u << k)) {
            locKnown[k] = (*knownArgs)[k];
            locKnownMask |= (1u << k);
          }
        } else {
          locKnown[k] = JS_UNDEF;
          locKnownMask |= (1u << k);
        }
      }
    }
    struct DSlot {
      bool isConst = false;
      JSVal v = JS_UNDEF;
      int paramIdx = -1;
    };
    std::vector<DSlot> dstk;
    std::vector<std::pair<u32, JSVal>> dGlobals;
    std::vector<std::pair<Upval*, JSVal>> dUvs;
    size_t q = 6;
    for (u32 st = 0; st < 48 && q < argEnd; st++) {
      const BcInst& bi = cc[q];
      JSVal cv = JS_UNDEF;
      if (constOf(bi, cv)) {
        dstk.push_back({true, cv, -1});
        q++;
      } else if (bi.op == BcOp::LoadLocal && bi.imm < cp->nparams) {
        if (bi.imm < 32 && (locKnownMask & (1u << bi.imm)))
          dstk.push_back({true, locKnown[bi.imm], -1});
        else
          dstk.push_back({false, JS_UNDEF, (int)bi.imm});
        q++;
      } else if (bi.op == BcOp::LoadGlobal && bi.imm < rt.globals.size() && rt.globals[bi.imm] != JS_TDZ &&
                 (bi.imm >= rt.globalMutInFn.size() || !rt.globalMutInFn[bi.imm])) {
        JSVal gv = rt.globals[bi.imm];
        dGlobals.push_back({bi.imm, gv});
        dstk.push_back({true, gv, -1});
        q++;
      } else if (bi.op == BcOp::LoadUpval && jitUse(cp)->singleClosure && bi.imm < 64 &&
                 ((cp->constUpvalMask | cp->iifeConstUpvalMask) & (1ULL << bi.imm)) &&
                 bi.imm < jitUse(cp)->singleClosure->nupvals && jitUse(cp)->singleClosure->upvals[bi.imm]) {
        Upval* uv = jitUse(cp)->singleClosure->upvals[bi.imm];
        dUvs.push_back({uv, uv->val});
        dstk.push_back({true, uv->val, -1});
        q++;
      } else if (bi.op == BcOp::Dup && !dstk.empty()) {
        dstk.push_back(dstk.back());
        q++;
      } else if (bi.op == BcOp::Pop && !dstk.empty()) {
        dstk.pop_back();
        q++;
      } else if (bi.op == BcOp::UnOp && bi.imm == U_NOT && !dstk.empty() && dstk.back().isConst &&
                 isSimplePrim(dstk.back().v)) {
        dstk.back().v = primTruthy(dstk.back().v) ? JS_FALSE : JS_TRUE;
        q++;
      } else if (bi.op == BcOp::BinOp && dstk.size() >= 2 && dstk.back().isConst &&
                 dstk[dstk.size() - 2].isConst && isSimplePrim(dstk.back().v) &&
                 isSimplePrim(dstk[dstk.size() - 2].v) && (bi.imm == B_SEQ || bi.imm == B_SNE)) {
        JSVal b = dstk.back().v;
        dstk.pop_back();
        JSVal a = dstk.back().v;
        bool eq = (isNum(a) && isNum(b)) ? (asNum(a) == asNum(b)) : (a == b);
        dstk.back().v = (eq ^ (bi.imm == B_SNE)) ? JS_TRUE : JS_FALSE;
        q++;
      } else if (bi.op == BcOp::Jmp && bi.imm > q && bi.imm <= argEnd) {
        q = bi.imm;
      } else if ((bi.op == BcOp::JmpFalse || bi.op == BcOp::JmpTrue) && !dstk.empty() &&
                 dstk.back().isConst && isSimplePrim(dstk.back().v) && bi.imm > q && bi.imm <= argEnd) {
        bool tr = primTruthy(dstk.back().v);
        dstk.pop_back();
        bool take = (bi.op == BcOp::JmpFalse) ? !tr : tr;
        q = take ? bi.imm : (q + 1);
      } else {
        return false;
      }
    }
    if (q != argEnd || dstk.size() != superAc)
      return false;
    std::vector<JSVal> sKnown(superAc, JS_UNDEF);
    u32 sKnownMask = 0;
    for (u32 k = 0; k < superAc; k++) {
      if (dstk[k].isConst) {
        sKnown[k] = dstk[k].v;
        sKnownMask |= (1u << k);
      }
    }
    if (!resolveSimpleCtorWithProto(scl, po, initSid, out, depth + 1, &sKnown, sKnownMask))
      return false;
    // Remap super's param indices to derived ctor's params / constants
    for (auto& sf : out.fields) {
      if (sf.kind == SF_PARAM && sf.paramIdx >= 0) {
        if ((u32)sf.paramIdx >= superAc) {
          JSVal dv = sf.defMode != 0 ? sf.defVal : JS_UNDEF;
          sf.kind = SF_CONST;
          sf.paramIdx = -1;
          sf.constVal = dv;
        } else if (dstk[(u32)sf.paramIdx].isConst) {
          JSVal av = dstk[(u32)sf.paramIdx].v;
          if (sf.defMode == 2 && av == JS_UNDEF)
            av = sf.defVal;
          else if (sf.defMode == 1 && isSimplePrim(av) && !primTruthy(av))
            av = sf.defVal;
          sf.kind = SF_CONST;
          sf.paramIdx = -1;
          sf.constVal = av;
        } else {
          sf.paramIdx = dstk[(u32)sf.paramIdx].paramIdx;
        }
      } else if (sf.kind == SF_NEW_CTOR) {
        for (auto& na : sf.nestedArgs) {
          if (na.first >= 0) {
            if ((u32)na.first >= superAc) {
              na.first = -1;
              na.second = JS_UNDEF;
            } else if (dstk[(u32)na.first].isConst) {
              na.second = dstk[(u32)na.first].v;
              na.first = -1;
            } else {
              na.first = dstk[(u32)na.first].paramIdx;
            }
          }
        }
      }
    }
    out.superCtorGuards.push_back({ccl, ccl->superCtor});
    for (auto& g : dGlobals)
      out.globalGuards.push_back(g);
    for (auto& u : dUvs)
      out.extUvGuards.push_back(u);
    return true;
  }
  if (ccl->proto->usesNewTarget)
    return false;
  Upval* selfUv = nullptr;
  bool staticNonEmpty = false;
  if (ccl->proto->forwardCtorPropId != UINT32_MAX && rt.fnFnApply != JS_UNDEF &&
      rt.peekProp(rt.fnProto, rt.propApply) == rt.fnFnApply &&
      isForwardCtorAllowed(ccl, po, true, &selfUv, &staticNonEmpty)) {
    if (staticNonEmpty) {
      JSVal sv = rt.peekProp(ccl->props, ccl->proto->forwardCtorPropId);
      JSVal iv = rt.peekProp(po, ccl->proto->forwardCtorPropId);
      if (isTag(sv, TAG_FUNC) && isTag(iv, TAG_FUNC)) {
        JSClosure* scl = asPtr<JSClosure>(sv);
        JSClosure* icl = asPtr<JSClosure>(iv);
        u32 tmpSid = initSid;
        std::vector<SimpleInitField> tmpFields;
        bool isEmptyProto = (icl->proto && !icl->proto->isLazy && !icl->proto->hasTry &&
                             !(icl->props && rt.objHasOwn(icl->props, rt.propApply)) &&
                             ((icl->proto->code.size() == 2 && icl->proto->code[0].op == BcOp::PushVal &&
                               icl->proto->vals[icl->proto->code[0].imm] == JS_UNDEF &&
                               icl->proto->code[1].op == BcOp::Ret) ||
                              (knownArgs && matchSimpleCtorBody(icl->proto, initSid, tmpSid, tmpFields, nullptr, depth + 1, knownArgs, knownMask) &&
                               tmpFields.empty())));
        if (isEmptyProto && matchSimpleCtorBody(scl->proto, initSid, out.finalSid, out.fields, &out, depth, knownArgs, knownMask)) {
          out.tgtCl = scl;
          out.protoObj = po;
          out.isForwardCtor = true;
          out.guardInitNoProps = (scl->props == nullptr);
          if (icl->props)
            out.protoMarkObjs.push_back(icl->props);
          else
            out.noPropsGuards.push_back(icl);
          out.guardSelfUv = selfUv;
          out.expectedSelfFn = fromPtr(TAG_FUNC, ccl);
          return true;
        }
      }
      return false;
    }
    JSVal iv = ccl->proto->forwardCtorStatic ? rt.peekProp(ccl->props, ccl->proto->forwardCtorPropId)
                                             : rt.peekProp(po, ccl->proto->forwardCtorPropId);
    if (isTag(iv, TAG_FUNC)) {
      JSClosure* icl = asPtr<JSClosure>(iv);
      if (icl->proto && !icl->proto->usesNewTarget && !(icl->props && rt.objHasOwn(icl->props, rt.propApply)) &&
          matchSimpleCtorBody(icl->proto, initSid, out.finalSid, out.fields, &out, depth, knownArgs, knownMask)) {
        out.tgtCl = icl;
        out.protoObj = po;
        out.isForwardCtor = true;
        out.guardInitNoProps = (icl->props == nullptr);
        out.guardSelfUv = selfUv;
        out.expectedSelfFn = fromPtr(TAG_FUNC, ccl);
        return true;
      }
    }
    return false;
  }
  if (matchSimpleCtorBody(ccl->proto, initSid, out.finalSid, out.fields, &out, depth, knownArgs, knownMask)) {
    out.tgtCl = ccl;
    out.protoObj = po;
    out.isForwardCtor = false;
    out.guardInitNoProps = false;
    return true;
  }
  return false;
}

bool JitLower::analyzePureMethod(const JSProto* mp, PureMethInfo& out, u32 depth) const {
  if (!mp || depth > 3 || rt.isOtherScope(mp, callScope) || mp->hasTry || mp->hasRest || mp->hasArguments || mp->hasLoops ||
      mp->isGen || mp->isAsync || mp->usesNewTarget || mp->sawStrAdd ||
      (!mp->upvalDescs.empty() && !jitUse(mp)->singleClosure) ||
      mp->code.size() < 2 || mp->code.size() > 96 || mp->nlocals > 8 || mp->nparams > 4)
    return false;
  const auto& cc = mp->code;
  u32 cn = (u32)cc.size();
  struct AbsSlot {
    int tag = -1;
    JSVal cval = JS_UNDEF;
  };
  constexpr int kFreshBase = -100;
  auto isFreshTag = [](int t) { return t <= kFreshBase; };
  auto freshIdx = [](int t) -> size_t { return (size_t)(kFreshBase - t); };
  std::vector<SimpleCtorInfo> freshCtors;
  std::vector<AbsSlot> stk;
  std::vector<AbsSlot> locs(mp->nlocals);
  for (u32 k = 0; k < mp->nparams; k++)
    locs[k] = {(int)k, JS_UNDEF};
  auto markEsc = [&](const AbsSlot& a) {
    if (a.tag == -2) {
      out.thisEscapes = true;
      out.sloppyThisValue |= !mp->isStrict;
    } else if (a.tag >= 0)
      out.paramEscMask |= (1u << (u32)a.tag);
  };
  auto analyzeScalarRange = [&](auto& selfR, u32 from, u32 to, const std::vector<AbsSlot>& rlocs) -> bool {
    std::vector<AbsSlot> rstk;
    u32 p = from;
    u32 rsteps = 0;
    while (p < to && ++rsteps <= 64) {
      const BcInst& bi = cc[p];
      switch (bi.op) {
      case BcOp::PushThis:
        rstk.push_back({-2, JS_UNDEF});
        out.sloppyThis |= !mp->isStrict;
        p++;
        break;
      case BcOp::PushNum:
        rstk.push_back({-1, fromNum(mp->nums[bi.imm])});
        p++;
        break;
      case BcOp::PushVal:
        rstk.push_back({-1, mp->vals[bi.imm]});
        p++;
        break;
      case BcOp::LoadLocal:
        if (bi.imm >= mp->nlocals)
          return false;
        rstk.push_back(rlocs[bi.imm]);
        p++;
        break;
      case BcOp::Dup:
        if (rstk.empty() || isFreshTag(rstk.back().tag))
          return false;
        rstk.push_back(rstk.back());
        p++;
        break;
      case BcOp::CheckTdz:
        if (rstk.empty() || isFreshTag(rstk.back().tag) || (rstk.back().tag != -4 && !isNum(rstk.back().cval)))
          return false;
        p++;
        break;
      case BcOp::LoadGlobal: {
        if (rt.isGlobalDeleted(bi.imm) || bi.imm >= rt.globals.size() || bi.imm >= rt.globalMutInFn.size() || rt.globalMutInFn[bi.imm])
          return false;
        JSVal gv = rt.globals[bi.imm];
        if (isTag(gv, TAG_OBJ) || isTag(gv, TAG_FUNC)) {
          out.globalGuards.push_back({bi.imm, gv});
          rstk.push_back({-4, gv});
          p++;
          break;
        }
        if (isNum(gv)) {
          out.globalGuards.push_back({bi.imm, gv});
          rstk.push_back({-1, gv});
          p++;
          break;
        }
        return false;
      }
      case BcOp::GetProp: {
        if (rstk.empty())
          return false;
        AbsSlot obj = rstk.back();
        const PropIC& pic = jitUse(mp)->propICs[bi.imm];
        if (obj.tag == -4) {
          JSVal v = JS_UNDEF;
          if (isTag(obj.cval, TAG_OBJ)) {
            JSObject* o = asPtr<JSObject>(obj.cval);
            if (o->flags & (OBJ_PROXY | OBJ_HAS_ACC | OBJ_ODD | OBJ_DICT))
              return false;
            out.protoMarkObjs.push_back(o);
            v = rt.peekProp(o, pic.propId);
          } else if (isTag(obj.cval, TAG_FUNC)) {
            JSClosure* cl = asPtr<JSClosure>(obj.cval);
            if (!cl->props || (cl->props->flags & (OBJ_PROXY | OBJ_HAS_ACC | OBJ_ODD | OBJ_DICT)))
              return false;
            out.protoMarkObjs.push_back(cl->props);
            v = rt.peekProp(cl->props, pic.propId);
          } else {
            return false;
          }
          if (isTag(v, TAG_OBJ) || isTag(v, TAG_FUNC))
            rstk.back() = {-4, v};
          else if (isNum(v))
            rstk.back() = {-1, v};
          else
            return false;
          p++;
          break;
        }
        if (isFreshTag(obj.tag)) {
          if (rt.shapes[freshCtors[freshIdx(obj.tag)].finalSid].propSlot.find(pic.propId) == SmallU32Map::EMPTY)
            return false;
          rstk.back() = {-1, JS_UNDEF};
          p++;
          break;
        }
        if (!pic.mega && pic.count == 0 && pic.propId == rt.propLength) {
          out.usesArr = true;
          rstk.back() = {-1, JS_UNDEF};
          p++;
          break;
        }
        if (pic.priv)
          out.privReads.push_back({obj.tag, pic.propId});
        if (pic.mega || pic.count == 0 || pic.count > 4)
          return false;
        for (u8 k = 0; k < pic.count; k++)
          if (pic.entries[k].kind != PK_OWN || (pic.count > 1 && rt.shapes[pic.entries[k].shapeId].nslots > INLINE_SLOTS))
            return false;
        if (pic.count > 1)
          out.polyProp = true;
        rstk.back() = {-1, JS_UNDEF};
        p++;
        break;
      }
      case BcOp::BinOp:
        if (rstk.size() < 2 || bi.imm > B_GE || bi.imm == B_IN || bi.imm == B_INSTANCEOF)
          return false;
        if (isFreshTag(rstk.back().tag) || isFreshTag(rstk[rstk.size() - 2].tag))
          return false;
        markEsc(rstk.back());
        rstk.pop_back();
        markEsc(rstk.back());
        rstk.back() = {-1, JS_UNDEF};
        p++;
        break;
      case BcOp::UnOp:
        if (rstk.empty() || (bi.imm != U_NEG && !isUnPos(bi.imm) && bi.imm != U_NOT && bi.imm != U_BNOT))
          return false;
        if (isFreshTag(rstk.back().tag))
          return false;
        markEsc(rstk.back());
        rstk.back() = {-1, JS_UNDEF};
        p++;
        break;
      case BcOp::Math: {
        u32 ac = (bi.imm >= M_MIN) ? 2u : 1u;
        if (rstk.size() < ac)
          return false;
        for (u32 k = 0; k < ac; k++) {
          if (isFreshTag(rstk.back().tag))
            return false;
          markEsc(rstk.back());
          rstk.pop_back();
        }
        rstk.push_back({-1, JS_UNDEF});
        p++;
        break;
      }
      case BcOp::JmpFalse:
      case BcOp::JmpTrue: {
        if (rstk.empty() || isFreshTag(rstk.back().tag))
          return false;
        markEsc(rstk.back());
        rstk.pop_back();
        u32 elsePc = bi.imm;
        if (p > from && cc[p - 1].op == BcOp::Dup && !rstk.empty() && !isFreshTag(rstk.back().tag) &&
            elsePc > p + 2 && elsePc <= to && cc[p + 1].op == BcOp::Pop &&
            !(cc[elsePc - 1].op == BcOp::Jmp && cc[elsePc - 1].imm > elsePc) &&
            selfR(selfR, p + 2, elsePc, rlocs)) {
          rstk.back() = {-1, JS_UNDEF};
          p = elsePc;
          break;
        }
        if (elsePc <= p + 1 || elsePc >= to || cc[elsePc - 1].op != BcOp::Jmp)
          return false;
        u32 mergePc = cc[elsePc - 1].imm;
        if (mergePc <= elsePc || mergePc > to)
          return false;
        if (!selfR(selfR, p + 1, elsePc - 1, rlocs) || !selfR(selfR, elsePc, mergePc, rlocs))
          return false;
        rstk.push_back({-1, JS_UNDEF});
        p = mergePc;
        break;
      }
      default:
        return false;
      }
    }
    if (p != to || rstk.size() != 1 || isFreshTag(rstk[0].tag))
      return false;
    markEsc(rstk[0]);
    return true;
  };
  auto analyzeFinalSetRange = [&](u32 from, u32 to, const std::vector<AbsSlot>& rlocs) -> bool {
    if (to < from + 3 || cc[to - 1].op != BcOp::Pop || cc[to - 2].op != BcOp::SetProp)
      return false;
    std::vector<AbsSlot> rstk;
    u32 p = from;
    u32 rsteps = 0;
    while (p < to - 2 && ++rsteps <= 64) {
      const BcInst& bi = cc[p];
      switch (bi.op) {
      case BcOp::PushThis:
        rstk.push_back({-2, JS_UNDEF});
        out.sloppyThis |= !mp->isStrict;
        p++;
        break;
      case BcOp::PushNum:
        rstk.push_back({-1, fromNum(mp->nums[bi.imm])});
        p++;
        break;
      case BcOp::PushVal:
        rstk.push_back({-1, mp->vals[bi.imm]});
        p++;
        break;
      case BcOp::LoadLocal:
        if (bi.imm >= mp->nlocals)
          return false;
        rstk.push_back(rlocs[bi.imm]);
        p++;
        break;
      case BcOp::LoadGlobal: {
        if (bi.imm >= rt.globals.size() || bi.imm >= rt.globalMutInFn.size() || rt.globalMutInFn[bi.imm])
          return false;
        JSVal gv = rt.globals[bi.imm];
        if (isTag(gv, TAG_OBJ) || isTag(gv, TAG_FUNC)) {
          out.globalGuards.push_back({bi.imm, gv});
          rstk.push_back({-4, gv});
          p++;
          break;
        }
        if (isNum(gv)) {
          out.globalGuards.push_back({bi.imm, gv});
          rstk.push_back({-1, gv});
          p++;
          break;
        }
        return false;
      }
      case BcOp::GetProp: {
        if (rstk.empty())
          return false;
        AbsSlot obj = rstk.back();
        const PropIC& pic = jitUse(mp)->propICs[bi.imm];
        if (obj.tag == -4) {
          if (!isTag(obj.cval, TAG_OBJ))
            return false;
          JSObject* o = asPtr<JSObject>(obj.cval);
          if ((o->flags & (OBJ_PROXY | OBJ_HAS_ACC | OBJ_ODD | OBJ_DICT)) || rt.shapes[o->shapeId].nslots > INLINE_SLOTS)
            return false;
          out.protoMarkObjs.push_back(o);
          JSVal v = rt.peekProp(o, pic.propId);
          if (!isNum(v))
            return false;
          rstk.back() = {-1, v};
          p++;
          break;
        }
        if (pic.priv)
          out.privReads.push_back({obj.tag, pic.propId});
        if (pic.mega || pic.count == 0 || pic.count > 4)
          return false;
        for (u8 k = 0; k < pic.count; k++)
          if (pic.entries[k].kind != PK_OWN || rt.shapes[pic.entries[k].shapeId].nslots > INLINE_SLOTS)
            return false;
        if (pic.count > 1)
          out.polyProp = true;
        rstk.back() = {-1, JS_UNDEF};
        p++;
        break;
      }
      case BcOp::BinOp:
        if (rstk.size() < 2 || bi.imm > B_GE || bi.imm == B_IN || bi.imm == B_INSTANCEOF)
          return false;
        markEsc(rstk.back());
        rstk.pop_back();
        markEsc(rstk.back());
        rstk.back() = {-1, JS_UNDEF};
        p++;
        break;
      case BcOp::UnOp:
        if (rstk.empty() || (bi.imm != U_NEG && !isUnPos(bi.imm) && bi.imm != U_NOT && bi.imm != U_BNOT))
          return false;
        markEsc(rstk.back());
        rstk.back() = {-1, JS_UNDEF};
        p++;
        break;
      default:
        return false;
      }
    }
    if (p != to - 2 || rstk.size() != 2)
      return false;
    markEsc(rstk.back());
    const PropIC& spic = jitUse(mp)->propICs[cc[to - 2].imm];
    return !spic.mega && spic.count == 1 && spic.entries[0].kind == PK_OWN &&
           rt.shapes[spic.entries[0].shapeId].nslots <= INLINE_SLOTS;
  };
  bool sawRet = false;
  u32 pc = 0;
  u32 steps = 0;
  auto pmConstOf = [&](const BcInst& bi, JSVal& outV) -> bool {
    if (bi.op == BcOp::PushNum) {
      outV = fromNum(mp->nums[bi.imm]);
      return true;
    }
    if (bi.op == BcOp::PushVal) {
      outV = mp->vals[bi.imm];
      return true;
    }
    return false;
  };
  while (pc < cn) {
    JSVal dv = JS_UNDEF;
    if (pc + 7 <= cn && cc[pc].op == BcOp::LoadLocal && cc[pc].imm < mp->nparams &&
        cc[pc + 1].op == BcOp::PushVal && mp->vals[cc[pc + 1].imm] == JS_UNDEF &&
        cc[pc + 2].op == BcOp::BinOp && cc[pc + 2].imm == B_SEQ &&
        cc[pc + 3].op == BcOp::JmpFalse && cc[pc + 3].imm == pc + 7 &&
        pmConstOf(cc[pc + 4], dv) && cc[pc + 5].op == BcOp::StoreLocal && cc[pc + 5].imm == cc[pc].imm &&
        cc[pc + 6].op == BcOp::Pop) {
      pc += 7;
      continue;
    }
    if (pc + 6 <= cn && cc[pc].op == BcOp::LoadLocal && cc[pc].imm < mp->nparams &&
        cc[pc + 1].op == BcOp::UnOp && cc[pc + 1].imm == U_NOT &&
        cc[pc + 2].op == BcOp::JmpFalse && cc[pc + 2].imm == pc + 6 &&
        pmConstOf(cc[pc + 3], dv) && cc[pc + 4].op == BcOp::StoreLocal && cc[pc + 4].imm == cc[pc].imm &&
        cc[pc + 5].op == BcOp::Pop) {
      pc += 6;
      continue;
    }
    break;
  }
  while (pc < cn && ++steps <= 128) {
    const BcInst& bi = cc[pc];
    switch (bi.op) {
    case BcOp::PushThis:
      stk.push_back({-2, JS_UNDEF});
      out.sloppyThis |= !mp->isStrict;
      pc++;
      break;
    case BcOp::PushNum:
      stk.push_back({-1, fromNum(mp->nums[bi.imm])});
      pc++;
      break;
    case BcOp::PushVal:
      stk.push_back({-1, mp->vals[bi.imm]});
      pc++;
      break;
    case BcOp::Pop:
      if (stk.empty())
        return false;
      stk.pop_back();
      pc++;
      break;
    case BcOp::Dup:
      if (stk.empty())
        return false;
      stk.push_back(stk.back());
      pc++;
      break;
    case BcOp::CheckTdz:
      if (stk.empty() || isFreshTag(stk.back().tag) || (stk.back().tag != -4 && !isNum(stk.back().cval)))
        return false;
      pc++;
      break;
    case BcOp::Dup2:
      if (stk.size() < 2)
        return false;
      stk.push_back(stk[stk.size() - 2]);
      stk.push_back(stk[stk.size() - 2]);
      pc++;
      break;
    case BcOp::Swap:
      if (stk.size() < 2)
        return false;
      std::swap(stk[stk.size() - 1], stk[stk.size() - 2]);
      pc++;
      break;
    case BcOp::LoadLocal:
      if (bi.imm >= mp->nlocals)
        return false;
      stk.push_back(locs[bi.imm]);
      pc++;
      break;
    case BcOp::StoreLocal:
      if (stk.empty() || bi.imm >= mp->nlocals)
        return false;
      locs[bi.imm] = stk.back();
      pc++;
      break;
    case BcOp::LoadUpval: {
      if (!jitUse(mp)->singleClosure || bi.imm >= 64 || !((mp->constUpvalMask | mp->iifeConstUpvalMask) & (1ULL << bi.imm)) ||
          bi.imm >= jitUse(mp)->singleClosure->nupvals || !jitUse(mp)->singleClosure->upvals[bi.imm])
        return false;
      JSVal uv = jitUse(mp)->singleClosure->upvals[bi.imm]->val;
      if (isTag(uv, TAG_OBJ) || isTag(uv, TAG_FUNC)) {
        stk.push_back({-4, uv});
        pc++;
        break;
      }
      if (isNum(uv)) {
        stk.push_back({-1, uv});
        pc++;
        break;
      }
      return false;
    }
    case BcOp::LoadGlobal: {
      if (bi.imm >= rt.globals.size() || bi.imm >= rt.globalMutInFn.size() || rt.globalMutInFn[bi.imm])
        return false;
      JSVal gv = rt.globals[bi.imm];
      if (isTag(gv, TAG_OBJ) || isTag(gv, TAG_FUNC)) {
        out.globalGuards.push_back({bi.imm, gv});
        stk.push_back({-4, gv});
        pc++;
        break;
      }
      if (isNum(gv)) {
        out.globalGuards.push_back({bi.imm, gv});
        stk.push_back({-1, gv});
        pc++;
        break;
      }
      return false;
    }
    case BcOp::BinOp:
      if (stk.size() < 2 || bi.imm > B_GE || bi.imm == B_IN || bi.imm == B_INSTANCEOF)
        return false;
      if (isFreshTag(stk.back().tag) || isFreshTag(stk[stk.size() - 2].tag))
        return false;
      markEsc(stk.back());
      stk.pop_back();
      markEsc(stk.back());
      stk.back() = {-1, JS_UNDEF};
      pc++;
      break;
    case BcOp::UnOp:
      if (stk.empty() || (bi.imm != U_NEG && !isUnPos(bi.imm) && bi.imm != U_NOT && bi.imm != U_BNOT))
        return false;
      if (isFreshTag(stk.back().tag))
        return false;
      if (bi.imm != U_NOT)
        markEsc(stk.back());
      else if (stk.back().tag == -2 && !mp->isStrict)
        out.sloppyThisValue = true;
      stk.back() = {-1, JS_UNDEF};
      pc++;
      break;
    case BcOp::Math: {
      u32 ac = (bi.imm >= M_MIN) ? 2u : 1u;
      if (stk.size() < ac)
        return false;
      for (u32 k = 0; k < ac; k++) {
        if (isFreshTag(stk.back().tag))
          return false;
        markEsc(stk.back());
        stk.pop_back();
      }
      stk.push_back({-1, JS_UNDEF});
      pc++;
      break;
    }
    case BcOp::GetProp: {
      if (stk.empty())
        return false;
      AbsSlot obj = stk.back();
      const PropIC& pic = jitUse(mp)->propICs[bi.imm];
      if (obj.tag == -4) {
        JSVal v = JS_UNDEF;
        if (isTag(obj.cval, TAG_OBJ)) {
          JSObject* o = asPtr<JSObject>(obj.cval);
          if (o->flags & (OBJ_PROXY | OBJ_HAS_ACC | OBJ_ODD | OBJ_DICT))
            return false;
          out.protoMarkObjs.push_back(o);
          v = rt.peekProp(o, pic.propId);
        } else if (isTag(obj.cval, TAG_FUNC)) {
          JSClosure* cl = asPtr<JSClosure>(obj.cval);
          if (!cl->props || (cl->props->flags & (OBJ_PROXY | OBJ_HAS_ACC | OBJ_ODD | OBJ_DICT)))
            return false;
          out.protoMarkObjs.push_back(cl->props);
          v = rt.peekProp(cl->props, pic.propId);
        } else {
          return false;
        }
        if (isTag(v, TAG_OBJ) || isTag(v, TAG_FUNC))
          stk.back() = {-4, v};
        else if (isNum(v))
          stk.back() = {-1, v};
        else
          return false;
        pc++;
        break;
      }
      if (isFreshTag(obj.tag)) {
        const SimpleCtorInfo& fc = freshCtors[freshIdx(obj.tag)];
        if (rt.shapes[fc.finalSid].propSlot.find(pic.propId) != SmallU32Map::EMPTY) {
          stk.back() = {-1, JS_UNDEF};
          pc++;
          break;
        }
        JSVal pv = fc.protoObj && !pic.priv ? rt.peekProp(fc.protoObj, pic.propId) : JS_UNDEF;
        if (isTag(pv, TAG_FUNC)) {
          if (fc.protoObj)
            out.protoMarkObjs.push_back(fc.protoObj);
          stk.back() = {-4, pv};
          pc++;
          break;
        }
        return false;
      }
      if (pic.propId == rt.propLength && !pic.mega && pic.count == 0) {
        out.usesArr = true;
        stk.back() = {-1, JS_UNDEF};
        pc++;
        break;
      }
      if (pic.priv)
        out.privReads.push_back({obj.tag, pic.propId});
      if (!pic.mega && pic.count == 0 && obj.tag >= 0 && obj.tag < 32 && depth == 0) {
        out.coldParamPropMask |= (1u << (u32)obj.tag);
        out.coldParamProps.push_back({(u32)obj.tag, pic.propId});
        stk.back() = {-1, JS_UNDEF};
        pc++;
        break;
      }
      if (pic.mega || pic.count == 0 || pic.count > 4)
        return false;
      bool allOwn = true;
      for (u8 k = 0; k < pic.count; k++)
        if (pic.entries[k].kind != PK_OWN || (pic.count > 1 && rt.shapes[pic.entries[k].shapeId].nslots > INLINE_SLOTS))
          allOwn = false;
      if (allOwn) {
        if (pic.count > 1)
          out.polyProp = true;
        stk.back() = {-1, JS_UNDEF};
        pc++;
        break;
      }
      if (pic.count == 1 && pic.entries[0].kind == PK_PROTO && pic.entries[0].epoch == rt.propProtoEp(pic.propId) &&
          isTag(pic.entries[0].cachedVal, TAG_FUNC)) {
        stk.back() = {-4, pic.entries[0].cachedVal};
        pc++;
        break;
      }
      return false;
    }
    case BcOp::GetElem: {
      if (stk.size() < 2)
        return false;
      AbsSlot idx = stk.back();
      stk.pop_back();
      AbsSlot arr = stk.back();
      if (isFreshTag(idx.tag) || isFreshTag(arr.tag) || arr.tag == -4)
        return false;
      if (mp->elemICs[bi.imm].kind != EK_ARR)
        return false;
      out.usesArr = true;
      markEsc(idx);
      stk.back() = {-1, JS_UNDEF};
      pc++;
      break;
    }
    case BcOp::SetProp: {
      if (stk.size() < 2)
        return false;
      AbsSlot val = stk.back();
      stk.pop_back();
      AbsSlot obj = stk.back();
      if (isFreshTag(val.tag))
        return false;
      const PropIC& pic = jitUse(mp)->propICs[bi.imm];
      if (isFreshTag(obj.tag)) {
        if (pic.priv == PRIV_DEFINE ||
            rt.shapes[freshCtors[freshIdx(obj.tag)].finalSid].propSlot.find(pic.propId) == SmallU32Map::EMPTY)
          return false;
        markEsc(val);
        stk.back() = {-1, JS_UNDEF};
        pc++;
        break;
      }
      if (obj.tag == -2 && !pic.mega && pic.count == 1 && pic.entries[0].kind == PK_OWN) {
        u32 sid = pic.entries[0].shapeId;
        if (out.mutThisSid != 0 && out.mutThisSid != sid)
          return false;
        out.mutatesThis = true;
        out.mutThisSid = sid;
        out.mutThisPids.push_back(pic.propId);
        markEsc(val);
        stk.back() = {-1, JS_UNDEF};
        pc++;
        break;
      }
      if (!out.mutatesAny && !out.mutatesThis && stk.size() == 1 && !pic.mega && pic.count == 1 &&
          pic.entries[0].kind == PK_OWN && rt.shapes[pic.entries[0].shapeId].nslots <= INLINE_SLOTS &&
          pc + 3 < cn && cc[pc + 1].op == BcOp::Pop && cc[pc + 2].op == BcOp::PushVal && cc[pc + 3].op == BcOp::Ret) {
        out.mutatesAny = true;
        markEsc(val);
        stk.back() = {-1, JS_UNDEF};
        pc++;
        break;
      }
      return false;
    }
    case BcOp::Construct: {
      u32 ac = bi.aux;
      if (stk.size() < ac + 1 || freshCtors.size() >= 8)
        return false;
      const CallIC& cic = jitUse(mp)->callICs[bi.imm];
      AbsSlot calC = stk[stk.size() - ac - 1];
      JSVal cTgt = JS_UNDEF;
      if (!cic.mega && cic.count == 1 && isTag(cic.targets[0], TAG_FUNC))
        cTgt = cic.targets[0];
      else if (!cic.mega && cic.count == 0 && calC.tag == -4 && isTag(calC.cval, TAG_FUNC))
        cTgt = calC.cval;
      if (!isTag(cTgt, TAG_FUNC) || calC.tag != -4 || calC.cval != cTgt)
        return false;
      JSClosure* ccl = asPtr<JSClosure>(cTgt);
      SimpleCtorInfo sci;
      if (!resolveSimpleCtor(ccl, sci) || sci.hasNestedAlloc || !sci.superCtorGuards.empty())
        return false;
      for (u32 k = 0; k < ac; k++) {
        if (isFreshTag(stk[stk.size() - ac + k].tag))
          return false;
        markEsc(stk[stk.size() - ac + k]);
      }
      if (ccl->props)
        out.protoMarkObjs.push_back(ccl->props);
      if (sci.isForwardCtor) {
        out.needsFnProtoMark = true;
        if (sci.tgtCl && sci.tgtCl->props)
          out.protoMarkObjs.push_back(sci.tgtCl->props);
        else if (sci.tgtCl)
          out.noPropsGuards.push_back(sci.tgtCl);
        if (sci.guardSelfUv)
          out.extUvGuards.push_back({sci.guardSelfUv, sci.expectedSelfFn});
      }
      for (auto& g : sci.globalGuards)
        out.globalGuards.push_back(g);
      for (JSObject* mo : sci.protoMarkObjs)
        out.protoMarkObjs.push_back(mo);
      for (auto& eu : sci.extUvGuards)
        out.extUvGuards.push_back(eu);
      for (JSClosure* nc : sci.noPropsGuards)
        out.noPropsGuards.push_back(nc);
      if (sci.needsFnProtoMark)
        out.needsFnProtoMark = true;
      int ftag = kFreshBase - (int)freshCtors.size();
      freshCtors.push_back(std::move(sci));
      stk.resize(stk.size() - ac - 1);
      stk.push_back({ftag, JS_UNDEF});
      pc++;
      break;
    }
    case BcOp::CallMethod:
    case BcOp::CallVal: {
      bool isM = (bi.op == BcOp::CallMethod);
      u32 ac = bi.aux;
      if (stk.size() < ac + (isM ? 2u : 1u))
        return false;
      const CallIC& cic = jitUse(mp)->callICs[bi.imm];
      AbsSlot cal = stk[stk.size() - ac - 1];
      JSVal cTgt = JS_UNDEF;
      if (!cic.mega && cic.count == 1 && isTag(cic.targets[0], TAG_FUNC))
        cTgt = cic.targets[0];
      else if (!cic.mega && cic.count == 0 && cal.tag == -4 && isTag(cal.cval, TAG_FUNC))
        cTgt = cal.cval;
      if (!isTag(cTgt, TAG_FUNC) || cal.tag != -4 || cal.cval != cTgt)
        return false;
      JSClosure* tcl = asPtr<JSClosure>(cTgt);
      if (!tcl->proto) {
        if (classifyMathNat(tcl->native, ac) == MN_NONE)
          return false;
        for (u32 k = 0; k < ac; k++) {
          if (isFreshTag(stk[stk.size() - ac + k].tag))
            return false;
          markEsc(stk[stk.size() - ac + k]);
        }
        stk.resize(stk.size() - ac - (isM ? 2u : 1u));
        stk.push_back({-1, JS_UNDEF});
        pc++;
        break;
      }
      PureMethInfo sub;
      if (!analyzePureMethod(tcl->proto, sub, depth + 1))
        return false;
      if (sub.returnsFresh && freshCtors.size() >= 8)
        return false;
      if (sub.sloppyThis && !isM)
        return false;
      if (sub.sloppyThisValue) {
        int tt = stk[stk.size() - ac - 2].tag;
        if (tt == -2)
          out.sloppyThisValue = true;
        else if (tt != -4 && !isFreshTag(tt))
          return false;
      }
      if (sub.mutatesThis) {
        if (!isM)
          return false;
        AbsSlot tv = stk[stk.size() - ac - 2];
        if (isFreshTag(tv.tag)) {
          if (freshCtors[freshIdx(tv.tag)].finalSid != sub.mutThisSid)
            return false;
        } else if (tv.tag == -2) {
          if (out.mutThisSid != 0 && out.mutThisSid != sub.mutThisSid)
            return false;
          out.mutatesThis = true;
          out.mutThisSid = sub.mutThisSid;
          out.mutThisPids.insert(out.mutThisPids.end(), sub.mutThisPids.begin(), sub.mutThisPids.end());
        } else {
          return false;
        }
      } else if (isM) {
        AbsSlot tv = stk[stk.size() - ac - 2];
        if (isFreshTag(tv.tag)) {
          if (sub.thisEscapes)
            return false;
        } else if (sub.thisEscapes) {
          markEsc(tv);
        }
      }
      for (u32 k = 0; k < ac; k++) {
        AbsSlot av = stk[stk.size() - ac + k];
        if (isFreshTag(av.tag)) {
          if (sub.paramEscMask & (1u << k))
            return false;
        } else if (sub.paramEscMask & (1u << k)) {
          markEsc(av);
        }
      }
      for (const auto& [tag, pid] : sub.privReads) {
        const AbsSlot& av = stk[stk.size() - ac + (tag >= 0 ? (size_t)tag : (size_t)0 - 2u)];
        if ((tag < 0 && !isM) || tag >= (int)ac)
          return false;
        if (isFreshTag(av.tag) ? rt.shapes[freshCtors[freshIdx(av.tag)].finalSid].propSlot.find(pid) == SmallU32Map::EMPTY
                               : av.tag == -4 && !rt.privHas(av.cval, pid))
          return false;
        out.privReads.push_back({av.tag, pid});
      }
      if (sub.mutatesAny)
        return false;
      if (sub.polyProp)
        out.polyProp = true;
      if (sub.usesArr)
        out.usesArr = true;
      for (auto& g : sub.globalGuards)
        out.globalGuards.push_back(g);
      for (auto* po : sub.protoMarkObjs)
        out.protoMarkObjs.push_back(po);
      for (auto& eu : sub.extUvGuards)
        out.extUvGuards.push_back(eu);
      for (JSClosure* nc : sub.noPropsGuards)
        out.noPropsGuards.push_back(nc);
      if (sub.needsFnProtoMark)
        out.needsFnProtoMark = true;
      stk.resize(stk.size() - ac - (isM ? 2u : 1u));
      if (sub.returnsFresh) {
        int ftag = kFreshBase - (int)freshCtors.size();
        freshCtors.push_back(std::move(sub.retCtor));
        stk.push_back({ftag, JS_UNDEF});
      } else {
        stk.push_back({-1, JS_UNDEF});
      }
      pc++;
      break;
    }
    case BcOp::JmpFalse:
    case BcOp::JmpTrue: {
      if (stk.empty() || isFreshTag(stk.back().tag))
        return false;
      markEsc(stk.back());
      stk.pop_back();
      u32 elsePc = bi.imm;
      if (pc > 0 && cc[pc - 1].op == BcOp::Dup && !stk.empty() && !isFreshTag(stk.back().tag) &&
          elsePc > pc + 2 && elsePc < cn && cc[pc + 1].op == BcOp::Pop &&
          !(cc[elsePc - 1].op == BcOp::Jmp && cc[elsePc - 1].imm > elsePc) &&
          analyzeScalarRange(analyzeScalarRange, pc + 2, elsePc, locs)) {
        stk.back() = {-1, JS_UNDEF};
        pc = elsePc;
        break;
      }
      if (elsePc > pc + 1 && elsePc < cn && cc[elsePc - 1].op == BcOp::Jmp) {
        u32 mergePc = cc[elsePc - 1].imm;
        if (mergePc > elsePc && mergePc < cn &&
            analyzeScalarRange(analyzeScalarRange, pc + 1, elsePc - 1, locs) &&
            analyzeScalarRange(analyzeScalarRange, elsePc, mergePc, locs)) {
          stk.push_back({-1, JS_UNDEF});
          pc = mergePc;
          break;
        }
        if (bi.op == BcOp::JmpFalse && stk.empty() && !out.mutatesAny && !out.mutatesThis &&
            mergePc > elsePc && mergePc + 2 == cn && cc[mergePc].op == BcOp::PushVal && cc[mergePc + 1].op == BcOp::Ret &&
            analyzeFinalSetRange(pc + 1, elsePc - 1, locs) && analyzeFinalSetRange(elsePc, mergePc, locs)) {
          out.mutatesAny = true;
          pc = mergePc;
          break;
        }
      }
      return false;
    }
    case BcOp::Ret: {
      if (stk.empty())
        return false;
      AbsSlot rv = stk.back();
      if (isFreshTag(rv.tag)) {
        out.returnsFresh = true;
        out.retCtor = freshCtors[freshIdx(rv.tag)];
      } else {
        markEsc(rv);
      }
      sawRet = true;
      pc = cn;
      break;
    }
    default:
      return false;
    }
  }
  if (!sawRet)
    return false;
  out.valid = true;
  return true;
}

// The floats in the arrays of a script have any bits, and arithmetic keeps those of a NaN. Cleans them where they
// become a value, go to memory other than arrays and plain variables, or leave the function: loops stay as they are
void JitLower::cleanNaNs(IRFunc* f) {
  // The NaN that the processor makes is such a one itself on some: SPARC and 68k set all bits
  static const bool ownIsTag = [] {
    const volatile double inf = std::numeric_limits<double>::infinity();
    const double nan = inf - inf;
    JSVal bits;
    memcpy(&bits, &nan, 8);
    return (bits | 1ULL << 63) >= TAG_PRIM;
  }();
  const auto isRaw = [](const Inst* i) {
    return isFloatTy(i->ty) && (i->op == Op::Load ? i->tc == TC_TA_DATA : ownIsTag && i->args.n && isFloatTy(i->args[0]->ty));
  };
  bool any = false;
  for (const Block* b : f->blocks)
    for (const Inst* i : b->insts)
      any |= !i->dead && isRaw(i);
  if (!any)
    return;
  enum : u8 { SHARED = 1,   // not only loaded and stored as a double
              UNCLEAN = 2 };
  std::vector<u8> slots(f->slots.n);
  const auto isPlain = [&](const Inst* i) { return i->args[0]->op == Op::Slot && !(slots[(size_t)i->args[0]->imm] & SHARED); };
  for (const Block* b : f->blocks)
    for (const Inst* i : b->insts) {
      const bool isVar = (i->op == Op::Load && i->ty == IT_F64) || (i->op == Op::Store && i->args[1]->ty == IT_F64);
      for (u32 k = isVar; k < i->args.n && !i->dead; k++)
        if (i->args[k]->op == Op::Slot)
          slots[(size_t)i->args[k]->imm] |= SHARED;
    }
  std::unordered_set<const Inst*> unclean;
  const auto isUnclean = [&](const Inst* i) { return isFloatTy(i->ty) && unclean.count(i); };
  for (bool more = true; more;) {
    more = false;
    for (const Block* b : f->blocks)
      for (const Inst* i : b->insts) {
        if (i->dead || (!ownIsTag && (i->op == Op::Call || i->op == Op::CallInd)))  // (what these get is clean, so is what they return)
          continue;
        if (i->op == Op::Store) {
          if (isUnclean(i->args[1]) && isPlain(i) && !(slots[(size_t)i->args[0]->imm] & UNCLEAN)) {
            slots[(size_t)i->args[0]->imm] |= UNCLEAN;
            more = true;
          }
        } else if (isFloatTy(i->ty) && !unclean.count(i)) {
          bool is = isRaw(i) || (i->op == Op::Load && isPlain(i) && slots[(size_t)i->args[0]->imm] & UNCLEAN);
          for (const Inst* a : i->args)
            is |= isUnclean(a);
          if (is) {
            unclean.insert(i);
            more = true;
          }
        }
      }
  }
  for (Block* b : f->blocks)
    for (u32 at = 0; at < b->insts.n; at++) {
      Inst* i = b->insts[at];
      const bool leaves = i->op == Op::Ret || i->op == Op::Call || i->op == Op::CallInd || (i->op == Op::Bitcast && !isFloatTy(i->ty)) ||
                          (i->op == Op::Store && i->tc != TC_TA_DATA && !isPlain(i));
      for (u32 k = 0; k < i->args.n && leaves && !i->dead; k++) {
        Inst* a = i->args[k];
        if (a->ty != IT_F64 || !isUnclean(a))
          continue;
        Inst* d = cleanNum(f, b, at, a);
        removeUser(a, i);
        i->args[k] = d;
        d->users.push(i);
      }
    }
}

JitLower::FoldTrack::FoldTrack(JitLower& l, JSProto* p)
    : jl(l), jf(p), lost(p->globalsChange), outer(l.rt.globalsChange), ran(p->code.size()), looked(ran), fold(ran) {
  lost.resize(ran.size());
  if (jl.emitTierCounter == 1u) {  // has nothing to leave with; saves a second compile
    for (u32 pc = 0; pc < (u32)ran.size(); pc++) {
      const BcOp op = p->code[pc].op;
      ran[pc] = op == BcOp::CallVal || op == BcOp::CallMethod || op == BcOp::Construct || op == BcOp::CallSpread || op == BcOp::CallSuper;
    }
    const std::vector<u8> seen = reached();
    for (size_t pc = 0; pc < seen.size(); pc++)
      lost[pc] |= seen[pc];
    std::fill(ran.begin(), ran.end(), 0);
  }
  jl.rt.globalsChange = &lost;
}

std::vector<u8> JitLower::FoldTrack::reached() const {
  std::vector<u8> seen(ran.size());
  std::vector<u32> todo;
  const auto add = [&](u32 pc) {
    if (pc < seen.size() && !seen[pc]) {
      seen[pc] = 1;
      todo.push_back(pc);
    }
  };
  if (jf->staleEntry == 2)
    add(0);
  for (u32 pc = 0; pc < (u32)ran.size(); pc++)
    if (ran[pc])
      eachNext(jf, pc, add);
  if (jf->hasTry && (!todo.empty() || std::count(ran.begin(), ran.end(), 1)))
    for (const BcInst& bi : jf->code)
      if (bi.op == BcOp::PushTry)
        add(bi.imm);
  while (!todo.empty()) {
    const u32 pc = todo.back();
    todo.pop_back();
    if (!looked[pc])
      eachNext(jf, pc, add);
  }
  return seen;
}

JitLower::FoldTrack::~FoldTrack() {
  jl.rt.globalsChange = outer;
  if (jl.tooLarge)
    return;
  const std::vector<u8> seen = reached();
  for (size_t pc = 0; pc < seen.size(); pc++)
    if (seen[pc] && fold[pc]) {
      jf->globalsChange.resize(seen.size());
      jf->globalsChange[pc] = 1;
      jl.foldAgain = true;
    }
  for (const auto& [pc, callee] : calls) {
    const BatchEntry* const be = callee == jf ? nullptr : jl.findCallableBatch(callee);
    const u8 need = be && be->fixedArity && !be->hasOsrParam ? 1 : 2;
    if (seen[pc] && callee->staleEntry < need && mayUseGlobals(callee)) {
      callee->staleEntry = need;
      jl.foldAgain = true;
    }
  }
}

// Code that a call runs can detach a buffer, give it another length, or change an array. Behind each such call, lengths
// and data that are read later come from the objects again
[[gnu::noinline, gnu::cold]] void JitLower::reloadKept(IRFunc* f, Block* slotB, const std::vector<Kept>& kept, Inst* stale, const JSTypedArray* noTa, const JSArray* noArr, u64 epoch) {
  std::unordered_set<u32> noCode, arrOnly;  // (those of arrOnly run no code, but change an array)
  for (u32 id = 0; id < H_COUNT; id++)
    if (h[id] != UINT32_MAX && runsNoCode(id) && id != H_CHECK_DEADLINE)  // that syncs lengths with other threads
      (id == H_PUSH || id == H_PACK_I32_ARR || id == H_STAMP_ARR_OBJ_MONO ? arrOnly : noCode).insert(h[id]);
  const size_t words = kept.size() * 2 / 64 + 1;
  std::unordered_map<const Inst*, u32> bitOf;  // of the slot of a length, and behind it that of the data
  for (u32 i = 0; i < (u32)kept.size(); i++) {
    bitOf[kept[i].len] = i * 2;
    bitOf[kept[i].data] = i * 2 + 1;
  }
  using Bits = std::vector<u64>;
  const auto before = [&](const Inst* i, Bits& live) {
    if (i->dead || (i->op != Op::Load && i->op != Op::Store))
      return;
    if (const auto it = bitOf.find(i->args[0]); it != bitOf.end()) {
      const u64 m = 1ULL << (it->second % 64);
      u64& w = live[it->second / 64];
      w = i->op == Op::Load ? w | m : w & ~m;
    }
  };
  std::unordered_map<const Block*, Bits> in;
  for (const Block* b : f->blocks)
    in.emplace(b, Bits(words));
  const auto out = [&](const Block* b) {
    Bits live(words);
    for (const Block* to : b->succs)
      for (size_t w = 0; w < words; w++)
        live[w] |= in[to][w];
    return live;
  };
  for (bool more = true; more;) {
    more = false;
    for (u32 k = f->blocks.n; k-- > 0;) {
      const Block* b = f->blocks[k];
      Bits live = out(b);
      for (u32 j = b->insts.n; j-- > 0;)
        before(b->insts[j], live);
      if (live != in[b]) {
        in[b] = std::move(live);
        more = true;
      }
    }
  }
  for (Block* b : f->blocks) {
    if (b->isDeopt)
      continue;
    Bits live = out(b);
    for (u32 j = b->insts.n; j-- > 0;) {
      const Inst* i = b->insts[j];
      before(i, live);
      if (i->dead || (i->op != Op::CallInd && (i->op != Op::Call || noCode.count((u32)i->imm))))
        continue;
      u32 at = j + 1;
      const auto put = [&](Op op, std::initializer_list<Inst*> args, u8 size, u8 tc) {
        Inst* x = f->emitAt(b, at++, op, op == Op::Store ? IT_VOID : IT_W);
        for (Inst* a : args)
          addArg(x, a);
        x->size = size;
        x->tc = tc;
        return x;
      };
      const auto load = [&](Inst* p, size_t off, u8 size, u8 tc) {
        return put(Op::Load, {off ? put(Op::Add, {p, f->emitConstAt(b, at++, (i64)off)}, 0, TC_ANY) : p}, size, tc);
      };
      Inst* changed = nullptr;
      const auto epochChanged = [&] {
        if (!changed) {
          Inst* now = f->emitConstAt(b, at++, (i64)(uintptr_t)&rt.taEpoch);
          now = f->emitAt(b, at++, Op::Load, kValTy, IRFunc::zeroLoc, now);
          now->size = 8;
          now->tc = TC_EPOCH;
          Inst* then = f->emitConstAt(b, at++, (i64)epoch, kValTy);
          changed = put(Op::Ne, {now, then}, 0, TC_ANY);
        }
        return changed;
      };
      const bool onlyArrs = i->op == Op::Call && arrOnly.count((u32)i->imm);
      if (stale && !onlyArrs)
        put(Op::Store, {stale, put(Op::Or, {load(stale, 0, kPtrSz, TC_LOCAL_W), epochChanged()}, 0, TC_ANY)}, kPtrSz, TC_LOCAL_W);
      for (u32 k = 0; k < (u32)kept.size(); k++) {
        const u64 m = live[k * 2 / 64] >> (k * 2 % 64) & 3;
        const Kept& t = kept[k];
        if (!m || (onlyArrs && !t.isArr))
          continue;
        Inst* p = load(t.ptr, 0, kPtrSz, TC_LOCAL_W);
        if (t.isArr) {
          if (m & 1) {
            const auto c = [&](i64 v) { return f->emitConstAt(b, at++, v); };
            Inst* flags = load(p, offsetof(JSArray, flags), 4, TC_ARR_HDR);
            Inst* mask = c(t.arr.mask);
            flags = put(Op::And, {flags, mask}, 0, TC_ANY);
            Inst* want = c(t.arr.want);
            Inst* ok = put(Op::Eq, {flags, want}, 0, TC_ANY);
            const auto also = [&](Inst* is, i64 v) {
              Inst* k = c(v);
              Inst* eq = put(Op::Eq, {is, k}, 0, TC_ANY);
              ok = put(Op::And, {ok, eq}, 0, TC_ANY);
            };
            if (t.arr.sid)
              also(load(p, offsetof(JSArray, holeCount), 4, TC_ARR_HDR), t.arr.sid);
            if (t.arr.plainProto)
              also(load(c((i64)(uintptr_t)&rt.arrProtoHasElem), 0, 1, TC_EPOCH), 0);
            Inst* len = load(p, offsetof(JSArray, len), 4, TC_ARR_HDR);
            Inst* zero = c(0);
            len = put(Op::Select, {ok, len, zero}, 0, TC_ANY);
            put(Op::Store, {t.len, len}, kPtrSz, TC_LOCAL_W);
          }
          if (m & 2)
            put(Op::Store, {t.data, load(p, offsetof(JSArray, data), kPtrSz, TC_ARR_HDR)}, kPtrSz, TC_LOCAL_W);
          continue;
        }
        if (m & 1) {
          Inst* len = load(p, offsetof(JSTypedArray, len), 4, TC_RO);
          if (t.global)
            len = put(Op::Select, {epochChanged(), f->emitConstAt(b, at++, 0), len}, 0, TC_ANY);
          put(Op::Store, {t.len, len}, kPtrSz, TC_LOCAL_W);
        }
        if (m & 2)
          put(Op::Store, {t.data, load(p, offsetof(JSTypedArray, data), kPtrSz, TC_RO)}, kPtrSz, TC_LOCAL_W);
      }
    }
  }
  u32 at = 0;
  for (u32 j = 0; j < slotB->insts.n; j++)
    if (slotB->insts[j]->op == Op::Slot)
      at = j + 1;
  const auto init = [&](Inst* slot, i64 v) {
    Inst* c = f->emitConstAt(slotB, at++, v);
    Inst* x = f->emitAt(slotB, at++, Op::Store, IT_VOID, IRFunc::zeroLoc, slot, c);
    x->size = kPtrSz;
    x->tc = TC_LOCAL_W;
  };
  for (const Kept& t : kept) {
    init(t.ptr, t.isArr ? (i64)(uintptr_t)noArr : (i64)(uintptr_t)noTa);
    init(t.len, 0);
    init(t.data, 0);
  }
  if (stale)
    init(stale, 0);
}

[[gnu::noinline, gnu::cold]] void JitLower::emitFixedWrapper(IRFunc* f, JSProto* jf, u32 fastIdx, bool hasOsrParam) {
  Block* cur = f->newBlock(nullptr);
  Inst *rtA = argW(f, cur, 0), *clA = argW(f, cur, 1), *thA = argVal(f, cur, 2),
       *argsA = argW(f, cur, 3), *argcA = argW(f, cur, 4);
  std::vector<Inst*> ca = {rtA, clA, thA};
  for (u32 p = 0; p < jf->nparams; p++) {
    Block *lb = f->newBlock(nullptr), *nb = f->newBlock(nullptr);
    Inst* u = kVal(f, cur, (i64)JS_UNDEF);
    condBr(f, cur, binW(f, cur, Op::LtU, kW(f, cur, p), argcA), lb, nb, 999);
    Inst* lv = ldOffVal(f, lb, argsA, (i64)p * 8);
    br(f, lb, nb);
    ca.push_back(phi2(f, nb, kValTy, u, lv));
    cur = nb;
  }
  if (hasOsrParam)
    ca.push_back(kW(f, cur, 0));
  VmIRBuilder{f}.ret(cur, callV(f, cur, fastIdx, ca, kValTy, CALL_TAIL));
}

[[gnu::noinline, gnu::cold]] void JitLower::emitOsrWrapper(IRFunc* f, JSProto* jf, u32 fastIdx, bool fixedArity) {
  Block* cur = f->newBlock(nullptr);
  std::vector<Inst*> ca = {argW(f, cur, 0), argW(f, cur, 1), argVal(f, cur, 2)};
  if (fixedArity) {
    for (u32 p = 0; p < jf->nparams; p++)
      ca.push_back(kVal(f, cur, (i64)JS_UNDEF));
  } else {
    ca.push_back(kW(f, cur, 0));
    ca.push_back(kW(f, cur, 0));
  }
  ca.push_back(argW(f, cur, 3));
  VmIRBuilder{f}.ret(cur, callV(f, cur, fastIdx, ca, kValTy, CALL_TAIL));
}

void JitLower::verifyIrTypes(const IRModule& M) {
  if constexpr (kVmIs64)
    return;
  for (u32 fi = 0; fi < M.funcs.n; fi++) {
    IRFunc* f = M.funcs[fi];
    if (!f->blocks.n)
      continue;
    auto bad = [&](const Block* b, const Inst* i, const char* msg) {
      fprintf(stderr, "jsjit32 type error in '%s' B%u v%u (%s, ty=%u sz=%u): %s [args:",
              S(f->name), b->id, i->id, opName(i->op), (u32)i->ty, (u32)i->size, msg);
      for (u32 a = 0; a < i->args.n; a++)
        fprintf(stderr, " v%u(%s,ty=%u)", i->args[a]->id, opName(i->args[a]->op), (u32)i->args[a]->ty);
      fprintf(stderr, "]\n");
      std::abort();
    };
    for (u32 bi = 0; bi < f->blocks.n; bi++) {
      Block* b = f->blocks[bi];
      for (u32 k = 0; k < b->insts.n; k++) {
        Inst* i = b->insts[k];
        if (i->dead)
          continue;
        switch (i->op) {
        case Op::Arg:
          if (i->ty != f->paramTy[(u32)i->imm])
            bad(b, i, "Arg ty mismatch");
          break;
        case Op::Load:
          if (i->args[0]->ty != IT_W)
            bad(b, i, "Load addr not IT_W");
          if (i->ty == IT_W && i->size > kPtrSz)
            bad(b, i, "Load IT_W size > ptrSz");
          if (i->ty == IT_I64 && i->size != 8)
            bad(b, i, "Load IT_I64 size != 8");
          break;
        case Op::Store:
          if (i->args[0]->ty != IT_W)
            bad(b, i, "Store addr not IT_W");
          if (i->args[1]->ty == IT_W && i->size > kPtrSz)
            bad(b, i, "Store IT_W size > ptrSz");
          if (i->args[1]->ty == IT_I64 && i->size != 8)
            bad(b, i, "Store IT_I64 size != 8");
          break;
        case Op::Add:
        case Op::Sub:
        case Op::Mul:
        case Op::DivS:
        case Op::DivU:
        case Op::RemS:
        case Op::RemU:
        case Op::And:
        case Op::Or:
        case Op::Xor:
          if (i->args[0]->ty != i->ty || i->args[1]->ty != i->ty)
            bad(b, i, "BinOp operand ty mismatch");
          break;
        case Op::Shl:
        case Op::ShrL:
        case Op::ShrA:
          if (i->args[0]->ty != i->ty)
            bad(b, i, "Shift lhs ty mismatch");
          break;
        case Op::Eq:
        case Op::Ne:
        case Op::LtS:
        case Op::LeS:
        case Op::LtU:
        case Op::LeU:
          if (i->ty != IT_W || i->args[0]->ty != i->args[1]->ty)
            bad(b, i, "Int cmp ty mismatch");
          break;
        case Op::FEq:
        case Op::FNe:
        case Op::FLt:
        case Op::FLe:
          if (i->ty != IT_W || i->args[0]->ty != IT_F64 || i->args[1]->ty != IT_F64)
            bad(b, i, "FP cmp ty mismatch");
          break;
        case Op::CondBr:
        case Op::Switch:
          if (i->args[0]->ty != IT_W)
            bad(b, i, "CondBr/Switch cond not IT_W");
          break;
        case Op::Select:
          if (i->args[0]->ty != IT_W || i->args[1]->ty != i->ty || i->args[2]->ty != i->ty)
            bad(b, i, "Select ty mismatch");
          break;
        case Op::Phi:
          for (u32 a = 0; a < i->args.n; a++)
            if (i->args[a]->ty != i->ty)
              bad(b, i, "Phi arg ty mismatch");
          break;
        case Op::Bitcast:
          if ((i->ty == IT_F64 && i->args[0]->ty != kValTy) || (i->args[0]->ty == IT_F64 && i->ty != kValTy))
            bad(b, i, "Bitcast f64/i64 mismatch");
          break;
        case Op::SExt:
        case Op::ZExt:
          if (i->ty != IT_W || i->args[0]->ty != IT_W)
            bad(b, i, "SExt/ZExt not IT_W");
          break;
        case Op::Call: {
          IRFunc* cal = M.funcs[(u32)i->imm];
          if (i->args.n != cal->nparams || i->ty != cal->retTy)
            bad(b, i, "Call ret/arity mismatch");
          for (u32 a = 0; a < i->args.n; a++)
            if (i->args[a]->ty != cal->paramTy[a])
              bad(b, i, "Call arg ty mismatch");
          break;
        }
        case Op::Ret:
          if (f->retTy != IT_VOID && (i->args.n != 1 || i->args[0]->ty != f->retTy))
            bad(b, i, "Ret ty mismatch");
          break;
        default: break;
        }
      }
    }
  }
}

[[gnu::cold]] bool JSRuntime::jitCompileBatch(JSProto* root, u32 osrPc, bool asyncOnly, u8 asyncTier, bool icRecompile, bool nonBlocking) {
#ifdef BRWSR_NO_NATIVE_JIT
  (void)root;
  (void)osrPc;
  (void)asyncOnly;
  (void)asyncTier;
  (void)icRecompile;
  (void)nonBlocking;
  return false;
#endif
  if (!mayRunCompiled(root))
    return false;
  const RealmOf realm(this, root->callScope);
  if (root->isLazy || !canJitTry(root) || root->jitTooLarge || (osrPc != UINT32_MAX && root->elideArgsLocal != UINT32_MAX))
    return false;
  if (__builtin_expect(jitCodeReady(), 0))
    installAsyncJit();
  if (execDeadlineMs > 0.0 && vmNowMs() + 25.0 >= execDeadlineMs)
    return false;
  auto deferCompile = [&]() -> bool {
    if (osrPc == UINT32_MAX && !asyncOnly) {
      root->callCount = 0;
      root->totalBackedges = 0;
      if (root->suspends())
        root->genSteps = 0;
    }
    return false;
  };
  const bool isGenRoot = root->suspends();
  if (!asyncOnly && isLargeForJit()) {
    if (!jitShareLeft())
      return false;
    if (isGenRoot)
      return jitCompileBatch(root, osrPc, true, 1, icRecompile, true);
    if (osrPc == UINT32_MAX && !(root->hasTry && root->hasLoops && root->code.size() <= 256u))
      return jitCompileBatch(root, UINT32_MAX, true, root->code.size() < 2048u, icRecompile, true);
  }
  const JitShare share{this};
  const JitUseScope useScope;
  bool isMedSuite = !isGenRoot && !dumpIr && !verifyIr && asyncJit.enabled &&
                    protos.size() >= 480u && protos.size() < 600u;
  bool isFastO2Suite = isMedSuite && !asyncOnly && !icRecompile;
  bool rootHasAlloc = false;
  if (isFastO2Suite && osrPc != UINT32_MAX && jitCompiles == 0) {
    for (const BcInst& bi : root->code)
      if (bi.op == BcOp::Construct || bi.op == BcOp::NewObj || bi.op == BcOp::NewArr) {
        rootHasAlloc = true;
        break;
      }
  }
  bool fastLeafO2 = isFastO2Suite && jitUse(root)->callICs.empty() && root->code.size() <= 80u && jitCompileMs < 6.0;
  bool isBaselineTier = !isGenRoot && !asyncOnly && !icRecompile && !dumpIr && !verifyIr &&
                        asyncJit.enabled && (!root->jitEntry || (osrPc != UINT32_MAX && (protos.size() >= 600u || jitCompiles >= 48u))) &&
                        !(osrPc != UINT32_MAX && root->code.size() <= 80u && !isFastO2Suite && (protos.size() < 600u || jitUse(root)->callICs.empty())) &&
                        !(osrPc != UINT32_MAX && isFastO2Suite && jitCompiles == 0 && !rootHasAlloc) &&
                        !fastLeafO2 &&
                        (protos.size() >= 600u || jitCompiles >= 48u || isFastO2Suite);
  if (nonBlocking && asyncOnly &&
      (isOwnAsyncJitFull() ||
       (asyncTier >= 3 && root->jitTier >= 2 && !icRecompile && osrPc == UINT32_MAX &&
        asyncJit.pending.load(std::memory_order_relaxed) >= asyncJit.maxPending() / 2u)))
    return deferCompile();
  // Avoid spending main-thread lowering time on huge functions that would exceed Tier-2/3 block limits.
  if (asyncOnly && !icRecompile && osrPc == UINT32_MAX && !isGenRoot) {
    if (asyncTier >= 3 && root->jitTier >= 2 && root->code.size() > 6500u) {
      root->jitTier3Tried = true;
      return false;
    }
    if (asyncTier == 2 && root->code.size() > 8192u) {
      root->asyncQueued = 1;
      return false;
    }
  }
  if (isGenRoot) {
    if (osrPc != UINT32_MAX || root->usesNewTarget || root->code.empty() || root->code.size() > 4096u) {
      root->jitGenTried = true;
      return false;
    }
    u32 waiting = 0;
    u32 n = (u32)root->code.size();
    std::vector<int> depth(n, -1);
    std::vector<u32> wl = {0u};
    depth[0] = 0;
    auto pushD = [&](u32 t, int d) {
      if (t < n && d >= 0 && depth[t] < 0) {
        depth[t] = d;
        wl.push_back(t);
      }
    };
    while (!wl.empty()) {
      u32 pc = wl.back();
      wl.pop_back();
      int d = depth[pc];
      const BcInst& in = root->code[pc];
      if (in.op == BcOp::Yield || in.op == BcOp::Await) {
        if (pc + 1 >= n || d < 1) {
          root->jitGenTried = true;
          return false;
        }
        waiting = std::max(waiting, (u32)d - 1);
      }
      if (in.op == BcOp::PushTry)
        pushD(in.imm, 0);
      if (in.op == BcOp::Jmp)
        pushD(in.imm, d);
      else if (in.op == BcOp::Switch) {
        for (u32 t : root->switches[in.imm].uniqueTargets)
          pushD(t, d - 1);
      } else if (in.op == BcOp::JmpFalse || in.op == BcOp::JmpTrue || in.op == BcOp::JmpNotNullish) {
        pushD(in.imm, d - 1);
        pushD(pc + 1, d - 1);
      } else if (in.op != BcOp::Ret && in.op != BcOp::Throw) {
        pushD(pc + 1, d + JitLower::stackDelta(root, in));
      }
    }
    for (const u32 pc : root->genLoops)
      waiting = std::max(waiting, (u32)std::max(depth[pc], 1) - 1);
    root->jitGenStack = waiting;
  } else if (osrPc == UINT32_MAX) {
    if (!asyncOnly && root->code.size() > 4096u) {
      if (root->code.size() <= 40960u && asyncJit.enabled && !verifyIr && !dumpIr) {
        if (asyncJit.maxWorkers() >= 2u && !root->jitEntry && !root->asyncQueued)
          jitCompileBatch(root, UINT32_MAX, true, 0, false, nonBlocking);
        return jitCompileBatch(root, UINT32_MAX, true, 1, false, nonBlocking);
      }
      root->jitTried = true;
      return false;
    }
    if (root->code.size() > 40960u) {
      root->jitTried = true;
      return false;
    }
  }
  if (!jitTarget)
    jitTarget = vmMakeHostTarget(true);
  if (!jitTarget)
    return false;
  Target& T = *jitTarget;

  // Off-thread worker bytecode-to-IR lowering for pure-numeric JS async tier-ups (VmCacheIR + VmAsyncLowerJob).
  if (asyncOnly && !isGenRoot && osrPc == UINT32_MAX && !icRecompile && asyncJit.enabled && !dumpIr &&
      !(execDeadlineMs > 0.0 || hostLimitsTime) && !root->hasArguments && !root->usesNewTarget && !root->isCtor &&
      JitLower::isPureNumeric(root)) {
    auto ljob = std::make_unique<VmAsyncLowerJob>();
    ljob->tag = (u64)osrPc;
    ljob->epoch = jitEpoch();
    ljob->heat = (u64)root->callCount * 2ull + (u64)root->tier1Hits * 4ull + 1000ull;
    ljob->tier = (asyncTier == 0) ? 1u : (asyncTier <= 2 ? 2u : 3u);
    ljob->prio = (asyncTier <= 2) ? 0 : 1;
    ljob->opt.optLevel = (asyncTier == 0) ? 1u : 2u;
    ljob->opt.jitFast = (asyncTier == 1 || asyncTier == 2);
    ljob->opt.strictAlias = 1;
    ljob->opt.contract = false;
    ljob->opt.assoc = 0;
    ljob->opt.mathErrno = false;
    ljob->opt.verifyIr = verifyIr || jitPace != 0;
    ljob->opt.dumpIr = false;
    ljob->feedback.protoHandle = (u64)(uintptr_t)root;
    ljob->feedback.epoch = ljob->epoch;
    ljob->feedback.protoEpoch = root->jitProtoEpoch;
    ljob->feedback.icGen = root->icGen;
    ljob->feedback.deoptCount = root->deoptCount;
    ljob->feedback.callCount = root->callCount;
    auto code = std::make_shared<JitCode>();
    code->made.push_back({root, root->jitProtoEpoch});
    ljob->user = code;
    ljob->compiled = [](const IRModule& m, Obj& o, void* user) { static_cast<JitCode*>(user)->packPlaces(m, o); };
    u32 snapProtoEp = root->jitProtoEpoch;
    u32 snapIcGen = root->icGen;
    ljob->lowerFn = [root, snapProtoEp, snapIcGen](const Target& WT, const VmAsyncLowerJob&, VmAsyncJob& outJob) -> bool {
      using J = JitLower;
      IRModule& LM = *outJob.M;
      Vec<JitSym> localSyms;
      vmRegLegalizeHelpers(LM, localSyms, WT);
      u32 hInterp = vmRegHost(LM, localSyms, "js_call_interp", (void*)&js_call_interp, kVmValTy, {IT_W, IT_W, kVmValTy, IT_W, IT_W}, true);
      IRFunc* nf = vmAddIRFunc(LM, "js_num_0", IT_F64, {}, false);
      for (u32 k = 0; k < root->nparams; k++)
        nf->paramTy.push(IT_F64);
      nf->nparams = nf->paramTy.n;
      nf->inlineHint = true;
      nf->nothrow = true;
      J::emitPureNumeric(root, nf);
      J::expandToInt32(nf);
      // Fast fixed-arity entry `js_f_0(rt, cl, this, arg0..argN-1)` + generic `js_e_0(rt, cl, this, args, argc)`.
      IRFunc* ff = vmAddIRFunc(LM, "js_f_0", kVmValTy, {IT_W, IT_W, kVmValTy}, true);
      for (u32 k = 0; k < root->nparams; k++)
        ff->paramTy.push(kVmValTy);
      ff->nparams = ff->paramTy.n;
      ff->nothrow = true;
      {
        Block *b = ff->newBlock(nullptr), *bFb = ff->newBlock(nullptr);
        Inst *rtA = ff->emitEnd(b, Op::Arg, IT_W), *clA = ff->emitEnd(b, Op::Arg, IT_W), *thA = ff->emitEnd(b, Op::Arg, kVmValTy);
        rtA->imm = 0;
        clA->imm = 1;
        thA->imm = 2;
        std::vector<Inst*> fa, rawArgs;
        for (u32 k = 0; k < root->nparams; k++) {
          Inst* a = ff->emitEnd(b, Op::Arg, kVmValTy);
          a->imm = 3 + k;
          rawArgs.push_back(a);
          Block* bNxt = ff->newBlock(nullptr);
          J::condBr(ff, b, J::isNumIR(ff, b, a), bNxt, bFb, 999);
          b = bNxt;
          fa.push_back(J::bitcastF(ff, b, a));
        }
        Inst* r = J::callV(ff, b, nf->index, fa, IT_F64);
        VmIRBuilder{ff}.ret(b, J::bitcastW(ff, b, r));
        Inst* buf = root->nparams ? VmIRBuilder{ff}.slot(bFb, root->nparams * 8, 8) : J::kW(ff, bFb, 0);
        for (u32 k = 0; k < root->nparams; k++)
          J::stOffVal(ff, bFb, buf, (i64)k * 8, rawArgs[k], J::TC_GC_STATE);
        VmIRBuilder{ff}.ret(bFb, J::callH(ff, bFb, hInterp, {rtA, clA, thA, buf, J::kW(ff, bFb, root->nparams)}));
      }
      IRFunc* ef = vmAddIRFunc(LM, "js_e_0", kVmValTy, {IT_W, IT_W, kVmValTy, IT_W, IT_W}, true);
      ef->nothrow = true;
      {
        Block *b = ef->newBlock(nullptr), *bFb = ef->newBlock(nullptr);
        Inst *rtA = ef->emitEnd(b, Op::Arg, IT_W), *clA = ef->emitEnd(b, Op::Arg, IT_W),
             *thA = ef->emitEnd(b, Op::Arg, kVmValTy), *argsP = ef->emitEnd(b, Op::Arg, IT_W), *argc = ef->emitEnd(b, Op::Arg, IT_W);
        rtA->imm = 0;
        clA->imm = 1;
        thA->imm = 2;
        argsP->imm = 3;
        argc->imm = 4;
        if (root->nparams > 0) {
          Block* bOk = ef->newBlock(nullptr);
          J::condBr(ef, b, J::binW(ef, b, Op::LeU, J::kW(ef, b, root->nparams), argc), bOk, bFb, 999);
          b = bOk;
        }
        std::vector<Inst*> fa;
        for (u32 k = 0; k < root->nparams; k++) {
          Inst* v = J::ldOffVal(ef, b, argsP, (i64)k * 8, TC_ANY);
          Block* bNxt = ef->newBlock(nullptr);
          J::condBr(ef, b, J::isNumIR(ef, b, v), bNxt, bFb, 999);
          b = bNxt;
          fa.push_back(J::bitcastF(ef, b, v));
        }
        Inst* r = J::callV(ef, b, nf->index, fa, IT_F64);
        VmIRBuilder{ef}.ret(b, J::bitcastW(ef, b, r));
        VmIRBuilder{ef}.ret(bFb, J::callH(ef, bFb, hInterp, {rtA, clA, thA, argsP, argc}));
      }
      outJob.copySyms(localSyms);
      outJob.addExport("js_e_0", (u64)(uintptr_t)root, 0u, snapProtoEp, snapIcGen);
      outJob.addExport("js_f_0", (u64)(uintptr_t)root, 1u, snapProtoEp, snapIcGen);
      return true;
    };
    if (vmEnqueueAsyncLower(asyncJit, std::move(ljob), &offThreadLowered)) {
      jitCode.push_back(code);
      if (firstJitMs <= 0.0)
        firstJitMs = vmNowMs();
      asyncSubmitted.fetch_add(1, std::memory_order_release);
      if (root->asyncQueued < 255u)
        root->asyncQueued++;
      return true;
    }
    return false;
  }

  // BFS-collect reachable observed CallIC & PropIC(PK_PROTO) callees (up to 48 protos) into one RIR batch
  // so RIR inlines hot methods, constructors, and recursive calls across the call graph!
  std::vector<JSProto*> batch = {root};
  std::unordered_set<JSProto*> inBatch = {root};
  std::unordered_map<JSProto*, u32> extJitSyms;
  size_t batchCode = root->code.size();
  bool isTaMathKernel = !isGenRoot && !root->hasLoops && osrPc == UINT32_MAX &&
                        root->elemICs.size() >= 16u && root->propICs.size() <= 4u;
  bool isDecisionTree = !isGenRoot && !root->hasLoops && osrPc == UINT32_MAX && root->code.size() > 512 && !isTaMathKernel;
  bool isAsyncFastStart = asyncOnly && asyncTier == 0;
  size_t maxBatch = (isBaselineTier || isAsyncFastStart || root->hasTry) ? 1 : (isDecisionTree ? 8 : ((root->hasLoops || osrPc != UINT32_MAX || isGenRoot) ? 48 : 16));
  auto isSelfRec = [](const JSProto* p) {
    for (const CallIC& cic : jitUse(p)->callICs)
      for (u8 k = 0; k < cic.count; k++)
        if (isTag(cic.targets[k], TAG_FUNC) && asPtr<JSClosure>(cic.targets[k])->proto == p)
          return true;
    return false;
  };
  bool largeRoot = !isGenRoot && osrPc == UINT32_MAX && root->code.size() > 350u;
  if (largeRoot)
    maxBatch = std::min(maxBatch, (size_t)16);
  bool rootSelfRec = !isGenRoot && isSelfRec(root);
  bool rootHotLoop = root->hasLoops || rootSelfRec;
  size_t batchCodeCap = largeRoot ? ((asyncOnly && asyncTier >= 3 && root->hasLoops) ? 2000u : 1600u)
                                  : ((rootHotLoop || osrPc != UINT32_MAX) ? 2400u : 1536u);
  if (isMedSuite && (!asyncOnly || asyncTier <= 2)) {
    bool isFirstOsr = (!asyncOnly && osrPc != UINT32_MAX && jitCompiles == 0 && root->code.size() <= 80u);
    maxBatch = std::min(maxBatch, isFirstOsr ? (size_t)20 : (rootHotLoop ? (size_t)10 : (size_t)3));
    batchCodeCap = std::min(batchCodeCap, isFirstOsr ? (size_t)900 : (rootHotLoop ? (size_t)500 : (size_t)140));
  } else if (asyncOnly && asyncTier >= 3 && root->jitTier >= 2 && !icRecompile) {
    if (protos.size() >= 600u) {
      bool compactLoop = rootHotLoop && root->code.size() <= 200u;
      maxBatch = std::min(maxBatch, compactLoop ? (size_t)40 : (rootHotLoop ? (size_t)16 : (size_t)6));
      batchCodeCap = std::min(batchCodeCap, compactLoop ? (size_t)2048 : (rootHotLoop ? (largeRoot ? (size_t)1900 : (size_t)1280) : (size_t)448));
    } else {
      maxBatch = std::min(maxBatch, rootHotLoop ? (size_t)24 : (size_t)12);
      batchCodeCap = std::min(batchCodeCap, rootHotLoop ? (largeRoot ? (size_t)1900 : (size_t)1536) : (size_t)960);
    }
  }
  if (icRecompile && !isMedSuite) {
    bool fullLoopRecomp = asyncOnly && root->hasLoops && (protos.size() < 480u || (root->jitTier >= 3 && root->code.size() <= 200u));
    bool largeAppT2Rec = asyncOnly && protos.size() >= 600u && root->jitTier <= 2;
    maxBatch = std::min(maxBatch, fullLoopRecomp ? (size_t)40 : (largeAppT2Rec ? (root->hasLoops ? (size_t)6 : (size_t)3) : (asyncOnly ? (size_t)16 : (size_t)8)));
    batchCodeCap = std::min(batchCodeCap, fullLoopRecomp ? (size_t)2400 : (largeAppT2Rec ? (root->hasLoops ? (size_t)640 : (size_t)320) : (asyncOnly ? (size_t)1200 : (size_t)640)));
  } else if (asyncOnly && (asyncTier == 1 || asyncTier == 2)) {
    if (!root->hasLoops) {
      maxBatch = (protos.size() >= 600u && root->code.size() <= 64u) ? 1 : std::min(maxBatch, protos.size() >= 600u ? (size_t)3 : (size_t)4);
      batchCodeCap = std::min(batchCodeCap, protos.size() >= 600u ? (size_t)320 : (size_t)512);
    } else if (protos.size() >= 600u) {
      maxBatch = std::min(maxBatch, largeRoot ? (size_t)4 : (size_t)8);
      batchCodeCap = std::min(batchCodeCap, (size_t)640);
    }
  }
  if (root->jitAlone)
    maxBatch = 1;
  size_t leafCodeCap = (isBaselineTier || isAsyncFastStart) ? batchCodeCap : std::max(batchCodeCap, root->code.size() + 384u);
  auto tryAdd = [&](JSVal v) {
    if (!isTag(v, TAG_FUNC))
      return;
    JSClosure* ccl = asPtr<JSClosure>(v);
    JSProto* cp = ccl->proto;
    if (!cp || cp->isLazy || cp->hasTry || cp->isAsync || cp->isGen || isOtherScope(ccl, root->callScope))
      return;
    if (ccl->props && cp->forwardCtorPropId != UINT32_MAX) {
      auto addFwd = [&](JSVal iv) {
        if (!isTag(iv, TAG_FUNC))
          return;
        JSProto* ip = asPtr<JSClosure>(iv)->proto;
        if (ip && !ip->isLazy && !ip->hasTry && !ip->isAsync && !ip->isGen && !inBatch.count(ip) && !isOtherScope(asPtr<JSClosure>(iv), root->callScope) &&
            batch.size() < maxBatch && batchCode + ip->code.size() <= batchCodeCap) {
          inBatch.insert(ip);
          batch.push_back(ip);
          batchCode += ip->code.size();
        }
      };
      addFwd(peekProp(ccl->props, cp->forwardCtorPropId));
      if (!cp->forwardCtorStatic) {
        JSVal pv = peekProp(ccl->props, propPrototype);
        if (isTag(pv, TAG_OBJ))
          addFwd(peekProp(asPtr<JSObject>(pv), cp->forwardCtorPropId));
      }
    }
    bool isTier3Batch = !isBaselineTier && !isAsyncFastStart && !isFastO2Suite && !isDecisionTree &&
                        protos.size() >= 480u &&
                        ((!largeRoot && !asyncOnly && osrPc != UINT32_MAX) ||
                         (asyncOnly && asyncTier >= 3 && root->jitTier >= 2));
    bool alreadyJitT2 = (isMedSuite || (protos.size() >= 480u &&
                                        (jitCompileMs >= 20.0 || asyncSubmitted.load(std::memory_order_relaxed) >= 48u))) &&
                        !isTier3Batch && (cp->jitEntry != nullptr && cp->jitTier >= 2);
    bool pureLeafLoop = (root->hasLoops || osrPc != UINT32_MAX) && cp->hasLoops && jitUse(cp)->callICs.empty() &&
                        cp->code.size() <= (alreadyJitT2 ? 64u : 112u) && !isSelfRec(cp) && batch.size() <= 8u;
    bool tinyLeaf = ((cp->code.size() <= (alreadyJitT2 ? 48u : 64u) && !cp->hasLoops &&
                      (!alreadyJitT2 || jitUse(cp)->callICs.size() <= 2u || cp->code.size() <= 28u)) ||
                     (cp->code.size() <= 44u && jitUse(cp)->callICs.empty()) || pureLeafLoop) &&
                    !isSelfRec(cp);
    size_t pullLimit = largeRoot ? 100u : 160u;
    bool smallLoopCallee = (!alreadyJitT2 || (osrPc != UINT32_MAX && jitCompileMs < 15.0 && cp->code.size() <= 48u)) &&
                           (root->hasLoops || osrPc != UINT32_MAX) && cp->hasLoops &&
                           cp->code.size() <= 112u && !isSelfRec(cp) && !largeRoot &&
                           batch.size() < (protos.size() < 600u ? 36u : 12u) && batchCode + cp->code.size() <= batchCodeCap;
    bool pullSmall = (!alreadyJitT2 && (root->hasLoops || osrPc != UINT32_MAX) && !cp->hasLoops &&
                      cp->code.size() <= pullLimit && !isSelfRec(cp)) ||
                     smallLoopCallee;
    bool pullTier1 = asyncOnly && cp->jitTier <= 1 && (protos.size() < 600u || cp->code.size() <= 120u);
    bool pullT3 = isTier3Batch && !isSelfRec(cp) &&
                  ((!cp->hasLoops && cp->code.size() <= 140u) ||
                   (cp->hasLoops && cp->code.size() <= 140u && batch.size() < (largeRoot ? 16u : 24u)));
    bool pureTinyLeaf = cp->code.size() <= 44u && !cp->hasLoops && jitUse(cp)->callICs.empty() && !isSelfRec(cp);
    bool pullIn = isDecisionTree ? pureTinyLeaf : (largeRoot ? (tinyLeaf || pullSmall || pullT3) : (!cp->jitEntry || pullTier1 || tinyLeaf || pullSmall || pullT3));
    size_t capForCp = pureTinyLeaf ? leafCodeCap : batchCodeCap;
    if (!inBatch.count(cp) && batch.size() < maxBatch && batchCode + cp->code.size() <= capForCp && pullIn) {
      inBatch.insert(cp);
      batch.push_back(cp);
      batchCode += cp->code.size();
    }
  };
  auto traceConstPropChain = [&](const JSProto* cur, u32 endPc, bool includeEnd) -> JSVal {
    // Trace LoadGlobal/LoadUpval [Dup] (.prop){0..3} ending before `endPc` (or including `endPc`).
    u32 last = includeEnd ? endPc : (endPc > 0 ? endPc - 1 : 0);
    if (!includeEnd && endPc == 0)
      return JS_UNDEF;
    while (!includeEnd && (cur->code[last].op == BcOp::Dup || cur->code[last].op == BcOp::CheckTdz)) {
      if (last == 0)
        return JS_UNDEF;
      last--;
    }
    u32 props[4];
    u32 nprops = 0;
    u32 k = last;
    while (cur->code[k].op == BcOp::GetProp && nprops < 4u) {
      props[nprops++] = jitUse(cur)->propICs[cur->code[k].imm].propId;
      if (k == 0)
        return JS_UNDEF;
      k--;
      while (cur->code[k].op == BcOp::Dup || cur->code[k].op == BcOp::CheckTdz) {
        if (k == 0)
          return JS_UNDEF;
        k--;
      }
    }
    JSVal v = JS_UNDEF;
    const BcInst& base = cur->code[k];
    if (base.op == BcOp::LoadGlobal && base.imm < globals.size() && !isGlobalDeleted(base.imm)) {
      v = globals[base.imm];
    } else if (base.op == BcOp::LoadUpval && base.imm < 64 &&
               ((cur->constUpvalMask | cur->iifeConstUpvalMask) & (1ULL << base.imm))) {
      Upval* ucell = cur->constUpval(base.imm);
      if (!ucell || ucell->val == JS_TDZ)
        return JS_UNDEF;
      v = ucell->val;
    } else {
      return JS_UNDEF;
    }
    for (u32 j = nprops; j-- > 0;) {
      JSObject* o = isTag(v, TAG_OBJ) ? asPtr<JSObject>(v) : (isTag(v, TAG_FUNC) ? asPtr<JSClosure>(v)->props : nullptr);
      if (!o || (o->flags & (OBJ_PROXY | OBJ_HAS_ACC | OBJ_DICT)))
        return JS_UNDEF;
      v = peekProp(o, props[j]);
    }
    return v;
  };
  VmPolyTrialBudget polyTrialBudget;
  std::unordered_set<JSProto*> polyTrialProtos;
  auto tryPolyTrialPair = [&](JSVal v0, JSVal v1) {
    if (isBaselineTier || isAsyncFastStart || isDecisionTree || (!root->hasLoops && osrPc == UINT32_MAX && root->callCount < 64u))
      return;
    if (!isTag(v0, TAG_FUNC) || !isTag(v1, TAG_FUNC))
      return;
    JSClosure *cl0 = asPtr<JSClosure>(v0), *cl1 = asPtr<JSClosure>(v1);
    JSProto *p0 = cl0->proto, *p1 = cl1->proto;
    if (!p0 || !p1 || p0 == p1 || p0 == root || p1 == root)
      return;
    bool bad0 = (p0->isLazy || p0->hasTry || p0->isAsync || p0->isGen || p0->hasRest || p0->hasArguments || isOtherScope(cl0, root->callScope));
    bool bad1 = (p1->isLazy || p1->hasTry || p1->isAsync || p1->isGen || p1->hasRest || p1->hasArguments || isOtherScope(cl1, root->callScope));
    if (!polyTrialBudget.acceptPair((u32)p0->code.size(), p0->hasLoops, isSelfRec(p0), bad0, p0->nparams,
                                    (u32)p1->code.size(), p1->hasLoops, isSelfRec(p1), bad1, p1->nparams))
      return;
    polyTrialProtos.insert(p0);
    polyTrialProtos.insert(p1);
    for (JSProto* tp : {p0, p1}) {
      if (!inBatch.count(tp) && batch.size() < maxBatch) {
        inBatch.insert(tp);
        batch.push_back(tp);
        batchCode += tp->code.size();
      }
    }
  };
  for (size_t q = 0; q < batch.size(); q++) {
    JSProto* cur = batch[q];
    if (jitUse(cur)->singleClosure && isTag(jitUse(cur)->singleClosure->superCtor, TAG_FUNC))
      tryAdd(jitUse(cur)->singleClosure->superCtor);
    u32 scanFrom = (q == 0 && osrPc != UINT32_MAX) ? osrPc : 0u;
    bool hasColdCallVal = false;
    for (u32 pc = scanFrom; pc < (u32)cur->code.size(); pc++) {
      const BcInst& in = cur->code[pc];
      if (in.op == BcOp::CallVal || in.op == BcOp::CallMethod || in.op == BcOp::Construct) {
        const CallIC& cic = jitUse(cur)->callICs[in.imm];
        if (!cic.mega) {
          if (in.op == BcOp::CallVal && cic.count == 0)
            hasColdCallVal = true;
          if (cic.count == 2)
            tryPolyTrialPair(cic.targets[0], cic.targets[1]);
          for (u8 i = 0; i < cic.count; i++)
            tryAdd(cic.targets[i]);
        }
      } else if (in.op == BcOp::Closure && pc + 1 < (u32)cur->code.size() &&
                 (cur->code[pc + 1].op == BcOp::CallMethod || cur->code[pc + 1].op == BcOp::CallVal)) {
        JSProto* sp = cur->subProtos[in.imm];
        if (sp && !sp->isLazy && !sp->hasTry && !sp->isAsync && !sp->isGen && !inBatch.count(sp) &&
            batch.size() < maxBatch && batchCode + sp->code.size() <= 1536u &&
            (!sp->jitEntry || (asyncOnly && sp->jitTier <= 1) || (sp->code.size() <= 80u && !sp->hasLoops && !isSelfRec(sp)))) {
          inBatch.insert(sp);
          batch.push_back(sp);
          batchCode += sp->code.size();
        }
      } else if (in.op == BcOp::GetProp || in.op == BcOp::SetProp) {
        const PropIC& pic = jitUse(cur)->propICs[in.imm];
        if (in.op == BcOp::GetProp && pc > 0) {
          if (pic.propId == propCall)
            tryAdd(traceConstPropChain(cur, pc, false));
          else if (!pic.mega && (pic.count == 0 || (pic.count == 1 && pic.entries[0].kind == PK_FUNC_OWN)))
            tryAdd(traceConstPropChain(cur, pc, true));
        }
        if (in.op == BcOp::GetProp && !pic.mega && pic.count == 2 &&
            pic.entries[0].kind == PK_PROTO && pic.entries[1].kind == PK_PROTO)
          tryPolyTrialPair(pic.entries[0].cachedVal, pic.entries[1].cachedVal);
        if (!pic.mega || pic.fullGetter())
          for (u8 i = 0; i < pic.count; i++)
            if (pic.entries[i].kind == PK_PROTO || pic.entries[i].kind == PK_GETTER || pic.entries[i].kind == PK_SETTER)
              tryAdd(pic.entries[i].cachedVal);
      }
    }
    if (hasColdCallVal && cur->evalSites.empty()) {
      for (u32 pc = scanFrom; pc < (u32)cur->code.size(); pc++) {
        if (cur->code[pc].op == BcOp::LoadGlobal) {
          u32 gid = cur->code[pc].imm;
          if (!isGlobalDeleted(gid) && gid < globals.size() && gid < globalConst.size() && globalConst[gid] == 1 &&
              gid < globalMutInFn.size() && !globalMutInFn[gid] && isTag(globals[gid], TAG_FUNC))
            tryAdd(globals[gid]);
        }
      }
    }
  }

  // Compute transitive fast-path allocation analysis across the batch so non-allocating
  // fast paths (richards.js, nbody.js, itemCheck, etc.) elide GcFrame/flushRoots completely!
  auto isSafeNoAllocNative = [&](JSVal v) -> bool {
    if (v == fnArrPush || v == fnArrPop || v == fnStrCharCodeAt || v == fnStrCharAt || v == fnStrIndexOf || v == fnStrFromCharCode ||
        v == fnMapGet || v == fnMapHas || v == fnSetHas || (fnParseInt != JS_UNDEF && v == fnParseInt))
      return true;
    if (isTag(v, TAG_FUNC)) {
      JSClosure* cl = asPtr<JSClosure>(v);
      if (!cl->proto && cl->native)
        return JitLower::classifyMathNat(cl->native, 1) != JitLower::MN_NONE || cl->native == natMathPow;
    }
    return false;
  };
  bool anyIifeOnStackBatch = false;
  for (const CallFrame& cf : callStack)
    if (cf.proto && cf.proto->isIife) {
      anyIifeOnStackBatch = true;
      break;
    }
  auto computeMustThrow = [&](JSProto* p) -> std::vector<u8> {
    u32 n = (u32)p->code.size();
    std::vector<u8> mt(n, 0);
    if (p->hasTry || n == 0)
      return mt;
    // Prune branches guarded by constant iifeConstUpvalMask values (e.g. `if (TRACING)` in CommonJS modules)
    if (!anyIifeOnStackBatch && p->evalSites.empty() && p->iifeConstUpvalMask) {
      std::vector<u8> isTgt(n, 0);
      for (u32 pc = 0; pc < n; pc++) {
        const BcInst& bi = p->code[pc];
        if ((bi.op == BcOp::Jmp || bi.op == BcOp::JmpFalse || bi.op == BcOp::JmpTrue || bi.op == BcOp::JmpNotNullish) && bi.imm < n)
          isTgt[bi.imm] = 1;
        else if (bi.op == BcOp::Switch)
          for (u32 tg : p->switches[bi.imm].uniqueTargets)
            if (tg < n)
              isTgt[tg] = 1;
      }
      std::vector<u8> reach(n, 0);
      std::vector<u32> wl = {0u};
      reach[0] = 1;
      if (p == root && osrPc < n && !reach[osrPc]) {
        reach[osrPc] = 1;
        wl.push_back(osrPc);
      }
      auto addR = [&](u32 t) {
        if (t < n && !reach[t]) {
          reach[t] = 1;
          wl.push_back(t);
        }
      };
      while (!wl.empty()) {
        u32 pc = wl.back();
        wl.pop_back();
        const BcInst& in = p->code[pc];
        if (in.op == BcOp::Jmp) {
          addR(in.imm);
        } else if (in.op == BcOp::Switch) {
          for (u32 tg : p->switches[in.imm].uniqueTargets)
            addR(tg);
        } else if (in.op == BcOp::JmpFalse || in.op == BcOp::JmpTrue) {
          int constTr = -1;
          u32 luPc = pc;
          if (luPc > 0 && !isTgt[luPc]) {
            luPc--;
            if (p->code[luPc].op == BcOp::CheckTdz && luPc > 0 && !isTgt[luPc])
              luPc--;
          }
          if (luPc < pc && p->code[luPc].op == BcOp::LoadUpval) {
            u32 uid = p->code[luPc].imm;
            if (uid < 64u && (p->iifeConstUpvalMask & (1ULL << uid))) {
              if (Upval* ucell = p->constUpval(uid); ucell && ucell->val != JS_TDZ) {
                JSVal uv = ucell->val;
                if (uv == JS_FALSE || uv == JS_NULL || uv == JS_UNDEF || (isNum(uv) && asNum(uv) == 0.0)) {
                  constTr = 0;
                  watchConstUpval(p, uid);
                  addDepProto(sharedConstUvDeps[p], root);
                } else if (uv == JS_TRUE || (isNum(uv) && !std::isnan(asNum(uv)) && asNum(uv) != 0.0)) {
                  constTr = 1;
                  watchConstUpval(p, uid);
                  addDepProto(sharedConstUvDeps[p], root);
                }
              }
            }
          }
          if (constTr >= 0) {
            bool takeJump = (in.op == BcOp::JmpFalse) ? (constTr == 0) : (constTr == 1);
            addR(takeJump ? in.imm : pc + 1);
          } else {
            addR(in.imm);
            addR(pc + 1);
          }
        } else if (in.op == BcOp::JmpNotNullish) {
          addR(in.imm);
          addR(pc + 1);
        } else if (in.op != BcOp::Ret && in.op != BcOp::Throw && in.op != BcOp::ThrowConst) {
          addR(pc + 1);
        }
      }
      for (u32 pc = 0; pc < n; pc++)
        if (!reach[pc])
          mt[pc] = 1;
    }
    for (u32 pc = 0; pc < n; pc++)
      if (p->code[pc].op == BcOp::Throw || p->code[pc].op == BcOp::ThrowConst)
        mt[pc] = 1;
    for (bool chg = true; chg;) {
      chg = false;
      for (int pc = (int)n - 1; pc >= 0; pc--) {
        if (mt[(u32)pc])
          continue;
        const BcInst& in = p->code[(u32)pc];
        bool t = false;
        if (in.op == BcOp::Jmp)
          t = (in.imm < n && mt[in.imm]);
        else if (in.op == BcOp::Switch) {
          t = !p->switches[in.imm].uniqueTargets.empty();
          for (u32 tg : p->switches[in.imm].uniqueTargets)
            if (tg >= n || !mt[tg]) {
              t = false;
              break;
            }
        } else if (in.op == BcOp::JmpFalse || in.op == BcOp::JmpTrue || in.op == BcOp::JmpNotNullish)
          t = (in.imm < n && mt[in.imm] && (u32)pc + 1 < n && mt[(u32)pc + 1]);
        else if (in.op != BcOp::Ret && in.op != BcOp::Throw)
          t = ((u32)pc + 1 < n && mt[(u32)pc + 1]);
        if (t) {
          mt[(u32)pc] = 1;
          chg = true;
        }
      }
    }
    return mt;
  };
  std::unordered_map<const JSProto*, std::vector<u8>> mustThrowMap;
  auto directAlloc = [&](JSProto* p) {
    if (p->sawStrAdd || p->hasTry)
      return true;
    const auto& mt = (mustThrowMap[p] = computeMustThrow(p));
    for (u32 pc = 0; pc < (u32)p->code.size(); pc++) {
      if (mt[pc])
        continue;
      const BcInst& in = p->code[pc];
      if (in.op == BcOp::NewObj || in.op == BcOp::NewArr || in.op == BcOp::NewTyped ||
          in.op == BcOp::Closure || in.op == BcOp::AllocUpval || in.op == BcOp::Construct ||
          in.op == BcOp::CollectRest || (in.op == BcOp::MakeArguments && in.imm != p->elideArgsLocal) || in.op == BcOp::CallSpread ||
          in.op == BcOp::CallSuper || in.op == BcOp::GetSuperProp || in.op == BcOp::GetSuperElem ||
          in.op == BcOp::GetKeys || in.op == BcOp::GetIter || in.op == BcOp::SliceRest ||
          in.op == BcOp::ObjRest || in.op == BcOp::CopyProps || in.op == BcOp::DefAccessor ||
          in.op == BcOp::DefAccessorDyn || in.op == BcOp::DynImport ||
          in.op == BcOp::DirectEval || in.op == BcOp::WithObj || in.op == BcOp::WithHas ||
          in.op == BcOp::HasPriv ||
          in.op == BcOp::NewRegex || in.op == BcOp::ToStr || in.op == BcOp::Concat ||
          in.op == BcOp::SetClassProto)
        return true;
      if (in.op == BcOp::GetProp) {
        const PropIC& pic = jitUse(p)->propICs[in.imm];
        if (pic.mega && pic.propId != propLength)
          return true;
      } else if (in.op == BcOp::SetProp) {
        const PropIC& pic = jitUse(p)->propICs[in.imm];
        if (pic.mega)
          return true;
      }
    }
    return false;
  };
  std::unordered_map<JSProto*, bool> canAlloc;
  bool allDirectNoAlloc = true;
  for (JSProto* p : batch) {
    bool da = directAlloc(p);
    canAlloc[p] = da;
    if (da)
      allDirectNoAlloc = false;
  }
  for (bool chg = true; chg;) {
    chg = false;
    for (JSProto* p : batch) {
      if (canAlloc[p])
        continue;
      const auto& mt = mustThrowMap[p];
      for (u32 pc = 0; pc < (u32)p->code.size(); pc++) {
        if (!mt.empty() && mt[pc])
          continue;
        const BcInst& bi = p->code[pc];
        if (bi.op == BcOp::GetProp || bi.op == BcOp::SetProp) {
          const PropIC& pic = jitUse(p)->propICs[bi.imm];
          for (u8 i = 0; i < pic.count; i++) {
            if (pic.entries[i].kind != PK_GETTER && pic.entries[i].kind != PK_SETTER)
              continue;
            JSVal t = pic.entries[i].cachedVal;
            if (isSafeNoAllocNative(t))
              continue;
            if (isTag(t, TAG_FUNC)) {
              JSProto* cp = asPtr<JSClosure>(t)->proto;
              if (cp) {
                if (JitLower::isConstRetMethod(cp))
                  continue;
                auto it = canAlloc.find(cp);
                if (it != canAlloc.end()) {
                  if (!it->second)
                    continue;
                } else if (cp->jitEntry && !cp->jitCanAlloc) {
                  continue;
                }
              }
            }
            canAlloc[p] = true;
            chg = true;
            break;
          }
          if (canAlloc[p])
            break;
          continue;
        }
        if (bi.op != BcOp::CallVal && bi.op != BcOp::CallMethod && bi.op != BcOp::Construct)
          continue;
        const CallIC& cic = jitUse(p)->callICs[bi.imm];
        if (cic.mega || cic.count == 0) {
          canAlloc[p] = true;
          chg = true;
          break;
        }
        for (u8 i = 0; i < cic.count; i++) {
          JSVal t = cic.targets[i];
          if (isSafeNoAllocNative(t))
            continue;
          if (isTag(t, TAG_FUNC)) {
            JSProto* cp = asPtr<JSClosure>(t)->proto;
            if (cp) {
              if (JitLower::isConstRetMethod(cp))
                continue;
              auto it = canAlloc.find(cp);
              if (it != canAlloc.end()) {
                if (!it->second)
                  continue;
              } else if (cp->jitEntry && !cp->jitCanAlloc) {
                continue;
              }
            }
          }
          canAlloc[p] = true;
          chg = true;
          break;
        }
        if (canAlloc[p])
          break;
      }
    }
  }

  // Compute transitive shape-stability across the batch (for entry-hoisted param / `this` shape guards!)
  auto isSafeShapeNative = [&](JSVal v) -> bool {
    if (v == fromPtr(TAG_FUNC, arrayCtor) || v == fnArrPush || v == fnArrPop || v == fnStrCharCodeAt || v == fnStrCharAt || v == fnStrIndexOf ||
        v == fnStrFromCharCode || v == fnStrSlice ||
        v == fnStrSubstring || v == fnMapGet || v == fnMapSet || v == fnMapHas || v == fnSetHas)
      return true;
    if (isTag(v, TAG_FUNC)) {
      JSClosure* cl = asPtr<JSClosure>(v);
      if (!cl->proto && cl->native)
        return JitLower::classifyMathNat(cl->native, 1) != JitLower::MN_NONE || cl->native == natMathPow;
    }
    return false;
  };
  std::unordered_map<JSProto*, bool> noShapeMut;
  for (JSProto* p : batch) {
    bool ok = !p->hasTry;
    const auto& mt = mustThrowMap[p];
    for (u32 pc = 0; ok && pc < (u32)p->code.size(); pc++) {
      if (!mt.empty() && mt[pc])
        continue;
      const BcInst& in = p->code[pc];
      if (in.op == BcOp::DelProp || in.op == BcOp::DelGlobal || in.op == BcOp::DefAccessor || in.op == BcOp::DefAccessorDyn ||
          in.op == BcOp::CopyProps || in.op == BcOp::SetClassProto || in.op == BcOp::DelElem ||
          in.op == BcOp::CallSpread || in.op == BcOp::CallSuper ||
          in.op == BcOp::ToStr || in.op == BcOp::Concat || in.op == BcOp::DynImport ||
          in.op == BcOp::DirectEval || in.op == BcOp::IterTrack || in.op == BcOp::WithHas) {
        ok = false;
        break;
      }
      if (in.op == BcOp::Construct) {
        const CallIC& cic = jitUse(p)->callICs[in.imm];
        if (cic.mega || cic.count != 1 || cic.targets[0] != fromPtr(TAG_FUNC, arrayCtor)) {
          ok = false;
          break;
        }
      } else if (in.op == BcOp::GetProp) {
        const PropIC& pic = jitUse(p)->propICs[in.imm];
        for (u8 i = 0; i < pic.count; i++)
          if (pic.entries[i].kind == PK_GETTER) {
            ok = false;
            break;
          }
        if (!ok)
          break;
      } else if (in.op == BcOp::SetProp) {
        const PropIC& pic = jitUse(p)->propICs[in.imm];
        bool allOwn = !pic.mega && pic.count > 0;
        for (u8 i = 0; i < pic.count; i++)
          if (pic.entries[i].kind != PK_OWN)
            allOwn = false;
        if (!allOwn) {
          ok = false;
          break;
        }
      } else if (in.op == BcOp::SetElem) {
        u32 ek = p->elemICs[in.imm].kind;
        if (ek > TA_I8 && ek != EK_ARR) {
          ok = false;
          break;
        }
      }
    }
    noShapeMut[p] = ok;
  }
  for (bool chg = true; chg;) {
    chg = false;
    for (JSProto* p : batch) {
      if (!noShapeMut[p])
        continue;
      const auto& mt = mustThrowMap[p];
      for (u32 pc = 0; pc < (u32)p->code.size(); pc++) {
        if (!mt.empty() && mt[pc])
          continue;
        const BcInst& bi = p->code[pc];
        if (bi.op != BcOp::CallVal && bi.op != BcOp::CallMethod && bi.op != BcOp::Construct)
          continue;
        const CallIC& cic = jitUse(p)->callICs[bi.imm];
        if (cic.mega || cic.count == 0) {
          noShapeMut[p] = false;
          chg = true;
          break;
        }
        for (u8 i = 0; i < cic.count; i++) {
          JSVal t = cic.targets[i];
          if (isSafeShapeNative(t))
            continue;
          if (isTag(t, TAG_FUNC)) {
            JSProto* cp = asPtr<JSClosure>(t)->proto;
            if (cp && (JitLower::isConstRetMethod(cp) || (noShapeMut.count(cp) && noShapeMut[cp]) ||
                       (!noShapeMut.count(cp) && cp->jitEntry && cp->jitNoShapeMut)))
              continue;
          }
          noShapeMut[p] = false;
          chg = true;
          break;
        }
        if (!noShapeMut[p])
          break;
      }
    }
  }

  // Compute transitive prototype-stability across the batch (for compilation-time prototype watchpoints!)
  std::unordered_map<JSProto*, bool> noProtoMut;
  for (JSProto* p : batch) {
    bool ok = !p->hasTry && !p->isGen && !p->isAsync && p->evalSites.empty();
    const auto& mt = mustThrowMap[p];
    for (u32 pc = 0; ok && pc < (u32)p->code.size(); pc++) {
      if (!mt.empty() && mt[pc])
        continue;
      const BcInst& in = p->code[pc];
      if (in.op == BcOp::DelProp || in.op == BcOp::DelGlobal || in.op == BcOp::DefAccessor || in.op == BcOp::DefAccessorDyn ||
          in.op == BcOp::CopyProps || in.op == BcOp::SetClassProto || in.op == BcOp::DelElem ||
          in.op == BcOp::CallSpread ||
          in.op == BcOp::ToStr || in.op == BcOp::Concat || in.op == BcOp::DynImport ||
          in.op == BcOp::DirectEval || in.op == BcOp::IterTrack || in.op == BcOp::WithObj || in.op == BcOp::WithHas) {
        ok = false;
        break;
      }
      if (in.op == BcOp::CallSuper) {
        JSClosure* scl = (jitUse(p)->singleClosure && isTag(jitUse(p)->singleClosure->superCtor, TAG_FUNC))
                             ? asPtr<JSClosure>(jitUse(p)->singleClosure->superCtor)
                             : nullptr;
        if (!scl || scl->native || !scl->proto || scl->proto->usesUserNewTarget) {
          ok = false;
          break;
        }
      }
      if (in.op == BcOp::GetProp) {
        const PropIC& pic = jitUse(p)->propICs[in.imm];
        if (pic.mega && pic.propId != propLength) {
          ok = false;
          break;
        }
      } else if (in.op == BcOp::SetProp) {
        const PropIC& pic = jitUse(p)->propICs[in.imm];
        bool allFast = !pic.mega;
        for (u8 i = 0; i < pic.count; i++)
          if ((pic.entries[i].kind != PK_OWN && pic.entries[i].kind != PK_TRANS && pic.entries[i].kind != PK_SETTER) ||
              shapes[pic.entries[i].shapeId].hasSlowSet)
            allFast = false;
        if (!allFast) {
          ok = false;
          break;
        }
      } else if (in.op == BcOp::SetElem) {
        u32 ek = p->elemICs[in.imm].kind;
        if (ek > TA_I8 && ek != EK_ARR) {
          ok = false;
          break;
        }
      }
    }
    noProtoMut[p] = ok;
  }
  // Resolve constant `Fn.call(this, ...)` chains whose slow path is guaranteed to deopt,
  // so ES5 super-constructor/method calls (`Sub.superConstructor.call(this, ...)`) don't poison `noProtoMut`.
  auto resolveConstFnCallProto = [&](JSProto* p, u32 callPc) __attribute__((noinline, cold)) -> JSProto* {
    if (isBaselineTier || isAsyncFastStart || anyFuncOwnCall || fnFnCall == JS_UNDEF ||
        getObjProp(fnProto, propCall) != fnFnCall || p->noSpecDeopt || p->hasTry || p->isGen || p->isAsync ||
        p->hasArguments || p->usesNewTarget || p->hasRest || !p->evalSites.empty() || p->nparams > 8u ||
        p->nlocals > 64u || p->code.size() > 2048u)
      return nullptr;
    const auto& cc = p->code;
    u32 cn = (u32)cc.size();
    if (callPc >= cn || cc[callPc].op != BcOp::CallMethod || cc[callPc].aux < 1u)
      return nullptr;
    u32 argc = cc[callPc].aux;
    std::vector<u8> ldr(cn, 0);
    ldr[0] = 1;
    for (u32 k = 0; k < cn; k++) {
      const BcInst& bi = cc[k];
      if (bi.op == BcOp::Closure || bi.op == BcOp::NewObj || bi.op == BcOp::NewArr || bi.op == BcOp::Construct ||
          bi.op == BcOp::AllocUpval)
        return nullptr;
      if (bi.op == BcOp::Jmp || bi.op == BcOp::JmpFalse || bi.op == BcOp::JmpTrue || bi.op == BcOp::JmpNotNullish) {
        if (bi.imm < cn)
          ldr[bi.imm] = 1;
        if (bi.op != BcOp::Jmp && k + 1 < cn)
          ldr[k + 1] = 1;
      } else if (bi.op == BcOp::Switch) {
        for (u32 t : p->switches[bi.imm].uniqueTargets)
          if (t < cn)
            ldr[t] = 1;
      }
    }
    u32 blkStart = callPc;
    while (blkStart > 0 && !ldr[blkStart])
      blkStart--;
    std::vector<int> prod;
    size_t maxStk = 0;
    for (u32 k = blkStart; k < callPc; k++) {
      const BcInst& bi = cc[k];
      if (bi.op == BcOp::Dup) {
        if (prod.empty())
          return nullptr;
        prod.push_back(prod.back());
      } else if (bi.op == BcOp::Dup2) {
        if (prod.size() < 2)
          return nullptr;
        int a = prod[prod.size() - 2], b = prod.back();
        prod.push_back(a);
        prod.push_back(b);
      } else if (bi.op == BcOp::Swap) {
        if (prod.size() < 2)
          return nullptr;
        std::swap(prod[prod.size() - 1], prod[prod.size() - 2]);
      } else {
        int del = JitLower::stackDelta(p, bi);
        if (del < 0) {
          if (prod.size() < (size_t)(-del))
            return nullptr;
          prod.resize(prod.size() - (size_t)(-del));
        } else if (del > 0) {
          for (int j = 0; j < del; j++)
            prod.push_back((int)k);
        } else if (!prod.empty()) {
          prod.back() = (int)k;
        }
      }
      if (prod.size() > maxStk)
        maxStk = prod.size();
    }
    if (maxStk > 32u || prod.size() < (size_t)argc + 2u)
      return nullptr;
    int propPcI = prod[prod.size() - 1u - argc];
    if (propPcI <= (int)blkStart)
      return nullptr;
    u32 propPc = (u32)propPcI;
    if (cc[propPc].op != BcOp::GetProp)
      return nullptr;
    const PropIC& callPic = p->propICs[cc[propPc].imm];
    if (callPic.mega || callPic.count != 0 || callPic.propId != propCall)
      return nullptr;
    // Verify the exact constFoldVal chain so JitLower is guaranteed to fold vst[baseKeep].constFoldVal.
    u32 k = propPc - 1u;
    while (k > blkStart && (cc[k].op == BcOp::Dup || cc[k].op == BcOp::CheckTdz))
      k--;
    u32 propPcs[4];
    u32 nprops = 0;
    while (cc[k].op == BcOp::GetProp && nprops < 4u) {
      if (p->propICs[cc[k].imm].mega)
        return nullptr;
      propPcs[nprops++] = k;
      if (k <= blkStart)
        return nullptr;
      k--;
      while (k > blkStart && (cc[k].op == BcOp::Dup || cc[k].op == BcOp::CheckTdz))
        k--;
    }
    JSVal v = JS_UNDEF;
    const BcInst& base = cc[k];
    if (base.op == BcOp::LoadGlobal && base.imm < globals.size() && !isGlobalDeleted(base.imm) &&
        base.imm < globalConst.size() && (globalConst[base.imm] == 1 || globalConst[base.imm] == 2) &&
        base.imm < globalMutInFn.size() && !globalMutInFn[base.imm]) {
      v = globals[base.imm];
      if (isTag(v, TAG_FUNC)) {
        JSClosure* gcl = asPtr<JSClosure>(v);
        if (!((gcl->proto && gcl->proto->singleClosure == gcl) || gcl == arrayCtor))
          return nullptr;
      } else if (isTag(v, TAG_OBJ)) {
        if (asPtr<JSObject>(v)->flags & (OBJ_PROXY | OBJ_HAS_ACC | OBJ_DICT))
          return nullptr;
      } else {
        return nullptr;
      }
    } else if (base.op == BcOp::LoadUpval && base.imm < 64 &&
               ((p->constUpvalMask | p->iifeConstUpvalMask) & (1ULL << base.imm))) {
      Upval* ucell = p->constUpval(base.imm);
      if (!ucell || ucell->val == JS_TDZ)
        return nullptr;
      v = ucell->val;
      if (isTag(v, TAG_FUNC)) {
        JSClosure* ucl = asPtr<JSClosure>(v);
        if (!((ucl->proto && ucl->proto->singleClosure == ucl) || ucl == arrayCtor))
          return nullptr;
      } else if (isTag(v, TAG_OBJ)) {
        if (asPtr<JSObject>(v)->flags & (OBJ_PROXY | OBJ_HAS_ACC | OBJ_DICT))
          return nullptr;
      } else {
        return nullptr;
      }
    } else {
      return nullptr;
    }
    for (u32 j = nprops; j-- > 0;) {
      const PropIC& gic = p->propICs[cc[propPcs[j]].imm];
      bool propNotMut = (gic.propId >= propMutInFn.size() || !propMutInFn[gic.propId]);
      bool isFuncConst = isTag(v, TAG_FUNC);
      if (!propNotMut && !isFuncConst)
        return nullptr;
      JSObject* co = isTag(v, TAG_OBJ) ? asPtr<JSObject>(v) : (isFuncConst ? asPtr<JSClosure>(v)->props : nullptr);
      if (!co || (co->flags & (OBJ_PROXY | OBJ_HAS_ACC | OBJ_DICT | OBJ_CONST_TAINTED)))
        return nullptr;
      u32 sl = shapes[co->shapeId].propSlot.find(gic.propId);
      if (sl == SmallU32Map::EMPTY)
        return nullptr;
      JSVal pv = co->slots[sl];
      bool okVal = propNotMut ? (isTag(pv, TAG_OBJ) || isTag(pv, TAG_FUNC))
                              : (isTag(pv, TAG_FUNC) || (gic.propId == propPrototype && isTag(pv, TAG_OBJ)));
      if (!okVal)
        return nullptr;
      v = pv;
    }
    if (!isTag(v, TAG_FUNC))
      return nullptr;
    JSProto* cp = asPtr<JSClosure>(v)->proto;
    if (!cp || cp->isCtor)
      return nullptr;
    return cp;
  };
  auto isNoProtoMutExternal = [&](auto&& self, JSProto* cp, int depth) __attribute__((noinline, cold)) -> bool {
    if (!cp)
      return false;
    if (JitLower::isConstRetMethod(cp))
      return true;
    if (auto it = noProtoMut.find(cp); it != noProtoMut.end())
      return it->second;
    if (cp->jitEntry)
      return cp->jitNoProtoMut;
    if (depth < 0 || cp->isLazy || cp->hasTry || cp->isGen || cp->isAsync || !cp->evalSites.empty() ||
        cp->code.size() > 128u)
      return false;
    for (u32 pc = 0; pc < (u32)cp->code.size(); pc++) {
      const BcInst& in = cp->code[pc];
      if (in.op == BcOp::DelProp || in.op == BcOp::DelGlobal || in.op == BcOp::DefAccessor || in.op == BcOp::DefAccessorDyn ||
          in.op == BcOp::CopyProps || in.op == BcOp::SetClassProto || in.op == BcOp::DelElem || in.op == BcOp::CallSpread ||
          in.op == BcOp::CallSuper || in.op == BcOp::ToStr || in.op == BcOp::Concat || in.op == BcOp::DynImport ||
          in.op == BcOp::DirectEval || in.op == BcOp::IterTrack || in.op == BcOp::WithObj || in.op == BcOp::WithHas)
        return false;
      if (in.op == BcOp::GetProp) {
        const PropIC& pic = cp->propICs[in.imm];
        if (pic.mega && pic.propId != propLength)
          return false;
        for (u8 i = 0; i < pic.count; i++)
          if (pic.entries[i].kind == PK_GETTER) {
            JSVal gv = pic.entries[i].cachedVal;
            JSProto* gp = isTag(gv, TAG_FUNC) ? asPtr<JSClosure>(gv)->proto : nullptr;
            if (!gp || !self(self, gp, depth - 1))
              return false;
          }
      } else if (in.op == BcOp::SetProp) {
        const PropIC& pic = cp->propICs[in.imm];
        if (pic.mega)
          return false;
        for (u8 i = 0; i < pic.count; i++)
          if ((pic.entries[i].kind != PK_OWN && pic.entries[i].kind != PK_TRANS) || shapes[pic.entries[i].shapeId].hasSlowSet)
            return false;
      } else if (in.op == BcOp::SetElem) {
        u32 ek = cp->elemICs[in.imm].kind;
        if (ek > TA_I8 && ek != EK_ARR)
          return false;
      } else if (in.op == BcOp::CallVal || in.op == BcOp::CallMethod || in.op == BcOp::Construct) {
        const CallIC& cic = cp->callICs[in.imm];
        if (cic.mega)
          return false;
        for (u8 i = 0; i < cic.count; i++) {
          JSVal t = cic.targets[i];
          if (isSafeShapeNative(t) || (in.op == BcOp::CallVal && in.aux == 1 && fnParseInt != JS_UNDEF && t == fnParseInt))
            continue;
          if (in.op == BcOp::CallMethod && t == fnFnCall && cic.count == 1) {
            if (JSProto* sub = resolveConstFnCallProto(cp, pc)) {
              if (self(self, sub, depth - 1))
                continue;
            }
          }
          if (isTag(t, TAG_FUNC)) {
            JSProto* sub = asPtr<JSClosure>(t)->proto;
            if (sub && sub != cp && self(self, sub, depth - 1))
              continue;
          }
          return false;
        }
      }
    }
    return true;
  };
  for (bool chg = true; chg;) {
    chg = false;
    for (JSProto* p : batch) {
      if (!noProtoMut[p])
        continue;
      const auto& mt = mustThrowMap[p];
      for (u32 pc = 0; pc < (u32)p->code.size(); pc++) {
        if (!mt.empty() && mt[pc])
          continue;
        const BcInst& bi = p->code[pc];
        if (bi.op == BcOp::CallSuper) {
          JSClosure* scl = (jitUse(p)->singleClosure && isTag(jitUse(p)->singleClosure->superCtor, TAG_FUNC))
                               ? asPtr<JSClosure>(jitUse(p)->singleClosure->superCtor)
                               : nullptr;
          JSProto* cp = scl ? scl->proto : nullptr;
          if (!cp || !isNoProtoMutExternal(isNoProtoMutExternal, cp, 2)) {
            noProtoMut[p] = false;
            chg = true;
            break;
          }
          continue;
        }
        if (bi.op == BcOp::GetProp || bi.op == BcOp::SetProp) {
          const PropIC& pic = jitUse(p)->propICs[bi.imm];
          for (u8 i = 0; i < pic.count; i++) {
            if (pic.entries[i].kind != PK_GETTER && pic.entries[i].kind != PK_SETTER)
              continue;
            JSVal t = pic.entries[i].cachedVal;
            JSProto* cp = isTag(t, TAG_FUNC) ? asPtr<JSClosure>(t)->proto : nullptr;
            if (!cp || !isNoProtoMutExternal(isNoProtoMutExternal, cp, 2)) {
              noProtoMut[p] = false;
              chg = true;
              break;
            }
          }
          if (!noProtoMut[p])
            break;
          continue;
        }
        if (bi.op != BcOp::CallVal && bi.op != BcOp::CallMethod && bi.op != BcOp::Construct)
          continue;
        const CallIC& cic = jitUse(p)->callICs[bi.imm];
        if (cic.mega) {
          noProtoMut[p] = false;
          chg = true;
          break;
        }
        if (cic.count == 0)
          continue;
        for (u8 i = 0; i < cic.count; i++) {
          JSVal t = cic.targets[i];
          if (isSafeShapeNative(t) || (bi.op == BcOp::CallVal && bi.aux == 1 && fnParseInt != JS_UNDEF && t == fnParseInt))
            continue;
          if (bi.op == BcOp::CallMethod && t == fnFnCall && cic.count == 1) {
            if (JSProto* cp = resolveConstFnCallProto(p, pc)) {
              if (isNoProtoMutExternal(isNoProtoMutExternal, cp, 2))
                continue;
            }
          }
          if (isTag(t, TAG_FUNC)) {
            JSProto* cp = asPtr<JSClosure>(t)->proto;
            if (cp && isNoProtoMutExternal(isNoProtoMutExternal, cp, 2))
              continue;
          }
          noProtoMut[p] = false;
          chg = true;
          break;
        }
        if (!noProtoMut[p])
          break;
      }
    }
  }
  bool batchAllNoProtoMut = !batch.empty();
  for (JSProto* p : batch)
    if (!noProtoMut[p]) {
      batchAllNoProtoMut = false;
      break;
    }
  if (isGenRoot)
    root->jitGenTried = true;
  else if (osrPc == UINT32_MAX)
    root->jitTried = true;
  auto Mptr = std::make_unique<IRModule>();
  IRModule& M = *Mptr;
  vmInitModule(M, T);
  M.keepPlaces = true;
  Vec<JitSym> syms;
  vmRegLegalizeHelpers(M, syms, T);
  std::deque<std::string> symNames;

  // Mark any globals written by JIT functions in this batch BEFORE regExt so any resulting
  // invalidateAllJit() runs before extJitSyms snapshots callee jitEntry/jitFast pointers.
  for (JSProto* p : batch) {
    for (const BcInst& bi : p->code) {
      if (bi.op == BcOp::StoreGlobal) {
        if (p->id == 0 && bi.imm < globalConst.size() && globalConst[bi.imm] == 1)
          continue;
        if (bi.imm < globalJitMut.size())
          globalJitMut[bi.imm] = 1;
        if (bi.imm < globalFolded.size() && globalFolded[bi.imm])
          markGlobalConstMut(bi.imm);
      }
    }
  }

  // Register external already-JITed callees outside the batch (using direct register jitFast when available)
  auto regExt = [&](JSVal v) {
    if (!isTag(v, TAG_FUNC))
      return;
    JSProto* cp = asPtr<JSClosure>(v)->proto;
    if (!cp || !cp->jitEntry || inBatch.count(cp) || extJitSyms.count(cp) || isOtherScope(asPtr<JSClosure>(v), root->callScope))
      return;
    bool useFast = (!cp->hasTry && cp->jitFast && cp->jitFastFixed);
    symNames.push_back((useFast ? "js_pf_" : "js_pe_") + std::to_string(cp->id));
    const char* sn = symNames.back().c_str();
    if (useFast) {
      syms.push(JitSym{sn, cp->jitFast});
      IRFunc* ef = vmAddIRFunc(M, sn, kVmValTy, {IT_W, IT_W, kVmValTy}, false);
      for (u32 k = 0; k < cp->nparams; k++)
        ef->paramTy.push(kVmValTy);
      ef->nparams = ef->paramTy.n;
      extJitSyms[cp] = ef->index;
    } else {
      syms.push(JitSym{sn, (void*)cp->jitEntry});
      extJitSyms[cp] = vmAddIRFunc(M, sn, kVmValTy, {IT_W, IT_W, kVmValTy, IT_W, IT_W}, false)->index;
    }
  };
  for (JSProto* cur : batch) {
    for (const CallIC& cic : jitUse(cur)->callICs)
      if (!cic.mega)
        for (u8 i = 0; i < cic.count; i++) {
          regExt(cic.targets[i]);
          if (isTag(cic.targets[i], TAG_FUNC)) {
            JSClosure* ccl = asPtr<JSClosure>(cic.targets[i]);
            if (ccl->props && ccl->proto && ccl->proto->forwardCtorPropId != UINT32_MAX) {
              regExt(peekProp(ccl->props, ccl->proto->forwardCtorPropId));
              if (!ccl->proto->forwardCtorStatic) {
                JSVal pv = peekProp(ccl->props, propPrototype);
                if (isTag(pv, TAG_OBJ))
                  regExt(peekProp(asPtr<JSObject>(pv), ccl->proto->forwardCtorPropId));
              }
            }
          }
        }
    for (const PropIC& pic : jitUse(cur)->propICs)
      if (!pic.mega || pic.fullGetter())
        for (u8 i = 0; i < pic.count; i++)
          if (pic.entries[i].kind == PK_PROTO || pic.entries[i].kind == PK_GETTER || pic.entries[i].kind == PK_SETTER)
            regExt(pic.entries[i].cachedVal);
    if (jitUse(cur)->singleClosure && isTag(jitUse(cur)->singleClosure->superCtor, TAG_FUNC))
      regExt(jitUse(cur)->singleClosure->superCtor);
    if (cur->evalSites.empty()) {
      for (u32 pc = 0; pc < (u32)cur->code.size(); pc++) {
        const BcInst& bi = cur->code[pc];
        if (bi.op == BcOp::LoadGlobal) {
          u32 gid = bi.imm;
          if (!isGlobalDeleted(gid) && gid < globals.size() && gid < globalConst.size() &&
              (globalConst[gid] == 1 || globalConst[gid] == 2) &&
              gid < globalMutInFn.size() && !globalMutInFn[gid] && isTag(globals[gid], TAG_FUNC))
            regExt(globals[gid]);
        } else if (bi.op == BcOp::GetProp && pc > 0) {
          const PropIC& pic = jitUse(cur)->propICs[bi.imm];
          if (pic.propId == propCall)
            regExt(traceConstPropChain(cur, pc, false));
          else if (!pic.mega && (pic.count == 0 || (pic.count == 1 && pic.entries[0].kind == PK_FUNC_OWN)))
            regExt(traceConstPropChain(cur, pc, true));
        }
      }
    }
    for (u32 pc = 0; pc + 1 < (u32)cur->code.size(); pc++) {
      if (cur->code[pc].op == BcOp::Closure &&
          (cur->code[pc + 1].op == BcOp::CallMethod || cur->code[pc + 1].op == BcOp::CallVal)) {
        JSProto* sp = cur->subProtos[cur->code[pc].imm];
        if (sp && sp->jitEntry && !inBatch.count(sp) && !extJitSyms.count(sp)) {
          bool useFast = (!sp->hasTry && sp->jitFast && sp->jitFastFixed);
          symNames.push_back((useFast ? "js_pf_" : "js_pe_") + std::to_string(sp->id));
          const char* sn = symNames.back().c_str();
          if (useFast) {
            syms.push(JitSym{sn, sp->jitFast});
            IRFunc* ef = vmAddIRFunc(M, sn, kVmValTy, {IT_W, IT_W, kVmValTy}, false);
            for (u32 k = 0; k < sp->nparams; k++)
              ef->paramTy.push(kVmValTy);
            ef->nparams = ef->paramTy.n;
            extJitSyms[sp] = ef->index;
          } else {
            syms.push(JitSym{sn, (void*)sp->jitEntry});
            extJitSyms[sp] = vmAddIRFunc(M, sn, kVmValTy, {IT_W, IT_W, kVmValTy, IT_W, IT_W}, false)->index;
          }
        }
      }
    }
  }
  const bool emitDeadline = execDeadlineMs > 0.0 || hostLimitsTime;
  const bool tightDeadline = execDeadlineMs > 0.0 && (execDeadlineMs - vmNowMs() < 500.0);
  if (!emitDeadline)
    hasNoDeadlineJit = true;

  // Create internal pure-numeric helpers (for unboxed loop calls like spectralnorm A(i, j))
  std::unordered_map<JSProto*, u32> numFuncs;
  for (size_t i = 0; i < batch.size(); i++) {
    JSProto* p = batch[i];
    if (JitLower::isPureNumeric(p)) {
      IRFunc* nf = vmAddIRFunc(M, ("js_num_" + std::to_string(i)).c_str(), IT_F64, {}, false);
      for (u32 k = 0; k < p->nparams; k++)
        nf->paramTy.push(IT_F64);
      nf->nparams = nf->paramTy.n;
      if (T.cc == CC_SYSV_X64 || T.cc == CC_AAPCS64)
        nf->abi.cc = CC_JIT;
      if (p->code.size() <= 32)
        nf->inlineHint = true;
      numFuncs[p] = nf->index;
    }
  }

  // Skip lowering non-OSR root entry for __main__ (never called again), large one-shot OSR drivers,
  // or first-call multi-loop OSR drivers whose later loops still have unexecuted CallICs.
  bool skipNonOsrRoot = (osrPc != UINT32_MAX) && (root->id == 0 || root->jitEntry != nullptr || (!isBaselineTier && !isAsyncFastStart && root->code.size() > 512));
  if (!skipNonOsrRoot && osrPc != UINT32_MAX && !isBaselineTier && !isAsyncFastStart && root->nparams > 0 && !hasAnyBigInt) {
    const auto& rc = root->code;
    for (u32 pc = 0; pc + 3 < (u32)rc.size() && pc < 32u; pc++) {
      if (rc[pc + 2].op == BcOp::BinOp && rc[pc + 2].imm == B_OR &&
          rc[pc + 3].op == BcOp::StoreLocal && rc[pc + 3].imm < root->nparams &&
          ((rc[pc].op == BcOp::LoadLocal && rc[pc].imm == rc[pc + 3].imm && rc[pc + 1].op == BcOp::PushNum && root->nums[rc[pc + 1].imm] == 0.0) ||
           (rc[pc + 1].op == BcOp::LoadLocal && rc[pc + 1].imm == rc[pc + 3].imm && rc[pc].op == BcOp::PushNum && root->nums[rc[pc].imm] == 0.0))) {
        skipNonOsrRoot = true;
        break;
      }
      if (rc[pc].op == BcOp::Jmp || rc[pc].op == BcOp::JmpFalse || rc[pc].op == BcOp::JmpTrue || rc[pc].op == BcOp::Ret)
        break;
    }
  }
  if (!skipNonOsrRoot && osrPc != UINT32_MAX && root->callCount <= 1 && !noShapeMut[root] && root->loops.size() >= 2) {
    bool hasColdCall = false;
    const auto& rmt = mustThrowMap[root];
    for (u32 pc = osrPc; pc < (u32)root->code.size(); pc++) {
      if (!rmt.empty() && rmt[pc])
        continue;
      const BcInst& bi = root->code[pc];
      if (bi.op == BcOp::CallVal || bi.op == BcOp::CallMethod || bi.op == BcOp::Construct) {
        const CallIC& cic = jitUse(root)->callICs[bi.imm];
        if (!cic.mega && cic.count == 0) {
          hasColdCall = true;
          break;
        }
      }
    }
    if (hasColdCall)
      skipNonOsrRoot = true;
  }
  bool rootSelfCalls = false;
  if (skipNonOsrRoot && root->id > 0) {
    for (const CallIC& cic : jitUse(root)->callICs)
      for (u8 k = 0; k < cic.count; k++)
        if (isTag(cic.targets[k], TAG_FUNC) && asPtr<JSClosure>(cic.targets[k])->proto == root)
          rootSelfCalls = true;
    if (rootSelfCalls)
      skipNonOsrRoot = false;
  }

  // Compute which batch functions need a C-stack watermark check: only those in a call-graph cycle
  // or making a direct JIT call to an external batch (runtime slow paths already call checkStack()).
  std::unordered_map<JSProto*, size_t> batchIdx;
  for (size_t i = 0; i < batch.size(); i++)
    batchIdx[batch[i]] = i;
  std::vector<std::vector<size_t>> cgAdj(batch.size());
  std::vector<bool> hasExtCall(batch.size(), false);
  for (size_t i = 0; i < batch.size(); i++) {
    JSProto* cur = batch[i];
    auto noteEdge = [&](JSVal v) {
      if (!isTag(v, TAG_FUNC))
        return;
      JSProto* tp = asPtr<JSClosure>(v)->proto;
      if (!tp)
        return;
      if (auto it = batchIdx.find(tp); it != batchIdx.end())
        cgAdj[i].push_back(it->second);
      else if (extJitSyms.count(tp))
        hasExtCall[i] = true;
    };
    for (const CallIC& cic : jitUse(cur)->callICs)
      if (!cic.mega)
        for (u8 k = 0; k < cic.count; k++)
          noteEdge(cic.targets[k]);
    for (const PropIC& pic : jitUse(cur)->propICs)
      if (!pic.mega || pic.fullGetter())
        for (u8 k = 0; k < pic.count; k++)
          if (pic.entries[k].kind == PK_PROTO || pic.entries[k].kind == PK_GETTER || pic.entries[k].kind == PK_SETTER)
            noteEdge(pic.entries[k].cachedVal);
    if (jitUse(cur)->singleClosure && isTag(jitUse(cur)->singleClosure->superCtor, TAG_FUNC))
      noteEdge(jitUse(cur)->singleClosure->superCtor);
  }
  std::vector<bool> needsStackChk(batch.size(), false);
  for (size_t i = 0; i < batch.size(); i++) {
    if (hasExtCall[i]) {
      needsStackChk[i] = true;
      continue;
    }
    std::vector<bool> vis(batch.size(), false);
    std::vector<size_t> stk = cgAdj[i];
    while (!stk.empty()) {
      size_t u = stk.back();
      stk.pop_back();
      if (u == i) {
        needsStackChk[i] = true;
        break;
      }
      if (!vis[u]) {
        vis[u] = true;
        for (size_t v : cgAdj[u])
          stk.push_back(v);
      }
    }
  }

  // Declare batch IRFuncs (unify normal + OSR entry into ONE IRFunc when !skipNonOsrRoot!)
  bool unifiedRootOsr = (osrPc != UINT32_MAX && !skipNonOsrRoot && !root->hasTry && !root->hasArguments && !root->hasRest);
  u32 genRootFnIdx = UINT32_MAX;
  std::unordered_map<JSProto*, BatchEntry> batchMap;
  for (size_t i = 0; i < batch.size(); i++) {
    JSProto* p = batch[i];
    if (i == 0 && isGenRoot) {
      IRFunc* gf = vmAddIRFunc(M, "js_gen_0", kVmValTy, {IT_W, IT_W, kVmValTy, IT_W, IT_W, kVmValTy}, true);
      genRootFnIdx = gf->index;
      batchMap[p] = {p, UINT32_MAX, false, canAlloc[p], false, needsStackChk[i]};
      continue;
    }
    if (i == 0 && skipNonOsrRoot) {
      batchMap[p] = {p, UINT32_MAX, false, canAlloc[p], false, needsStackChk[i]};
      continue;
    }
    bool uosr = (i == 0 && unifiedRootOsr);
    bool fixed = !p->hasTry && !p->hasRest && !p->hasArguments && p->nparams <= 10;
    if (fixed) {
      bool wantExport = !uosr && p->id > 0 &&
                        (i == 0 || (!icRecompile && ((p->hasLoops && (!p->jitEntry || p->jitTier < 2)) ||
                                                     (!p->jitEntry && p->code.size() >= 48u))));
      IRFunc* gf = vmAddIRFunc(M, ("js_f_" + std::to_string(i)).c_str(), kVmValTy, {IT_W, IT_W, kVmValTy}, wantExport);
      for (u32 k = 0; k < p->nparams; k++)
        gf->paramTy.push(kVmValTy);
      bool selfRec = false, hasPolyCall = false, singleLiveMono = false;
      u32 liveCallICs = 0;
      for (const CallIC& cic : jitUse(p)->callICs) {
        if (cic.mega || cic.count >= 3)
          hasPolyCall = true;
        if (cic.mega || cic.count > 0) {
          liveCallICs++;
          singleLiveMono = (liveCallICs == 1u && !cic.mega && cic.count <= 1u);
        }
        for (u8 k = 0; k < cic.count; k++)
          if (isTag(cic.targets[k], TAG_FUNC) && asPtr<JSClosure>(cic.targets[k])->proto == p)
            selfRec = true;
      }
      if (uosr) {
        gf->paramTy.push(IT_W);
        gf->noinline = true;
      } else if (i > 0 && polyTrialProtos.count(p) && !p->hasLoops && !selfRec) {
        gf->inlineHint = true;
        if (batch.size() > 8u)
          gf->softInline = true;
      } else if (i > 0 && !p->hasLoops && !selfRec && !hasPolyCall &&
                 ((p->code.size() <= 44u && liveCallICs == 0u) ||
                  (p->code.size() <= 32u && liveCallICs == 1u && singleLiveMono) ||
                  (!canAlloc[p] && p->code.size() <= 32u && liveCallICs <= 2u))) {
        gf->inlineHint = true;
      } else if (i > 0 && p->code.size() <= 140u && !selfRec && liveCallICs == 0u) {
        gf->inlineHint = true;
        if (batch.size() > 8u && p->code.size() <= 112u)
          gf->softInline = true;
      } else if (i > 0 && !p->hasLoops && p->code.size() <= (batch.size() <= 24 ? 80u : 48u) &&
                 !(batch.size() > 24 && hasPolyCall)) {
        gf->softInline = true;
        if (!selfRec && (batch.size() <= 24 ? p->code.size() <= 72u : (p->code.size() <= 28u && jitUse(p)->callICs.size() <= 2u)))
          gf->inlineHint = true;
      }
      gf->nparams = gf->paramTy.n;
      batchMap[p] = {p, gf->index, true, canAlloc[p], uosr, needsStackChk[i]};
    } else if (uosr) {
      IRFunc* gf = vmAddIRFunc(M, ("js_f_" + std::to_string(i)).c_str(), kVmValTy, {IT_W, IT_W, kVmValTy, IT_W, IT_W, IT_W}, false);
      gf->noinline = true;
      batchMap[p] = {p, gf->index, false, canAlloc[p], true, needsStackChk[i]};
    } else {
      IRFunc* gf = vmAddIRFunc(M, ("js_e_" + std::to_string(i)).c_str(), kVmValTy, {IT_W, IT_W, kVmValTy, IT_W, IT_W}, true);
      if (p->hasTry)
        gf->noinline = true;
      else if (i > 0 && p->elideArgsLocal != UINT32_MAX && !p->hasRest && p->code.size() <= 64u && !isSelfRec(p))
        gf->inlineHint = true;
      batchMap[p] = {p, gf->index, false, canAlloc[p], false, needsStackChk[i]};
    }
  }

  // Per-function sound compilation-time prototype watchpoints (no whole-batch poisoning):
  // isolate looped noProtoMut subgraphs reachable from !noProtoMut callers via noinline + one entry protoEpoch check.
  std::unordered_map<JSProto*, bool> canElideProtoWatch;
  std::unordered_map<JSProto*, bool> needEntryProtoGuard;
  if (!batchAllNoProtoMut) {
    std::vector<u8> mutReach(batch.size(), 0);
    std::vector<size_t> q;
    for (size_t i = 0; i < batch.size(); i++) {
      if (!noProtoMut[batch[i]]) {
        mutReach[i] = 1;
        q.push_back(i);
      }
    }
    for (size_t qi = 0; qi < q.size(); qi++) {
      size_t u = q[qi];
      for (size_t v : cgAdj[u]) {
        if (mutReach[v] || needEntryProtoGuard.count(batch[v]))
          continue;
        JSProto* pv = batch[v];
        const BatchEntry& be = batchMap[pv];
        if (noProtoMut[pv] && pv->hasLoops && be.fixedArity && be.fastIdx != UINT32_MAX &&
            !be.hasOsrParam && !pv->hasTry && !pv->hasArguments && !pv->usesNewTarget && !pv->hasRest &&
            pv->evalSites.empty() && !pv->isGen && (v > 0 || osrPc == UINT32_MAX)) {
          M.funcs[be.fastIdx]->noinline = true;
          needEntryProtoGuard[pv] = true;
          continue;
        }
        mutReach[v] = 1;
        q.push_back(v);
      }
    }
    for (size_t i = 0; i < batch.size(); i++)
      if (noProtoMut[batch[i]] && !mutReach[i])
        canElideProtoWatch[batch[i]] = true;
  }

  JitLower jl(*this, M, T, syms, batchMap, numFuncs, extJitSyms, noShapeMut, batchAllNoProtoMut,
              &canElideProtoWatch, &needEntryProtoGuard);
  jl.emitDeadline = emitDeadline;
  jl.callScope = root->callScope;
  bool tinyLeafDirectT2 = isBaselineTier && osrPc == UINT32_MAX && !root->hasLoops &&
                          root->code.size() <= (protos.size() >= 600u ? 16u : 28u) && jitUse(root)->callICs.empty() &&
                          jitUse(root)->propICs.size() <= (protos.size() >= 600u ? 3u : 5u) && root->elemICs.size() <= 1u;
  bool mayBeTier2 = !isBaselineTier && !isAsyncFastStart && !isGenRoot && !isDecisionTree && !dumpIr && !verifyIr &&
                    asyncJit.enabled && (osrPc == UINT32_MAX || unifiedRootOsr) && protos.size() >= 480u &&
                    ((asyncOnly && (asyncTier == 1 || asyncTier == 2) && (!icRecompile || root->jitTier <= 2)) || isFastO2Suite ||
                     (!asyncOnly && osrPc != UINT32_MAX && protos.size() >= 600u));

  for (auto& [p, idx] : numFuncs)
    JitLower::emitPureNumeric(p, M.funcs[idx]);

  auto shouldExport = [&](size_t i, JSProto* p, const BatchEntry& be, bool genF) -> bool {
    return !genF && p->id > 0 &&
           (i == 0 || (!icRecompile && (!be.fixedArity || (p->hasLoops && (!p->jitEntry || p->jitTier < 2)) ||
                                        (!p->jitEntry && !be.hasOsrParam && p->code.size() >= 48u) ||
                                        ((!p->jitEntry || (asyncOnly && p->jitTier <= 1)) && !be.hasOsrParam && batch.size() <= 3 && !p->upvalDescs.empty()))));
  };
  std::vector<std::tuple<JSProto*, std::string, std::string, bool>> entries;
  const auto giveUp = [&] {
    curWatchProto = nullptr;
    if (batch.size() > 1) {
      root->jitAlone = true;
      return jitCompileBatch(root, osrPc, asyncOnly, asyncTier, icRecompile, nonBlocking);
    }
    root->jitTooLarge = root->jitTried = root->jitGenTried = true;
    return false;
  };
  const auto again = [&] {
    curWatchProto = nullptr;
    jl.lostShapes->noHoistObj = true;
    return jitCompileBatch(root, osrPc, asyncOnly, asyncTier, icRecompile, nonBlocking);
  };
  std::vector<JSProto*> holds;
  const auto makeCode = [&] {
    auto code = std::make_shared<JitCode>();
    code->uses = jitUseLog.protos;
    code->holds = std::move(holds);
    code->made.push_back({root, root->jitProtoEpoch});
    for (const auto& e : entries)
      if (std::get<0>(e) != root)
        code->made.push_back({std::get<0>(e), std::get<0>(e)->jitProtoEpoch});
    code->lowered = std::move(jl.places);
    code->genLoops = root->genLoops;
    return code;
  };
  bool emittedAnyT2Counter = false;
  // Lower callees before root so IR-proven flags (e.g. noArrHdrMut) are visible to callers in the same batch.
  for (size_t i = batch.size(); i-- > 0;) {
    JSProto* p = batch[i];
    const BatchEntry& be = batchMap[p];
    bool genF = (i == 0 && isGenRoot);
    u32 fnIdx = genF ? genRootFnIdx : be.fastIdx;
    if (fnIdx == UINT32_MAX)
      continue;
    bool willExport = shouldExport(i, p, be, genF);
    bool wantT2 = mayBeTier2 && willExport && !p->jitTier3Tried && (!be.hasOsrParam || unifiedRootOsr) &&
                  (p->hasLoops || p->code.size() >= 20u || !jitUse(p)->callICs.empty());
    jl.emitTierCounter = tinyLeafDirectT2 ? 0u : ((isBaselineTier || isAsyncFastStart) ? 1u : (wantT2 ? 2u : 0u));
    if (jl.emitTierCounter == 2u)
      emittedAnyT2Counter = true;
    curWatchProto = p;
    jl.lowerFunc(p, M.funcs[fnIdx], be.fixedArity, be.canAlloc, be.hasOsrParam ? osrPc : UINT32_MAX, be.hasOsrParam, nullptr, genF, be.needsStackCheck);
    if (jl.tooLarge)
      return giveUp();
    if (jl.lostShapes)
      return again();
    jl.irDone += M.funcs[fnIdx]->nextId;
  }
  curWatchProto = nullptr;
  for (size_t i = 0; i < batch.size(); i++) {
    JSProto* p = batch[i];
    const BatchEntry& be = batchMap[p];
    bool genF = (i == 0 && isGenRoot);
    u32 fnIdx = genF ? genRootFnIdx : be.fastIdx;
    if (fnIdx == UINT32_MAX)
      continue;
    if (shouldExport(i, p, be, genF)) {
      std::string en = "js_e_" + std::to_string(i);
      std::string fnName = (be.fixedArity && !be.hasOsrParam && M.funcs[be.fastIdx]->exported) ? ("js_f_" + std::to_string(i)) : "";
      if (be.fixedArity)
        JitLower::emitFixedWrapper(vmAddIRFunc(M, en.c_str(), kVmValTy, {IT_W, IT_W, kVmValTy, IT_W, IT_W}, true), p, be.fastIdx, be.hasOsrParam);
      else if (be.hasOsrParam) {
        IRFunc* wf = vmAddIRFunc(M, en.c_str(), kVmValTy, {IT_W, IT_W, kVmValTy, IT_W, IT_W}, true);
        Block* wb = wf->newBlock(nullptr);
        std::vector<Inst*> wa;
        for (u32 k = 0; k < 5; k++) {
          Inst* a = wf->emitEnd(wb, Op::Arg, k == 2 ? kVmValTy : IT_W);
          a->imm = k;
          wa.push_back(a);
        }
        wa.push_back(JitLower::kW(wf, wb, 0));
        Inst* c = wf->emitEnd(wb, Op::Call, kVmValTy);
        c->imm = be.fastIdx;
        for (Inst* a : wa)
          addArg(c, a);
        wf->emitEnd(wb, Op::Ret, IT_VOID, IRFunc::zeroLoc, c);
      }
      entries.push_back({p, en, fnName, be.canAlloc});
    }
  }
  std::string osrName;
  if (osrPc != UINT32_MAX) {
    osrName = "js_osr_" + std::to_string(osrPc);
    IRFunc* osrF = vmAddIRFunc(M, osrName.c_str(), kVmValTy, {IT_W, IT_W, kVmValTy, IT_W}, true);
    if (unifiedRootOsr)
      JitLower::emitOsrWrapper(osrF, root, batchMap[root].fastIdx, batchMap[root].fixedArity);
    else {
      curWatchProto = root;
      jl.lowerFunc(root, osrF, false, batchMap[root].canAlloc, osrPc);
      curWatchProto = nullptr;
      if (jl.tooLarge)
        return giveUp();
      if (jl.lostShapes)
        return again();
      jl.irDone += osrF->nextId;
    }
  }
  for (size_t si = 0; si < jl.pendingHoSpecs.size(); si++) {
    auto sp = jl.pendingHoSpecs[si];
    JitLower::SpecCbCtx sctx{sp.cbParam, sp.cbProto};
    curWatchProto = sp.method;
    jl.lowerFunc(sp.method, sp.irFunc, true, sp.canAlloc, UINT32_MAX, false, nullptr, false, true, &sctx);
    curWatchProto = nullptr;
    if (jl.tooLarge)
      return giveUp();
    if (jl.lostShapes)
      return again();
    jl.irDone += sp.irFunc->nextId;
  }
  if (jl.foldAgain)
    return jitCompileBatch(root, osrPc, asyncOnly, asyncTier, icRecompile, nonBlocking);
  jitIrMost = std::max(jitIrMost, jl.irDone);
  // Who has to go when one of the batch does: the root, and each function that has a call of it in its own code.
  // Read from the code before calls are inlined, not from the ICs: super() has none.
  for (size_t bi = 1; bi < batch.size(); bi++)
    addDepProto(batch[bi]->batchCallers, root);
  std::vector<JSProto*> irOwner(M.funcs.n, nullptr);
  for (JSProto* p : batch)
    if (u32 fi = batchMap[p].fastIdx; fi != UINT32_MAX)
      irOwner[fi] = p;
  for (const auto& [p, fi] : numFuncs)
    irOwner[fi] = p;
  for (const auto& sp : jl.pendingHoSpecs)
    irOwner[sp.irFunc->index] = sp.method;
  for (u32 fi = 0; fi < M.funcs.n; fi++)
    if (JSProto* caller = irOwner[fi])
      for (const Block* b : M.funcs[fi]->blocks)
        for (const Inst* in : b->insts)
          if (in->op == Op::Call && (u64)in->imm < irOwner.size() && irOwner[in->imm] && irOwner[in->imm] != caller)
            addDepProto(irOwner[in->imm]->batchCallers, caller);

  for (IRFunc* f : M.funcs)
    JitLower::cleanNaNs(f);
  if (verifyIr)
    JitLower::verifyIrTypes(M);

  for (const auto& e : extJitSyms)
    holds.push_back(e.first);
  for (const auto& e : numFuncs)
    holds.push_back(e.first);
  for (const IRFunc* f : M.funcs)
    for (const Block* b : f->blocks)
      for (const Inst* in : b->insts)
        if (in->op == Op::Const && in->ty != IT_F64)
          if (JSProto* p = protoAt((uintptr_t)in->imm))
            holds.push_back(p);
  std::sort(holds.begin(), holds.end());
  holds.erase(std::unique(holds.begin(), holds.end()), holds.end());

  CompileOptions opt;
  u32 totalBlocks = 0, maxFuncBlocks = 0;
  for (u32 i = 0; i < M.funcs.n; i++) {
    u32 nb = M.funcs[i]->blocks.n;
    totalBlocks += nb;
    if (nb > maxFuncBlocks)
      maxFuncBlocks = nb;
  }
  // Three-tier JIT optimization: compact batches (including float-unboxed loops like benchSor
  // that need loop scalar replacement) get -O2; medium unboxed-loop batches get -O2 -Os;
  // large non-unboxed call graphs get -O2 -Os with unroll/vec/SLP disabled; huge batches use -O1.
  bool anyLoops = false;
  for (JSProto* p : batch)
    if (p->hasLoops)
      anyLoops = true;
  bool isNumericLoopBatch = !isDecisionTree && anyLoops && batch.size() <= 6 &&
                            root->hasLoops && !root->elemICs.empty() && jitUse(root)->callICs.size() <= 10u &&
                            totalBlocks <= 750u && maxFuncBlocks <= 560u;
  bool allNoAllocBatch = true;
  for (auto& [p, en, fnName, pAlloc] : entries)
    if (pAlloc)
      allNoAllocBatch = false;
  bool hasNoAllocLoop = false;
  for (JSProto* p : batch)
    if (p->hasLoops && !canAlloc[p])
      hasNoAllocLoop = true;
  bool isDispatchBatch = false;
  bool fullNoAllocLoop = !isDecisionTree && allDirectNoAlloc && anyLoops && batch.size() >= 2 &&
                         totalBlocks <= 950u && maxFuncBlocks <= 160u;
  if (isDecisionTree) {
    if (totalBlocks <= 1200u && maxFuncBlocks <= 1200u) {
      opt.optLevel = 2;
      opt.optSize = 1;
      opt.jitFast = true;
      opt.unroll = 0;
      opt.noSlp = true;
      opt.noLoopVec = true;
    } else {
      opt.optLevel = 1;
      opt.optSize = 0;
    }
  } else if (fullNoAllocLoop && !jl.usedSpmdLoop && !jl.usedVec2ObjLoop) {
    opt.optLevel = 2;
    opt.optSize = 0;
    opt.jitFast = false;
    opt.unroll = 0;
    opt.noSlp = true;
    opt.noLoopVec = true;
  } else if (jl.usedSpmdLoop || jl.usedVec2ObjLoop || (jl.usedUnboxedLoop && !jl.usedFloatUnboxedLoop && maxFuncBlocks >= 60u)) {
    bool fastIntArr = !jl.intArrFast.empty() && totalBlocks <= 900u && maxFuncBlocks <= 550u;
    opt.optLevel = 2;
    opt.optSize = fastIntArr ? 0 : 1;
    opt.unroll = 0;
    opt.noSlp = true;
    opt.noLoopVec = true;
    if (jl.usedSpmdLoop)
      opt.jitFast = true;
  } else if (totalBlocks <= (jl.usedFloatUnboxedLoop ? 124u : (jl.usedUnboxedLoop ? 80u : ((allNoAllocBatch && batch.size() <= 4) ? 180u : 120u)))) {
    opt.optLevel = 2;
    opt.optSize = 0;
    if ((jl.usedUnboxedLoop || jl.usedFloatUnboxedLoop) && maxFuncBlocks >= 60u) {
      opt.unroll = 0;
      opt.noSlp = true;
      opt.noLoopVec = true;
    } else if (jl.usedObjArrayLoop && !jl.usedFloatUnboxedLoop) {
      opt.noLoopVec = true;
    }
    if (!anyLoops)
      opt.jitFast = true;
  } else if (isNumericLoopBatch) {
    opt.optLevel = 2;
    opt.optSize = totalBlocks <= 450u ? 0 : 1;
    opt.unroll = 0;
    opt.noSlp = true;
    opt.noLoopVec = true;
    opt.jitFast = false;
  } else if (totalBlocks <= (jl.usedUnboxedLoop ? 400u : 1000u) && maxFuncBlocks <= (isSelfRec(root) ? 360u : 260u)) {
    opt.optLevel = 2;
    isDispatchBatch = !jl.usedUnboxedLoop && !jl.usedFloatUnboxedLoop && !jl.usedSpmdLoop && !jl.usedVec2ObjLoop;
    bool fullOopLoop = !tightDeadline && isDispatchBatch && anyLoops &&
                       (totalBlocks <= 480u || (osrPc == UINT32_MAX && protos.size() < 480u && hasNoAllocLoop && totalBlocks <= 1000u)) &&
                       maxFuncBlocks <= (protos.size() < 480u ? 200u : 145u);
    bool o2NoAllocLoop = !tightDeadline && isDispatchBatch && anyLoops &&
                         ((allNoAllocBatch && maxFuncBlocks <= 160u) ||
                          (hasNoAllocLoop && totalBlocks <= 1000u && maxFuncBlocks <= 185u));
    opt.optSize = fullOopLoop
                      ? 0
                      : ((isDispatchBatch && totalBlocks > 300u && !o2NoAllocLoop)
                             ? 2
                             : ((isDispatchBatch && totalBlocks <= 260u && maxFuncBlocks <= 140u) ? 0 : 1));
    opt.jitFast = !fullOopLoop && isDispatchBatch && totalBlocks > 120u && !o2NoAllocLoop;
    if (!jl.usedUnboxedLoop && !jl.usedFloatUnboxedLoop)
      opt.unroll = 0;
  } else if (anyLoops && totalBlocks <= (tightDeadline ? 1500u : 4500u) && maxFuncBlocks <= (tightDeadline ? 1200u : 4500u)) {
    bool singleNumericLoop = (batch.size() == 1 && root->hasLoops && (jl.usedTypedArrayLoop || jl.usedUnboxedLoop) &&
                              totalBlocks <= 1200u && maxFuncBlocks <= 1200u);
    bool fullSmallOopLoop = (!tightDeadline && osrPc == UINT32_MAX && protos.size() < 480u &&
                             (hasNoAllocLoop || root->hasLoops) &&
                             !jl.usedUnboxedLoop && !jl.usedFloatUnboxedLoop && !jl.usedSpmdLoop && !jl.usedVec2ObjLoop &&
                             totalBlocks <= 1800u && maxFuncBlocks <= 280u);
    opt.optLevel = 2;
    opt.optSize = (singleNumericLoop || fullSmallOopLoop) ? 0 : 1;
    opt.jitFast = !singleNumericLoop && !fullSmallOopLoop && !(hasNoAllocLoop && !tightDeadline && totalBlocks <= 1300u && maxFuncBlocks <= 205u);
    opt.unroll = 0;
    opt.noSlp = true;
    opt.noLoopVec = true;
  } else {
    opt.optLevel = 1;
    opt.optSize = 0;
  }
  if (isFastO2Suite && !isBaselineTier && (!fullNoAllocLoop || totalBlocks > 480u) && opt.optLevel == 2 && totalBlocks > 80u) {
    opt.optSize = 1;
    opt.jitFast = true;
    opt.unroll = 0;
    opt.noSlp = true;
    opt.noLoopVec = true;
  }
  if (!jl.usedFloatUnboxedLoop && !jl.usedUnboxedLoop) {
    opt.noLoopVec = true;
    opt.noSlp = true;
  }
  for (IRFunc* g : M.funcs)
    JitLower::expandToInt32(g);
  opt.strictAlias = 1;
  opt.contract = false;
  opt.assoc = 0;
  opt.verifyIr = verifyIr;
  opt.dumpIr = dumpIr;
  if (!asyncOnly && execDeadlineMs > 0.0 && vmNowMs() >= execDeadlineMs)
    return false;
  if (!asyncOnly && osrPc == UINT32_MAX && !isGenRoot && !dumpIr && !verifyIr && asyncJit.enabled &&
      (maxFuncBlocks > (protos.size() >= 600u ? 560u : 768u) ||
       totalBlocks > (protos.size() >= 600u ? 960u : 1536u))) {
    asyncOnly = true;
    asyncTier = isBaselineTier ? 0 : 1;
  }
  if (!asyncOnly && nonBlocking && tightDeadline && (totalBlocks > 4096u || maxFuncBlocks > 2048u))
    return false;
  if (asyncOnly) {
    if (!asyncJit.enabled)
      return false;
    if (asyncTier == 0) {
      u32 maxT0B = tightDeadline ? 4096u : 12288u;
      if (totalBlocks > maxT0B) {
        root->jitTooLarge = !tightDeadline;
        return false;
      }
      bool useTierFast = (totalBlocks <= 3600u && maxFuncBlocks <= 3600u);
      opt.tierFast = useTierFast;
      opt.baseline = !useTierFast;
      opt.optLevel = useTierFast ? 1u : 0u;
      opt.optSize = 0;
      opt.jitFast = false;
      opt.noInline = true;
      opt.unroll = 0;
      opt.noSlp = true;
      opt.noLoopVec = true;
    } else if (asyncTier == 1) {
      u32 maxT1B = tightDeadline ? 4096u : 8192u;
      u32 maxT1FB = tightDeadline ? 2048u : 8192u;
      if (totalBlocks > maxT1B || maxFuncBlocks > maxT1FB) {
        root->asyncQueued = 1;
        return false;
      }
      if ((tightDeadline && (totalBlocks > 1200u || maxFuncBlocks > 600u)) || totalBlocks > 4500u || maxFuncBlocks > 4500u) {
        opt.optLevel = 1;
        opt.optSize = 0;
        opt.jitFast = false;
      } else if (batch.size() == 1 && root->hasLoops &&
                 (((jl.usedTypedArrayLoop || jl.usedUnboxedLoop) && totalBlocks <= 1200u && maxFuncBlocks <= 1200u) ||
                  (protos.size() < 600u && totalBlocks <= 450u && maxFuncBlocks <= 450u))) {
        opt.optLevel = 2;
        opt.optSize = 0;
        opt.jitFast = false;
      } else {
        opt.optLevel = 2;
        opt.optSize = 1;
        opt.jitFast = true;
      }
      opt.unroll = 0;
      opt.noSlp = true;
      opt.noLoopVec = true;
    } else {
      bool numericLoopRoot = (root->hasLoops && (jl.usedTypedArrayLoop || jl.usedUnboxedLoop));
      u32 maxAsyncB = (asyncTier <= 2) ? (tightDeadline ? 900u : 4500u) : (tightDeadline ? 260u : (numericLoopRoot ? 2600u : (root->hasLoops ? 2400u : 2000u)));
      u32 maxAsyncFB = (icRecompile || asyncTier <= 2)
                           ? (tightDeadline ? 560u : 3600u)
                           : (tightDeadline ? 140u : (numericLoopRoot ? 2400u : (root->hasLoops ? 1600u : (isTaMathKernel ? 1200u : 800u))));
      if (asyncTier >= 3 && root->jitTier < 2 && !icRecompile && osrPc == UINT32_MAX &&
          (isDecisionTree || totalBlocks > maxAsyncB || maxFuncBlocks > maxAsyncFB)) {
        u32 t2B = tightDeadline ? 900u : 4500u;
        u32 t2FB = tightDeadline ? 560u : 3600u;
        if (totalBlocks <= t2B && maxFuncBlocks <= t2FB) {
          asyncTier = 2;
          maxAsyncB = t2B;
          maxAsyncFB = t2FB;
        }
      }
      if ((isDecisionTree && asyncTier >= 3) || totalBlocks > maxAsyncB || maxFuncBlocks > maxAsyncFB) {
        if (asyncTier >= 3 && root->jitTier >= 2 && !icRecompile && osrPc == UINT32_MAX)
          root->jitTier3Tried = true;
        else
          root->asyncQueued = 1;
        return false;
      }
      opt.optLevel = 2;
      bool asyncFullO2 = !isDecisionTree && !emittedAnyT2Counter &&
                         (asyncTier >= 3 || (icRecompile && root->jitTier >= 3) ||
                          ((jl.usedUnboxedLoop || jl.usedFloatUnboxedLoop || jl.usedTypedArrayLoop) &&
                           totalBlocks <= (numericLoopRoot ? 1800u : 600u) &&
                           maxFuncBlocks <= (numericLoopRoot ? 1600u : 400u)) ||
                          (protos.size() < 480u && root->hasLoops && totalBlocks <= 1200u && maxFuncBlocks <= 800u));
      bool tinyLargeLeaf = (asyncTier <= 2 && !root->hasLoops && root->code.size() <= 64u && protos.size() >= 600u);
      opt.optSize = (tinyLargeLeaf || (isMedSuite && asyncTier <= 2)) ? 1 : (asyncFullO2 ? 0 : ((isDecisionTree || (asyncTier <= 2 && totalBlocks > 300u)) ? 1 : 0));
      opt.jitFast = (tinyLargeLeaf || (isMedSuite && asyncTier <= 2)) ? true : (!asyncFullO2 && (icRecompile ? (root->jitTier <= 2 && totalBlocks > 120u) : (asyncTier <= 2)));
      if ((tinyLargeLeaf || isDecisionTree || asyncTier >= 3) && !jl.usedFloatUnboxedLoop && !jl.usedUnboxedLoop) {
        opt.unroll = 0;
        opt.noSlp = true;
        opt.noLoopVec = true;
      }
    }
    opt.verifyIr = jitPace != 0;
    opt.dumpIr = false;
    auto job = std::make_unique<VmAsyncJob>();
    job->tag = (u64)osrPc;
    job->epoch = jitEpoch();
    job->heat = (asyncTier == 0)
                    ? (UINT64_MAX - (u64)totalBlocks)
                    : ((osrPc != UINT32_MAX ? 1000000ull : 0ull) + (root->hasLoops ? 100000ull : 0ull) +
                       (icRecompile ? 50000ull : 0ull) + (u64)root->totalBackedges * 4ull + (u64)root->callCount * 2ull +
                       (u64)root->tier1Hits * 4ull);
    job->tier = icRecompile ? std::max<u8>(root->jitTier, opt.jitFast ? 2 : 3) : (asyncTier == 0 ? 1u : (opt.jitFast ? 2u : 3u));
    job->codeCache = codeArenas.forTier(job->tier);
    job->singleFuncFast = (opt.tierFast || opt.baseline) && !opt.verifyIr && !opt.dumpIr;
    bool isTier3Upgrade = (asyncTier >= 3 && root->jitTier >= 2 && !icRecompile && osrPc == UINT32_MAX);
    job->prio = isTier3Upgrade ? 1 : ((root->hasLoops || osrPc != UINT32_MAX || asyncTier <= 2 || icRecompile) ? 0 : 1);
    job->opt = std::move(opt);
    job->M = std::move(Mptr);
    job->copySyms(syms);
    u8 forceBit = (icRecompile && (root->noSpecDeopt || root->noHoistObj || root->hoistRetried)) ? 16u : 0u;
    for (auto& [p, en, fnName, pAlloc] : entries) {
      if (pAlloc)
        p->jitCanAlloc = true;
      u8 noAllocBit = pAlloc ? 0u : 32u;
      job->addExport(en.c_str(), (u64)(uintptr_t)p, (u8)(forceBit | noAllocBit | (noProtoMut[p] ? 4 : 0) | (noShapeMut[p] ? 8 : 0)), p->jitProtoEpoch, p->icGen);
      if (!fnName.empty())
        job->addExport(fnName.c_str(), (u64)(uintptr_t)p, (u8)(forceBit | noAllocBit | 1u), p->jitProtoEpoch, p->icGen);
    }
    if (!osrName.empty())
      job->addExport(osrName.c_str(), (u64)(uintptr_t)root, 2, root->jitProtoEpoch);
    if (isGenRoot)
      job->addExport("js_gen_0", (u64)(uintptr_t)root, (u8)(64u | (canAlloc[root] ? 0u : 32u)), root->jitProtoEpoch);
    const std::shared_ptr<JitCode> code = makeCode();
    job->user = code;
    job->compiled = [](const IRModule& m, Obj& o, void* user) { static_cast<JitCode*>(user)->packPlaces(m, o); };
    if (!asyncJit.enqueue(std::move(job))) {
      root->jitGenTried = false;
      return false;
    }
    jitCode.push_back(code);
    if (firstJitMs <= 0.0)
      firstJitMs = vmNowMs();
    asyncSubmitted.fetch_add(1, std::memory_order_release);
    if ((entries.empty() || isGenRoot) && root->asyncQueued < 255u)
      root->asyncQueued++;
    {
      for (auto& [p, en, fnName, pAlloc] : entries) {
        (void)en;
        (void)fnName;
        (void)pAlloc;
        if (p->asyncQueued < 255u)
          p->asyncQueued++;
      }
    }
    return true;
  }
  bool tier1FastStart = !isBaselineTier && osrPc == UINT32_MAX && !isGenRoot && !dumpIr && !verifyIr && asyncJit.enabled && isDispatchBatch &&
                        totalBlocks > (protos.size() >= 600u ? 640u : 1024u);
  if (tinyLeafDirectT2 && totalBlocks <= 40u) {
    opt.optLevel = 2;
    opt.optSize = 1;
    opt.jitFast = true;
    opt.noInline = true;
    opt.unroll = 0;
    opt.noSlp = true;
    opt.noLoopVec = true;
  } else if (isBaselineTier || tier1FastStart) {
    bool useTierFast = (totalBlocks <= 3600u && maxFuncBlocks <= 3600u);
    opt.tierFast = useTierFast;
    opt.baseline = !useTierFast;
    opt.optLevel = useTierFast ? 1u : 0u;
    opt.optSize = 0;
    opt.jitFast = false;
    opt.noInline = true;
  }
  if (opt.optLevel == 1)
    opt.noInline = true;
  auto bundle = std::make_unique<JitBundle>();
  StrBuf err;
  double tJ0 = vmNowMs();
  if (firstJitMs <= 0.0)
    firstJitMs = tJ0;
  JitCodeCache* dstCache = codeArenas.forOpt(opt);
  bool compiledOk = false;
  if (diskCache.enabled() && !isGenRoot) {
    static const char* const kSafeJsSyms[] = {
        "js_throw_const", "js_add", "js_sub", "js_mul", "js_div", "js_mod", "js_pow",
        "js_binop", "js_unop", "js_fmod", "js_call_interp",
        "js_tonum", "js_toint32", "js_bit_and", "js_bit_or", "js_bit_xor",
        "js_shl", "js_shr", "js_ushr", "js_eq", "js_strict_eq", "js_lt", "js_le",
        "js_check_deadline", "js_math_pow", "js_math_sin", "js_math_cos", "js_math_tan",
        "js_math_exp", "js_math_log", "js_math_atan2", "js_math_hypot", "js_math_cbrt",
        "__rv_floor", "__rv_ceil", "__rv_trunc", "__rv_round", "__rv_rint"};
    std::unordered_set<Sym> safeSyms;
    for (const char* sn : kSafeJsSyms)
      safeSyms.insert(strtab.intern(sn));
    bool reloc = VmDiskCache::isModuleRelocatable(M, safeSyms);
    if (reloc) {
      uint64_t kh = VmDiskCache::hashIRModule(M, T, opt, &syms);
      compiledOk = diskCache.compileOrLoad("js", kh, M, T, opt, bundle->img, bundle->obj, &err, &syms, nullptr, dstCache, true);
    }
  }
  if (!compiledOk && (opt.tierFast || opt.baseline) && !opt.verifyIr && !opt.dumpIr && !opt.debug) {
    if (IRFunc* sf = vmFindSingleDefinedFunc(M))
      compiledOk = vmCompileSingleFunc(compileCache, M, sf, bundle->img, opt.tierFast ? -2 : -1, &syms, dstCache,
                                       &bundle->obj, !opt.contract, true, &err);
  }
  if (!compiledOk)
    compiledOk = jitCompileIR(M, T, opt, bundle->img, bundle->obj, &err, &syms, nullptr, dstCache);
  if (!compiledOk) {
    fprintf(stderr, "jsjit: RIR JIT compile failed for '%s': %s\n", root->name.c_str(), err.c_str());
    return false;
  }
  double cms = vmNowMs() - tJ0;
  jitCompileMs += cms;
  jitCompiles++;
  if (stats)
    fprintf(stderr, "  [jit] %-20s osr=%4d funcs=%2zu blocks=%3u maxB=%3u O%u%s jf=%d bc=%zu time=%6.2f ms\n", root->name.c_str(),
            osrPc == UINT32_MAX ? -1 : (int)osrPc, batch.size(), totalBlocks, maxFuncBlocks, opt.optLevel,
            opt.tierFast ? "f" : (opt.optSize ? "s" : ""), (int)opt.jitFast, root->code.size(), cms);
  u8 installedTier = (opt.optLevel < 2) ? 1 : (opt.jitFast ? 2 : 3);
  if (isGenRoot) {
    if (void* ptr = bundle->img.lookup(bundle->obj, "js_gen_0")) {
      root->jitGen = (JitGenFn)ptr;
      root->jitCanAlloc = canAlloc[root];
      root->genEntries = root->genLoops;
    }
  }
  for (auto& [p, en, fnName, pAlloc] : entries) {
    if (void* ptr = bundle->img.lookup(bundle->obj, en.c_str())) {
      if (p->jitEntry && p->jitTier == 1 && installedTier >= 2)
        p->preserveBaseline(jitInvalidEpoch);
      p->jitEntry = (JitEntryFn)ptr;
      p->jitTried = true;
      p->jitCanAlloc = pAlloc;
      p->jitNoProtoMut = noProtoMut[p];
      p->jitNoShapeMut = noShapeMut[p];
      p->jitTier = (p == root && unifiedRootOsr) ? std::min<u8>(installedTier, 2u) : installedTier;
      p->deoptState.resetForTierUp();
      if (p->jitTier == 2 && p->jitTier2Ms == 0)
        p->jitTier2Ms = (u32)std::max(1.0, vmNowMs() - startTimeMs);
      if (installedTier >= 2)
        p->tier1Hits = 0;
      clearIcStale(p);
      if (!isBaselineTier && opt.optLevel < 2 && (!tier1FastStart || totalBlocks > (tightDeadline ? 900u : 2400u) || maxFuncBlocks > (tightDeadline ? 350u : 1000u)))
        p->asyncQueued = true;
      if (!fnName.empty()) {
        if (void* fp = bundle->img.lookup(bundle->obj, fnName.c_str())) {
          p->jitFast = fp;
          p->jitFastFixed = true;
        }
      } else {
        p->jitFast = nullptr;
        p->jitFastFixed = false;
      }
      if (p->jitTier == 1 || (p->noSpecDeopt && !p->baselineEntry))
        p->preserveBaseline(jitInvalidEpoch);
      p->updateJitFastKey();
      void* ffb = (p->jitFast && p->jitFastFixed)
                      ? p->jitFast
                      : (p->nparams < countof(kJsCallReenterFixed) ? kJsCallReenterFixed[p->nparams] : nullptr);
      patchJitCallers(p, (void*)p->jitEntry, ffb);
    }
  }
  if (!osrName.empty()) {
    if (void* ptr = bundle->img.lookup(bundle->obj, osrName.c_str()))
      root->ensureOsr().osrEntries[osrPc] = (JitOsrFn)ptr;
  }
  indexJitPatchSites(bundle->img);
  const std::shared_ptr<JitCode> code = makeCode();
  code->packPlaces(M, bundle->obj);
  placeJitCode(*code, bundle->img, bundle->obj);
  jitCode.push_back(code);
  jitBundles.push_back(std::move(bundle));
  if (isBaselineTier && osrPc != UINT32_MAX && root->id > 0 && !root->asyncQueued && asyncJit.enabled && !isOwnAsyncJitFull())
    jitCompileBatch(root, UINT32_MAX, true, 2u, false, true);
  return true;
}

#if defined(RIVR_JS_WASM)
// Direct Wasm->JS JIT Bridge: compiles pure-numeric JS callbacks straight into native Wasm-ABI
// machine code (zero C++ trampoline, zero boxing), and compiles 4
// universal direct Wasm-ABI thunks for general jitFastFixed JS callbacks.
void* jsCompileWasmPureHost(JSRuntime* rt, JSProto* p, uint8_t fastKind) {
  if (!rt || !rt->wasmState || !p || fastKind < 1 || fastKind > 4)
    return nullptr;
  const uint64_t key = ((uint64_t)p->id << 3) | (uint64_t)fastKind;
  if (auto it = rt->wasmState->wasmPureHostCache.find(key); it != rt->wasmState->wasmPureHostCache.end())
    return it->second;

  const bool isI32 = (fastKind == 1 || fastKind == 2);
  const u32 wasmParams = (fastKind == 1 || fastKind == 3) ? 1u : 2u;
  auto cacheNone = [&]() -> void* {
    rt->wasmState->wasmPureHostCache.emplace(key, nullptr);
    return nullptr;
  };
  if (p->hasTry || p->hasRest || p->hasArguments || p->usesNewTarget || p->isCtor || p->isGen || p->isAsync ||
      !p->upvalDescs.empty() || !p->evalSites.empty() || p->nparams > wasmParams || p->code.size() > 64)
    return cacheNone();

  // Validate pure straight-line numeric bytecode, local initialization, and exact i32 eligibility.
  std::vector<u8> initLoc(p->nlocals, 0);
  for (u32 i = 0; i < p->nparams && i < p->nlocals; i++)
    initLoc[i] = 1;
  int depth = 0;
  bool hasRet = false;
  bool pureI32 = isI32;
  u32 addSubCnt = 0;
  for (const BcInst& in : p->code) {
    if (in.op == BcOp::PushNum) {
      if (in.imm >= p->nums.size())
        return cacheNone();
      double d = p->nums[in.imm];
      if (pureI32 && !(std::isfinite(d) && d >= -2147483648.0 && d <= 2147483647.0 && (double)(int32_t)d == d))
        pureI32 = false;
      depth++;
    } else if (in.op == BcOp::Pop) {
      if (depth < 1)
        return cacheNone();
      depth--;
    } else if (in.op == BcOp::Dup) {
      if (depth < 1)
        return cacheNone();
      depth++;
    } else if (in.op == BcOp::LoadLocal) {
      if (in.imm >= p->nlocals || !initLoc[in.imm])
        return cacheNone();
      depth++;
    } else if (in.op == BcOp::StoreLocal) {
      if (in.imm >= p->nlocals || depth < 1)
        return cacheNone();
      initLoc[in.imm] = 1;
    } else if (in.op == BcOp::BinOp && in.imm <= B_USHR && in.imm != B_MOD && in.imm != B_POW) {
      if (depth < 2)
        return cacheNone();
      depth--;
      if (pureI32) {
        if (in.imm == B_ADD || in.imm == B_SUB) {
          if (++addSubCnt > 16)
            pureI32 = false;
        } else if (in.imm == B_MUL || in.imm == B_DIV) {
          pureI32 = false;
        }
      }
    } else if (in.op == BcOp::UnOp && (in.imm == U_NEG || isUnPos(in.imm) || in.imm == U_BNOT)) {
      if (depth < 1)
        return cacheNone();
      if (pureI32 && in.imm == U_NEG && ++addSubCnt > 16)
        pureI32 = false;
    } else if (in.op == BcOp::Math) {
      const bool unary = (in.imm <= M_CLZ32);
      if (depth < (unary ? 1 : 2))
        return cacheNone();
      if (!unary)
        depth--;
      if (pureI32 && in.imm != M_IMUL && in.imm != M_CLZ32)
        pureI32 = false;
    } else if (in.op == BcOp::Ret) {
      if (depth < 1)
        return cacheNone();
      hasRet = true;
      break;
    } else {
      return cacheNone();
    }
  }
  if (!hasRet)
    return cacheNone();

  if (!rt->jitTarget)
    rt->jitTarget = vmMakeHostTarget(true);
  if (!rt->jitTarget)
    return nullptr;
  Target& T = *rt->jitTarget;

  IRModule M;
  vmInitModule(M, T);
  Vec<JitSym> syms;
  vmRegLegalizeHelpers(M, syms, T);

  u32 hF64ToI32 = UINT32_MAX;
  if (isI32 && !pureI32) {
    syms.push(JitSym{"wasm_f64_to_i32_slow", (void*)&wasmF64ToI32Slow});
    hF64ToI32 = vmAddIRFunc(M, "wasm_f64_to_i32_slow", IT_W, {IT_F64}, false)->index;
  }

  const u8 argTy = isI32 ? IT_W : IT_F64;
  IRFunc* f = wasmParams == 2 ? vmAddIRFunc(M, "wasm_js_pure", argTy, {IT_W, IT_W, argTy, argTy}, true)
                              : vmAddIRFunc(M, "wasm_js_pure", argTy, {IT_W, IT_W, argTy}, true);
  Block* b = f->newBlock(nullptr);
  Inst* argCtx = f->emitEnd(b, Op::Arg, IT_W);
  argCtx->imm = 0;
  Inst* argUd = f->emitEnd(b, Op::Arg, IT_W);
  argUd->imm = 1;
  (void)argCtx;
  (void)argUd;
  Inst* wArgs[2] = {nullptr, nullptr};
  for (u32 i = 0; i < wasmParams; i++) {
    wArgs[i] = f->emitEnd(b, Op::Arg, argTy);
    wArgs[i]->imm = 2 + i;
  }

  if (pureI32) {
    std::vector<Inst*> locs(p->nlocals, JitLower::kW(f, b, 0));
    for (u32 i = 0; i < p->nparams; i++)
      locs[i] = JitLower::ext32(f, b, Op::SExt, wArgs[i]);
    std::vector<Inst*> st;
    for (const BcInst& in : p->code) {
      if (in.op == BcOp::PushNum) {
        st.push_back(JitLower::kW(f, b, (i64)(int32_t)p->nums[in.imm]));
      } else if (in.op == BcOp::Pop) {
        st.pop_back();
      } else if (in.op == BcOp::Dup) {
        st.push_back(st.back());
      } else if (in.op == BcOp::LoadLocal) {
        st.push_back(locs[in.imm]);
      } else if (in.op == BcOp::StoreLocal) {
        locs[in.imm] = st.back();
      } else if (in.op == BcOp::BinOp) {
        Inst* y = st.back();
        st.pop_back();
        Inst* x = st.back();
        if (in.imm == B_ADD)
          st.back() = JitLower::binW(f, b, Op::Add, x, y);
        else if (in.imm == B_SUB)
          st.back() = JitLower::binW(f, b, Op::Sub, x, y);
        else if (in.imm == B_AND)
          st.back() = JitLower::binW(f, b, Op::And, x, y);
        else if (in.imm == B_OR)
          st.back() = JitLower::binW(f, b, Op::Or, x, y);
        else if (in.imm == B_XOR)
          st.back() = JitLower::binW(f, b, Op::Xor, x, y);
        else if (in.imm == B_SHL)
          st.back() = JitLower::binW(f, b, Op::Shl, x, JitLower::binW(f, b, Op::And, y, JitLower::kW(f, b, 31)));
        else if (in.imm == B_SHR)
          st.back() = JitLower::binW(f, b, Op::ShrA, JitLower::ext32(f, b, Op::SExt, x),
                                     JitLower::binW(f, b, Op::And, y, JitLower::kW(f, b, 31)));
        else
          st.back() = JitLower::binW(f, b, Op::ShrL, JitLower::ext32(f, b, Op::ZExt, x),
                                     JitLower::binW(f, b, Op::And, y, JitLower::kW(f, b, 31)));
      } else if (in.op == BcOp::UnOp) {
        if (in.imm == U_NEG)
          st.back() = JitLower::binW(f, b, Op::Sub, JitLower::kW(f, b, 0), st.back());
        else if (in.imm == U_BNOT)
          st.back() = JitLower::un(f, b, Op::Not, IT_W, st.back());
      } else if (in.op == BcOp::Math) {
        if (in.imm == M_IMUL) {
          Inst* y = st.back();
          st.pop_back();
          st.back() = JitLower::binW(f, b, Op::Mul, st.back(), y);
        } else {
          Inst* c = JitLower::un(f, b, Op::Clz, IT_W, JitLower::ext32(f, b, Op::ZExt, st.back()));
          c->imm = 32;
          st.back() = c;
        }
      } else if (in.op == BcOp::Ret) {
        f->emitEnd(b, Op::Ret, IT_VOID, IRFunc::zeroLoc, JitLower::ext32(f, b, Op::ZExt, st.back()));
        break;
      }
    }
  } else {
    std::vector<Inst*> locs(p->nlocals, JitLower::kF(f, b, 0.0));
    for (u32 i = 0; i < p->nparams; i++)
      locs[i] = isI32 ? VmIRBuilder{f}.iToF(b, JitLower::ext32(f, b, Op::SExt, wArgs[i]), true, IT_F64) : wArgs[i];
    std::vector<Inst*> st;
    for (const BcInst& in : p->code) {
      if (in.op == BcOp::PushNum) {
        st.push_back(JitLower::kF(f, b, p->nums[in.imm]));
      } else if (in.op == BcOp::Pop) {
        st.pop_back();
      } else if (in.op == BcOp::Dup) {
        st.push_back(st.back());
      } else if (in.op == BcOp::LoadLocal) {
        st.push_back(locs[in.imm]);
      } else if (in.op == BcOp::StoreLocal) {
        locs[in.imm] = st.back();
      } else if (in.op == BcOp::BinOp) {
        Inst* y = st.back();
        st.pop_back();
        st.back() = JitLower::emitBinF64(f, b, in.imm, st.back(), y);
      } else if (in.op == BcOp::UnOp) {
        if (in.imm == U_NEG)
          st.back() = JitLower::un(f, b, Op::FNeg, IT_F64, st.back());
        else if (in.imm == U_BNOT) {
          Inst* iv = JitLower::truncW(f, b, JitLower::fToI32(f, b, st.back()));
          st.back() = VmIRBuilder{f}.iToF(b, JitLower::ext32(f, b, Op::SExt, JitLower::un(f, b, Op::Not, IT_W, iv)),
                                          true, IT_F64);
        }
      } else if (in.op == BcOp::Math) {
        if (in.imm <= M_CLZ32)
          st.back() = JitLower::emitMathOp(f, b, in.imm, IT_F64, st.back());
        else {
          Inst* y = st.back();
          st.pop_back();
          st.back() = JitLower::emitMathOp(f, b, in.imm, IT_F64, st.back(), y);
        }
      } else if (in.op == BcOp::Ret) {
        Inst* res = st.back();
        if (!isI32) {
          f->emitEnd(b, Op::Ret, IT_VOID, IRFunc::zeroLoc, res);
        } else {
          Inst* iv = VmIRBuilder{f}.fToI(b, res, true, IT_W);
          Inst* iv32 = JitLower::ext32(f, b, Op::SExt, iv);
          Inst* back = VmIRBuilder{f}.iToF(b, iv32, true, IT_F64);
          Block *bOk = f->newBlock(nullptr), *bSlow = f->newBlock(nullptr);
          JitLower::condBr(f, b, JitLower::bin(f, b, Op::FEq, IT_W, back, res), bOk, bSlow, 999);
          f->emitEnd(bOk, Op::Ret, IT_VOID, IRFunc::zeroLoc, JitLower::ext32(f, bOk, Op::ZExt, iv32));
          Inst* sc = f->emitEnd(bSlow, Op::Call, IT_W, IRFunc::zeroLoc, res);
          sc->imm = hF64ToI32;
          f->emitEnd(bSlow, Op::Ret, IT_VOID, IRFunc::zeroLoc, JitLower::ext32(f, bSlow, Op::ZExt, sc));
        }
        break;
      }
    }
  }

  CompileOptions opt;
  opt.optLevel = 2;
  opt.contract = false;
  opt.mathErrno = false;
  opt.verifyIr = rt->verifyIr;
  auto bundle = std::make_unique<JitBundle>();
  StrBuf err;
  JitLower::expandToInt32(f);
  if (!jitCompileIR(M, T, opt, bundle->img, bundle->obj, &err, &syms, nullptr, &rt->codeArenas.cold))
    return cacheNone();
  void* ptr = bundle->img.lookup(bundle->obj, "wasm_js_pure");
  if (!ptr)
    return cacheNone();
  rt->wasmState->wasmBridgeBundles.push_back(std::move(bundle));
  rt->wasmState->wasmPureHostCache.emplace(key, ptr);
  return ptr;
}

// Compiles the call of functions with the signature of wf, as wasmCallPlain() does it
void wasmMakeCall(JSRuntime* rt, JSWasmFunc* wf) {
  using namespace rivr_wasm;
  using J = JitLower;
  if constexpr (!kVmIs64)
    return;
  const std::vector<ValType>&params = wf->type.params, &results = wf->type.results;
  JSWasmState* const st = rt->wasmState;
  if (!wf->directFn)
    wf->directFn = wf->inst->codeSlot(wf->funcIdx);
  wf->ctx = wf->inst->ctx();
  wf->hasReady = wf->inst->hasReady();
  std::string key;
  for (const ValType t : params)
    key += (char)t;
  key += ':';
  for (const ValType t : results)
    key += (char)t;
  const auto [it, isNew] = st->plainCalls.try_emplace(key, nullptr);
  wf->call = (JSWasmFunc::Call)it->second;
  if (!isNew)
    return;
  if (!rt->jitTarget)
    rt->jitTarget = vmMakeHostTarget(true);
  if (!rt->jitTarget)
    return;
  Target& T = *rt->jitTarget;
  IRModule M;
  vmInitModule(M, T);
  Vec<JitSym> syms;
  vmRegLegalizeHelpers(M, syms, T);
  constexpr u8 kPtrSz = (u8)sizeof(void*);
  const auto irType = [](ValType t) { return (u8)(t == ValType::I32 ? IT_W : t == ValType::F64 ? IT_F64 : IT_F32); };
  const auto abiArg = [&](u8 ty) {
    AbiArg a;
    a.ty = ty;
    a.size = ty == IT_W ? kPtrSz : ty == IT_F64 ? 8 : 4;
    return a;
  };
  CallSig& cs = M.sigs.add();
  Vec<AbiArg> ps;
  ps.resize(1 + (u32)params.size());
  ps[0] = abiArg(IT_W);
  for (u32 i = 0; i < params.size(); i++)
    ps[1 + i] = abiArg(irType(params[i]));
  AbiArg ret;
  if (!results.empty()) {
    ret = abiArg(irType(results[0]));
    cs.retTy.push(ret.ty);
  }
  AbiSig abi;
  abiSignature(M, ps, ret, abi);
  cs.locs = std::move(abi.locs);
  cs.rets = std::move(abi.rets);
  cs.locFirst = std::move(abi.locFirst);
  cs.argStack = abi.argStack;
  cs.pop = abi.pop;
  const u32 sig = M.sigs.n - 1;

  IRFunc* f = vmAddIRFunc(M, "wasm_call", kVmValTy, {IT_W, IT_W, kVmValTy, IT_W, IT_W}, true);
  Block *b = f->newBlock(nullptr), *const general = f->newBlock(nullptr);
  Inst* arg[5];
  for (u32 i = 0; i < 5; i++) {
    arg[i] = f->emitEnd(b, Op::Arg, i == 2 ? (u8)kVmValTy : (u8)IT_W);
    arg[i]->imm = i;
  }
  Inst *const rtA = arg[0], *const wfA = arg[1], *const args = arg[3];
  Inst *const frame = VmIRBuilder{f}.slot(b, sizeof(TrapFrame), 8), *const gcFrame = VmIRBuilder{f}.slot(b, sizeof(GcFrame), 8),
             *const root = VmIRBuilder{f}.slot(b, 8, 8);
  const auto inRt = [&](const void* field) { return (i64)((const char*)field - (const char*)rt); };
  const auto need = [&](Inst* cond) {
    Block* next = f->newBlock(nullptr);
    J::condBr(f, b, cond, next, general, 999);
    b = next;
  };
  VmIRBuilder{f}.ret(general, J::kVal(f, general, (i64)JS_HOLE));
  if (!params.empty())
    need(J::binW(f, b, Op::LeU, J::kW(f, b, (i64)params.size()), arg[4]));
  // The realm of the function runs, and no new code waits
  Inst* const ctx = J::ldOffPtr(f, b, wfA, offsetof(JSWasmFunc, ctx));
  Inst* const cl = J::ptrOf(f, b, arg[2]);
  Inst* ok = J::binW(f, b, Op::Eq, J::ldOff(f, b, cl, offsetof(JSClosure, realm), IT_W, 4), J::ldOff(f, b, rtA, inRt(&rt->curRealm), IT_W, 4));
  ok = J::binW(f, b, Op::And, ok, J::binC(f, b, Op::Eq, J::ldOff(f, b, J::ldOffPtr(f, b, wfA, offsetof(JSWasmFunc, hasReady)), 0, IT_W, 1), 0));
  need(ok);
  std::vector<Inst*> vals;
  for (u32 i = 0; i < params.size(); i++) {
    Inst* const v = J::ldOffVal(f, b, args, (i64)i * 8);
    need(J::isNumIR(f, b, v));
    Inst* const d = J::bitcastF(f, b, v);
    if (params[i] == ValType::I32) {
      Inst* const n = VmIRBuilder{f}.fToI(b, d);
      need(J::bin(f, b, Op::FEq, IT_W, VmIRBuilder{f}.iToF(b, n), d));
      vals.push_back(J::ext32(f, b, Op::ZExt, n));
    } else {
      vals.push_back(params[i] == ValType::F64 ? d : VmIRBuilder{f}.un(b, Op::FConv, IT_F32, d));
    }
  }
  const auto topOfGc = inRt(&rt->gcTop);
  Inst* const gcPrev = J::ldOffPtr(f, b, rtA, topOfGc);
  J::stOffVal(f, b, root, 0, arg[2]);
  J::stOffPtr(f, b, gcFrame, offsetof(GcFrame, prev), gcPrev);
  J::stOffPtr(f, b, gcFrame, offsetof(GcFrame, slots), root);
  J::stOff(f, b, gcFrame, offsetof(GcFrame, count), J::kW(f, b, 1), sizeof(GcFrame::count));
  J::stOffPtr(f, b, rtA, topOfGc, gcFrame);
  Inst* const calls = J::kW(f, b, (i64)(uintptr_t)&callState());
  Inst *const trap = J::ldOffPtr(f, b, calls, offsetof(CallState, trap)), *const exn = J::ldOffPtr(f, b, calls, offsetof(CallState, exn));
  J::stOffPtr(f, b, frame, offsetof(TrapFrame, prev), trap);
  J::stOffPtr(f, b, frame, offsetof(TrapFrame, exn), exn);
  J::stOffPtr(f, b, frame, offsetof(TrapFrame, activeCtx), ctx);
  J::stOffPtr(f, b, frame, offsetof(TrapFrame, stack), frame);
  J::stOffPtr(f, b, frame, offsetof(TrapFrame, leave), J::kW(f, b, (i64)(uintptr_t)&wasmLeaveByTrap));
  J::stOffPtr(f, b, frame, offsetof(TrapFrame, host), rtA);
  Inst* const count = J::ldOff(f, b, calls, offsetof(CallState, activation), IT_W, 8);
  J::stOff(f, b, calls, offsetof(CallState, activation), J::binW(f, b, Op::Add, count, J::binC(f, b, Op::Eq, trap, 0)), 8);
  J::stOffPtr(f, b, calls, offsetof(CallState, trap), frame);
  J::stOffPtr(f, b, calls, offsetof(CallState, exn), J::kW(f, b, 0));
  Inst* const depthAt = J::kW(f, b, (i64)(uintptr_t)&st->wasmCallDepth);
  Inst* const depth = J::ldOff(f, b, depthAt, 0, IT_W, 4);
  J::stOff(f, b, depthAt, 0, J::binC(f, b, Op::Add, depth, 1), 4);

  Inst* const fn = J::ldOffPtr(f, b, J::ldOffPtr(f, b, wfA, offsetof(JSWasmFunc, directFn)), 0);
  Inst* const call = f->emitEnd(b, Op::CallInd, results.empty() ? (u8)IT_VOID : irType(results[0]));
  call->imm = sig;
  addArg(call, fn);
  addArg(call, ctx);
  for (Inst* v : vals)
    addArg(call, v);

  J::stOff(f, b, depthAt, 0, depth, 4);
  J::stOffPtr(f, b, calls, offsetof(CallState, exn), exn);
  J::stOffPtr(f, b, calls, offsetof(CallState, trap), trap);
  J::stOffPtr(f, b, rtA, topOfGc, gcPrev);
  Inst* out;
  if (results.empty()) {
    out = J::kVal(f, b, (i64)JS_UNDEF);
  } else if (results[0] == ValType::I32) {
    out = J::bitcastW(f, b, VmIRBuilder{f}.iToF(b, J::ext32(f, b, Op::SExt, call)));
  } else {
    Inst* const d = results[0] == ValType::F64 ? call : VmIRBuilder{f}.un(b, Op::FConv, IT_F64, call);
    u32 at = b->insts.n;
    out = J::bitcastW(f, b, J::cleanNum(f, b, at, d));
  }
  VmIRBuilder{f}.ret(b, out);

  CompileOptions opt;
  opt.optLevel = 2;
  opt.contract = false;
  opt.mathErrno = false;
  opt.verifyIr = rt->verifyIr;
  auto bundle = std::make_unique<JitBundle>();
  StrBuf err;
  if (!jitCompileIR(M, T, opt, bundle->img, bundle->obj, &err, &syms, nullptr, &rt->codeArenas.cold))
    return;
  it->second = bundle->img.lookup(bundle->obj, "wasm_call");
  st->wasmBridgeBundles.push_back(std::move(bundle));
  wf->call = (JSWasmFunc::Call)it->second;
}

void* jsGetWasmDirectThunk(JSRuntime* rt, uint8_t fastKind) {
  static_assert(sizeof(std::atomic<uint32_t>) == 4, "atomic<uint32_t> must be 4 bytes");
  static_assert(sizeof(bool) == 1, "bool must be 1 byte");
  if (!rt || !rt->wasmState || fastKind < 1 || fastKind > 4)
    return nullptr;
  if (rt->wasmState->wasmDirectThunk[fastKind])
    return rt->wasmState->wasmDirectThunk[fastKind];
  if (!rt->jitTarget)
    rt->jitTarget = vmMakeHostTarget(true);
  if (!rt->jitTarget)
    return nullptr;
  Target& T = *rt->jitTarget;

  const bool isI32 = (fastKind == 1 || fastKind == 2);
  const u32 nArgs = (fastKind == 1 || fastKind == 3) ? 1u : 2u;
  const u8 argTy = isI32 ? IT_W : IT_F64;
  constexpr u8 kPtrSz = (u8)sizeof(void*);

  IRModule M;
  vmInitModule(M, T);
  Vec<JitSym> syms;
  vmRegLegalizeHelpers(M, syms, T);

  void* fallbackFn = fastKind == 1   ? (void*)&wasmFastHostI32_1
                     : fastKind == 2 ? (void*)&wasmFastHostI32_2
                     : fastKind == 3 ? (void*)&wasmFastHostF64_1
                                     : (void*)&wasmFastHostF64_2;
  syms.push(JitSym{"wasm_host_fb", fallbackFn});
  u32 hFallback = (nArgs == 2 ? vmAddIRFunc(M, "wasm_host_fb", argTy, {IT_W, IT_W, argTy, argTy}, false)
                              : vmAddIRFunc(M, "wasm_host_fb", argTy, {IT_W, IT_W, argTy}, false))
                      ->index;

  u32 hRetSlow = UINT32_MAX;
  if (isI32) {
    syms.push(JitSym{"wasm_js_ret_i32_slow", (void*)&wasmJsRetToI32Slow});
    hRetSlow = vmAddIRFunc(M, "wasm_js_ret_i32_slow", IT_W, {IT_W, kVmValTy}, false)->index;
  } else {
    syms.push(JitSym{"wasm_js_ret_f64_slow", (void*)&wasmJsRetToF64Slow});
    hRetSlow = vmAddIRFunc(M, "wasm_js_ret_f64_slow", IT_F64, {IT_W, kVmValTy}, false)->index;
  }

  // Register CallSig for JSProto::jitFast: JSVal (*)(JSRuntime*, JSClosure*, JSVal this, JSVal a0 [, JSVal a1])
  CallSig& cs = M.sigs.add();
  Vec<AbiArg> ps;
  ps.resize(3u + nArgs);
  ps[0].ty = IT_W;
  ps[0].size = kPtrSz;
  ps[1].ty = IT_W;
  ps[1].size = kPtrSz;
  for (u32 k = 0; k < 1u + nArgs; k++) {
    ps[2u + k].ty = kVmValTy;
    ps[2u + k].size = 8;
  }
  AbiArg retA;
  retA.ty = kVmValTy;
  retA.size = 8;
  AbiSig asig;
  abiSignature(M, ps, retA, asig);
  cs.locs = std::move(asig.locs);
  cs.rets = std::move(asig.rets);
  cs.locFirst = std::move(asig.locFirst);
  cs.retTy.push(kVmValTy);
  cs.argStack = asig.argStack;
  cs.pop = asig.pop;
  const u32 jitFastSigIdx = M.sigs.n - 1;

  IRFunc* f = nArgs == 2 ? vmAddIRFunc(M, "wasm_js_direct", argTy, {IT_W, IT_W, argTy, argTy}, true)
                         : vmAddIRFunc(M, "wasm_js_direct", argTy, {IT_W, IT_W, argTy}, true);
  Block *bEntry = f->newBlock(nullptr), *bChkFixed = f->newBlock(nullptr), *bFast = f->newBlock(nullptr),
        *bSlow = f->newBlock(nullptr),
        *bNum = f->newBlock(nullptr), *bRetSlow = f->newBlock(nullptr);

  Inst* ctx = f->emitEnd(bEntry, Op::Arg, IT_W);
  ctx->imm = 0;
  Inst* ud = f->emitEnd(bEntry, Op::Arg, IT_W);
  ud->imm = 1;
  Inst* a0 = f->emitEnd(bEntry, Op::Arg, argTy);
  a0->imm = 2;
  Inst* a1 = nullptr;
  if (nArgs == 2) {
    a1 = f->emitEnd(bEntry, Op::Arg, argTy);
    a1->imm = 3;
  }

  // 1. No try block of WebAssembly is around the call
  Inst* handler = JitLower::ldOff(f, bEntry, JitLower::kW(f, bEntry, (i64)(uintptr_t)&rivr_wasm::callState()),
                                  (i64)offsetof(rivr_wasm::CallState, exn), IT_W, kPtrSz, false, TC_ANY);
  JitLower::condBr(f, bEntry, JitLower::binW(f, bEntry, Op::Eq, handler, JitLower::kW(f, bEntry, 0)), bChkFixed, bSlow,
                   999);

  // 2. Guard *fh->jitFastFixedPtr != 0
  Inst* fixPtr = JitLower::ldOff(f, bChkFixed, ud, (i64)offsetof(JSWasmFastHostCtx, jitFastFixedPtr), IT_W, kPtrSz,
                                 false, TC_RO);
  Inst* isFixed = JitLower::ldOff(f, bChkFixed, fixPtr, 0, IT_W, 1, false, TC_ANY);
  // ... and the scope that runs is that of the function
  Inst* rtPtr = JitLower::ldOff(f, bChkFixed, ud, (i64)offsetof(JSWasmFastHostCtx, rt), IT_W, kPtrSz, false, TC_RO);
  Inst* scope = JitLower::ldOff(f, bChkFixed, rtPtr, (i64)((char*)&rt->curScope - (char*)rt), IT_W, 4, false, TC_ANY);
  Inst* fnScope = JitLower::ldOff(f, bChkFixed, ud, (i64)offsetof(JSWasmFastHostCtx, callScope), IT_W, 4, false, TC_RO);
  JitLower::condBr(f, bChkFixed,
                   JitLower::binW(f, bChkFixed, Op::And, JitLower::binW(f, bChkFixed, Op::Ne, isFixed, JitLower::kW(f, bChkFixed, 0)),
                                  JitLower::binW(f, bChkFixed, Op::Eq, scope, fnScope)),
                   bFast, bSlow, 999);

  // Slow path: tail-call wasmFastHost* (handles try blocks, warmup -> JS JIT, or deopted proto)
  Inst* fbCall = f->emitEnd(bSlow, Op::Call, argTy);
  fbCall->imm = hFallback;
  addArg(fbCall, ctx);
  addArg(fbCall, ud);
  addArg(fbCall, a0);
  if (a1)
    addArg(fbCall, a1);
  if (isI32)
    fbCall = JitLower::ext32(f, bSlow, Op::ZExt, fbCall);
  f->emitEnd(bSlow, Op::Ret, IT_VOID, IRFunc::zeroLoc, fbCall);

  // 3. Fast path: load rt, cl, *jitFastPtr, box args in registers, call jitFast directly
  Inst* clPtr = JitLower::ldOff(f, bFast, ud, (i64)offsetof(JSWasmFastHostCtx, cl), IT_W, kPtrSz, false, TC_RO);
  Inst* jfSlot = JitLower::ldOff(f, bFast, ud, (i64)offsetof(JSWasmFastHostCtx, jitFastPtr), IT_W, kPtrSz, false, TC_RO);
  Inst* jfFn = JitLower::ldOff(f, bFast, jfSlot, 0, IT_W, kPtrSz, false, TC_ANY);

  auto boxArg = [&](Inst* a) -> Inst* {
    if (isI32) {
      Inst* df = VmIRBuilder{f}.iToF(bFast, JitLower::ext32(f, bFast, Op::SExt, a), true, IT_F64);
      return JitLower::bitcastW(f, bFast, df);
    }
    u32 at = bFast->insts.n;
    return JitLower::bitcastW(f, bFast, JitLower::cleanNum(f, bFast, at, a));
  };
  Inst* v0 = boxArg(a0);
  Inst* v1 = a1 ? boxArg(a1) : nullptr;

  Inst* jcall = f->emitEnd(bFast, Op::CallInd, kVmValTy);
  jcall->imm = jitFastSigIdx;
  addArg(jcall, jfFn);
  addArg(jcall, rtPtr);
  addArg(jcall, clPtr);
  addArg(jcall, JitLower::kVal(f, bFast, (i64)JS_UNDEF));
  addArg(jcall, v0);
  if (v1)
    addArg(jcall, v1);

  // 4. Unbox JSVal return inline
  JitLower::condBr(f, bFast, JitLower::isNumIR(f, bFast, jcall), bNum, bRetSlow, 999);
  Inst* df = JitLower::bitcastF(f, bNum, jcall);
  if (!isI32) {
    f->emitEnd(bNum, Op::Ret, IT_VOID, IRFunc::zeroLoc, df);
  } else {
    Inst* iv = VmIRBuilder{f}.fToI(bNum, df, true, IT_W);
    Inst* iv32 = JitLower::ext32(f, bNum, Op::SExt, iv);
    Inst* back = VmIRBuilder{f}.iToF(bNum, iv32, true, IT_F64);
    Block* bExact = f->newBlock(nullptr);
    JitLower::condBr(f, bNum, JitLower::bin(f, bNum, Op::FEq, IT_W, back, df), bExact, bRetSlow, 999);
    f->emitEnd(bExact, Op::Ret, IT_VOID, IRFunc::zeroLoc, JitLower::ext32(f, bExact, Op::ZExt, iv32));
  }

  Inst* rs = f->emitEnd(bRetSlow, Op::Call, argTy);
  rs->imm = hRetSlow;
  addArg(rs, rtPtr);
  addArg(rs, jcall);
  if (isI32)
    rs = JitLower::ext32(f, bRetSlow, Op::ZExt, rs);
  f->emitEnd(bRetSlow, Op::Ret, IT_VOID, IRFunc::zeroLoc, rs);

  CompileOptions opt;
  opt.optLevel = 2;
  opt.contract = false;
  opt.mathErrno = false;
  opt.verifyIr = rt->verifyIr;
  auto bundle = std::make_unique<JitBundle>();
  StrBuf err;
  if (!jitCompileIR(M, T, opt, bundle->img, bundle->obj, &err, &syms, nullptr, &rt->codeArenas.cold))
    return nullptr;
  void* ptr = bundle->img.lookup(bundle->obj, "wasm_js_direct");
  if (!ptr)
    return nullptr;
  rt->wasmState->wasmBridgeBundles.push_back(std::move(bundle));
  rt->wasmState->wasmDirectThunk[fastKind] = ptr;
  return ptr;
}

#endif
