// rivr - interpreter of the bytecode
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "examples/vm/jsjit.h"

// --- Bytecode VM Interpreter & Loop-Header OSR ---

// The code for going on at this start of a loop, compiled if it ran often enough, or null
[[gnu::noinline]] JitOsrFn JSRuntime::osrEntryAt(JSProto* proto, u32 tgt) {
  if (__builtin_expect(!mayRunCompiled(proto), 0))
    return nullptr;
  if (__builtin_expect(jitCodeReady(), 0))
    installAsyncJit();
  JSProto::OsrState& os = proto->ensureOsr();
  auto it = os.osrEntries.find(tgt);
  if (it == os.osrEntries.end() && !os.osrTried.count(tgt)) {
    if (proto->osrThresh == 0) {
      if (proto->id == 0 || proto->isCtor) {
        proto->osrThresh = proto->isCtor ? 4096u : 2048u;
      } else {
        u32 callHeavy = 0;
        for (const BcInst& bi : proto->code)
          if (bi.op == BcOp::NewObj || bi.op == BcOp::NewArr || bi.op == BcOp::Concat || bi.op == BcOp::IterStart ||
              bi.op == BcOp::CallMethod || bi.op == BcOp::CallVal || bi.op == BcOp::Construct)
            callHeavy++;
        u32 extra = proto->code.size() > 160 ? (u32)(proto->code.size() - 160) * (callHeavy >= 8 ? 32u : 2u) : 0u;
        proto->osrThresh = 256u + extra;
        if (proto->code.size() > 2500u && asyncJit.enabled && proto->osrThresh > 4096u)
          proto->osrThresh = 4096u;
      }
    }
    u32 thresh = proto->osrThresh;
    // If the function already has a JIT entry (e.g. finishing a single deopted call in the interpreter),
    // avoid compiling a separate OSR batch unless the single call runs a very long loop.
    if (proto->jitEntry && proto->id > 0)
      thresh = std::max(thresh, 4096u);
    if (os.exits)
      thresh = std::max(thresh, 4096u) << std::min(os.exits - 1, 12u);
    // In multi-loop functions, delay OSR on early call/alloc setup loops so the hot
    // compute loop compiles with warm ICs and without dead setup code or setup callees.
    if (proto->id > 0 && proto->loops.size() >= 4) {
      for (const ForLoopHint& lp : proto->loops) {
        if (lp.headerPc == tgt && lp.endPc < (u32)proto->code.size() * 2 / 3) {
          for (u32 pc = lp.bodyPc; pc < lp.endPc; pc++) {
            BcOp op = proto->code[pc].op;
            if (op == BcOp::CallVal || op == BcOp::CallMethod || op == BcOp::NewTyped || op == BcOp::Construct) {
              thresh = std::max(thresh, 16384u);
              break;
            }
          }
          break;
        }
      }
    }
    if (++os.backedgeHits[tgt] >= thresh) {
      const bool isLarge = isLargeForJit();
      if (isLarge && !jitShareLeft()) {
        os.backedgeHits[tgt] = 0;
      } else if ((isLarge || (proto->code.size() > 8192u) || (proto->code.size() > 2048u && protos.size() >= 600u)) && !verifyIr && !dumpIr && asyncJit.enabled) {
        if ((!proto->jitEntry || os.exits) && !proto->asyncQueued && !isOwnAsyncJitFull()) {
          os.osrTried.insert(tgt);
          if (asyncJit.maxWorkers() >= 2u && !proto->hasArguments && !proto->hasRest && proto->elideArgsLocal == UINT32_MAX)
            jitCompileBatch(proto, tgt, true, os.exits ? 1 : 0, false, true);
          if (!proto->jitEntry)
            jitCompileBatch(proto, UINT32_MAX, true, 1, false, true);
        } else {
          os.backedgeHits[tgt] = thresh > 64u ? thresh - 64u : 0u;
        }
      } else {
        os.osrTried.insert(tgt);
        jitCompileBatch(proto, tgt, false, 2, false, true);
      }
      it = os.osrEntries.find(tgt);
    }
  }
  return it == os.osrEntries.end() ? nullptr : it->second;
}

// In a small frame of its own: it stays for as long as the loop runs
[[gnu::noinline]] bool JSRuntime::runOsrEntry(JitOsrFn entry, JSProto* proto, JSClosure* cl, JSVal thisVal,
                                              size_t locBase, size_t savedTop, JSVal& out) {
  // The code shared with the normal entry takes a null pointer for a start of the function, so never pass one.
  // It moves the values into its own locals, so that the old ones live no longer than there
  std::vector<JSVal> locCopy(std::max(proto->nlocals, 1u), JS_UNDEF);
  std::swap_ranges(locCopy.begin(), locCopy.begin() + proto->nlocals, vstack.begin() + (ptrdiff_t)locBase);
  GcFrame gf{gcTop, locCopy.data(), locCopy.size()};
  gcTop = &gf;
  const size_t frame = callStack.size() - 1;
  callStack[frame].at |= 1;
  const InCompiled in(this);
  JSVal r = entry(this, cl, thisVal, locCopy.data());
  callStack[frame].at &= ~(uintptr_t)1;
  gcTop = gf.prev;
  if (__builtin_expect(r == JS_TDZ, 0)) {
    std::copy_n(locCopy.begin(), proto->nlocals, vstack.begin() + (ptrdiff_t)locBase);
    return false;
  }
  out = r;
  vtop = savedTop;
  return true;
}

[[gnu::noinline, gnu::cold]] void JSRuntime::execColdOp(bool isGen, JSGenObj* gp, size_t locBase, JSClosure* cl,
                                                        JSVal thisVal, const JSVal* args, u32 argc, BcInst in) {
  JSProto* proto = cl->proto;
  auto push = [&](JSVal v) {
    if (isGen) {
      gp->stack.push_back(v);
    } else {
      if (vtop >= vstack.size()) {
        const JSVal* base = vstack.data();
        const bool inVstack = args && args >= base && args < base + vstack.size();
        const ptrdiff_t off = inVstack ? (args - base) : 0;
        vstack.resize(vstack.size() * 2, JS_UNDEF);
        if (inVstack)
          args = vstack.data() + off;
      }
      vstack[vtop++] = v;
    }
  };
  auto pop = [&]() -> JSVal {
    if (isGen) {
      JSVal v = gp->stack.back();
      gp->stack.pop_back();
      return v;
    }
    return vstack[--vtop];
  };
  auto top = [&]() -> JSVal& { return isGen ? gp->stack.back() : vstack[vtop - 1]; };
  auto peek = [&](size_t off) -> JSVal& { return isGen ? gp->stack[gp->stack.size() - off] : vstack[vtop - off]; };
  auto localRef = [&](u32 idx) -> JSVal& { return isGen ? gp->locals[idx] : vstack[locBase + idx]; };
  auto withArgs = [&](u32 n, auto&& fn) -> JSVal {
    if (isGen) {
      JSVal small[16];
      std::vector<JSVal> big;
      JSVal* ptr = nullptr;
      if (n > 0) {
        ptr = n <= countof(small) ? small : (big.resize(n), big.data());
        memcpy(ptr, gp->stack.data() + (gp->stack.size() - n), n * sizeof(JSVal));
      }
      gp->stack.resize(gp->stack.size() - n);
      GcFrame gf{gcTop, ptr, n};
      if (n > 0)
        gcTop = &gf;
      JSVal r = fn(ptr);
      if (n > 0)
        gcTop = gf.prev;
      return r;
    }
    JSVal r = fn(n ? &vstack[vtop - n] : nullptr);
    vtop -= n;
    return r;
  };
  switch (in.op) {
  case BcOp::NewTyped: top() = js_new_typed(this, in.imm, top()); break;
  case BcOp::SetClassProto: {
    JSVal base = pop(), ctor = pop();
    push(js_set_class_proto(this, ctor, base));
    break;
  }
  case BcOp::DelProp: top() = delProp(top(), in.imm, in.aux != 0); break;
  case BcOp::DelElem: {
    JSVal idx = pop();
    top() = delElem(top(), idx, in.imm != 0);
    break;
  }
  case BcOp::GetSuperProp: push(js_get_super_prop(this, cl, thisVal, in.imm)); break;
  case BcOp::GetSuperElem:
    top() = in.aux ? js_get_super_prop(this, cl, top(), in.imm) : js_get_super_elem(this, cl, thisVal, top());
    break;
  case BcOp::SetHomeObj: js_set_home_obj(this, peek(in.imm), top()); break;
  case BcOp::MakeArguments: {
    if (in.imm == proto->elideArgsLocal) {
      localRef(in.imm) = JS_UNDEF;
      break;
    }
    std::vector<JSVal> pcells;
    if (!proto->mappedArgSlots.empty()) {
      pcells.resize(proto->mappedArgSlots.size(), JS_UNDEF);
      for (size_t i = 0; i < proto->mappedArgSlots.size(); i++)
        if (proto->mappedArgSlots[i] != UINT32_MAX)
          pcells[i] = localRef(proto->mappedArgSlots[i]);
    }
    localRef(in.imm) = js_make_arguments(this, cl, pcells.empty() ? nullptr : pcells.data(), args, argc);
    break;
  }
  case BcOp::ArgsLen: top() = fromNum((double)argc); break;
  case BcOp::ArgsElem: {
    JSVal idxV = pop();
    if (isNum(idxV)) {
      double d = asNum(idxV);
      int64_t iv = (int64_t)d;
      if ((double)iv == d && iv >= 0 && (uint64_t)iv < argc) {
        if ((size_t)iv < proto->mappedArgSlots.size() && proto->mappedArgSlots[(size_t)iv] != UINT32_MAX) {
          JSVal cell = localRef(proto->mappedArgSlots[(size_t)iv]);
          top() = isTag(cell, TAG_UPVAL) ? asPtr<Upval>(cell)->val : args[iv];
        } else {
          top() = args[iv];
        }
        break;
      }
    }
    std::vector<JSVal> pcells;
    if (!proto->mappedArgSlots.empty()) {
      pcells.resize(proto->mappedArgSlots.size(), JS_UNDEF);
      for (size_t i = 0; i < proto->mappedArgSlots.size(); i++)
        if (proto->mappedArgSlots[i] != UINT32_MAX)
          pcells[i] = localRef(proto->mappedArgSlots[i]);
    }
    top() = js_args_elem_slow(this, cl, pcells.empty() ? nullptr : pcells.data(), args, argc, idxV);
    break;
  }
  case BcOp::DelGlobal: push(js_del_global(this, in.imm)); break;
  case BcOp::GetNewTarget: push(js_get_new_target(this, cl)); break;
  case BcOp::CallSuper: {
    u32 n = in.imm;
    JSVal curNT = pop();
    push(withArgs(n, [&](JSVal* p) { return js_call_super(this, cl, thisVal, n, p, curNT); }));
    break;
  }
  case BcOp::CallSpread: {
    if (in.imm == 3) {
      JSVal curNT = pop(), argArr = pop(), tv = pop();
      push(js_call_super_spread(this, cl, tv, argArr, curNT));
    } else if (in.imm == SPREAD_ITEMS) {
      const JSVal isHole = pop(), v = pop();
      top() = js_spread(this, top(), v, isHole);
    } else {
      JSVal argArr = pop(), tv = pop(), callee = pop();
      if (curRealm && proto->callScope == kAnyScope)
        callee = hostCallee(callee);
      push(js_call_spread(this, in.imm, callee, in.imm == 2 ? tv : thisOfCall(callee, tv, proto->callScope), argArr, &proto->callICs[in.aux]));
    }
    break;
  }
  case BcOp::CollectRest: localRef(in.aux) = js_collect_rest(this, args, argc, in.imm); break;
  case BcOp::Math: {
    if (in.imm <= M_CLZ32) {
      double x = toNumberVal(top());
      if (in.imm == M_SQRT)
        top() = fromNum(std::sqrt(x));
      else if (in.imm == M_ABS)
        top() = fromNum(std::fabs(x));
      else if (in.imm == M_FLOOR)
        top() = fromNum(std::floor(x));
      else if (in.imm == M_CEIL)
        top() = fromNum(std::ceil(x));
      else if (in.imm == M_FROUND)
        top() = fromNum((double)(float)x);
      else {
        uint32_t u = (uint32_t)toInt32(fromNum(x));
        top() = fromNum((double)(u == 0 ? 32 : __builtin_clz(u)));
      }
    } else {
      JSVal bv = pop(), av = top();
      if (in.imm == M_IMUL) {
        int32_t ai = toInt32(fromNum(toNumberVal(av))), bi = toInt32(fromNum(toNumberVal(bv)));
        top() = fromNum((double)(int32_t)((uint32_t)ai * (uint32_t)bi));
      } else {
        double a = toNumberVal(av), b = toNumberVal(bv);
        double r;
        if (std::isnan(a) || std::isnan(b))
          r = std::nan("");
        else if (in.imm == M_MIN)
          r = (a < b || (a == 0.0 && b == 0.0 && std::signbit(a))) ? a : b;
        else
          r = (a > b || (a == 0.0 && b == 0.0 && !std::signbit(a))) ? a : b;
        top() = fromNum(r);
      }
    }
    break;
  }
  case BcOp::GetKeys: top() = js_get_keys(this, top()); break;
  case BcOp::IterStart: top() = js_iter_start(this, top(), in.imm); break;
  case BcOp::IterLen: top() = js_iter_len(this, top()); break;
  case BcOp::GetIter: {
    const JSVal it = top();
    top() = js_get_iter(this, it, in.imm);
    if (isGen && in.imm > 1 && in.imm != kIterStep && !openIters.empty() && openIters.back().iter == it && gp->cl->proto->hasTry)
      openIters.back().tryDepth = gp->tries();
    break;
  }
  case BcOp::DirectEval: {
    JSVal args2[2];
    args2[1] = pop();
    args2[0] = pop();
    JSVal* lptr = isGen ? gp->locals.data() : &vstack[locBase];
    push(js_direct_eval(this, cl, thisVal, lptr, in.imm, args2));
    break;
  }
  case BcOp::IterTrack:
    js_iter_track(this, pop(), in.imm);
    if (isGen && in.imm == kIterOpen && gp->cl->proto->hasTry)
      openIters.back().tryDepth = gp->tries();
    break;
  case BcOp::WithObj: top() = js_with_obj(this, top()); break;
  case BcOp::WithHas: top() = js_with_has(this, top(), in.imm, proto->propICs.data() + in.aux); break;
  case BcOp::CheckTdz:
    if (top() == JS_TDZ)
      throwTdz(in.imm);
    break;
  case BcOp::ThrowConst: js_throw_const(this, in.imm); break;
  case BcOp::SliceRest: top() = js_slice_rest(this, top(), in.imm); break;
  case BcOp::ObjRest: top() = js_obj_rest(this, top(), proto, in.imm); break;
  case BcOp::CopyProps: {
    JSVal src = pop();
    top() = js_copy_props(this, top(), src);
    break;
  }
  case BcOp::DefAccessor: {
    JSVal fn = pop();
    top() = js_def_accessor(this, top(), in.imm, fn, in.aux);
    break;
  }
  case BcOp::DefAccessorDyn: {
    JSVal fn = pop(), key = pop();
    top() = js_def_accessor_dyn(this, top(), key, fn, in.imm);
    break;
  }
  case BcOp::DynImport: top() = js_dyn_import(this, top(), in.imm); break;
  case BcOp::HasPriv: top() = js_has_priv(this, top(), in.imm); break;
  case BcOp::NewRegex: push(js_new_regex(this, proto, in.imm)); break;
  case BcOp::ToStr: top() = in.imm ? js_tokey(this, top()) : js_tostr(this, top()); break;
  case BcOp::Concat:
    push(withArgs(in.imm, [&](JSVal* p) { return js_concat(this, in.imm, p); }));
    break;
  default: break;
  }
}

// The promise for a value, rejected if that cannot be made
JSVal JSRuntime::promiseFor(JSVal v) {
  JSVal root = v, pr = JS_UNDEF;
  GcFrame gf{gcTop, &root, 1};
  gcTop = &gf;
  ErrFrame ef;
  pushErrFrame(ef);
  if (setjmp(ef.env) == 0) {
    pr = natPromiseResolve(this, fromPtr(TAG_FUNC, promiseCtor), &root, 1);
    errTop = ef.prev;
    gcTop = gf.prev;
    return pr;
  }
  errTop = ef.prev;
  root = thrownVal;
  JSObject* p = newPromise();
  rejectPromise(p, root);
  gcTop = gf.prev;
  return fromPtr(TAG_OBJ, p);
}

// The caches of a generator or asynchronous function have learned more since it was compiled: the next step or loop takes
// new code. What there is stays until then
void JSRuntime::renewJitGen(JSProto* p) {
  if (!p->jitGen || p->asyncQueued)
    return;
  const bool isLast = p->icRecompiles >= 2 || p->code.size() > 1536u;
  if (!isLast && (++p->icMisses < (p->hasLoops ? 128u : 512u) || isOwnAsyncJitFull() || !hasIcRecompileBudget()))
    return;
  p->icMisses = 0;
  if (!isLast) {
    p->icRecompiles++;
    spendIcRecompileToken();
    const JitGenFn before = std::exchange(p->jitGen, nullptr);
    p->jitGenTried = false;
    jitCompileBatch(p, UINT32_MAX, false, 2, false, true);
    if (!p->jitGen)
      p->jitGen = before;
  }
  if (!p->asyncQueued)
    clearIcStale(p);
}

// Whether a loop of a generator or asynchronous function goes on in compiled code, which is made when it has run for long
[[gnu::noinline]] bool JSRuntime::canEnterGenLoop(JSProto* p, u32 tgt) {
  if (!mayRunCompiled(p) || !canJitTry(p))
    return false;
  if (__builtin_expect(p->asyncQueued && jitCodeReady(), 0))
    installAsyncJit();
  if (p->jitGen && std::find(p->genEntries.begin(), p->genEntries.end(), tgt) != p->genEntries.end())
    return true;
  if (p->asyncQueued)
    return false;
  JSProto::OsrState& os = p->ensureOsr();
  if ((p->jitGenTried && !p->jitGen) || os.osrTried.count(tgt) || ++os.backedgeHits[tgt] < 256u)
    return false;
  os.backedgeHits[tgt] = 0;
  const bool isNew = std::find(p->genLoops.begin(), p->genLoops.end(), tgt) == p->genLoops.end();
  if (isNew)
    p->genLoops.push_back(tgt);
  const JitGenFn before = std::exchange(p->jitGen, nullptr);
  p->jitGenTried = false;
  jitCompileBatch(p, UINT32_MAX, false, 2, false, true);
  if (p->jitGen)
    return true;
  // Put off, or it cannot be compiled: the code that there was has no entry here
  p->jitGen = before;
  if (p->asyncQueued)
    return false;
  if (isNew)
    p->genLoops.pop_back();
  if (p->jitGenTried)
    os.osrTried.insert(tgt);
  return false;
}

// As execBytecode<true>()
JSVal JSRuntime::stepJitGen(JSObject* genObj, JSGenObj* gp, ErrFrame* ef) {
  JSProto* p = gp->cl->proto;
  const size_t nl = p->nlocals;
  if (gp->locals.size() < nl + p->jitGenStack) {
    buffer([&] { return gp->locals.growIn(arrDataPool, (u32)(nl + p->jitGenStack)); });
    gp->locals.resize(nl + p->jitGenStack, JS_UNDEF);
  }
  JSVal arg = JS_UNDEF;
  if (!gp->stack.empty()) {
    arg = gp->stack.back();
    std::copy(gp->stack.begin(), gp->stack.end() - 1, gp->locals.begin() + (ptrdiff_t)nl);
    gp->stack.clear();
  }
  gp->enterJit();
  JSVal res;
  {
    const InCompiled in(this);
    res = p->jitGen(this, gp->cl, gp->thisVal, gp->locals.data(), &gp->pc, arg);
  }
  gp->inJit = false;
  const bool done = gp->pc == UINT32_MAX;
  const auto waiting = gp->locals.begin() + (ptrdiff_t)nl;
  gp->stack.assign(waiting, waiting + gp->jitDepth);
  const bool awaits = !done && p->code[gp->pc - 1].op == BcOp::Await;
  if (awaits && isObjectLike(res))
    res = natPromiseResolve(this, fromPtr(TAG_FUNC, promiseCtor), &res, 1);  // its errors are those of this step
  if (ef)
    errTop = ef->prev;
  gp->state = done ? JSGenObj::GEN_COMPLETED : JSGenObj::GEN_SUSPENDED_YIELD;
  if (awaits) {
    if (gp->isAsyncGen)
      gp->awaiting = true;
    awaitInGen(genObj, res);
  } else if (gp->isAsyncGen) {
    settleRequest(gp, res, done);
  } else if (gp->isAsync) {
    resolvePromise(gp->promiseObj, res);
  } else {
    return res;
  }
  return JS_UNDEF;
}

JSVal JSRuntime::stepGen(JSObject* genObj, ResumeKind resume, JSVal arg) {
  DepthGuard cdg(this);
  JSVal roots[2] = {fromPtr(TAG_OBJ, genObj), arg};
  GcFrame gf{gcTop, roots, 2};
  gcTop = &gf;
  JSGenObj* gp = asNative<JSGenObj, NK_GEN>(genObj);
  if (!gp) {
    gcTop = gf.prev;
    return makeIterResult(JS_UNDEF, true);
  }
  const u32 ownScope = scopeOfFunc(gp->cl);  // a function of the host goes on in the one of its caller
  const ScopeSwitch scope(this, gp->scope ? gp->scope : ownScope != kAnyScope ? ownScope : gp->isAsync ? 0 : curScope);
  const auto returned = [&] {
    if (!gp->isAsyncGen)
      return makeIterResult(gp->returnVal, true);
    return settleRequest(gp, gp->returnVal, true);
  };
  if (gp->state == JSGenObj::GEN_EXECUTING) {
    gcTop = gf.prev;
    throwTypeError("Generator is already executing");
  }
  const BcInst* const at = gp->state == JSGenObj::GEN_SUSPENDED_YIELD ? &gp->cl->proto->code[gp->pc - 1] : nullptr;
  const bool delegates = resume != RESUME_NEXT && at && at->op == BcOp::Yield && at->imm;
  const ResumeKind kind = delegates ? RESUME_NEXT : resume;
  if (kind == RESUME_RETURN && gp->isAsyncGen && !std::exchange(gp->returnAwaited, false)) {
    if (!at)
      gp->state = JSGenObj::GEN_COMPLETED;
    gp->awaiting = true;
    awaitInGen(genObj, promiseFor(roots[1]), true);
    gcTop = gf.prev;
    return JS_UNDEF;
  }
  if (gp->state == JSGenObj::GEN_COMPLETED) {
    gcTop = gf.prev;
    if (gp->isAsyncGen) {
      if (kind != RESUME_THROW)
        return settleRequest(gp, kind == RESUME_RETURN ? roots[1] : JS_UNDEF, true);
      if (JSObject* rp = std::exchange(gp->promiseObj, nullptr))
        rejectPromise(rp, roots[1]);
      return JS_UNDEF;
    }
    if (kind == RESUME_THROW)
      throwVal(roots[1]);
    if (kind == RESUME_RETURN)
      return makeIterResult(roots[1], true);
    return makeIterResult(JS_UNDEF, true);
  }
  // No script sees the object of an asynchronous function: its record is free when it has ended
  const auto dropEnded = [&] {
    if (gp->state != JSGenObj::GEN_COMPLETED || !gp->isAsync || gp->isAsyncGen)
      return;
    dropNative(*genObj);
    genObj->flags &= ~(OBJ_NATIVE | OBJ_ODD);
    genObj->nativeData = nullptr;
    genObj->nativeKind = NK_NONE;
  };
  // The iterators that it has open wait in the generator while it does not run
  const size_t itersBelow = openIters.size();
  const auto takeIters = [&] {
    if (!gp->rarely)
      return;
    for (const OpenIter& oi : gp->rarely->openIters) {
      OpenIter& to = openIters.emplace_back();
      to.iter = oi.iter;
      to.next = oi.next;
      to.errFrame = errTop;
      to.tryDepth = oi.tryDepth;
    }
    gp->rarely->openIters.clear();
  };
  const auto leaveIters = [&] {
    if (openIters.size() > itersBelow) {
      gp->rare().openIters.assign(openIters.begin() + (ptrdiff_t)itersBelow, openIters.end());
      openIters.resize(itersBelow);
    }
  };
  // Stackless resumable generator JIT fast path for sync non-try generators
  const bool jit = !delegates && canStepJit(gp);
  if (jit && kind == RESUME_NEXT && !gp->isAsync && !gp->isAsyncGen && !gp->cl->proto->hasTry && !gp->cl->proto->jitGenStack &&
      (gp->state == JSGenObj::GEN_SUSPENDED_START || gp->state == JSGenObj::GEN_SUSPENDED_YIELD)) {
    JSProto* p = gp->cl->proto;
    {
      gp->state = JSGenObj::GEN_EXECUTING;
      gp->prevActive = activeSyncGen;
      gp->savedErr = errTop;
      activeSyncGen = gp;
      activeGenObjs.push_back(genObj);
      takeIters();
      const InCompiled in(this);
      JSVal res = p->jitGen(this, gp->cl, gp->thisVal, gp->locals.data(), &gp->pc, roots[1]);
      leaveIters();
      activeGenObjs.pop_back();
      activeSyncGen = gp->prevActive;
      gp->state = (gp->pc == UINT32_MAX) ? JSGenObj::GEN_COMPLETED : JSGenObj::GEN_SUSPENDED_YIELD;
      wbObj(genObj);
      gcTop = gf.prev;
      return res;
    }
  }
  if (gp->state == JSGenObj::GEN_SUSPENDED_START) {
    if (kind == RESUME_RETURN) {
      gp->state = JSGenObj::GEN_COMPLETED;
      gcTop = gf.prev;
      if (gp->isAsyncGen) {
        return settleRequest(gp, roots[1], true);
      }
      return makeIterResult(roots[1], true);
    }
    if (kind == RESUME_THROW) {
      gp->state = JSGenObj::GEN_COMPLETED;
      gcTop = gf.prev;
      if (gp->isAsyncGen || gp->isAsync) {
        JSObject* rp = gp->promiseObj;
        gp->promiseObj = nullptr;
        if (rp)
          rejectPromise(rp, roots[1]);
        return JS_UNDEF;
      }
      throwVal(roots[1]);
    }
    if (gp->pc)
      gp->stack.push_back(JS_UNDEF);  // its parameters are bound
  } else if (gp->state == JSGenObj::GEN_SUSPENDED_YIELD) {
    if (delegates) {
      gp->stack.push_back(roots[1]);
      gp->stack.push_back(resume == RESUME_RETURN ? JS_TRUE : JS_FALSE);
      gp->pc = at->imm;
    } else if (kind == RESUME_NEXT) {
      gp->stack.push_back(roots[1]);
    } else if (kind == RESUME_RETURN) {
      gp->returnVal = roots[1];
      if (!gp->tries() && !(gp->rarely && !gp->rarely->openIters.empty())) {
        gp->state = JSGenObj::GEN_COMPLETED;
        gcTop = gf.prev;
        return returned();
      }
    }
  }
  gp->state = JSGenObj::GEN_EXECUTING;
  const size_t depth = callStack.size();
  callStack.emplace_back(gp->cl->proto, vmCurrentStackPtr() | 1);

  // Fast path for synchronous generators without try/catch: skip setjmp/ErrFrame setup!
  if (kind == RESUME_NEXT && !gp->isAsync && !gp->isAsyncGen && !gp->cl->proto->hasTry) {
    gp->prevActive = activeSyncGen;
    gp->savedErr = errTop;
    activeSyncGen = gp;
    activeGenObjs.push_back(genObj);
    takeIters();
    JSVal res = jit ? stepJitGen(genObj, gp, nullptr)
                    : interpret<true>(gp->cl, gp->thisVal, gp->args(),
                                         gp->argCount(), genObj, gp, nullptr, 0, 0, 0);
    leaveIters();
    callStack.resize(depth);
    activeGenObjs.pop_back();
    activeSyncGen = gp->prevActive;
    wbObj(genObj);
    gcTop = gf.prev;
    return res;
  }

  ErrFrame ef;
  pushErrFrame(ef);
  ef.gen = gp;
  takeIters();
  const bool caught = setjmp(ef.env) != 0;
  if (caught)
    clearAfterError();
  if (caught && gp->inJit) {
    gp->inJit = false;
    wbObj(genObj);
  }
  if (!caught && kind == RESUME_THROW)
    throwVal(roots[1]);
  if (caught ? thrownVal == JS_RET_SENTINEL : kind == RESUME_RETURN) {
    // Leaves loops and try from the inside up to a finally; an iterator that fails to close throws here
    for (bool fin = false; !fin;) {
      while (openIters.size() > itersBelow && openIters.back().tryDepth >= gp->tries()) {
        const JSVal it = openIters.back().iter;
        openIters.pop_back();
        closeIterator(it, false);
      }
      if (!gp->tries()) {
        errTop = ef.prev;
        gcTop = gf.prev;
        callStack.resize(depth);
        gp->state = JSGenObj::GEN_COMPLETED;
        return returned();
      }
      if (!(fin = gp->tryStack().back().isFinallyOnly))
        gp->tryStack().pop_back();
    }
    thrownVal = JS_RET_SENTINEL;
  }
  if (caught || kind == RESUME_RETURN) {
    if (!execTimedOut && gp->tries()) {
      auto te = gp->tryStack().back();
      gp->tryStack().pop_back();
      gp->stack.resize(te.stackDepth);
      gp->pc = te.catchPc;
    } else {
      openIters.resize(itersBelow);
      errTop = ef.prev;
      gcTop = gf.prev;
      callStack.resize(depth);
      gp->state = JSGenObj::GEN_COMPLETED;
      if (!execTimedOut && !gp->binding && (gp->isAsyncGen || gp->isAsync)) {
        JSObject* rp = gp->promiseObj;
        gp->promiseObj = nullptr;
        if (rp)
          rejectPromise(rp, thrownVal);
        dropEnded();
        return JS_UNDEF;
      }
      throwVal(thrownVal);
    }
  }

  activeGenObjs.push_back(genObj);
  JSVal res = jit && gp->cl->proto->jitGen
                  ? stepJitGen(genObj, gp, &ef)
                  : interpret<true>(gp->cl, gp->thisVal, gp->args(),
                                       gp->argCount(), genObj, gp, &ef, 0, 0, 0);
  leaveIters();
  callStack.resize(depth);
  activeGenObjs.pop_back();
  wbObj(genObj);
  gcTop = gf.prev;
  dropEnded();
  return res;
}

JSVal JSRuntime::enqueueAsyncGen(JSObject* genObj, ResumeKind kind, JSVal arg) {
  JSVal roots[2] = {fromPtr(TAG_OBJ, genObj), arg};
  GcFrame gf{gcTop, roots, 2};
  gcTop = &gf;
  JSObject* reqP = newPromise();
  JSVal pv = fromPtr(TAG_OBJ, reqP);
  auto* gp = asNative<JSGenObj, NK_GEN>(genObj);
  gp->rare().reqQueue.add(kind, roots[1], reqP);
  wbObj(genObj);
  if (!gp->awaiting && gp->state != JSGenObj::GEN_EXECUTING)
    pumpAsyncGen(genObj);
  gcTop = gf.prev;
  return pv;
}

// Binding pattern (decl is its keyword) or target of an assignment (0)
void LazyScan::pattern(const Ast* p, int decl) {
  if (!p || keep)
    return;
  if (vmStackOverflow(vmCurrentStackPtr(), vmGetStackLimit())) {
    keep = true;
    return;
  }
  switch (p->kind) {
  case AstKind::Ident:
    if (!decl)
      assignName(p->str);
    else if (decl == T_VAR)
      varName(p->str);
    return;
  case AstKind::AssignPat:
  case AstKind::Assign:
    if (p->kind == AstKind::Assign && (decl || p->op != '='))
      break;
    pattern(p->a, decl);
    visit(p->b);
    return;
  case AstKind::Member:
  case AstKind::Index:
    if (decl)
      break;
    visit(p);
    return;
  case AstKind::ArrPat:
  case AstKind::ArrLit:
    if (p->kind == AstKind::ArrLit && p->flag)
      break;
    for (size_t i = 0; i < p->list.size(); i++) {
      const Ast* el = p->list[i];
      bool rest = el && (el->kind == AstKind::RestPat || el->kind == AstKind::Spread);
      if (rest && i + 1 < p->list.size())
        keep = true;
      pattern(rest ? el->a : el, decl);
    }
    return;
  case AstKind::ObjPat:
  case AstKind::ObjLit:
    if (p->kind == AstKind::ObjLit && p->flag)
      break;
    for (size_t i = 0; i < p->props().size(); i++) {
      const ObjProp& pr = p->props()[i];
      if (pr.accKind || pr.isMethod || (pr.isSpread && (i + 1 < p->props().size() || !pr.val || (pr.val->kind != AstKind::Ident && pr.val->kind != AstKind::Member && pr.val->kind != AstKind::Index))))
        keep = true;
      visit(pr.keyExpr);
      pattern(pr.val, decl);
    }
    return;
  default: break;
  }
  keep = true;
}

void LazyScan::func(const Ast* f, bool method) {
  if (const LazyBody* b = f->lazy(); b && !f->a) {
    if (b->strictKeep)
      strictError();
    if (!method)
      ownName(f->str, b->strict);
    for (LazyBody::FreeName n : b->freeNames)
      use(n.id, n.assigned != 0);
    return;
  }
  FuncState state(*this);
  bool arrow = f->flag, directive = C::hasUseStrictDirective(f->a), simple = true;
  strict |= directive;
  if (!arrow) {
    superOk = method;
    ownThis = true;
  }
  if (!method && !arrow)
    ownName(f->str, directive);
  for (const auto& par : f->params())
    if (par.pat || par.def || par.isRest) {
      simple = false;
      if (par.def && (f->isAsync || f->isGen) && Parser::suspends(par.def))
        keep = true;
    }
  if (directive && !simple)
    keep = true;
  Scope outer(*this);
  if (!arrow)
    declare(t.id(kArguments));
  std::vector<u32> params;
  {
    auto add = [&](const AstStr& nm) {
      if (nm.empty())
        return;
      ownName(nm, directive);
      u32 id = t.id(nm);
      if (t.fnScope[id] == scopeSerial) {
        if (arrow || f->flag2 || !simple)
          keep = true;
        else
          strictError();
      }
      t.fnScope[id] = scopeSerial;
      params.push_back(id);
      declare(id);
    };
    for (const auto& par : f->params())
      if (par.pat)
        C::forEachPatName(par.pat, add);
      else
        add(par.name);
  }
  for (const auto& par : f->params()) {
    pattern(par.pat, T_LET);
    visit(par.def);
  }
  Scope body(*this);
  hoistVars(f->a);
  block(f->a ? f->a->list : AstVec<Ast*>(), &params, true);
}

// Functions of a block are visible in it only, the assignment to the variable around it counts as a use
void LazyScan::block(const AstVec<Ast*>& list, const std::vector<u32>* noLexical, bool top) {
  if (!top)
    for (const Ast* s : list)
      if (s && s->kind == AstKind::Func)
        use(t.id(s->str), true);
  Scope sc(*this);
  bool lexical = false;
  for (const Ast* s : list)
    if (s && s->kind == AstKind::VarDecl && s->op != T_VAR) {
      lexical = true;
      for (const auto& v : s->vars())
        if (v.pat)
          C::forEachPatName(v.pat, [&](const AstStr& nm) { declareLexical(nm); });
        else
          declareLexical(v.name);
    } else if (s && s->kind == AstKind::Class) {
      lexical = true;
      declareLexical(s->str);
    }
  if (lexical && noLexical)
    for (u32 id : *noLexical)
      if (t.lexScope[id] == scopeSerial)
        keep = true;
  for (const Ast* s : list)
    if (s && s->kind == AstKind::Func) {
      u32 id = t.id(s->str);
      if (t.lexScope[id] == scopeSerial)
        keep = true;
      if (top)
        continue;
      if (t.fnScope[id] == scopeSerial && (s->isAsync || s->isGen))
        keep = true;
      else if (t.fnScope[id] == scopeSerial)
        strictError();
      t.fnScope[id] = scopeSerial;
      declare(id);
      if (t.lexFunc[id] != fnSerial)
        t.lexFunc[id] = fnSerial | kStrictOnly;
      if (s->isAsync || s->isGen)
        t.lexScope[id] = scopeSerial;  // these are not declared twice in sloppy code either
    }
  for (const Ast* s : list)
    visit(s);
}

void LazyScan::classBody(const Ast* c) {
  bool prevStrict = std::exchange(strict, true);
  {
    Scope sc(*this);
    if (!c->str.empty()) {
      bindName(c->str);
      declare(t.id(c->str));
    }
    visit(c->a);
    priv.emplace_back();
    for (const auto& m : c->methods())
      if (m.isPrivate)
        priv.back().insert(m.name);
    for (const auto& m : c->methods()) {
      visit(m.keyExpr);
      if (!m.fn)
        continue;
      if (m.elemKind == 0) {
        func(m.fn, true);
        continue;
      }
      FuncState state(*this);
      superOk = ownThis = true;
      Scope in(*this);
      if (m.elemKind == 2) {
        hoistVars(m.fn);
        block(m.fn->list, nullptr, true);
      } else {
        visit(m.fn);
      }
    }
    priv.pop_back();
  }
  strict = prevStrict;
}

void LazyScan::node(const Ast* n) {
  u32 pending = 0;
  if (n->kind == AstKind::Labeled || n->kind == AstKind::For || n->kind == AstKind::ForOf || n->kind == AstKind::ForIn ||
      n->kind == AstKind::While || n->kind == AstKind::DoWhile)
    pending = jumps.pending;
  jumps.pending = 0;
  switch (n->kind) {
  case AstKind::Ident:
    use(t.id(n->str), false);
    return;
  case AstKind::This:
    if (!ownThis)
      use(t.id(kThis), false);
    return;
  case AstKind::NewTarget:
    if (!ownThis)
      use(t.id(kNewTarget), false);
    return;
  case AstKind::Func:
    func(n, n->flag2);
    return;
  case AstKind::Class:
    classBody(n);
    return;
  case AstKind::Block:
    block(n->list);
    return;
  case AstKind::Super:
    if (!superOk)
      keep = true;
    return;
  case AstKind::PrivIdent:
    keep = true;
    return;
  case AstKind::Import:
  case AstKind::Export:
    keep = true;
    return;
  case AstKind::Call:
    if (n->a && n->a->kind == AstKind::Ident && n->a->str == "eval")
      keep = true;
    break;
  case AstKind::Member:
    if (n->flag2)
      privateName(n->str);
    break;
  case AstKind::Binary: {
    // Long sums lean to the left
    const Ast* l = n;
    for (; l && l->kind == AstKind::Binary; l = l->a) {
      visit(l->b);
      if (l->a && l->a->kind == AstKind::PrivIdent) {
        privateName(l->a->str);
        if (l->op != T_IN)
          keep = true;
        return;
      }
    }
    visit(l);
    return;
  }
  case AstKind::Assign:
    if (n->op != '=' && n->a && n->a->kind != AstKind::Ident && n->a->kind != AstKind::Member && n->a->kind != AstKind::Index)
      keep = true;
    pattern(n->a, 0);
    visit(n->b);
    return;
  case AstKind::Update:
    if (n->a && n->a->kind != AstKind::Ident && n->a->kind != AstKind::Member && n->a->kind != AstKind::Index)
      keep = true;
    pattern(n->a, 0);
    return;
  case AstKind::Unary:
    if (n->op == T_DELETE && n->a) {
      if (n->a->kind == AstKind::Member && n->a->flag2)
        keep = true;
      if (n->a->kind == AstKind::Ident)
        strictError();
    }
    break;
  case AstKind::ObjLit: {
    bool proto = false;
    for (const auto& p : n->props()) {
      if (p.val && p.val->kind == AstKind::AssignPat)
        keep = true;
      if (!p.keyExpr && !p.isSpread && p.accKind == 0 && !p.isMethod && !p.isShorthand && p.key == "__proto__" && std::exchange(proto, true))
        keep = true;
    }
    break;
  }
  case AstKind::VarDecl:
    for (const auto& v : n->vars()) {
      if (v.pat)
        pattern(v.pat, n->op);
      else if (n->op == T_VAR)
        varName(v.name);
      visit(v.init);
    }
    return;
  case AstKind::With:
    strictError();
    break;
  case AstKind::If: {
    const Ast* i = n;
    for (; i && i->kind == AstKind::If; i = i->c) {
      visit(i->a);
      subStmt(i->b);
    }
    subStmt(i);
    return;
  }
  case AstKind::Labeled: {
    for (const Label& l : jumps.labels)
      if (*l.name == n->str)
        keep = true;
    jumps.labels.push_back({&n->str.s(), false});
    jumps.pending = pending + 1;
    subStmt(n->a);
    jumps.labels.pop_back();
    return;
  }
  case AstKind::While:
  case AstKind::DoWhile:
    visit(n->a);
    jumps.pending = pending;
    loopBody(n->b);
    return;
  case AstKind::For: {
    Scope sc(*this);
    if (n->a && n->a->kind == AstKind::VarDecl)
      loopNames(n->a);
    visit(n->a);
    visit(n->b);
    visit(n->c);
    jumps.pending = pending;
    loopBody(n->d);
    return;
  }
  case AstKind::ForOf:
  case AstKind::ForIn: {
    if (n->d)
      strictError();
    visit(n->d);
    visit(n->a);
    Scope sc(*this);
    if (n->op && n->op != T_VAR)
      if (n->c)
        C::forEachPatName(n->c, [&](const AstStr& nm) { declareLexical(nm); });
      else
        declareLexical(n->str);
    else if (!n->c)
      n->op ? varName(n->str) : assignName(n->str);
    pattern(n->c, n->op);
    jumps.pending = pending;
    loopBody(n->b);
    return;
  }
  case AstKind::Switch: {
    visit(n->a);
    AstVec<Ast*> all;
    for (const Ast* c : n->list) {
      visit(c->a);
      for (Ast* st : c->list)
        all.add(mem, st);
    }
    jumps.switches++;
    block(all);
    jumps.switches--;
    return;
  }
  case AstKind::Break:
  case AstKind::Continue: {
    bool cont = n->kind == AstKind::Continue, found = false;
    if (n->str.empty())
      found = jumps.loops || (!cont && jumps.switches);
    for (const Label& l : jumps.labels)
      found |= *l.name == n->str && (l.loop || !cont);
    if (!found)
      keep = true;
    return;
  }
  case AstKind::Try: {
    visit(n->a);
    if (n->b) {
      Scope sc(*this);
      std::vector<u32> names;
      auto add = [&](const AstStr& nm) {
        bindName(nm);
        u32 id = t.id(nm);
        if (std::exchange(t.fnScope[id], scopeSerial) == scopeSerial)
          keep = true;
        names.push_back(id);
        declare(id);
      };
      if (n->d) {
        C::forEachPatName(n->d, add);
        for (u32 id : names)
          t.lexFunc[id] = fnSerial;
        pattern(n->d, T_LET);
      } else if (!n->str.empty()) {
        add(n->str);
      }
      if (n->b->kind == AstKind::Block)
        block(n->b->list, &names);
      else
        visit(n->b);
    }
    visit(n->c);
    return;
  }
  default: break;
  }
  visit(n->a);
  visit(n->b);
  visit(n->c);
  visit(n->d);
  for (const Ast* ch : n->list)
    visit(ch);
  for (const auto& p : n->props()) {
    visit(p.keyExpr);
    if (p.val && p.val->kind == AstKind::Func && (p.accKind || p.isMethod))
      func(p.val, true);
    else
      visit(p.val);
  }
}

EvalCode* JSRuntime::evalCodeFor(std::string_view src, const EvalCode& place) {
  for (auto [it, end] = evalCodes.equal_range(std::hash<std::string_view>()(src)); it != end; ++it) {
    EvalCode& e = it->second;
    if (e.from == place.from && e.site == place.site && e.referrer == place.referrer && e.names == place.names && e.tdz == place.tdz &&
        std::string_view(*e.code->sourceBuf) == src) {
      e.used = true;
      return &e;
    }
  }
  return nullptr;
}
void JSRuntime::keepEvalCode(std::string_view src, EvalCode&& made) {
  if (!made.code->sourceBuf || std::string_view(*made.code->sourceBuf) != src)
    return;
  // Most texts come only once: the code of one is kept from the second time on
  const size_t hash = std::hash<std::string_view>()(src);
  if (evalSeen.insert(hash).second)
    return;
  evalCodes.emplace(hash, std::move(made));
}

JSVal JSRuntime::evalInScope(std::string_view src, bool returnLastExpr, u32 referrer, u32 scope, CodeKind kind) {
  JSVal self = scope ? scriptScopes[scope].self : globalThisVal;
  GcFrame gf{gcTop, &self, 1};
  gcTop = &gf;
  const RealmOf realm(this, scope);  // templates are made here
  const u32 prevScope = std::exchange(compileScope, scope);
  const auto run = [&](JSProto* p) {
    JSClosure* cl = newClosure(p);
    p->held = false;
    const JSVal res = runFunc(cl, self, nullptr, 0);
    gcTop = gf.prev;
    return res;
  };
  OnFrame<EvalCode> place(this);
  place.site = scope;
  place.referrer = referrer;
  if (kind == CodeKind::Function)
    if (const EvalCode* known = evalCodeFor(src, place)) {
      compileScope = prevScope;
      return run(known->code);
    }
  double t0 = stats ? vmNowMs() : 0.0;
  const u32 prevRef = std::exchange(compileReferrer, referrer);  // an error frame restores it, too
  OnFrame<Parser> parser(this, src, this);
  parser.allowed = {false, false, false, false, true, true};
  parser.inEval = kind != CodeKind::Script;
  Ast* prog = parser.parseProgram();
  if (kind == CodeKind::Function)
    needOneFunction(this, prog, src.size());
  double t1 = stats ? vmNowMs() : 0.0;
  OnFrame<Compiler> comp(this, *this);
  JSProto* p = kind == CodeKind::Eval ? comp.compileEval(prog, {}, false, true) : comp.compileProgram(prog, returnLastExpr);
  compileReferrer = prevRef;
  compileScope = prevScope;
  if (stats) {
    double t2 = vmNowMs();
    parseMs += t1 - t0;
    bcCompileMs += t2 - t1;
  }
  if (kind == CodeKind::Function && !parser.sawTagged) {
    place.code = p;
    keepEvalCode(src, std::move(place));
  }
  return run(p);
}

JSVal js_direct_eval(JSRuntime* rt, JSClosure* cl, JSVal thisVal, JSVal* locals, uintptr_t siteIdx, JSVal* args2) {
  JSVal roots[4] = {args2[0], args2[1], thisVal, JS_UNDEF};  // the last: the closure to run
  GcFrame gf{rt->gcTop, roots, 4};
  rt->gcTop = &gf;
  if (roots[0] != rt->evalFnVal) {
    JSVal r = rt->call(roots[0], JS_UNDEF, &roots[1], 1);
    rt->gcTop = gf.prev;
    return r;
  }
  rt->hasEval = true;
  roots[1] = evalText(rt, roots[1]);
  if (!isTag(roots[1], TAG_STR)) {
    rt->gcTop = gf.prev;
    return roots[1];
  }
  const EvalSite& site = cl->proto->evalSites[(size_t)siteIdx];
  OnFrame<std::vector<std::string>> envNames(rt);
  OnFrame<std::unordered_set<std::string>> localEnvNames(rt), lexEnvNames(rt);
  OnFrame<std::vector<Upval*>> envUpvals(rt);
  OnFrame<std::vector<JSVal>> uvRoots(rt);
  envNames.reserve(site.bindings.size());
  envUpvals.reserve(site.bindings.size());
  uvRoots.reserve(site.bindings.size());
  for (const auto& b : site.bindings) {
    Upval* uv = b.inLocal ? (isTag(locals[b.idx], TAG_UPVAL) ? asPtr<Upval>(locals[b.idx]) : nullptr)
                          : (b.idx < cl->nupvals ? cl->upvals[b.idx] : nullptr);
    if (uv) {
      envNames.push_back(b.name);
      if (b.inLocal)
        localEnvNames.insert(b.name);
      if (b.inLocal && b.isLexical)
        lexEnvNames.insert(b.name);
      envUpvals.push_back(uv);
      uvRoots.push_back(fromPtr(TAG_UPVAL, uv));
    }
  }
  GcFrame gfUv{rt->gcTop, uvRoots.data(), uvRoots.size()};
  rt->gcTop = &gfUv;
  const std::string_view src = strView(asPtr<JSString>(roots[1]));
  rt->checkEvalAllowed(src);
  OnFrame<EvalCode> place(rt);
  place.from = cl->proto;
  place.site = (u32)siteIdx;
  place.names = envNames;
  for (const Upval* uv : envUpvals)
    place.tdz.push_back(uv->val == JS_TDZ);
  if (const EvalCode* e = rt->evalCodeFor(src, place)) {
    place.code = e->code;
    place.hasVars = e->hasVars;
    place.vars = e->vars;
    roots[3] = fromPtr(TAG_FUNC, rt->newClosure(e->code, nullptr, (u32)(envUpvals.size() + e->vars.size())));
  }
  const bool known = place.code != nullptr;
  double t0 = rt->stats ? vmNowMs() : 0.0;
  const u32 prevRef = std::exchange(rt->compileReferrer, cl->proto->referrer);
  const JSRuntime::RealmOf realm(rt, cl->proto->callScope);
  const u32 prevScope = std::exchange(rt->compileScope, cl->proto->scope);
  std::optional<OnFrame<Parser>> parser;
  Ast* prog = nullptr;
  if (!known) {
    parser.emplace(rt, src, rt);
    parser->strict = site.isStrict;
    parser->allowed = Parser::Allowed::inEval(site.allowed);
    parser->inEval = true;
    prog = parser->parseProgram();
  }
  double t1 = rt->stats ? vmNowMs() : 0.0;
  OnFrame<Compiler> comp(rt, *rt);
  comp.privSet = cl->proto->privSet;
  OnFrame<EvalVars> vars(rt);
  JSVal varsObj = JS_UNDEF;
  OnFrame<std::vector<JSVal>> cells(rt);
  if (known ? place.hasVars : !site.isStrict && !site.isGlobal && !Compiler::hasUseStrictDirective(prog))
    for (const std::string& w : site.withs)
      if (w.rfind(kEvalVars, 0) == 0) {
        vars.object = w;
        varsObj = envUpvals[(size_t)(std::find(envNames.begin(), envNames.end(), w) - envNames.begin())]->val;
        break;
      }
  place.hasVars = varsObj != JS_UNDEF;
  if (place.hasVars && !known) {
    // Those of the function itself, which an eval inside an eval does not have as locals
    const size_t at = std::find(site.withs.begin(), site.withs.end(), vars.object) - site.withs.begin();
    for (const EvalBinding& b : site.bindings)
      if (b.withs <= at && b.name[0] != '\x01')
        localEnvNames.insert(b.name);
    OnFrame<std::vector<std::string>> names(rt);
    Compiler::hoistVarDecls(prog, names, 0, true);
    Compiler::eachBlockFn(prog, nullptr, [&](const Ast* fn) {
      if (!lexEnvNames.count(fn->str))
        names.push_back(fn->str);
    });
    for (const std::string& nm : names)
      if (!localEnvNames.count(nm))
        vars.names.insert(nm);
    vars.skip = site.once && cl->proto->evalSites.size() == 1 && !Compiler::hasDirectEval(prog);
    place.vars.assign(vars.names.begin(), vars.names.end());
  }
  cells.assign(place.vars.size(), JS_UNDEF);
  GcFrame gfCells{rt->gcTop, cells.data(), cells.size()};
  rt->gcTop = &gfCells;
  size_t nCell = 0;
  for (const std::string& nm : place.vars) {
    JSObject* vo = asPtr<JSObject>(varsObj);
    const u32 pid = rt->internProp(nm);
    Upval* uv = rt->objHasOwnAny(vo, pid) ? asPtr<JSClosure>(rt->accessors[vo][pid].getter)->upvals[0] : rt->newUpval();
    cells[nCell++] = fromPtr(TAG_UPVAL, uv);
    envNames.push_back(nm);
    localEnvNames.insert(nm);
    envUpvals.push_back(uv);
  }
  JSProto* const ep = known ? place.code : comp.compileEval(prog, envNames, site.isStrict, site.isGlobal, localEnvNames, lexEnvNames,
                                 &site, varsObj != JS_UNDEF ? &vars : nullptr, envUpvals);
  nCell = 0;
  for (const std::string& nm : place.vars) {
    const JSVal cell = cells[nCell++];
    if (rt->objHasOwnAny(asPtr<JSObject>(varsObj), rt->internProp(nm)))
      continue;
    for (const bool set : {false, true}) {
      JSClosure* acc = rt->newClosure(nullptr, set ? natEvalVarSet : natEvalVarGet, 1);
      acc->upvals[0] = asPtr<Upval>(cell);
      rt->defineAccessor(asPtr<JSObject>(varsObj), rt->internProp(nm), fromPtr(TAG_FUNC, acc), set);
    }
  }
  rt->compileReferrer = prevRef;
  rt->compileScope = prevScope;
  if (rt->stats) {
    double t2 = vmNowMs();
    rt->parseMs += t1 - t0;
    rt->bcCompileMs += t2 - t1;
  }
  if (!known) {
    // Code that declares globals does so each time
    if (!parser->sawTagged && (ep->isStrict || !site.isGlobal)) {
      place.code = ep;
      rt->keepEvalCode(src, std::move(place));
    }
    roots[3] = fromPtr(TAG_FUNC, rt->newClosure(ep, nullptr, (u32)envUpvals.size()));
    ep->held = false;
  }
  JSClosure* const ecl = asPtr<JSClosure>(roots[3]);
  for (size_t i = 0; i < envUpvals.size(); i++)
    ecl->upvals[i] = envUpvals[i];
  ecl->superCtor = cl->superCtor;
  ecl->superProto = cl->superProto;
  ecl->homeObj = cl->homeObj;
  // A program with a global object has the object itself as `this`
  if (const u32 sc = cl->proto->scope; sc && site.isGlobal && roots[2] == rt->scriptScopeObj(sc))
    roots[2] = rt->scriptScopes[sc].self;
  JSVal res = rt->runFunc(ecl, roots[2], nullptr, 0);
  rt->gcTop = gf.prev;
  return res;
}

JSVal JSRuntime::dynImport(JSVal spec, u32 referrer, JSVal options) {
  if (!hostImport && (moduleHost.load || modules))
    return ModuleLoader(this).import(spec, options, referrerName(referrer));
  JSVal dRoots[2] = {spec, JS_UNDEF};
  GcFrame gf{gcTop, dRoots, 2};
  gcTop = &gf;
  JSObject* p = newPromise();
  JSVal pv = dRoots[1] = fromPtr(TAG_OBJ, p);
  ErrFrame ef;
  pushErrFrame(ef);
  if (setjmp(ef.env) == 0) {
    if (hostImport) {
      JSVal hp = hostImport(this, spec, referrerName(referrer));
      errTop = ef.prev;
      gcTop = gf.prev;
      return hp;
    }
    JSObject* asyncP = nullptr;
    JSVal m = loadModuleTier1(toString(spec), &asyncP, true);
    errTop = ef.prev;
    if (asyncP) {
      resolvePromise(p, fromPtr(TAG_OBJ, asyncP));
    } else {
      if (isTag(m, TAG_OBJ)) {
        JSObject* mo = asPtr<JSObject>(m);
        if (!objHasOwn(mo, propDefault)) {
          JSObject* ns = newObject(0, nullptr);
          JSVal nsv = fromPtr(TAG_OBJ, ns);
          JSVal r2[2] = {m, nsv};
          GcFrame gf2{gcTop, r2, 2};
          gcTop = &gf2;
          for (u32 pid : objAllOwnKeys(mo, true, true)) {
            JSObject* curMo = asPtr<JSObject>(r2[0]);
            if (!objHasOwnAny(curMo, pid) || !isPropEnumerable(curMo, pid))
              continue;
            JSVal mv = getObjProp(curMo, pid);
            setObjProp(asPtr<JSObject>(r2[1]), pid, mv);
          }
          setObjProp(ns, propDefault, m);
          setObjProp(ns, propSymToStringTag, fromPtr(TAG_STR, newString("Module", true)));
          gcTop = gf2.prev;
          m = nsv;
        }
      }
      resolvePromise(p, m);
    }
  } else {
    errTop = ef.prev;
    rejectPromise(p, thrownVal);
  }
  gcTop = gf.prev;
  return pv;
}

JSVal JSRuntime::call(JSVal callee, JSVal thisVal, const JSVal* args, u32 argc) {
  checkStack();
  if (isTag(callee, TAG_OBJ) && (asPtr<JSObject>(callee)->flags & OBJ_PROXY)) {
    ++callDepth;
    JSVal r = proxyApply(asPtr<JSObject>(callee), thisVal, args, argc);
    --callDepth;
    return r;
  }
  if (isFnProto(callee))
    return JS_UNDEF;
  if (!isTag(callee, TAG_FUNC))
    throwNotCallable(callee, false);
  JSClosure* cl = asPtr<JSClosure>(callee);
  if (cl->flags & CL_NEW_ONLY)
    throwTypeError("Constructor " + toString(getProp(callee, propName)) + " requires 'new'");
  if (cl->proto && cl->proto->isCtor)
    throwTypeError("Class constructor " + std::string(cl->proto->jsName()) + " cannot be invoked without 'new'");
  if (cl->native) {
    if (__builtin_expect(needsRealm(cl), 0)) {
      ScopeSwitch in(this, cl);
      return call(callee, thisVal, args, argc);
    }
    return callNative(cl, thisVal, args, argc);
  }
  return runFunc(cl, thisVal, args, argc);
}

// The realm of bound functions and proxies is that of their target
u32 JSRuntime::realmOfFunc(JSVal fn) const {
  for (;;) {
    if (isTag(fn, TAG_FUNC)) {
      const JSClosure* cl = asPtr<JSClosure>(fn);
      if (cl->native != natBoundFn || cl->nupvals < 1)
        return realmOfFunc(cl);
      fn = cl->upvals[0]->val;
    } else if (const auto* p = asNativeVal<JSProxy, NK_PROXY>(fn); p && !p->revoked) {
      fn = p->target;
    } else {
      return curRealm;
    }
  }
}

// ES262 10.1.13 OrdinaryCreateFromConstructor for the result of a native constructor: the prototype is that of new.target
JSVal JSRuntime::protoFromNewTarget(JSVal r, JSVal newTarget) {
  if (!isObjectLike(r) || (isTag(r, TAG_OBJ) && (asPtr<JSObject>(r)->flags & OBJ_PROXY)))
    return r;
  JSVal roots[3] = {r, newTarget, JS_UNDEF};
  GcFrame gf{gcTop, roots, 3};
  gcTop = &gf;
  roots[2] = protoOfNewTarget(newTarget, getProtoVal(r));
  const JSVal made = giveProto(roots[0], roots[2]);
  gcTop = gf.prev;
  return made;
}

// ES262 10.1.14 GetPrototypeFromConstructor; `usual` is the prototype of the running realm
JSVal JSRuntime::protoOfNewTarget(JSVal newTarget, JSVal usual) {
  GcFrame gf{gcTop, &newTarget, 1};
  gcTop = &gf;
  JSVal pv = getProp(newTarget, propPrototype);
  if (!isObjectLike(pv)) {
    const u32 realm = realmOfFunc(newTarget);
    if (realm != curRealm && isTag(usual, TAG_OBJ) && std::find(std::begin(temporalProtos), std::end(temporalProtos), asPtr<JSObject>(usual)) != std::end(temporalProtos)) {
      const RealmOf other(this, realm ? realms[realm]->scope : 0);
      temporalNamespace();
    }
    pv = intrinsicOfRealm(usual, realm);
  }
  gcTop = gf.prev;
  return pv;
}

// For an object that nobody has seen
JSVal JSRuntime::giveProto(JSVal r, JSVal pv) {
  if (pv == getProtoVal(r))
    return r;
  JSVal roots[2] = {r, pv};
  GcFrame gf{gcTop, roots, 2};
  gcTop = &gf;
  if (isTag(pv, TAG_OBJ) && !(asPtr<JSObject>(pv)->flags & OBJ_PROXY)) {
    JSObject* np = asPtr<JSObject>(pv);
    if (isTag(r, TAG_OBJ) && !(asPtr<JSObject>(r)->flags & (OBJ_EXOTIC_PROTO | OBJ_CONST_FOLDED))) {
      JSObject* o = asPtr<JSObject>(r);
      if (o->proto != np) {
        o->proto = np;
        wbObj(o);
        noteShapeProto(o->shapeId, np);
      }
    } else if (isTag(r, TAG_ARR)) {
      setArrProto(asPtr<JSArray>(r), pv);
    } else if (isTag(r, TAG_TYPED)) {
      JSTypedArray* t = asPtr<JSTypedArray>(r);
      t->flags |= TA_CUSTOM_PROTO;
      exoticProtos[t] = pv;
      dirtyTAs.push_back(t);
    } else {
      setProtoCore(this, r, pv, false);
    }
    markProtoChain(np);
  } else if (isObjectLike(pv)) {
    setProtoCore(this, r, pv, false);
  }
  gcTop = gf.prev;
  return r;
}

void JSRuntime::throwNotCallable(JSVal v, bool isNew, const CallIC* site) {
  std::string text;
  const JSProto* p = site ? site->owner : nullptr;
  const size_t idx = p ? (size_t)(site - p->callICs.data()) : 0;
  if (p && idx < p->callees.size() && p->callees[idx].off < p->callees[idx].end) {
    const auto [off, end] = p->callees[idx];
    if (p->calleeBuf) {
      text = p->calleeBuf->substr(off, end - off);
    } else if (p->sourceBuf && end <= p->sourceBuf->size()) {
      ErrFrame ef;
      pushErrFrame(ef);
      if (setjmp(ef.env) == 0) {
        OnFrame<Parser> parser(this, std::string_view(*p->sourceBuf).substr(off, end - off), this);
        parser.inAsync = p->isAsync;
        parser.inGen = p->isGen;
        const Ast* callee = isNew ? parser.parseNewCallee() : parser.parsePostfix();
        appendCalleeText(callee, text);
      }
      errTop = ef.prev;
    }
  }
  text = withoutHiddenPrefix(std::move(text));
  if (text.empty())
    text = shownText(v);
  throwTypeError(text + (isNew ? " is not a constructor" : " is not a function"));
}

JSVal JSRuntime::construct(JSVal ctorVal, const JSVal* args, u32 argc, JSVal newTarget) {
  checkStack();
  JSVal effNT = (newTarget != JS_UNDEF) ? newTarget : ctorVal;
  if (isTag(ctorVal, TAG_OBJ) && (asPtr<JSObject>(ctorVal)->flags & OBJ_PROXY)) {
    ++callDepth;
    JSVal r = proxyConstruct(asPtr<JSObject>(ctorVal), args, argc, effNT);
    --callDepth;
    return r;
  }
  if (!isTag(ctorVal, TAG_FUNC))
    throwNotCallable(ctorVal, true);
  JSClosure* cl = asPtr<JSClosure>(ctorVal);
  if (cl->proto && (cl->proto->isArrow || cl->proto->isMethod || cl->proto->isGen || cl->proto->isAsync))
    throwTypeError("Function is not a constructor");
  if (cl->native) {
    if (__builtin_expect(needsRealm(cl), 0)) {
      ScopeSwitch in(this, cl);
      return construct(ctorVal, args, argc, newTarget);
    }
    if (cl->native == natBoundFn && cl->nupvals >= 3) {
      JSVal target = cl->upvals[0]->val;
      JSArray* pre = asPtr<JSArray>(cl->upvals[2]->val);
      std::vector<JSVal> all;
      all.reserve(pre->len + argc);
      for (u32 i = 0; i < pre->len; i++)
        all.push_back(pre->data[i]);
      for (u32 i = 0; i < argc; i++)
        all.push_back(args[i]);
      JSVal nt = (newTarget != JS_UNDEF && newTarget != ctorVal) ? newTarget : target;
      JSVal bRoots[2] = {target, nt};
      GcFrame gfB{gcTop, bRoots, 2};
      gcTop = &gfB;
      GcFrame gfAll{gcTop, all.data(), all.size()};
      if (!all.empty())
        gcTop = &gfAll;
      JSVal r = construct(bRoots[0], all.empty() ? nullptr : all.data(), (u32)all.size(), bRoots[1]);
      gcTop = gfB.prev;
      return r;
    }
    if (cl == symCtor)
      throwTypeError("Symbol is not a constructor");
    if (cl == bigIntCtor)
      throwTypeError("BigInt is not a constructor");
    if (!(cl->flags & CL_CTOR))
      throwTypeError("Function is not a constructor");
    bool isDirect = (cl == objectCtor || cl == arrayCtor || cl == f64Ctor || cl == i32Ctor ||
                     cl == u8Ctor || cl == u8cCtor || cl == f32Ctor || cl == u32Ctor || cl == i16Ctor ||
                     cl == u16Ctor || cl == f16Ctor || cl == i8Ctor || cl == bi64Ctor || cl == bu64Ctor || cl == bufferCtor ||
                     cl == stringCtor || cl == numberCtor || cl == boolCtor ||
                     cl == mapCtor || cl == setCtor || cl == reCtor || cl == promiseCtor ||
                     cl == weakMapCtor || cl == weakSetCtor || cl == weakRefCtor || cl == finRegCtor ||
                     cl == abCtor || cl == sabCtor || cl == dvCtor ||
                     cl == proxyCtor || cl == fnCtor || cl == asyncFnCtor || cl == genFnCtor || cl == asyncGenFnCtor ||
                     cl == intlNumCtor || cl == intlDtCtor || cl == intlColCtor || cl == intlPlurCtor ||
                     cl == intlListCtor || cl == intlRtfCtor || cl == intlSegCtor || cl == intlDispCtor || cl == intlDurCtor || cl == intlLocaleCtor ||
                     cl == dateCtor || cl == urlCtor ||
                     cl == urlParamsCtor || cl == textEncoderCtor || cl == textDecoderCtor ||
                     cl == iteratorCtor || cl == dispStackCtor || cl == asyncDispStackCtor ||
                     cl == eventEmitterCtor || cl == eventCtor || cl == customEventCtor ||
                     cl == eventTargetCtor || cl == abortSignalCtor || cl == abortCtrlCtor ||
                     cl == errorCtor || cl == typeErrorCtor || cl == rangeErrorCtor ||
                     cl == refErrorCtor || cl == syntaxErrorCtor || cl == uriErrorCtor || cl == evalErrorCtor ||
                     cl == aggErrorCtor || cl == suppressedErrorCtor);
    const InCompiled in(this);
    JSVal natRoots[2] = {ctorVal, effNT};
    GcFrame gfNat{gcTop, natRoots, 2};
    gcTop = &gfNat;
    const JSVal* vbase = vstack.data();
    bool argsInVstack = args && args >= vbase && args < vbase + vstack.size();
    GcFrame gfArgs{gcTop, const_cast<JSVal*>(args), (!argsInVstack && args) ? argc : 0};
    if (!argsInVstack && args && argc)
      gcTop = &gfArgs;
    if (!isDirect && cl->props && getObjProp(cl->props, propPrototype) == fromPtr(TAG_OBJ, objProto)) {
      JSObject* o = newObject(0, objProto);
      JSVal ov = fromPtr(TAG_OBJ, o);
      GcFrame gf{gcTop, &ov, 1};
      gcTop = &gf;
      JSVal r = cl->native(this, ov, args, argc);
      gcTop = gfNat.prev;
      if (!isObjectLike(r))
        r = ov;
      return effNT == ctorVal ? r : protoFromNewTarget(r, effNT);
    }
    JSVal r;
    if (effNT != ctorVal && argc && !isNullish(args[0]) && (cl == mapCtor || cl == setCtor || cl == weakMapCtor || cl == weakSetCtor)) {
      r = protoFromNewTarget(cl->native(this, JS_UNDEF, nullptr, 0), effNT);  // its class can have a method add or set
      GcFrame gf{gcTop, &r, 1};
      gcTop = &gf;
      fillCollection(this, r, args[0]);
      gcTop = gfNat.prev;
      return r;
    }
    if (cl == objectCtor && effNT != ctorVal)
      r = fromPtr(TAG_OBJ, newObject(0, objProto));
    else if (cl == reCtor) {
      r = constructRegExp(this, effNT, args, argc);
      gcTop = gfNat.prev;
      return r;
    } else if (cl == dateCtor || cl == proxyCtor)
      r = cl->native(this, JS_TRUE, args, argc);
    else if ((cl == abCtor || cl == sabCtor) && effNT != ctorVal) {
      r = cl->native(this, effNT, args, argc);
      gcTop = gfNat.prev;
      return r;
    } else if (cl == dvCtor && effNT != ctorVal) {  // the prototype is asked for before the last check of the bounds
      r = protoFromNewTarget(cl->native(this, JS_UNDEF, args, argc), effNT);
      const JSDataView* dv = asNativeVal<JSDataView, NK_DATAVIEW>(r);
      if (dv->oob && asNative<JSArrayBuffer, NK_ARRAYBUFFER>(dv->bufferObj)->detached)
        throwTypeError("Cannot construct DataView on detached ArrayBuffer");
      if (dv->oob)
        throwRangeError("Invalid DataView length");
      gcTop = gfNat.prev;
      return r;
    } else if (cl == stringCtor && argc && isSym(args[0]))
      throwTypeError("Cannot convert a Symbol value to a string");
    else if (cl == stringCtor || cl == numberCtor || cl == boolCtor)
      r = boxPrimitive(cl->native(this, JS_UNDEF, args, argc));
    else if (cl == iteratorCtor)
      r = cl->native(this, effNT, args, argc);
    else
      r = cl->native(this, JS_UNDEF, args, argc);
    gcTop = gfNat.prev;
    return effNT == ctorVal ? r : protoFromNewTarget(r, effNT);
  }
  JSVal prevNT = pendingNewTarget;
  JSClosure* prevNTCl = pendingNewTargetCl;
  JSVal cRoots[6] = {ctorVal, effNT, prevNT, prevNTCl ? fromPtr(TAG_FUNC, prevNTCl) : JS_UNDEF, JS_UNDEF, JS_UNDEF};
  GcFrame gfCtor{gcTop, cRoots, 6};
  gcTop = &gfCtor;
  const JSVal* vbase = vstack.data();
  bool argsInVstack = args && args >= vbase && args < vbase + vstack.size();
  GcFrame gfArgs{gcTop, const_cast<JSVal*>(args), (!argsInVstack && args) ? argc : 0};
  if (!argsInVstack && args && argc)
    gcTop = &gfArgs;
  maybeGC();
  JSObject* protoObj = intrinsics(realmOfFunc(effNT)).objProto;
  JSVal exoticProtoVal = JS_UNDEF;
  JSVal ntSource = effNT;
  if (isTag(ntSource, TAG_FUNC)) {
    JSClosure* ntCl = asPtr<JSClosure>(ntSource);
    if (ntCl->props && objHasOwn(ntCl->props, propPrototype)) {
      JSVal pv = getObjProp(ntCl->props, propPrototype);
      if (isTag(pv, TAG_OBJ) && !(asPtr<JSObject>(pv)->flags & OBJ_PROXY))
        protoObj = asPtr<JSObject>(pv);
      else if (isObjectLike(pv)) {
        protoObj = nullptr;
        exoticProtoVal = pv;
      }
    } else if (JSObject* fp = ensureFuncProto(ntCl)) {
      protoObj = fp;
    }
  } else if (isTag(ntSource, TAG_OBJ)) {
    JSVal pv = getProp(ntSource, propPrototype);
    if (isTag(pv, TAG_OBJ) && !(asPtr<JSObject>(pv)->flags & OBJ_PROXY))
      protoObj = asPtr<JSObject>(pv);
    else if (isObjectLike(pv)) {
      protoObj = nullptr;
      exoticProtoVal = pv;
    }
  }
  cRoots[4] = protoObj ? fromPtr(TAG_OBJ, protoObj) : exoticProtoVal;
  JSObject* obj = nullptr;
  if (exoticProtoVal != JS_UNDEF) {
    obj = newObject();
    setProtoOfNew(obj, exoticProtoVal);
  } else {
    obj = newObject(rootShapeForProto(protoObj), protoObj);
  }
  JSVal ov = fromPtr(TAG_OBJ, obj);
  cRoots[5] = ov;
  pendingNewTarget = effNT;
  pendingNewTargetCl = cl;
  JSVal ret = runFunc(cl, ov, args, argc);
  pendingNewTarget = prevNT;
  pendingNewTargetCl = prevNTCl;
  gcTop = gfCtor.prev;
  if (isObjectLike(ret))
    return ret;
  if (cl->proto->isDerivedCtor && ret != JS_UNDEF)
    throwTypeError("Derived constructors may only return object or undefined");
  return ov;
}

[[gnu::noinline, gnu::cold]] void JSRuntime::materializeLazyProto(JSProto* p) {
  if (!p || !p->isLazy || !p->lazy)
    return;
  double t0 = stats ? vmNowMs() : 0.0;
  LazyFuncInfo* li = p->lazy.get();
  // A lack of stack is an error of this call only
  std::string prevFile = std::exchange(currentParseFile, p->fileName);
  const u32 prevRef = std::exchange(compileReferrer, p->referrer), prevScope = std::exchange(compileScope, p->scope);
  ErrFrame ef;
  pushErrFrame(ef);
  if (setjmp(ef.env) != 0) {
    errTop = ef.prev;
    currentParseFile = std::move(prevFile);
    compileReferrer = prevRef;
    compileScope = prevScope;
    p->resetCode();
    throwVal(thrownVal);
  }
  const LazyBody& body = *li->body;
  OnFrame<Parser> parser(this, li->srcBuf, body, this, body.withParams);
  Ast* syn = parser.mk(AstKind::Func);
  syn->str = p->name == "<anon>" ? AstStr() : parser.text(p->name);
  syn->flag = p->isArrow;
  syn->flag2 = p->isMethod;
  syn->isAsync = p->isAsync;
  syn->isGen = p->isGen;
  syn->startLine = p->startLine;
  syn->startCol = p->startCol;
  auto& pv = parser.extOf(syn).params;
  if (body.withParams) {
    pv = parser.parseParamList();
    if (p->isArrow)
      parser.expect(T_ARROW);
  } else {
    for (size_t i = 0; i < li->paramNames.size(); i++) {
      Param pr;
      if (u32 id = li->paramNames[i]; id != ~0u)
        pr.name = {&body.names->names[id]};
      pr.isRest = li->hasRest && (i + 1 == li->paramNames.size());
      pv.add(parser.mem, pr);
    }
  }
  syn->a = body.concise ? parser.parseBodyTree(true) : parser.parseBlock();
  parser.numberFunctions(syn);
  double t1 = stats ? vmNowMs() : 0.0;
  OnFrame<Compiler> comp(this, *this);
  {
    const OnFrame<Compiler::NewProtos> newProtos(this, *this);
    comp.compileFuncBody(syn, false, {}, {}, false, false, p, li);
  }
  errTop = ef.prev;
  currentParseFile = std::move(prevFile);
  compileReferrer = prevRef;
  compileScope = prevScope;
  p->isLazy = false;
  p->lazy.reset();
  if (stats) {
    double t2 = vmNowMs();
    parseMs += t1 - t0;
    bcCompileMs += t2 - t1;
  }
}

JSVal JSRuntime::runFunc(JSClosure* cl, JSVal thisVal, const JSVal* args, u32 argc) {
  checkStack();
  const InCompiled in(this);
  if (__builtin_expect(needsScope(cl), 0)) {
    const ScopeSwitch scope(this, cl);
    return runFunc(cl, thisVal, args, argc);
  }
  if (__builtin_expect(execDeadlineMs > 0.0, 0)) {
    if (__builtin_expect(hasNoDeadlineJit, 0))
      invalidateAllJit();
    checkExecDeadline();
  }
  JSProto* proto = cl->proto;
  if (__builtin_expect(proto->isLazy, 0)) {
    // The compiler allocates
    JSVal lazyRoots[2] = {fromPtr(TAG_FUNC, cl), thisVal};
    GcFrame gfLazy{gcTop, lazyRoots, 2};
    GcFrame gfLazyArgs{&gfLazy, const_cast<JSVal*>(args), args ? argc : 0};
    gcTop = &gfLazyArgs;
    materializeLazyProto(proto);
    gcTop = gfLazy.prev;
  }
  if (!proto->isStrict && !proto->isArrow && !isTag(thisVal, TAG_OBJ)) {
    proto->sawNonObjThis = true;
    if (!isObjectLike(thisVal))
      thisVal = coerceSloppyThis(thisVal);
  }
  if (proto->suspends()) {
    JSVal gRoots[4] = {fromPtr(TAG_FUNC, cl), thisVal, JS_UNDEF, JS_UNDEF};
    GcFrame gfGen{gcTop, gRoots, 4};
    gcTop = &gfGen;
    const JSVal* vbase = vstack.data();
    bool argsInVstack = args && args >= vbase && args < vbase + vstack.size();
    GcFrame gfArgs{gcTop, const_cast<JSVal*>(args), (!argsInVstack && args) ? argc : 0};
    if (!argsInVstack && args && argc)
      gcTop = &gfArgs;
    maybeGC();
    bool isAG = proto->isGen && proto->isAsync;
    if (isAG && !asyncIterInited)
      ensureAsyncIterator();
    JSObject* gObj = newObject(0, objProto);
    gRoots[2] = fromPtr(TAG_OBJ, gObj);
    auto* gp = attachRecord<JSGenObj, NK_GEN>(gObj);
    gp->cl = cl;
    gp->thisVal = thisVal;
    gp->isAsync = proto->isAsync;
    gp->isAsyncGen = isAG;
    if (proto->isAsync && proto->callScope == kAnyScope)
      gp->scope = curScope;
    buffer([&] { return gp->locals.growIn(arrDataPool, (u32)(proto->nlocals + proto->jitGenStack)); });
    gp->locals.assign(proto->nlocals, JS_UNDEF);
    for (u32 i = 0; i < proto->nparams && i < argc; i++)
      gp->locals[i] = args[i];
    if ((proto->hasRest || proto->hasArguments) && argc > 0)
      gp->rare().restArgs.assign(args, args + argc);
    if (proto->isAsync && !proto->isGen) {
      JSObject* pObj = newPromise();
      gp->promiseObj = pObj;
      JSVal pv = fromPtr(TAG_OBJ, pObj);
      gRoots[3] = pv;
      stepAsync(gObj, RESUME_NEXT, JS_UNDEF);
      gcTop = gfGen.prev;
      return pv;
    }
    if (proto->bindsAtCall) {
      gp->binding = true;
      stepGen(gObj, RESUME_NEXT, JS_UNDEF);
      gp->binding = false;
    }
    // What a function of the host makes belongs to its caller
    const bool ofHost = proto->callScope == kAnyScope;
    const JSVal pv = ofHost ? JS_UNDEF : getProp(gRoots[0], propPrototype);
    const JSIntrinsics& in = ofHost ? *this : intrinsics(realmOfFunc(cl));
    setProtoOfNew(gObj, isObjectLike(pv) ? pv : fromPtr(TAG_OBJ, isAG ? in.asyncGenProto : in.genProto));
    gcTop = gfGen.prev;
    return gRoots[2];
  }
  if (jitEnabled && canJitTry(proto) && mayRunCompiled(proto)) {
    if (__builtin_expect(jitCodeReady(), 0))
      installAsyncJit();
    bool isTinyLeaf = !proto->isCtor && !proto->isMethod && proto->propICs.empty() && proto->callICs.empty() && proto->code.size() <= 24u;
    ++proto->callCount;
    const u32 due = jitWorkDue();
    bool ready = due               ? proto->callCount + proto->totalBackedges >= due
                 : proto->hasLoops ? (proto->callCount >= 2 &&
                                      (proto->totalBackedges >= (proto->isCtor ? 4096u : 200u) ||
                                       proto->callCount >= (proto->isCtor ? 1024u : 128u)))
                                   : (proto->callCount >= (proto->hasHoClosure ? 32u : (isTinyLeaf ? 128u : 512u)));
    if (!proto->jitEntry && !proto->jitTried && proto->id > 0) {
      bool isLargeApp = (protos.size() >= 600u);
      if (ready && !proto->asyncQueued) {
        bool syncTinyLeaf = !proto->hasLoops && proto->code.size() <= 16u && proto->callICs.empty() &&
                            proto->propICs.size() <= 3u && proto->elemICs.size() <= 1u;
        if (isLargeForJit()) {
          // With a program that is not large asks again after twice as many calls, so the functions called most come first
          if ((proto->hasLoops || (due ? (proto->callCount & 63u) == 0 : (proto->callCount & (proto->callCount - 1u)) == 0)) && !isOwnAsyncJitFull() && jitShareLeft()) {
            if (proto->hasTry && proto->hasLoops && proto->code.size() <= 256u)
              jitCompileBatch(proto, UINT32_MAX, false, 2, false, true);
            else
              jitCompileBatch(proto, UINT32_MAX, true, proto->code.size() < 2048u, false, true);
          }
        } else if (proto->hasTry && proto->hasLoops) {
          jitCompileBatch(proto, UINT32_MAX, false, 2, false, true);
        } else if (isLargeApp && !syncTinyLeaf && !verifyIr && !dumpIr && asyncJit.enabled) {
          if (!isOwnAsyncJitFull()) {
            bool directT2 = (!proto->hasLoops && proto->code.size() <= 64u) ||
                            ((proto->code.size() <= (proto->hasLoops ? 128u : 224u)) &&
                             asyncJit.pending.load(std::memory_order_relaxed) < asyncJit.maxPending() / 2u);
            jitCompileBatch(proto, UINT32_MAX, true, directT2 ? 2u : 0u, false, true);
          } else if (proto->callCount >= 2048u) {
            jitCompileBatch(proto, UINT32_MAX, false, 2, false, true);
          }
        } else {
          jitCompileBatch(proto, UINT32_MAX, false, 2, false, true);
        }
      } else if (!due && !proto->asyncQueued && !verifyIr && !dumpIr && asyncJit.enabled && !isOwnAsyncJitFull() &&
                 ((isLargeApp &&
                   ((proto->hasLoops && (proto->callCount >= 4u || proto->totalBackedges >= 64u)) ||
                    (!proto->hasLoops &&
                     proto->callCount >= (proto->code.size() >= 100u ? 16u : (proto->code.size() >= 32u ? 32u : 48u))))) ||
                  (!isLargeApp && !proto->isCtor && proto->code.size() >= 300u &&
                   ((proto->hasLoops && proto->callCount >= 8u) || (!proto->hasLoops && proto->callCount >= 64u))))) {
        // Under isLargeForJit(), only pre-warm large functions (>=300 bc) at Tier 1 so small/medium
        // functions do not spend jitShareMs on throwaway Tier-1 compiles before going straight to Tier 2.
        const bool largeJit = isLargeForJit();
        const bool okPre = !largeJit || (!proto->isCtor && proto->code.size() >= 300u &&
                                         ((proto->hasLoops && proto->callCount >= 8u) ||
                                          (!proto->hasLoops && proto->callCount >= 64u)) &&
                                         jitShareLeft());
        if (okPre) {
          u8 fastTier = (proto->hasLoops && proto->code.size() <= 4096u && protos.size() < 600u) ? 1u : 0u;
          jitCompileBatch(proto, UINT32_MAX, true, fastTier, false, true);
        }
      }
    } else if (proto->jitEntry && proto->jitTier > 0 && proto->jitTier < 3 && !proto->asyncQueued && !verifyIr && !dumpIr &&
               asyncJit.enabled && !isOwnAsyncJitFull() &&
               ((proto->jitTier == 1 && ((jitCompiles >= 48u || protos.size() >= 600u)
                                             ? (proto->tier1Hits >= (proto->hasLoops ? 64u : (protos.size() >= 600u ? 1536u : 512u)) ||
                                                proto->callCount >= (proto->hasLoops ? 64u : (protos.size() >= 600u ? 1536u : 512u)))
                                             : (protos.size() >= 480u
                                                    ? (proto->tier1Hits >= (proto->hasLoops ? 32u : 512u) || proto->callCount >= (proto->hasLoops ? 32u : 512u))
                                                    : (proto->callCount >= (proto->hasLoops ? 8u : 64u) || proto->tier1Hits >= (proto->hasLoops ? 8u : 32u))))) ||
                (proto->jitTier == 2 && !proto->jitTier3Tried && proto->hasLoops &&
                 (proto->callCount & 255u) == 0 &&
                 asyncJit.pending.load(std::memory_order_relaxed) < asyncJit.maxPending() / 2u &&
                 proto->callCount >= ((!proto->jitFastFixed && proto->nparams <= 6 && protos.size() < 480u)
                                          ? 32u
                                          : ((jitCompiles >= 48u || protos.size() >= 480u) ? 16384u : 4096u))))) {
      if (!isLargeForJit() || ((proto->callCount & 63u) == 0 && jitShareLeft())) {
        bool directT3Ta = (proto->jitTier == 1 && protos.size() >= 600u && isDirectT3Ta(proto));
        jitCompileBatch(proto, UINT32_MAX, true, directT3Ta ? 3u : (u8)(proto->jitTier + 1), false, true);
      }
    }
    if (proto->jitEntry) {
      callStack.emplace_back(proto, vmCurrentStackPtr() | 1);
      ++callDepth;
      JSVal r = proto->jitEntry(this, cl, thisVal, args, argc);
      --callDepth;
      if (!callStack.empty())
        callStack.pop_back();
      return r;
    }
  }

  size_t savedTop = vtop;
  size_t need = savedTop + 2 + proto->nlocals + 64;
  if (need > vstack.size()) {
    const JSVal* base = vstack.data();
    const bool inVstack = args && args >= base && args < base + vstack.size();
    const ptrdiff_t off = inVstack ? (args - base) : 0;
    vstack.resize(std::max(vstack.size() * 2, need), JS_UNDEF);
    if (inVstack)
      args = vstack.data() + off;
  }
  vstack[savedTop] = fromPtr(TAG_FUNC, cl);
  vstack[savedTop + 1] = thisVal;
  size_t locBase = savedTop + 2;
  for (u32 i = 0; i < proto->nlocals; i++)
    vstack[locBase + i] = (i < proto->nparams && i < argc) ? args[i] : JS_UNDEF;
  for (u32 i = 0; i < proto->nparams && i < 32; i++) {
    JSVal v = vstack[locBase + i];
    if (!isNum(v))
      proto->nonNumParamMask |= (1u << i);
    if (!isInt32Val(v))
      proto->nonIntParamMask |= (1u << i);
    if (!isTag(v, TAG_ARR) || (asPtr<JSArray>(v)->flags & ARR_NUM_GUARD_MASK))
      proto->nonNumArrParamMask |= (1u << i);
  }
  vtop = locBase + proto->nlocals;
  callStack.emplace_back(proto);
  ++callDepth;
  const JSVal* vbase = vstack.data();
  bool argsInVstack = args && args >= vbase && args < vbase + vstack.size();
  GcFrame gfExtraArgs{gcTop, const_cast<JSVal*>(args),
                      (!argsInVstack && args && argc > proto->nparams && (proto->hasRest || proto->hasArguments)) ? argc : 0};
  if (gfExtraArgs.count)
    gcTop = &gfExtraArgs;
  JSVal rv = interpret<false>(cl, thisVal, args, argc, nullptr, nullptr, nullptr, locBase, vtop, savedTop);
  if (gfExtraArgs.count)
    gcTop = gfExtraArgs.prev;
  --callDepth;
  if (!callStack.empty())
    callStack.pop_back();
  return rv;
}

bool hostHasOpenSSL() {
  static std::atomic<int> cached{-1};
  if (int c = cached.load(std::memory_order_relaxed); c >= 0)
    return c != 0;
  bool ok = false;
#ifndef RIVR_NO_DLOPEN
  if (void* hc = ::dlopen("libcrypto.so.3", RTLD_LAZY | RTLD_LOCAL)) {
    ok = true;
    ::dlclose(hc);
  } else if (void* hc2 = ::dlopen("libcrypto.so", RTLD_LAZY | RTLD_LOCAL)) {
    ok = true;
    ::dlclose(hc2);
  } else {
    (void)::dlerror();
  }
#endif
  cached = ok ? 1 : 0;
  return ok;
}

void JSRuntime::safeCleanupTier1() {
  if (!tier1)
    return;
  if (hostHasOpenSSL()) {
    cleanupTier1();
    return;
  }
  Tier1State* t = tier1;
  tier1 = nullptr;
  for (auto& w : t->fsWatches) {
    if (!w.closed && w.fd >= 0) {
      t->unwatchFd(w.fd);
      ::close(w.fd);
      w.fd = -1;
      closeFsWatchVnode(w);
      w.closed = true;
    }
  }
  for (const auto& kv : t->sigCounts)
    if (kv.second > 0)
      std::signal(kv.first, kv.first == SIGPIPE ? SIG_IGN : SIG_DFL);
  if (t->sigPipe[0] >= 0) {
    if (gTier1SigWriteFd == t->sigPipe[1])
      gTier1SigWriteFd = -1;
    t->unwatchFd(t->sigPipe[0]);
    ::close(t->sigPipe[0]);
    ::close(t->sigPipe[1]);
    t->sigPipe[0] = t->sigPipe[1] = -1;
  }
  if (t->epollFd >= 0) {
    ::close(t->epollFd);
    t->epollFd = -1;
  }
  t->subtleKeys.~unordered_map();
  t->tlsConns.~unordered_map();
  t->tlsCtxs.~unordered_map();
  t->ciphers.~unordered_map();
  t->fsWatches.~vector();
  t->watchedFds.~unordered_set();
  t->sigCounts.~unordered_map();
  ::operator delete(t);
}

// wantIdx: the units too, not only their number
JSRuntime::StrUtf16Info& JSRuntime::getStrUtf16Info(JSString* s, bool wantIdx) {
  U16FastEnt& fe = u16Fast[u16FastSlot(s)];
  if (fe.s == s && fe.info && (!wantIdx || fe.info->hasIdx))
    return *fe.info;
  const std::string_view sv = strView(s);
  auto [it, ins] = strUtf16Cache.try_emplace(s);
  StrUtf16Info& info = it->second;
  if (ins) {
    s->flags |= STR_HAS_U16;
    StrSlabPool::markDirty(s);
    info.utf16Len = (u32)vmUtf16Len(sv);
  }
  if (wantIdx && !info.hasIdx) {
    if (!info.index && !latin1Units(sv, info.utf16Len, info.latin1))
      info.index = std::make_unique<VmUtf16Index>(sv);
    info.hasIdx = true;
  }
  fe.s = s;
  fe.info = &info;
  fe.latin1 = info.latin1.empty() ? nullptr : info.latin1.data();
  fe.utf16Len = info.utf16Len;
  return info;
}

int32_t JSRuntime::strU16CharCodeAt(JSString* s, int64_t target) {
  if (target < 0)
    return -1;
  std::string_view sv = strView(s);
  if (s->flags & STR_ASCII)
    return (uint64_t)target < sv.size() ? (int32_t)(uint8_t)sv[(size_t)target] : -1;
  if (target == 0 && !sv.empty()) {
    const uint8_t* p = reinterpret_cast<const uint8_t*>(sv.data());
    uint8_t b0 = p[0];
    if (b0 < 0x80u)
      return (int32_t)b0;
    if (b0 >= 0xc2u && b0 < 0xe0u && sv.size() >= 2 && (p[1] & 0xc0u) == 0x80u)
      return (int32_t)(((b0 & 0x1fu) << 6) | (p[1] & 0x3fu));
    if ((b0 & 0xf0u) == 0xe0u && sv.size() >= 3 && (p[1] & 0xc0u) == 0x80u && (b0 != 0xe0u || p[1] >= 0xa0u) && (p[2] & 0xc0u) == 0x80u)
      return (int32_t)(((b0 & 0x0fu) << 12) | ((p[1] & 0x3fu) << 6) | (p[2] & 0x3fu));
  }
  if (s->len <= 32)
    return utf16CharCodeAt(sv, target);
  StrUtf16Info& info = getStrUtf16Info(s, true);
  if ((uint64_t)target >= info.utf16Len)
    return -1;
  if (!info.latin1.empty())
    return info.latin1[(size_t)target];
  if ((u32)target != info.lastU16)
    info.last = info.index->toByte((size_t)target);
  info.lastU16 = (u32)target + 1;
  return utf16UnitAt(sv, info.last, &info.last);
}
