// rivr - what compiled JavaScript calls
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "examples/vm/jsjit.h"

// --- Host Callbacks Exposed to JIT via JitSym ---

JSVal js_getprop(JSRuntime* rt, JSVal o, PropIC* ic) {
  ic->ran = true;
  if (__builtin_expect(isTag(o, TAG_OBJ), 1)) {
    JSObject* obj = asPtr<JSObject>(o);
    u32 pid = ic->propId;
    if (!(obj->flags & (OBJ_PROXY | OBJ_ODD | OBJ_DICT | OBJ_EXOTIC_PROTO)) &&
        (!(obj->flags & OBJ_HAS_ACC) || !rt->hasAnyAccessor(pid))) {
      const auto& me = rt->megaGetCache[JSRuntime::megaHash(obj->shapeId, pid) & JSRuntime::MEGA_GET_MASK];
      if (me.shapeId == obj->shapeId && me.pid == pid) {
        bool objHasAcc = (obj->flags & OBJ_HAS_ACC) != 0;
        if (me.kind == PK_OWN) {
          if (!objHasAcc) {
            if (__builtin_expect(ic->icFlags & 3u, 0))
              rt->onMegaGetOwn(ic, obj->shapeId, me.slot);
            else if (__builtin_expect(canFlipPropIcMega(ic), 0))
              ic->mega = true;
          }
          return obj->slots[me.slot];
        }
        if (me.kind == PK_PROTO && me.proto == obj->proto && me.epoch == (u32)rt->propProtoEp(pid)) {
          if (!objHasAcc) {
            if (__builtin_expect(ic->icFlags & 3u, 0))
              rt->onMegaGetProto(ic, obj->shapeId, me.proto, me.cachedVal);
            else if (__builtin_expect(canFlipPropIcMega(ic), 0))
              ic->mega = true;
          }
          return me.cachedVal;
        }
        // Until the cache of the place is full the slow way fills it
        if (me.kind == PK_GETTER && ic->mega && me.proto == obj->proto && me.epoch == (u32)rt->propProtoEp(pid)) {
          const JSVal r = rt->call(me.cachedVal, o, nullptr, 0);
          if (__builtin_expect(ic->icFlags & 2u, 0))
            rt->noteIcStaleHit(ic->owner);
          return r;
        }
      }
    } else if (const JSDict::Entry* e = JSRuntime::dictHit(obj, ic)) {
      return e->val;
    } else if (JSVal gv; rt->tryGetGlobalFast(obj, ic->propId, gv)) {
      return gv;
    }
    JSVal r = __builtin_expect(ic->priv, 0) ? rt->privGet(o, ic) : rt->getObjProp(obj, ic->propId, ic, 0, true);
    if (__builtin_expect(ic->icFlags & 2u, 0))
      rt->noteIcStaleHit(ic->owner);
    return r;
  }
  if (ic->propId == rt->propLength) {
    if (isTag(o, TAG_STR)) {
      ic->icFlags |= 8u;
      JSString* s = asPtr<JSString>(o);
      if (s->flags & (STR_ASCII | STR_ROPE_ASCII))
        return fromNum((double)s->len);
      const auto& fe = rt->u16Fast[JSRuntime::u16FastSlot(s)];
      if (fe.s == s)
        return fromNum((double)fe.utf16Len);
      return fromNum((double)rt->strU16Len(s));
    }
    if (isTag(o, TAG_ARR)) {
      ic->icFlags |= 4u;
      return fromNum((double)asPtr<JSArray>(o)->len);
    }
    if (isTag(o, TAG_TYPED)) {
      ic->icFlags |= IC_LEN_TA;
      return fromNum((double)asPtr<JSTypedArray>(o)->len);
    }
  }
  if (isTag(o, TAG_ARR) && !ic->priv)
    if (JSVal v; rt->arrPropsHit(asPtr<JSArray>(o), ic->propId, v)) {
      ic->ofArrays = true;
      return v;
    }
  rt->checkIterResult(o, *ic);
  // Methods of strings and arrays
  const JSObject* const home = ic->priv ? nullptr : rt->methodHome(o);
  if (const JSVal* v = home ? rt->methodHit(home, ic) : nullptr)
    return *v;
  if (isTag(o, TAG_FUNC)) {
    JSObject* pr = asPtr<JSClosure>(o)->props;
    if (pr && !(pr->flags & (OBJ_PROXY | OBJ_HAS_ACC | OBJ_ODD | OBJ_DICT))) {
      u32 pid = ic->propId;
      const auto& me = rt->megaGetCache[JSRuntime::megaHash(pr->shapeId, pid) & JSRuntime::MEGA_GET_MASK];
      if (me.shapeId == pr->shapeId && me.pid == pid && me.kind == PK_OWN) {
        if (__builtin_expect(ic->icFlags & 3u, 0))
          rt->onMegaGetFuncOwn(ic, pr->shapeId, me.slot);
        return pr->slots[me.slot];
      }
    } else if (const JSDict::Entry* e = pr && !ic->priv ? JSRuntime::dictHit(pr, ic) : nullptr) {
      return e->val;
    }
  }
  if (isNullish(o) && !ic->priv)
    rt->throwNullishProp(o, ic->propId);
  JSVal r = __builtin_expect(ic->priv, 0) ? rt->privGet(o, ic) : rt->getProp(o, ic->propId, ic);
  if (home)
    rt->recMethod(o, home, ic);
  if (__builtin_expect(ic->icFlags & 2u, 0))
    rt->noteIcStaleHit(ic->owner);
  return r;
}

JSVal js_setprop(JSRuntime* rt, JSVal o, PropIC* ic, JSVal v) {
  ic->ran = true;
  if (__builtin_expect(ic->priv, 0))
    return js_setfield(rt, o, ic, v);
  if (__builtin_expect(isTag(o, TAG_OBJ), 1)) {
    JSObject* obj = asPtr<JSObject>(o);
    u32 pid = ic->propId;
    if (JSDict::Entry* e = rt->dictStoreHit(obj, ic)) {
      storeDict(obj, e, v);
      return v;
    }
    if (__builtin_expect(!(obj->flags & (OBJ_SLOW_SET & ~OBJ_HAS_ACC)), 1)) {
      bool accPid = rt->hasAnyAccessor(pid);
      bool objHasAcc = (obj->flags & OBJ_HAS_ACC) != 0;
      if (!objHasAcc || !accPid) {
        auto& ms = rt->megaSetCache[JSRuntime::megaHash(obj->shapeId, pid) & JSRuntime::MEGA_SET_MASK];
        if (ms.shapeId == obj->shapeId && ms.pid == pid) {
          if (!ms.isTrans) {
            u32 sl = ms.slot;
            obj->slots[sl] = v;
            if (isHeapVal(v)) {
              obj->flags |= OBJ_HAS_HEAP;
              JSRuntime::wbObj(obj);
            }
            if (ms.nonNumOk < 2u && (ms.nonNumOk == 0u || !isNum(v))) {
              rt->noteShapeWrite(obj->shapeId, sl, v);
              ms.nonNumOk = rt->shapeWriteMetaState(obj->shapeId, sl);
            }
            if (!objHasAcc) {
              if (__builtin_expect(ic->icFlags & 3u, 0))
                rt->onMegaGetOwn(ic, obj->shapeId, sl);
              else if (__builtin_expect(canFlipPropIcMega(ic), 0))
                ic->mega = true;
            }
            return v;
          }
          bool roPid = rt->hasAnyRO(pid);
          if (!objHasAcc && !(obj->flags & OBJ_ODD) && !rt->anyFrozenObj &&
              (!accPid || JSRuntime::protoChainNoAcc(obj->proto)) &&
              (!roPid || JSRuntime::protoChainNoRO(obj->proto))) {
            u32 oldSid = obj->shapeId, nsid = ms.newShapeId, sl = ms.slot;
            if (__builtin_expect(sl >= obj->cap, 0)) {
              u32 ncap = std::max(obj->cap * 2, sl + 1), acap = 0;
              bool pooled = false;
              JSVal* ns = rt->allocObjExtSlots(ncap, acap, pooled);
              memcpy(ns, obj->slots, obj->cap * sizeof(JSVal));
              std::fill(ns + obj->cap, ns + acap, JS_UNDEF);
              rt->freeObjExtSlots(*obj);
              obj->slots = ns;
              obj->cap = acap;
              obj->flags = (obj->flags & ~OBJ_POOLED_SLOTS) | OBJ_EXT_SLOTS | (pooled ? OBJ_POOLED_SLOTS : 0u);
              ObjSlabPool::markSlow(obj);
            }
            obj->shapeId = nsid;
            obj->slots[sl] = v;
            rt->objMetaEpoch++;
            rt->valArr = nullptr;
            if (__builtin_expect(rt->shapes[oldSid].objSlotTargetWatched, 0))
              rt->invalidateObjSlotTarget(oldSid);
            if (isHeapVal(v)) {
              obj->flags |= OBJ_HAS_HEAP;
              JSRuntime::wbObj(obj);
            }
            if (ms.nonNumOk < 2u && (ms.nonNumOk == 0u || !isNum(v))) {
              rt->noteShapeWrite(nsid, sl, v, true);
              ms.nonNumOk = rt->shapeWriteMetaState(nsid, sl);
            }
            if (__builtin_expect(ic->icFlags & 1u, 0)) {
              if (!roPid && !accPid)
                rt->recPropTrans(ic, oldSid, nsid, sl);
            } else if (__builtin_expect(!roPid && !accPid && canFlipPropIcMega(ic), 0)) {
              ic->mega = true;
            }
            if (__builtin_expect(ic->icFlags & 2u, 0))
              rt->noteIcStaleHit(ic->owner);
            return v;
          }
        }
      }
    }
    rt->setObjPropBool(obj, pid, v, ic, 0, false, true);
    if (__builtin_expect(ic->icFlags & 2u, 0))
      rt->noteIcStaleHit(ic->owner);
    return v;
  }
  if (isNullish(o))
    rt->throwNullishProp(o, ic->propId, true);
  rt->setProp(o, ic->propId, v, ic, false);
  if (__builtin_expect(ic->icFlags & 2u, 0))
    rt->noteIcStaleHit(ic->owner);
  return v;
}

JSVal js_setprop_strict(JSRuntime* rt, JSVal o, PropIC* ic, JSVal v) {
  ic->ran = true;
  if (__builtin_expect(ic->priv, 0))
    return js_setfield(rt, o, ic, v);
  if (__builtin_expect(isTag(o, TAG_OBJ), 1)) {
    JSObject* obj = asPtr<JSObject>(o);
    u32 pid = ic->propId;
    if (JSDict::Entry* e = rt->dictStoreHit(obj, ic)) {
      storeDict(obj, e, v);
      return v;
    }
    if (__builtin_expect(!(obj->flags & (OBJ_SLOW_SET & ~OBJ_HAS_ACC)), 1)) {
      bool accPid = rt->hasAnyAccessor(pid);
      bool objHasAcc = (obj->flags & OBJ_HAS_ACC) != 0;
      if (!objHasAcc || !accPid) {
        auto& ms = rt->megaSetCache[JSRuntime::megaHash(obj->shapeId, pid) & JSRuntime::MEGA_SET_MASK];
        if (ms.shapeId == obj->shapeId && ms.pid == pid) {
          if (!ms.isTrans) {
            u32 sl = ms.slot;
            obj->slots[sl] = v;
            if (isHeapVal(v)) {
              obj->flags |= OBJ_HAS_HEAP;
              JSRuntime::wbObj(obj);
            }
            if (ms.nonNumOk < 2u && (ms.nonNumOk == 0u || !isNum(v))) {
              rt->noteShapeWrite(obj->shapeId, sl, v);
              ms.nonNumOk = rt->shapeWriteMetaState(obj->shapeId, sl);
            }
            if (!objHasAcc) {
              if (__builtin_expect(ic->icFlags & 3u, 0))
                rt->onMegaGetOwn(ic, obj->shapeId, sl);
              else if (__builtin_expect(canFlipPropIcMega(ic), 0))
                ic->mega = true;
            }
            return v;
          }
          bool roPid = rt->hasAnyRO(pid);
          if (!objHasAcc && !(obj->flags & OBJ_ODD) && !rt->anyFrozenObj &&
              (!accPid || JSRuntime::protoChainNoAcc(obj->proto)) &&
              (!roPid || JSRuntime::protoChainNoRO(obj->proto))) {
            u32 oldSid = obj->shapeId, nsid = ms.newShapeId, sl = ms.slot;
            if (__builtin_expect(sl >= obj->cap, 0)) {
              u32 ncap = std::max(obj->cap * 2, sl + 1), acap = 0;
              bool pooled = false;
              JSVal* ns = rt->allocObjExtSlots(ncap, acap, pooled);
              memcpy(ns, obj->slots, obj->cap * sizeof(JSVal));
              std::fill(ns + obj->cap, ns + acap, JS_UNDEF);
              rt->freeObjExtSlots(*obj);
              obj->slots = ns;
              obj->cap = acap;
              obj->flags = (obj->flags & ~OBJ_POOLED_SLOTS) | OBJ_EXT_SLOTS | (pooled ? OBJ_POOLED_SLOTS : 0u);
              ObjSlabPool::markSlow(obj);
            }
            obj->shapeId = nsid;
            obj->slots[sl] = v;
            rt->objMetaEpoch++;
            rt->valArr = nullptr;
            if (__builtin_expect(rt->shapes[oldSid].objSlotTargetWatched, 0))
              rt->invalidateObjSlotTarget(oldSid);
            if (isHeapVal(v)) {
              obj->flags |= OBJ_HAS_HEAP;
              JSRuntime::wbObj(obj);
            }
            if (ms.nonNumOk < 2u && (ms.nonNumOk == 0u || !isNum(v))) {
              rt->noteShapeWrite(nsid, sl, v, true);
              ms.nonNumOk = rt->shapeWriteMetaState(nsid, sl);
            }
            if (__builtin_expect(ic->icFlags & 1u, 0)) {
              if (!roPid && !accPid)
                rt->recPropTrans(ic, oldSid, nsid, sl);
            } else if (__builtin_expect(!roPid && !accPid && canFlipPropIcMega(ic), 0)) {
              ic->mega = true;
            }
            if (__builtin_expect(ic->icFlags & 2u, 0))
              rt->noteIcStaleHit(ic->owner);
            return v;
          }
        }
      }
    }
    if (!rt->setObjPropBool(obj, pid, v, ic, 0, false, true))
      rt->throwReadOnly(pid);
    if (__builtin_expect(ic->icFlags & 2u, 0))
      rt->noteIcStaleHit(ic->owner);
    return v;
  }
  if (isNullish(o))
    rt->throwNullishProp(o, ic->propId, true);
  rt->setProp(o, ic->propId, v, ic, true);
  if (__builtin_expect(ic->icFlags & 2u, 0))
    rt->noteIcStaleHit(ic->owner);
  return v;
}

JSVal js_throw_const(JSRuntime* rt, uintptr_t kind) {
  if (kind == 1)
    rt->throwRefError("Invalid left-hand side in assignment");
  if (kind == 2)
    rt->throwRangeError("Maximum call stack size exceeded");
  if (kind >= 0x80000000ULL) {
    u32 gid = (u32)(kind - 0x80000000ULL);
    JSVal out = JS_UNDEF;
    return rt->loadGlobalFallback(gid, out) ? out : JS_UNDEF;
  }
  if (kind >= 0x40000000ULL) {
    u32 gid = (u32)(kind - 0x40000000ULL);
    JSVal out = JS_UNDEF;
    if (rt->loadGlobalFallback(gid, out))
      return out;
    if (gid < rt->globalNames.size())
      rt->throwRefError(rt->globalNames[gid] + " is not defined");
    rt->throwRefError("ReferenceError");
  }
  if (kind >= 0x20000000ULL)
    rt->throwTypeError("Cannot assign to read only property '" + rt->globalNames[(size_t)(kind - 0x20000000ULL)] + "' of object");
  if (kind >= 3 && (kind - 3) < rt->globalNames.size())
    rt->throwRefError(rt->globalNames[(size_t)(kind - 3)] + " is not defined");
  rt->throwTypeError("Assignment to constant variable.");
}

JSVal js_store_global_tdz(JSRuntime* rt, uintptr_t gid, JSVal val, uintptr_t aux) {
  u32 id = (u32)gid;
  if (aux != STORE_INIT && rt->isLexicalConst(id)) {
    rt->checkGlobalInit(id);
    rt->throwTypeError("Assignment to constant variable.");
  }
  if (aux == 2) {
    rt->declareGlobalVar(id, false, true);
    return val;
  }
  if (rt->globals[id] == JS_TDZ && aux != STORE_INIT) {
    rt->storeGlobalName(id, val, aux == 1);
    return val;
  }
  if (id < rt->globalFolded.size() && rt->globalFolded[id]) {
    if (rt->globals[id] != val) {
      rt->markGlobalConstMut(id);
      if (id < rt->globalMutInFn.size())
        rt->globalMutInFn[id] = 255;
    }
  } else if (id < rt->globalConst.size() && rt->globalConst[id] == 1 && rt->globals[id] != JS_UNDEF && rt->globals[id] != JS_TDZ &&
             rt->globals[id] != val)
    rt->markGlobalConstMut(id);
  if (id < rt->globalMutCount.size() && rt->globals[id] != val && rt->globalMutCount[id] < 255)
    rt->globalMutCount[id]++;
  if (isTag(rt->globals[id], TAG_TYPED) || isTag(val, TAG_TYPED))
    rt->taEpoch++;
  rt->globals[id] = val;
  return val;
}

// The values but strings that are numbers without a question to anyone
static inline bool simpleToNum(JSVal v, double& to) {
  to = isNum(v) ? asNum(v) : v == JS_TRUE ? 1.0 : v == JS_UNDEF ? std::nan("") : 0.0;
  return isNum(v) || v == JS_TRUE || v == JS_FALSE || v == JS_NULL || v == JS_UNDEF;
}

JSVal js_binop(JSRuntime* rt, uintptr_t sub, JSVal a, JSVal b) {
  if (__builtin_expect(sub >= kBinStep, 0))
    return rt->evalStep((u32)(sub - kBinStep), a);
  const bool order = sub >= B_LT && sub <= B_GE;
  if (order && isTag(a, TAG_STR) && isTag(b, TAG_STR))
    return JSRuntime::evalBinNum((u32)sub, fromNum(jsStrOrder(asPtr<JSString>(a), asPtr<JSString>(b))), fromNum(0.0));
  double x, y;
  if ((order || sub <= B_USHR) && simpleToNum(a, x) && simpleToNum(b, y))
    return JSRuntime::evalBinNum((u32)sub, fromNum(x), fromNum(y));
  if (__builtin_expect((sub == B_EQ || sub == B_NE) &&
                           ((isTag(a, TAG_OBJ) || isNullish(a)) && (isTag(b, TAG_OBJ) || isNullish(b))),
                       0)) {
    static_assert(alignof(JSObject) >= 8, "JSObject alignment required for nullish/obj eq");
    bool eq = ((a | 1ULL) == (b | 1ULL));
    return (eq ^ (sub == B_NE)) ? JS_TRUE : JS_FALSE;
  }
  if (__builtin_expect(sub == B_EQ || sub == B_NE, 0)) {
    bool aB = (a == JS_TRUE || a == JS_FALSE), bB = (b == JS_TRUE || b == JS_FALSE);
    if (aB && bB)
      return ((a == b) ^ (sub == B_NE)) ? JS_TRUE : JS_FALSE;
    if (aB && isNum(b))
      return (((a == JS_TRUE ? 1.0 : 0.0) == asNum(b)) ^ (sub == B_NE)) ? JS_TRUE : JS_FALSE;
    if (bB && isNum(a))
      return ((asNum(a) == (b == JS_TRUE ? 1.0 : 0.0)) ^ (sub == B_NE)) ? JS_TRUE : JS_FALSE;
  }
  if (__builtin_expect(sub >= B_LT && sub <= B_GE && isTag(a, TAG_OBJ) && isTag(b, TAG_OBJ) && rt->valObjToStr != JS_UNDEF, 0)) {
    if (rt->isPlainDefaultToPrim(asPtr<JSObject>(a)) && rt->isPlainDefaultToPrim(asPtr<JSObject>(b)))
      return (sub == B_LE || sub == B_GE) ? JS_TRUE : JS_FALSE;
  }
  if (sub == B_ADD) {
    if (isTag(a, TAG_STR) && isTag(b, TAG_STR)) {
      JSString* sa = asPtr<JSString>(a);
      JSString* sb = asPtr<JSString>(b);
      if (sa->len == 0)
        return b;
      if (sb->len == 0)
        return a;
      u32 tot = sa->len + sb->len;
      if (tot >= 2u && tot <= 7u && ((sa->flags & sb->flags) & STR_ASCII)) {
        u64 key = combineSmallBytes(loadSmallBytes(sa->data, sa->len), sa->len, loadSmallBytes(sb->data, sb->len), sb->len) | ((u64)tot << 56);
        auto& ent = rt->shortStrCache->atKey(key);
        if (__builtin_expect(ent.key == key, 1))
          return fromPtr(TAG_STR, ent.val);
        if (__builtin_expect(rt->allocSinceGC < rt->gcThreshold && rt->allocBytes < rt->gcByteThreshold, 1)) {
          JSString* s = rt->newStringConcatRaw(sa, sb->data, sb->len, true, a, b);
          ent = {key, s};
          rt->shortStrCacheDirty = true;
          return fromPtr(TAG_STR, s);
        }
      } else if (__builtin_expect(rt->allocSinceGC < rt->gcThreshold && rt->allocBytes < rt->gcByteThreshold, 1))
        return fromPtr(TAG_STR, rt->newStringRope(sa, sb, nullptr, a, b, JS_UNDEF));
    } else if (isTag(a, TAG_STR) && isNum(b)) {
      JSString* sa = asPtr<JSString>(a);
      double bd = asNum(b);
      char nbuf[48];
      u32 nlen;
      u32 iv = (u32)bd;
      if (__builtin_expect(iv < 10000u && (double)iv == bd, 1)) {
        u64 nw;
        if (iv < 10u) {
          nw = (u64)('0' + iv);
          nlen = 1;
        } else if (iv < 100u) {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
          nw = ((u64)('0' + iv / 10u) << 8) | (u64)('0' + iv % 10u);
#else
          nw = (u64)('0' + iv / 10u) | ((u64)('0' + iv % 10u) << 8);
#endif
          nlen = 2;
        } else if (iv < 1000u) {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
          nw = ((u64)('0' + iv / 100u) << 16) | ((u64)('0' + (iv / 10u) % 10u) << 8) | (u64)('0' + iv % 10u);
#else
          nw = (u64)('0' + iv / 100u) | ((u64)('0' + (iv / 10u) % 10u) << 8) | ((u64)('0' + iv % 10u) << 16);
#endif
          nlen = 3;
        } else {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
          nw = ((u64)('0' + iv / 1000u) << 24) | ((u64)('0' + (iv / 100u) % 10u) << 16) |
               ((u64)('0' + (iv / 10u) % 10u) << 8) | (u64)('0' + iv % 10u);
#else
          nw = (u64)('0' + iv / 1000u) | ((u64)('0' + (iv / 100u) % 10u) << 8) | ((u64)('0' + (iv / 10u) % 10u) << 16) |
               ((u64)('0' + iv % 10u) << 24);
#endif
          nlen = 4;
        }
        u32 tot = sa->len + nlen;
        if (__builtin_expect(tot <= 7u && (sa->flags & STR_ASCII), 1)) {
          u64 key = combineSmallBytes(loadSmallBytes(sa->data, sa->len), sa->len, nw, nlen) | ((u64)tot << 56);
          auto& ent = rt->shortStrCache->atKey(key);
          if (__builtin_expect(ent.key == key, 1))
            return fromPtr(TAG_STR, ent.val);
          if (__builtin_expect(rt->allocSinceGC < rt->gcThreshold && rt->allocBytes < rt->gcByteThreshold, 1)) {
            storeSmallNum4(nbuf, nw, nlen);
            JSString* s = rt->newStringConcatRaw(sa, nbuf, nlen, true, a, b);
            ent = {key, s};
            rt->shortStrCacheDirty = true;
            return fromPtr(TAG_STR, s);
          }
        } else if (__builtin_expect(rt->allocSinceGC < rt->gcThreshold && rt->allocBytes < rt->gcByteThreshold, 1)) {
          storeSmallNum4(nbuf, nw, nlen);
          return fromPtr(TAG_STR, rt->newStringConcatRaw(sa, nbuf, nlen, true, a, b));
        }
      } else if (__builtin_expect(rt->allocSinceGC < rt->gcThreshold && rt->allocBytes < rt->gcByteThreshold, 1)) {
        nlen = JSRuntime::jsNumToBuf(bd, nbuf);
        u32 tot = sa->len + nlen;
        if (tot <= 7u && (sa->flags & STR_ASCII)) {
          u64 key = combineSmallBytes(loadSmallBytes(sa->data, sa->len), sa->len, loadSmallBytes(nbuf, nlen), nlen) | ((u64)tot << 56);
          auto& ent = rt->shortStrCache->atKey(key);
          if (ent.key == key)
            return fromPtr(TAG_STR, ent.val);
          JSString* s = rt->newStringConcatRaw(sa, nbuf, nlen, true, a, b);
          ent = {key, s};
          rt->shortStrCacheDirty = true;
          return fromPtr(TAG_STR, s);
        }
        return fromPtr(TAG_STR, rt->newStringConcatRaw(sa, nbuf, nlen, true, a, b));
      }
    }
  }
  if ((sub == B_ADD && (isTag(a, TAG_STR) || isTag(b, TAG_STR))) || isBigInt(a) || isBigInt(b)) {
    JSVal r[2] = {a, b};
    GcFrame gf{rt->gcTop, r, 2};
    rt->gcTop = &gf;
    rt->maybeGC();
    JSVal res = rt->evalBin((u32)sub, r[0], r[1]);
    rt->gcTop = gf.prev;
    return res;
  }
  return rt->evalBin((u32)sub, a, b);
}

JSVal js_str_append_owned(JSRuntime* rt, JSVal a, JSVal b) {
  if (__builtin_expect(!isTag(a, TAG_STR) || !isTag(b, TAG_STR), 0))
    return js_binop(rt, B_ADD, a, b);
  JSString* sa = asPtr<JSString>(a);
  JSString* sb = asPtr<JSString>(b);
  if (sa->len == 0) {
    if (sb->flags & STR_BUF_OWNED)
      sb->flags &= ~STR_BUF_OWNED;
    return b;
  }
  if (sb->len == 0)
    return a;
  if (__builtin_expect(sb->flags & STR_ROPE, 0)) {
    JSVal rts[2] = {a, b};
    GcFrame gf{rt->gcTop, rts, 2};
    rt->gcTop = &gf;
    rt->flattenRope(sb);
    rt->gcTop = gf.prev;
    a = rts[0];
    b = rts[1];
    sa = asPtr<JSString>(a);
    sb = asPtr<JSString>(b);
  }
  static constexpr u32 kOwnedMask = STR_BUF_OWNED | STR_BUF_TAIL | STR_BUF_SHARED | STR_HAS_U16 | STR_HAS_HASH | STR_ROPE;
  if (sa != sb && (sa->flags & kOwnedMask) == (STR_BUF_OWNED | STR_BUF_TAIL) && !JSRuntime::halvesMeet(sa, sb)) {
    size_t tot = (size_t)sa->len + (size_t)sb->len;
    if (tot > kMaxStrLen)
      rt->throwRangeError("Invalid string length");
    StrChunk* ch = reinterpret_cast<StrChunk*>(sa->data - offsetof(StrChunk, buf));
    bool bAsc = (sb->flags & STR_ASCII) != 0;
    if (__builtin_expect(tot <= ch->cap, 1)) {
      memcpy(ch->buf + sa->len, sb->data, sb->len);
      ch->used = (u32)tot;
      ch->buf[tot] = '\0';
      sa->len = (u32)tot;
      if (!bAsc) {
        sa->flags &= ~STR_ASCII;
        rt->hasNonAsciiStr = true;
      }
      return a;
    }
    if (tot > (1u << 20) || rt->allocBytes + tot >= (24u << 20)) {
      JSVal rts[2] = {a, b};
      GcFrame gf{rt->gcTop, rts, 2};
      rt->gcTop = &gf;
      rt->maybeGC();
      rt->gcTop = gf.prev;
      a = rts[0];
      b = rts[1];
      sa = asPtr<JSString>(a);
      sb = asPtr<JSString>(b);
      ch = reinterpret_cast<StrChunk*>(sa->data - offsetof(StrChunk, buf));
    }
    u32 oldCap = ch->cap;
    u32 oldBkt = (sa->flags >> STR_BKT_SHIFT) & 7u;
    u32 dbl = oldCap < (kMaxStrLen >> 1) ? oldCap * 2u : (u32)kMaxStrLen;
    u32 cap = std::max<u32>((u32)tot, dbl);
    StrChunk* nch = nullptr;
    if (cap <= MAX_POOL_STR_CAP) {
      nch = rt->buffer([&] { return rt->smallStrPool.alloc(cap); });
      cap = nch->cap;
      memcpy(nch->buf, sa->data, sa->len);
      memcpy(nch->buf + sa->len, sb->data, sb->len);
      if (oldBkt)
        rt->smallStrPool.pool.freeBucket(oldBkt - 1u, ch);
      else
        std::free(ch);
    } else if (oldBkt == 0) {
      nch = (StrChunk*)rt->buffer([&] { return std::realloc(ch, offsetof(StrChunk, buf) + (size_t)cap + 1); });
      nch->cap = cap;
      memcpy(nch->buf + sa->len, sb->data, sb->len);
    } else {
      nch = rt->mallocBuffer<StrChunk>(offsetof(StrChunk, buf) + (size_t)cap + 1);
      nch->cap = cap;
      nch->initRef(0);
      memcpy(nch->buf, sa->data, sa->len);
      memcpy(nch->buf + sa->len, sb->data, sb->len);
      rt->smallStrPool.pool.freeBucket(oldBkt - 1u, ch);
    }
    nch->used = (u32)tot;
    nch->buf[tot] = '\0';
    rt->allocBytes += (cap > oldCap ? (cap - oldCap) : (u32)tot);
    sa->data = nch->buf;
    sa->len = (u32)tot;
    sa->flags = (sa->flags & ~(7u << STR_BKT_SHIFT)) | (nch->bucket() << STR_BKT_SHIFT);
    if (!bAsc) {
      sa->flags &= ~STR_ASCII;
      rt->hasNonAsciiStr = true;
    }
    return a;
  }
  if (__builtin_expect(rt->allocSinceGC >= rt->gcThreshold || rt->allocBytes >= rt->gcByteThreshold, 0)) {
    JSVal rts[2] = {a, b};
    GcFrame gf{rt->gcTop, rts, 2};
    rt->gcTop = &gf;
    rt->maybeGC();
    rt->gcTop = gf.prev;
    a = rts[0];
    b = rts[1];
    sa = asPtr<JSString>(a);
    sb = asPtr<JSString>(b);
  }
  JSString* r = JSRuntime::halvesMeet(sa, sb)
                    ? rt->newStringRope(sa, sb, nullptr, a, b, JS_UNDEF)
                    : rt->newStringConcatRaw(sa, sb->data, sb->len, (sb->flags & STR_ASCII) != 0, a, b);
  if ((r->flags & (STR_BUF | STR_BUF_TAIL | STR_BUF_SHARED)) == (STR_BUF | STR_BUF_TAIL))
    r->flags |= STR_BUF_OWNED;
  return fromPtr(TAG_STR, r);
}

constexpr size_t kMostCopied = 256;  // longer texts are joined when someone reads them
JSVal js_concat3(JSRuntime* rt, JSVal a, JSVal b, JSVal c) {
  if (__builtin_expect(isTag(a, TAG_STR) && isTag(c, TAG_STR) && isTag(b, TAG_STR), 1)) {
    if (__builtin_expect(rt->allocSinceGC >= rt->gcThreshold || rt->allocBytes >= rt->gcByteThreshold, 0)) {
      JSVal rts[3] = {a, b, c};
      GcFrame gf{rt->gcTop, rts, 3};
      rt->gcTop = &gf;
      rt->maybeGC();
      rt->gcTop = gf.prev;
      a = rts[0];
      b = rts[1];
      c = rts[2];
    }
    return fromPtr(TAG_STR, rt->newStringRope(asPtr<JSString>(a), asPtr<JSString>(b), asPtr<JSString>(c), a, b, c));
  }
  if (__builtin_expect(isTag(a, TAG_STR) && isTag(c, TAG_STR) && isNum(b), 1)) {
    JSString *sa = asPtr<JSString>(a), *sc = asPtr<JSString>(c);
    char nbuf[48];
    u32 bLen = JSRuntime::jsNumToBuf(asNum(b), nbuf);
    const char* bData = nbuf;
    size_t tot = (size_t)sa->len + (size_t)bLen + (size_t)sc->len;
    if (tot > kMostCopied) {
      JSVal rts[3] = {a, JS_UNDEF, c};
      GcFrame gf{rt->gcTop, rts, 3};
      rt->gcTop = &gf;
      rts[1] = fromPtr(TAG_STR, rt->newStringRaw(nbuf, bLen, false, true));
      const JSVal joined = js_concat3(rt, rts[0], rts[1], rts[2]);
      rt->gcTop = gf.prev;
      return joined;
    }
    bool isAsc = ((sa->flags & (STR_ASCII | STR_ROPE_ASCII)) != 0) && ((sc->flags & (STR_ASCII | STR_ROPE_ASCII)) != 0);
    if (tot <= STR_INLINE_MAX) {
      if (tot == 0 && rt->emptyStr)
        return fromPtr(TAG_STR, rt->emptyStr);
      JSString* r = nullptr;
      if (__builtin_expect(rt->strBump < rt->strEnd, 1)) {
        r = rt->strBump++;
      } else if (rt->strPool.freeList) {
        r = rt->strPool.popFree();
      } else {
        JSVal rts[3] = {a, b, c};
        GcFrame gf{rt->gcTop, rts, 3};
        rt->gcTop = &gf;
        r = rt->refillStrSlot();
        rt->gcTop = gf.prev;
        sa = asPtr<JSString>(rts[0]);
        sc = asPtr<JSString>(rts[2]);
      }
      static constexpr uint64_t kZero[3] = {0, 0, 0};
      memcpy(r->inlineBuf, kZero, sizeof(kZero));
      r->data = r->inlineBuf;
      if (sa->len)
        memcpy(r->inlineBuf, sa->data, sa->len);
      if (bLen)
        memcpy(r->inlineBuf + sa->len, bData, bLen);
      if (sc->len)
        memcpy(r->inlineBuf + sa->len + bLen, sc->data, sc->len);
      r->len = (u32)tot;
      r->hash = 0;
      r->flags = GC_LIVE | (isAsc ? STR_ASCII : 0u);
      if (!isAsc)
        rt->hasNonAsciiStr = true;
      r->cachedPid = ~0u;
      return fromPtr(TAG_STR, r);
    }
    if (__builtin_expect(rt->allocSinceGC >= rt->gcThreshold || rt->allocBytes >= rt->gcByteThreshold, 0)) {
      JSVal rts[3] = {a, b, c};
      GcFrame gf{rt->gcTop, rts, 3};
      rt->gcTop = &gf;
      rt->maybeGC();
      rt->gcTop = gf.prev;
      sa = asPtr<JSString>(rts[0]);
      sc = asPtr<JSString>(rts[2]);
      a = rts[0];
      b = rts[1];
      c = rts[2];
    }
    if (__builtin_expect(sa->flags & STR_ROPE, 0))
      rt->flattenRope(sa);
    if (__builtin_expect(sc->flags & STR_ROPE, 0))
      rt->flattenRope(sc);
    JSString* r = nullptr;
    if (__builtin_expect(rt->strBump < rt->strEnd, 1)) {
      r = rt->strBump++;
    } else if (rt->strPool.freeList) {
      r = rt->strPool.popFree();
    } else {
      JSVal rts[3] = {a, b, c};
      GcFrame gf{rt->gcTop, rts, 3};
      rt->gcTop = &gf;
      r = rt->refillStrSlot();
      rt->gcTop = gf.prev;
      sa = asPtr<JSString>(rts[0]);
      sc = asPtr<JSString>(rts[2]);
    }
    static_assert(kMostCopied <= MAX_POOL_STR_CAP);
    StrChunk* ch = rt->buffer([&] { return rt->smallStrPool.alloc((u32)tot); });
    ch->used = (u32)tot;
    if (sa->len)
      std::memcpy(ch->buf, sa->data, sa->len);
    if (bLen)
      std::memcpy(ch->buf + sa->len, bData, bLen);
    if (sc->len)
      std::memcpy(ch->buf + sa->len + bLen, sc->data, sc->len);
    ch->buf[tot] = '\0';
    rt->allocBytes += (u32)tot + (u32)offsetof(StrChunk, buf);
    r->data = ch->buf;
    r->len = (u32)tot;
    r->hash = 0;
    r->flags = GC_LIVE | STR_BUF | (ch->bucket() << STR_BKT_SHIFT) | (isAsc ? STR_ASCII : 0u);
    StrSlabPool::markDirty(r);
    if (!isAsc)
      rt->hasNonAsciiStr = true;
    r->cachedPid = ~0u;
    return fromPtr(TAG_STR, r);
  }
  JSVal rts[3] = {a, b, c};
  GcFrame gf{rt->gcTop, rts, 3};
  rt->gcTop = &gf;
  rt->maybeGC();
  JSVal ab = rt->evalBin(B_ADD, rts[0], rts[1]);
  rts[0] = ab;
  JSVal res = rt->evalBin(B_ADD, rts[0], rts[2]);
  rt->gcTop = gf.prev;
  return res;
}

JSVal js_gen_next(JSRuntime* rt, JSVal th, JSVal arg) {
  auto* gp = asNativeVal<JSGenObj, NK_GEN>(th);
  if (!gp || gp->isAsyncGen)
    rt->throwTypeError("Not a generator");
  JSProto* p = gp->cl->proto;
  if (__builtin_expect(p->jitGen != nullptr && !p->hasTry && !p->jitGenStack && !p->hasRest && !p->hasArguments && gp->stack.empty() && !rt->isOtherScope(gp->cl, rt->curScope) &&
                           (gp->state == JSGenObj::GEN_SUSPENDED_START || gp->state == JSGenObj::GEN_SUSPENDED_YIELD),
                       1)) {
    JSVal roots[2] = {th, arg};
    GcFrame gf{rt->gcTop, roots, 2};
    rt->gcTop = &gf;
    gp->state = JSGenObj::GEN_EXECUTING;
    gp->prevActive = rt->activeSyncGen;
    gp->savedErr = rt->errTop;
    rt->activeSyncGen = gp;
    rt->activeGenObjs.push_back(asPtr<JSObject>(th));
    const JSRuntime::InCompiled in(rt);
    JSVal res = p->jitGen(rt, gp->cl, gp->thisVal, gp->locals.data(), &gp->pc, arg);
    rt->activeGenObjs.pop_back();
    rt->activeSyncGen = gp->prevActive;
    gp->state = (gp->pc == UINT32_MAX) ? JSGenObj::GEN_COMPLETED : JSGenObj::GEN_SUSPENDED_YIELD;
    JSRuntime::wbObj(asPtr<JSObject>(th));
    rt->gcTop = gf.prev;
    return res;
  }
  return rt->stepGen(asPtr<JSObject>(th), RESUME_NEXT, arg);
}

JSVal js_call_interp(JSRuntime* rt, JSClosure* cl, JSVal thisVal, const JSVal* args, uintptr_t argc) {
  rt->slowCallEpoch++;
  JSProto* proto = cl->proto;
  if (!proto->isStrict && !proto->isArrow && !isTag(thisVal, TAG_OBJ)) {
    if (!proto->sawNonObjThis) {
      proto->sawNonObjThis = true;
      if (proto->jitEntry && !proto->asyncQueued)
        rt->jitCompileBatch(proto, UINT32_MAX, true, 2, true, true);
      bool largeApp = (rt->protos.size() >= 600u);
      u32 cascaded = 0;
      for (size_t ci = 0, cn = proto->batchCallers.size(); ci < cn; ci++) {
        JSProto* caller = proto->batchCallers[ci];
        if (caller && caller != proto && caller->jitEntry && !caller->asyncQueued &&
            (!largeApp || (caller->icRecompiles < 2 && caller->code.size() <= 1536u && cascaded < 4u))) {
          if (rt->jitCompileBatch(caller, UINT32_MAX, true, 2, true, true)) {
            if (largeApp)
              caller->icRecompiles++;
            cascaded++;
          }
        }
      }
    }
    if (!isObjectLike(thisVal))
      thisVal = rt->coerceSloppyThis(thisVal);
  }
  for (u32 i = 0; i < proto->nparams && i < 32; i++) {
    JSVal v = (i < argc) ? args[i] : JS_UNDEF;
    if (!isNum(v))
      proto->nonNumParamMask |= (1u << i);
    if (!isInt32Val(v))
      proto->nonIntParamMask |= (1u << i);
    if (!isTag(v, TAG_ARR) || (asPtr<JSArray>(v)->flags & ARR_NUM_GUARD_MASK))
      proto->nonNumArrParamMask |= (1u << i);
  }
  auto callRejitted = [&]() -> JSVal {
    rt->checkStack();
    size_t savedTop = rt->vtop;
    size_t rcnt = 2 + (size_t)argc;
    if (savedTop + rcnt > rt->vstack.size()) {
      const JSVal* base = rt->vstack.data();
      const bool inVstack = args && args >= base && args < base + rt->vstack.size();
      const ptrdiff_t off = inVstack ? (args - base) : 0;
      rt->vstack.resize(std::max(rt->vstack.size() * 2, savedTop + rcnt), JS_UNDEF);
      if (inVstack)
        args = rt->vstack.data() + off;
    }
    rt->vstack[savedTop] = fromPtr(TAG_FUNC, cl);
    rt->vstack[savedTop + 1] = thisVal;
    for (uint64_t i = 0; i < argc; i++)
      rt->vstack[savedTop + 2 + i] = args[i];
    rt->vtop = savedTop + rcnt;
    const JSRuntime::InCompiled in(rt);
    rt->callStack.emplace_back(proto, vmCurrentStackPtr() | 1);
    ++rt->callDepth;
    JSVal* rptr = &rt->vstack[savedTop];
    JSVal r = proto->jitEntry(rt, asPtr<JSClosure>(rptr[0]), rptr[1], rptr + 2, (u32)argc);
    --rt->callDepth;
    if (!rt->callStack.empty())
      rt->callStack.pop_back();
    rt->vtop = savedTop;
    return r;
  };
  // Its code assumes nothing that could fail at the entry again. Without code the call counts like any other
  if (__builtin_expect(proto->noHoistObj && (rt->callStack.empty() || rt->callStack.back().proto != proto), 0))
    return proto->jitEntry ? callRejitted() : rt->runFunc(cl, thisVal, args, (u32)argc);
  if (__builtin_expect(!proto->noHoistObj, 1)) {
    const JSProto* curCaller = rt->callStack.empty() ? nullptr : rt->callStack.back().proto;
    if (proto->asyncQueued || (curCaller && curCaller != proto && curCaller->asyncQueued)) {
      if (rt->asyncJit.hasReady.load(std::memory_order_relaxed))
        rt->installAsyncJit();
    } else {
      u32 hb = ++proto->hoistBails;
      bool largeApp = (rt->protos.size() >= 480u);
      bool allowRetry = !largeApp || proto->hasLoops;
      if (__builtin_expect((hb == 4u && !proto->hoistRetried) || (allowRetry && hb >= 12u), 0)) {
        bool disableHoist = !allowRetry || (hb >= 12u);
        bool smallLoop = (proto->hasLoops && proto->code.size() <= 160u && rt->protos.size() < 480u);
        if (!smallLoop && rt->asyncJit.enabled && rt->isOwnAsyncJitFull()) {
          if (!disableHoist) {
            proto->hoistBails--;
          } else {
            proto->noHoistObj = true;
            rt->dropJitEntry(proto);
          }
        } else {
          if (disableHoist)
            proto->noHoistObj = true;
          else
            proto->hoistRetried = true;
          ++proto->jitProtoEpoch;
          bool useAsync = rt->asyncJit.enabled && (!smallLoop || largeApp);
          if (useAsync && largeApp && proto->jitEntry) {
            // Keep current jitEntry live while async replacement compiles (forceBit overwrites on install).
            proto->asyncQueued = 0;
            rt->jitCompileBatch(proto, UINT32_MAX, true, std::max<u8>(proto->jitTier, 2u), true, true);
          } else {
            rt->dropJitEntry(proto);
            rt->jitCompileBatch(proto, UINT32_MAX, useAsync, 2, true, useAsync);
          }
          if (allowRetry || disableHoist) {
            u32 maxCasc = largeApp ? 2u : 4u;
            u32 cascaded = 0;
            for (size_t ci = 0, cn = proto->batchCallers.size(); ci < cn; ci++) {
              JSProto* caller = proto->batchCallers[ci];
              if (caller && caller != proto && caller->jitEntry && !caller->asyncQueued &&
                  caller->icRecompiles < maxCasc && !rt->isOwnAsyncJitFull() &&
                  (!largeApp || (caller->code.size() <= 1536u && cascaded < 4u))) {
                if (rt->jitCompileBatch(caller, UINT32_MAX, true, std::max<u8>(caller->jitTier, 2u), true, true)) {
                  caller->icRecompiles++;
                  cascaded++;
                }
              }
            }
          }
          if (!useAsync && proto->jitEntry)
            return callRejitted();
        }
      }
    }
  }
  size_t savedTop = rt->vtop;
  size_t need = savedTop + 2 + proto->nlocals + 64;
  if (need > rt->vstack.size()) {
    const JSVal* base = rt->vstack.data();
    const bool inVstack = args && args >= base && args < base + rt->vstack.size();
    const ptrdiff_t off = inVstack ? (args - base) : 0;
    rt->vstack.resize(std::max(rt->vstack.size() * 2, need), JS_UNDEF);
    if (inVstack)
      args = rt->vstack.data() + off;
  }
  rt->vstack[savedTop] = fromPtr(TAG_FUNC, cl);
  rt->vstack[savedTop + 1] = thisVal;
  size_t locBase = savedTop + 2;
  for (u32 i = 0; i < proto->nlocals; i++)
    rt->vstack[locBase + i] = (i < proto->nparams && i < argc) ? args[i] : JS_UNDEF;
  rt->vtop = locBase + proto->nlocals;
  rt->callStack.emplace_back(proto);
  JSVal rv = rt->interpret<false>(cl, thisVal, args, (u32)argc, nullptr, nullptr, nullptr, locBase, rt->vtop, savedTop);
  if (!rt->callStack.empty())
    rt->callStack.pop_back();
  return rv;
}

// Compiled code calls this, then setjmp(), before its first try. The frame is in errTop while the code is in one
// With `region` it goes on in a loop that the interpreter began inside of this try, and replaces its frames
JSVal js_try_enter(JSRuntime* rt, ErrFrame* ef, JSProto* p, uintptr_t region) {
  ef->gen = nullptr;
  ef->jit = p;
  ef->jitRegion = (u32)region;
  for (u32 d = p->tryDepth((u32)region); d; d--) {
    for (OpenIter& oi : rt->openIters)
      if (oi.errFrame == rt->errTop)
        oi.errFrame = ef, oi.tryDepth = d;
    rt->errTop = rt->errTop->prev;
  }
  rt->fillErrFrame(*ef);
  if (region)
    rt->errTop = ef;
  return JS_UNDEF;
}

void JSRuntime::reconcileJitPatchSites(JitImage& img) {
  VmPatchIndex::reconcile(img, [&](Sym s) -> void* {
    const char* nm = S(s);
    if (!nm || nm[0] != 'j' || nm[1] != 's' || nm[2] != '_' || nm[3] != 'p' || (nm[4] != 'e' && nm[4] != 'f') || nm[5] != '_')
      return nullptr;
    u32 id = 0;
    for (const char* p = nm + 6; *p; p++) {
      if (*p < '0' || *p > '9')
        return nullptr;
      id = id * 10u + (u32)(*p - '0');
    }
    if (id >= protos.size())
      return nullptr;
    JSProto* tp = protos[id].get();
    if (!tp)
      return nullptr;
    if (nm[4] == 'e')
      return tp->jitEntry ? (void*)tp->jitEntry : (void*)&js_call_reenter;
    return (tp->jitFast && tp->jitFastFixed)
               ? tp->jitFast
               : (tp->nparams < countof(kJsCallReenterFixed) ? kJsCallReenterFixed[tp->nparams] : nullptr);
  });
}

void JSRuntime::dropDeadFunctions() {
  evalSeen.clear();
  if ((!gcStress && (!codeMade || codeMade * 2 < codeKept)) || jitAllHeld || compiling || jitUseLog.stamp || isOwnAsyncJitBusy() || asyncJit.hasReady.load())
    return;
  if (!++liveNo) {
    for (const auto& p : protos)
      if (p)
        p->liveStamp = 0;
    liveNo = 1;
  }
  std::vector<JSProto*> todo;
  const auto use = [&](const JSProto* p) {
    if (p && p->liveStamp != liveNo) {
      const_cast<JSProto*>(p)->liveStamp = liveNo;
      todo.push_back(const_cast<JSProto*>(p));
    }
  };
  std::unordered_set<const JitCode*> liveCode;
  const auto useCode = [&](const JitCode* c) {
    if (!liveCode.insert(c).second)
      return;
    for (const JSProto* p : c->uses)
      use(p);
    for (const JSProto* p : c->holds)
      use(p);
    for (const JSProto* p : c->from)
      use(p);
    for (const auto& m : c->made)
      use(m.first);
  };
  ClosureSlabPool::syncBump(clBumpStart, clBump);
  clPool.forEachChunk([&](const JSClosure* c, u32 n) {
    for (const JSClosure* e = c + n; c < e; c++)
      if ((c->flags & GC_LIVE) && (ClosureSlabPool::isMarkedBit(c) || (c->flags & GC_PIN)))
        use(c->proto);
  });
  for (const CallFrame& f : callStack)
    use(f.proto);
  use(throwPlace.proto);
  for (const JitCode* c : jitRunning)
    useCode(c);
  for (auto& e : evalCodes)
    if (std::exchange(e.second.used, false))
      use(e.second.code);
  for (const auto& p : protos)
    if (p && p->held)
      use(p.get());
  std::unordered_multimap<const JSProto*, const JitCode*> codeOf;
  for (const auto& c : jitCode)
    for (const auto& m : c->made)
      if (isCodeOf(*c, m))
        codeOf.emplace(m.first, c.get());
  while (!todo.empty()) {
    const JSProto* const p = todo.back();
    todo.pop_back();
    for (const JSProto* q : p->subProtos)
      use(q);
    use(p->plainCtor);
    use(p->plainOf);
    for (auto [it, end] = codeOf.equal_range(p); it != end; ++it)
      useCode(it->second);
  }

  const auto dead = [&](const JSProto* p) { return p->liveStamp != liveNo; };
  const auto dropFrom = [&](auto& list) {
    list.erase(std::remove_if(list.begin(), list.end(), [&](const auto& e) {
                 if constexpr (std::is_pointer_v<std::decay_t<decltype(e)>>)
                   return dead(e);
                 else
                   return dead(e.second);
               }),
               list.end());
  };
  const auto dropFromMap = [&](auto& map) {
    for (auto it = map.begin(); it != map.end();) {
      dropFrom(it->second);
      it = it->second.empty() ? map.erase(it) : std::next(it);
    }
  };
  for (auto* list : {&rootProtos, &minorDirtyProtos, &protosByAddr, &allProtoDeps, &arrProtoDeps, &customHasInstDeps, &noTaDeps})
    dropFrom(*list);
  for (auto it = evalCodes.begin(); it != evalCodes.end();)
    it = dead(it->second.code) || (it->second.from && dead(it->second.from)) ? evalCodes.erase(it) : std::next(it);
  gcColdProtos.clear();
  gcScopedProtos.clear();
  dropFromMap(shapeNumDeps), dropFromMap(shapeBoolDeps), dropFromMap(shapeObjDeps), dropFromMap(constObjDeps);
  for (auto* map : {&protoPropDeps, &shapeNumExtDeps, &objTargetProtoDeps, &shapeProtoDeps, &globalFoldDeps})
    dropFromMap(*map);
  for (auto* map : {&singleClosureDeps, &sharedConstUvDeps}) {
    for (auto it = map->begin(); it != map->end();)
      it = dead(it->first) ? map->erase(it) : std::next(it);
    dropFromMap(*map);
  }
  // Code that nothing enters any more stays where it is, and refers to nothing
  for (const auto& c : jitCode)
    if (!liveCode.count(c.get())) {
      c->uses = {};
      c->holds = {};
      c->made = {};
      c->from = {};
      c->packed = {};
      c->unpacked.reset();
    }
  codeKept = codeMade = 0;
  std::unordered_set<const void*> sources;
  for (const auto& p : protos)
    if (p && !dead(p.get()))
      dropFrom(p->batchCallers);
  for (auto& p : protos)
    if (p && dead(p.get())) {
      p.reset();
    } else if (p) {
      codeKept += sizeof(JSProto) + p->code.capacity() * sizeof(BcInst);
      if (p->sourceBuf && sources.insert(p->sourceBuf.get()).second)
        codeKept += p->sourceBuf->size();
    }
  if (deadGlobals.empty())
    return;
  std::unordered_set<u32> scopes;
  for (const auto& p : protos)
    if (p)
      scopes.insert(p->scope);
  for (auto it = deadGlobals.begin(); it != deadGlobals.end();) {
    if (scopes.count(it->first)) {
      ++it;
      continue;
    }
    for (const u32 gid : it->second) {
      globalFoldDeps.erase(gid);
      globalNames[gid] = {};
      freeGlobals.push_back(gid);
    }
    it = deadGlobals.erase(it);
  }
}

void JSRuntime::invalidateProtos(const std::vector<JSProto*>& roots) {
  if (roots.empty())
    return;
  std::vector<JSProto*> wl;
  std::unordered_set<JSProto*> seen;
  wl.reserve(roots.size() * 2);
  for (JSProto* p : roots)
    if (p && seen.insert(p).second)
      wl.push_back(p);
  for (size_t i = 0; i < wl.size(); i++) {
    JSProto* p = wl[i];
    for (JSProto* caller : p->batchCallers)
      if (caller && seen.insert(caller).second)
        wl.push_back(caller);
  }
  scopedInvalEvents++;
  scopedInvalProtos += wl.size();
  for (JSProto* p : wl) {
    dropJitCode(p);
    p->jitNoProtoMut = false;
    p->jitNoShapeMut = false;
    p->jitTier3Tried = false;
    p->icRecompiles = 0;
    p->icMisses = 0;
    p->tier1Hits = 0;
    for (auto& pic : p->propICs)
      pic.icFlags = (u8)((pic.icFlags & ~3u) | (pic.mega ? 0u : 1u));
    for (auto& cic : p->callICs)
      cic.icFlags = (u8)((cic.icFlags & ~3u) | (cic.mega ? 0u : 1u));
  }
}

void JSRuntime::invalidateProtoPropWatched(u32 pid) {
  std::vector<JSProto*> victims;
  if (auto it = protoPropDeps.find(pid); it != protoPropDeps.end()) {
    victims = std::move(it->second);
    protoPropDeps.erase(it);
    u32 st = pid & (PROTO_PROP_EPOCHS - 1u);
    if (protoPropBucketCnt[st] > 0 && protoPropBucketCnt[st] < UINT16_MAX) {
      protoPropBucketCnt[st]--;
    } else if (protoPropBucketCnt[st] == UINT16_MAX) {
      u32 cnt = 0;
      for (const auto& kv : protoPropDeps)
        if ((kv.first & (PROTO_PROP_EPOCHS - 1u)) == st)
          cnt++;
      protoPropBucketCnt[st] = (u16)std::min<u32>(cnt, UINT16_MAX);
    }
  }
  if (!allProtoDeps.empty()) {
    for (JSProto* p : allProtoDeps)
      addDepProto(victims, p);
    allProtoDeps.clear();
  }
  if (protoPropDeps.empty() && allProtoDeps.empty() && arrProtoDeps.empty())
    anyProtoWatched = false;
  if (!victims.empty()) {
    shapeGuardEpoch++;
    invalidateProtos(victims);
  }
}

void JSRuntime::invalidateProtoWatched() {
  std::fill(std::begin(protoPropBucketCnt), std::end(protoPropBucketCnt), (u16)0);
  std::vector<JSProto*> victims;
  for (auto& kv : protoPropDeps)
    for (JSProto* p : kv.second)
      addDepProto(victims, p);
  protoPropDeps.clear();
  for (JSProto* p : allProtoDeps)
    addDepProto(victims, p);
  allProtoDeps.clear();
  for (JSProto* p : arrProtoDeps)
    addDepProto(victims, p);
  arrProtoDeps.clear();
  anyProtoWatched = false;
  if (!victims.empty()) {
    shapeGuardEpoch++;
    invalidateProtos(victims);
  }
}

JSVal StackMover::val(JSVal v) {
  if (!isTag(v, TAG_FUNC) || !(asPtr<JSClosure>(v)->flags & CL_STACK))
    return v;
  const JSClosure* src = asPtr<JSClosure>(v);
  if (void* p = find(src))
    return fromPtr(TAG_FUNC, static_cast<JSClosure*>(p));
  JSClosure* dst = rt->newClosure(src->proto, src->native, src->nupvals);
  moved.emplace_back(src, dst);
  dst->superCtor = src->superCtor;
  dst->superProto = src->superProto;
  dst->homeObj = src->homeObj;
  for (u32 i = 0; i < src->nupvals; i++)
    dst->upvals[i] = cell(src->upvals[i]);
  return fromPtr(TAG_FUNC, dst);
}

// Makes the functions new that enter this code
void JSRuntime::replaceOldCode(JitCode& c) {
  for (size_t i = 0; i < c.made.size(); i++) {
    const auto made = c.made[i];
    JSProto* const p = made.first;
    if (!isCodeOf(c, made) || p->asyncQueued)
      continue;
    if (p->osr)
      dropJitLoops(p);
    const bool onThread = asyncJit.enabled;
    if (p->jitEntry && isCodeOf(c, made) && !(onThread && isOwnAsyncJitFull()))
      jitCompileBatch(p, UINT32_MAX, onThread, std::max<u8>(p->jitTier, 2u), true, onThread);
  }
}

// Code was left at pc by an index outside of a typed array. False if that code was made before this was known, else new
// code has to be made: where it is one read or write, the others of the function keep what they assume
static bool markOutOfBounds(JSRuntime* rt, JSProto* proto, u32 pc, uintptr_t codeAddress) {
  if (proto->sawTaOob)
    return false;
  if (JitCode* const from = rt->codeOfAddress(codeAddress); from && from->no < proto->correctedNo)
    return false;
  const BcInst* const at = pc < proto->code.size() ? &proto->code[pc] : nullptr;
  ElemIC* const ic = at && (at->op == BcOp::GetElem || at->op == BcOp::SetElem) && at->imm < proto->elemICs.size() ? &proto->elemICs[at->imm] : nullptr;
  if (ic && !(ic->sawOob && ic->madeForOob))
    ic->sawOob = ic->madeForOob = true;
  else
    proto->sawTaOob = true;
  proto->correctedNo = ++rt->jitNo;
  return true;
}

JSVal js_bailout(JSRuntime* rt, JSClosure* cl, JSVal thisVal, u64 pcAndCounts, const JSVal* buf) {
  const uintptr_t codeAddress = (uintptr_t)__builtin_return_address(0);
  rt->slowCallEpoch++;
  JSProto* proto = cl->proto;
  bool isGlobSpecDeopt = ((pcAndCounts >> 63) & 1u) != 0;
  bool isIcDeopt = ((pcAndCounts >> 62) & 1u) != 0;
  bool isTaOobDeopt = ((pcAndCounts >> 61) & 1u) != 0;
  if (isGlobSpecDeopt) {
    u32 rpc = (u32)(pcAndCounts & 0xffffffffu);
    if (rpc < proto->code.size() && proto->code[rpc].op == BcOp::LoadGlobal && proto->code[rpc].imm < rt->globalSpecFail.size()) {
      u32 gid = proto->code[rpc].imm;
      JSVal curV = rt->globals[gid];
      rt->globalSpecFail[gid] |= (!isNum(curV) ? 3u : (!isInt32Val(curV) ? 1u : 3u));
    }
    if (rt->restoreBaselineOrDrop(proto) && rt->asyncJit.enabled && !rt->isOwnAsyncJitFull())
      rt->jitCompileBatch(proto, UINT32_MAX, true, 2u, true, true);
    rt->dropJitLoops(proto);
  } else if (isTaOobDeopt && markOutOfBounds(rt, proto, (u32)(pcAndCounts & 0xffffffffu), codeAddress)) {
    if (rt->restoreBaselineOrDrop(proto) && rt->asyncJit.enabled && !rt->isOwnAsyncJitFull())
      rt->jitCompileBatch(proto, UINT32_MAX, true, 2u, true, true);
    rt->dropJitLoops(proto);
  } else if (!isIcDeopt && !isTaOobDeopt && !isGlobSpecDeopt && !proto->noHoistObj) {
    proto->noHoistObj = true;
    if (rt->restoreBaselineOrDrop(proto) && rt->asyncJit.enabled && !rt->isOwnAsyncJitFull())
      rt->jitCompileBatch(proto, UINT32_MAX, true, 2u, true, true);
  }
  // The rest runs in the interpreter, a loop until there is code for what it meets now. Each exit from that is one more
  // frame here, so the next code is made after twice as many rounds, see osrEntryAt()
  if (JSProto::OsrState* const os = proto->osr.get(); os && !(os->osrEntries.empty() && os->osrTried.empty())) {
    os->osrEntries.clear();
    os->osrTried.clear();
    os->backedgeHits.clear();
    os->exits++;
  }
  u32 resumePc = (u32)(pcAndCounts & 0xffffffffu);
  u32 nloc = (u32)((pcAndCounts >> 32) & 0xffffu);
  u32 nstk = (u32)((pcAndCounts >> 48) & 0x1fffu);
  size_t savedTop = rt->vtop;
  size_t need = savedTop + 2 + nloc + nstk + 64;
  if (need > rt->vstack.size())
    rt->vstack.resize(std::max(rt->vstack.size() * 2, need), JS_UNDEF);
  rt->vstack[savedTop] = fromPtr(TAG_FUNC, cl);
  rt->vstack[savedTop + 1] = thisVal;
  size_t locBase = savedTop + 2;
  if (nloc)
    memcpy(rt->vstack.data() + locBase, buf, nloc * sizeof(JSVal));
  size_t stBase = locBase + nloc;
  if (nstk)
    memcpy(rt->vstack.data() + stBase, buf + nloc, nstk * sizeof(JSVal));
  rt->vtop = stBase + nstk;
  StackMover mover{rt, {}};
  for (size_t i = locBase; i < rt->vtop; i++) {
    const JSVal v = rt->vstack[i];
    if (isTag(v, TAG_UPVAL) && (asPtr<Upval>(v)->flags & UV_STACK))
      rt->vstack[i] = fromPtr(TAG_UPVAL, mover.cell(asPtr<Upval>(v)));
    else if (isTag(v, TAG_UPVAL) || isTag(v, TAG_FUNC))
      rt->vstack[i] = isTag(v, TAG_FUNC) ? mover.val(v) : fromPtr(TAG_UPVAL, mover.captured(asPtr<Upval>(v)));
  }
  rt->callStack.emplace_back(proto);
  // A cache that knows the place of a name in a table: when that alone has changed the code is still right
  PropIC* const tableIC = isIcDeopt ? tableCacheAt(proto, resumePc) : nullptr;
  const u32 tableIdx = tableIC ? tableIC->dictIdx : 0;
  JSVal rv = rt->interpret<false>(cl, thisVal, nullptr, 0, nullptr, nullptr, nullptr, locBase, stBase, savedTop, resumePc);
  if (!rt->callStack.empty())
    rt->callStack.pop_back();
  if (tableIC && tableIC->moved < 32 && tableIC->dictIdx != tableIdx && ++tableIC->moved)
    return rv;
  if (isIcDeopt) {
    // Code from before the last correction, as inlined in a caller, tells nothing about that correction
    if (JitCode* const from = rt->codeOfAddress(codeAddress); from && from->no < proto->correctedNo) {
      if (rt->stats)
        fprintf(stderr, "  [jit] %-20s left at %u by old code\n", proto->name.c_str(), resumePc);
      rt->replaceOldCode(*from);
      return rv;
    }
    // Nor does this count while new code is on its way: the next exit would look like one that had been corrected
    if (proto->asyncQueued) {
      if (rt->jitCodeReady())
        rt->installAsyncJit();
      return rv;
    }
    bool siteMarked = false;
    bool samePc = (proto->lastDeoptPc == resumePc);
    if (rt->stats)
      fprintf(stderr, "  [jit] %-20s left at %u, op %d%s, in %s\n", proto->name.c_str(), resumePc, resumePc < proto->code.size() ? (int)proto->code[resumePc].op : -1,
              samePc ? " as the last time" : "", rt->callStack.empty() ? "" : rt->callStack.back().proto->name.c_str());
    proto->lastDeoptPc = resumePc;
    if (resumePc < proto->code.size()) {
      bool largeApp = (rt->protos.size() >= 600u && (!proto->hasLoops || proto->code.size() > 200u));
      const BcInst& bi = proto->code[resumePc];
      if (tableIC) {
        tableIC->icFlags |= IC_NO_DEOPT | IC_SAW_DEOPT;
        siteMarked = true;
      } else if ((bi.op == BcOp::GetProp || bi.op == BcOp::SetProp) && bi.imm < proto->propICs.size()) {
        PropIC& pic = proto->propICs[bi.imm];
        if (largeApp || pic.mega || pic.count >= 4u) {
          bool toNoDeopt = (pic.icFlags & IC_SAW_DEOPT) != 0 || samePc || pic.mega || pic.count >= 4u;
          pic.icFlags |= toNoDeopt ? (IC_NO_DEOPT | IC_SAW_DEOPT) : IC_SAW_DEOPT;
          siteMarked = toNoDeopt;
        }
      } else if ((bi.op == BcOp::GetElem || bi.op == BcOp::SetElem) && bi.imm < proto->elemICs.size()) {
        ElemIC& eic = proto->elemICs[bi.imm];
        if (largeApp || eic.kind == IC_MEGA) {
          if (eic.sawDeopt || samePc || eic.kind == IC_MEGA) {
            eic.noDeopt = true;
            eic.sawDeopt = true;
            siteMarked = true;
          } else {
            eic.sawDeopt = true;
          }
        }
      } else if ((bi.op == BcOp::CallVal || bi.op == BcOp::CallMethod || bi.op == BcOp::Construct) && bi.imm < proto->callICs.size()) {
        CallIC& cic = proto->callICs[bi.imm];
        if (largeApp || cic.mega || cic.count >= 4u) {
          bool toNoDeopt = (cic.icFlags & IC_SAW_DEOPT) != 0 || samePc || cic.mega || cic.count >= 4u;
          cic.icFlags |= toNoDeopt ? (IC_NO_DEOPT | IC_SAW_DEOPT) : IC_SAW_DEOPT;
          siteMarked = toNoDeopt;
        }
      }
    }
    if (proto->asyncQueued) {
      if (rt->jitCodeReady())
        rt->installAsyncJit();
    } else {
      proto->correctedNo = ++rt->jitNo;
      u32 dc = (proto->deoptCount < 255u) ? ++proto->deoptCount : 255u;
      proto->deoptState.recordDeopt(resumePc);
      bool hadEntry = (proto->jitEntry != nullptr);
      bool largeApp = (rt->protos.size() >= 600u);
      u32 maxDc = (proto->hasLoops && proto->code.size() <= 200u)
                      ? 6u
                      : (largeApp ? (proto->hasLoops ? (proto->code.size() >= 250u ? 4u : 3u) : 2u)
                                  : (rt->protos.size() >= 480u ? 2u : 6u));
      bool forceGlobalNoSpec = (samePc && !siteMarked) || (dc >= maxDc && (!siteMarked || dc >= maxDc + 1u));
      if (forceGlobalNoSpec && !proto->noSpecDeopt) {
        proto->noSpecDeopt = true;
        ++proto->jitProtoEpoch;
        rt->dropJitLoops(proto);
      }
      bool retryNoHoist = (dc == maxDc + 1u && proto->noSpecDeopt && !proto->noHoistObj);
      if (retryNoHoist) {
        proto->noHoistObj = true;
        ++proto->jitProtoEpoch;
      }
      if (dc <= maxDc || retryNoHoist || (forceGlobalNoSpec && dc <= maxDc + 1u)) {
        bool syncSmall = (proto->hasLoops && proto->code.size() <= 160u && dc <= 2u && rt->protos.size() < 480u &&
                          rt->jitCompiles < 48u && (!rt->asyncJit.enabled || rt->jitCompileMs < 10.0));
        if (!syncSmall && rt->asyncJit.enabled && rt->isOwnAsyncJitFull()) {
          if (proto->deoptCount > 0)
            proto->deoptCount--;
        } else if (!proto->jitEntry || !rt->jitCompileBatch(proto, UINT32_MAX, !syncSmall, std::max<u8>(proto->jitTier, 2u), true, !syncSmall)) {
          proto->noSpecDeopt = true;
          rt->restoreBaselineOrDrop(proto);
          rt->dropJitLoops(proto);
          // Suppress immediate caller-batch recompile storms on the first miss (hysteresis via VmDeoptState).
          if (!hadEntry && proto->deoptState.shouldCascadeCallers(2u, 2u)) {
            proto->deoptState.noteCascade();
            u32 cascaded = 0;
            for (size_t ci = 0, cn = proto->batchCallers.size(); ci < cn; ci++) {
              JSProto* caller = proto->batchCallers[ci];
              if (!caller || caller == proto)
                continue;
              if (caller->jitEntry && !caller->asyncQueued && (!largeApp || (caller->icRecompiles < 2 && caller->code.size() <= 1536u && cascaded < 4u))) {
                if (rt->jitCompileBatch(caller, UINT32_MAX, true, std::max<u8>(caller->jitTier, 2u), true, true)) {
                  if (largeApp)
                    caller->icRecompiles++;
                  cascaded++;
                }
              } else if (!caller->jitEntry) {
                rt->dropJitLoops(caller);
              }
            }
          }
        }
      }
      if ((dc == maxDc || (!hadEntry && dc == 2u)) && proto->deoptState.shouldCascadeCallers(2u, 2u)) {
        proto->deoptState.noteCascade();
        u32 maxCasc = (rt->protos.size() >= 480u) ? 2u : 4u;
        u32 maxCascCnt = largeApp ? 2u : 4u;
        u32 cascaded = 0;
        for (size_t ci = 0, cn = proto->batchCallers.size(); ci < cn; ci++) {
          JSProto* caller = proto->batchCallers[ci];
          if (caller && caller != proto)
            rt->dropJitLoops(caller);
          if (caller && caller != proto && caller->jitEntry && !caller->asyncQueued &&
              caller->icRecompiles < maxCasc && !rt->isOwnAsyncJitFull() &&
              (!largeApp || (caller->code.size() <= 1536u && cascaded < maxCascCnt))) {
            if (rt->jitCompileBatch(caller, UINT32_MAX, true, std::max<u8>(caller->jitTier, 2u), true, true)) {
              caller->icRecompiles++;
              cascaded++;
            }
          }
        }
      } else if (dc == 16u) {
        proto->noSpecDeopt = true;
        proto->noHoistObj = true;
        rt->restoreBaselineOrDrop(proto);
        rt->dropJitLoops(proto);
        u32 cascaded = 0;
        for (size_t ci = 0, cn = proto->batchCallers.size(); ci < cn; ci++) {
          JSProto* caller = proto->batchCallers[ci];
          if (caller && caller != proto) {
            rt->dropJitLoops(caller);
            if (caller->jitEntry && !caller->asyncQueued && rt->asyncJit.enabled && !rt->isOwnAsyncJitFull() &&
                (!largeApp || (caller->icRecompiles < 2 && caller->code.size() <= 1536u && cascaded < 4u))) {
              if (rt->jitCompileBatch(caller, UINT32_MAX, true, std::max<u8>(caller->jitTier, 2u), true, true)) {
                if (largeApp)
                  caller->icRecompiles++;
                cascaded++;
              }
            } else if (!rt->restoreBaselineOrDrop(caller)) {
              rt->dropJitCode(caller);
            }
          }
        }
      }
    }
  }
  return rv;
}

JSVal js_str_le32_slow(JSRuntime* rt, JSVal sVal, JSVal pVal, uintptr_t isBE) {
  JSVal roots[2] = {sVal, pVal};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  double pd = toNumber(pVal);
  int32_t acc = 0;
  for (int k = 0; k < 4; k++) {
    JSVal meth = rt->getProp(roots[0], rt->propCharCodeAt);
    JSVal arg = fromNum(pd + (double)k);
    JSVal r = rt->call(meth, roots[0], &arg, 1);
    double d = toNumber(r);
    int32_t b = (std::isnan(d) || std::isinf(d)) ? 0 : (int32_t)(int64_t)d;
    int sh = isBE ? (24 - k * 8) : (k * 8);
    acc |= (int32_t)((uint32_t)b << sh);
  }
  rt->gcTop = gf.prev;
  return fromNum((double)acc);
}

JSVal js_u8_le32_slow(JSRuntime* rt, JSVal uVal, JSVal pVal, uintptr_t isBE) {
  JSVal roots[2] = {uVal, pVal};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  double pd = toNumber(pVal);
  int32_t acc = 0;
  for (int k = 0; k < 4; k++) {
    JSVal r = rt->getElem(roots[0], fromNum(pd + (double)k));
    double d = toNumber(r);
    int32_t b = (std::isnan(d) || std::isinf(d)) ? 0 : (int32_t)(int64_t)d;
    int sh = isBE ? (24 - k * 8) : (k * 8);
    acc |= (int32_t)((uint32_t)b << sh);
  }
  rt->gcTop = gf.prev;
  return fromNum((double)acc);
}

JSVal js_new_obj(JSRuntime* rt, JSProto* pr, uintptr_t lit, JSVal* vals) {
  const auto& props = pr->objLits[(size_t)lit];
  GcFrame gf{rt->gcTop, vals, props.size()};
  rt->gcTop = &gf;
  rt->maybeGC();
  if (props.size() >= DICT_THRESHOLD) {
    JSObject* o = rt->newObject(rt->dictShapeId, rt->objProto);
    o->flags |= OBJ_DICT;
    ObjSlabPool::markSlow(o);
    JSDict* d = new JSDict();
    o->slots = reinterpret_cast<JSVal*>(d);
    o->cap = 0;
    for (size_t i = 0; i < props.size(); i++) {
      if (isHeapVal(vals[i]))
        o->flags |= OBJ_HAS_HEAP;
      d->set(props[i], vals[i]);
    }
    rt->gcTop = gf.prev;
    return fromPtr(TAG_OBJ, o);
  }
  if (pr->objLitShapes.size() <= (size_t)lit)
    pr->objLitShapes.resize((size_t)lit + 1, IC_UNINIT);
  u32 sid = pr->objLitShapes[(size_t)lit];
  if (sid == IC_UNINIT) {
    sid = 0;
    for (u32 pid : props)
      sid = rt->transitionShape(sid, pid);
    pr->objLitShapes[(size_t)lit] = sid;
  }
  JSObject* o = rt->newObject(sid, rt->objProto);
  for (size_t i = 0; i < props.size(); i++) {
    o->slots[i] = vals[i];
    if (isHeapVal(vals[i]))
      o->flags |= OBJ_HAS_HEAP;
    rt->noteShapeWrite(sid, (u32)i, vals[i], true);
  }
  rt->gcTop = gf.prev;
  return fromPtr(TAG_OBJ, o);
}

JSVal js_new_arr(JSRuntime* rt, uintptr_t n, JSVal* vals) {
  GcFrame gf{rt->gcTop, vals, n};
  rt->gcTop = &gf;
  rt->maybeGC();
  u32 fl = 0;
  for (uint64_t i = 0; i < n; i++)
    fl |= arrValFlags(vals[i]);
  JSArray* a = rt->newArray((u32)n, (fl & ARR_HAS_HEAP) != 0);
  a->flags |= fl;
  for (uint64_t i = 0; i < n; i++)
    a->data[i] = vals[i];
  rt->gcTop = gf.prev;
  return fromPtr(TAG_ARR, a);
}

JSVal js_closure(JSRuntime* rt, JSClosure* curCl, JSProto* sub, JSVal* locals) {
  JSVal roots[2] = {curCl ? fromPtr(TAG_FUNC, curCl) : JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  rt->maybeGC();
  const u32 nup = (u32)sub->upvalDescs.size();
  const bool large = nup > CL_INLINE_UPVALS;
  JSClosure* cl = rt->newClosure(sub, nullptr, large ? 0 : nup);
  roots[1] = fromPtr(TAG_FUNC, cl);
  // The sibling is there as long as nothing was collected
  JSClosure* const sibling = large && sub->lastMaker == curCl && sub->lastMadeAt == rt->gcRuns ? sub->lastClosure : nullptr;
  if (large) {
    cl->upvals = sibling ? SharedUpvals::share(sibling->upvals) : rt->allocUpvals(nup);
    cl->nupvals = nup;
    ClosureSlabPool::markDirty(cl);
  }
  bool allOuter = large && !sibling && !(curCl->flags & (CL_STACK | CL_STACK_HO));
  StackMover mover{rt, {}};
  for (size_t i = 0; i < (sibling ? 0 : nup); i++) {
    const UpvalDesc& d = sub->upvalDescs[i];
    if (d.inLocal) {
      allOuter = false;
      if (!isTag(locals[d.idx], TAG_UPVAL))
        locals[d.idx] = fromPtr(TAG_UPVAL, rt->newUpval(JS_TDZ));
      cl->upvals[i] = mover.captured(asPtr<Upval>(locals[d.idx]));
    } else {
      if (!curCl->upvals[d.idx]) {
        curCl->upvals[d.idx] = rt->newUpval(JS_TDZ);
        JSRuntime::wbClosure(curCl);
      }
      cl->upvals[i] = mover.captured(curCl->upvals[d.idx]);
      allOuter &= cl->upvals[i] == curCl->upvals[d.idx];
    }
  }
  if (allOuter) {
    sub->lastClosure = cl;
    sub->lastMaker = curCl;
    sub->lastMadeAt = rt->gcRuns;
  }
  if (sub->isArrow) {
    cl->superCtor = curCl->superCtor;
    cl->superProto = curCl->superProto;
    cl->homeObj = curCl->homeObj;
  }
  if (!sibling)
    rt->noteClosureUpvals(sub, cl);
  rt->gcTop = gf.prev;
  return roots[1];
}

JSVal js_materialize_cl(JSRuntime* rt, JSVal v) {
  if (!isTag(v, TAG_FUNC))
    return v;
  JSClosure* src = asPtr<JSClosure>(v);
  if (!(src->flags & CL_STACK_HO))
    return v;
  JSVal roots[2] = {v, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  rt->maybeGC();
  roots[1] = StackMover{rt, {}}.val(v);
  rt->gcTop = gf.prev;
  return roots[1];
}

JSVal js_set_class_proto(JSRuntime* rt, JSVal ctorV, JSVal baseV) {
  JSVal r[3] = {ctorV, baseV, JS_UNDEF};
  GcFrame gf{rt->gcTop, r, 3};
  rt->gcTop = &gf;
  if (baseV != JS_NULL && baseV != JS_HOLE && !isConstructorVal(rt, baseV)) {
    rt->gcTop = gf.prev;
    rt->throwTypeError("Class extends value " + briefText(rt, baseV) + " is not a constructor or null");
  }
  JSClosure* ctor = asPtr<JSClosure>(ctorV);
  JSObject* baseProto = rt->objProto;
  JSVal baseProtoExotic = JS_UNDEF;
  JSObject* baseCtorProps = rt->fnProto;
  JSVal baseCtorExotic = JS_UNDEF;
  if (baseV == JS_NULL) {
    baseProto = nullptr;
  } else if (isTag(baseV, TAG_FUNC)) {
    JSClosure* bc = asPtr<JSClosure>(baseV);
    ctor->superCtor = baseV;
    JSVal bp = rt->getProp(baseV, rt->propPrototype);
    r[2] = bp;
    if (!bc->props) {
      bc->props = rt->newObject(0, rt->funcProtoFor(bc));
      JSRuntime::wbClosure(bc);
    }
    baseCtorProps = bc->props;
    if (bp == JS_NULL) {
      baseProto = nullptr;
    } else if (isTag(bp, TAG_OBJ) && !(asPtr<JSObject>(bp)->flags & OBJ_PROXY)) {
      baseProto = asPtr<JSObject>(bp);
    } else if (isObjectLike(bp)) {
      baseProto = nullptr;
      baseProtoExotic = bp;
    } else {
      rt->gcTop = gf.prev;
      rt->throwTypeError("Class extends value does not have valid prototype property " + briefText(rt, bp));
    }
    ctor->superProto = baseProto;
  } else if (isTag(baseV, TAG_OBJ) && (asPtr<JSObject>(baseV)->flags & OBJ_PROXY) && JSRuntime::isCallableTarget(baseV)) {
    ctor->superCtor = baseV;
    baseCtorExotic = baseV;
    JSVal bp = rt->getProp(baseV, rt->propPrototype);
    r[2] = bp;
    if (bp == JS_NULL) {
      baseProto = nullptr;
    } else if (isTag(bp, TAG_OBJ) && !(asPtr<JSObject>(bp)->flags & OBJ_PROXY)) {
      baseProto = asPtr<JSObject>(bp);
    } else if (isObjectLike(bp)) {
      baseProto = nullptr;
      baseProtoExotic = bp;
    } else {
      rt->gcTop = gf.prev;
      rt->throwTypeError("Class extends value does not have valid prototype property " + briefText(rt, bp));
    }
    ctor->superProto = baseProto;
  }
  JSObject* protoObj = nullptr;
  if (baseProtoExotic != JS_UNDEF) {
    rt->markProtoValChain(baseProtoExotic);
    protoObj = rt->newObject(0, nullptr);
    protoObj->proto = nullptr;
    rt->setObjSlowFlags(protoObj, OBJ_PROTO | OBJ_EXOTIC_PROTO);
    ObjSlabPool::markSlow(protoObj);
    rt->setExoticProto(protoObj, baseProtoExotic);
    rt->bumpProtoEpochAll();
  } else {
    if (baseProto)
      rt->markProtoChain(baseProto);
    protoObj = rt->newObject(0, baseProto);
    protoObj->proto = baseProto;
    protoObj->flags |= OBJ_NEW_PROTO;
  }
  {
    JSObject* savedP = protoObj->proto;
    u32 savedEx = protoObj->flags & OBJ_EXOTIC_PROTO;
    protoObj->proto = nullptr;
    protoObj->flags &= ~OBJ_EXOTIC_PROTO;
    rt->setObjProp(protoObj, rt->propConstructor, ctorV);
    protoObj->proto = savedP;
    rt->setObjSlowFlags(protoObj, savedEx | OBJ_HAS_META);
    ObjSlabPool::markSlow(protoObj);
    rt->propMeta[protoObj][rt->propConstructor] = PropMeta{true, false, true};
  }
  if (!ctor->props)
    ctor->props = rt->newObject(0, nullptr);
  else
    ctor->props->proto = nullptr;
  rt->setObjProp(ctor->props, rt->propPrototype, fromPtr(TAG_OBJ, protoObj));
  ctor->props->proto = baseCtorExotic != JS_UNDEF ? nullptr : baseCtorProps;
  rt->setObjSlowFlags(ctor->props, OBJ_HAS_META);
  ObjSlabPool::markSlow(ctor->props);
  rt->propMeta[ctor->props][rt->propPrototype] = PropMeta{false, false, false};
  ctor->homeObj = fromPtr(TAG_OBJ, protoObj);
  JSRuntime::wbObj(ctor->props);
  JSRuntime::wbClosure(ctor);
  if (ctor->props->flags & OBJ_PROTO)
    rt->bumpProtoEpochAll();
  if (baseCtorExotic != JS_UNDEF) {
    rt->setObjSlowFlags(ctor->props, OBJ_EXOTIC_PROTO);
    ObjSlabPool::markSlow(ctor->props);
    rt->setExoticProto(ctor->props, baseCtorExotic);
    rt->markProtoValChain(baseCtorExotic);
    rt->bumpProtoEpochAll();
  }
  rt->gcTop = gf.prev;
  return fromPtr(TAG_OBJ, protoObj);
}

JSObject* resolveSuperProto(JSRuntime* rt, JSClosure* cl) {
  if (isTag(cl->homeObj, TAG_OBJ))
    return asPtr<JSObject>(cl->homeObj)->proto;
  if (isTag(cl->homeObj, TAG_FUNC)) {
    JSClosure* hc = asPtr<JSClosure>(cl->homeObj);
    if (isTag(hc->superCtor, TAG_FUNC)) {
      JSClosure* bc = asPtr<JSClosure>(hc->superCtor);
      if (!bc->props) {
        bc->props = rt->newObject(0, rt->funcProtoFor(bc));
        JSRuntime::wbClosure(bc);
      }
      return bc->props;
    }
    return rt->fnProto;
  }
  return cl->superProto;
}

[[gnu::noinline, gnu::cold]] JSVal makeSuperRef(JSRuntime* rt, JSObject* proto, JSVal thisVal) {
  JSVal roots[2] = {proto ? fromPtr(TAG_OBJ, proto) : JS_NULL, thisVal};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  JSObject* p = rt->newObject(rt->proxyShapeId, nullptr);
  p->flags |= OBJ_PROXY;
  attachNative<JSProxy, NK_PROXY>(p, JSProxy{roots[0], roots[1], false, false, true});
  rt->gcTop = gf.prev;
  return fromPtr(TAG_OBJ, p);
}

JSVal natThrowTypeError(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (isTag(th, TAG_FUNC)) {
    JSClosure* cl = asPtr<JSClosure>(th);
    if (cl->proto && !cl->proto->isStrict && !cl->proto->isArrow && !cl->proto->isMethod &&
        !cl->proto->isGen && !cl->proto->isAsync && !cl->proto->isCtor)
      return JS_NULL;
  }
  rt->throwTypeError("'caller', 'callee', and 'arguments' properties may not be accessed on strict mode functions or the arguments objects for calls to them");
}

// What was known about the values in its slots and about its prototype is lost
[[gnu::noinline, gnu::cold]] Shape& ShapeTable::revive(u32 sid) const {
  ShapeTable& t = rt->shapes;
  const Origin f = from[sid];
  Shape s;
  if (f.parent < at.size()) {
    s = t[f.parent];
    s.trans.clear();
  }
  s.id = sid;
  const bool trans = f.parent < at.size() && f.key != CLONE, acc = f.key == ACC_ANY || (f.key & ACC);
  if (f.key == CLONE || acc)
    s.hasSlowSet = true;
  if (trans && acc) {
    s.hasAcc = true;
    if (const u32 pid = f.key & ~ACC; f.key != ACC_ANY && s.propSlot.erase(pid)) {
      s.propOrder.erase(std::remove(s.propOrder.begin(), s.propOrder.end(), pid), s.propOrder.end());
      s.hidden.erase(std::remove_if(s.hidden.begin(), s.hidden.end(), [&](u32 e) { return (e & ~Shape::KEEP) == pid; }), s.hidden.end());
    }
  } else if (trans && (f.key & HID)) {
    s.hidden.push_back(f.key & ~HID);
  } else if (trans) {
    u32 idx = 0;
    s.hasToJSON |= f.key == rt->propToJSON;
    s.hasIdxKey |= rt->isArrayIndexPid(f.key, idx);
    s.propSlot.set(f.key, s.nslots++);
    s.propOrder.push_back(f.key);
  }
  s.slowSetClone = s.hasSlowSet ? sid : 0;
  s.multiProto = s.sawTrans = true;
  s.uniqueProto = nullptr;
  s.nonNumMask = s.nonBoolMask = rt->shapeNonNum[sid] = ~0ULL;
  s.nonNumExt.assign(s.nslots > 64 ? (s.nslots - 1) >> 6 : 0, ~0ULL);
  s.slotObjShape.clear();
  s.numSlotWatchedMask = s.hoistNumWatchedMask = s.boolSlotWatchedMask = s.objSlotWatchedMask = s.objSlotMonoMask = 0;
  s.hoistedWatched = s.numExtWatched = s.objSlotTargetWatched = false;
  s.plainToPrimEpoch = 0;
  s.monoObjWrites = 0;
  if (trans && t[f.parent].trans.find(f.key) == SmallU32Map::EMPTY)
    t[f.parent].trans.set(f.key, sid);
  t.live++;
  return *(t.at[sid] = std::make_unique<Shape>(std::move(s)));
}

// The shape that all arguments objects of this length have; a strict one has no slot for the accessor `callee`
[[gnu::noinline, gnu::cold]] u32 makeArgsShape(JSRuntime* rt, u32 argc, bool strict) {
  auto& tbl = rt->argsShapes[strict];
  if (argc >= tbl.size())
    tbl.resize(argc + 1, 0);
  Shape s = rt->shapes[rt->slowSetShapeFor(0)];
  s.slowSetClone = (u32)rt->shapes.size();
  s.trans.clear();
  s.hasIdxKey = argc > 0;
  s.hasAcc = strict;
  auto add = [&](u32 pid) {
    s.propSlot.set(pid, s.nslots++);
    s.propOrder.push_back(pid);
  };
  for (u32 i = 0; i < argc; i++)
    add(i < countof(rt->idxPids) ? rt->idxPids[i] : rt->propKeyId(fromNum((double)i)));
  add(rt->propLength);
  if (!strict)
    add(rt->propCallee);
  add(rt->propSymIterator);
  s.nonNumMask = ~0ULL;
  s.nonBoolMask = ~0ULL;
  rt->pushShapeMeta(s.nslots, s.nonNumMask);
  return tbl[argc] = rt->shapes.add(std::move(s));
}

[[gnu::noinline, gnu::cold]] JSVal js_make_arguments(JSRuntime* rt, JSClosure* cl, JSVal* paramCells, const JSVal* args, uintptr_t argc) {
  JSVal clRoot = cl ? fromPtr(TAG_FUNC, cl) : JS_UNDEF;
  GcFrame gfCl{rt->gcTop, &clRoot, 1};
  rt->gcTop = &gfCl;
  GcFrame gfArgs{rt->gcTop, const_cast<JSVal*>(args), args ? argc : 0};
  if (args && argc)
    rt->gcTop = &gfArgs;
  rt->maybeGC();
  const bool strict = cl && cl->proto && (cl->proto->isStrict || cl->proto->hasNonSimpleParams);
  if (cl && cl->proto && argc < 512) {  // more properties than that go into a table, as in setObjPropBool()
    if (__builtin_expect(rt->cachedArrIterEpoch != rt->protoEpoch, 0)) {
      rt->cachedArrIter = rt->getObjProp(rt->arrProto, rt->propSymIterator);
      rt->cachedArrIterEpoch = rt->protoEpoch;
    }
    const auto& tbl = rt->argsShapes[strict];
    u32 sid = argc < tbl.size() ? tbl[argc] : 0;
    if (__builtin_expect(sid == 0, 0))
      sid = makeArgsShape(rt, (u32)argc, strict);
    JSObject* o = rt->newObject(sid, rt->objProto);
    copyFewVals(args, argc, o->slots);
    JSVal* sl = o->slots + argc;
    *sl++ = fromNum((double)argc);
    if (!strict)
      *sl++ = fromPtr(TAG_FUNC, cl);
    *sl = rt->cachedArrIter;
    o->flags |= OBJ_HAS_HEAP | OBJ_ARGS_META;
    if (strict) {
      o->flags |= OBJ_HAS_ACC;  // see makeArgsCallee()
      ObjSlabPool::markSlow(o);
    }
    if (!strict && paramCells && !cl->proto->mappedArgSlots.empty() && argc > 0) {
      size_t mc = std::min<size_t>((size_t)argc, cl->proto->mappedArgSlots.size());
      JSMappedArgs ma;
      ma.cells.assign(mc, nullptr);
      bool any = false;
      for (size_t i = 0; i < mc; i++) {
        if (cl->proto->mappedArgSlots[i] != UINT32_MAX && isTag(paramCells[i], TAG_UPVAL)) {
          ma.cells[i] = asPtr<Upval>(paramCells[i]);
          any = true;
        }
      }
      if (any)
        attachNative<JSMappedArgs, NK_ARGS>(o, std::move(ma));
    }
    rt->gcTop = gfCl.prev;
    return fromPtr(TAG_OBJ, o);
  }
  JSObject* o = rt->newObject(0, rt->objProto);
  JSVal ov = fromPtr(TAG_OBJ, o);
  GcFrame gf{rt->gcTop, &ov, 1};
  rt->gcTop = &gf;
  for (u32 i = 0; i < (u32)argc; i++)
    rt->setObjProp(o, i < countof(rt->idxPids) ? rt->idxPids[i] : rt->propKeyId(fromNum((double)i)), args[i]);
  if (cl && cl->proto && !cl->proto->mappedArgSlots.empty() && paramCells && argc > 0) {
    size_t mc = std::min<size_t>((size_t)argc, cl->proto->mappedArgSlots.size());
    JSMappedArgs ma;
    ma.cells.assign(mc, nullptr);
    bool any = false;
    for (size_t i = 0; i < mc; i++) {
      if (cl->proto->mappedArgSlots[i] != UINT32_MAX && isTag(paramCells[i], TAG_UPVAL)) {
        ma.cells[i] = asPtr<Upval>(paramCells[i]);
        any = true;
      }
    }
    if (any)
      attachNative<JSMappedArgs, NK_ARGS>(o, std::move(ma));
  }
  rt->setObjProp(o, rt->propLength, fromNum((double)argc));
  u32 pidCallee = rt->propCallee;
  if (strict) {
    JSVal tte = rt->throwTypeErrorFn;
    rt->defineAccessor(o, pidCallee, tte, false);
    rt->defineAccessor(o, pidCallee, tte, true);
  } else if (cl) {
    rt->setObjProp(o, pidCallee, fromPtr(TAG_FUNC, cl));
  }
  JSVal arrIter = rt->getObjProp(rt->arrProto, rt->propSymIterator);
  rt->setObjProp(o, rt->propSymIterator, arrIter);
  rt->setObjSlowFlags(o, OBJ_ARGS_META);
  rt->gcTop = gfCl.prev;
  return ov;
}

[[gnu::noinline, gnu::cold]] JSVal js_args_elem_slow(JSRuntime* rt, JSClosure* cl, JSVal* paramCells, const JSVal* args, uintptr_t argc, JSVal idx) {
  JSVal rts[2] = {idx, JS_UNDEF};
  GcFrame gf{rt->gcTop, rts, 2};
  rt->gcTop = &gf;
  rts[1] = js_make_arguments(rt, cl, paramCells, args, argc);
  JSVal res = rt->getElem(rts[1], rts[0], nullptr);
  rt->gcTop = gf.prev;
  return res;
}

JSVal js_call_val(JSRuntime* rt, JSVal callee, JSVal thisVal, uintptr_t argc, JSVal* args, CallIC* ic) {
  for (uintptr_t i = 0; i < argc; i++) {
    if (__builtin_expect(isTag(args[i], TAG_FUNC) && (asPtr<JSClosure>(args[i])->flags & CL_STACK_HO), 0)) {
      JSVal rbuf[2] = {callee, thisVal};
      GcFrame gf{rt->gcTop, rbuf, 2};
      rt->gcTop = &gf;
      GcFrame gfArgs{rt->gcTop, args, argc};
      rt->gcTop = &gfArgs;
      for (uintptr_t j = i; j < argc; j++)
        if (isTag(args[j], TAG_FUNC) && (asPtr<JSClosure>(args[j])->flags & CL_STACK_HO))
          args[j] = js_materialize_cl(rt, args[j]);
      rt->gcTop = gf.prev;
      break;
    }
  }
  if (__builtin_expect(isTag(callee, TAG_FUNC), 1)) {
    JSClosure* cl = asPtr<JSClosure>(callee);
    JSProto* p = cl->proto;
    if (__builtin_expect(p && p->jitEntry && !(cl->flags & CL_NEW_ONLY) && !p->isCtor && !rt->isOtherScope(cl, rt->curScope), 1)) {
      if (!p->isStrict && !p->isArrow && !isObjectLike(thisVal)) {
        if (__builtin_expect(thisVal == JS_UNDEF || thisVal == JS_NULL, 1))
          thisVal = rt->globalThisVal;
        else
          goto slow;
      }
      if (__builtin_expect(ic && (ic->icFlags & 3u), 0))
        rt->onCallIcTrack(ic, callee);
      rt->checkStack();
      const JSRuntime::InCompiled in(rt);
      return p->jitEntry(rt, cl, thisVal, args, (u32)argc);
    }
#ifdef RIVR_JS_WASM
    if (cl->native == natWasmExportedFunc) {
      rt->checkStack();
      const auto isNew = [&] { return !ic->mega && std::find(ic->targets, ic->targets + ic->count, callee) == ic->targets + ic->count; };
      if (ic && ((ic->icFlags & 2u) || isNew())) {
        rt->recCall(ic, callee);
        if (ic->icFlags & 2u)
          rt->noteIcStaleHit(ic->owner);
      }
      JSWasmFunc* const wf = asWasmFuncVal(callee);
      if (wf && wf->call) {
        const JSRuntime::InCompiled in(rt);
        if (const JSVal out = wf->call(rt, wf, callee, args, argc); out != JS_HOLE)
          return out;
      }
      if (JSVal out; wf && wf->isPlain && wasmCallPlain(rt, cl, args, (u32)argc, out))
        return out;
    }
#endif
    if (!p && (!ic || (ic->count && ic->targets[0] == callee && !(ic->icFlags & 2u))) && cl->native && !(cl->flags & CL_NEW_ONLY) && !rt->needsRealm(cl)) {
      rt->checkStack();
      return rt->callNative(cl, thisVal, args, (u32)argc);
    }
  }
slow:
  rt->checkCallee(callee, false, ic);
  rt->recCall(ic, callee);
  if (__builtin_expect(ic && (ic->icFlags & 2u), 0))
    rt->noteIcStaleHit(ic->owner);
  return rt->call(callee, thisVal, args, (u32)argc);
}

uintptr_t js_promote_tier2(JSRuntime* rt, JSProto* p) {
  if (__builtin_expect(rt->jitCodeReady(), 0))
    rt->installAsyncJit();
  if (!p || p->jitTier >= 2 || rt->verifyIr || rt->dumpIr || !rt->asyncJit.enabled)
    return 0;
  if (p->asyncQueued || rt->isOwnAsyncJitFull()) {
    p->tier1Hits = p->hasLoops ? 8u : 192u;
    return 0;
  }
  bool directT3Ta = (rt->protos.size() >= 600u && isDirectT3Ta(p));
  u8 targetTier = ((rt->protos.size() < 480u && (p->hasLoops || p->code.size() >= 24u)) || directT3Ta) ? 3u : 2u;
  if (!rt->jitCompileBatch(p, UINT32_MAX, true, targetTier, false, true) && !p->asyncQueued)
    p->tier1Hits = 0;
  return 0;
}

uintptr_t js_promote_tier3(JSRuntime* rt, JSProto* p) {
  if (__builtin_expect(rt->jitCodeReady(), 0))
    rt->installAsyncJit();
  if (!p || p->jitTier >= 3 || p->jitTier3Tried || p->asyncQueued || rt->verifyIr || rt->dumpIr || !rt->asyncJit.enabled)
    return 0;
  if (!p->hasLoops && p->code.size() <= 64u && p->callICs.empty() && rt->protos.size() >= 600u) {
    p->jitTier3Tried = true;
    return 0;
  }
  // Amortize heavy Tier-3 compiles: wait until this function has warmed at Tier 2,
  // check the replenishing token budget, and only submit when background workers are mostly idle.
  const u32 pend = rt->asyncJit.pending.load(std::memory_order_relaxed);
  const u32 act = rt->asyncJit.active.load(std::memory_order_relaxed);
  double minWarmMs = (rt->protos.size() < 600u && pend == 0u && act == 0u) ? 15.0 : 25.0;
  const double now = vmNowMs();
  const u32 nowRel = (u32)std::max(1.0, now - rt->startTimeMs);
  const double warmMs = (p->jitTier2Ms && nowRel >= p->jitTier2Ms)
                            ? (double)(nowRel - p->jitTier2Ms)
                            : (rt->firstJitMs > 0.0 ? (now - rt->firstJitMs) : 0.0);
  if (rt->firstJitMs <= 0.0 || (!rt->jitPace && warmMs < minWarmMs) || pend > (p->hasLoops ? 4u : 0u) ||
      act >= std::max<u32>(1u, rt->asyncJit.maxWorkers() / 2u) || !rt->hasTier3Budget(p->hasLoops))
    return 0;
  if (rt->jitCompileBatch(p, UINT32_MAX, true, 3, false, true))
    rt->spendTier3Token();
  else if (!p->asyncQueued && !rt->isOwnAsyncJitFull())
    p->jitTier3Tried = true;
  return 0;
}

// A class without a constructor gives its arguments to the one above as a list. Where that does not see how many
// there are, from the next object on the body with parameters is used, which can be compiled into its callers
bool JSRuntime::takePlainCtor(JSClosure* cl) {
  const JSProto* p = cl->proto;
  if (!p || cl->native || p->plainOf || !p->plainCtor || !isTag(cl->superCtor, TAG_FUNC))
    return p && p->plainOf;
  JSClosure* sup = asPtr<JSClosure>(cl->superCtor);
  if (sup->native || !sup->proto || sup->proto->isLazy || (sup->proto->plainCtor && !takePlainCtor(sup)))
    return false;
  const JSProto* q = sup->proto;
  if (q->hasRest || q->hasArguments || !q->evalSites.empty() || q->nparams > p->plainCtor->nparams)
    return false;
  cl->proto = p->plainCtor;
  countClosure(cl->proto, cl);
  return true;
}

void JSRuntime::dropPlainCtor(JSClosure* cl) {
  if (!cl->proto || !cl->proto->plainOf)
    return;
  ClosureSlabPool::syncBump(clBumpStart, clBump);
  std::vector<JSClosure*> todo{cl};
  while (!todo.empty()) {
    JSClosure* const c = todo.back();
    todo.pop_back();
    c->proto = c->proto->plainOf;
    clPool.forEachChunk([&](JSClosure* d, u32 n) {
      for (JSClosure* e = d + n; d < e; d++)
        if ((d->flags & GC_LIVE) && !d->native && d->proto && d->proto->plainOf && d->superCtor == fromPtr(TAG_FUNC, c))
          todo.push_back(d);
    });
  }
  bumpProtoEpochAll();
}

JSVal js_call_super(JSRuntime* rt, JSClosure* cl, JSVal thisVal, uintptr_t argc, JSVal* args, JSVal curNT) {
  JSVal prevNT = rt->pendingNewTarget;
  JSClosure* prevCl = rt->pendingNewTargetCl;
  JSVal roots[5] = {fromPtr(TAG_FUNC, cl), thisVal, curNT, prevNT, prevCl ? fromPtr(TAG_FUNC, prevCl) : JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 5};
  rt->gcTop = &gf;
  GcFrame gfArgs{rt->gcTop, args, args ? argc : 0};
  if (args && argc)
    rt->gcTop = &gfArgs;
  if (isTag(cl->superCtor, TAG_OBJ) && (asPtr<JSObject>(cl->superCtor)->flags & OBJ_PROXY)) {
    JSVal r = rt->construct(cl->superCtor, args, (u32)argc, curNT);
    rt->gcTop = gf.prev;
    return r;
  }
  if (!isTag(cl->superCtor, TAG_FUNC)) {
    rt->gcTop = gf.prev;
    const std::string name(cl->proto->jsName());
    const JSVal up = rt->getProtoVal(fromPtr(TAG_FUNC, cl));
    rt->throwTypeError("Super constructor " + (up == fromPtr(TAG_OBJ, rt->fnProto) ? "null" : briefText(rt, up)) + " of " + (name.empty() ? "anonymous class" : name) + " is not a constructor");
  }
  JSClosure* supCl = asPtr<JSClosure>(cl->superCtor);
  rt->pendingNewTarget = curNT;
  rt->pendingNewTargetCl = supCl;
  JSVal r = supCl->native ? rt->construct(cl->superCtor, args, (u32)argc, curNT)
                          : rt->runFunc(supCl, thisVal, args, (u32)argc);
  rt->pendingNewTarget = prevNT;
  rt->pendingNewTargetCl = prevCl;
  rt->gcTop = gf.prev;
  if (!supCl->native)
    return isObjectLike(r) ? r : thisVal;
  return r;
}

// `...v`: appends the items to the array `into`. Without one they are only read, and the result can be v itself
JSVal js_spread(JSRuntime* rt, JSVal into, JSVal v, JSVal isHole) {
  JSVal roots[4] = {into, v, JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 4};
  rt->gcTop = &gf;
  auto done = [&](JSVal out) {
    rt->gcTop = gf.prev;
    return out;
  };
  if (isHole == JS_TRUE) {
    rt->arrAppend(asPtr<JSArray>(into), JS_UNDEF);
    rt->delElem(into, fromNum((double)asPtr<JSArray>(into)->len - 1.0), false);
    return done(into);
  }
  if (isNullish(v))
    rt->throwNotIterable(v);
  const JSVal method = roots[2] = rt->getProp(v, rt->propSymIterator);
  const JSNativeFn nat = nativeOf(method);
  if (isTag(v, TAG_ARR) && nat == natArrIter && hasPlainNext(rt->arrIterProto, natSeqIterNext<SIK_ARRAY>, rt->propNext, rt))
    roots[3] = v;
  else if (nat == natMapIter && asNativeVal<JSMap, NK_MAP>(v) && hasPlainNext(rt->mapIterProto, natSeqIterNext<SIK_MAP>, rt->propNext, rt))
    roots[3] = mapEntriesArr(rt, v);
  else if (nat == natSetIter && asNativeVal<JSSet, NK_SET>(v) && hasPlainNext(rt->setIterProto, natSeqIterNext<SIK_SET>, rt->propNext, rt))
    roots[3] = setValuesArr(rt, v);
  JSArray* const from = isTag(roots[3], TAG_ARR) ? asPtr<JSArray>(roots[3]) : nullptr;
  if (from && !(from->flags & (ARR_SPARSE | ARR_BIG_SPARSE))) {
    if (into == JS_UNDEF)
      return done(roots[3]);
    JSArray* const a = asPtr<JSArray>(into);
    const u32 n = from->len;
    if (n > kMaxDenseArr - a->len)
      rt->throwRangeError("Invalid array length");
    if (n && !((a->flags | from->flags) & ARR_I32)) {
      rt->invalidateArrVal(a);
      rt->arrEnsure(a, a->len + n);
      u32 fl = 0;
      for (u32 i = 0; i < n; i++)
        fl |= arrValFlags(a->data[a->len + i] = from->data[i]);
      a->len += n;
      a->flags |= fl;
      if (fl & ARR_HAS_HEAP)
        JSRuntime::wbArr(a);
    } else {
      for (u32 i = 0; i < n; i++)
        rt->arrAppend(a, rt->arrGetAt(from, i));
    }
    return done(into);
  }
  if (into == JS_UNDEF)
    roots[0] = fromPtr(TAG_ARR, rt->newArray(0));
  forEachItem(rt, v, [&](JSVal item) { rt->arrAppend(asPtr<JSArray>(roots[0]), item); }, method);
  return done(roots[0]);
}

JSVal js_call_spread(JSRuntime* rt, uintptr_t mode, JSVal callee, JSVal thisVal, JSVal argArr, CallIC* ic) {
  rt->checkCallee(callee, mode == 2, ic);
  if (!isTag(argArr, TAG_ARR))
    return JS_UNDEF;
  JSVal roots[3] = {callee, thisVal, argArr};
  GcFrame gf{rt->gcTop, roots, 3};
  rt->gcTop = &gf;
  const JSVal r = withItemsOf(rt, asPtr<JSArray>(argArr), [&](const JSVal* p, u32 n) {
    return mode == 2 ? rt->construct(callee, p, n) : rt->call(callee, thisVal, p, n);
  });
  rt->gcTop = gf.prev;
  return r;
}

JSVal js_arr_push(JSRuntime* rt, JSVal arr, JSVal v) {
  if (!isTag(arr, TAG_ARR))
    return JS_UNDEF;
  JSArray* a = asPtr<JSArray>(arr);
  rt->invalidateArrVal(a);
  auto ensureRooted = [&]() {
    if (a->len < a->cap)
      return;
    JSVal roots[2] = {arr, v};
    GcFrame gf{rt->gcTop, roots, 2};
    rt->gcTop = &gf;
    rt->arrEnsure(a, a->len + 1, true);
    rt->gcTop = gf.prev;
  };
  if (a->flags & ARR_I32) {
    if (isInt32Val(v)) {
      ensureRooted();
      reinterpret_cast<int32_t*>(a->data)[a->len++] = (int32_t)asNum(v);
      return fromNum((double)a->len);
    }
    rt->arrUnpackI32(a);
  }
  ensureRooted();
  a->data[a->len++] = v;
  a->flags |= arrValFlags(v);
  JSRuntime::wbArrVal(a, v);
  return fromNum((double)a->len);
}

double js_sincos(double x, double* outCos) {
  if (__builtin_expect(x == 0.0, 0)) {
    *outCos = 1.0;
    return x;
  }
  double s, c;
#if defined(__GLIBC__) && !defined(__APPLE__)
  ::sincos(x, &s, &c);
#else
  s = std::sin(x);
  c = std::cos(x);
#endif
  *outCos = c;
  return s;
}

uintptr_t js_arr_fill_i32(JSRuntime* rt, JSVal arrVal, JSVal ctrVal, intptr_t fillVal, ElemIC* ic) {
  if (!isTag(arrVal, TAG_ARR) || !isInt32Val(ctrVal))
    return 0;
  int32_t n = (int32_t)asNum(ctrVal);
  if (n < 0 || n > 65536)
    return 0;
  JSArray* a = asPtr<JSArray>(arrVal);
  constexpr u32 kDeny = ARR_FROZEN | ARR_SEALED | ARR_NONEXT | ARR_LEN_NONWRITABLE |
                        ARR_CUSTOM_PROTO | ARR_BIG_SPARSE | ARR_RE_MATCH | ARR_VAL_CACHED;
  if (rt->arrProtoHasElem || (a->flags & kDeny))
    return 0;
  if (n == 0)
    return 1;
  u32 un = (u32)n;
  if (!(a->flags & ARR_I32)) {
    if (a->len > un)
      return 0;
    if (a->data != a->inlineData) {
      if (a->flags & ARR_POOLED_DATA)
        rt->arrDataPool.free(a->data, a->cap);
      else
        std::free(a->data);
      a->data = a->inlineData;
      a->flags &= ~ARR_POOLED_DATA;
    }
    a->cap = ARR_INLINE_I32_CAP;
    a->len = 0;
    a->holeCount = 0;
    a->flags = (a->flags & ~(ARR_SPARSE | ARR_HAS_NON_INT | ARR_HAS_NON_NUM | ARR_HAS_HEAP)) | ARR_I32;
  }
  if (un > a->cap)
    rt->arrEnsure(a, un);
  if (un > a->len)
    a->len = un;
  int32_t* dst = reinterpret_cast<int32_t*>(a->data);
  if (fillVal == 0)
    std::memset(dst, 0, (size_t)un * sizeof(int32_t));
  else
    std::fill_n(dst, un, (int32_t)fillVal);
  rt->invalidateArrVal(a);
  if (ic) {
    rt->recElem(ic, EK_ARR);
    ic->sawI32 = true;
  }
  return 1;
}

uintptr_t js_ta_copy_fwd(JSRuntime* rt, JSVal dstVal, JSVal srcVal, JSVal ctrVal, JSVal boundVal) {
  if (!isTag(dstVal, TAG_TYPED) || !isTag(srcVal, TAG_TYPED) || !isNum(ctrVal) || !isNum(boundVal))
    return 0;
  double sd = asNum(ctrVal), ed = asNum(boundVal);
  if (!(sd >= 0.0) || sd != (double)(u32)sd || !(ed >= sd) || ed > (double)0x7fffffffu)
    return 0;
  u32 start = (u32)sd;
  u32 end = (u32)ed;
  if ((double)end < ed)
    end++;
  JSTypedArray* da = asPtr<JSTypedArray>(dstVal);
  JSTypedArray* sa = asPtr<JSTypedArray>(srcVal);
  if (da->kind != sa->kind || da->kind > TA_I8)
    return 0;
  if (da->bufferObj) {
    auto* ab = asNative<JSArrayBuffer, NK_ARRAYBUFFER>(da->bufferObj);
    if (!ab || ab->detached)
      return 0;
  }
  if (sa->bufferObj) {
    auto* ab = asNative<JSArrayBuffer, NK_ARRAYBUFFER>(sa->bufferObj);
    if (!ab || ab->detached)
      return 0;
  }
  if (end > da->len || end > sa->len)
    return 0;
  u32 cnt = end - start;
  if (cnt > 0) {
    size_t esz = taElemSize(da->kind);
    u8* dPtr = static_cast<u8*>(da->data) + (size_t)start * esz;
    const u8* sPtr = static_cast<const u8*>(sa->data) + (size_t)start * esz;
    size_t bytes = (size_t)cnt * esz;
    if (dPtr > sPtr && dPtr < sPtr + bytes)
      return 0;
    if (dPtr != sPtr)
      std::memmove(dPtr, sPtr, bytes);
  }
  return (uintptr_t)end + 1u;
}

uintptr_t js_arr_copy_i32(JSRuntime* rt, JSVal dstVal, JSVal srcVal, JSVal ctrVal, ElemIC* ic) {
  if (!isTag(dstVal, TAG_ARR) || !isTag(srcVal, TAG_ARR) || !isInt32Val(ctrVal))
    return 0;
  int32_t init = (int32_t)asNum(ctrVal);
  if (init < -1 || init >= 65536)
    return 0;
  JSArray* da = asPtr<JSArray>(dstVal);
  JSArray* sa = asPtr<JSArray>(srcVal);
  constexpr u32 kDstDeny = ARR_FROZEN | ARR_SEALED | ARR_NONEXT | ARR_LEN_NONWRITABLE |
                           ARR_CUSTOM_PROTO | ARR_BIG_SPARSE | ARR_RE_MATCH | ARR_VAL_CACHED;
  constexpr u32 kSrcDeny = ARR_SPARSE | ARR_BIG_SPARSE | ARR_CUSTOM_PROTO | ARR_HAS_NON_INT | ARR_RE_MATCH;
  if (rt->arrProtoHasElem || (da->flags & kDstDeny) || (sa->flags & kSrcDeny))
    return 0;
  if (init < 0)
    return 1;
  u32 cnt = (u32)(init + 1);
  if (sa->len < cnt)
    return 0;
  if (!(da->flags & ARR_I32)) {
    if (da->len > cnt || da == sa)
      return 0;
    if (da->data != da->inlineData) {
      if (da->flags & ARR_POOLED_DATA)
        rt->arrDataPool.free(da->data, da->cap);
      else
        std::free(da->data);
      da->data = da->inlineData;
      da->flags &= ~ARR_POOLED_DATA;
    }
    da->cap = ARR_INLINE_I32_CAP;
    da->len = 0;
    da->holeCount = 0;
    da->flags = (da->flags & ~(ARR_SPARSE | ARR_HAS_NON_INT | ARR_HAS_NON_NUM | ARR_HAS_HEAP)) | ARR_I32;
  }
  if (cnt > da->cap)
    rt->arrEnsure(da, cnt);
  if (cnt > da->len)
    da->len = cnt;
  int32_t* dst = reinterpret_cast<int32_t*>(da->data);
  if (sa->flags & ARR_I32)
    std::memmove(dst, reinterpret_cast<const int32_t*>(sa->data), (size_t)cnt * sizeof(int32_t));
  else
    for (u32 i = 0; i < cnt; i++)
      dst[i] = (int32_t)asNum(sa->data[i]);
  rt->invalidateArrVal(da);
  if (ic) {
    rt->recElem(ic, EK_ARR);
    ic->sawI32 = true;
  }
  return 1;
}

[[gnu::noinline]] JSVal hostStrSlice8(JSRuntime* rt, const char* p, u32 n) {
  if (n == 0)
    return fromPtr(TAG_STR, rt->emptyStr);
  if (n == 1)
    return fromPtr(TAG_STR, rt->asciiStrs[(uint8_t)p[0]]);
  const uint8_t* b = (const uint8_t*)p;
  u64 hw = 0, w = 0, bufW = 0;
  if (n == 8) {
    u32 w0 = 0, w1 = 0;
    memcpy(&w0, b, 4);
    memcpy(&w1, b + 4, 4);
    hw = (u64)w0 | ((u64)w1 << 32);
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    bufW = ((u64)w0 << 32) | (u64)w1;
#else
    bufW = hw;
#endif
  } else if (n >= 4) {
    u32 w0 = 0, w1 = 0;
    memcpy(&w0, b, 4);
    memcpy(&w1, b + n - 4, 4);
    hw = (u64)w0 | ((u64)w1 << 32);
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    w = ((u64)w0 << ((n - 4u) * 8u)) | (u64)w1;
    bufW = w << ((8u - n) * 8u);
#else
    w = (u64)w0 | ((u64)w1 << ((n - 4u) * 8u));
    bufW = w;
#endif
  } else {
    u16 a0 = 0;
    memcpy(&a0, b, 2);
    hw = (u64)a0 | ((u64)b[n - 1] << 16);
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    w = (n == 2) ? (u64)a0 : (((u64)a0 << 8) | (u64)b[2]);
    bufW = w << ((8u - n) * 8u);
#else
    for (u32 i = 0; i < n; i++)
      w |= (u64)b[i] << (i * 8u);
    bufW = w;
#endif
  }
  u64 key = 0;
  JSRuntime::ShortStrEnt* ent = nullptr;
  if (n <= 7) {
    key = w | ((u64)n << 56);
    ent = &rt->shortStrCache->atKey(key);
    if (ent->key == key)
      return fromPtr(TAG_STR, ent->val);
  }
  u32 h = vmHashShort8(hw, n);
  JSString* s = allocStrFast(rt);
  static constexpr u64 kZero2[2] = {0, 0};
  memcpy(s->inlineBuf, &bufW, 8);
  memcpy(s->inlineBuf + 8, kZero2, 16);
  s->data = s->inlineBuf;
  s->len = n;
  s->hash = h;
  s->flags = GC_LIVE | STR_ASCII | STR_HAS_HASH;
  s->cachedPid = ~0u;
  if (ent) {
    *ent = {key, s};
    rt->shortStrCacheDirty = true;
  }
  return fromPtr(TAG_STR, s);
}

[[gnu::noinline]] JSVal hostStrSlice16(JSRuntime* rt, const char* p, u32 n) {
  u64 w0 = 0, w1 = 0;
  memcpy(&w0, p, 8);
  memcpy(&w1, p + n - 8, 8);
  u32 h = vmHashShort16(w0, w1, n);
  JSString* s = allocStrFast(rt);
  static constexpr u64 kZero2[2] = {0, 0};
  memcpy(s->inlineBuf + 8, kZero2, 16);
  memcpy(s->inlineBuf, &w0, 8);
  memcpy(s->inlineBuf + n - 8, &w1, 8);
  s->data = s->inlineBuf;
  s->len = n;
  s->hash = h;
  s->flags = GC_LIVE | STR_ASCII | STR_HAS_HASH;
  s->cachedPid = ~0u;
  return fromPtr(TAG_STR, s);
}

[[gnu::noinline]] JSVal hostStrSlice23(JSRuntime* rt, const char* p, u32 n) {
  u64 w0 = 0, w1 = 0, w2 = 0;
  memcpy(&w0, p, 8);
  memcpy(&w1, p + 8, 8);
  memcpy(&w2, p + n - 8, 8);
  u32 h = vmHashShort24(w0, w1, w2, n);
  JSString* s = allocStrFast(rt);
  u64 z = 0;
  memcpy(s->inlineBuf + 16, &z, 8);
  memcpy(s->inlineBuf, &w0, 8);
  memcpy(s->inlineBuf + 8, &w1, 8);
  memcpy(s->inlineBuf + n - 8, &w2, 8);
  s->data = s->inlineBuf;
  s->len = n;
  s->hash = h;
  s->flags = GC_LIVE | STR_ASCII | STR_HAS_HASH;
  s->cachedPid = ~0u;
  return fromPtr(TAG_STR, s);
}

JSVal js_str_slice(JSRuntime* rt, JSVal strVal, JSVal a0, JSVal a1, uintptr_t isSubstr) {
  JSString* s = asPtr<JSString>(strVal);
  if (__builtin_expect((!isNum(a0) && a0 != JS_UNDEF) || (!isNum(a1) && a1 != JS_UNDEF), 0)) {
    const JSVal args[2] = {a0, a1};
    return isSubstr ? natStrSubstring(rt, strVal, args, 2) : natStrSlice(rt, strVal, args, 2);
  }
  if (__builtin_expect(s->flags & STR_ROPE, 0))
    rt->flattenRope(s);
  const int64_t len = rt->strU16Len(s);
  int64_t st = a0 != JS_UNDEF ? idxFromNum(asNum(a0)) : 0, en = a1 != JS_UNDEF ? idxFromNum(asNum(a1)) : len;
  if (isSubstr) {
    st = std::clamp<int64_t>(st, 0, len);
    en = std::clamp<int64_t>(en, 0, len);
    if (st > en)
      std::swap(st, en);
  } else {
    st = clampIdx(st, len);
    en = clampIdx(en, len);
  }
  if (s->flags & STR_ASCII)
    return en > st ? hostStrSliceAscii(rt, s->data + st, (u32)(en - st), strVal) : fromPtr(TAG_STR, rt->emptyStr);
  return fromPtr(TAG_STR, rt->newString(rt->strU16Slice(s, st, en)));
}

JSVal js_str_charcodeat(JSRuntime* rt, JSVal strVal, JSVal idxVal) {
  JSString* s = asPtr<JSString>(strVal);
  double d = asNum(idxVal);
  int64_t idx = std::isnan(d) ? 0 : ((d <= -1.0 || d > 2147483647.0) ? -1 : (int64_t)d);
  if (idx < 0)
    return fromNum(std::nan(""));
  if (__builtin_expect(!(s->flags & STR_ROPE), 1)) {
    if (__builtin_expect(idx == 0 && s->len > 0, 1)) {
      const uint8_t* p = reinterpret_cast<const uint8_t*>(s->data);
      uint8_t b0 = p[0];
      if (b0 < 0x80u)
        return fromNum((double)b0);
      if (b0 >= 0xc2u && b0 < 0xe0u && s->len >= 2 && (p[1] & 0xc0u) == 0x80u)
        return fromNum((double)(((b0 & 0x1fu) << 6) | (p[1] & 0x3fu)));
      if ((b0 & 0xf0u) == 0xe0u && s->len >= 3 && (p[1] & 0xc0u) == 0x80u && (b0 != 0xe0u || p[1] >= 0xa0u) && (p[2] & 0xc0u) == 0x80u)
        return fromNum((double)(((b0 & 0x0fu) << 12) | ((p[1] & 0x3fu) << 6) | (p[2] & 0x3fu)));
    }
    if (const auto& fe = rt->u16Fast[JSRuntime::u16FastSlot(s)]; fe.s == s && fe.latin1)
      return (u32)idx < fe.utf16Len ? fromNum((double)fe.latin1[(u32)idx]) : fromNum(std::nan(""));
  }
  int32_t cu = rt->strU16CharCodeAt(s, idx);
  return cu >= 0 ? fromNum((double)cu) : fromNum(std::nan(""));
}

JSVal js_str_charat(JSRuntime* rt, JSVal strVal, JSVal idxVal) {
  JSString* s = asPtr<JSString>(strVal);
  double d = asNum(idxVal);
  int64_t idx = std::isnan(d) ? 0 : ((d <= -1.0 || d > 2147483647.0) ? -1 : (int64_t)d);
  if (idx < 0)
    return fromPtr(TAG_STR, rt->emptyStr);
  int32_t cu = rt->strU16CharCodeAt(s, idx);
  if (cu < 0)
    return fromPtr(TAG_STR, rt->emptyStr);
  if ((u32)cu < 256u)
    return fromPtr(TAG_STR, rt->asciiStrs[(u32)cu]);
  return fromPtr(TAG_STR, rt->newString(utf16UnitToStr(cu)));
}

JSVal js_str_indexof(JSRuntime* rt, JSVal strVal, JSVal subVal, JSVal posVal) {
  JSString *sa = asPtr<JSString>(strVal), *sb = asPtr<JSString>(subVal);
  if (__builtin_expect(!(sa->flags & STR_ROPE) && !(sb->flags & STR_ROPE) && ((sa->flags & sb->flags) & STR_ASCII), 1)) {
    int64_t pos = (posVal == JS_UNDEF) ? 0 : std::max<int64_t>(0, idxFromNum(asNum(posVal)));
    if ((uint64_t)pos > sa->len)
      return fromNum(sb->len == 0 ? (double)sa->len : -1.0);
    if (sb->len == 0)
      return fromNum((double)pos);
    const size_t f = vmFind({sa->data, sa->len}, {sb->data, sb->len}, (size_t)pos);
    return fromNum(f == std::string_view::npos ? -1.0 : (double)f);
  }
  JSVal args[2] = {subVal, posVal};
  return natStrIndexOf(rt, strVal, args, posVal == JS_UNDEF ? 1u : 2u);
}

// Whether neither `p` nor its prototypes have a property for a for-in loop
bool noForInKeys(JSRuntime* rt, const JSObject* p) {
  auto& known = rt->noKeys[((uintptr_t)p >> 6) % countof(rt->noKeys)];
  if (!p || (known.proto == p && known.epoch == rt->protoEpoch))
    return true;
  const JSObject* const from = p;
  bool noted = true;  // each change of an object with OBJ_PROTO is one of the epoch
  for (; p; p = p->proto) {
    noted &= (p->flags & OBJ_PROTO) != 0;
    if (p->flags & kForInOther)
      return false;
    const auto& order = rt->shapes[p->shapeId].propOrder;
    const auto hidden = [&, names = HiddenNames(*rt, p)](u32 pid) { return rt->propIsSym[pid] || names(pid); };
    if ((p->flags & OBJ_ARGS_META) || !std::all_of(order.begin(), order.end(), hidden))
      return false;
    if (p->flags & OBJ_HAS_ACC)
      if (const auto it = rt->findAccessors(const_cast<JSObject*>(p), rt->propCallee); it != rt->accessors.end())
        for (const auto& kv : it->second)
          if (!hidden(kv.first))
            return false;
  }
  if (noted)
    known = {from, rt->protoEpoch};
  return true;
}

// The keys of an array without other properties. They are not names of properties, which stay for ever
bool plainForInKeys(JSRuntime* rt, JSArray* a, JSArray* out) {
  if ((a->flags & (ARR_BIG_SPARSE | ARR_HAS_PROPS | ARR_RE_MATCH | ARR_CUSTOM_PROTO)) || !noForInKeys(rt, asPtr<JSObject>(rt->arrProtoValFor(a))))
    return false;
  const u32 n = a->len;
  rt->arrEnsure(out, n);
  if (n)
    out->flags |= ARR_HAS_HEAP | ARR_HAS_NON_NUM | ARR_HAS_NON_INT;
  for (u32 i = 0; i < n; i++) {
    if ((a->flags & ARR_SPARSE) && rt->isArrHole(a, i))
      continue;
    JSString* s;
    if (i < countof(rt->numPropIds)) {
      s = rt->propStrs[rt->propKeyId(fromNum(i))];
    } else {
      char buf[16];
      s = rt->newString(std::string_view(buf, (size_t)(std::to_chars(buf, buf + sizeof(buf), i).ptr - buf)));
    }
    out->data[out->len++] = fromPtr(TAG_STR, s);
    JSRuntime::wbArr(out);
  }
  return true;
}

// The keys of an object whose prototypes have none for a loop, which is the usual case; false for all others
bool plainForInKeys(JSRuntime* rt, JSObject* o, JSArray* out) {
  if ((o->flags & (kForInOther | OBJ_HAS_ACC | OBJ_ARGS_META)) || !noForInKeys(rt, o->proto))
    return false;
  u32 idx = 0;
  const HiddenNames hidden(*rt, o);
  const auto& order = hidden.sh.propOrder;
  if (std::any_of(order.begin(), order.end(), [&](u32 pid) { return rt->isArrayIndexPid(pid, idx); }))
    return false;
  rt->arrEnsure(out, (u32)order.size());
  for (const u32 pid : order)
    if (!rt->propIsSym[pid] && !hidden(pid))
      out->data[out->len++] = fromPtr(TAG_STR, rt->propStrs[pid]);
  if (out->len)
    out->flags |= ARR_HAS_HEAP | ARR_HAS_NON_NUM | ARR_HAS_NON_INT;
  JSRuntime::wbArr(out);
  return true;
}

// A property that is deleted before a for-in loop gets to it does not count, EnumerateObjectProperties of ECMA-262.
// Those of a proxy are asked for their attributes only now
bool JSRuntime::forInHas(JSVal obj, JSVal key) {
  u32 idx = 0, proxies = 0;
  if (isTag(obj, TAG_ARR) && isArrayIndexKey(key, idx))
    if (JSArray* a = asPtr<JSArray>(obj); idx < a->len && !isArrHole(a, idx))
      return true;
  const u32 pid = propKeyId(key);
  if (isTag(obj, TAG_OBJ)) {
    const JSObject* o = asPtr<JSObject>(obj);
    if (!(o->flags & (OBJ_PROXY | OBJ_HAS_ACC | OBJ_ODD | OBJ_DICT)) && shapes[o->shapeId].propSlot.find(pid) != SmallU32Map::EMPTY)
      return true;
  }
  JSVal roots[3] = {obj, key, JS_UNDEF};
  GcFrame gf{gcTop, roots, 3};
  gcTop = &gf;
  bool has = !isObjectLike(obj);
  while (!has && isObjectLike(roots[0])) {
    if (isTag(roots[0], TAG_OBJ) && (asPtr<JSObject>(roots[0])->flags & OBJ_PROXY)) {
      roots[2] = proxyGetOwnPropDesc(asPtr<JSObject>(roots[0]), key);
      if (isTag(roots[2], TAG_OBJ)) {
        has = isTruthy(getObjProp(asPtr<JSObject>(roots[2]), propEnumerable));
        break;
      }
    } else if (hasOwnVal(this, roots[0], key)) {
      has = true;
      break;
    }
    roots[0] = nextProto(roots[0], proxies);
  }
  gcTop = gf.prev;
  return has;
}

[[gnu::noinline, gnu::cold]] JSVal js_get_keys(JSRuntime* rt, JSVal obj) {
  JSArray* out = rt->newArray(0);
  JSVal roots[4] = {fromPtr(TAG_ARR, out), obj, JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 4};
  rt->gcTop = &gf;
  if (isTag(obj, TAG_ARR) ? plainForInKeys(rt, asPtr<JSArray>(obj), out) : isTag(obj, TAG_OBJ) && plainForInKeys(rt, asPtr<JSObject>(obj), out)) {
    rt->gcTop = gf.prev;
    return roots[0];
  }
  std::unordered_set<u32> seen;
  auto emitKey = [&](u32 pid, bool en) {
    if (rt->propIsSym[pid])
      return;
    if (seen.insert(pid).second && en) {
      rt->arrEnsure(out, out->len + 1);
      out->data[out->len++] = fromPtr(TAG_STR, rt->propStrs[pid]);
      out->flags |= ARR_HAS_HEAP | ARR_HAS_NON_NUM | ARR_HAS_NON_INT;
      JSRuntime::wbArr(out);
    }
  };
  auto walkObjChain = [&](JSObject* start) {
    for (JSObject* p = start; p; p = p->proto) {
      roots[3] = fromPtr(TAG_OBJ, p);
      if (p->flags & OBJ_PROXY) {
        JSVal keys = rt->proxyOwnKeys(p);
        roots[2] = keys;
        if (isTag(keys, TAG_ARR)) {
          JSArray* ka = asPtr<JSArray>(keys);
          for (u32 i = 0; i < ka->len; i++)  // forInHas() asks whether they are enumerable
            if (!isSym(ka->data[i]))
              emitKey(rt->propKeyId(ka->data[i]), true);
        }
        continue;
      }
      if ((p->flags & OBJ_NATIVE) && p->nativeKind == NK_PRIM_BOX) {
        JSVal bv = static_cast<JSPrimBox*>(p->nativeData)->val;
        if (isTag(bv, TAG_STR)) {
          JSString* s = asPtr<JSString>(bv);
          u32 slen = rt->strU16Len(s);
          for (u32 i = 0; i < slen; i++)
            emitKey(rt->internProp(std::to_string(i)), true);
        }
      }
      for (u32 pid : rt->objAllOwnKeys(p, true, false))
        emitKey(pid, rt->isPropEnumerable(p, pid));
    }
  };
  auto walkValChain = [&](JSVal cur) {
    for (u32 proxies = 0; isObjectLike(cur);) {
      roots[3] = cur;
      if (isTag(cur, TAG_OBJ)) {
        JSObject* p = asPtr<JSObject>(cur);
        if (p->flags & OBJ_PROXY) {
          JSObject* savedProto = p->proto;
          p->proto = nullptr;
          walkObjChain(p);
          p->proto = savedProto;
          cur = rt->nextProto(cur, proxies);
          continue;
        }
        if (p->flags & OBJ_EXOTIC_PROTO) {
          JSObject* savedProto = p->proto;
          p->proto = nullptr;
          walkObjChain(p);
          p->proto = savedProto;
          auto it = rt->exoticProtos.find(p);
          cur = (it != rt->exoticProtos.end()) ? it->second : JS_NULL;
          continue;
        }
        JSObject* last = nullptr;
        for (JSObject* q = p; q; q = q->proto) {
          last = q;
          if (q->flags & (OBJ_EXOTIC_PROTO | OBJ_PROXY))
            break;
        }
        walkObjChain(p);
        if (last && (last->flags & OBJ_EXOTIC_PROTO)) {
          auto it = rt->exoticProtos.find(last);
          cur = (it != rt->exoticProtos.end()) ? it->second : JS_NULL;
          continue;
        }
        if (last && (last->flags & OBJ_PROXY)) {
          cur = rt->nextProto(fromPtr(TAG_OBJ, last), proxies);
          continue;
        }
        break;
      }
      if (isTag(cur, TAG_ARR)) {
        JSArray* a = asPtr<JSArray>(cur);
        for (u32 i : rt->arrOwnIdxs(a)) {
          u32 pid;
          const bool odd = rt->arrOddElem(a, i, pid);
          emitKey(odd ? pid : rt->propKeyId(fromNum((double)i)), !odd || rt->isPropEnumerable(a->propsObj, pid));
        }
        if (a->flags & ARR_RE_MATCH)
          rt->materializeReMatchProps(a);
        if ((a->flags & ARR_HAS_PROPS) && a->propsObj)
          walkObjChain(a->propsObj);
        cur = rt->arrProtoValFor(a);
        continue;
      }
      if (isTag(cur, TAG_TYPED)) {
        JSTypedArray* t = asPtr<JSTypedArray>(cur);
        u32 llen = t->len;
        for (u32 i = 0; i < llen; i++)
          emitKey(rt->internProp(std::to_string(i)), true);
        cur = rt->taProtoValFor(t);
        continue;
      }
      if (isTag(cur, TAG_FUNC)) {
        JSClosure* cl = asPtr<JSClosure>(cur);
        if (cl->props)
          walkObjChain(cl->props);
        cur = rt->getProtoVal(cur);
        continue;
      }
      break;
    }
  };
  if (isObjectLike(obj)) {
    walkValChain(obj);
  } else if (isTag(obj, TAG_STR)) {
    JSString* s = asPtr<JSString>(obj);
    u32 slen = rt->strU16Len(s);
    for (u32 i = 0; i < slen; i++)
      emitKey(rt->internProp(std::to_string(i)), true);
    walkObjChain(rt->strProto);
  }
  rt->gcTop = gf.prev;
  return roots[0];
}

u32 findSeqPlain(JSRuntime* rt) {
  const u32 iter = rt->propSymIterator, next = rt->propNext;
  const auto has = [&](const JSObject* o, JSNativeFn fn) {
    JSVal v = JS_UNDEF;
    return o && rt->objGetOwn(o, iter, v) && nativeOf(v) == fn;
  };
  u32 res = JSRuntime::SEQ_ARR | JSRuntime::SEQ_STR | JSRuntime::SEQ_TA;
  for (u32 r = 0; r < std::max<size_t>(rt->realms.size(), 1); r++) {
    if (r != rt->curRealm && !rt->realms[r])
      continue;
    const JSIntrinsics& in = rt->intrinsics(r);
    for (JSObject* p : {in.arrProto, in.strProto, in.taProto, in.arrIterProto, in.strIterProto})
      if (p)
        rt->markProtoChain(p);
    const bool arrNext = hasPlainNext(in.arrIterProto, natSeqIterNext<SIK_ARRAY>, next, rt);
    if (!arrNext || !has(in.arrProto, natArrIter))
      res &= ~JSRuntime::SEQ_ARR;
    if (!hasPlainNext(in.strIterProto, natSeqIterNext<SIK_STRING>, next, rt) || !has(in.strProto, natStrIter))
      res &= ~JSRuntime::SEQ_STR;
    bool ta = arrNext && has(in.taProto, natTaIter);
    for (JSObject* p : in.taProtos)
      if (p && ta) {
        rt->markProtoChain(p);
        ta = p->proto == in.taProto && !rt->objHasOwnAny(p, iter);
      }
    if (!ta)
      res &= ~JSRuntime::SEQ_TA;
  }
  return res | JSRuntime::SEQ_KNOWN;
}

// What a loop goes through: a value with a length and elements, or an iterator
[[gnu::noinline, gnu::cold]] JSVal js_iter_start(JSRuntime* rt, JSVal v, uintptr_t what) {
  if (isNullish(v))
    rt->throwNotIterable(v);
  JSVal fn = rt->getProp(v, rt->propSymIterator);
  if (!rt->isCallable(fn))
    rt->throwNotIterable(v);
  if (!rt->seqPlain)
    rt->seqPlain = findSeqPlain(rt);
  JSNativeFn nat = nativeOf(fn);
  const bool arrNext = hasPlainNext(rt->arrIterProto, natSeqIterNext<SIK_ARRAY>, rt->propNext, rt);
  if (isTag(v, TAG_ARR) && nat == natArrIter && arrNext)
    return v;
  if (isTag(v, TAG_TYPED) && nat == natTaIter && arrNext && what != IF_PATTERN) {
    taThis(rt, v, "values");
    return v;
  }
  if (isTag(v, TAG_STR) && (asPtr<JSString>(v)->flags & STR_ASCII) &&
      (nat == natStrIter ? hasPlainNext(rt->strIterProto, natSeqIterNext<SIK_STRING>, rt->propNext, rt) : nat == natArrIter && arrNext))
    return v;
  if (isTag(v, TAG_OBJ) && what != IF_LOOP) {
    JSObject* o = asPtr<JSObject>(v);
    if (asNative<JSMap, NK_MAP>(o) && nat == natMapIter)
      return mapEntriesArr(rt, v);
    if (asNative<JSSet, NK_SET>(o) && nat == natSetIter)
      return setValuesArr(rt, v);
  }
  JSVal it = rt->call(fn, v, nullptr, 0);
  if (!isObjectLike(it))
    rt->throwTypeError("Result of the Symbol.iterator method is not an object");
  if (JSSeqIter* si = asNativeVal<JSSeqIter, NK_SEQ_ITER>(it)) {
    JSVal root = it;
    GcFrame gf{rt->gcTop, &root, 1};
    rt->gcTop = &gf;
    const JSVal next = rt->getProp(it, rt->propNext);
    si->plain = isPlainNext(si, next) &&
                isNullish(rt->getProp(it, rt->propReturn));
    rt->gcTop = gf.prev;
  }
  return it;
}

JSVal js_iter_len(JSRuntime* rt, JSVal v) {
  if (isTag(v, TAG_ARR))
    return fromNum((double)asPtr<JSArray>(v)->len);
  if (isTag(v, TAG_TYPED))  // no longer in its buffer: the next step is an error
    return fromNum((double)taThis(rt, v, "values")->len);
  if (isTag(v, TAG_STR))
    return fromNum((double)asPtr<JSString>(v)->len);
  if (isTag(v, TAG_OBJ)) {
    const JSSeqIter* si = asNativeVal<JSSeqIter, NK_SEQ_ITER>(v);
    return fromNum(si && si->plain ? -2.0 : -1.0);  // stepped by kIterStep or by its next()
  }
  return fromNum(0.0);
}

// Steps an iterator of a pattern: the value, that is undefined when it is done, or an array of all others.
// It is among openIters until it is done
JSVal patternStep(JSRuntime* rt, JSVal iter, PatStep what, bool first) {
  if (first)
    rt->noteOpenIter(iter);
  size_t at = rt->openIters.size();
  while (at && rt->openIters[at - 1].iter != iter)
    at--;
  JSVal roots[3] = {iter, JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 3};
  rt->gcTop = &gf;
  if (what == PatStep::Rest)
    roots[1] = fromPtr(TAG_ARR, rt->newArray(0));
  if (at) {
    rt->openIters[at - 1].stepping = true;
    if (rt->openIters[at - 1].next == JS_TDZ) {
      const JSVal next = rt->getProp(iter, rt->propNext);
      rt->openIters[at - 1].next = next;
    }
    bool done;
    do {
      roots[2] = rt->call(rt->openIters[at - 1].next, iter, nullptr, 0);
      if (!isObjectLike(roots[2]))
        rt->throwIterResult(roots[2]);
      done = isTruthy(rt->getProp(roots[2], rt->propDone));
      if (!done && what != PatStep::Skip) {
        const JSVal v = rt->getProp(roots[2], rt->propValue);
        if (what == PatStep::Rest)
          js_arr_push(rt, roots[1], v);
        else
          roots[1] = v;
      }
    } while (!done && what == PatStep::Rest);
    if (done)
      rt->openIters.erase(rt->openIters.begin() + (ptrdiff_t)at - 1);
    else
      rt->openIters[at - 1].stepping = false;
  }
  rt->gcTop = gf.prev;
  return roots[1];
}

JSVal js_iter_track(JSRuntime* rt, JSVal iter, uintptr_t mode) {
  if (mode == kIterCheckResult) {
    if (!isObjectLike(iter))
      rt->throwIterResult(iter);
    return JS_UNDEF;
  }
  if (mode == 0) {
    rt->noteOpenIter(iter);
    return JS_UNDEF;
  }
  bool open = false;
  for (size_t i = rt->openIters.size(); i && !open; i--)
    if ((open = rt->openIters[i - 1].iter == iter))
      rt->openIters.erase(rt->openIters.begin() + (ptrdiff_t)i - 1);
  if (mode == kIterClose || (mode == kIterCloseOpen && open))
    rt->closeIterator(iter, false);
  return JS_UNDEF;
}

// HasProperty for `with`, where Symbol.unscopables hides names, or for the variables of evals
JSVal js_with_lookup(JSRuntime* rt, JSVal obj, u32 pid, PropIC* ic, bool isWith) {
  constexpr u32 kOther = OBJ_PROXY | OBJ_NATIVE | OBJ_EXOTIC_PROTO;
  if (JSObject* o = isTag(obj, TAG_OBJ) ? asPtr<JSObject>(obj) : nullptr; o && !(o->flags & kOther)) {
    const u64 epoch = rt->propProtoEp(pid) + rt->propProtoEp(rt->propSymUnscopables);
    for (u8 i = 0; i < ic->count; i++)  // slot 1: the object itself has it
      if (const PropICEntry& e = ic->entries[i]; e.shapeId == o->shapeId && (e.slot || (e.proto == o->proto && e.epoch == epoch)))
        return e.cachedVal;
    bool has = rt->objHasOwn(o, pid), other = false;
    const bool own = has && !isWith;
    for (JSObject* p = o; p && !own && !other; p = p->proto) {
      has = has || rt->objHasOwnAny(p, pid);
      other = (p->flags & kOther) || (isWith && rt->objHasOwnAny(p, rt->propSymUnscopables));
    }
    if (!other) {
      if (ic->count < MAX_PIC && !(o->flags & (own ? OBJ_DICT : OBJ_DICT | OBJ_HAS_ACC))) {
        rt->markProtoChain(o->proto);
        PropICEntry& e = ic->ensureEntries()[ic->count++];
        e.kind = PK_HAS;
        e.shapeId = o->shapeId;
        e.slot = own;
        e.proto = own ? nullptr : o->proto;
        e.epoch = rt->propProtoEp(pid) + rt->propProtoEp(rt->propSymUnscopables);
        e.cachedVal = has ? JS_TRUE : JS_FALSE;
        if (ic->owner)
          rt->noteRootProto(ic->owner);
        JSRuntime::markIcStale(ic);
      }
      return has ? JS_TRUE : JS_FALSE;
    }
  }
  if (rt->evalBin(B_IN, rt->propKeyToVal(pid), obj) != JS_TRUE)
    return JS_FALSE;
  if (!isWith)
    return JS_TRUE;
  const JSVal unsc = rt->getProp(obj, rt->propSymUnscopables);
  return isObjectLike(unsc) && isTruthy(rt->getProp(unsc, pid)) ? JS_FALSE : JS_TRUE;
}

JSVal js_slice_rest(JSRuntime* rt, JSVal src, uintptr_t from) {
  JSVal roots[2] = {src, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  JSArray* out = rt->newArray(0);
  roots[1] = fromPtr(TAG_ARR, out);
  if (isTag(src, TAG_ARR)) {
    JSArray* a = asPtr<JSArray>(src);
    if (from < a->len) {
      u32 cnt = a->len - (u32)from;
      rt->arrEnsure(out, cnt);
      for (u32 i = 0; i < cnt; i++)
        rt->arrAppend(out, rt->arrRead(a, (u32)from + i));
    }
  } else if (isTag(src, TAG_TYPED)) {
    JSTypedArray* t = asPtr<JSTypedArray>(src);
    if (from < t->len) {
      u32 cnt = t->len - (u32)from;
      rt->arrEnsure(out, cnt);
      for (u32 i = 0; i < cnt; i++)
        rt->arrAppend(out, rt->getElem(src, fromNum((double)(from + i))));
    }
  } else if (isTag(src, TAG_STR)) {
    // js_iter_start() gives strings whose code points are their elements as they are
    const u32 len = (u32)rt->strU16Len(asPtr<JSString>(src));
    for (uintptr_t i = from; i < len; i++)
      rt->arrAppend(out, rt->getElem(src, fromNum((double)i)));
  }
  rt->gcTop = gf.prev;
  return roots[1];
}

JSVal js_def_accessor(JSRuntime* rt, JSVal obj, uintptr_t pid, JSVal fn, uintptr_t isSet) {
  u32 p = (u32)pid;
  if (isSet == LIT_PROTO) {
    natObjSetProtoAcc(rt, obj, &fn, 1);
    return obj;
  }
  if (isSet == 2 || isSet == 3) {
    // isSet == 2: ECMA-262 CreateMethodProperty ({ writable: true, enumerable: false, configurable: true })
    // isSet == 3: ECMA-262 CreateDataPropertyOrThrow ({ writable: true, enumerable: true, configurable: true })
    const bool enumerable = (isSet == 3);
    if (isTag(obj, TAG_ARR) || isTag(obj, TAG_TYPED) || (isTag(obj, TAG_OBJ) && (asPtr<JSObject>(obj)->flags & OBJ_PROXY))) {
      JSVal roots[3] = {obj, fn, JS_UNDEF};
      GcFrame gf{rt->gcTop, roots, 3};
      rt->gcTop = &gf;
      JSVal kv = rt->propKeyToVal(p);
      roots[2] = kv;
      JSVal desc = makeDataDesc(rt, roots[1], true, enumerable, true);
      definePropertyCore(rt, roots[0], roots[2], desc, true);
      rt->gcTop = gf.prev;
      return roots[0];
    }
    JSObject* dst = nullptr;
    JSClosure* clFunc = nullptr;
    if (isTag(obj, TAG_OBJ)) {
      dst = asPtr<JSObject>(obj);
    } else if (isTag(obj, TAG_FUNC)) {
      clFunc = asPtr<JSClosure>(obj);
      if (!clFunc->props) {
        JSVal roots[2] = {obj, fn};
        GcFrame gf{rt->gcTop, roots, 2};
        rt->gcTop = &gf;
        clFunc->props = rt->newObject(0, rt->funcProtoFor(clFunc));
        JSRuntime::wbClosure(clFunc);
        rt->gcTop = gf.prev;
        obj = roots[0];
        fn = roots[1];
      }
      dst = clFunc->props;
    }
    if (dst) {
      bool ownAcc = rt->objHasOwnAcc(dst, p);
      bool hasOwn = ownAcc || rt->objHasOwn(dst, p);
      if (!hasOwn && clFunc && p == rt->propPrototype && JSRuntime::funcHasLazyProto(clFunc))
        rt->throwTypeError("Cannot redefine non-configurable property");
      if (!hasOwn && (dst->flags & (OBJ_FROZEN | OBJ_SEALED | OBJ_NONEXT)))
        rt->throwTypeError("Cannot define property on non-extensible object");
      if (hasOwn) {
        rt->materializeMeta(dst, p);
        if ((dst->flags & (OBJ_FROZEN | OBJ_SEALED)) ||
            ((dst->flags & (OBJ_HAS_META | OBJ_KEPT_META)) && rt->propMeta.count(dst) && rt->propMeta[dst].count(p) &&
             !rt->propMeta[dst][p].configurable))
          rt->throwTypeError("Cannot redefine non-configurable property");
      }
      if (ownAcc) {
        auto ait = rt->accessors.find(dst);
        if (ait != rt->accessors.end())
          ait->second.erase(p);
      }
      JSObject* savedProto = dst->proto;
      u32 savedFlags = dst->flags & (OBJ_HAS_META | OBJ_FROZEN | OBJ_SEALED | OBJ_NONEXT | OBJ_EXOTIC_PROTO);
      dst->proto = nullptr;
      dst->flags &= ~(OBJ_HAS_META | OBJ_FROZEN | OBJ_SEALED | OBJ_NONEXT | OBJ_EXOTIC_PROTO);
      rt->setObjPropBool(dst, p, fn, nullptr, 0, true);  // their number does not grow while a program runs
      dst->proto = savedProto;
      dst->flags |= savedFlags;
      if (!enumerable) {
        rt->setObjSlowFlags(dst, OBJ_HAS_META);
        ObjSlabPool::markSlow(dst);
        rt->propMeta[dst][p] = PropMeta{true, false, true};
      } else if ((dst->flags & (OBJ_HAS_META | OBJ_KEPT_META)) && rt->propMeta.count(dst) && rt->propMeta[dst].count(p)) {
        rt->setPropMeta(dst, p, PropMeta{true, true, true});
      }
      if (p == rt->propSymHasInstance)
        rt->customHasInstance = true;
      if (p == rt->propCall)
        rt->anyFuncOwnCall = true;
      if (p == rt->propApply) {
        rt->anyFuncOwnApply = true;
        rt->bumpProtoEpochProp(rt->propApply);
      }
      rt->bumpObjMetaEpoch();
      if (dst->flags & OBJ_PROTO) {
        rt->bumpProtoEpochProp(p);
        rt->noteProtoPropWrite(dst, p);
      }
    }
    return obj;
  }
  JSObject* dst = isTag(obj, TAG_OBJ) ? asPtr<JSObject>(obj) : nullptr;
  if (isTag(obj, TAG_FUNC)) {
    JSClosure* cl = asPtr<JSClosure>(obj);
    if (!cl->props) {
      JSVal roots[2] = {obj, fn};
      GcFrame gf{rt->gcTop, roots, 2};
      rt->gcTop = &gf;
      cl->props = rt->newObject(0, rt->funcProtoFor(cl));
      JSRuntime::wbClosure(cl);
      rt->gcTop = gf.prev;
    }
    dst = cl->props;
  }
  if (!dst)
    return obj;
  rt->defineAccessor(dst, p, fn, (isSet & 1) != 0);
  // isSet & 4: an accessor of a class is not enumerable
  if (isSet & 4) {
    rt->setObjSlowFlags(dst, OBJ_HAS_META);
    ObjSlabPool::markSlow(dst);
    rt->propMeta[dst][p] = PropMeta{false, false, true};
  }
  return obj;
}

// SetFunctionName of ECMA-262 for a key that only the running program knows
void setFuncName(JSRuntime* rt, JSVal fn, u32 pid, const char* prefix) {
  const JSVal key = rt->propKeyToVal(pid);
  std::string name = prefix;
  if (isSym(key)) {
    if (const JSSymbol& sym = rt->symbols[asSym(key)]; sym.hasDesc)
      name += "[" + std::string(sym.desc) + "]";
  } else {
    name += strView(asPtr<JSString>(key));
  }
  JSVal roots[2] = {fn, fromPtr(TAG_STR, rt->newString(name))};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  rt->defineFuncProp(rt->funcProps(asPtr<JSClosure>(roots[0])), rt->propName, roots[1]);
  rt->gcTop = gf.prev;
}

// isSet as for js_def_accessor(). DEF_NAMES: fn takes its name from the key; DEF_NAMES_OBJ: only obj does, a new class
JSVal js_def_accessor_dyn(JSRuntime* rt, JSVal obj, JSVal key, JSVal fn, uintptr_t isSet) {
  if (isSet & (DEF_NAMES | DEF_NAMES_OBJ)) {
    const bool onlyObj = (isSet & DEF_NAMES_OBJ) != 0;
    isSet &= DEF_NAMES - 1;
    JSVal roots[3] = {obj, key, fn};
    GcFrame gf{rt->gcTop, roots, 3};
    rt->gcTop = &gf;
    const u32 pid = rt->propKeyId(roots[1]);
    roots[1] = rt->propKeyToVal(pid);
    setFuncName(rt, onlyObj ? obj : fn, pid, onlyObj || (isSet & 2) ? "" : isSet & 1 ? "set " : "get ");
    rt->gcTop = gf.prev;
    if (onlyObj)
      return roots[0];
    key = roots[1];
  }
  if ((isSet == 2 || isSet == 3) &&
      (isTag(obj, TAG_ARR) || isTag(obj, TAG_TYPED) || (isTag(obj, TAG_OBJ) && (asPtr<JSObject>(obj)->flags & OBJ_PROXY)))) {
    JSVal roots[3] = {obj, key, fn};
    GcFrame gf{rt->gcTop, roots, 3};
    rt->gcTop = &gf;
    JSVal desc = makeDataDesc(rt, roots[2], true, isSet == 3, true);
    definePropertyCore(rt, roots[0], roots[1], desc, true);
    rt->gcTop = gf.prev;
    return roots[0];
  }
  JSVal roots[3] = {obj, key, fn};
  GcFrame gf{rt->gcTop, roots, 3};
  rt->gcTop = &gf;
  u32 pid = rt->propKeyId(roots[1]);
  rt->gcTop = gf.prev;
  if (pid == rt->propPrototype && isTag(roots[0], TAG_FUNC))
    if (JSClosure* cl = asPtr<JSClosure>(roots[0]); JSRuntime::funcHasLazyProto(cl) || (cl->props && rt->objHasOwnAny(cl->props, pid)))
      rt->throwTypeError("Classes may not have a static property named 'prototype'");
  return js_def_accessor(rt, roots[0], pid, roots[2], isSet);
}

JSVal js_new_regex(JSRuntime* rt, JSProto* pr, uintptr_t idx) {
  const auto& rf = pr->regexLits[(size_t)idx];
  if (idx < pr->regexLitCache.size() && pr->regexLitCache[(size_t)idx].eng) {
    const auto& c = pr->regexLitCache[(size_t)idx];
    JSObject* o = rt->newObject(0, rt->reProto);
    JSRegExp* re = rt->attachRecord<JSRegExp, NK_REGEXP>(o);
    re->litPat = &rf.first;
    re->litFlags = &rf.second;
    re->setFlags(c.flags);
    re->rawCompiled = c.eng.get();
    return fromPtr(TAG_OBJ, o);
  }
  JSVal v = makeRegExpObj(rt, rf.first, rf.second);
  if (auto* re = asNativeVal<JSRegExp, NK_REGEXP>(v); re && re->engPtr()) {
    if (pr->regexLitCache.size() <= (size_t)idx)
      pr->regexLitCache.resize((size_t)idx + 1);
    auto& c = pr->regexLitCache[(size_t)idx];
    c.eng = re->own->compiled;
    std::memcpy(c.flags, &re->global, sizeof(c.flags));
  }
  return v;
}

// A short copy without a call
static inline void putText(char* d, const char* p, u32 n) {
  if (n >= 8) {
    memcpy(d, p, n);
  } else if (n >= 4) {
    u32 a, b;
    memcpy(&a, p, 4);
    memcpy(&b, p + n - 4, 4);
    memcpy(d, &a, 4);
    memcpy(d + n - 4, &b, 4);
  } else if (n) {
    d[0] = p[0];
    d[n >> 1] = p[n >> 1];
    d[n - 1] = p[n - 1];
  }
}

// Writes a whole number of `n` digits, eight at a time: each step halves the groups of digits within a word
static inline void putDigits(char* p, u64 x, u32 n) {
  do {
    const u64 q = x < 100000000 ? 0 : x / 100000000;
    const u32 r = (u32)(x - q * 100000000), k = n > 8 ? 8 : n;
    u64 w = r / 10000 | (u64)(r % 10000) << 32;
    const u64 h = (w * 10486 >> 20) & 0x7f0000007fULL;
    w = h | (w - h * 100) << 16;
    const u64 t = (w * 103 >> 10) & 0x000f000f000f000fULL;
    w = (t | (w - t * 10) << 8) | 0x3030303030303030ULL;
    n -= k;
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    w >>= 8 * (8 - k);
    putText(p + n, (const char*)&w, k);
#else
    for (u32 d = 0; d < k; d++)
      p[n + d] = (char)(w >> 8 * (8 - k + d));
#endif
    x = q;
  } while (n);
}

static inline u32 countDigits(u64 x) {
  static constexpr auto kPow = [] {
    std::array<u64, 20> t{};
    u64 v = 1;
    for (u64& e : t) {
      e = v;
      v *= 10;
    }
    return t;
  }();
  const u32 g = (u32)(64 - __builtin_clzll(x | 1)) * 1233 >> 12;
  return g + (x >= kPow[g]) + (x == 0);
}

// Template literals: first what is not text or a whole number becomes text, then all goes straight into the new string
// The parts vals[0] to vals[n - 1], strings or whole numbers, copied into one string
static JSString* concatCopy(JSRuntime* rt, uintptr_t n, const JSVal* vals) {
  size_t tot = 0;
  bool isAsc = true;
  for (uintptr_t i = 0; i < n; i++) {
    if (isNum(vals[i])) {
      const int64_t x = (int64_t)asNum(vals[i]);
      tot += (x < 0) + countDigits(x < 0 ? -x : x);
      continue;
    }
    JSString* s = asPtr<JSString>(vals[i]);
    if (s->flags & STR_ROPE)
      rt->flattenRope(s);
    isAsc &= (s->flags & STR_ASCII) != 0 || !s->len;
    tot += s->len;
  }
  const auto fill = [&](char* d) {
    for (uintptr_t i = 0; i < n; i++) {
      if (isNum(vals[i])) {
        const int64_t x = (int64_t)asNum(vals[i]);
        const u64 u = x < 0 ? -x : x;
        if (x < 0)
          *d++ = '-';
        const u32 k = countDigits(u);
        putDigits(d, u, k);
        d += k;
      } else {
        const JSString* s = asPtr<JSString>(vals[i]);
        putText(d, s->data, s->len);
        d += s->len;
      }
    }
  };
  if (tot < 2 || !isAsc) {
    std::string out(tot, '\0');
    fill(out.data());
    return rt->newString(out);
  }
  char* d = nullptr;
  JSString* r = rt->newAsciiText((u32)tot, d);
  fill(d);
  return r;
}

JSVal js_concat(JSRuntime* rt, uintptr_t n, JSVal* vals) {
  GcFrame gf{rt->gcTop, vals, n};
  rt->gcTop = &gf;
  rt->maybeGC();
  const auto whole = [](JSVal v) {
    const double d = asNum(v);
    return d >= -9007199254740991.0 && d <= 9007199254740991.0 && d == (double)(int64_t)d;
  };
  const auto isLong = [](JSVal v) { return isTag(v, TAG_STR) && asPtr<JSString>(v)->len > kMostCopied; };
  size_t tot = 0;
  bool anyLong = false;
  for (uintptr_t i = 0; i < n; i++) {
    if (isNum(vals[i]) && whole(vals[i])) {
      tot += 17;  // at most
      continue;
    }
    if (!isTag(vals[i], TAG_STR))
      vals[i] = fromPtr(TAG_STR, rt->newString(rt->toText(vals[i])));
    tot += asPtr<JSString>(vals[i])->len;
    anyLong |= isLong(vals[i]);
  }
  JSVal out;
  if (!anyLong && tot <= kMaxStrLen) {
    out = fromPtr(TAG_STR, concatCopy(rt, n, vals));
  } else {  // long parts are joined, so that a text can grow by a part at a time; what is between them is copied
    JSVal roots[2] = {fromPtr(TAG_STR, rt->emptyStr), JS_UNDEF};
    GcFrame own{rt->gcTop, roots, 2};
    rt->gcTop = &own;
    for (uintptr_t i = 0, e; i < n; i = e) {
      e = i + 1;
      while (!isLong(vals[i]) && e < n && !isLong(vals[e]))
        e++;
      roots[1] = isLong(vals[i]) ? vals[i] : fromPtr(TAG_STR, concatCopy(rt, e - i, vals + i));
      roots[0] = fromPtr(TAG_STR, rt->newStringRope(asPtr<JSString>(roots[0]), asPtr<JSString>(roots[1]), nullptr, roots[0], roots[1], JS_UNDEF));
    }
    out = roots[0];
  }
  rt->gcTop = gf.prev;
  return out;
}
