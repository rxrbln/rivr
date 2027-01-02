// rivr - JavaScript functions, arrays, strings, numbers and errors
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "examples/vm/jsjit.h"

// --- Standard Builtins ---

[[gnu::noinline, gnu::cold]] JSVal natMathSumPrecise(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0 || isNullish(a[0]))
    rt->throwTypeError("Math.sumPrecise requires an iterable");
  JSVal iter = rt->getIterator(a[0]);
  JSVal nextFn = rt->getProp(iter, rt->propNext);
  if (!rt->isCallable(nextFn))
    rt->throwTypeError("Iterator .next is not a function");
  JSVal roots[2] = {iter, nextFn};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  auto addExp = [](std::vector<double>& p, double x) {
    size_t wi = 0;
    for (size_t i = 0; i < p.size(); i++) {
      double y = p[i];
      double hi = x + y;
      double lo = (std::fabs(x) >= std::fabs(y)) ? (y - (hi - x)) : (x - (hi - y));
      if (lo != 0.0)
        p[wi++] = lo;
      x = hi;
    }
    p.resize(wi);
    if (x != 0.0)
      p.push_back(x);
  };
  auto roundExp = [](const std::vector<double>& p) -> double {
    size_t i = p.size();
    double hi = 0.0, lo = 0.0;
    while (i > 0) {
      double x = hi, y = p[--i];
      hi = x + y;
      lo = y - (hi - x);
      if (lo != 0.0)
        break;
    }
    if (i > 0 && ((lo < 0.0 && p[i - 1] < 0.0) || (lo > 0.0 && p[i - 1] > 0.0))) {
      double y = lo * 2.0;
      double x = hi + y;
      if (y == x - hi)
        hi = x;
    }
    return hi;
  };
  std::vector<double> loP, hiP;
  bool hasNaN = false, hasPosInf = false, hasNegInf = false, allNegZero = true;
  constexpr double kHiThresh = 0x1p+512, kDown = 0x1p-512, kUp = 0x1p+512;
  for (;;) {
    JSVal step = rt->call(roots[1], roots[0], nullptr, 0);
    if (!isObjectLike(step)) {
      rt->gcTop = gf.prev;
      rt->throwIterResult(step);
    }
    if (isTruthy(rt->getProp(step, rt->propDone)))
      break;
    JSVal v = rt->getProp(step, rt->propValue);
    if (!isNum(v)) {
      rt->closeIterator(roots[0], true);
      rt->gcTop = gf.prev;
      rt->throwTypeError("Math.sumPrecise requires all elements to be numbers");
    }
    double x = asNum(v);
    if (std::isnan(x)) {
      hasNaN = true;
    } else if (std::isinf(x)) {
      if (x > 0.0)
        hasPosInf = true;
      else
        hasNegInf = true;
    } else if (x == 0.0) {
      if (!std::signbit(x))
        allNegZero = false;
    } else {
      allNegZero = false;
      if (!hasNaN && !hasPosInf && !hasNegInf) {
        if (std::fabs(x) >= kHiThresh) {
          addExp(hiP, x * kDown);
        } else {
          addExp(loP, x);
          if (!loP.empty() && std::fabs(loP.back()) >= kHiThresh) {
            double top = loP.back();
            loP.pop_back();
            addExp(hiP, top * kDown);
          }
        }
      }
    }
  }
  rt->gcTop = gf.prev;
  if (hasNaN || (hasPosInf && hasNegInf))
    return fromNum(std::nan(""));
  if (hasPosInf)
    return fromNum(INFINITY);
  if (hasNegInf)
    return fromNum(-INFINITY);
  if (hiP.empty() && loP.empty())
    return fromNum(allNegZero ? -0.0 : 0.0);
  double res = 0.0;
  if (hiP.empty()) {
    res = roundExp(loP);
  } else if (std::fabs(hiP.back()) < 0x1p+500) {
    for (double d : hiP)
      addExp(loP, d * kUp);
    res = roundExp(loP);
  } else {
    for (double d : loP)
      addExp(hiP, d * kDown);
    res = roundExp(hiP) * kUp;
  }
  return fromNum(res == 0.0 ? 0.0 : res);
}

// Array builtins
JSVal natArrayCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 1 && isNum(a[0])) {
    double d = asNum(a[0]);
    if (!std::isfinite(d) || d < 0.0 || d != std::trunc(d) || d > 4294967295.0)
      rt->throwRangeError("Invalid array length");
    u32 len = (u32)d;
    if (len > kMaxNewArr)
      return fromPtr(TAG_ARR, rt->newArrayOfLen(len));
    JSArray* arr = rt->newArray(len, false, len > 0, JS_HOLE);
    if (len > 0) {
      arr->flags |= ARR_SPARSE;
      arr->holeCount = len;
    }
    return fromPtr(TAG_ARR, arr);
  }
  u32 fl = 0;
  for (u32 i = 0; i < n; i++)
    fl |= arrValFlags(a[i]);
  JSArray* arr = rt->newArray(n, (fl & ARR_HAS_HEAP) != 0, false);
  arr->flags |= fl;
  for (u32 i = 0; i < n; i++)
    arr->data[i] = a[i];
  return fromPtr(TAG_ARR, arr);
}

// ECMA-262 CreateDataPropertyOrThrow for an element of an array or of what a species constructor gave
static void defineElem(JSRuntime* rt, JSVal to, uint64_t i, JSVal v) {
  if (isTag(to, TAG_ARR) && i < UINT32_MAX)
    return rt->arrDefineElem(asPtr<JSArray>(to), (u32)i, v);
  JSVal roots[3] = {to, v, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 3};
  rt->gcTop = &gf;
  roots[2] = makeDataDesc(rt, v, true, true, true);
  definePropertyCore(rt, to, fromNum((double)i), roots[2], true);
  rt->gcTop = gf.prev;
}

JSVal natArrayOf(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (isOwnArrayCtor(rt, th)) {
    JSVal lenV = fromNum((double)n);
    JSVal out = rt->construct(th, &lenV, 1);
    GcFrame gf{rt->gcTop, &out, 1};
    rt->gcTop = &gf;
    for (u32 i = 0; i < n; i++)
      defineElem(rt, out, i, a[i]);
    rt->setProp(out, rt->propLength, fromNum((double)n), nullptr, true);
    rt->gcTop = gf.prev;
    return out;
  }
  JSArray* arr = rt->newArray(n);
  for (u32 i = 0; i < n; i++)
    arr->data[i] = a[i];
  return fromPtr(TAG_ARR, JSRuntime::arrTyped(arr));
}

JSVal natArrPush(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (!isTag(th, TAG_ARR)) {
    th = arrThis(rt, th, "push");
    GcFrame gf{rt->gcTop, &th, 1};
    rt->gcTop = &gf;
    uint64_t len = toGenericLen(rt, th);
    if (len + n > 9007199254740991ULL)
      rt->throwTypeError("Invalid array length");
    for (u32 i = 0; i < n; i++)
      rt->setElem(th, fromNum((double)(len + i)), a[i], nullptr, true);
    rt->setProp(th, rt->propLength, fromNum((double)(len + n)), nullptr, true);
    rt->gcTop = gf.prev;
    return fromNum((double)(len + n));
  }
  JSArray* arr = asPtr<JSArray>(th);
  if (arr->flags & (ARR_FROZEN | ARR_LEN_NONWRITABLE | ARR_SEALED | ARR_NONEXT))
    rt->throwTypeError("Cannot add property to non-extensible or non-writable array");
  rt->invalidateArrVal(arr);
  if ((uint64_t)arr->len + n > 4294967295ULL)
    rt->throwRangeError("Invalid array length");
  if ((arr->flags & ARR_BIG_SPARSE) || (uint64_t)arr->len + n > kMaxDenseArr) {
    for (u32 i = 0; i < n; i++)
      rt->arrSetAt(arr, arr->len++, a[i]);
    return fromNum((double)arr->len);
  }
  if (arr->flags & ARR_I32) {
    bool allInt = true;
    for (u32 i = 0; i < n; i++)
      if (!isInt32Val(a[i])) {
        allInt = false;
        break;
      }
    if (allInt) {
      rt->arrEnsure(arr, arr->len + n);
      int32_t* dp = reinterpret_cast<int32_t*>(arr->data);
      for (u32 i = 0; i < n; i++)
        dp[arr->len++] = (int32_t)asNum(a[i]);
      return fromNum((double)arr->len);
    }
    rt->arrUnpackI32(arr);
  }
  rt->arrEnsure(arr, arr->len + n);
  for (u32 i = 0; i < n; i++) {
    arr->data[arr->len++] = a[i];
    arr->flags |= arrValFlags(a[i]);
    JSRuntime::wbArrVal(arr, a[i]);
  }
  return fromNum((double)arr->len);
}

JSVal natArrPop(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (!isTag(th, TAG_ARR) || rt->arrElemsRunScript(asPtr<JSArray>(th))) {
    th = arrThis(rt, th, "pop");
    GcFrame gfT{rt->gcTop, &th, 1};
    rt->gcTop = &gfT;
    uint64_t len = toGenericLen(rt, th);
    if (len == 0) {
      rt->setProp(th, rt->propLength, fromNum(0.0), nullptr, true);
      rt->gcTop = gfT.prev;
      return JS_UNDEF;
    }
    JSVal idxV = fromNum((double)(len - 1));
    JSVal roots[2] = {th, rt->getElem(th, idxV)};
    GcFrame gf{rt->gcTop, roots, 2};
    rt->gcTop = &gf;
    rt->delElem(th, idxV, true);
    rt->setProp(th, rt->propLength, fromNum((double)(len - 1)), nullptr, true);
    rt->gcTop = gfT.prev;
    return roots[1];
  }
  JSArray* arr = asPtr<JSArray>(th);
  if (arr->flags & (ARR_FROZEN | ARR_LEN_NONWRITABLE | ARR_SEALED))
    rt->throwTypeError("Cannot pop from frozen, sealed, or non-writable-length array");
  rt->invalidateArrVal(arr);
  if (!arr->len)
    return JS_UNDEF;
  if (!(arr->flags & ARR_SPARSE)) {
    u32 idx = --arr->len;
    return (arr->flags & ARR_I32) ? fromNum((double)reinterpret_cast<const int32_t*>(arr->data)[idx]) : arr->data[idx];
  }
  u32 idx = arr->len - 1;
  JSVal r = rt->isArrHole(arr, idx) ? JS_UNDEF : rt->arrGetAt(arr, idx);
  if (idx < arr->cap)
    rt->clearArrHole(arr, idx);
  else if (auto it = rt->arrSparse.find(arr); it != rt->arrSparse.end())
    it->second.erase(idx);
  arr->len = idx;
  return r;
}

JSVal natArrShift(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (!isTag(th, TAG_ARR) || (asPtr<JSArray>(th)->flags & ARR_NONEXT) || rt->arrElemsRunScript(asPtr<JSArray>(th))) {
    th = arrThis(rt, th, "shift");
    GcFrame gfT{rt->gcTop, &th, 1};
    rt->gcTop = &gfT;
    uint64_t len = toGenericLen(rt, th);
    if (len == 0) {
      rt->setProp(th, rt->propLength, fromNum(0.0), nullptr, true);
      rt->gcTop = gfT.prev;
      return JS_UNDEF;
    }
    JSVal roots[2] = {th, rt->getElem(th, fromNum(0.0))};
    GcFrame gf{rt->gcTop, roots, 2};
    rt->gcTop = &gf;
    for (uint64_t k = 1; k < len; k++) {
      JSVal fromV = fromNum((double)k), toV = fromNum((double)(k - 1));
      if (rt->evalBin(B_IN, fromV, th) == JS_TRUE)
        rt->setElem(th, toV, rt->getElem(th, fromV), nullptr, true);
      else
        rt->delElem(th, toV, true);
    }
    rt->delElem(th, fromNum((double)(len - 1)), true);
    rt->setProp(th, rt->propLength, fromNum((double)(len - 1)), nullptr, true);
    rt->gcTop = gfT.prev;
    return roots[1];
  }
  JSArray* arr = asPtr<JSArray>(th);
  if (arr->flags & (ARR_FROZEN | ARR_LEN_NONWRITABLE | ARR_SEALED))
    rt->throwTypeError("Cannot shift from frozen, sealed, or non-writable-length array");
  if (!arr->len)
    return JS_UNDEF;
  rt->invalidateArrVal(arr);
  if (arr->flags & ARR_BIG_SPARSE) {
    JSVal first = rt->isArrHole(arr, 0) ? JS_UNDEF : rt->arrGetAt(arr, 0);
    rt->arrSpliceSparse(arr, 0, 1, 0);
    return first;
  }
  if (arr->flags & ARR_SPARSE) {
    u32 len = arr->len;
    JSVal first = rt->isArrHole(arr, 0) ? JS_UNDEF : rt->arrGetAt(arr, 0);
    for (u32 k = 1; k < len; k++)
      if (rt->isArrHole(arr, k))
        rt->markArrHole(arr, k - 1);
      else
        rt->arrSetAt(arr, k - 1, rt->arrGetAt(arr, k));
    rt->clearArrHole(arr, len - 1);
    if (len - 1 < arr->cap)
      arr->data[len - 1] = JS_UNDEF;
    arr->len = len - 1;
    return first;
  }
  if (arr->flags & ARR_I32) {
    int32_t* dp = reinterpret_cast<int32_t*>(arr->data);
    JSVal r = fromNum((double)dp[0]);
    if (arr->len > 1)
      memmove(dp, dp + 1, (arr->len - 1) * sizeof(int32_t));
    arr->len--;
    return r;
  }
  JSVal r = arr->data[0];
  if (arr->len > 1)
    memmove(arr->data, arr->data + 1, (arr->len - 1) * sizeof(JSVal));
  arr->len--;
  return r;
}

JSVal natArrUnshift(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (!isTag(th, TAG_ARR) || rt->arrElemsRunScript(asPtr<JSArray>(th))) {
    th = arrThis(rt, th, "unshift");
    GcFrame gfT{rt->gcTop, &th, 1}, gf{&gfT, const_cast<JSVal*>(a), n};
    rt->gcTop = &gf;
    uint64_t len = toGenericLen(rt, th);
    if (n > 0) {
      if (len + n > 9007199254740991ULL)
        rt->throwTypeError("Invalid array length");
      for (uint64_t k = len; k > 0; k--) {
        JSVal fromV = fromNum((double)(k - 1)), toV = fromNum((double)(k - 1 + n));
        if (rt->evalBin(B_IN, fromV, th) == JS_TRUE)
          rt->setElem(th, toV, rt->getElem(th, fromV), nullptr, true);
        else
          rt->delElem(th, toV, true);
      }
      for (u32 j = 0; j < n; j++)
        rt->setElem(th, fromNum((double)j), a[j], nullptr, true);
    }
    rt->setProp(th, rt->propLength, fromNum((double)(len + n)), nullptr, true);
    rt->gcTop = gfT.prev;
    return fromNum((double)(len + n));
  }
  JSArray* arr = asPtr<JSArray>(th);
  if (arr->flags & (ARR_FROZEN | ARR_LEN_NONWRITABLE | ARR_SEALED | ARR_NONEXT))
    rt->throwTypeError("Cannot unshift onto non-extensible or non-writable array");
  rt->invalidateArrVal(arr);
  if ((uint64_t)arr->len + n > 4294967295ULL)
    rt->throwRangeError("Invalid array length");
  if (arr->flags & ARR_I32)
    rt->arrUnpackI32(arr);
  if ((arr->flags & ARR_BIG_SPARSE) || arr->len + n > kMaxDenseArr) {
    rt->arrSpliceSparse(arr, 0, 0, n);
    for (u32 i = 0; i < n; i++)
      rt->arrSetAt(arr, i, a[i]);
    return fromNum((double)arr->len);
  }
  rt->arrEnsure(arr, arr->len + n);
  if (arr->flags & ARR_SPARSE) {
    u32 len = arr->len;
    if (len && n)
      memmove(arr->data + n, arr->data, (size_t)len * sizeof(JSVal));
    for (u32 i = 0; i < n; i++)
      arr->data[i] = JS_HOLE;
    arr->holeCount += n;
    arr->len = len + n;
    for (u32 i = 0; i < n; i++)
      rt->arrSetAt(arr, i, a[i]);
    return fromNum((double)arr->len);
  }
  if (arr->len && n)
    memmove(arr->data + n, arr->data, arr->len * sizeof(JSVal));
  for (u32 i = 0; i < n; i++) {
    arr->data[i] = a[i];
    arr->flags |= arrValFlags(a[i]);
    JSRuntime::wbArrVal(arr, a[i]);
  }
  arr->len += n;
  return fromNum((double)arr->len);
}

JSVal natArrFill(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSVal roots[2] = {arrThis(rt, th, "fill"), n > 0 ? a[0] : JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  th = roots[0];
  JSVal val = roots[1];
  JSArray* arr = isTag(th, TAG_ARR) ? asPtr<JSArray>(th) : nullptr;
  const int64_t len = arr ? arr->len : (int64_t)toGenericLen(rt, th);
  const int64_t s = n > 1 && a[1] != JS_UNDEF ? clampIdx(idxFromNum(rt->toNumberVal(a[1])), len) : 0;
  const int64_t e = n > 2 && a[2] != JS_UNDEF ? clampIdx(idxFromNum(rt->toNumberVal(a[2])), len) : len;
  // The arguments may have changed the array
  if (!arr || arr->len != len || (arr->flags & (ARR_FROZEN | ARR_NONEXT)) || rt->arrElemsRunScript(arr)) {
    for (int64_t i = s; i < e; i++)
      rt->setElem(th, fromNum((double)i), val, nullptr, true);
    rt->gcTop = gf.prev;
    return th;
  }
  rt->gcTop = gf.prev;
  rt->invalidateArrVal(arr);
  if ((arr->flags & ARR_BIG_SPARSE) && s == 0 && e == len && len <= kMaxDenseArr) {
    rt->arrSparse.erase(arr);
    arr->len = arr->holeCount = 0;
    arr->flags &= ~(ARR_SPARSE | ARR_BIG_SPARSE);
    rt->arrEnsure(arr, (u32)len);
    arr->len = (u32)len;
  } else if (e - s > kMaxDenseArr) {
    rt->throwRangeError("Invalid array length");
  }
  if (arr->flags & ARR_I32) {
    if (s < e && isInt32Val(val)) {
      rt->arrEnsure(arr, (u32)e);
      int32_t iv = (int32_t)asNum(val);
      int32_t* dp = reinterpret_cast<int32_t*>(arr->data);
      for (int64_t i = s; i < e; i++)
        dp[i] = iv;
      return th;
    }
    if (s < e)
      rt->arrUnpackI32(arr);
  }
  if (s < e) {
    arr->flags |= arrValFlags(val);
    JSRuntime::wbArrVal(arr, val);
  }
  if (s == 0 && e == len && (arr->flags & ARR_SPARSE)) {
    arr->holeCount = 0;
    if (!(arr->flags & ARR_BIG_SPARSE))
      arr->flags &= ~ARR_SPARSE;
  }
  if (s < e && !(arr->flags & (ARR_BIG_SPARSE | ARR_SPARSE))) {
    rt->arrEnsure(arr, (u32)e);
    JSVal* dp = arr->data;
    for (int64_t i = s; i < e; i++)
      dp[i] = val;
    return th;
  }
  for (int64_t i = s; i < e; i++)
    rt->arrSetAt(arr, (u32)i, val);
  return th;
}

// SpeciesConstructor (ECMA-262 7.3.22), undefined for the built-in one
JSVal speciesCtor(JSRuntime* rt, JSVal obj, JSClosure* builtin) {
  const JSVal own = fromPtr(TAG_FUNC, builtin), ctor = rt->getProp(obj, rt->propConstructor);
  if (ctor == JS_UNDEF || (ctor == own && !rt->customSpecies))
    return JS_UNDEF;
  if (!isObjectLike(ctor))
    rt->throwTypeError("The .constructor property is not an object");
  const JSVal species = rt->getProp(ctor, rt->propSymSpecies);
  if (isNullish(species) || species == own)
    return JS_UNDEF;
  if (!isConstructorVal(rt, species))
    rt->throwTypeError("object.constructor[Symbol.species] is not a constructor");
  return species;
}

JSVal arrSpeciesCreate(JSRuntime* rt, JSVal orig, uint64_t len, bool* plain) {
  if (plain)
    *plain = true;
  const JSArray* from = isTag(orig, TAG_ARR) ? asPtr<JSArray>(orig) : nullptr;
  const auto made = [&] {
    if (len > UINT32_MAX)
      rt->throwRangeError("Invalid array length");
    return fromPtr(TAG_ARR, rt->newArrayOfLen((u32)len, from));
  };
  if (!rt->isArrayVal(orig))
    return made();
  JSVal ctor = JS_UNDEF;
  // Mostly the array has nothing of its own, and the prototype its constructor as before
  if (from && !(from->flags & (ARR_CUSTOM_PROTO | ARR_HAS_PROPS)) && rt->arrCtorEpoch == rt->propProtoEp(rt->propConstructor)) {
    if (!rt->customSpecies)
      return made();
    ctor = fromPtr(TAG_FUNC, rt->arrayCtor);
  } else {
    ctor = rt->getProp(orig, rt->propConstructor);
    if (from && ctor == fromPtr(TAG_FUNC, rt->arrayCtor) && rt->getObjProp(rt->arrProto, rt->propConstructor) == ctor && !rt->objHasOwnAcc(rt->arrProto, rt->propConstructor))
      rt->arrCtorEpoch = rt->propProtoEp(rt->propConstructor);
  }
  // That of another realm counts as none
  if (ctor == JS_UNDEF)
    return made();
  if (isTag(ctor, TAG_FUNC))
    if (const u32 realm = rt->realmOfFunc(asPtr<JSClosure>(ctor)); asPtr<JSClosure>(ctor) == rt->intrinsics(realm).arrayCtor && (realm != rt->curRealm || !rt->customSpecies))
      return made();
  if (!isObjectLike(ctor))
    rt->throwTypeError("object.constructor[Symbol.species] is not a constructor");
  const JSVal species = rt->getProp(ctor, rt->propSymSpecies);
  if (isNullish(species) || species == fromPtr(TAG_FUNC, rt->arrayCtor))
    return made();
  if (!isConstructorVal(rt, species))
    rt->throwTypeError("object.constructor[Symbol.species] is not a constructor");
  if (plain)
    *plain = false;
  const JSVal lenV = fromNum((double)len);
  return rt->construct(species, &lenV, 1);
}

[[gnu::noinline]] JSVal natArrSlice(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (isNullish(th))
    rt->throwTypeError("Array.prototype.slice called on null or undefined");
  if (!isObjectLike(th))
    th = rt->boxPrimitive(th);
  JSArray* arr = isTag(th, TAG_ARR) ? asPtr<JSArray>(th) : nullptr;
  const int64_t len = arr ? arr->len : (int64_t)toGenericLen(rt, th);
  int64_t s = n > 0 && a[0] != JS_UNDEF ? clampIdx(idxFromNum(rt->toNumberVal(a[0])), len) : 0;
  int64_t e = n > 1 && a[1] != JS_UNDEF ? clampIdx(idxFromNum(rt->toNumberVal(a[1])), len) : len;
  const int64_t all = e > s ? e - s : 0;
  bool plain = false;
  JSVal outV = arrSpeciesCreate(rt, th, (uint64_t)all, &plain);
  JSVal roots[2] = {th, outV};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  // The arguments and the constructor may have changed the array
  if (plain && arr && arr->len >= e && !rt->arrElemsRunScript(arr)) {
    JSArray* res = asPtr<JSArray>(outV);
    const u32 cnt = (u32)all;
    if (!((arr->flags | res->flags) & ARR_BIG_SPARSE)) {
      rt->arrEnsure(res, cnt);
      res->len = cnt;
      bool hasHoles = (arr->flags & ARR_SPARSE) != 0;
      u32 us = (u32)s;
      if (!hasHoles && !(arr->flags & ARR_I32) && us + cnt <= arr->cap) {
        if (cnt)
          std::memcpy(res->data, arr->data + us, (size_t)cnt * sizeof(JSVal));
        u32 cpFl = arr->flags & (ARR_HAS_HEAP | ARR_HAS_NON_NUM | ARR_HAS_NON_INT);
        res->flags = (res->flags & ~(ARR_HAS_HEAP | ARR_HAS_NON_NUM | ARR_HAS_NON_INT)) | cpFl;
        if (cpFl & ARR_HAS_HEAP)
          ArraySlabPool::writeBarrier(res);
      } else if (!hasHoles && (arr->flags & ARR_I32) && us + cnt <= arr->cap) {
        const int32_t* src = reinterpret_cast<const int32_t*>(arr->data) + us;
        JSVal* dst = res->data;
        for (u32 i = 0; i < cnt; i++)
          dst[i] = fromNum((double)src[i]);
        res->flags &= ~(ARR_HAS_HEAP | ARR_HAS_NON_NUM | ARR_HAS_NON_INT);
      } else if (hasHoles && !(arr->flags & ARR_I32) && us + cnt <= arr->cap) {
        const JSVal* src = arr->data + us;
        JSVal* dst = res->data;
        u32 holes = 0;
        for (u32 i = 0; i < cnt; i++) {
          JSVal v = src[i];
          dst[i] = v;
          holes += (v == JS_HOLE);
        }
        res->holeCount = holes;
        u32 cpFl = arr->flags & (ARR_HAS_HEAP | ARR_HAS_NON_NUM | ARR_HAS_NON_INT);
        res->flags = (res->flags & ~(ARR_HAS_HEAP | ARR_HAS_NON_NUM | ARR_HAS_NON_INT)) | cpFl | (holes ? ARR_SPARSE : 0u);
        if (cpFl & ARR_HAS_HEAP)
          ArraySlabPool::writeBarrier(res);
      } else {
        for (u32 i = 0; i < cnt; i++) {
          u32 idx = us + i;
          if (hasHoles && rt->isArrHole(arr, idx)) {
            res->data[i] = JS_UNDEF;
            rt->markArrHole(res, i);
          } else {
            res->data[i] = rt->arrGetAt(arr, idx);
            res->flags |= arrValFlags(res->data[i]);
            JSRuntime::wbArrVal(res, res->data[i]);
          }
        }
      }
    } else {
      rt->arrSetHoles(res, cnt);
      if (arr->flags & ARR_BIG_SPARSE) {
        u32 dEnd = std::min<u32>(arr->cap, (u32)e);
        for (u32 idx = (u32)s; idx < dEnd; idx++)
          if (arr->data[idx] != JS_HOLE)
            rt->arrSetAt(res, idx - (u32)s, arr->data[idx]);
        auto it = rt->arrSparse.find(arr);
        if (it != rt->arrSparse.end()) {
          for (const auto& kv : it->second)
            if ((int64_t)kv.first >= s && (int64_t)kv.first < e)
              rt->arrSetAt(res, kv.first - (u32)s, kv.second);
        }
      }
    }
    rt->gcTop = gf.prev;
    return outV;
  }
  if (plain)
    rt->arrSetHoles(asPtr<JSArray>(outV), (u32)all);
  for (int64_t i = 0; i < all; i++) {
    JSVal iv = fromNum((double)(s + i)), ev;
    if (arr && s + i < arr->len && !rt->isArrHole(arr, (u32)(s + i)) && !rt->arrElemsRunScript(arr))
      ev = rt->arrGetAt(arr, (u32)(s + i));
    else if (rt->evalBin(B_IN, iv, th) == JS_TRUE)
      ev = rt->getElem(th, iv);
    else
      continue;
    defineElem(rt, outV, (uint64_t)i, ev);
  }
  rt->setProp(outV, rt->propLength, fromNum((double)all), nullptr, true);
  rt->gcTop = gf.prev;
  return outV;
}

JSVal natArrJoin(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (isNullish(th))
    rt->throwTypeError("Array.prototype.join called on null or undefined");
  if (!isTag(th, TAG_ARR)) {
    uint64_t len = toGenericLen(rt, th);
    std::string sep = (n > 0 && a[0] != JS_UNDEF) ? rt->toString(a[0]) : ",";
    if (len == 0)
      return fromPtr(TAG_STR, rt->emptyStr);
    if (len > 16777216ULL || (len > 1 && (len - 1) * sep.size() > 67108864ULL))
      rt->throwRangeError("Invalid string length");
    std::string out;
    for (uint64_t i = 0; i < len; i++) {
      if (i && !sep.empty())
        out.append(sep);
      JSVal v = rt->getElem(th, fromNum((double)i));
      if (!isNullish(v))
        out += rt->toText(v);
      if (out.size() > 67108864u)
        rt->throwRangeError("Invalid string length");
    }
    return fromPtr(TAG_STR, rt->newString(out));
  }
  JSArray* arr = asPtr<JSArray>(th);
  for (JSArray* act : rt->joinActive)
    if (act == arr)
      return fromPtr(TAG_STR, rt->emptyStr);
  std::string sep = (n > 0 && a[0] != JS_UNDEF) ? rt->toString(a[0]) : ",";
  if (arr->len == 0)
    return fromPtr(TAG_STR, rt->emptyStr);
  if (arr->len > 16777216u || (arr->len > 1 && (uint64_t)(arr->len - 1) * sep.size() > 67108864ULL))
    rt->throwRangeError("Invalid string length");
  struct JoinGuard {
    std::vector<JSArray*>& v;
    ~JoinGuard() { v.pop_back(); }
  };
  rt->joinActive.push_back(arr);
  JoinGuard jg{rt->joinActive};
  size_t est = arr->len > 1 ? (size_t)(arr->len - 1) * sep.size() : 0;
  if (!(arr->flags & (ARR_BIG_SPARSE | ARR_I32))) {
    for (u32 i = 0; i < arr->len; i++) {
      JSVal v = arr->data[i];
      if (isTag(v, TAG_STR))
        est += asPtr<JSString>(v)->len;
    }
  }
  if (est > 67108864u)
    rt->throwRangeError("Invalid string length");
  std::string out;
  out.reserve(est);
  for (u32 i = 0; i < arr->len; i++) {
    if (i && !sep.empty())
      out.append(sep);
    JSVal v = rt->arrRead(arr, i);
    if (isTag(v, TAG_STR)) {
      JSString* s = asPtr<JSString>(v);
      if (__builtin_expect(s->flags & STR_ROPE, 0))
        rt->flattenRope(s);
      out.append(s->data, s->len);
    } else if (!isNullish(v)) {
      out += rt->toText(v);
    }
    if (out.size() > 67108864u)
      rt->throwRangeError("Invalid string length");
  }
  return fromPtr(TAG_STR, rt->newString(out));
}

// Single shared O(n log n) bottom-up stable merge sort over indices (replaces 3 std::stable_sort instantiations).
[[gnu::noinline, gnu::cold]] void stableSortIndices(JSRuntime* rt, std::vector<size_t>& idx, bool (*less)(void*, size_t, size_t),
                                                           void* ud) {
  size_t n = idx.size();
  if (n <= 1)
    return;
  OnFrame<std::vector<size_t>> tmp(rt, n);
  for (size_t w = 1; w < n; w <<= 1) {
    for (size_t l = 0; l < n; l += (w << 1)) {
      size_t m = std::min(l + w, n), r = std::min(l + (w << 1), n);
      size_t i = l, j = m, k = l;
      while (i < m && j < r)
        tmp[k++] = less(ud, idx[j], idx[i]) ? idx[j++] : idx[i++];
      while (i < m)
        tmp[k++] = idx[i++];
      while (j < r)
        tmp[k++] = idx[j++];
    }
    idx.swap(tmp);
  }
}

[[gnu::noinline, gnu::cold]] void stableSortVals(JSRuntime* rt, std::vector<JSVal>& vals, bool (*cmp)(void*, JSVal, JSVal),
                                                        void* ud) {
  size_t n = vals.size();
  OnFrame<std::vector<size_t>> idx(rt, n);
  for (size_t i = 0; i < n; i++)
    idx[i] = i;
  struct Ctx {
    const std::vector<JSVal>* vals;
    bool (*cmp)(void*, JSVal, JSVal);
    void* ud;
  } ctx{&vals, cmp, ud};
  stableSortIndices(rt, idx, [](void* p, size_t a, size_t b) {
    auto* c = static_cast<Ctx*>(p);
    return c->cmp(c->ud, (*c->vals)[a], (*c->vals)[b]); }, &ctx);
  std::vector<JSVal> out(n);
  for (size_t i = 0; i < n; i++)
    out[i] = vals[idx[i]];
  vals.swap(out);
}

[[gnu::noinline, gnu::cold]] JSVal natArrSort(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (isNullish(th))
    rt->throwTypeError("Array.prototype.sort called on null or undefined");
  const JSVal cmp = n ? rt->asFunc(a[0]) : JS_UNDEF;
  if (n && a[0] != JS_UNDEF && cmp == JS_UNDEF)
    rt->throwTypeError("The comparison function must be either a function or undefined");
  if (!isTag(th, TAG_ARR) || rt->arrElemsRunScript(asPtr<JSArray>(th)))
    return arrLikeSort(rt, th, a, n);
  JSArray* arr = asPtr<JSArray>(th);
  const u32 len = arr->len;
  if (len <= 1)
    return th;
  rt->invalidateArrVal(arr);
  JSVal roots[2] = {th, cmp};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  if (arr->flags & ARR_I32)
    rt->arrUnpackI32(arr);
  bool sparse = (arr->flags & (ARR_SPARSE | ARR_BIG_SPARSE)) != 0 || arr->len > arr->cap;
  u32 nUndef = 0, nVals = 0;
  OnFrame<std::vector<JSVal>> vals(rt);
  if (arr->flags & ARR_BIG_SPARSE) {
    u32 dense = std::min(arr->len, arr->cap);
    for (u32 i = 0; i < dense; i++) {
      if ((arr->flags & ARR_SPARSE) && rt->isArrHole(arr, i))
        continue;
      if (arr->data[i] == JS_UNDEF)
        nUndef++;
      else
        vals.push_back(arr->data[i]);
    }
    auto sit = rt->arrSparse.find(arr);
    if (sit != rt->arrSparse.end()) {
      for (auto& kv : sit->second) {
        if (kv.first >= arr->len)
          continue;
        if (kv.second == JS_UNDEF)
          nUndef++;
        else
          vals.push_back(kv.second);
      }
    }
  } else {
    vals.reserve(std::min(arr->len, arr->cap));
    for (u32 i = 0; i < arr->len; i++)
      if (sparse && rt->isArrHole(arr, i))
        continue;
      else if (arr->data[i] == JS_UNDEF)
        nUndef++;
      else
        vals.push_back(arr->data[i]);
  }
  nVals = (u32)vals.size();
  // The comparison may take the values out of the array
  OnFrame<std::vector<JSVal>> keep(rt, vals);
  GcFrame gfKeep{rt->gcTop, keep.data(), keep.size()};
  rt->gcTop = &gfKeep;
  if (nVals > 1) {
    if (isTag(cmp, TAG_FUNC)) {
      JSClosure* ccl = asPtr<JSClosure>(cmp);
      const JSRuntime::ScopeSwitch scope(rt, ccl);
      const bool compiled = ccl->proto && rt->mayRunCompiled(ccl->proto);
      if (compiled && !ccl->proto->jitEntry && !ccl->proto->jitTried && nVals >= 16 && rt->jitEnabled)
        rt->jitCompileBatch(ccl->proto, UINT32_MAX, false, 2, false, true);
      if (compiled && ccl->proto->jitFast && ccl->proto->jitFastFixed && ccl->proto->nparams == 2) {
        using Fn2 = JSVal (*)(JSRuntime*, JSClosure*, JSVal, JSVal, JSVal);
        Fn2 fn = reinterpret_cast<Fn2>(ccl->proto->jitFast);
        const JSRuntime::InCompiled in(rt);
        stableSortValsFn(rt, vals, [&](JSVal x, JSVal y) { return toNumber(fn(rt, ccl, JS_UNDEF, x, y)) < 0.0; });
      } else if (compiled && ccl->proto->jitEntry) {
        JitEntryFn fn = ccl->proto->jitEntry;
        const JSRuntime::InCompiled in(rt);
        stableSortValsFn(rt, vals, [&](JSVal x, JSVal y) {
          JSVal ca[2] = {x, y};
          return toNumber(fn(rt, ccl, JS_UNDEF, ca, 2)) < 0.0;
        });
      } else {
        stableSortValsFn(rt, vals, [&](JSVal x, JSVal y) {
          JSVal ca[2] = {x, y};
          return toNumber(rt->call(cmp, JS_UNDEF, ca, 2)) < 0.0;
        });
      }
    } else {
      bool allStr = true;
      for (u32 i = 0; i < nVals; i++)
        if (!isTag(vals[i], TAG_STR)) {
          allStr = false;
          break;
        }
      if (allStr) {
        stableSortValsFn(rt, vals, [](JSVal x, JSVal y) {
          return utf16Compare(strView(asPtr<JSString>(x)), strView(asPtr<JSString>(y))) < 0;
        });
      } else {
        std::vector<std::string> keys;
        keys.reserve(nVals);
        std::vector<size_t> idx(nVals);
        for (u32 i = 0; i < nVals; i++) {
          keys.push_back(rt->toString(vals[i]));
          idx[i] = i;
        }
        stableSortIndices(rt, idx, [](void* ud, size_t a, size_t b) {
          const auto& ks = *static_cast<const std::vector<std::string>*>(ud);
          return utf16Compare(ks[a], ks[b]) < 0; }, &keys);
        std::vector<JSVal> out(nVals);
        for (u32 i = 0; i < nVals; i++)
          out[i] = vals[idx[i]];
        vals.swap(out);
      }
    }
  }
  if (arr->flags & ARR_RE_MATCH)
    rt->materializeReMatchProps(arr);
  const u32 nItems = nVals + nUndef;
  if (arr->len != len || (arr->flags & (ARR_FROZEN | ARR_SEALED | ARR_NONEXT)) || rt->arrElemsRunScript(arr)) {
    for (u32 i = 0; i < nItems; i++)
      rt->setElem(th, fromNum((double)i), i < nVals ? vals[i] : JS_UNDEF, nullptr, true);
    std::vector<u32> rest;
    for (u32 i = nItems, dEnd = std::min({len, arr->len, arr->cap}); i < dEnd; i++)
      rest.push_back(i);
    if (auto it = rt->arrSparse.find(arr); it != rt->arrSparse.end())
      for (const auto& kv : it->second)
        if (kv.first >= nItems && kv.first < len)
          rest.push_back(kv.first);
    for (u32 i : rest)
      rt->delElem(th, fromNum((double)i), true);
    rt->gcTop = gf.prev;
    return th;
  }
  if (arr->flags & ARR_I32)
    rt->arrUnpackI32(arr);
  rt->invalidateArrVal(arr);
  for (JSVal v : vals)
    arr->flags |= arrValFlags(v);
  if (arr->flags & ARR_BIG_SPARSE) {
    rt->arrSparse.erase(arr);
    u32 dense = std::min(len, arr->cap);
    for (u32 i = 0; i < nItems; i++)
      rt->arrSetAt(arr, i, i < nVals ? vals[i] : JS_UNDEF);
    arr->holeCount = nItems < dense ? dense - nItems : 0;
    if (nItems < dense)
      std::fill(arr->data + nItems, arr->data + dense, JS_HOLE);
    rt->gcTop = gf.prev;
    return th;
  }
  for (u32 i = 0; i < nVals; i++) {
    arr->data[i] = vals[i];
    JSRuntime::wbArrVal(arr, vals[i]);
  }
  std::fill(arr->data + nVals, arr->data + nItems, JS_UNDEF);
  arr->holeCount = len - nItems;
  if (nItems < len) {
    arr->flags |= ARR_SPARSE;
    std::fill(arr->data + nItems, arr->data + len, JS_HOLE);
  } else {
    arr->flags &= ~ARR_SPARSE;
  }
  rt->gcTop = gf.prev;
  return th;
}

JSVal natArrMap(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (isNullish(th))
    rt->throwTypeError("Array.prototype.map called on null or undefined");
  if (!isObjectLike(th))
    th = rt->boxPrimitive(th);
  JSVal roots[4] = {th, JS_UNDEF, JS_UNDEF, n > 1 ? a[1] : JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 4};
  rt->gcTop = &gf;
  JSArray* const arr = isTag(th, TAG_ARR) ? asPtr<JSArray>(th) : nullptr;
  const uint64_t len = arr ? arr->len : toGenericLen(rt, th);
  const JSVal cb = roots[1] = n ? rt->asFunc(a[0]) : JS_UNDEF;
  if (cb == JS_UNDEF)
    rt->throwTypeError("Array.prototype.map callback is not a function");
  bool plain = false;
  const JSVal outV = roots[2] = arrSpeciesCreate(rt, th, len, &plain);
  JSClosure* const ccl = asPtr<JSClosure>(cb);
  if (arr)
    maybeJitArrCb(rt, ccl, (u32)len);
  JSArray* const out = plain ? asPtr<JSArray>(outV) : nullptr;  // that the callback can not reach
  const bool dense = plain && !(out->flags & ARR_BIG_SPARSE);
  if (dense) {
    rt->arrEnsure(out, (u32)len);
    out->len = (u32)len;
  }
  for (uint64_t i = 0; i < len; i++) {
    const JSVal iv = fromNum((double)i);
    JSVal el;
    if (arr && i < arr->len && !rt->arrElemsRunScript(arr) && !rt->isArrHole(arr, (u32)i)) {
      el = rt->arrGetAt(arr, (u32)i);
    } else if (rt->evalBin(B_IN, iv, th) == JS_TRUE) {
      el = rt->getElem(th, iv);
    } else {
      if (dense)
        rt->markArrHole(out, (u32)i);
      continue;
    }
    const JSVal mv = callArrCb3(rt, ccl, cb, el, iv, th, roots[3]);
    if (!dense) {
      defineElem(rt, outV, i, mv);
      continue;
    }
    out->data[i] = mv;
    out->flags |= arrValFlags(mv);
    JSRuntime::wbArrVal(out, mv);
  }
  if (dense)
    JSRuntime::arrTyped(out);
  rt->gcTop = gf.prev;
  return outV;
}

JSVal natArrFilter(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (isNullish(th))
    rt->throwTypeError("Array.prototype.filter called on null or undefined");
  const JSVal cb = n ? rt->asFunc(a[0]) : JS_UNDEF;
  if (cb == JS_UNDEF)
    rt->throwTypeError("Array.prototype.filter callback is not a function");
  JSVal thisArg = n > 1 ? a[1] : JS_UNDEF;
  if (!isTag(th, TAG_ARR)) {
    if (!isObjectLike(th))
      th = rt->boxPrimitive(th);
    uint64_t len = toGenericLen(rt, th);
    JSVal outV = arrSpeciesCreate(rt, th, 0);
    JSVal roots[4] = {th, cb, outV, thisArg};
    GcFrame gf{rt->gcTop, roots, 4};
    rt->gcTop = &gf;
    u32 outIdx = 0;
    for (uint64_t i = 0; i < len; i++) {
      JSVal iv = fromNum((double)i);
      if (rt->evalBin(B_IN, iv, th) != JS_TRUE)
        continue;
      JSVal el = rt->getElem(th, iv);
      JSVal ca[3] = {el, iv, th};
      if (isTruthy(rt->call(roots[1], thisArg, ca, 3)))
        rt->setElem(outV, fromNum((double)outIdx++), el, nullptr, true);
    }
    rt->gcTop = gf.prev;
    return outV;
  }
  JSArray* arr = asPtr<JSArray>(th);
  u32 len = arr->len;
  JSVal outV = arrSpeciesCreate(rt, th, 0);
  JSVal roots[4] = {th, cb, outV, thisArg};
  GcFrame gf{rt->gcTop, roots, 4};
  rt->gcTop = &gf;
  JSClosure* ccl = asPtr<JSClosure>(cb);
  maybeJitArrCb(rt, ccl, len);
  bool hasHoles = (arr->flags & ARR_SPARSE) != 0;
  u32 outIdx = 0;
  for (u32 i = 0; i < len; i++) {
    JSVal el;
    if (hasHoles && rt->isArrHole(arr, i)) {
      JSVal iv = fromNum((double)i);
      if (rt->evalBin(B_IN, iv, th) != JS_TRUE)
        continue;
      el = rt->getElem(th, iv);
    } else {
      el = rt->arrGetAt(arr, i);
    }
    if (isTruthy(callArrCb3(rt, ccl, roots[1], el, fromNum((double)i), th, thisArg))) {
      if (isTag(outV, TAG_ARR))
        rt->arrAppend(asPtr<JSArray>(outV), el);
      else
        rt->setElem(outV, fromNum((double)outIdx++), el, nullptr, true);
    }
  }
  rt->gcTop = gf.prev;
  return outV;
}

JSVal natArrReduce(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (isNullish(th))
    rt->throwTypeError("Array.prototype.reduce called on null or undefined");
  const JSVal cb = n ? rt->asFunc(a[0]) : JS_UNDEF;
  if (cb == JS_UNDEF)
    rt->throwTypeError("Array.prototype.reduce callback is not a function");
  JSVal initVal = (n >= 2) ? a[1] : JS_UNDEF;
  if (!isTag(th, TAG_ARR)) {
    if (!isObjectLike(th))
      th = rt->boxPrimitive(th);
    uint64_t len = toGenericLen(rt, th);
    uint64_t i = 0;
    JSVal acc = JS_UNDEF;
    if (n >= 2) {
      acc = initVal;
    } else {
      while (i < len && rt->evalBin(B_IN, fromNum((double)i), th) != JS_TRUE)
        i++;
      if (i >= len)
        rt->throwTypeError("Reduce of empty array with no initial value");
      acc = rt->getElem(th, fromNum((double)(i++)));
    }
    JSVal roots[3] = {th, cb, acc};
    GcFrame gf{rt->gcTop, roots, 3};
    rt->gcTop = &gf;
    for (; i < len; i++) {
      JSVal iv = fromNum((double)i);
      if (rt->evalBin(B_IN, iv, th) != JS_TRUE)
        continue;
      JSVal ca[4] = {roots[2], rt->getElem(th, iv), iv, th};
      roots[2] = rt->call(roots[1], JS_UNDEF, ca, 4);
    }
    rt->gcTop = gf.prev;
    return roots[2];
  }
  JSArray* arr = asPtr<JSArray>(th);
  u32 len = arr->len;
  bool hasHoles = (arr->flags & ARR_SPARSE) != 0;
  u32 i = 0;
  JSVal acc = JS_UNDEF;
  if (n >= 2) {
    acc = initVal;
  } else {
    while (i < len) {
      if (hasHoles && rt->isArrHole(arr, i)) {
        JSVal iv = fromNum((double)i);
        if (rt->evalBin(B_IN, iv, th) == JS_TRUE) {
          acc = rt->getElem(th, iv);
          i++;
          goto gotInit;
        }
        i++;
        continue;
      }
      acc = rt->arrGetAt(arr, i++);
      goto gotInit;
    }
    rt->throwTypeError("Reduce of empty array with no initial value");
  gotInit:;
  }
  JSVal roots[3] = {th, cb, acc};
  GcFrame gf{rt->gcTop, roots, 3};
  rt->gcTop = &gf;
  JSClosure* ccl = asPtr<JSClosure>(cb);
  maybeJitArrCb(rt, ccl, len);
  for (; i < len; i++) {
    JSVal el;
    if (hasHoles && rt->isArrHole(arr, i)) {
      JSVal iv = fromNum((double)i);
      if (rt->evalBin(B_IN, iv, th) != JS_TRUE)
        continue;
      el = rt->getElem(th, iv);
    } else {
      el = rt->arrGetAt(arr, i);
    }
    roots[2] = callArrCb4(rt, ccl, roots[1], roots[2], el, fromNum((double)i), th);
  }
  rt->gcTop = gf.prev;
  return roots[2];
}

JSVal natArrForEach(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (isNullish(th))
    rt->throwTypeError("Array.prototype.forEach called on null or undefined");
  const JSVal cb = n ? rt->asFunc(a[0]) : JS_UNDEF;
  if (cb == JS_UNDEF)
    rt->throwTypeError("Array.prototype.forEach callback is not a function");
  JSVal thisArg = n > 1 ? a[1] : JS_UNDEF;
  if (!isTag(th, TAG_ARR)) {
    JSVal roots[3] = {th, cb, thisArg};
    GcFrame gf{rt->gcTop, roots, 3};
    rt->gcTop = &gf;
    if (!isObjectLike(th)) {
      th = rt->boxPrimitive(th);
      roots[0] = th;
    }
    uint64_t len = toGenericLen(rt, th);
    for (uint64_t i = 0; i < len; i++) {
      JSVal iv = fromNum((double)i);
      if (rt->evalBin(B_IN, iv, th) != JS_TRUE)
        continue;
      JSVal ca[3] = {rt->getElem(th, iv), iv, th};
      rt->call(roots[1], thisArg, ca, 3);
    }
    rt->gcTop = gf.prev;
    return JS_UNDEF;
  }
  JSArray* arr = asPtr<JSArray>(th);
  u32 len = arr->len;
  JSVal roots[3] = {th, cb, thisArg};
  GcFrame gf{rt->gcTop, roots, 3};
  rt->gcTop = &gf;
  JSClosure* ccl = asPtr<JSClosure>(cb);
  maybeJitArrCb(rt, ccl, len);
  for (u32 i = 0; i < len; i++) {
    JSVal el;
    if (i >= arr->len || ((arr->flags & ARR_SPARSE) && rt->isArrHole(arr, i))) {
      JSVal iv = fromNum((double)i);
      if (rt->evalBin(B_IN, iv, th) != JS_TRUE)
        continue;
      el = rt->getElem(th, iv);
    } else {
      el = rt->arrGetAt(arr, i);
    }
    callArrCb3(rt, ccl, roots[1], el, fromNum((double)i), th, thisArg);
  }
  rt->gcTop = gf.prev;
  return JS_UNDEF;
}

// The element of an array or what is like one, if there is one
bool elemIfAny(JSRuntime* rt, JSVal th, int64_t i, JSVal& v) {
  if (isTag(th, TAG_ARR)) {
    JSArray* arr = asPtr<JSArray>(th);
    if (i < arr->len && !rt->arrElemsRunScript(arr)) {
      if (rt->isArrHole(arr, (u32)i))
        return false;
      v = rt->arrGetAt(arr, (u32)i);
      return true;
    }
  }
  const JSVal iv = fromNum((double)i);
  if (rt->evalBin(B_IN, iv, th) != JS_TRUE)
    return false;
  v = rt->getElem(th, iv);
  return true;
}

JSVal natArrIndexOf(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (isNullish(th))
    rt->throwTypeError("Array.prototype.indexOf called on null or undefined");
  JSVal target = n > 0 ? a[0] : JS_UNDEF;
  if (!isTag(th, TAG_ARR)) {
    if (!isObjectLike(th))
      th = rt->boxPrimitive(th);
    uint64_t len = toGenericLen(rt, th);
    if (len == 0)
      return fromNum(-1.0);
    double fd = (n > 1 && a[1] != JS_UNDEF) ? rt->toNumberVal(a[1]) : 0.0;
    int64_t s = std::isnan(fd) ? 0 : (fd < 0 ? std::max<int64_t>(0, (int64_t)len + (int64_t)std::trunc(fd)) : (int64_t)std::min<double>(std::trunc(fd), (double)len));
    for (uint64_t i = (uint64_t)s; i < len; i++) {
      JSVal iv = fromNum((double)i);
      if (rt->evalBin(B_IN, iv, th) == JS_TRUE && rt->evalBin(B_SEQ, rt->getElem(th, iv), target) == JS_TRUE)
        return iv;
    }
    return fromNum(-1.0);
  }
  JSArray* arr = asPtr<JSArray>(th);
  u32 len = arr->len;
  if (len == 0)
    return fromNum(-1.0);
  double fd = (n > 1 && a[1] != JS_UNDEF) ? rt->toNumberVal(a[1]) : 0.0;
  int64_t s = std::isnan(fd) ? 0 : clampIdx(idxFromNum(fd), len);
  for (int64_t i = s; i < len; i++) {
    // Script that ran since may have changed the array
    if (const int64_t end = std::min({len, arr->len, arr->cap}); i < end && !(arr->flags & (ARR_SPARSE | ARR_BIG_SPARSE)) && !rt->arrElemsRunScript(arr)) {
      i = findDense<1>(arr, i, end, target, false);
      if (i != end)
        return fromNum((double)i);
      if (i == len)
        break;
    }
    if (JSVal el; elemIfAny(rt, th, i, el) && rt->evalBin(B_SEQ, el, target) == JS_TRUE)
      return fromNum((double)i);
  }
  return fromNum(-1.0);
}

JSVal natArrIncludes(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSVal target = n > 0 ? a[0] : JS_UNDEF;
  if (!isTag(th, TAG_ARR)) {
    uint64_t len = toGenericLen(rt, th);
    if (len == 0)
      return JS_FALSE;
    double fd = (n > 1 && a[1] != JS_UNDEF) ? rt->toNumberVal(a[1]) : 0.0;
    int64_t s = std::isnan(fd) ? 0 : (fd < 0 ? std::max<int64_t>(0, (int64_t)len + (int64_t)std::trunc(fd)) : (int64_t)std::min<double>(std::trunc(fd), (double)len));
    for (uint64_t i = (uint64_t)s; i < len; i++)
      if (jsSameValueZero(rt->getElem(th, fromNum((double)i)), target))
        return JS_TRUE;
    return JS_FALSE;
  }
  JSArray* arr = asPtr<JSArray>(th);
  u32 len = arr->len;
  double fd = (n > 1 && a[1] != JS_UNDEF) ? rt->toNumberVal(a[1]) : 0.0;
  int64_t s = std::isnan(fd) ? 0 : clampIdx(idxFromNum(fd), len);
  for (int64_t i = s; i < len; i++) {
    if (const int64_t end = std::min({len, arr->len, arr->cap}); i < end && !(arr->flags & (ARR_SPARSE | ARR_BIG_SPARSE)) && !rt->arrElemsRunScript(arr)) {
      i = findDense<1>(arr, i, end, target, true);
      if (i != end)
        return JS_TRUE;
      if (i == len)
        break;
    }
    if (jsSameValueZero(rt->getElem(th, fromNum((double)i)), target))
      return JS_TRUE;
  }
  return JS_FALSE;
}

JSVal natArrReverse(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (isNullish(th))
    rt->throwTypeError("Array.prototype.reverse called on null or undefined");
  if (!isTag(th, TAG_ARR) || rt->arrElemsRunScript(asPtr<JSArray>(th))) {
    th = arrThis(rt, th, "reverse");
    JSVal roots[3] = {th, JS_UNDEF, JS_UNDEF};
    GcFrame gf{rt->gcTop, roots, 3};
    rt->gcTop = &gf;
    uint64_t len = toGenericLen(rt, th);
    uint64_t mid = len / 2;
    for (uint64_t lo = 0; lo < mid; lo++) {
      uint64_t hi = len - 1 - lo;
      JSVal loV = fromNum((double)lo), hiV = fromNum((double)hi);
      bool loEx = rt->evalBin(B_IN, loV, th) == JS_TRUE;
      JSVal loVal = roots[1] = loEx ? rt->getElem(th, loV) : JS_UNDEF;
      bool hiEx = rt->evalBin(B_IN, hiV, th) == JS_TRUE;
      JSVal hiVal = roots[2] = hiEx ? rt->getElem(th, hiV) : JS_UNDEF;
      if (loEx && hiEx) {
        rt->setElem(th, loV, hiVal, nullptr, true);
        rt->setElem(th, hiV, loVal, nullptr, true);
      } else if (!loEx && hiEx) {
        rt->setElem(th, loV, hiVal, nullptr, true);
        rt->delElem(th, hiV, true);
      } else if (loEx && !hiEx) {
        rt->delElem(th, loV, true);
        rt->setElem(th, hiV, loVal, nullptr, true);
      }
    }
    rt->gcTop = gf.prev;
    return th;
  }
  JSArray* arr = asPtr<JSArray>(th);
  if (arr->flags & ARR_FROZEN)
    rt->throwTypeError("Cannot reverse a frozen array");
  rt->invalidateArrVal(arr);
  if (arr->flags & ARR_RE_MATCH)
    rt->materializeReMatchProps(arr);
  if (arr->flags & ARR_BIG_SPARSE) {
    u32 len = arr->len, dense = std::min(len, arr->cap);
    std::vector<std::pair<u32, JSVal>> entries;
    for (u32 i = 0; i < dense; i++)
      if (!(arr->flags & ARR_SPARSE) || !rt->isArrHole(arr, i))
        entries.push_back({len - 1 - i, arr->data[i]});
    auto sit = rt->arrSparse.find(arr);
    if (sit != rt->arrSparse.end()) {
      for (auto& kv : sit->second)
        if (kv.first < len)
          entries.push_back({len - 1 - kv.first, kv.second});
      sit->second.clear();
    }
    std::fill(arr->data, arr->data + dense, JS_HOLE);
    arr->flags |= ARR_SPARSE;
    arr->holeCount = dense;
    for (auto& kv : entries)
      rt->arrSetAt(arr, kv.first, kv.second);
    return th;
  }
  if (arr->flags & ARR_SPARSE) {
    u32 len = arr->len, mid = len / 2;
    for (u32 lo = 0; lo < mid; lo++) {
      u32 hi = len - 1 - lo;
      bool loEx = !rt->isArrHole(arr, lo), hiEx = !rt->isArrHole(arr, hi);
      JSVal loVal = loEx ? rt->arrGetAt(arr, lo) : JS_UNDEF, hiVal = hiEx ? rt->arrGetAt(arr, hi) : JS_UNDEF;
      if (loEx && hiEx) {
        rt->arrSetAt(arr, lo, hiVal);
        rt->arrSetAt(arr, hi, loVal);
      } else if (!loEx && hiEx) {
        rt->arrSetAt(arr, lo, hiVal);
        rt->markArrHole(arr, hi);
      } else if (loEx && !hiEx) {
        rt->markArrHole(arr, lo);
        rt->arrSetAt(arr, hi, loVal);
      }
    }
    return th;
  }
  if (arr->flags & ARR_I32) {
    int32_t* dp = reinterpret_cast<int32_t*>(arr->data);
    for (u32 i = 0; i < arr->len / 2; i++)
      std::swap(dp[i], dp[arr->len - 1 - i]);
    return th;
  }
  for (u32 i = 0; i < arr->len / 2; i++)
    std::swap(arr->data[i], arr->data[arr->len - 1 - i]);
  return th;
}

[[gnu::noinline, gnu::cold]] JSVal natArrConcat(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (isNullish(th))
    rt->throwTypeError("Array.prototype.concat called on null or undefined");
  JSVal objTh = isObjectLike(th) ? th : rt->boxPrimitive(th);
  JSVal outV = arrSpeciesCreate(rt, objTh, 0);
  JSVal roots[2] = {objTh, outV};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  u32 outIdx = 0;
  auto pushOut = [&](JSVal el) {
    if (isTag(outV, TAG_ARR)) {
      JSArray* out = asPtr<JSArray>(outV);
      rt->arrEnsure(out, outIdx + 1);
      out->data[outIdx] = el;
      if (outIdx >= out->len)
        out->len = outIdx + 1;
      out->flags |= arrValFlags(el);
      JSRuntime::wbArrVal(out, el);
      outIdx++;
    } else {
      rt->setElem(outV, fromNum((double)outIdx++), el, nullptr, true);
    }
  };
  auto pushHole = [&]() {
    if (isTag(outV, TAG_ARR)) {
      JSArray* out = asPtr<JSArray>(outV);
      rt->arrEnsure(out, outIdx + 1);
      out->data[outIdx] = JS_UNDEF;
      rt->markArrHole(out, outIdx);
      if (outIdx >= out->len)
        out->len = outIdx + 1;
    }
    outIdx++;
  };
  auto isSpreadable = [&](JSVal v) -> bool {
    if (!isObjectLike(v))
      return false;
    JSVal sp = rt->getProp(v, rt->propSymIsConcatSpreadable);
    if (sp != JS_UNDEF)
      return isTruthy(sp);
    return rt->isArrayVal(v);
  };
  auto appendVal = [&](JSVal v) {
    if (isSpreadable(v)) {
      if (isTag(v, TAG_ARR)) {
        JSArray* src = asPtr<JSArray>(v);
        u32 len = src->len;
        if ((uint64_t)outIdx + len > kMaxDenseArr)
          rt->throwRangeError("Invalid array length");
        bool sparse = (src->flags & (ARR_SPARSE | ARR_BIG_SPARSE)) != 0;
        for (u32 i = 0; i < len; i++) {
          if (sparse && rt->isArrHole(src, i)) {
            JSVal iv = fromNum((double)i);
            if (rt->evalBin(B_IN, iv, v) == JS_TRUE)
              pushOut(rt->getElem(v, iv));
            else
              pushHole();
          } else {
            pushOut(rt->arrGetAt(src, i));
          }
        }
      } else {
        double ld = rt->toNumberVal(rt->getProp(v, rt->propLength));
        u32 len = (std::isnan(ld) || ld <= 0.0) ? 0u : (ld > (double)kMaxDenseArr ? kMaxDenseArr + 1 : (u32)std::trunc(ld));
        if ((uint64_t)outIdx + len > kMaxDenseArr)
          rt->throwRangeError("Invalid array length");
        for (u32 i = 0; i < len; i++) {
          JSVal iv = fromNum((double)i);
          if (rt->evalBin(B_IN, iv, v) == JS_TRUE)
            pushOut(rt->getElem(v, iv));
          else
            pushHole();
        }
      }
    } else {
      pushOut(v);
    }
  };
  appendVal(roots[0]);
  for (u32 i = 0; i < n; i++)
    appendVal(a[i]);
  if (isTag(outV, TAG_ARR))
    asPtr<JSArray>(outV)->len = outIdx;
  else
    rt->setProp(outV, rt->propLength, fromNum((double)outIdx), nullptr, true);
  rt->gcTop = gf.prev;
  return outV;
}

[[gnu::noinline, gnu::cold]] JSVal arrLikeSort(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  ArrLike c(rt, th, "sort");
  JSArray* vals = rt->newArray(0);
  c.roots[1] = fromPtr(TAG_ARR, vals);
  for (int64_t i = 0; i < c.len; i++)
    if (JSVal v; c.get(i, v))
      rt->arrAppend(vals, v);
  natArrSort(rt, c.roots[1], a, n);
  for (int64_t i = 0; i < vals->len; i++)
    c.set(i, rt->arrGetAt(vals, (u32)i));
  for (int64_t i = vals->len; i < c.len; i++)
    if (JSVal v; c.get(i, v))
      c.del(i);
  return c.done(c.self());
}

JSVal natArrAt(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (!isTag(th, TAG_ARR)) {
    ArrLike c(rt, th, "at");
    int64_t idx = n > 0 ? idxFromNum(rt->toNumberVal(a[0])) : 0;
    if (idx < 0)
      idx += c.len;
    return c.done(idx >= 0 && idx < c.len ? rt->getElem(c.self(), fromNum((double)idx)) : JS_UNDEF);
  }
  JSArray* arr = asPtr<JSArray>(th);
  const int64_t len = arr->len;
  int64_t idx = n > 0 ? idxFromNum(rt->toNumberVal(a[0])) : 0;
  if (idx < 0)
    idx += len;
  if (idx < 0 || idx >= len)
    return JS_UNDEF;
  if (idx >= arr->len || rt->arrElemsRunScript(arr) || rt->isArrHole(arr, (u32)idx))
    return rt->getElem(th, fromNum((double)idx));
  return rt->arrGetAt(arr, (u32)idx);
}

// Appends the elements of an array to the result, those of inner arrays in their place
void flattenInto(JSRuntime* rt, JSVal out, int64_t& at, JSVal src, double depth, JSVal fn, JSVal thisArg) {
  rt->checkStack();
  ArrLike c(rt, src, "flat", fn);
  for (int64_t i = 0; i < c.len; i++) {
    JSVal v;
    if (!c.get(i, v))
      continue;
    if (c.roots[2] != JS_UNDEF) {
      JSVal ca[3] = {v, fromNum((double)i), c.self()};
      v = rt->call(c.roots[2], thisArg, ca, 3);
    }
    c.roots[3] = v;
    if (depth > 0 && rt->isArrayVal(v)) {
      flattenInto(rt, out, at, v, depth - 1, JS_UNDEF, JS_UNDEF);
    } else {
      if (isTag(out, TAG_ARR) && at == asPtr<JSArray>(out)->len && asPtr<JSArray>(out)->len < kMaxDenseArr)
        rt->arrAppend(asPtr<JSArray>(out), v);
      else
        rt->setElem(out, fromNum((double)at), v, nullptr, true);
      at++;
    }
  }
  c.done(JS_UNDEF);
}

// Shared predicate/iteration loop for Array and TypedArray (modes: 0=forEach, 1=every, 2=some, 3=find, 4=findIndex, 5=findLast, 6=findLastIndex)
JSVal seqPredLoop(JSRuntime* rt, JSVal th, const JSVal* a, u32 n, bool isTa, int mode) {
  if (isNullish(th))
    rt->throwTypeError("Cannot convert undefined or null to object");
  if (isTa)
    taThis(rt, th, "method");
  const JSVal cb = n ? rt->asFunc(a[0]) : JS_UNDEF;
  if (cb == JS_UNDEF)
    rt->throwTypeError("Array predicate method requires a function");
  JSVal thisArg = n > 1 ? a[1] : JS_UNDEF;
  if (!isTa && !isObjectLike(th))
    th = rt->boxPrimitive(th);
  bool isArr = !isTa && isTag(th, TAG_ARR);
  uint64_t len = isTa ? asPtr<JSTypedArray>(th)->len : (isArr ? asPtr<JSArray>(th)->len : toGenericLen(rt, th));
  JSVal roots[3] = {th, cb, thisArg};
  GcFrame gf{rt->gcTop, roots, 3};
  rt->gcTop = &gf;
  bool rev = (mode == 5 || mode == 6);
  int64_t step = rev ? -1 : 1;
  if (isArr) {
    JSArray* arr = asPtr<JSArray>(th);
    bool hasHoles = (arr->flags & ARR_SPARSE) != 0;
    for (int64_t i = rev ? (int64_t)len - 1 : 0; rev ? (i >= 0) : (i < (int64_t)len); i += step) {
      JSVal el;
      if (hasHoles && rt->isArrHole(arr, (u32)i)) {
        if ((mode == 0 || mode == 1 || mode == 2) && rt->evalBin(B_IN, fromNum((double)i), th) != JS_TRUE)
          continue;
        el = rt->getElem(th, fromNum((double)i));
      } else {
        el = rt->arrGetAt(arr, (u32)i);
      }
      JSVal ca[3] = {el, fromNum((double)i), th};
      bool hit = isTruthy(rt->call(roots[1], thisArg, ca, 3));
      if (mode == 1) {
        if (!hit) {
          rt->gcTop = gf.prev;
          return JS_FALSE;
        }
      } else if (mode != 0 && hit) {
        rt->gcTop = gf.prev;
        if (mode == 2)
          return JS_TRUE;
        if (mode == 3 || mode == 5)
          return el;
        return fromNum((double)i);
      }
    }
  } else {
    for (int64_t i = rev ? (int64_t)len - 1 : 0; rev ? (i >= 0) : (i < (int64_t)len); i += step) {
      JSVal iv = fromNum((double)i);
      if (!isTa && (mode == 0 || mode == 1 || mode == 2) && rt->evalBin(B_IN, iv, th) != JS_TRUE)
        continue;
      JSVal el = rt->getElem(th, iv);
      JSVal ca[3] = {el, iv, th};
      bool hit = isTruthy(rt->call(roots[1], thisArg, ca, 3));
      if (mode == 1) {
        if (!hit) {
          rt->gcTop = gf.prev;
          return JS_FALSE;
        }
      } else if (mode != 0 && hit) {
        rt->gcTop = gf.prev;
        if (mode == 2)
          return JS_TRUE;
        if (mode == 3 || mode == 5)
          return el;
        return iv;
      }
    }
  }
  rt->gcTop = gf.prev;
  if (mode == 1)
    return JS_TRUE;
  if (mode == 2)
    return JS_FALSE;
  if (mode == 4 || mode == 6)
    return fromNum(-1.0);
  return JS_UNDEF;
}

// ECMA-262 Array.prototype.splice step by step, for arrays which script changes meanwhile
[[gnu::noinline, gnu::cold]] JSVal arrSpliceSteps(JSRuntime* rt, JSVal th, int64_t len, int64_t start, int64_t del, const JSVal* items, u32 ins, JSVal out, bool plain) {
  JSArray* removed = isTag(out, TAG_ARR) ? asPtr<JSArray>(out) : nullptr;
  if (plain)
    rt->arrSetHoles(removed, (u32)del);
  JSVal roots[2] = {th, out};
  GcFrame gfT{rt->gcTop, roots, 2}, gf{&gfT, const_cast<JSVal*>(items), ins};
  rt->gcTop = &gf;
  auto move = [&](int64_t from, int64_t to) {
    JSVal fromV = fromNum((double)from), toV = fromNum((double)to);
    if (rt->evalBin(B_IN, fromV, th) == JS_TRUE)
      rt->setElem(th, toV, rt->getElem(th, fromV), nullptr, true);
    else
      rt->delElem(th, toV, true);
  };
  for (int64_t i = 0; i < del; i++)
    if (JSVal iv = fromNum((double)(start + i)); rt->evalBin(B_IN, iv, th) == JS_TRUE) {
      const JSVal v = rt->getElem(th, iv);
      if (removed)
        rt->arrDefineElem(removed, (u32)i, v);
      else
        rt->setElem(out, fromNum((double)i), v, nullptr, true);
    }
  if (!plain)
    rt->setProp(out, rt->propLength, fromNum((double)del), nullptr, true);
  const int64_t newLen = len - del + ins;
  if (ins < del) {
    for (int64_t k = start; k < len - del; k++)
      move(k + del, k + ins);
    for (int64_t k = len; k > newLen; k--)
      rt->delElem(th, fromNum((double)(k - 1)), true);
  } else if (ins > del) {
    for (int64_t k = len - del; k > start; k--)
      move(k + del - 1, k + ins - 1);
  }
  for (u32 i = 0; i < ins; i++)
    rt->setElem(th, fromNum((double)(start + i)), items[i], nullptr, true);
  rt->setProp(th, rt->propLength, fromNum((double)newLen), nullptr, true);
  rt->gcTop = gfT.prev;
  return roots[1];
}

JSVal natArrSplice(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (!isTag(th, TAG_ARR)) {
    ArrLike c(rt, th, "splice");
    const int64_t start = n > 0 ? clampIdx(idxFromNum(rt->toNumberVal(a[0])), c.len) : 0;
    const int64_t del = n > 1 ? std::clamp<int64_t>(idxFromNum(rt->toNumberVal(a[1])), 0, c.len - start) : n ? c.len - start
                                                                                                             : 0;
    const u32 ins = n > 2 ? n - 2 : 0;
    if (c.len - del + ins > 9007199254740991LL)
      rt->throwTypeError("Invalid array length");
    if (del > (int64_t)UINT32_MAX)
      rt->throwRangeError("Invalid array length");
    bool plain = false;
    const JSVal out = arrSpeciesCreate(rt, c.self(), (u32)del, &plain);
    return c.done(arrSpliceSteps(rt, c.self(), c.len, start, del, a + (ins ? 2 : 0), ins, out, plain));
  }
  JSArray* arr = asPtr<JSArray>(th);
  if (arr->flags & (ARR_FROZEN | ARR_LEN_NONWRITABLE | ARR_SEALED))
    rt->throwTypeError("Cannot splice frozen, sealed, or non-writable-length array");
  int64_t len = arr->len;
  int64_t start = n > 0 ? clampIdx(idxFromNum(rt->toNumberVal(a[0])), len) : 0;
  int64_t del = 0;
  if (n == 0)
    del = 0;
  else if (n == 1)
    del = len - start;
  else {
    double d = rt->toNumberVal(a[1]);
    del = std::isnan(d) ? 0 : std::clamp<int64_t>(idxFromNum(d), 0, len - start);
  }
  u32 ins = n > 2 ? n - 2 : 0;
  if ((int64_t)len - del + ins > 4294967295LL)
    rt->throwRangeError("Invalid array length");
  bool plain = false;
  const JSVal out = arrSpeciesCreate(rt, th, (u32)del, &plain);
  // The arguments and the constructor may have changed the array
  if (!plain || arr->len != len || (arr->flags & (ARR_FROZEN | ARR_LEN_NONWRITABLE | ARR_SEALED | ARR_NONEXT)) ||
      rt->arrElemsRunScript(arr))
    return arrSpliceSteps(rt, th, len, start, del, a + (ins ? 2 : 0), ins, out, plain);
  if (arr->flags & ARR_I32)
    rt->arrUnpackI32(arr);
  rt->invalidateArrVal(arr);
  JSArray* removed = asPtr<JSArray>(out);
  if (!((arr->flags | removed->flags) & ARR_BIG_SPARSE)) {
    for (int64_t i = 0; i < del; i++) {
      JSVal v = arr->data[(size_t)(start + i)];
      if (v == JS_HOLE) {
        rt->markArrHole(removed, (u32)i);
        if (arr->holeCount > 0)
          arr->holeCount--;
      } else {
        removed->data[(size_t)i] = v;
      }
    }
  } else {
    rt->arrSetHoles(removed, (u32)del);
    for (int64_t i = start, dEnd = std::min<int64_t>(arr->cap, start + del); i < dEnd; i++)
      if (arr->data[i] != JS_HOLE)
        rt->arrSetAt(removed, (u32)(i - start), arr->data[i]);
    if (auto it = rt->arrSparse.find(arr); it != rt->arrSparse.end())
      for (const auto& kv : it->second)
        if ((int64_t)kv.first >= start && (int64_t)kv.first < start + del)
          rt->arrSetAt(removed, kv.first - (u32)start, kv.second);
  }
  u32 newLen = (u32)(len - del + ins);
  if ((arr->flags & ARR_BIG_SPARSE) || newLen > kMaxDenseArr) {
    rt->arrSpliceSparse(arr, (u32)start, (u32)del, ins);
    for (u32 i = 0; i < ins; i++)
      rt->arrSetAt(arr, (u32)start + i, a[2 + i]);
    return fromPtr(TAG_ARR, removed);
  }
  if (newLen > arr->cap)
    rt->arrEnsure(arr, newLen);
  int64_t tail = len - (start + del);
  if (tail > 0 && (int64_t)ins != del)
    memmove(arr->data + start + ins, arr->data + start + del, (size_t)tail * sizeof(JSVal));
  for (u32 i = 0; i < ins; i++) {
    arr->data[(size_t)start + i] = a[2 + i];
    arr->flags |= arrValFlags(a[2 + i]);
    JSRuntime::wbArrVal(arr, a[2 + i]);
  }
  if ((arr->flags & ARR_SPARSE) && arr->holeCount == 0 && !(arr->flags & ARR_BIG_SPARSE))
    arr->flags &= ~ARR_SPARSE;
  arr->len = newLen;
  return fromPtr(TAG_ARR, JSRuntime::arrTyped(removed));
}

JSVal natArrToSpliced(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  ArrCopy c(rt, th, "toSpliced");
  const int64_t start = n > 0 ? clampIdx(idxFromNum(rt->toNumberVal(a[0])), c.len) : 0;
  int64_t del = n == 1 ? c.len - start : 0;
  if (n > 1)
    del = std::clamp<int64_t>(idxFromNum(rt->toNumberVal(a[1])), 0, c.len - start);
  const int64_t ins = n > 2 ? n - 2 : 0;
  c.create(c.len - del + ins);
  int64_t w = 0;
  for (int64_t i = 0; i < start; i++)
    c.put(w++, c.get(i));
  for (int64_t i = 0; i < ins; i++)
    c.put(w++, a[2 + i]);
  for (int64_t i = start + del; i < c.len; i++)
    c.put(w++, c.get(i));
  return c.done();
}

JSVal natArrCopyWithin(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  th = arrThis(rt, th, "copyWithin");
  GcFrame gfT{rt->gcTop, &th, 1};
  rt->gcTop = &gfT;
  if (!isTag(th, TAG_ARR) || (asPtr<JSArray>(th)->flags & (ARR_SPARSE | ARR_BIG_SPARSE | ARR_I32 | ARR_FROZEN))) {
    uint64_t len = isTag(th, TAG_ARR) ? asPtr<JSArray>(th)->len : toGenericLen(rt, th);
    int64_t to = n > 0 && a[0] != JS_UNDEF ? clampIdx(idxFromNum(rt->toNumberVal(a[0])), (int64_t)len) : 0;
    int64_t from = n > 1 && a[1] != JS_UNDEF ? clampIdx(idxFromNum(rt->toNumberVal(a[1])), (int64_t)len) : 0;
    int64_t fin = n > 2 && a[2] != JS_UNDEF ? clampIdx(idxFromNum(rt->toNumberVal(a[2])), (int64_t)len) : (int64_t)len;
    int64_t cnt = std::min(fin - from, (int64_t)len - to);
    int64_t dir = 1;
    if (from < to && to < from + cnt) {
      dir = -1;
      from += cnt - 1;
      to += cnt - 1;
    }
    while (cnt > 0) {
      JSVal fromV = fromNum((double)from), toV = fromNum((double)to);
      if (rt->evalBin(B_IN, fromV, th) == JS_TRUE)
        rt->setElem(th, toV, rt->getElem(th, fromV), nullptr, true);
      else
        rt->delElem(th, toV, true);
      from += dir;
      to += dir;
      cnt--;
    }
    rt->gcTop = gfT.prev;
    return th;
  }
  JSArray* arr = asPtr<JSArray>(th);
  rt->invalidateArrVal(arr);
  int64_t len = arr->len;
  int64_t to = n > 0 && a[0] != JS_UNDEF ? clampIdx(idxFromNum(rt->toNumberVal(a[0])), len) : 0;
  int64_t from = n > 1 && a[1] != JS_UNDEF ? clampIdx(idxFromNum(rt->toNumberVal(a[1])), len) : 0;
  int64_t fin = n > 2 && a[2] != JS_UNDEF ? clampIdx(idxFromNum(rt->toNumberVal(a[2])), len) : len;
  int64_t cnt = std::min(fin - from, len - to);
  if (cnt > 0)
    memmove(arr->data + to, arr->data + from, (size_t)cnt * sizeof(JSVal));
  rt->gcTop = gfT.prev;
  return th;
}

JSVal natArrLastIndexOf(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (isNullish(th))
    rt->throwTypeError("Array.prototype.lastIndexOf called on null or undefined");
  if (!isObjectLike(th))
    th = rt->boxPrimitive(th);
  bool isArr = isTag(th, TAG_ARR), isTa = isTag(th, TAG_TYPED);
  uint64_t len = isArr ? asPtr<JSArray>(th)->len : (isTa ? asPtr<JSTypedArray>(th)->len : toGenericLen(rt, th));
  if (len == 0)
    return fromNum(-1.0);
  JSVal target = n > 0 ? a[0] : JS_UNDEF;
  int64_t s = (int64_t)len - 1;
  if (n > 1) {
    double d = rt->toNumberVal(a[1]);
    if (std::isnan(d))
      s = 0;
    else if (d < 0)
      s = (int64_t)len + idxFromNum(d);
    else
      s = std::min<int64_t>((int64_t)len - 1, idxFromNum(d));
  }
  if (isTa)  // elements that are gone are not found
    s = std::min<int64_t>(s, (int64_t)asPtr<JSTypedArray>(th)->len - 1);
  JSArray* arr = isArr ? asPtr<JSArray>(th) : nullptr;
  for (int64_t i = s; i >= 0; i--) {
    if (arr && i < std::min(arr->len, arr->cap) && !(arr->flags & (ARR_SPARSE | ARR_BIG_SPARSE)) && !rt->arrElemsRunScript(arr))
      return fromNum((double)findDense<-1>(arr, i, -1, target, false));
    if (JSVal el; elemIfAny(rt, th, i, el) && rt->evalBin(B_SEQ, el, target) == JS_TRUE)
      return fromNum((double)i);
  }
  return fromNum(-1.0);
}

JSVal natArrReduceRight(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  ArrLike c(rt, th, "reduceRight", n > 1 ? a[1] : JS_UNDEF);
  if (n < 1 || !JSRuntime::isCallableTarget(a[0]))
    rt->throwTypeError("Array.prototype.reduceRight callback is not a function");
  int64_t i = c.len - 1;
  if (n < 2) {
    while (i >= 0 && !c.get(i, c.roots[2]))
      i--;
    if (i-- < 0)
      rt->throwTypeError("Reduce of empty array with no initial value");
  }
  const bool isTa = isTag(c.self(), TAG_TYPED);
  for (; i >= 0; i--)
    if (JSVal v = JS_UNDEF; c.get(i, v) || isTa) {
      JSVal ca[4] = {c.roots[2], v, fromNum((double)i), c.self()};
      c.roots[2] = rt->call(a[0], JS_UNDEF, ca, 4);
    }
  return c.done(c.roots[2]);
}

[[gnu::noinline, gnu::cold]] JSVal natArrToLocaleString(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  ArrLike c(rt, th, "toLocaleString");
  JSArray* arr = isTag(c.self(), TAG_ARR) ? asPtr<JSArray>(c.self()) : nullptr;
  if (arr) {
    if (std::find(rt->joinActive.begin(), rt->joinActive.end(), arr) != rt->joinActive.end())
      return c.done(fromPtr(TAG_STR, rt->emptyStr));
    rt->joinActive.push_back(arr);
  }
  std::string out;
  for (int64_t i = 0; i < c.len; i++) {
    if (i)
      out.push_back(',');
    if (out.size() > kMaxStrLen)
      rt->throwRangeError("Invalid string length");
    const JSVal el = c.roots[1] = rt->getElem(c.self(), fromNum((double)i));
    if (isNullish(el))
      continue;
    c.roots[2] = rt->getProp(el, rt->internProp("toLocaleString"));
    out += rt->toText(rt->call(c.roots[2], el, a, n));
  }
  if (arr)
    rt->joinActive.pop_back();
  return c.done(fromPtr(TAG_STR, rt->newString(out)));
}

// A typed array on a buffer, without hasLen as long as this reaches
JSVal taOnBuffer(JSRuntime* rt, u32 kind, JSObject* abObj, double byteOff, bool hasLen, double len) {
  auto* ab = asNative<JSArrayBuffer, NK_ARRAYBUFFER>(abObj);
  const u32 esz = taElemSize(kind);
  if (ab->detached)
    rt->throwTypeError("Cannot construct TypedArray on detached ArrayBuffer");
  if (byteOff > ab->byteLen)
    rt->throwRangeError("Invalid TypedArray byteOffset");
  const u32 off = (u32)byteOff;
  if (!hasLen && !ab->resizable && ab->byteLen % esz)
    rt->throwRangeError("The byte length of the buffer should be a multiple of the element size");
  if (!hasLen)
    return fromPtr(TAG_TYPED, rt->newTypedFromBuffer(kind, abObj, off, (ab->byteLen - off) / esz, ab->resizable));
  if (len * esz > ab->byteLen - off)
    rt->throwRangeError("Invalid TypedArray length");
  return fromPtr(TAG_TYPED, rt->newTypedFromBuffer(kind, abObj, off, (u32)len));
}

// The elements of an iterable or else of an object like an array
[[gnu::noinline]] std::vector<JSVal> typedSourceItems(JSRuntime* rt, JSVal src) {
  const JSVal symIt = rt->getProp(src, rt->propSymIterator);
  if (!isNullish(symIt)) {
    if (!rt->isCallable(symIt))
      rt->throwTypeError("Symbol.iterator is not a function");
    return rt->iterableToVec(src);
  }
  const uint64_t len = toGenericLen(rt, src);
  if (len > kMaxDenseArr)
    rt->throwRangeError("Invalid typed array length");
  JSArray* const items = rt->newArray(0);  // where collections find them
  JSVal roots[2] = {src, fromPtr(TAG_ARR, items)};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  rt->arrEnsure(items, (u32)std::min<uint64_t>(len, kMaxDenseHoles));
  for (uint64_t i = 0; i < len; i++)
    rt->arrAppend(items, rt->getElem(src, fromNum((double)i)));
  rt->gcTop = gf.prev;
  return {items->data, items->data + items->len};
}

[[gnu::noinline, gnu::cold]] JSVal makeTypedFromArgs(JSRuntime* rt, u32 kind, const JSVal* a, u32 n) {
  if (n == 0)
    return fromPtr(TAG_TYPED, rt->newTypedArray(kind, 0));
  auto toIndex = [&](JSVal v, const char* msg) -> u32 {
    if (v == JS_UNDEF)
      return 0u;
    double d = rt->toNumberVal(v);
    if (std::isnan(d) || d == 0.0)
      return 0u;
    double t = std::trunc(d);
    if (t == 0.0)
      return 0u;
    if (t < 0.0 || !std::isfinite(t) || t > 2147483647.0)
      rt->throwRangeError(std::move(msg));
    return (u32)t;
  };
  if (asNativeVal<JSArrayBuffer, NK_ARRAYBUFFER>(a[0])) {
    const double boff = toIndexNum(rt, n > 1 ? a[1] : JS_UNDEF, "Invalid TypedArray byteOffset");
    if (std::fmod(boff, taElemSize(kind)) != 0)
      rt->throwRangeError("The byte offset of a TypedArray should be a multiple of the element size");
    const bool hasLen = n > 2 && a[2] != JS_UNDEF;
    const double len = hasLen ? toIndexNum(rt, a[2], "Invalid TypedArray length") : 0;  // may run code
    return taOnBuffer(rt, kind, asPtr<JSObject>(a[0]), boff, hasLen, len);
  }
  if (isTag(a[0], TAG_ARR)) {
    JSArray* src = asPtr<JSArray>(a[0]);
    JSTypedArray* t = rt->newTypedArray(kind, src->len);
    JSVal tv = fromPtr(TAG_TYPED, t);
    for (u32 i = 0; i < src->len; i++)
      rt->setElem(tv, fromNum((double)i), rt->arrRead(src, i));
    return tv;
  }
  if (isTag(a[0], TAG_TYPED)) {
    JSTypedArray* src = asPtr<JSTypedArray>(a[0]);
    if (src->flags & TA_OOB)
      rt->throwTypeError("Cannot construct a TypedArray from one on a detached or too short ArrayBuffer");
    if (taIsBig(src->kind) != taIsBig(kind))
      rt->throwTypeError("Cannot mix BigInt and other types, use explicit conversions");
    JSTypedArray* t = rt->newTypedArray(kind, src->len);
    JSVal tv = fromPtr(TAG_TYPED, t);
    if (src->kind == kind) {
      if (src->len)
        memcpy(t->data, src->data, (size_t)src->len * taElemSize(kind));
    } else {
      for (u32 i = 0; i < src->len; i++)
        rt->setElem(tv, fromNum((double)i), rt->getElem(a[0], fromNum((double)i)));
    }
    return tv;
  }
  if (isTag(a[0], TAG_OBJ)) {
    OnFrame<std::vector<JSVal>> items(rt, typedSourceItems(rt, a[0]));
    GcFrame gfItems{rt->gcTop, items.data(), items.size()};
    rt->gcTop = &gfItems;
    JSVal tv = fromPtr(TAG_TYPED, rt->newTypedArray(kind, (u32)items.size()));
    GcFrame gf{rt->gcTop, &tv, 1};
    rt->gcTop = &gf;
    for (u32 i = 0; i < (u32)items.size(); i++)
      rt->setElem(tv, fromNum((double)i), items[i]);
    rt->gcTop = gfItems.prev;
    return tv;
  }
  u32 len = toIndex(a[0], "Invalid typed array length");
  return fromPtr(TAG_TYPED, rt->newTypedArray(kind, len));
}

[[gnu::noinline, gnu::cold]] JSVal natTaOf(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (!isConstructorVal(rt, th))
    rt->throwTypeError("TypedArray.of requires a constructor");
  JSVal lenV = fromNum((double)n);
  JSVal out = rt->construct(th, &lenV, 1);
  taMade(rt, out, n);
  GcFrame gf{rt->gcTop, &out, 1};
  rt->gcTop = &gf;
  for (u32 i = 0; i < n; i++)
    rt->setElem(out, fromNum((double)i), a[i], nullptr, true);
  rt->gcTop = gf.prev;
  return out;
}

[[gnu::noinline, gnu::cold]] JSVal natTaFrom(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (!isConstructorVal(rt, th))
    rt->throwTypeError("TypedArray.from requires a constructor");
  if (n == 0 || isNullish(a[0]))
    rt->throwTypeError("Cannot convert undefined or null to object");
  const JSVal mapFn = n > 1 ? rt->asFunc(a[1]) : JS_UNDEF;
  if (n > 1 && a[1] != JS_UNDEF && mapFn == JS_UNDEF)
    rt->throwTypeError("TypedArray.from mapfn is not a function");
  JSVal thisArg = n > 2 ? a[2] : JS_UNDEF;
  JSVal roots[3] = {JS_UNDEF, mapFn, thisArg};
  GcFrame gf{rt->gcTop, roots, 3};
  rt->gcTop = &gf;
  OnFrame<std::vector<JSVal>> items(rt, typedSourceItems(rt, a[0]));
  GcFrame gf2{rt->gcTop, items.data(), items.size()};
  rt->gcTop = &gf2;
  JSVal lenV = fromNum((double)items.size());
  const JSVal out = roots[0] = rt->construct(th, &lenV, 1);
  taMade(rt, out, (double)items.size());
  for (u32 i = 0; i < (u32)items.size(); i++) {
    JSVal v = items[i];
    if (mapFn != JS_UNDEF) {
      JSVal ca[2] = {v, fromNum((double)i)};
      v = rt->call(mapFn, thisArg, ca, 2);
    }
    rt->setElem(out, fromNum((double)i), v, nullptr, true);
  }
  rt->gcTop = gf.prev;
  return out;
}

void u8ParseBase64Opts(JSRuntime* rt, JSVal optVal, bool& urlSafe, int& lastChunk, bool& omitPad) {
  urlSafe = false;
  lastChunk = 0;  // 0=loose, 1=strict, 2=stop-before-partial
  omitPad = false;
  if (optVal == JS_UNDEF)
    return;
  if (!isObjectLike(optVal))
    rt->throwTypeError("Options must be an object");
  JSVal av = rt->getProp(optVal, rt->internProp("alphabet"));
  if (av != JS_UNDEF) {
    std::string a = rt->toString(av);
    if (a == "base64url")
      urlSafe = true;
    else if (a != "base64")
      rt->throwTypeError("Invalid base64 alphabet");
  }
  JSVal lcv = rt->getProp(optVal, rt->internProp("lastChunkHandling"));
  if (lcv != JS_UNDEF) {
    std::string lc = rt->toString(lcv);
    if (lc == "strict")
      lastChunk = 1;
    else if (lc == "stop-before-partial")
      lastChunk = 2;
    else if (lc != "loose")
      rt->throwTypeError("Invalid lastChunkHandling option");
  }
  JSVal opv = rt->getProp(optVal, rt->internProp("omitPadding"));
  if (opv != JS_UNDEF)
    omitPad = isTruthy(opv);
}

std::vector<uint8_t> u8DecodeBase64(JSRuntime* rt, std::string_view src, bool urlSafe, int lastChunk,
                                           size_t maxBytes, size_t* outRead) {
  auto b64Val = [&](unsigned char c) -> int {
    if (c >= 'A' && c <= 'Z')
      return c - 'A';
    if (c >= 'a' && c <= 'z')
      return c - 'a' + 26;
    if (c >= '0' && c <= '9')
      return c - '0' + 52;
    if (!urlSafe && c == '+')
      return 62;
    if (!urlSafe && c == '/')
      return 63;
    if (urlSafe && c == '-')
      return 62;
    if (urlSafe && c == '_')
      return 63;
    return -1;
  };
  auto isAsciiWs = [](unsigned char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; };
  std::vector<uint8_t> out;
  uint32_t vals[4];
  size_t chunkPos[4];
  int cnt = 0;
  size_t i = 0, readPos = 0;
  while (i < src.size()) {
    unsigned char c = (unsigned char)src[i];
    if (isAsciiWs(c)) {
      i++;
      continue;
    }
    if (c == '=') {
      if (cnt < 2)
        rt->throwSyntaxError("Invalid base64 padding");
      if (cnt == 2) {
        size_t j = i + 1;
        while (j < src.size() && isAsciiWs((unsigned char)src[j]))
          j++;
        if (j >= src.size() || src[j] != '=')
          rt->throwSyntaxError("Incomplete base64 padding");
        i = j + 1;
        while (i < src.size() && isAsciiWs((unsigned char)src[i]))
          i++;
        if (i < src.size())
          rt->throwSyntaxError("Trailing characters after base64 padding");
        if (lastChunk == 1 && (vals[1] & 0x0fu))
          rt->throwSyntaxError("Non-zero padding bits in base64");
        if (out.size() + 1 <= maxBytes) {
          out.push_back((uint8_t)((vals[0] << 2) | (vals[1] >> 4)));
          readPos = i;
        }
      } else {
        i++;
        while (i < src.size() && isAsciiWs((unsigned char)src[i]))
          i++;
        if (i < src.size())
          rt->throwSyntaxError("Trailing characters after base64 padding");
        if (lastChunk == 1 && (vals[2] & 0x03u))
          rt->throwSyntaxError("Non-zero padding bits in base64");
        if (out.size() + 2 <= maxBytes) {
          out.push_back((uint8_t)((vals[0] << 2) | (vals[1] >> 4)));
          out.push_back((uint8_t)(((vals[1] & 0x0fu) << 4) | (vals[2] >> 2)));
          readPos = i;
        }
      }
      cnt = 0;
      break;
    }
    int v = b64Val(c);
    if (v < 0)
      rt->throwSyntaxError("Invalid base64 character");
    vals[cnt] = (uint32_t)v;
    chunkPos[cnt] = i;
    cnt++;
    i++;
    if (cnt == 4) {
      if (out.size() + 3 > maxBytes) {
        readPos = chunkPos[0];
        cnt = 0;
        break;
      }
      out.push_back((uint8_t)((vals[0] << 2) | (vals[1] >> 4)));
      out.push_back((uint8_t)(((vals[1] & 0x0fu) << 4) | (vals[2] >> 2)));
      out.push_back((uint8_t)(((vals[2] & 0x03u) << 6) | vals[3]));
      readPos = i;
      cnt = 0;
    }
  }
  if (cnt > 0) {
    if (lastChunk == 2) {
      readPos = chunkPos[0];
    } else if (cnt == 1 || lastChunk == 1) {
      rt->throwSyntaxError("Invalid base64 length");
    } else if (cnt == 2) {
      if (out.size() + 1 <= maxBytes) {
        out.push_back((uint8_t)((vals[0] << 2) | (vals[1] >> 4)));
        readPos = src.size();
      }
    } else if (cnt == 3) {
      if (out.size() + 2 <= maxBytes) {
        out.push_back((uint8_t)((vals[0] << 2) | (vals[1] >> 4)));
        out.push_back((uint8_t)(((vals[1] & 0x0fu) << 4) | (vals[2] >> 2)));
        readPos = src.size();
      }
    }
  } else if (i == src.size()) {
    readPos = src.size();
  }
  if (outRead)
    *outRead = readPos;
  return out;
}

JSVal natUint8FromBase64(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0 || !isTag(a[0], TAG_STR))
    rt->throwTypeError("Uint8Array.fromBase64 requires a string");
  bool urlSafe = false, omitPad = false;
  int lastChunk = 0;
  if (n > 1)
    u8ParseBase64Opts(rt, a[1], urlSafe, lastChunk, omitPad);
  auto bytes = u8DecodeBase64(rt, strView(asPtr<JSString>(a[0])), urlSafe, lastChunk, SIZE_MAX, nullptr);
  JSTypedArray* ta = rt->newTypedArray(TA_U8, (u32)bytes.size());
  if (!bytes.empty())
    memcpy(ta->data, bytes.data(), bytes.size());
  return fromPtr(TAG_TYPED, ta);
}

JSVal natUint8SetFromBase64(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (!isTag(th, TAG_TYPED) || asPtr<JSTypedArray>(th)->kind != TA_U8)
    rt->throwTypeError("Uint8Array.prototype.setFromBase64 requires a Uint8Array");
  if (n == 0 || !isTag(a[0], TAG_STR))
    rt->throwTypeError("Uint8Array.prototype.setFromBase64 requires a string");
  JSTypedArray* ta = asPtr<JSTypedArray>(th);
  bool urlSafe = false, omitPad = false;
  int lastChunk = 0;
  if (n > 1)
    u8ParseBase64Opts(rt, a[1], urlSafe, lastChunk, omitPad);
  size_t read = 0;
  auto bytes = u8DecodeBase64(rt, strView(asPtr<JSString>(a[0])), urlSafe, lastChunk, ta->len, &read);
  if (!bytes.empty())
    memcpy(ta->data, bytes.data(), bytes.size());
  JSObject* res = rt->newObject(0, rt->objProto);
  rt->setObjProp(res, rt->internProp("read"), fromNum((double)read));
  rt->setObjProp(res, rt->internProp("written"), fromNum((double)bytes.size()));
  return fromPtr(TAG_OBJ, res);
}

JSVal natUint8FromHex(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0 || !isTag(a[0], TAG_STR))
    rt->throwTypeError("Uint8Array.fromHex requires a string");
  std::string_view sv = strView(asPtr<JSString>(a[0]));
  if (sv.size() & 1u)
    rt->throwSyntaxError("Hex string must have even length");
  JSTypedArray* ta = rt->newTypedArray(TA_U8, (u32)(sv.size() / 2));
  uint8_t* dst = (uint8_t*)ta->data;
  for (size_t i = 0; i < sv.size(); i += 2) {
    int hi = vmHexVal((uint8_t)sv[i]), lo = vmHexVal((uint8_t)sv[i + 1]);
    if (hi < 0 || lo < 0)
      rt->throwSyntaxError("Invalid hex character");
    dst[i / 2] = (uint8_t)((hi << 4) | lo);
  }
  return fromPtr(TAG_TYPED, ta);
}

JSVal natUint8SetFromHex(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (!isTag(th, TAG_TYPED) || asPtr<JSTypedArray>(th)->kind != TA_U8)
    rt->throwTypeError("Uint8Array.prototype.setFromHex requires a Uint8Array");
  if (n == 0 || !isTag(a[0], TAG_STR))
    rt->throwTypeError("Uint8Array.prototype.setFromHex requires a string");
  std::string_view sv = strView(asPtr<JSString>(a[0]));
  if (sv.size() & 1u)
    rt->throwSyntaxError("Hex string must have even length");
  JSTypedArray* ta = asPtr<JSTypedArray>(th);
  size_t cnt = std::min<size_t>(ta->len, sv.size() / 2);
  uint8_t* dst = (uint8_t*)ta->data;
  for (size_t i = 0; i < cnt; i++) {
    int hi = vmHexVal((uint8_t)sv[i * 2]), lo = vmHexVal((uint8_t)sv[i * 2 + 1]);
    if (hi < 0 || lo < 0)
      rt->throwSyntaxError("Invalid hex character");
    dst[i] = (uint8_t)((hi << 4) | lo);
  }
  JSObject* res = rt->newObject(0, rt->objProto);
  rt->setObjProp(res, rt->internProp("read"), fromNum((double)(cnt * 2)));
  rt->setObjProp(res, rt->internProp("written"), fromNum((double)cnt));
  return fromPtr(TAG_OBJ, res);
}

JSVal natTaFill(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSTypedArray* t = taThis(rt, th, "fill");
  const int64_t len = t->len;
  const bool big = taIsBig(t->kind);
  const int64_t bv = big ? bigFromVal(rt->toBigIntValue(n > 0 ? a[0] : JS_UNDEF)).toI64() : 0;
  const double dv = big ? 0.0 : n > 0 ? rt->toNumberVal(a[0])
                                      : std::nan("");
  const int64_t s = n > 1 && a[1] != JS_UNDEF ? clampIdx(idxFromNum(rt->toNumberVal(a[1])), len) : 0;
  int64_t e = n > 2 && a[2] != JS_UNDEF ? clampIdx(idxFromNum(rt->toNumberVal(a[2])), len) : len;
  taThis(rt, th, "fill");  // the conversions can change the buffer
  e = std::min<int64_t>(e, t->len);
  if (big) {
    for (int64_t i = s; i < e; i++)
      ((int64_t*)t->data)[i] = bv;
    return th;
  }
  const int32_t iv = vmToInt32(dv);
  switch (t->kind) {
  case TA_F64:
    for (int64_t i = s; i < e; i++)
      ((double*)t->data)[i] = dv;
    break;
  case TA_I32:
    for (int64_t i = s; i < e; i++)
      ((int32_t*)t->data)[i] = iv;
    break;
  case TA_U8:
    if (e > s)
      memset((uint8_t*)t->data + s, (uint8_t)(iv & 0xff), (size_t)(e - s));
    break;
  case TA_F32:
    for (int64_t i = s; i < e; i++)
      ((float*)t->data)[i] = (float)dv;
    break;
  case TA_U32:
    for (int64_t i = s; i < e; i++)
      ((uint32_t*)t->data)[i] = (uint32_t)iv;
    break;
  case TA_I16:
    for (int64_t i = s; i < e; i++)
      ((int16_t*)t->data)[i] = (int16_t)iv;
    break;
  case TA_U16:
    for (int64_t i = s; i < e; i++)
      ((uint16_t*)t->data)[i] = (uint16_t)iv;
    break;
  case TA_F16: {
    uint16_t hv = vmF64ToF16(dv);
    for (int64_t i = s; i < e; i++)
      ((uint16_t*)t->data)[i] = hv;
    break;
  }
  case TA_U8C:
    if (e > s)
      memset((uint8_t*)t->data + s, f64ToU8Clamp(dv), (size_t)(e - s));
    break;
  default:
    if (e > s)
      memset((int8_t*)t->data + s, (uint8_t)(iv & 0xff), (size_t)(e - s));
    break;
  }
  return th;
}

JSClosure* taDefaultCtor(JSRuntime* rt, u32 kind) {
  switch (kind) {
  case TA_F64: return rt->f64Ctor;
  case TA_I32: return rt->i32Ctor;
  case TA_U8: return rt->u8Ctor;
  case TA_F32: return rt->f32Ctor;
  case TA_U32: return rt->u32Ctor;
  case TA_I16: return rt->i16Ctor;
  case TA_U16: return rt->u16Ctor;
  case TA_F16: return rt->f16Ctor;
  case TA_U8C: return rt->u8cCtor;
  case TA_I64: return rt->bi64Ctor;
  case TA_U64: return rt->bu64Ctor;
  default: return rt->i8Ctor;
  }
}

JSVal natTaSubarray(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (!isTag(th, TAG_TYPED))
    rt->throwTypeError("TypedArray.prototype.subarray called on non-TypedArray");
  JSTypedArray* t = asPtr<JSTypedArray>(th);
  const int64_t len = t->len;
  const int64_t s = n > 0 && a[0] != JS_UNDEF ? clampIdx(idxFromNum(rt->toNumberVal(a[0])), len) : 0;
  const bool hasEnd = n > 1 && a[1] != JS_UNDEF, tracks = (t->flags & TA_TRACKS) && !hasEnd;
  const int64_t e = hasEnd ? clampIdx(idxFromNum(rt->toNumberVal(a[1])), len) : len;
  const u32 cnt = e > s ? (u32)(e - s) : 0;
  const double off = (double)(t->flags & TA_RESIZABLE ? t->viewOffset : t->byteOffset) + (double)s * taElemSize(t->kind);
  if (const JSVal sp = taSpeciesCtor(rt, th, t->kind); sp != JS_UNDEF) {
    JSVal args[3] = {fromPtr(TAG_OBJ, rt->getTypedBuffer(t)), fromNum(off), fromNum((double)cnt)};
    GcFrame gf{rt->gcTop, args, 3};
    rt->gcTop = &gf;
    const JSVal out = rt->construct(sp, args, tracks ? 2 : 3);
    rt->gcTop = gf.prev;
    if (taIsBig(taMade(rt, out, 0)->kind) != taIsBig(t->kind))
      rt->throwTypeError("TypedArray species constructor returned one with elements of the other type");
    return out;
  }
  if (t->flags & (TA_RESIZABLE | TA_OOB)) {
    const JSVal out = taOnBuffer(rt, t->kind, t->bufferObj, off, !tracks, cnt);
    asPtr<JSTypedArray>(out)->flags |= t->flags & TA_BUFFER;
    return out;
  }
  return fromPtr(TAG_TYPED, rt->newTypedView(t, (u32)s, cnt));
}

JSVal natTaSlice(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSTypedArray* t = taThis(rt, th, "slice");
  const int64_t len = t->len;
  const int64_t s = n > 0 && a[0] != JS_UNDEF ? clampIdx(idxFromNum(rt->toNumberVal(a[0])), len) : 0;
  const int64_t e = n > 1 && a[1] != JS_UNDEF ? clampIdx(idxFromNum(rt->toNumberVal(a[1])), len) : len;
  const u32 cnt = e > s ? (u32)(e - s) : 0;
  JSVal ov = taSpeciesCreate(rt, th, t->kind, cnt);
  if (!cnt)
    return ov;
  taThis(rt, th, "slice");  // the code that ran can have changed the buffer
  JSTypedArray* out = asPtr<JSTypedArray>(ov);
  const int64_t now = std::min<int64_t>(e, t->len) - s;
  if (out->kind == t->kind && now > 0) {
    const size_t esz = taElemSize(t->kind), bytes = std::min<size_t>((size_t)now, out->len) * esz;
    const uint8_t* from = (const uint8_t*)t->data + (size_t)s * esz;
    uint8_t* to = (uint8_t*)out->data;
    if (to > from && to < from + bytes)  // byte after byte, by the standard
      for (size_t i = 0; i < bytes; i++)
        to[i] = from[i];
    else
      memmove(to, from, bytes);
  } else if (now > 0) {
    GcFrame gf{rt->gcTop, &ov, 1};
    rt->gcTop = &gf;
    for (int64_t i = 0; i < now; i++)
      rt->setElem(ov, fromNum((double)i), rt->getElem(th, fromNum((double)(s + i))));
    rt->gcTop = gf.prev;
  }
  return ov;
}

JSVal natTaSet(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (!isTag(th, TAG_TYPED))
    rt->throwTypeError("this is not a typed array.");
  JSTypedArray* dst = asPtr<JSTypedArray>(th);
  const double off = n > 1 ? rt->toNumberVal(a[1]) : 0.0, od = std::isnan(off) ? 0.0 : std::trunc(off);
  if (od < 0.0)
    rt->throwRangeError("Offset is out of bounds");
  taThis(rt, th, "set");
  const double room = (double)dst->len - od;
  if (n > 0 && isTag(a[0], TAG_TYPED)) {
    const JSTypedArray* src = asPtr<JSTypedArray>(a[0]);
    if (src->flags & TA_OOB)
      rt->throwTypeError("Cannot perform %TypedArray%.prototype.set from a detached or out-of-bounds ArrayBuffer");
    if (taIsBig(src->kind) != taIsBig(dst->kind))
      rt->throwTypeError("Cannot mix BigInt and other types, use explicit conversions");
    const u32 len = src->len;
    if (len > room)
      rt->throwRangeError("Offset is out of bounds");
    uint8_t* to = (uint8_t*)dst->data + (size_t)od * taElemSize(dst->kind);
    const uint8_t* from = (const uint8_t*)src->data;
    const size_t fromBytes = (size_t)len * taElemSize(src->kind), toBytes = (size_t)len * taElemSize(dst->kind);
    if (src->kind == dst->kind) {
      if (len)
        memmove(to, from, fromBytes);
      return JS_UNDEF;
    }
    JSVal sv = a[0];
    if (from < to + toBytes && to < from + fromBytes)
      sv = taClonePlain(rt, sv, "set");
    GcFrame gf{rt->gcTop, &sv, 1};
    rt->gcTop = &gf;
    for (u32 i = 0; i < len; i++)
      rt->setElem(th, fromNum(od + i), rt->getElem(sv, fromNum((double)i)));
    rt->gcTop = gf.prev;
    return JS_UNDEF;
  }
  if (n < 1 || isNullish(a[0]))
    rt->throwTypeError("Cannot convert undefined or null to object");
  ArrLike src(rt, a[0], "set");
  if (src.len > room)
    rt->throwRangeError("Offset is out of bounds");
  const bool arr = isTag(src.self(), TAG_ARR);
  for (int64_t i = 0; i < src.len; i++) {
    JSVal v = JS_UNDEF;
    if (!arr)
      v = rt->getElem(src.self(), fromNum((double)i));
    else
      src.get(i, v);
    rt->setElem(th, fromNum(od + (double)i), v);
  }
  return src.done(JS_UNDEF);
}

JSVal natTaJoin(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const JSTypedArray* t = taThis(rt, th, "join");
  const u32 len = t->len;
  const std::string sep = (n > 0 && a[0] != JS_UNDEF) ? rt->toString(a[0]) : ",";
  std::string out;
  for (u32 i = 0; i < len; i++) {
    if (i)
      out += sep;
    if (out.size() > kMaxStrLen)
      rt->throwRangeError("Invalid string length");
    if (i < t->len)
      out += rt->toString(rt->getElem(th, fromNum((double)i)));
  }
  return fromPtr(TAG_STR, rt->newString(out));
}

JSVal natTaReverse(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  JSTypedArray* t = taThis(rt, th, "reverse");
  u32 esz = taElemSize(t->kind);
  uint8_t* p = (uint8_t*)t->data;
  uint8_t tmp[8];
  for (u32 i = 0; i < t->len / 2; i++) {
    uint8_t* a = p + (size_t)i * esz;
    uint8_t* b = p + (size_t)(t->len - 1 - i) * esz;
    memcpy(tmp, a, esz);
    memcpy(a, b, esz);
    memcpy(b, tmp, esz);
  }
  return th;
}

JSVal natTaCopyWithin(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSTypedArray* t = taThis(rt, th, "copyWithin");
  const int64_t len = t->len;
  const int64_t to = n > 0 ? clampIdx(idxFromNum(rt->toNumberVal(a[0])), len) : 0;
  const int64_t from = n > 1 ? clampIdx(idxFromNum(rt->toNumberVal(a[1])), len) : 0;
  const int64_t fin = n > 2 && a[2] != JS_UNDEF ? clampIdx(idxFromNum(rt->toNumberVal(a[2])), len) : len;
  if (std::min(fin - from, len - to) <= 0)
    return th;
  taThis(rt, th, "copyWithin");  // valueOf() of an argument can have changed the buffer
  const int64_t now = std::min<int64_t>(len, t->len), cnt = std::min({fin - from, len - to, now - from, now - to});
  const size_t esz = taElemSize(t->kind);
  if (cnt > 0)
    memmove((char*)t->data + to * esz, (const char*)t->data + from * esz, (size_t)cnt * esz);
  return th;
}

[[gnu::noinline, gnu::cold]] JSVal natTaSort(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const JSVal cmp = n ? rt->asFunc(a[0]) : JS_UNDEF;
  if (n && a[0] != JS_UNDEF && cmp == JS_UNDEF)
    rt->throwTypeError("The comparison function must be either a function or undefined");
  JSTypedArray* t = taThis(rt, th, "sort");
  if (t->len <= 1)
    return th;
  if (cmp == JS_UNDEF) {
    int (*qcmp)(const void*, const void*) = nullptr;
    size_t esz = 0;
    switch (t->kind) {
    case TA_U8:
    case TA_U8C: qcmp = cmpIntElem<uint8_t>, esz = 1; break;
    case TA_I8: qcmp = cmpIntElem<int8_t>, esz = 1; break;
    case TA_U16: qcmp = cmpIntElem<uint16_t>, esz = 2; break;
    case TA_I16: qcmp = cmpIntElem<int16_t>, esz = 2; break;
    case TA_U32: qcmp = cmpIntElem<uint32_t>, esz = 4; break;
    case TA_I32: qcmp = cmpIntElem<int32_t>, esz = 4; break;
    case TA_I64: qcmp = cmpIntElem<int64_t>, esz = 8; break;
    case TA_U64: qcmp = cmpIntElem<uint64_t>, esz = 8; break;
    case TA_F32: qcmp = cmpFloatElem<float>, esz = 4; break;
    case TA_F64: qcmp = cmpFloatElem<double>, esz = 8; break;
    default: break;
    }
    if (qcmp) {
      std::qsort(t->data, t->len, esz, qcmp);
      return th;
    }
  }
  if (t->len > kMaxDenseArr)
    rt->throwRangeError("Invalid typed array length");
  JSVal roots[2] = {th, cmp};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  OnFrame<std::vector<JSVal>> vals(rt, t->len, JS_UNDEF);
  GcFrame gf2{rt->gcTop, vals.data(), vals.size()};
  rt->gcTop = &gf2;
  for (u32 i = 0; i < t->len; i++)
    vals[i] = rt->getElem(th, fromNum((double)i));
  if (cmp != JS_UNDEF)
    stableSortValsFn(rt, vals, [&](JSVal x, JSVal y) {
      JSVal ca[2] = {x, y};
      return rt->toNumberVal(rt->call(cmp, JS_UNDEF, ca, 2)) < 0.0;
    });
  else if (t->kind == TA_I64 || t->kind == TA_U64)
    stableSortValsFn(rt, vals, [](JSVal x, JSVal y) {
      return VmBigInt::cmp(bigFromVal(x), bigFromVal(y)) < 0;
    });
  else
    stableSortValsFn(rt, vals, [](JSVal x, JSVal y) {
      double dx = asNum(x), dy = asNum(y);
      if (std::isnan(dx))
        return false;
      if (std::isnan(dy))
        return true;
      if (dx == 0.0 && dy == 0.0)
        return std::signbit(dx) && !std::signbit(dy);
      return dx < dy;
    });
  for (u32 i = 0; i < vals.size() && i < t->len; i++)
    rt->setElem(th, fromNum((double)i), vals[i]);
  rt->gcTop = gf.prev;
  return th;
}

JSVal natTaWith(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const JSTypedArray* t = taThis(rt, th, "with");
  const u32 len = t->len;
  int64_t idx = n > 0 ? idxFromNum(rt->toNumberVal(a[0])) : 0;
  if (idx < 0)
    idx += len;
  JSVal v = n > 1 ? a[1] : JS_UNDEF;
  v = taIsBig(t->kind) ? rt->toBigIntValue(v) : fromNum(rt->toNumberVal(v));
  // The conversions may have changed the length of the buffer
  if (idx < 0 || idx >= t->len)
    rt->throwRangeError("Invalid index in TypedArray.prototype.with");
  const u32 live = std::min(t->len, len);
  if (live < len && taIsBig(t->kind))
    rt->throwTypeError("Cannot convert undefined to a BigInt");
  GcFrame gf{rt->gcTop, &v, 1};
  rt->gcTop = &gf;
  const JSVal out = fromPtr(TAG_TYPED, rt->newTypedArray(t->kind, len));
  if (live)
    memcpy(asPtr<JSTypedArray>(out)->data, t->data, (size_t)live * taElemSize(t->kind));
  for (u32 i = live; i < len; i++)
    rt->setElem(out, fromNum((double)i), JS_UNDEF);
  rt->setElem(out, fromNum((double)idx), v);
  rt->gcTop = gf.prev;
  return out;
}

JSVal natTaMap(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const JSTypedArray* t = taThis(rt, th, "map");
  const u32 len = t->len;
  JSVal roots[4] = {th, taCallback(rt, a, n), n > 1 ? a[1] : JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 4};
  rt->gcTop = &gf;
  roots[3] = taSpeciesCreate(rt, th, t->kind, len);
  for (u32 i = 0; i < len; i++) {
    const JSVal iv = fromNum((double)i);
    JSVal ca[3] = {rt->getElem(th, iv), iv, th};
    rt->setElem(roots[3], iv, rt->call(roots[1], roots[2], ca, 3));
  }
  rt->gcTop = gf.prev;
  return roots[3];
}

JSVal natTaFilter(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const JSTypedArray* t = taThis(rt, th, "filter");
  const u32 len = t->len;
  JSVal roots[5] = {th, taCallback(rt, a, n), n > 1 ? a[1] : JS_UNDEF, JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 5};
  rt->gcTop = &gf;
  JSArray* kept = rt->newArray(0);
  roots[3] = fromPtr(TAG_ARR, kept);
  for (u32 i = 0; i < len; i++) {
    const JSVal iv = fromNum((double)i);
    roots[4] = rt->getElem(th, iv);
    JSVal ca[3] = {roots[4], iv, th};
    if (isTruthy(rt->call(roots[1], roots[2], ca, 3)))
      rt->arrAppend(kept, roots[4]);
  }
  roots[4] = taSpeciesCreate(rt, th, t->kind, kept->len);
  for (u32 i = 0; i < kept->len; i++)
    rt->setElem(roots[4], fromNum((double)i), rt->arrGetAt(kept, i));
  rt->gcTop = gf.prev;
  return roots[4];
}

JSVal natTaReduce(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const u32 len = taThis(rt, th, "reduce")->len;
  JSVal roots[3] = {th, taCallback(rt, a, n), n > 1 ? a[1] : JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 3};
  rt->gcTop = &gf;
  u32 i = 0;
  if (n < 2) {
    if (!len)
      rt->throwTypeError("Reduce of empty typed array with no initial value");
    roots[2] = rt->getElem(th, fromNum((double)i++));
  }
  for (; i < len; i++) {
    JSVal ca[4] = {roots[2], rt->getElem(th, fromNum((double)i)), fromNum((double)i), th};
    roots[2] = rt->call(roots[1], JS_UNDEF, ca, 4);
  }
  rt->gcTop = gf.prev;
  return roots[2];
}

JSVal natStringFromCharCode(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (__builtin_expect(n == 1, 1)) {
    uint32_t u = (uint32_t)toInt32(a[0]) & 0xffffu;
    if (__builtin_expect(u < 256u, 1)) {
      if (u >= 128u)
        rt->hasNonAsciiStr = true;
      return fromPtr(TAG_STR, rt->asciiStrs[u]);
    }
    char buf[4];
    u32 bl = 0;
    if (u < 0x800u) {
      buf[bl++] = (char)(0xc0u | (u >> 6));
      buf[bl++] = (char)(0x80u | (u & 0x3fu));
    } else {
      buf[bl++] = (char)(0xe0u | (u >> 12));
      buf[bl++] = (char)(0x80u | ((u >> 6) & 0x3fu));
      buf[bl++] = (char)(0x80u | (u & 0x3fu));
    }
    return fromPtr(TAG_STR, rt->newStringRaw(buf, bl, false, false));
  }
  if (n == 0)
    return fromPtr(TAG_STR, rt->emptyStr);
  if (n <= 128u) {
    char buf[256];
    u32 bl = 0;
    bool allAsc = true;
    bool okFast = true;
    for (u32 i = 0; i < n; i++) {
      uint32_t u = (uint32_t)toInt32(a[i]) & 0xffffu;
      if (u < 0x80u) {
        buf[bl++] = (char)u;
      } else if (u < 0x100u) {
        allAsc = false;
        buf[bl++] = (char)(0xc0u | (u >> 6));
        buf[bl++] = (char)(0x80u | (u & 0x3fu));
      } else {
        okFast = false;
        break;
      }
    }
    if (okFast)
      return fromPtr(TAG_STR, rt->newStringRaw(buf, bl, false, allAsc));
  }
  std::string out;
  out.reserve(n);
  for (u32 i = 0; i < n; i++) {
    uint32_t u = (uint32_t)toInt32(a[i]) & 0xffffu;
    if (u >= 0xd800 && u <= 0xdbff && i + 1 < n) {
      uint32_t lo = (uint32_t)toInt32(a[i + 1]) & 0xffffu;
      if (lo >= 0xdc00 && lo <= 0xdfff) {
        u = 0x10000 + (((u - 0xd800) << 10) | (lo - 0xdc00));
        i++;
      }
    }
    utf8::append(out, u);
  }
  return fromPtr(TAG_STR, rt->newString(out));
}

JSString* nextStrCodePoint(JSRuntime* rt, JSString* s, u32& idx) {
  if (__builtin_expect(s->flags & STR_ROPE, 0))
    rt->flattenRope(s);
  if ((uint8_t)s->data[idx] < 0x80u) {
    u32 start = idx++;
    return rt->newStringRaw(s->data + start, 1, false, true);
  }
  std::string_view sv = strView(s);
  size_t next = idx;
  const uint32_t cp = vmTakeChar(sv, next);
  if (cp >= 0xd800u && cp <= 0xdbffu && next < sv.size()) {
    size_t afterLo = next;
    const uint32_t lo = vmTakeChar(sv, afterLo);
    if (lo >= 0xdc00u && lo <= 0xdfffu) {
      uint32_t fullCp = 0x10000u + (((cp - 0xd800u) << 10) | (lo - 0xdc00u));
      std::string out;
      utf8::append(out, fullCp);
      idx = (u32)afterLo;
      return rt->newString(out);
    }
  }
  u32 start = idx;
  idx = (u32)next;
  return rt->newStringRaw(s->data + start, idx - start);
}

JSVal natFnHasInstance(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSVal lhs = n > 0 ? a[0] : JS_UNDEF;
  if (!JSRuntime::isCallableTarget(th) && !rt->isFnProto(th))
    return JS_FALSE;
  if (isTag(th, TAG_FUNC)) {
    JSClosure* ctor = asPtr<JSClosure>(th);
    if (ctor->native == natBoundFn && ctor->nupvals >= 1)
      return rt->isInstanceOf(lhs, ctor->upvals[0]->val) ? JS_TRUE : JS_FALSE;
  }
  if (!isObjectLike(lhs))
    return JS_FALSE;
  JSVal cp = rt->getProp(th, rt->propPrototype);
  if (!isObjectLike(cp))
    rt->throwTypeError("Function has non-object prototype in instanceof check");
  JSVal cur = lhs;
  for (u32 proxies = 0;;) {
    JSVal pv = rt->nextProto(cur, proxies);
    if (!isObjectLike(pv))
      return JS_FALSE;
    if (pv == cp)
      return JS_TRUE;
    cur = pv;
  }
  return JS_FALSE;
}

// Array.fromAsync (ECMA-262 23.1.2.1.1); what it needs is passed in, as pages can change their globals
static constexpr const char* kFromAsyncSrc = R"JS(
(function(apply, construct, isConstructor, isObject, method, asyncIteratorOf, define, TypeError) {
  "use strict";
  return async function(items, mapper, thisArg) {
    const C = this, mapping = mapper !== undefined;
    if (mapping && typeof mapper !== "function")
      throw new TypeError("Array.fromAsync: the mapping function is not callable");
    const iterator = asyncIteratorOf(items);
    let k = 0;
    if (iterator === undefined) {
      const source = method(items), length = method(items, "length");
      const A = isConstructor(C) ? construct(C, [length]) : [];
      for (; k < length; k++) {
        let v = await source[k];
        if (mapping)
          v = await apply(mapper, thisArg, [v, k]);
        define(A, k, v);
      }
      A.length = length;
      return A;
    }
    const A = isConstructor(C) ? construct(C, []) : [], next = iterator.next;
    for (;; k++) {
      const step = await apply(next, iterator, []);
      if (!isObject(step))
        throw new TypeError("Iterator result is not an object");
      if (step.done) {
        A.length = k;
        return A;
      }
      let v = step.value;
      try {
        if (mapping)
          v = await apply(mapper, thisArg, [v, k]);
        define(A, k, v);
      } catch (e) {
        try {
          const close = method(iterator, "return");
          if (close !== undefined)
            await apply(close, iterator, []);
        } catch {
        }
        throw e;
      }
    }
  };
})
)JS";

static JSVal makeFromAsync(JSRuntime* rt) {
  JSVal roots[9] = {};
  GcFrame gf{rt->gcTop, roots, 9};
  rt->gcTop = &gf;
  static constexpr JSNativeFn kHelpers[] = {
      natReflectApply, natReflectConstruct,
      [](JSRuntime* rt, JSVal, const JSVal* a, u32) -> JSVal { return isConstructorVal(rt, a[0]) ? JS_TRUE : JS_FALSE; },
      [](JSRuntime*, JSVal, const JSVal* a, u32) -> JSVal { return isObjectLike(a[0]) ? JS_TRUE : JS_FALSE; },
      // (v): ToObject, (v, "length"): LengthOfArrayLike, (v, "return"): GetMethod
      [](JSRuntime* rt, JSVal, const JSVal* a, u32 n) -> JSVal {
        if (n < 2)
          return isObjectLike(a[0]) ? a[0] : rt->boxPrimitive(a[0]);
        const u32 pid = rt->propKeyId(a[1]);
        if (pid == rt->propLength)
          return fromNum((double)toGenericLen(rt, a[0]));
        const JSVal fn = rt->getProp(a[0], pid);
        if (isNullish(fn))
          return JS_UNDEF;
        if (!rt->isCallable(fn))
          rt->throwNotCallable(fn, false);
        return fn;
      },
      [](JSRuntime* rt, JSVal, const JSVal* a, u32) -> JSVal { return rt->getAsyncIterator(a[0], true); },
      [](JSRuntime* rt, JSVal, const JSVal* a, u32) -> JSVal {
        defineElem(rt, a[0], (uint64_t)asNum(a[1]), a[2]);
        return JS_UNDEF;
      }};
  for (size_t i = 0; i < std::size(kHelpers); i++)
    roots[i] = fromPtr(TAG_FUNC, rt->newClosure(nullptr, kHelpers[i]));
  roots[7] = fromPtr(TAG_FUNC, rt->typeErrorCtor);
  roots[8] = rt->evalInScope(kFromAsyncSrc, true, ~0u, rt->curRealm ? rt->realms[rt->curRealm]->scope : 0);
  const JSVal fn = rt->call(roots[8], JS_UNDEF, roots, 8);
  rt->gcTop = gf.prev;
  return fn;
}

JSVal natArrayFromAsync(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (rt->fnFromAsync == JS_UNDEF) {
    GcFrame gf{rt->gcTop, &th, 1}, gfA{&gf, const_cast<JSVal*>(a), n};
    rt->gcTop = &gfA;
    rt->fnFromAsync = makeFromAsync(rt);
    rt->gcTop = gf.prev;
  }
  return rt->call(rt->fnFromAsync, th, a, n);
}

JSVal natEscape(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  const std::string s = rt->toText(n > 0 ? a[0] : JS_UNDEF);
  static const char hx[] = "0123456789ABCDEF";
  std::string out;
  out.reserve(s.size());
  int32_t c;
  for (VmUtf16Pos at; (c = utf16UnitAt(s, at, &at)) >= 0;) {
    if (c && c < 128 && (std::isalnum(c) || std::strchr("@*_+-./", c))) {
      out += (char)c;
      continue;
    }
    out += c < 256 ? "%" : "%u";
    for (int sh = c < 256 ? 4 : 12; sh >= 0; sh -= 4)
      out += hx[c >> sh & 15];
  }
  return fromPtr(TAG_STR, rt->newString(out));
}

JSVal natUnescape(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  std::string s = rt->toText(n > 0 ? a[0] : JS_UNDEF);
  auto hv = [](char ch) -> int {
    if (ch >= '0' && ch <= '9')
      return ch - '0';
    if (ch >= 'a' && ch <= 'f')
      return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F')
      return ch - 'A' + 10;
    return -1;
  };
  std::string out;
  out.reserve(s.size());
  auto putCp = [&](uint32_t cp) {
    if (cp < 0x80)
      out.push_back((char)cp);
    else if (cp < 0x800) {
      out.push_back((char)(0xc0 | (cp >> 6)));
      out.push_back((char)(0x80 | (cp & 0x3f)));
    } else {
      out.push_back((char)(0xe0 | (cp >> 12)));
      out.push_back((char)(0x80 | ((cp >> 6) & 0x3f)));
      out.push_back((char)(0x80 | (cp & 0x3f)));
    }
  };
  for (size_t i = 0; i < s.size();) {
    if (s[i] == '%' && i + 5 < s.size() && s[i + 1] == 'u') {
      int h0 = hv(s[i + 2]), h1 = hv(s[i + 3]), h2 = hv(s[i + 4]), h3 = hv(s[i + 5]);
      if (h0 >= 0 && h1 >= 0 && h2 >= 0 && h3 >= 0) {
        putCp((uint32_t)((h0 << 12) | (h1 << 8) | (h2 << 4) | h3));
        i += 6;
        continue;
      }
    }
    if (s[i] == '%' && i + 2 < s.size()) {
      int h0 = hv(s[i + 1]), h1 = hv(s[i + 2]);
      if (h0 >= 0 && h1 >= 0) {
        putCp((uint32_t)((h0 << 4) | h1));
        i += 3;
        continue;
      }
    }
    out.push_back(s[i++]);
  }
  return fromPtr(TAG_STR, rt->newString(out));
}

double bigIntToDouble(const JSBigInt* b) {
  if (!b || b->len == 0)
    return 0.0;
  u32 n = b->len;
  while (n > 0 && b->limbs[n - 1] == 0)
    --n;
  if (n == 0)
    return 0.0;
  u32 top = b->limbs[n - 1];
  int topBits = 32 - __builtin_clz(top);
  uint64_t totalBits = (uint64_t)(n - 1) * 32ULL + (uint64_t)topBits;
  if (totalBits > 1024)
    return b->neg ? -INFINITY : INFINITY;
  if (totalBits <= 53) {
    uint64_t val = top;
    if (n >= 2)
      val = (val << 32) | b->limbs[n - 2];
    double d = (double)val;
    return b->neg ? -d : d;
  }
  auto getBit = [&](uint64_t idx) -> uint32_t { return (b->limbs[idx >> 5] >> (idx & 31)) & 1u; };
  uint64_t shift = totalBits - 53;
  uint64_t mant = 0;
  for (int i = 52; i >= 0; --i)
    mant = (mant << 1) | getBit(shift + (uint64_t)i);
  uint32_t roundBit = getBit(shift - 1);
  bool sticky = false;
  if (shift > 1) {
    uint64_t remBits = shift - 1;
    u32 fullLimbs = (u32)(remBits >> 5);
    for (u32 i = 0; i < fullLimbs; ++i)
      if (b->limbs[i] != 0) {
        sticky = true;
        break;
      }
    if (!sticky) {
      u32 extra = (u32)(remBits & 31);
      if (extra > 0 && (b->limbs[fullLimbs] & ((1u << extra) - 1u)) != 0)
        sticky = true;
    }
  }
  if (roundBit && (sticky || (mant & 1ULL))) {
    ++mant;
    if (mant == (1ULL << 53)) {
      mant >>= 1;
      ++shift;
    }
  }
  double d = (shift + 52 >= 1024) ? INFINITY : std::ldexp((double)mant, (int)shift);
  return b->neg ? -d : d;
}

JSVal natNumberCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    return fromNum(0.0);
  JSVal v = a[0];
  if (isObjectLike(v))
    v = rt->toPrimitive(v, "number");
  if (isBigInt(v)) {
    if (v == JS_BIGINT_ZERO)
      return fromNum(0.0);
    return fromNum(bigIntToDouble(asBigIntPtr(v)));
  }
  return fromNum(rt->toNumberVal(v));
}

[[gnu::noinline, gnu::cold]] JSVal natNumToFixed(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  double d = thisNumberValue(rt, th);
  int digs = 0;
  if (n > 0 && a[0] != JS_UNDEF) {
    double fd = rt->toNumberVal(a[0]);
    if (std::isnan(fd))
      digs = 0;
    else if (!std::isfinite(fd) || fd < 0.0 || fd > 100.0)
      rt->throwRangeError("toFixed() digits argument must be between 0 and 100");
    else
      digs = (int)std::trunc(fd);
  }
  if (std::isnan(d))
    return fromPtr(TAG_STR, rt->newString("NaN"));
  if (std::isinf(d))
    return fromPtr(TAG_STR, rt->newString(d < 0 ? "-Infinity" : "Infinity"));
  if (std::fabs(d) >= 1e21)
    return fromPtr(TAG_STR, rt->newString(rt->toString(fromNum(d))));
  char buf[256];
  snprintf(buf, sizeof buf, "%.*f", digs, d == 0.0 ? 0.0 : d);
  return fromPtr(TAG_STR, rt->newString(buf));
}

[[gnu::noinline, gnu::cold]] JSVal natNumToExponential(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  double d = thisNumberValue(rt, th);
  bool hasDigs = n > 0 && a[0] != JS_UNDEF;
  int digs = 0;
  if (hasDigs) {
    double fd = rt->toNumberVal(a[0]);
    if (std::isnan(fd))
      digs = 0;
    else if (!std::isfinite(fd) || fd < 0.0 || fd > 100.0)
      rt->throwRangeError("toExponential() argument must be between 0 and 100");
    else
      digs = (int)std::trunc(fd);
  }
  if (std::isnan(d))
    return fromPtr(TAG_STR, rt->newString("NaN"));
  if (std::isinf(d))
    return fromPtr(TAG_STR, rt->newString(d < 0 ? "-Infinity" : "Infinity"));
  char buf[256];
  if (hasDigs) {
    snprintf(buf, sizeof buf, "%.*e", digs, d == 0.0 ? 0.0 : d);
    return fromPtr(TAG_STR, rt->newString(normJsExp(buf)));
  }
  snprintf(buf, sizeof buf, "%.15e", d == 0.0 ? 0.0 : d);
  std::string s = buf;
  size_t ep = s.find('e');
  if (ep != std::string::npos) {
    size_t dot = s.find('.');
    if (dot != std::string::npos && dot < ep) {
      size_t z = ep;
      while (z > dot + 1 && s[z - 1] == '0')
        z--;
      if (z == dot + 1)
        z = dot;
      s.erase(z, ep - z);
    }
  }
  return fromPtr(TAG_STR, rt->newString(normJsExp(s)));
}

[[gnu::noinline, gnu::cold]] JSVal natNumToPrecision(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  double d = thisNumberValue(rt, th);
  if (n == 0 || a[0] == JS_UNDEF)
    return fromPtr(TAG_STR, rt->newString(rt->toString(fromNum(d))));
  double fp = rt->toNumberVal(a[0]);
  if (!std::isfinite(fp) || fp < 1.0 || fp > 100.0)
    rt->throwRangeError("toPrecision() argument must be between 1 and 100");
  int prec = (int)std::trunc(fp);
  if (std::isnan(d))
    return fromPtr(TAG_STR, rt->newString("NaN"));
  if (std::isinf(d))
    return fromPtr(TAG_STR, rt->newString(d < 0 ? "-Infinity" : "Infinity"));
  char buf[256];
  if (d == 0.0) {
    std::string z = prec == 1 ? "0" : ("0." + std::string((size_t)(prec - 1), '0'));
    return fromPtr(TAG_STR, rt->newString(z));
  }
  int e = (int)std::floor(std::log10(std::fabs(d)));
  if (e < -6 || e >= prec) {
    snprintf(buf, sizeof buf, "%.*e", prec - 1, d);
    return fromPtr(TAG_STR, rt->newString(normJsExp(buf)));
  }
  int frac = std::max(0, prec - 1 - e);
  snprintf(buf, sizeof buf, "%.*f", frac, d);
  return fromPtr(TAG_STR, rt->newString(buf));
}

[[gnu::noinline, gnu::cold]] JSVal natNumToString(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  double d = thisNumberValue(rt, th);
  int radix = 10;
  if (n > 0 && a[0] != JS_UNDEF) {
    double rd = rt->toNumberVal(a[0]);
    if (std::isnan(rd))
      rt->throwRangeError("toString() radix argument must be between 2 and 36");
    double rint = std::trunc(rd);
    if (!std::isfinite(rint) || rint < 2.0 || rint > 36.0)
      rt->throwRangeError("toString() radix argument must be between 2 and 36");
    radix = (int)rint;
  }
  if (radix == 10 || !std::isfinite(d))
    return fromPtr(TAG_STR, rt->newString(rt->toString(fromNum(d))));
  if (d == 0.0)
    return fromPtr(TAG_STR, rt->newString("0"));
  bool neg = d < 0;
  double ad = neg ? -d : d;
  double intPart = std::floor(ad);
  double fracPart = ad - intPart;
  static const char* dig = "0123456789abcdefghijklmnopqrstuvwxyz";
  std::string s;
  if (intPart == 0.0) {
    s.push_back('0');
  } else {
    double rem = intPart;
    while (rem >= 1.0) {
      double q = std::floor(rem / radix);
      int r = (int)(rem - q * radix);
      if (r < 0)
        r = 0;
      if (r >= radix)
        r = radix - 1;
      s.push_back(dig[r]);
      rem = q;
    }
    std::reverse(s.begin(), s.end());
  }
  if (fracPart > 0.0) {
    s.push_back('.');
    for (int k = 0; k < 52 && fracPart > 1e-15; k++) {
      fracPart *= radix;
      int di = (int)std::floor(fracPart);
      if (di >= radix)
        di = radix - 1;
      s.push_back(dig[di]);
      fracPart -= di;
    }
  }
  if (neg)
    s.insert(s.begin(), '-');
  return fromPtr(TAG_STR, rt->newString(s));
}

// The value of digits that are beyond 2^53, rounded once for the radixes of which ECMA-262 asks it: 10 and the powers of 2
double longInteger(const std::string& digits, int radix) {
  if (radix == 10)
    return std::strtod(digits.c_str(), nullptr);
  if ((radix & (radix - 1)) == 0) {
    int per = 0, left = 0;
    while ((1 << per) < radix)
      per++;
    u64 bits = 0;
    bool more = false;  // a one among the bits that are left out
    for (char c : digits)
      if (bits >> 58) {
        left += left < 2048 ? per : 0;
        more |= c != '0';
      } else
        bits = bits << per | (u64)digitOf(c);
    return std::ldexp((double)(bits | (u64)more), left);
  }
  double val = 0.0;  // in parts of 32 bits
  u64 part = 0, mult = 1;
  for (char c : digits) {
    if (mult * radix > 0xffffffffu / 36) {
      val = val * (double)mult + (double)part;
      part = 0, mult = 1;
    }
    part = part * radix + digitOf(c);
    mult *= radix;
  }
  return val * (double)mult + (double)part;
}

JSVal natParseInt(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    return fromNum(std::nan(""));
  if (isNum(a[0]) && (n == 1 || a[1] == JS_UNDEF ||
                      (isNum(a[1]) && (asNum(a[1]) == 0.0 || asNum(a[1]) == 10.0)))) {
    double d = asNum(a[0]);
    if (d == 0.0)
      return fromNum(0.0);
    double ad = std::abs(d);
    if (ad >= 1e-6 && ad < 1e21)
      return fromNum(std::trunc(d));
  }
  std::string made;
  std::string_view s = isTag(a[0], TAG_STR) ? strView(asPtr<JSString>(a[0])) : (made = rt->toString(a[0]));
  size_t i = s.size() - trimWs(s, true, false).size();
  bool neg = false;
  if (i < s.size() && (s[i] == '-' || s[i] == '+'))
    neg = (s[i++] == '-');
  int radix = n > 1 && a[1] != JS_UNDEF ? (int)toInt32(fromNum(rt->toNumberVal(a[1]))) : 0;
  if (radix == 0)
    if (i + 1 < s.size() && s[i] == '0' && (s[i + 1] == 'x' || s[i + 1] == 'X')) {
      radix = 16;
      i += 2;
    } else
      radix = 10;
  else if (radix == 16 && i + 1 < s.size() && s[i] == '0' && (s[i + 1] == 'x' || s[i + 1] == 'X'))
    i += 2;
  if (radix < 2 || radix > 36)
    return fromNum(std::nan(""));
  const size_t first = i;
  double val = 0.0;
  for (int d; i < s.size() && (d = digitOf(s[i])) < radix; i++)
    val = val * radix + d;
  const bool any = i > first;
  if (val >= 9007199254740992.0)  // each step has rounded
    val = longInteger(std::string(s.substr(first, i - first)), radix);
  return fromNum(any ? (neg ? -val : val) : std::nan(""));
}

JSVal natParseFloat(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    return fromNum(std::nan(""));
  std::string s = rt->toString(a[0]);
  size_t len = s.size(), i = len - trimWs(s, true, false).size();
  if (i >= len)
    return fromNum(std::nan(""));
  size_t start = i;
  bool neg = false;
  if (s[i] == '-' || s[i] == '+') {
    neg = (s[i] == '-');
    i++;
  }
  if (i + 8 <= len && s.compare(i, 8, "Infinity") == 0)
    return fromNum(neg ? -INFINITY : INFINITY);
  if (i >= len)
    return fromNum(std::nan(""));
  // ES §19.2.4: parseFloat only parses decimal numbers (not 0x hex floats or inf/nan)
  size_t dStart = i;
  while (i < len && s[i] >= '0' && s[i] <= '9')
    i++;
  bool hasInt = (i > dStart);
  bool hasFrac = false;
  if (i < len && s[i] == '.') {
    size_t fStart = ++i;
    while (i < len && s[i] >= '0' && s[i] <= '9')
      i++;
    hasFrac = (i > fStart);
  }
  if (!hasInt && !hasFrac)
    return fromNum(std::nan(""));
  size_t numEnd = i;
  if (i < len && (s[i] == 'e' || s[i] == 'E')) {
    size_t ei = i + 1;
    if (ei < len && (s[ei] == '+' || s[ei] == '-'))
      ei++;
    size_t eDig = ei;
    while (ei < len && s[ei] >= '0' && s[ei] <= '9')
      ei++;
    if (ei > eDig)
      numEnd = ei;
  }
  std::string sub = s.substr(start, numEnd - start);
  char* end = nullptr;
  double d = std::strtod(sub.c_str(), &end);
  return fromNum(end == sub.c_str() ? std::nan("") : d);
}

[[gnu::noinline, gnu::cold]] JSVal objectOwnStringKeys(JSRuntime* rt, const JSVal* a, u32 n, bool onlyEnum) {
  if (n == 0 || isNullish(a[0]))
    rt->throwTypeError("Cannot convert undefined or null to object");
  JSArray* out = rt->newArray(0);
  JSVal outV = fromPtr(TAG_ARR, out);
  JSVal roots[4] = {a[0], outV, JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 4};
  rt->gcTop = &gf;
  auto pushKey = [&](JSVal kv) {
    rt->arrAppend(asPtr<JSArray>(roots[1]), kv);
  };
  // The shape of an ordinary object has its names in their order
  constexpr u32 kOwnWay = OBJ_PROXY | OBJ_HAS_ACC | OBJ_DICT | OBJ_HAS_META | OBJ_CTOR_META | OBJ_ARGS_META | OBJ_ODD;
  if (JSObject* o = isTag(a[0], TAG_OBJ) ? asPtr<JSObject>(a[0]) : nullptr; o && !(o->flags & kOwnWay) && !rt->shapes[o->shapeId].hasIdxKey) {
    const std::vector<u32>& names = rt->shapes[o->shapeId].propOrder;
    rt->arrEnsure(out, (u32)names.size());
    for (u32 pid : names)
      if (!rt->propIsSym[pid])
        pushKey(fromPtr(TAG_STR, rt->propStrs[pid]));
    rt->gcTop = gf.prev;
    return outV;
  }
  auto pushObjKeys = [&](JSObject* o, bool ofFunc = false, bool ofArr = false) {
    if (o->flags & OBJ_PROXY) {
      roots[2] = rt->proxyOwnKeys(o);
      if (isTag(roots[2], TAG_ARR)) {
        u32 klen = asPtr<JSArray>(roots[2])->len;
        for (u32 i = 0; i < klen; i++) {
          JSVal kv = asPtr<JSArray>(roots[2])->data[i];
          if (!isTag(kv, TAG_STR))
            continue;
          if (onlyEnum) {
            roots[3] = rt->proxyGetOwnPropDesc(o, kv);
            if (!isTag(roots[3], TAG_OBJ) ||
                !isTruthy(rt->getObjProp(asPtr<JSObject>(roots[3]), rt->internProp("enumerable"))))
              continue;
          }
          pushKey(kv);
        }
      }
      return;
    }
    if ((o->flags & OBJ_NATIVE) && o->nativeKind == NK_PRIM_BOX) {
      JSVal bv = static_cast<JSPrimBox*>(o->nativeData)->val;
      if (isTag(bv, TAG_STR)) {
        JSString* s = asPtr<JSString>(bv);
        u32 slen = rt->strU16Len(s);
        for (u32 i = 0; i < slen; i++)
          pushKey(fromPtr(TAG_STR, rt->newString(std::to_string(i))));
      }
    }
    const OnFrame<std::vector<u32>> ord(rt, rt->objAllOwnKeys(o, true, false));
    for (u32 pid : ord)
      if (u32 idx; ofArr && rt->isArrayIndexPid(pid, idx))
        continue;
      else if (!onlyEnum ? !ofFunc || (pid != rt->propLength && pid != rt->propName && pid != rt->propPrototype)
                    : rt->isPropEnumerable(o, pid))
        pushKey(fromPtr(TAG_STR, rt->propStrs[pid]));
  };
  if (isTag(a[0], TAG_OBJ)) {
    pushObjKeys(asPtr<JSObject>(a[0]));
  } else if (isTag(a[0], TAG_ARR)) {
    JSArray* arr = asPtr<JSArray>(a[0]);
    const OnFrame<std::vector<u32>> idxs(rt, rt->arrOwnIdxs(arr));
    for (u32 i : idxs)
      if (u32 pid; !onlyEnum || !rt->arrOddElem(arr, i, pid) || rt->isPropEnumerable(arr->propsObj, pid))
        pushKey(fromPtr(TAG_STR, rt->newString(std::to_string(i))));
    if (!onlyEnum && !(arr->flags & ARR_HOST_LIST))
      pushKey(fromPtr(TAG_STR, rt->propStrs[rt->propLength]));
    if (arr->flags & ARR_RE_MATCH)
      rt->materializeReMatchProps(arr);
    if (arr->flags & ARR_HAS_PROPS) {
      if (arr->propsObj)
        pushObjKeys(arr->propsObj, false, true);
    }
  } else if (isTag(a[0], TAG_TYPED)) {
    JSTypedArray* t = asPtr<JSTypedArray>(a[0]);
    for (u32 i = 0; i < t->len; i++)
      pushKey(fromPtr(TAG_STR, rt->newString(std::to_string(i))));
    if (t->namedProps)
      pushObjKeys(t->namedProps);
  } else if (isTag(a[0], TAG_STR)) {
    JSString* s = asPtr<JSString>(a[0]);
    u32 slen = rt->strU16Len(s);
    for (u32 i = 0; i < slen; i++)
      pushKey(fromPtr(TAG_STR, rt->newString(std::to_string(i))));
    if (!onlyEnum)
      pushKey(fromPtr(TAG_STR, rt->propStrs[rt->propLength]));
  } else if (isTag(a[0], TAG_FUNC)) {
    JSClosure* cl = asPtr<JSClosure>(a[0]);
    if (!onlyEnum)
      for (u32 pid : {rt->propLength, rt->propName, rt->propPrototype})
        if (rt->isFuncBuiltin(cl, pid) || (pid == rt->propPrototype && JSRuntime::funcHasLazyProto(cl)) ||
            (cl->props && rt->objHasOwnAny(cl->props, pid)))
          pushKey(fromPtr(TAG_STR, rt->propStrs[pid]));
    if (cl->props)
      pushObjKeys(cl->props, true);
  }
  rt->gcTop = gf.prev;
  return outV;
}

JSVal natObjectCreate(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0 || (a[0] != JS_NULL && !isObjectLike(a[0])))
    rt->throwTypeError("Object prototype may only be an Object or null");
  JSVal protoArg = a[0];
  JSVal descArg = (n > 1) ? a[1] : JS_UNDEF;
  JSVal argRoots[2] = {protoArg, descArg};
  GcFrame agf{rt->gcTop, argRoots, 2};
  rt->gcTop = &agf;
  JSObject* o = nullptr;
  if (isTag(argRoots[0], TAG_OBJ) && !(asPtr<JSObject>(argRoots[0])->flags & OBJ_PROXY)) {
    JSObject* p = asPtr<JSObject>(argRoots[0]);
    rt->markProtoChain(p);
    o = rt->newObject(rt->rootShapeForProto(p), p);
  } else if (isObjectLike(argRoots[0])) {
    o = rt->newObject();
    rt->setProtoOfNew(o, argRoots[0]);
  } else {
    o = rt->newObject(0, nullptr);
    o->proto = nullptr;
  }
  JSVal ov = fromPtr(TAG_OBJ, o);
  if (argRoots[1] != JS_UNDEF) {
    if (!isObjectLike(argRoots[1])) {
      rt->gcTop = agf.prev;
      rt->throwTypeError("Property descriptors must be an object");
    }
    JSObject* props = isTag(argRoots[1], TAG_OBJ) ? asPtr<JSObject>(argRoots[1]) : nullptr;
    JSVal roots[3] = {ov, argRoots[1], JS_UNDEF};
    GcFrame gf{rt->gcTop, roots, 3};
    rt->gcTop = &gf;
    if (props && (props->flags & OBJ_PROXY)) {
      JSVal keys = rt->proxyOwnKeys(props);
      roots[2] = keys;
      if (isTag(keys, TAG_ARR)) {
        JSArray* ka = asPtr<JSArray>(keys);
        for (u32 i = 0; i < ka->len; i++) {
          JSVal kv = ka->data[i];
          JSVal pd = rt->proxyGetOwnPropDesc(props, kv);
          if (isTag(pd, TAG_OBJ) && isTruthy(rt->getObjProp(asPtr<JSObject>(pd), rt->internProp("enumerable")))) {
            JSVal desc = rt->proxyGet(props, kv, roots[1]);
            JSVal da[3] = {ov, kv, desc};
            natObjectDefineProperty(rt, JS_UNDEF, da, 3);
          }
        }
      }
    } else if (props) {
      const OnFrame<std::vector<u32>> ord(rt, rt->objAllOwnKeys(props, true, true));
      for (u32 pid : ord) {
        JSObject* po = asPtr<JSObject>(roots[1]);
        if (!rt->objHasOwnAny(po, pid) || !rt->isPropEnumerable(po, pid))
          continue;
        roots[2] = rt->getObjProp(po, pid);
        JSVal da[3] = {roots[0], rt->propKeyToVal(pid), roots[2]};
        natObjectDefineProperty(rt, JS_UNDEF, da, 3);
      }
    }
    rt->gcTop = gf.prev;
  }
  rt->gcTop = agf.prev;
  return ov;
}

// Copies the properties of an ordinary object if no getter, setter or trap can take part: `dst`, which is rooted, is
// ordinary too, or undefined for a new object. `set` is for Object.assign(), which does not define them
bool copyPlainProps(JSRuntime* rt, JSVal& dst, JSObject* s, const std::vector<u32>* excl, bool set) {
  constexpr u32 kOwnWay = OBJ_PROXY | OBJ_HAS_ACC | OBJ_DICT | OBJ_HAS_META | OBJ_CTOR_META | OBJ_ARGS_META | OBJ_ODD;
  JSObject* d = isTag(dst, TAG_OBJ) ? asPtr<JSObject>(dst) : nullptr;
  if ((s->flags & kOwnWay) || (d ? (d->flags & (OBJ_SLOW_SET | OBJ_ODD | OBJ_KEPT_META)) != 0 : set || dst != JS_UNDEF))
    return false;
  const Shape& sh = rt->shapes[s->shapeId];
  bool all = !excl && !sh.hasSlowSet && !sh.hasAcc && s->proto == rt->objProto && (!d || (d->shapeId == 0 && d->proto == rt->objProto));
  for (const JSObject* p = set ? d->proto : nullptr; p; p = p->proto)
    if (p->flags & (OBJ_PROXY | OBJ_ODD | OBJ_EXOTIC_PROTO | OBJ_ARGS_META | OBJ_FROZEN))
      return false;
  for (const u32 pid : sh.propOrder) {
    if (pid == rt->propSymHasInstance || (set && (pid == rt->propProto || rt->hasAnyRO(pid) || rt->hasAnyAccessor(pid))))
      return false;
    all &= rt->propIsSym[pid] < 2;
  }
  if (!d) {
    d = rt->newObject(all ? s->shapeId : 0, rt->objProto);
    dst = fromPtr(TAG_OBJ, d);
  } else if (all) {
    if (sh.nslots > d->cap)
      rt->growSlots(d, sh.nslots - 1);
    d->shapeId = s->shapeId;
    rt->bumpObjMetaEpochTrans(0);
  }
  if (all) {
    std::copy(s->slots, s->slots + sh.nslots, d->slots);
    if (s->flags & OBJ_HAS_HEAP) {
      d->flags |= OBJ_HAS_HEAP;
      JSRuntime::wbObj(d);
    }
    return true;
  }
  for (const u32 pid : sh.propOrder)
    if (rt->propIsSym[pid] < 2 && !(excl && std::find(excl->begin(), excl->end(), pid) != excl->end()))
      rt->storeOwn(d, pid, s->slots[sh.propSlot.find(pid)], nullptr);
  return true;
}

[[gnu::noinline]] void copyOwnEnumProps(JSRuntime* rt, JSVal dst, JSVal src,
                                               const std::vector<u32>* excl, bool useSetStrict) {
  if (isNullish(src))
    return;
  JSVal roots[5] = {dst, src, JS_UNDEF, JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 5};
  rt->gcTop = &gf;
  if (isTag(src, TAG_OBJ) && copyPlainProps(rt, roots[0], asPtr<JSObject>(src), excl, useSetStrict)) {
    rt->gcTop = gf.prev;
    return;
  }
  auto isExcluded = [&](u32 pid) -> bool {
    return excl && std::find(excl->begin(), excl->end(), pid) != excl->end();
  };
  auto writePid = [&](u32 pid, JSVal val) {
    roots[4] = val;
    if (useSetStrict) {
      if (isTag(roots[0], TAG_OBJ) || isTag(roots[0], TAG_FUNC)) {
        rt->setProp(roots[0], pid, roots[4], nullptr, true);
      } else {
        roots[3] = rt->propKeyToVal(pid);
        rt->setElem(roots[0], roots[3], roots[4], nullptr, true);
      }
    } else {
      js_def_accessor(rt, roots[0], pid, roots[4], 3);
    }
  };
  auto writeKeyVal = [&](JSVal kv, JSVal val) {
    roots[3] = kv;
    roots[4] = val;
    if (useSetStrict)
      rt->setElem(roots[0], roots[3], roots[4], nullptr, true);
    else
      js_def_accessor_dyn(rt, roots[0], roots[3], roots[4], 3);
  };
  if (isTag(roots[1], TAG_OBJ)) {
    JSObject* s = asPtr<JSObject>(roots[1]);
    if (s->flags & OBJ_PROXY) {
      roots[2] = rt->proxyOwnKeys(s);
      if (isTag(roots[2], TAG_ARR)) {
        u32 klen = asPtr<JSArray>(roots[2])->len;
        for (u32 i = 0; i < klen; i++) {
          roots[3] = asPtr<JSArray>(roots[2])->data[i];
          if (excl && isExcluded(rt->propKeyId(roots[3])))
            continue;
          roots[4] = rt->proxyGetOwnPropDesc(asPtr<JSObject>(roots[1]), roots[3]);
          if (!isTag(roots[4], TAG_OBJ))
            continue;
          if (!isTruthy(rt->getObjProp(asPtr<JSObject>(roots[4]), rt->internProp("enumerable"))))
            continue;
          JSVal pv = rt->proxyGet(asPtr<JSObject>(roots[1]), roots[3], roots[1]);
          writeKeyVal(roots[3], pv);
        }
      }
    } else {
      if ((s->flags & OBJ_NATIVE) && s->nativeKind == NK_PRIM_BOX) {
        JSVal bv = static_cast<JSPrimBox*>(s->nativeData)->val;
        if (isTag(bv, TAG_STR)) {
          JSString* str = asPtr<JSString>(bv);
          u32 slen = rt->strU16Len(str);
          for (u32 i = 0; i < slen; i++) {
            u32 pid = rt->internProp(std::to_string(i));
            if (isExcluded(pid))
              continue;
            JSVal ch = rt->getElem(bv, fromNum((double)i));
            writePid(pid, ch);
          }
        }
      }
      const OnFrame<std::vector<u32>> pids(rt, rt->objAllOwnKeys(s, true, true));
      for (u32 pid : pids) {
        if (isExcluded(pid))
          continue;
        s = asPtr<JSObject>(roots[1]);
        if (!rt->objHasOwnAny(s, pid) || !rt->isPropEnumerable(s, pid))
          continue;
        JSVal sv = rt->getObjProp(s, pid);
        writePid(pid, sv);
      }
    }
  } else if (isTag(roots[1], TAG_STR)) {
    JSString* str = asPtr<JSString>(roots[1]);
    u32 slen = rt->strU16Len(str);
    for (u32 i = 0; i < slen; i++) {
      u32 pid = rt->internProp(std::to_string(i));
      if (isExcluded(pid))
        continue;
      JSVal ch = rt->getElem(roots[1], fromNum((double)i));
      writePid(pid, ch);
    }
  } else if (isTag(roots[1], TAG_ARR)) {
    JSArray* arr = asPtr<JSArray>(roots[1]);
    if (arr->flags & ARR_RE_MATCH)
      rt->materializeReMatchProps(arr);
    const OnFrame<std::vector<u32>> idxs(rt, rt->arrOwnIdxs(arr));
    for (u32 i : idxs) {
      u32 pid = rt->internProp(std::to_string(i));
      if (isExcluded(pid))
        continue;
      arr = asPtr<JSArray>(roots[1]);
      if (u32 odd; rt->arrOddElem(arr, i, odd) ? !rt->isPropEnumerable(arr->propsObj, odd) : i >= arr->len || rt->isArrHole(arr, i))
        continue;
      JSVal ev = rt->getElem(roots[1], fromNum((double)i));
      writePid(pid, ev);
    }
    arr = asPtr<JSArray>(roots[1]);
    if ((arr->flags & ARR_HAS_PROPS) && arr->propsObj) {
      const OnFrame<std::vector<u32>> pids(rt, rt->objAllOwnKeys(arr->propsObj, true, true));
      for (u32 pid : pids) {
        if (u32 idx; isExcluded(pid) || rt->isArrayIndexPid(pid, idx))
          continue;
        arr = asPtr<JSArray>(roots[1]);
        JSObject* po = (arr->flags & ARR_HAS_PROPS) ? arr->propsObj : nullptr;
        if (!po || !rt->objHasOwnAny(po, pid) || !rt->isPropEnumerable(po, pid))
          continue;
        JSVal sv = rt->getProp(roots[1], pid);
        writePid(pid, sv);
      }
    }
  } else if (isTag(roots[1], TAG_TYPED)) {
    u32 tlen = asPtr<JSTypedArray>(roots[1])->len;
    for (u32 i = 0; i < tlen; i++) {
      u32 pid = rt->internProp(std::to_string(i));
      if (isExcluded(pid))
        continue;
      JSVal ev = rt->getElem(roots[1], fromNum((double)i));
      writePid(pid, ev);
    }
  } else if (isTag(roots[1], TAG_FUNC)) {
    JSClosure* cl = asPtr<JSClosure>(roots[1]);
    if (cl->props) {
      const OnFrame<std::vector<u32>> pids(rt, rt->objAllOwnKeys(cl->props, true, true));
      for (u32 pid : pids) {
        if (isExcluded(pid))
          continue;
        cl = asPtr<JSClosure>(roots[1]);
        if (!cl->props || !rt->objHasOwnAny(cl->props, pid) || !rt->isPropEnumerable(cl->props, pid))
          continue;
        JSVal sv = rt->getProp(roots[1], pid);
        writePid(pid, sv);
      }
    }
  }
  rt->gcTop = gf.prev;
}

JSVal natObjectAssign(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0 || isNullish(a[0]))
    rt->throwTypeError("Cannot convert undefined or null to object");
  JSVal to = isObjectLike(a[0]) ? a[0] : rt->boxPrimitive(a[0]);
  if (n <= 1)
    return to;
  // Copy args out of vstack in case getters reallocate vstack during iteration.
  OnFrame<std::vector<JSVal>> roots(rt);
  roots.reserve(n);
  roots.push_back(to);
  for (u32 i = 1; i < n; i++)
    roots.push_back(a[i]);
  GcFrame gf{rt->gcTop, roots.data(), (u32)roots.size()};
  rt->gcTop = &gf;
  for (u32 i = 1; i < n; i++)
    if (!isNullish(roots[i]))
      copyOwnEnumProps(rt, roots[0], roots[i], nullptr, true);
  rt->gcTop = gf.prev;
  return roots[0];
}

// HasOwnProperty for a property key, which is a symbol, a string or a number
bool hasOwnVal(JSRuntime* rt, JSVal obj, JSVal key) {
  const double num = isNum(key) ? asNum(key) : -1.0;
  u32 idx = num >= 0.0 && num < (double)UINT32_MAX && num == (double)(u32)num ? (u32)num : UINT32_MAX, pid = UINT32_MAX;
  const bool isObj = isTag(obj, TAG_OBJ);
  if (isObj || idx == UINT32_MAX) {
    pid = rt->propKeyId(key);
    idx = rt->propArrIdx[pid];
  }
  const auto inStr = [&](JSString* s) { return idx != UINT32_MAX ? idx < rt->strU16Len(s) : pid == rt->propLength; };
  if (isObj) {
    JSObject* o = asPtr<JSObject>(obj);
    if (o->flags & OBJ_PROXY)
      return rt->proxyGetOwnPropDesc(o, rt->propKeyToVal(pid)) != JS_UNDEF;
    if (rt->objHasOwnAny(o, pid))
      return true;
    if ((o->flags & OBJ_NATIVE) && o->nativeKind == NK_HOST_NAMED)
      return rt->hostNamed(o, pid, nullptr);
    if ((o->flags & OBJ_NATIVE) && o->nativeKind == NK_PRIM_BOX)
      if (const JSVal prim = static_cast<JSPrimBox*>(o->nativeData)->val; isTag(prim, TAG_STR))
        return inStr(asPtr<JSString>(prim));
    return false;
  }
  if (isTag(obj, TAG_STR))
    return inStr(asPtr<JSString>(obj));
  if (isTag(obj, TAG_ARR)) {
    JSArray* arr = asPtr<JSArray>(obj);
    if (idx != UINT32_MAX)
      return (idx < arr->len && !rt->isArrHole(arr, idx)) || rt->arrOddElem(arr, idx, pid);
    if (pid == rt->propLength)
      return !(arr->flags & ARR_HOST_LIST);
    if (arr->flags & ARR_RE_MATCH)
      return pid == rt->propIndex || pid == rt->propInput || pid == rt->propGroups;
    return (arr->flags & ARR_HAS_PROPS) && arr->propsObj && rt->objHasOwnAny(arr->propsObj, pid);
  }
  if (isTag(obj, TAG_TYPED)) {
    JSTypedArray* t = asPtr<JSTypedArray>(obj);
    return idx != UINT32_MAX ? idx < t->len : t->namedProps && rt->objHasOwnAny(t->namedProps, pid);
  }
  if (isTag(obj, TAG_FUNC)) {
    JSClosure* cl = asPtr<JSClosure>(obj);
    if (pid == UINT32_MAX)
      pid = rt->propKeyId(key);
    return rt->isFuncBuiltin(cl, pid) || (pid == rt->propPrototype && JSRuntime::funcHasLazyProto(cl)) || (cl->props && rt->objHasOwnAny(cl->props, pid));
  }
  return false;
}

JSVal natObjectDefineProperties(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 2 || !isObjectLike(a[0]))
    rt->throwTypeError("Object.defineProperties called on non-object");
  if (isNullish(a[1]))
    rt->throwTypeError("Cannot convert undefined or null to object");
  if (isTag(a[1], TAG_OBJ)) {
    JSObject* props = asPtr<JSObject>(a[1]);
    JSVal roots[4] = {a[0], a[1], JS_UNDEF, JS_UNDEF};
    GcFrame gf{rt->gcTop, roots, 4};
    rt->gcTop = &gf;
    if (props->flags & OBJ_PROXY) {
      roots[2] = rt->proxyOwnKeys(props);
      if (isTag(roots[2], TAG_ARR)) {
        u32 klen = asPtr<JSArray>(roots[2])->len;
        for (u32 i = 0; i < klen; i++) {
          JSVal kv = asPtr<JSArray>(roots[2])->data[i];
          roots[3] = rt->proxyGetOwnPropDesc(asPtr<JSObject>(roots[1]), kv);
          if (isTag(roots[3], TAG_OBJ) &&
              isTruthy(rt->getObjProp(asPtr<JSObject>(roots[3]), rt->internProp("enumerable")))) {
            roots[3] = rt->proxyGet(asPtr<JSObject>(roots[1]), kv, roots[1]);
            JSVal da[3] = {roots[0], kv, roots[3]};
            natObjectDefineProperty(rt, JS_UNDEF, da, 3);
          }
        }
      }
    } else {
      const OnFrame<std::vector<u32>> ord(rt, rt->objAllOwnKeys(props, true, true));
      for (u32 pid : ord) {
        JSObject* po = asPtr<JSObject>(roots[1]);
        if (!rt->objHasOwnAny(po, pid) || !rt->isPropEnumerable(po, pid))
          continue;
        roots[2] = rt->getObjProp(po, pid);
        JSVal da[3] = {roots[0], rt->propKeyToVal(pid), roots[2]};
        natObjectDefineProperty(rt, JS_UNDEF, da, 3);
      }
    }
    rt->gcTop = gf.prev;
  }
  return a[0];
}

JSVal natObjPropIsEnum(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const JSVal key = toPropKey(rt, n > 0 ? a[0] : JS_UNDEF);
  if (isNullish(th))
    rt->throwTypeError("Cannot convert undefined or null to object");
  if (isTag(th, TAG_OBJ) && !(asPtr<JSObject>(th)->flags & (OBJ_PROXY | OBJ_ODD))) {
    JSObject* o = asPtr<JSObject>(th);
    u32 pid = rt->propKeyId(key);
    return (rt->objHasOwnAny(o, pid) && rt->isPropEnumerable(o, pid)) ? JS_TRUE : JS_FALSE;
  }
  JSVal da[2] = {th, key};
  JSVal d = natObjectGetOwnPropDesc(rt, JS_UNDEF, da, 2);
  return isTag(d, TAG_OBJ) && isTruthy(rt->getObjProp(asPtr<JSObject>(d), rt->internProp("enumerable"))) ? JS_TRUE : JS_FALSE;
}

JSVal natObjIsPrototypeOf(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (isNullish(th))
    rt->throwTypeError("Cannot convert undefined or null to object");
  if (n == 0 || !isObjectLike(a[0]) || !isObjectLike(th))
    return JS_FALSE;
  JSVal cur = a[0];
  for (u32 proxies = 0;;) {
    JSVal proto = rt->nextProto(cur, proxies);
    if (!isObjectLike(proto))
      return JS_FALSE;
    if (proto == th)
      return JS_TRUE;
    cur = proto;
  }
  return JS_FALSE;
}

JSVal natObjDefGetterSetter(JSRuntime* rt, JSVal th, const JSVal* a, u32 n, bool isSet) {
  if (isNullish(th))
    rt->throwTypeError("Cannot convert undefined or null to object");
  if (n < 2 || !rt->isCallable(a[1]))
    rt->throwTypeError("Getter/setter must be a function");
  if (isTag(th, TAG_ARR)) {
    defineArrAccessor(rt, th, a[0], a[1], isSet);
    return JS_UNDEF;
  }
  JSObject* o = nullptr;
  if (isTag(th, TAG_OBJ))
    o = asPtr<JSObject>(th);
  else if (isTag(th, TAG_FUNC)) {
    JSClosure* cl = asPtr<JSClosure>(th);
    if (!cl->props) {
      cl->props = rt->newObject(0, rt->funcProtoFor(cl));
      JSRuntime::wbClosure(cl);
    }
    o = cl->props;
  } else
    return JS_UNDEF;
  u32 pid = rt->propKeyId(a[0]);
  if (o->flags & OBJ_PROXY) {
    JSObject* d = rt->newObject(0, rt->objProto);
    JSVal dv = fromPtr(TAG_OBJ, d);
    GcFrame gf{rt->gcTop, &dv, 1};
    rt->gcTop = &gf;
    rt->setObjProp(d, rt->internProp(isSet ? "set" : "get"), a[1]);
    rt->setObjProp(d, rt->internProp("enumerable"), JS_TRUE);
    rt->setObjProp(d, rt->internProp("configurable"), JS_TRUE);
    if (!rt->proxyDefineProperty(o, rt->propKeyToVal(pid), dv))
      rt->throwTypeError("Cannot redefine property: " + rt->propNames[pid]);
    rt->gcTop = gf.prev;
    return JS_UNDEF;
  }
  rt->materializeMeta(o, pid);
  rt->defineAccessor(o, pid, a[1], isSet);
  rt->setObjSlowFlags(o, OBJ_HAS_META);
  ObjSlabPool::markSlow(o);
  rt->propMeta[o][pid] = PropMeta{true, true, true};
  if (o->flags & OBJ_PROTO)
    rt->bumpProtoEpochProp(pid);
  return JS_UNDEF;
}

JSVal natObjLookupGetterSetter(JSRuntime* rt, JSVal th, const JSVal* a, u32 n, bool isSet) {
  if (isNullish(th))
    rt->throwTypeError("Cannot convert undefined or null to object");
  if (n == 0)
    return JS_UNDEF;
  u32 pid = rt->propKeyId(a[0]);
  JSVal cur = isObjectLike(th) ? th : JS_NULL;
  for (u32 proxies = 0; isObjectLike(cur);) {
    JSObject* p = isTag(cur, TAG_OBJ) ? asPtr<JSObject>(cur)
                  : isTag(cur, TAG_FUNC)                                         ? asPtr<JSClosure>(cur)->props
                  : isTag(cur, TAG_TYPED)                                        ? asPtr<JSTypedArray>(cur)->namedProps
                  : isTag(cur, TAG_ARR) && (asPtr<JSArray>(cur)->flags & ARR_HAS_PROPS) ? asPtr<JSArray>(cur)->propsObj
                                                                                 : nullptr;
    if (p) {
      if (p->flags & OBJ_HAS_ACC) {
        auto ait = rt->findAccessors(p, pid);
        if (ait != rt->accessors.end()) {
          auto pit = ait->second.find(pid);
          if (pit != ait->second.end())
            return isSet ? pit->second.setter : pit->second.getter;
        }
      }
      if (rt->objHasOwn(p, pid))
        return JS_UNDEF;
    }
    cur = rt->nextProto(cur, proxies);
  }
  return JS_UNDEF;
}

[[gnu::noinline, gnu::cold]] JSVal natObjToString(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (th == JS_UNDEF)
    return fromPtr(TAG_STR, rt->newString("[object Undefined]"));
  if (th == JS_NULL)
    return fromPtr(TAG_STR, rt->newString("[object Null]"));
  const char* builtinTag = "Object";
  if (rt->isArrayVal(th)) {
    builtinTag = "Array";
  } else if (isTag(th, TAG_FUNC)) {
    builtinTag = "Function";
  } else if (isTag(th, TAG_STR)) {
    builtinTag = "String";
  } else if (isNum(th)) {
    builtinTag = "Number";
  } else if (th == JS_TRUE || th == JS_FALSE) {
    builtinTag = "Boolean";
  } else if (isSym(th)) {
    builtinTag = "Symbol";
  } else if (isBigInt(th)) {
    builtinTag = "BigInt";
  } else if (isTag(th, TAG_TYPED)) {
    static const char* kTaNames[] = {"Float64Array", "Int32Array", "Uint8Array", "Float32Array", "Uint32Array",
                                     "Int16Array", "Uint16Array", "Int8Array", "BigInt64Array", "BigUint64Array",
                                     "Float16Array", "Uint8ClampedArray"};
    u32 k = asPtr<JSTypedArray>(th)->kind;
    builtinTag = k < countof(kTaNames) ? kTaNames[k] : "TypedArray";
  } else if (isTag(th, TAG_OBJ)) {
    JSObject* o = asPtr<JSObject>(th);
    if ((o->flags & OBJ_ERROR) || isErrorProtoChain(rt, o))
      builtinTag = "Error";
    else if ((o->flags & OBJ_NATIVE) && o->nativeKind == NK_ARGS)
      builtinTag = "Arguments";
    else if ((o->flags & OBJ_NATIVE) && o->nativeKind == NK_PRIM_BOX) {
      JSVal bv = static_cast<JSPrimBox*>(o->nativeData)->val;
      if (isTag(bv, TAG_STR))
        builtinTag = "String";
      else if (isNum(bv))
        builtinTag = "Number";
      else if (bv == JS_TRUE || bv == JS_FALSE)
        builtinTag = "Boolean";
      else if (isSym(bv))
        builtinTag = "Symbol";
      else if (isBigInt(bv))
        builtinTag = "BigInt";
    } else if (asNative<JSDate, NK_DATE>(o))
      builtinTag = "Date";
    else if (asNative<JSRegExp, NK_REGEXP>(o))
      builtinTag = "RegExp";
  }
  JSVal tag = rt->getProp(th, rt->propSymToStringTag);
  if (isTag(tag, TAG_STR))
    return fromPtr(TAG_STR, rt->newString("[object " + std::string(strView(asPtr<JSString>(tag))) + "]"));
  return fromPtr(TAG_STR, rt->newString(std::string("[object ") + builtinTag + "]"));
}

JSVal makeNamedError(JSRuntime* rt, JSVal th, const char* nm, const JSVal* a, u32 n, u32 msgIdx) {
  JSObject* o = (isTag(th, TAG_OBJ) && isErrorProtoChain(rt, asPtr<JSObject>(th)))
                    ? asPtr<JSObject>(th)
                    : rt->newObject(0, rt->errorProtoFor(nm));
  o->flags |= OBJ_ERROR;
  JSVal ov = fromPtr(TAG_OBJ, o);
  GcFrame gf{rt->gcTop, &ov, 1};
  rt->gcTop = &gf;
  if (n > msgIdx && a[msgIdx] != JS_UNDEF)
    rt->setHiddenProp(o, rt->propMessage, fromPtr(TAG_STR, rt->newString(rt->toText(a[msgIdx]))));
  captureErrorStackTier1(rt, o);
  u32 optIdx = msgIdx + 1;
  if (n > optIdx && isTag(a[optIdx], TAG_OBJ)) {
    JSObject* opt = asPtr<JSObject>(a[optIdx]);
    if (rt->evalBin(B_IN, fromPtr(TAG_STR, rt->propStrs[rt->propCause]), a[optIdx]) == JS_TRUE)
      rt->setHiddenProp(o, rt->propCause, rt->getObjProp(opt, rt->propCause));
  }
  rt->gcTop = gf.prev;
  return ov;
}

JSVal natErrorToString(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (!isTag(th, TAG_OBJ))
    rt->throwTypeError("Error.prototype.toString requires an object");
  JSObject* o = asPtr<JSObject>(th);
  JSVal nv = rt->getObjProp(o, rt->propName);
  JSVal mv = rt->getObjProp(o, rt->propMessage);
  std::string name = nv == JS_UNDEF ? "Error" : rt->toString(nv);
  std::string msg = mv == JS_UNDEF ? "" : rt->toString(mv);
  if (name.empty())
    return fromPtr(TAG_STR, rt->newString(msg));
  if (msg.empty())
    return fromPtr(TAG_STR, rt->newString(name));
  return fromPtr(TAG_STR, rt->newString(name + ": " + msg));
}

JSVal natAggregateErrorCtor(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSVal err = makeNamedError(rt, th, "AggregateError", a, n, 1);
  JSVal roots[2] = {err, n > 0 ? a[0] : JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  OnFrame<std::vector<JSVal>> items(rt, n > 0 ? rt->iterableToVec(a[0]) : std::vector<JSVal>{});
  GcFrame gfItems{rt->gcTop, items.data(), items.size()};
  rt->gcTop = &gfItems;
  JSArray* ea = rt->newArray((u32)items.size());
  for (u32 i = 0; i < (u32)items.size(); i++)
    ea->data[i] = items[i];
  rt->setHiddenProp(asPtr<JSObject>(err), rt->internProp("errors"), fromPtr(TAG_ARR, ea));
  rt->gcTop = gf.prev;
  return err;
}

[[gnu::noinline, gnu::cold]] int domExceptionLegacyCode(std::string_view name) {
  static constexpr struct {
    const char* name;
    int code;
  } kCodes[] = {
      {"IndexSizeError", 1}, {"HierarchyRequestError", 3}, {"WrongDocumentError", 4}, {"InvalidCharacterError", 5}, {"NoModificationAllowedError", 7}, {"NotFoundError", 8}, {"NotSupportedError", 9}, {"InUseAttributeError", 10}, {"InvalidStateError", 11}, {"SyntaxError", 12}, {"InvalidModificationError", 13}, {"NamespaceError", 14}, {"InvalidAccessError", 15}, {"TypeMismatchError", 17}, {"SecurityError", 18}, {"NetworkError", 19}, {"AbortError", 20}, {"URLMismatchError", 21}, {"QuotaExceededError", 22}, {"TimeoutError", 23}, {"InvalidNodeTypeError", 24}, {"DataCloneError", 25}};
  for (const auto& e : kCodes)
    if (name == e.name)
      return e.code;
  return 0;
}

[[gnu::noinline, gnu::cold]] JSVal natDomExceptionCtor(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSObject* o = (isTag(th, TAG_OBJ) && asPtr<JSObject>(th)->proto != rt->objProto)
                    ? asPtr<JSObject>(th)
                    : rt->newObject(0, rt->domExceptionProto);
  o->flags |= OBJ_ERROR;
  JSVal ov = fromPtr(TAG_OBJ, o);
  GcFrame gf{rt->gcTop, &ov, 1};
  rt->gcTop = &gf;
  std::string msg = (n > 0 && a[0] != JS_UNDEF) ? rt->toString(a[0]) : "";
  std::string nm = (n > 1 && a[1] != JS_UNDEF) ? rt->toString(a[1]) : "Error";
  rt->setHiddenProp(o, rt->propName, fromPtr(TAG_STR, rt->newString(nm)));
  rt->setHiddenProp(o, rt->propMessage, fromPtr(TAG_STR, rt->newString(msg)));
  rt->setHiddenProp(o, rt->internProp("code"), fromNum((double)domExceptionLegacyCode(nm)));
  captureErrorStackTier1(rt, o);
  rt->gcTop = gf.prev;
  return ov;
}

// The elements of an array or of what is like one, as arguments. The caller has them in a GcFrame
void argsFromArrayLike(JSRuntime* rt, JSVal list, std::vector<JSVal>& out) {
  if (!isObjectLike(list))
    rt->throwTypeError("CreateListFromArrayLike called on non-object");
  JSArray* arr = isTag(list, TAG_ARR) ? asPtr<JSArray>(list) : nullptr;
  const uint64_t len = arr ? arr->len : toGenericLen(rt, list);
  if (len > 65536)
    rt->throwRangeError("Maximum call stack size exceeded");
  if (arr && !(arr->flags & (ARR_BIG_SPARSE | ARR_SPARSE | ARR_I32)) && len <= arr->cap)
    return out.assign(arr->data, arr->data + len);
  out.assign((size_t)len, JS_UNDEF);
  GcFrame gf{rt->gcTop, out.data(), out.size()};
  rt->gcTop = &gf;
  for (u32 i = 0; i < (u32)len; i++)
    out[i] = arr ? rt->arrRead(arr, i) : rt->getElem(list, fromNum((double)i));
  rt->gcTop = gf.prev;
}

// Calls with copies of two lists of arguments, which the callee may change
JSVal callWithCopy(JSRuntime* rt, JSVal callee, JSVal thisVal, const JSVal* head, u32 nHead, const JSVal* tail, u32 nTail) {
  constexpr u32 kFew = 16;  // on the stack
  JSVal few[kFew];
  const u64 n = (u64)nHead + nTail;
  OnFrame<std::vector<JSVal>> many(n > kFew ? rt : nullptr);
  JSVal* args = few;
  if (n > kFew) {
    many.resize(n);
    args = many.data();
  }
  if (n > kFew) {
    std::copy_n(head, nHead, args);
    std::copy_n(tail, nTail, args + nHead);
  } else {
    copyFewVals(head, nHead, args);
    copyFewVals(tail, nTail, args + nHead);
  }
  JSVal roots[2] = {callee, thisVal};
  GcFrame gf{rt->gcTop, roots, 2};
  GcFrame gfArgs{&gf, args, n};
  rt->gcTop = &gfArgs;
  const JSVal r = js_call_val(rt, callee, thisVal, n, args, nullptr);
  rt->gcTop = gf.prev;
  return r;
}

JSVal natFnApply(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (!isTag(th, TAG_FUNC) && !rt->isFnProto(th) &&
      !(isTag(th, TAG_OBJ) && (asPtr<JSObject>(th)->flags & OBJ_PROXY)))
    rt->throwTypeError("Function.prototype.apply was called on non-callable");
  JSVal thisArg = n > 0 ? a[0] : JS_UNDEF;
  if (n <= 1 || isNullish(a[1]))
    return rt->call(th, thisArg, nullptr, 0);
  if (isTag(a[1], TAG_ARR))
    if (JSArray* arr = asPtr<JSArray>(a[1]); !(arr->flags & (ARR_BIG_SPARSE | ARR_SPARSE | ARR_I32)) && arr->len <= 65536u)
      return callWithCopy(rt, th, thisArg, arr->data, arr->len);
  OnFrame<std::vector<JSVal>> args(rt);
  argsFromArrayLike(rt, a[1], args);
  GcFrame gf{rt->gcTop, args.data(), args.size()};
  rt->gcTop = &gf;
  JSVal r = js_call_val(rt, th, thisArg, args.size(), args.data(), nullptr);
  rt->gcTop = gf.prev;
  return r;
}

[[gnu::noinline, gnu::cold]] JSVal JSRuntime::wrapCallable(JSVal v) {
  JSVal roots[2] = {v, JS_UNDEF};
  GcFrame gf{gcTop, roots, 2};
  gcTop = &gf;
  JSClosure* const cl = newClosure(nullptr, natCallWrapped, 1);
  roots[1] = fromPtr(TAG_FUNC, cl);
  cl->upvals[0] = newUpval(v);
  wbClosure(cl);
  gcTop = gf.prev;
  return roots[1];
}

[[gnu::noinline, gnu::cold]] JSVal natFnBind(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (!JSRuntime::isCallableTarget(th) && !rt->isFnProto(th))
    rt->throwTypeError("Function.prototype.bind called on non-function");
  JSVal boundThis = n > 0 ? a[0] : JS_UNDEF;
  JSVal roots[4] = {th, boundThis, JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 4};
  rt->gcTop = &gf;
  GcFrame gfArgs{rt->gcTop, const_cast<JSVal*>(a), a ? n : 0};
  if (a && n)
    rt->gcTop = &gfArgs;
  rt->maybeGC();
  u32 preLen = n > 1 ? n - 1 : 0;
  JSArray* pre = rt->newArray(preLen);
  for (u32 i = 1; i < n; i++)
    pre->data[i - 1] = a[i];
  JSClosure* b = rt->newClosure(nullptr, natBoundFn, 3);
  JSVal bv = fromPtr(TAG_FUNC, b);
  roots[2] = bv;
  b->upvals[0] = rt->newUpval(roots[0]);
  b->upvals[1] = rt->newUpval(roots[1]);
  b->upvals[2] = rt->newUpval(fromPtr(TAG_ARR, pre));
  double blen = 0.0;
  if (hasOwnVal(rt, roots[0], fromPtr(TAG_STR, rt->propStrs[rt->propLength]))) {
    JSVal tl = rt->getProp(roots[0], rt->propLength);
    if (isNum(tl)) {
      double d = asNum(tl);
      if (std::isinf(d))
        blen = d > 0 ? INFINITY : 0.0;
      else if (!std::isnan(d))
        blen = std::max(0.0, std::trunc(d) - (double)preLen);
    }
  }
  JSVal tn = rt->getProp(roots[0], rt->propName);
  std::string bname = "bound " + (isTag(tn, TAG_STR) ? std::string(strView(asPtr<JSString>(tn))) : std::string());
  JSVal targetProto = rt->getProtoVal(roots[0]);
  roots[3] = targetProto;
  if (isTag(targetProto, TAG_FUNC)) {
    JSClosure* pcl = asPtr<JSClosure>(targetProto);
    if (!pcl->props) {
      pcl->props = rt->newObject(0, rt->funcProtoFor(pcl));
      JSRuntime::wbClosure(pcl);
    }
    b->superCtor = targetProto;
    b->props = rt->newObject(0, pcl->props);
  } else if (targetProto == JS_NULL) {
    b->props = rt->newObject(0, nullptr);
  } else if (isTag(targetProto, TAG_OBJ) && !(asPtr<JSObject>(targetProto)->flags & OBJ_PROXY)) {
    b->props = rt->newObject(0, asPtr<JSObject>(targetProto));
  } else if (isObjectLike(targetProto)) {
    b->props = rt->newObject(0, nullptr);
    rt->setObjSlowFlags(b->props, OBJ_EXOTIC_PROTO);
    ObjSlabPool::markSlow(b->props);
    rt->setExoticProto(b->props, targetProto);
  } else {
    b->props = rt->newObject(0, isTag(targetProto, TAG_OBJ) ? asPtr<JSObject>(targetProto) : rt->fnProto);
  }
  JSRuntime::wbClosure(b);
  rt->defineFuncProp(b->props, rt->propLength, fromNum(blen));
  rt->defineFuncProp(b->props, rt->propName, fromPtr(TAG_STR, rt->newString(bname)));
  rt->gcTop = gf.prev;
  return bv;
}

JSVal fnText(JSRuntime* rt, const JSClosure* cl) {
  const JSProto* p = cl->native ? nullptr : cl->proto;
  // "bound f" is no PropertyName, which the text of a NativeFunction asks for
  if (cl->native == natBoundFn)
    return fromPtr(TAG_STR, rt->newString("function () { [native code] }"));
  if (p && !p->isHostScript && !p->sourceView().empty())
    return fromPtr(TAG_STR, rt->newString(p->sourceView()));
  std::string nm(p ? p->jsName() : std::string_view());
  if (nm.empty() && cl->props)
    if (JSVal nv = rt->getObjProp(cl->props, rt->propName); isTag(nv, TAG_STR))
      nm = std::string(strView(asPtr<JSString>(nv)));
  if (nm.empty() && cl->nativeName)
    nm = cl->nativeName;
  if (p && p->isCtor && !p->isHostScript)
    return fromPtr(TAG_STR, rt->newString("class " + nm + (nm.empty() ? "" : " ") + "{ [native code] }"));
  // Nor is the name of an accessor such as $&
  const std::string_view id = std::string_view(nm).substr(nm.compare(0, 4, "get ") == 0 || nm.compare(0, 4, "set ") == 0 ? 4 : 0);
  if (id.substr(0, 1) != "[" && !std::all_of(id.begin(), id.end(), [](char c) { return (u8)c >= 0x80 || std::isalnum((u8)c) || c == '_' || c == '$'; }))
    nm.clear();
  return fromPtr(TAG_STR, rt->newString("function " + nm + "() { [native code] }"));
}

std::string formatConsoleVal(JSRuntime* rt, JSVal v, bool includeErrStack) {
  if (includeErrStack && isTag(v, TAG_OBJ)) {
    bool hasStack = false;
    const std::string stack = consoleGuard(rt, v, [&](std::string& out) {
      JSObject* o = asPtr<JSObject>(v);
      if ((o->flags & OBJ_ERROR) || isErrorProtoChain(rt, o) || (!(o->flags & OBJ_PROXY) && isTag(rt->getObjProp(o, rt->propMessage), TAG_STR)))
        if (const JSVal st = rt->getProp(v, rt->propStack); isTag(st, TAG_STR) && asPtr<JSString>(st)->len > 0) {
          out = strView(asPtr<JSString>(st));
          hasStack = true;
        }
    });
    if (hasStack)
      return stack;
  }
  return consoleStr(rt, v);
}

std::string formatConsoleArgs(JSRuntime* rt, const JSVal* a, u32 n, bool includeErrStack) {
  if (n == 0)
    return "";
  std::string out;
  u32 idx = 0;
  if (isTag(a[0], TAG_STR) && n > 1) {
    std::string_view fmt = strView(asPtr<JSString>(a[0]));
    idx = 1;
    for (size_t i = 0; i < fmt.size(); i++) {
      if (fmt[i] == '%' && i + 1 < fmt.size()) {
        char sp = fmt[i + 1];
        if (sp == '%') {
          out.push_back('%');
          i++;
          continue;
        }
        if (idx < n && sp == 'c') {  // a style
          idx++;
          i++;
          continue;
        }
        if (idx < n && (sp == 's' || sp == 'd' || sp == 'i' || sp == 'f' || sp == 'j' || sp == 'o' || sp == 'O')) {
          JSVal v = a[idx++];
          if (sp == 's') {
            out += consoleStr(rt, v);
          } else if ((sp == 'd' || sp == 'i' || sp == 'f') && (isObjectLike(v) || isSym(v))) {
            out += "NaN";
          } else if (sp == 'd' || sp == 'f') {
            if (isBigInt(v))
              out += rt->toString(v) + "n";
            else
              out += rt->toString(fromNum(toNumber(v)));
          } else if (sp == 'i') {
            if (isBigInt(v))
              out += rt->toString(v) + "n";
            else {
              double d = toNumber(v);
              out += std::isfinite(d) ? rt->toString(fromNum(std::trunc(d))) : "NaN";
            }
          } else {
            out += consoleJson(rt, v);
          }
          i++;
          continue;
        }
      }
      out.push_back(fmt[i]);
    }
  }
  for (; idx < n; idx++) {
    if (!out.empty() || idx > 0)
      out.push_back(' ');
    out += formatConsoleVal(rt, a[idx], includeErrStack);
  }
  return out;
}

JSVal natConsoleTimeLog(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  std::string lbl = (n > 0 && a[0] != JS_UNDEF) ? rt->toString(a[0]) : "default";
  auto it = rt->consoleTimers.find(lbl);
  if (it != rt->consoleTimers.end()) {
    double dt = vmNowMs() - it->second;
    fprintf(stdout, "%s: %.3fms", lbl.c_str(), dt);
    if (n > 1) {
      std::string rest = formatConsoleArgs(rt, a + 1, n - 1);
      fprintf(stdout, " %s", rest.c_str());
    }
    fputc('\n', stdout);
  }
  return JS_UNDEF;
}

JSVal natStrCodePointAt(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  StrCall c(rt, th, a, n, "codePointAt");
  const int64_t i = c.integer(0);
  if (const JSString* str = c.self(); i >= 0 && str->len <= 64 && !(str->flags & STR_ASCII)) {
    const std::string_view sv = strView(str);
    const VmUtf16Pos at = vmUtf16ToByte(sv, (size_t)i);
    if (at.byte >= sv.size())
      return c.done(JS_UNDEF);
    size_t k = at.byte;
    const uint32_t cp = vmTakeChar(sv, k);
    return c.done(fromNum(at.low ? 0xdc00 + (cp & 0x3ff) : cp));
  }
  const int32_t cu = rt->strU16CharCodeAt(c.self(), i);
  if (cu < 0)
    return c.done(JS_UNDEF);
  if (cu >= 0xd800 && cu < 0xdc00)
    if (const int32_t lo = rt->strU16CharCodeAt(c.self(), i + 1); lo >= 0xdc00 && lo < 0xe000)
      return c.done(fromNum((double)(0x10000 + ((cu - 0xd800) << 10) + (lo - 0xdc00))));
  return c.done(fromNum((double)cu));
}

JSVal natStrRepeat(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  StrCall c(rt, th, a, n, "repeat");
  const double d = c.arg(0) == JS_UNDEF ? 0 : std::trunc(rt->toNumberVal(c.arg(0)));
  if (d < 0 || std::isinf(d))
    rt->throwRangeError("Invalid count value: " + rt->toString(fromNum(d)));
  const std::string_view s = c.text();
  if (!(d > 0) || s.empty())
    return c.done(fromPtr(TAG_STR, rt->emptyStr));
  if (d * (double)s.size() > (double)kMaxStrLen)
    rt->throwRangeError("Invalid string length");
  std::string out;
  out.reserve(s.size() * (size_t)d);
  for (size_t i = (size_t)d; i > 0; i--)
    out += s;
  return c.done(fromPtr(TAG_STR, rt->newString(out)));
}
