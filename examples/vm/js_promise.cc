// rivr - JavaScript promises, timers, URIs and text codecs
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "examples/vm/jsjit.h"

// --- Promise, Microtask Queue & Timers ---

static JSVal settledPromise(JSRuntime* rt, JSVal v, void (JSRuntime::*settle)(JSObject*, JSVal)) {
  GcFrame gf{rt->gcTop, &v, 1};
  rt->gcTop = &gf;
  JSObject* p = rt->newPromise();
  (rt->*settle)(p, v);  // it roots both
  rt->gcTop = gf.prev;
  return fromPtr(TAG_OBJ, p);
}
JSVal natAsyncReturned(JSRuntime* rt, JSVal, const JSVal* a, u32) { return settledPromise(rt, a[0], &JSRuntime::resolvePromise); }
JSVal natAsyncThrew(JSRuntime* rt, JSVal, const JSVal* a, u32) { return settledPromise(rt, a[0], &JSRuntime::rejectPromise); }

JSVal JSRuntime::settleFn(JSNativeFn how) {
  JSVal& f = settleFns[how == natAsyncThrew];
  if (f == JS_UNDEF)
    f = fromPtr(TAG_FUNC, newClosure(nullptr, how));
  return f;
}

void JSRuntime::resolvePromise(JSObject* pObj, JSVal val) {
  auto* pr = asNative<JSPromise, NK_PROMISE>(pObj);
  if (!pr || pr->state != JSPromise::P_PENDING)
    return;
  JSVal roots[3] = {fromPtr(TAG_OBJ, pObj), val, JS_UNDEF};
  GcFrame gf{gcTop, roots, 3};
  gcTop = &gf;
  if (roots[1] == roots[0]) {
    JSVal err = newErrorObj("TypeError", "Chaining cycle detected for promise");
    rejectPromise(pObj, err);
    gcTop = gf.prev;
    return;
  }
  if (isObjectLike(roots[1])) {
    JSVal thenFn = JS_UNDEF;
    if (isTag(roots[1], TAG_OBJ) && readsNoCode(asPtr<JSObject>(roots[1]), propThen)) {
      thenFn = getObjProp(asPtr<JSObject>(roots[1]), propThen);
    } else {
      ErrFrame ef;
      pushErrFrame(ef);
      if (setjmp(ef.env) != 0) {
        errTop = ef.prev;
        gcTop = gf.prev;
        if (execTimedOut)
          throwVal(thrownVal);
        rejectPromise(pObj, thrownVal);
        return;
      }
      thenFn = getProp(roots[1], propThen);
      errTop = ef.prev;
    }
    if (const JSVal f = asFunc(thenFn); f != JS_UNDEF) {
      thenFn = f;
      roots[2] = thenFn;
      if (asNativeVal<JSPromise, NK_PROMISE>(roots[1]) && isTag(f, TAG_FUNC) && asPtr<JSClosure>(f)->native == natPromiseThen) {
        newJob(JOB_PROMISE_THEN, roots[2], roots[1]).child = pObj;
        gcTop = gf.prev;
        return;
      }
      auto [resFn, rejFn] = makeResolveRejectPair(this, pObj);
      Microtask& mt = newJob(JOB_THENABLE, roots[2], roots[1]);
      mt.onFulfilled = resFn;
      mt.onRejected = rejFn;
      gcTop = gf.prev;
      return;
    }
  }
  if (pr->state != JSPromise::P_PENDING) {
    gcTop = gf.prev;
    return;
  }
  pr->state = JSPromise::P_FULFILLED;
  pr->result = roots[1];
  wbObjVal(pObj, roots[1]);
  settleReactions(pr);
  gcTop = gf.prev;
}

void JSRuntime::rejectPromise(JSObject* pObj, JSVal reason) {
  if (reason == thrownVal)  // the promise has it now
    thrownVal = JS_UNDEF;
  auto* pr = asNative<JSPromise, NK_PROMISE>(pObj);
  if (!pr || pr->state != JSPromise::P_PENDING)
    return;
  pr->state = JSPromise::P_REJECTED;
  pr->result = reason;
  wbObjVal(pObj, reason);
  if (!pr->hasFirst && !pr->handled && hostUnhandledRejection)
    unhandledRejections.push_back(pObj);
  settleReactions(pr);
}

void JSRuntime::addReaction(JSObject* pObj, JSObject* child, JSVal onFulfilled, JSVal onRejected, JSVal als, JobKind kind) {
  auto* pr = asNative<JSPromise, NK_PROMISE>(pObj);
  if (!pr)
    return;
  pr->handled = true;
  if (pr->state != JSPromise::P_PENDING) {
    addReactionJob(pr, child, onFulfilled, onRejected, als, kind);
    return;
  }
  pr->add(kind, child, onFulfilled, onRejected, als);
  if (pr->more)
    ObjSlabPool::markSlow(pObj);
  wbObj(pObj);
}

void JSRuntime::drainMicrotasks() {
#ifdef RIVR_JS_WASM
  if (wasmHasReadyAsync(this))
    drainWasmAsyncJobs(this);
#endif
  auto abortMicrotasksOnTimeout = [&]() {
    nextTicks.clear();
    microtasks.clear();
    unhandledRejections.clear();
    execTimedOut = true;
    if (errTop)
      throwRangeError("Script execution timed out");
  };
  if (pastDeadline()) {
    abortMicrotasksOnTimeout();
    return;
  }
  drainReadyAtomicWaiters();
  u32 drained = 0;
  while (!nextTicks.empty() || !microtasks.empty() || hasReadyAtomicWaiters()) {
    if (hasReadyAtomicWaiters())
      drainReadyAtomicWaiters();
    if (nextTicks.empty() && microtasks.empty())
      break;
    if (execTimedOut) {
      abortMicrotasksOnTimeout();
      return;
    }
    if ((++drained & 63u) == 0 && pastDeadline()) {
      abortMicrotasksOnTimeout();
      return;
    }
    microtasks.prefetch();
    Microtask mt = !nextTicks.empty() ? nextTicks.pop_front() : microtasks.pop_front();
    JSVal inlineRoots[6] = {mt.fn, mt.arg, mt.onFulfilled, mt.onRejected, mt.alsSnap,
                            mt.child ? fromPtr(TAG_OBJ, mt.child) : JS_UNDEF};
    std::vector<JSVal> extraRoots;
    JSVal* rPtr = inlineRoots;
    size_t rCnt = countof(inlineRoots);
    if (mt.args) {
      extraRoots.assign(inlineRoots, inlineRoots + countof(inlineRoots));
      extraRoots.insert(extraRoots.end(), mt.args->begin(), mt.args->end());
      rPtr = extraRoots.data();
      rCnt = extraRoots.size();
    }
    GcFrame gf{gcTop, rPtr, rCnt};
    gcTop = &gf;
    JSVal prevAls = alsContext;
    alsContext = mt.alsSnap;
    if (mt.kind == JOB_CALL) {
      ErrFrame ef;
      pushErrFrame(ef);
      if (setjmp(ef.env) == 0) {
        call(mt.fn, JS_UNDEF, nullptr, 0);
        errTop = ef.prev;
      } else {
        errTop = ef.prev;
        alsContext = prevAls;
        gcTop = gf.prev;
        if (execTimedOut) {
          nextTicks.clear();
          microtasks.clear();
          unhandledRejections.clear();
          if (errTop)
            throwVal(thrownVal);
          return;
        }
        throwVal(thrownVal);
      }
    } else if (mt.kind == JOB_CALL_ARGS) {
      ErrFrame ef;
      pushErrFrame(ef);
      if (setjmp(ef.env) == 0) {
        call(mt.fn, JS_UNDEF, mt.args ? mt.args->data() : nullptr, mt.args ? (u32)mt.args->size() : 0u);
        errTop = ef.prev;
      } else {
        errTop = ef.prev;
        alsContext = prevAls;
        gcTop = gf.prev;
        if (execTimedOut) {
          nextTicks.clear();
          microtasks.clear();
          unhandledRejections.clear();
          if (errTop)
            throwVal(thrownVal);
          return;
        }
        throwVal(thrownVal);
      }
    } else if (mt.kind == JOB_REACTION) {
      JSVal handler = (mt.state == JSPromise::P_FULFILLED) ? mt.onFulfilled : mt.onRejected;
      if (handler == JS_UNDEF) {
        if (mt.state == JSPromise::P_FULFILLED)
          resolvePromise(mt.child, mt.arg);
        else
          rejectPromise(mt.child, mt.arg);
      } else {
        ErrFrame ef;
        pushErrFrame(ef);
        if (setjmp(ef.env) == 0) {
          JSVal hFn = (mt.state == JSPromise::P_FULFILLED) ? mt.onFulfilled : mt.onRejected;
          JSVal r = call(hFn, JS_UNDEF, &mt.arg, 1);
          errTop = ef.prev;
          resolvePromise(mt.child, r);
        } else {
          errTop = ef.prev;
          if (execTimedOut) {
            alsContext = prevAls;
            gcTop = gf.prev;
            nextTicks.clear();
            microtasks.clear();
            unhandledRejections.clear();
            if (errTop)
              throwVal(thrownVal);
            return;
          }
          rejectPromise(mt.child, thrownVal);
        }
      }
    } else if (mt.kind == JOB_AWAIT || mt.kind == JOB_AWAIT_RETURN) {
      ErrFrame ef;
      pushErrFrame(ef);
      if (setjmp(ef.env) == 0) {
        resumeAwait(mt.child, mt.state == JSPromise::P_FULFILLED, mt.arg, mt.kind == JOB_AWAIT_RETURN);
        errTop = ef.prev;
      } else {
        errTop = ef.prev;
        if (execTimedOut) {
          alsContext = prevAls;
          gcTop = gf.prev;
          nextTicks.clear();
          microtasks.clear();
          unhandledRejections.clear();
          if (errTop)
            throwVal(thrownVal);
          return;
        }
        JSVal err = thrownVal;
        GcFrame gfErr{gcTop, &err, 1};
        gcTop = &gfErr;
        rejectPromise(newPromise(), err);
      }
    } else if (mt.kind == JOB_PROMISE_THEN && peekProp(asPtr<JSObject>(mt.arg), propConstructor) == fromPtr(TAG_FUNC, promiseCtor)) {
      addReaction(asPtr<JSObject>(mt.arg), mt.child, JS_UNDEF, JS_UNDEF, mt.alsSnap);
    } else if (mt.kind == JOB_THENABLE || mt.kind == JOB_PROMISE_THEN) {
      if (mt.kind == JOB_PROMISE_THEN) {
        std::tie(mt.onFulfilled, mt.onRejected) = makeResolveRejectPair(this, mt.child);
        inlineRoots[2] = mt.onFulfilled;
        inlineRoots[3] = mt.onRejected;
      }
      ErrFrame ef;
      pushErrFrame(ef);
      if (setjmp(ef.env) == 0) {
        JSVal a[2] = {mt.onFulfilled, mt.onRejected};
        call(mt.fn, mt.arg, a, 2);
        errTop = ef.prev;
      } else {
        errTop = ef.prev;
        if (execTimedOut) {
          alsContext = prevAls;
          gcTop = gf.prev;
          nextTicks.clear();
          microtasks.clear();
          unhandledRejections.clear();
          if (errTop)
            throwVal(thrownVal);
          return;
        }
        JSVal err = thrownVal;
        call(mt.onRejected, JS_UNDEF, &err, 1);
      }
    }
    alsContext = prevAls;
    gcTop = gf.prev;
    if (execTimedOut) {
      abortMicrotasksOnTimeout();
      return;
    }
  }
  if (hostUnhandledRejection && !unhandledRejections.empty()) {
    auto pending = std::move(unhandledRejections);
    unhandledRejections.clear();
    for (JSObject* pObj : pending) {
      auto* pr = asNative<JSPromise, NK_PROMISE>(pObj);
      if (!pr || pr->state != JSPromise::P_REJECTED || pr->handled)
        continue;
      pr->handled = true;
      JSVal roots[2] = {fromPtr(TAG_OBJ, pObj), pr->result};
      GcFrame gf{gcTop, roots, 2};
      gcTop = &gf;
      hostUnhandledRejection(this, pObj, pr->result, hostMarkData);
      gcTop = gf.prev;
    }
  }
}

JSVal natPromiseCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  const JSVal cb = n ? rt->asFunc(a[0]) : JS_UNDEF;
  if (cb == JS_UNDEF)
    rt->throwTypeError("Promise resolver is not a function");
  JSVal roots[4] = {JS_UNDEF, cb, JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 4};
  rt->gcTop = &gf;
  JSObject* p = rt->newPromise();
  JSVal pv = fromPtr(TAG_OBJ, p);
  roots[0] = pv;
  auto [resFn, rejFn] = makeResolveRejectPair(rt, p);
  roots[2] = resFn;
  roots[3] = rejFn;
  ErrFrame ef;
  rt->pushErrFrame(ef);
  if (setjmp(ef.env) == 0) {
    JSVal ea[2] = {roots[2], roots[3]};
    rt->call(roots[1], JS_UNDEF, ea, 2);
    rt->errTop = ef.prev;
  } else {
    rt->errTop = ef.prev;
    rt->rejectPromise(p, rt->thrownVal);
  }
  rt->gcTop = gf.prev;
  return pv;
}

// A promise of this class with its functions resolve and reject, into three roots of the caller
void newPromiseOf(JSRuntime* rt, JSVal ctor, JSVal* out) {
  JSClosure* execCl = rt->newClosure(nullptr, natPromCapExec, 2);
  JSVal execV = fromPtr(TAG_FUNC, execCl);
  GcFrame gf{rt->gcTop, &execV, 1};
  rt->gcTop = &gf;
  execCl->upvals[0] = rt->newUpval(JS_UNDEF);
  execCl->upvals[1] = rt->newUpval(JS_UNDEF);
  out[0] = rt->construct(ctor, &execV, 1);
  out[1] = execCl->upvals[0]->val;
  out[2] = execCl->upvals[1]->val;
  rt->gcTop = gf.prev;
  if (!rt->isCallable(out[1]) || !rt->isCallable(out[2]))
    rt->throwTypeError("Promise resolve or reject function is not callable");
}

JSVal natPromSpeciesFwd(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  JSVal cb = rt->curNativeCl->upvals[0]->val;
  JSVal resFn = rt->curNativeCl->upvals[1]->val;
  JSVal rejFn = rt->curNativeCl->upvals[2]->val;
  bool isRej = (rt->curNativeCl->upvals[3]->val == JS_TRUE);
  JSVal val = n > 0 ? a[0] : JS_UNDEF;
  if (isTag(cb, TAG_FUNC)) {
    ErrFrame ef;
    rt->pushErrFrame(ef);
    if (setjmp(ef.env) == 0) {
      JSVal out = rt->call(cb, JS_UNDEF, &val, 1);
      rt->errTop = ef.prev;
      rt->call(resFn, JS_UNDEF, &out, 1);
    } else {
      rt->errTop = ef.prev;
      JSVal err = rt->thrownVal;
      rt->call(rejFn, JS_UNDEF, &err, 1);
    }
  } else {
    rt->call(isRej ? rejFn : resFn, JS_UNDEF, &val, 1);
  }
  return JS_UNDEF;
}

[[gnu::noinline, gnu::cold]] JSVal natPromiseThen(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (!asNativeVal<JSPromise, NK_PROMISE>(th))
    rt->throwTypeError("Promise.prototype.then called on non-Promise");
  JSVal onF = n > 0 ? a[0] : JS_UNDEF;
  JSVal onR = n > 1 ? a[1] : JS_UNDEF;
  if (const JSVal sp = speciesCtor(rt, th, rt->promiseCtor); sp != JS_UNDEF) {
    JSVal roots[6] = {th, onF, onR, JS_UNDEF, JS_UNDEF, JS_UNDEF};
    GcFrame gf{rt->gcTop, roots, 6};
    rt->gcTop = &gf;
    newPromiseOf(rt, sp, roots + 3);
    const JSVal resProm = roots[3], resFn = roots[4], rejFn = roots[5];
    JSClosure* fWrap = rt->newClosure(nullptr, natPromSpeciesFwd, 4);
    fWrap->upvals[0] = rt->newUpval(onF);
    fWrap->upvals[1] = rt->newUpval(resFn);
    fWrap->upvals[2] = rt->newUpval(rejFn);
    fWrap->upvals[3] = rt->newUpval(JS_FALSE);
    JSClosure* rWrap = rt->newClosure(nullptr, natPromSpeciesFwd, 4);
    rWrap->upvals[0] = rt->newUpval(onR);
    rWrap->upvals[1] = rt->newUpval(resFn);
    rWrap->upvals[2] = rt->newUpval(rejFn);
    rWrap->upvals[3] = rt->newUpval(JS_TRUE);
    rt->promiseThen(asPtr<JSObject>(th), fromPtr(TAG_FUNC, fWrap), fromPtr(TAG_FUNC, rWrap));
    rt->gcTop = gf.prev;
    return resProm;
  }
  return rt->promiseThen(asPtr<JSObject>(th), onF, onR);
}

// A call of resolve or reject of a class that extends Promise
[[gnu::noinline, gnu::cold]] JSVal promiseOfClass(JSRuntime* rt, JSVal th, JSVal v, bool isRej) {
  JSVal roots[4] = {v, JS_UNDEF, JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 4};
  rt->gcTop = &gf;
  newPromiseOf(rt, th, roots + 1);
  rt->call(roots[isRej ? 3 : 2], JS_UNDEF, &roots[0], 1);
  rt->gcTop = gf.prev;
  return roots[1];
}

JSVal natPromiseResolve(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSVal v = n > 0 ? a[0] : JS_UNDEF;
  const bool ofClass = isPromiseClass(rt, th);
  if (asNativeVal<JSPromise, NK_PROMISE>(v) && (th == JS_UNDEF || rt->getProp(v, rt->propConstructor) == th))
    return v;
  if (ofClass)
    return promiseOfClass(rt, th, v, false);
  JSVal roots[2] = {v, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  JSObject* p = rt->newPromise();
  roots[1] = fromPtr(TAG_OBJ, p);
  rt->resolvePromise(p, roots[0]);
  rt->gcTop = gf.prev;
  return roots[1];
}

JSVal natPromiseReject(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (!isObjectLike(th) || !isConstructorVal(rt, th))
    rt->throwTypeError("PromiseReject called on non-object");
  if (isPromiseClass(rt, th))
    return promiseOfClass(rt, th, n > 0 ? a[0] : JS_UNDEF, true);
  JSVal roots[2] = {n > 0 ? a[0] : JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  JSObject* p = rt->newPromise();
  roots[1] = fromPtr(TAG_OBJ, p);
  rt->rejectPromise(p, roots[0]);
  rt->gcTop = gf.prev;
  return roots[1];
}

JSVal natPromiseFinally(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (!isObjectLike(th))
    rt->throwTypeError("Promise.prototype.finally called on a non-object");
  const JSVal species = speciesCtor(rt, th, rt->promiseCtor), fn = n ? rt->asFunc(a[0]) : JS_UNDEF;
  if (fn == JS_UNDEF)
    return callThen(rt, th, n ? a[0] : JS_UNDEF, n ? a[0] : JS_UNDEF);
  JSVal roots[5] = {th, fn, species == JS_UNDEF ? fromPtr(TAG_FUNC, rt->promiseCtor) : species, JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 5};
  rt->gcTop = &gf;
  for (int i = 0; i < 2; i++) {
    JSClosure* on = rt->newClosure(nullptr, i ? natFinally<true> : natFinally<false>, 2);
    roots[3 + i] = fromPtr(TAG_FUNC, on);
    on->upvals[0] = rt->newUpval(fn);
    on->upvals[1] = rt->newUpval(roots[2]);
  }
  const JSVal res = callThen(rt, th, roots[3], roots[4]);
  rt->gcTop = gf.prev;
  return res;
}

JSVal natPromiseWithResolvers(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  JSVal roots[4] = {th, JS_UNDEF, JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 4};
  rt->gcTop = &gf;
  newCapability(rt, th, roots + 1, "withResolvers");
  JSObject* out = rt->newObject(0, rt->objProto);
  roots[0] = fromPtr(TAG_OBJ, out);
  rt->setObjProp(out, rt->internProp("promise"), roots[1]);
  rt->setObjProp(out, rt->internProp("resolve"), roots[2]);
  rt->setObjProp(out, rt->internProp("reject"), roots[3]);
  rt->gcTop = gf.prev;
  return roots[0];
}

JSVal natPromiseTry(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSVal roots[5] = {th, JS_UNDEF, JS_UNDEF, JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 5};
  rt->gcTop = &gf;
  newCapability(rt, th, roots + 1, "try");
  volatile bool ok = false;
  ErrFrame ef;
  rt->pushErrFrame(ef);
  if (setjmp(ef.env) == 0) {
    roots[4] = rt->call(n ? a[0] : JS_UNDEF, JS_UNDEF, n > 1 ? a + 1 : nullptr, n > 1 ? n - 1 : 0);
    ok = true;
  } else {
    roots[4] = rt->thrownVal;
  }
  rt->errTop = ef.prev;
  if (rt->execTimedOut)
    rt->throwVal(rt->thrownVal);
  rt->call(roots[ok ? 2 : 3], JS_UNDEF, roots + 4, 1);
  rt->gcTop = gf.prev;
  return roots[1];
}

// --- URI Encoding/Decoding, Base64 (atob/btoa), TextEncoder/TextDecoder, URL/URLSearchParams ---

std::string uriEncodeImpl(JSRuntime* rt, std::string_view s, bool fullUri) {
  static const char* hex = "0123456789ABCDEF";
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size(); i++) {
    const unsigned char c = (unsigned char)s[i];
    if (c == 0xed && utf8::find_half(s.data() + i, std::min<size_t>(3, s.size() - i)) == 0)
      rt->throwURIError("URI malformed");
    if (isUriUnescaped(c, fullUri))
      out.push_back((char)c);
    else {
      out.push_back('%');
      out.push_back(hex[c >> 4]);
      out.push_back(hex[c & 15]);
    }
  }
  return out;
}

std::string uriDecodeImpl(JSRuntime* rt, std::string_view s, bool fullUri) {
  auto isReserved = [](unsigned char c) {
    return c == ';' || c == ',' || c == '/' || c == '?' || c == ':' || c == '@' || c == '&' || c == '=' ||
           c == '+' || c == '$' || c == '#';
  };
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size();) {
    if (s[i] != '%') {
      out.push_back(s[i++]);
      continue;
    }
    auto readPct = [&](size_t& p) -> int {
      if (p + 2 >= s.size() || s[p] != '%')
        rt->throwURIError("URI malformed");
      int hi = vmHexVal((uint8_t)s[p + 1]), lo = vmHexVal((uint8_t)s[p + 2]);
      if (hi < 0 || lo < 0)
        rt->throwURIError("URI malformed");
      p += 3;
      return (hi << 4) | lo;
    };
    size_t start = i;
    int b0 = readPct(i);
    if (b0 < 0x80) {
      if (fullUri && isReserved((unsigned char)b0))
        out.append(s.data() + start, 3);
      else
        out.push_back((char)b0);
    } else {
      utf8::Decoder d;
      uint32_t c = utf8::kInvalid;
      const auto put = [&](uint32_t got) { c = got; };
      for (d.feed((char)b0, put); d.pending();) {
        const char byte = (char)readPct(i);
        if (!d.fits(byte))
          break;
        d.feed(byte, put);
      }
      if (c == utf8::kInvalid)
        rt->throwURIError("URI malformed");
      utf8::append(out, c);
    }
  }
  return out;
}

JSVal natBtoa(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("btoa requires 1 argument");
  std::string s = rt->toText(a[0]);
  std::vector<uint8_t> bytes;
  bytes.reserve(s.size());
  for (size_t i = 0; i < s.size();) {
    const uint32_t cp = vmTakeChar(s, i);
    if (cp > 0xff)
      rt->throwVal(makeDomError(rt, "InvalidCharacterError", "The string to be encoded contains characters outside of the Latin1 range"));
    bytes.push_back((uint8_t)cp);
  }
  return fromPtr(TAG_STR, rt->newString(vmBase64Encode(bytes.data(), bytes.size())));
}

JSVal natAtob(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("atob requires 1 argument");
  std::string raw = rt->toText(a[0]);
  std::string clean;
  clean.reserve(raw.size());
  for (char c : raw)
    if (c != ' ' && c != '\t' && c != '\n' && c != '\r' && c != '\f')
      clean.push_back(c);
  auto invalid = [&]() { rt->throwVal(makeDomError(rt, "InvalidCharacterError", "The string to be decoded is not correctly encoded")); };
  // Only full groups of four may have padding
  if (clean.size() % 4 == 0)
    for (int k = 0; k < 2 && !clean.empty() && clean.back() == '='; k++)
      clean.pop_back();
  if (clean.size() % 4 == 1 || clean.find('=') != std::string::npos)
    invalid();
  clean.append((4 - clean.size() % 4) % 4, '=');
  std::string out;
  for (size_t i = 0; i < clean.size(); i += 4) {
    int c0 = vmBase64Val((uint8_t)clean[i], false), c1 = vmBase64Val((uint8_t)clean[i + 1], false);
    int c2 = clean[i + 2] == '=' ? -2 : vmBase64Val((uint8_t)clean[i + 2], false);
    int c3 = clean[i + 3] == '=' ? -2 : vmBase64Val((uint8_t)clean[i + 3], false);
    if (c0 < 0 || c1 < 0 || c2 == -1 || c3 == -1)
      invalid();
    uint32_t b0 = (uint32_t)((c0 << 2) | (c1 >> 4));
    utf8::append(out, b0);
    if (c2 != -2) {
      uint32_t b1 = (uint32_t)(((c1 & 15) << 4) | (c2 >> 2));
      utf8::append(out, b1);
    }
    if (c3 != -2) {
      uint32_t b2 = (uint32_t)(((c2 & 3) << 6) | c3);
      utf8::append(out, b2);
    }
  }
  return fromPtr(TAG_STR, rt->newString(out));
}

JSVal natTextEncEncodeInto(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  std::string s = (n > 0 && a[0] != JS_UNDEF) ? rt->toText(a[0]) : "";
  vmReplaceHalves(s);
  if (n < 2 || !isTag(a[1], TAG_TYPED) || asPtr<JSTypedArray>(a[1])->kind != TA_U8)
    rt->throwTypeError("TextEncoder.encodeInto requires a Uint8Array destination");
  JSTypedArray* dst = asPtr<JSTypedArray>(a[1]);
  if (dst->flags & TA_RESIZABLE)  // Web IDL: not declared [AllowResizable]
    rt->throwTypeError("Failed to execute 'encodeInto' on 'TextEncoder': The provided Uint8Array value must not be resizable.");
  uint8_t* out = (uint8_t*)dst->data;
  u32 cap = dst->len, written = 0, readU16 = 0;
  for (size_t i = 0; i < s.size();) {
    size_t prev = i;
    const uint32_t cp = vmTakeChar(s, i);
    u32 byteLen = (u32)(i - prev);
    if (written + byteLen > cap)
      break;
    memcpy(out + written, s.data() + prev, byteLen);
    written += byteLen;
    readU16 += (cp > 0xffff) ? 2u : 1u;
  }
  JSObject* res = rt->newObject(0, rt->objProto);
  JSVal rv = fromPtr(TAG_OBJ, res);
  GcFrame gf{rt->gcTop, &rv, 1};
  rt->gcTop = &gf;
  rt->setObjProp(res, rt->internProp("read"), fromNum((double)readU16));
  rt->setObjProp(res, rt->internProp("written"), fromNum((double)written));
  rt->gcTop = gf.prev;
  return rv;
}

JSVal natTextDecoderCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  std::string enc = (n > 0 && a[0] != JS_UNDEF) ? rt->toString(a[0]) : "utf-8";
  for (char& c : enc)
    if (c >= 'A' && c <= 'Z')
      c = (char)(c + 32);
  if (enc == "utf8" || enc == "unicode-1-1-utf-8")
    enc = "utf-8";
  if (enc != "utf-8")
    rt->throwRangeError("Unsupported TextDecoder encoding: " + enc);
  bool fatal = false, ignoreBOM = false;
  if (n > 1 && isTag(a[1], TAG_OBJ)) {
    JSObject* opt = asPtr<JSObject>(a[1]);
    fatal = isTruthy(rt->getObjProp(opt, rt->internProp("fatal")));
    ignoreBOM = isTruthy(rt->getObjProp(opt, rt->internProp("ignoreBOM")));
  }
  JSObject* o = rt->newObject(0, rt->textDecoderProto);
  attachNative<JSTextDecoder, NK_TEXT_DECODER>(o, JSTextDecoder{enc, fatal, ignoreBOM, false, false, {}});
  return fromPtr(TAG_OBJ, o);
}

JSVal natTextDecDecode(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* td = asNativeVal<JSTextDecoder, NK_TEXT_DECODER>(th);
  if (!td)
    rt->throwTypeError("TextDecoder.decode called on incompatible receiver");
  const uint8_t* ptr = nullptr;
  size_t len = 0;
  // (reading the option can run a script, which can write to the bytes)
  const bool more = n > 1 && isTag(a[1], TAG_OBJ) && isTruthy(rt->getObjProp(asPtr<JSObject>(a[1]), rt->internProp("stream")));
  if (n == 0 || a[0] == JS_UNDEF) {
  } else if (isTag(a[0], TAG_TYPED)) {
    JSTypedArray* t = asPtr<JSTypedArray>(a[0]);
    ptr = (const uint8_t*)t->data;
    len = (size_t)t->len * taElemSize(t->kind);
  } else if (auto* ab = asNativeVal<JSArrayBuffer, NK_ARRAYBUFFER>(a[0])) {
    ptr = ab->data;
    len = ab->byteLen;
  } else if (auto* dv = asNativeVal<JSDataView, NK_DATAVIEW>(a[0])) {
    ptr = dv->data;
    len = dv->byteLen;
  } else {
    rt->throwTypeError("TextDecoder.decode requires a BufferSource");
  }
  if (!td->more) {
    td->begun = false;
    td->state = {};
  }
  td->more = more;
  std::string out;
  out.reserve(len);
  bool bad = false;
  auto put = [&](u32 c) {
    bad |= c == utf8::kInvalid;
    if (td->begun || c != 0xfeff || td->ignoreBOM)
      utf8::append(out, c);
    td->begun = true;
  };
  for (const char *p = (const char*)ptr, *const end = p + len; p < end;) {
    if (td->begun && !td->state.pending()) {
      const size_t n = utf8::valid_prefix(p, (size_t)(end - p));
      out.append(p, n);
      if ((p += n) == end)
        break;
    }
    td->state.feed(*p++, put);
  }
  if (!more)
    td->state.flush(put);
  if (bad && td->fatal) {
    td->more = false;
    rt->throwTypeError("The encoded data was not valid for encoding utf-8");
  }
  return fromPtr(TAG_STR, rt->newString(out));
}

void parseQueryIntoParams(JSUrlParams& up, std::string_view q) {
  up.entries.clear();
  if (!q.empty() && q[0] == '?')
    q.remove_prefix(1);
  size_t pos = 0;
  while (pos < q.size()) {
    size_t amp = q.find('&', pos);
    std::string_view part = (amp == std::string_view::npos) ? q.substr(pos) : q.substr(pos, amp - pos);
    pos = (amp == std::string_view::npos) ? q.size() : amp + 1;
    if (part.empty())
      continue;
    size_t eq = part.find('=');
    if (eq == std::string_view::npos)
      up.entries.push_back({formUrlDecode(part), ""});
    else
      up.entries.push_back({formUrlDecode(part.substr(0, eq)), formUrlDecode(part.substr(eq + 1))});
  }
}

static void addParamPair(JSRuntime* rt, JSUrlParams* up, JSVal from) {
  const OnFrame<std::vector<JSVal>> pair(rt, rt->iterableToVec(from));
  if (pair.size() != 2)
    rt->throwTypeError("URLSearchParams pair must have length 2");
  JSVal roots[2] = {pair[0], pair[1]};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  OnFrame<std::string> name(rt, rt->toUsv(roots[0]));
  up->entries.push_back({name, rt->toUsv(roots[1])});
  rt->gcTop = gf.prev;
}
[[gnu::noinline, gnu::cold]] JSVal natUrlParamsCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  JSObject* o = rt->newObject(0, rt->urlParamsProto);
  auto* up = attachNative<JSUrlParams, NK_URL_PARAMS>(o);
  JSVal ov = fromPtr(TAG_OBJ, o);
  if (n > 0 && !isNullish(a[0])) {
    JSVal roots[2] = {ov, a[0]};
    GcFrame gf{rt->gcTop, roots, 2};
    rt->gcTop = &gf;
    if (isTag(a[0], TAG_STR)) {
      parseQueryIntoParams(*up, strView(asPtr<JSString>(a[0])));
    } else if (auto* other = asNativeVal<JSUrlParams, NK_URL_PARAMS>(a[0])) {
      up->entries = other->entries;
    } else if (isTag(a[0], TAG_ARR)) {
      JSArray* arr = asPtr<JSArray>(a[0]);
      for (u32 i = 0; i < arr->len; i++)
        addParamPair(rt, up, rt->arrRead(arr, i));
    } else if (isTag(a[0], TAG_OBJ)) {
      JSObject* so = asPtr<JSObject>(a[0]);
      if (isTag(rt->getObjProp(so, rt->propSymIterator), TAG_FUNC)) {
        OnFrame<std::vector<JSVal>> items(rt, rt->iterableToVec(a[0]));
        GcFrame gfItems{rt->gcTop, items.data(), items.size()};
        rt->gcTop = &gfItems;
        for (const JSVal item : items)
          addParamPair(rt, up, item);
      } else {
        for (u32 pid : rt->objAllOwnKeys(so, true, false)) {
          if (!rt->objHasOwnAny(so, pid) || !rt->isPropEnumerable(so, pid))
            continue;
          JSVal v = rt->getObjProp(so, pid);
          up->entries.push_back({utf8::well_formed(rt->propNames[pid]), rt->toUsv(v)});
        }
      }
    } else {
      parseQueryIntoParams(*up, rt->toUsv(a[0]));
    }
    rt->gcTop = gf.prev;
  }
  return ov;
}

JSVal natUrlParamsGetAll(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* up = requireUrlParams(rt, th);
  std::string k = n > 0 ? rt->toUsv(a[0]) : "undefined";
  JSArray* out = rt->newArray(0);
  JSVal ov = fromPtr(TAG_ARR, out);
  GcFrame gf{rt->gcTop, &ov, 1};
  rt->gcTop = &gf;
  for (const auto& kv : up->entries)
    if (kv.first == k)
      rt->arrAppend(out, fromPtr(TAG_STR, rt->newString(kv.second)));
  rt->gcTop = gf.prev;
  return ov;
}

JSVal natUrlParamsSet(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* up = requireUrlParams(rt, th);
  std::string k = n > 0 ? rt->toUsv(a[0]) : "undefined";
  std::string v = n > 1 ? rt->toUsv(a[1]) : "undefined";
  bool found = false;
  std::vector<std::pair<std::string, std::string>> next;
  next.reserve(up->entries.size() + 1);
  for (auto& kv : up->entries) {
    if (kv.first == k) {
      if (!found) {
        next.push_back({k, v});
        found = true;
      }
    } else
      next.push_back(std::move(kv));
  }
  if (!found)
    next.push_back({k, v});
  up->entries = std::move(next);
  syncParamsToUrl(*up);
  return JS_UNDEF;
}

JSVal natUrlParamsSort(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  auto* up = requireUrlParams(rt, th);
  size_t n = up->entries.size();
  std::vector<size_t> idx(n);
  for (size_t i = 0; i < n; i++)
    idx[i] = i;
  stableSortIndices(rt, idx, [](void* ud, size_t a, size_t b) {
    const auto& es = *static_cast<const std::vector<std::pair<std::string, std::string>>*>(ud);
    return utf16Compare(es[a].first, es[b].first) < 0; }, &up->entries);
  std::vector<std::pair<std::string, std::string>> out;
  out.reserve(n);
  for (size_t i = 0; i < n; i++)
    out.push_back(std::move(up->entries[idx[i]]));
  up->entries.swap(out);
  syncParamsToUrl(*up);
  return JS_UNDEF;
}

JSVal natUrlParamsForEach(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* up = requireUrlParams(rt, th);
  const JSVal cb = n ? rt->asFunc(a[0]) : JS_UNDEF;
  if (cb == JS_UNDEF)
    rt->throwTypeError("URLSearchParams.forEach requires a callback");
  JSVal thisArg = n > 1 ? a[1] : JS_UNDEF;
  JSVal roots[3] = {th, cb, thisArg};
  GcFrame gfOuter{rt->gcTop, roots, 3};
  rt->gcTop = &gfOuter;
  for (size_t i = 0; i < up->entries.size(); i++) {  // of that moment: the callback may change them
    JSVal ca[3] = {JS_UNDEF, JS_UNDEF, th};
    GcFrame gf{rt->gcTop, ca, 3};
    rt->gcTop = &gf;
    ca[0] = fromPtr(TAG_STR, rt->newString(up->entries[i].second));
    ca[1] = fromPtr(TAG_STR, rt->newString(up->entries[i].first));
    rt->call(roots[1], thisArg, ca, 3);
    rt->gcTop = gf.prev;
  }
  rt->gcTop = gfOuter.prev;
  return JS_UNDEF;
}

// Errors of toString() leave these functions without destructors: no URL may be alive in them then
[[gnu::noinline, gnu::cold]] bool tryParseUrlArgs(JSRuntime* rt, const JSVal* a, u32 n, JSUrl& out) {
  JSVal roots[2] = {toStrVal(rt, a[0]), JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  if (n > 1 && a[1] != JS_UNDEF)
    roots[1] = toStrVal(rt, a[1]);
  rt->gcTop = gf.prev;
  VmUrl base;
  const bool hasBase = roots[1] != JS_UNDEF;
  if (hasBase && !base.parse(strView(asPtr<JSString>(roots[1])), nullptr, urlToAscii(rt)))
    return false;
  return out.parse(strView(asPtr<JSString>(roots[0])), hasBase ? &base : nullptr, urlToAscii(rt));
}

[[gnu::noinline, gnu::cold]] JSVal makeUrlObjFromParts(JSRuntime* rt, JSUrl&& parsed) {
  JSObject* o = rt->newObject(0, rt->urlProto);
  auto* u = attachNative<JSUrl, NK_URL>(o, std::move(parsed));
  JSVal ov = fromPtr(TAG_OBJ, o);
  GcFrame gf{rt->gcTop, &ov, 1};
  rt->gcTop = &gf;
  JSObject* po = rt->newObject(0, rt->urlParamsProto);
  auto* up = attachNative<JSUrlParams, NK_URL_PARAMS>(po);
  up->parentUrl = o;
  parseQueryIntoParams(*up, u->query);
  u->paramsObj = po;
  rt->gcTop = gf.prev;
  return ov;
}

[[gnu::noinline, gnu::cold]] JSVal natUrlCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("URL constructor requires at least 1 argument");
  JSUrl parsed;
  if (!tryParseUrlArgs(rt, a, n, parsed))
    rt->throwTypeError("Invalid URL: " + rt->toString(a[0]));
  return makeUrlObjFromParts(rt, std::move(parsed));
}

[[gnu::noinline, gnu::cold]] JSVal natUrlCanParse(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("URL.canParse requires at least 1 argument");
  JSUrl parsed;
  return tryParseUrlArgs(rt, a, n, parsed) ? JS_TRUE : JS_FALSE;
}

[[gnu::noinline, gnu::cold]] JSVal natUrlParse(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("URL.parse requires at least 1 argument");
  JSUrl parsed;
  if (!tryParseUrlArgs(rt, a, n, parsed))
    return JS_NULL;
  return makeUrlObjFromParts(rt, std::move(parsed));
}

JSVal natUrlSetHref(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSUrl* u = requireUrl(rt, th);
  const JSVal v = toStrVal(rt, n > 0 ? a[0] : JS_UNDEF);
  bool ok;
  {
    VmUrl next;
    ok = next.parse(strView(asPtr<JSString>(v)), nullptr, urlToAscii(rt));
    if (ok)
      static_cast<VmUrl&>(*u) = std::move(next);
  }
  if (!ok)
    rt->throwTypeError("Invalid URL");
  updateUrlParams(*u);
  return JS_UNDEF;
}

JSVal natSetTimeout(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  const JSVal cb = n ? rt->asFunc(a[0]) : JS_UNDEF;
  if (cb == JS_UNDEF)
    rt->throwTypeError("setTimeout requires a callback function");
  double d = n > 1 ? toNumber(a[1]) : 0.0;
  if (!std::isfinite(d) || d < 0.0)
    d = 0.0;
  JSTimer tm;
  tm.id = rt->nextTimerId++;
  tm.seq = rt->nextTimerSeq++;
  tm.delayMs = d;
  tm.fireAtMs = vmNowMs() + d;
  tm.fn = cb;
  tm.alsSnap = rt->alsContext;
  for (u32 i = 2; i < n; i++)
    tm.args.push_back(a[i]);
  u32 id = tm.id;
  rt->pushTimer(std::move(tm));
  return makeTimerHandleObj(rt, id);
}

JSVal natSetInterval(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  const JSVal cb = n ? rt->asFunc(a[0]) : JS_UNDEF;
  if (cb == JS_UNDEF)
    rt->throwTypeError("setInterval requires a callback function");
  double d = n > 1 ? toNumber(a[1]) : 1.0;
  if (!std::isfinite(d) || d < 1.0)
    d = 1.0;
  JSTimer tm;
  tm.id = rt->nextTimerId++;
  tm.seq = rt->nextTimerSeq++;
  tm.delayMs = d;
  tm.fireAtMs = vmNowMs() + d;
  tm.intervalMs = d;
  tm.isInterval = true;
  tm.fn = cb;
  tm.alsSnap = rt->alsContext;
  for (u32 i = 2; i < n; i++)
    tm.args.push_back(a[i]);
  u32 id = tm.id;
  rt->pushTimer(std::move(tm));
  return makeTimerHandleObj(rt, id);
}

JSVal natClearTimeout(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0 || isNullish(a[0]))
    return JS_UNDEF;
  JSVal idV = a[0];
  if (isTag(idV, TAG_OBJ))
    idV = rt->getObjProp(asPtr<JSObject>(idV), rt->internProp("_id"));
  u32 id = (u32)std::max<int64_t>(0, (int64_t)toNumber(idV));
  rt->cancelledTimers.insert(id);
  for (auto& tm : rt->timers)
    if (tm.id == id) {
      tm.cancelled = true;
      break;
    }
  return JS_UNDEF;
}
